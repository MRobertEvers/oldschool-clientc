/*
 * A worker as a native Windows thread (win32 = the XP lane, win64 = Windows
 * 10/11). See platform_worker.h; the shape is platform_worker_pthread.c's.
 *
 * ONE SET OF PRIMITIVES FOR BOTH LANES, the ones Windows XP has: the win32
 * lane is built for XP SP3 (_WIN32_WINNT=0x0501, msvcrt.dll), so condition
 * variables, SRW locks and InitOnce (Vista) are out, and win64 gains nothing
 * from them here that is worth a second path.
 *
 *   _beginthreadex       not CreateThread: the worker calls the C runtime
 *                        (malloc, fopen, fprintf) and the CRT's per-thread
 *                        data is set up and released by its own entry point.
 *   CRITICAL_SECTION     the mailbox lock: both lists, the stop and kill
 *                        flags and the state, as the pthread mutex.
 *   auto-reset event     the worker's wake. Set after a post, a stop or a
 *                        kill, with the list already appended under the lock.
 *                        An auto-reset event stays signalled until a waiter
 *                        takes it, so a post made while the worker is busy
 *                        (not waiting) is seen at its next wait: no wake is
 *                        lost. The worker checks its lists under the lock
 *                        before every wait, so a spurious wake only costs
 *                        one empty round.
 *
 * Nothing the worker touches is the game thread's: its own host, its own
 * store handles (platform_x_worker_io.c), blocks that change owner under
 * the lock.
 */
#include "platform/platform_worker.h"

#include "task/task_wire.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_share.h"

#include <assert.h>
#include <process.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* As the pthread lane: what its tasks may need at once and the
 * cap the worker thread is held to -- a quarter of physical memory, 64 MB ..
 * PLATFORM_WORKER_HEAP_MAX (128 MB). TORIRS_WORKER_HEAP_MB sets it,
 * TORIRS_WORKER_CAP_MB the cap alone. */
static size_t
native_worker_heap_bytes(void)
{
    MEMORYSTATUSEX status;
    char const* env = getenv("TORIRS_WORKER_HEAP_MB");
    size_t const min = (size_t)64u << 20;
    size_t const max = PLATFORM_WORKER_HEAP_MAX;
    unsigned long long bytes;

    if( env && env[0] )
    {
        /* A forced limit: never above the most. */
        size_t const forced = (size_t)atol(env) << 20;

        return forced < max ? forced : max;
    }
    memset(&status, 0, sizeof(status));
    status.dwLength = sizeof(status);
    if( !GlobalMemoryStatusEx(&status) )
        return min;
    bytes = status.ullTotalPhys / 4u;
    if( bytes < min )
        bytes = min;
    if( bytes > max )
        bytes = max;
    return (size_t)bytes;
}
#define NATIVE_WORKER_STACK_BYTES (4u * 1024u * 1024u)

struct WireList
{
    struct TaskWire** items;
    int count;
    int cap;
};

struct Platform_Worker
{
    /* The cap its thread is held to (bytes). */
    size_t heap_bytes;
    HANDLE thread;
    CRITICAL_SECTION lock;
    HANDLE wake;
    struct WireList in;
    struct WireList out;
    /* The worker thread's swapped-out inbox (whole after the cap's longjmp). */
    struct WireList taken;
    int stop;
    int killed;
    int state;
    /* platform_worker_share.h: what is offered (NULL: nothing), whether the worker is
     * doing it, whether it took it, whether the game thread waits for that, and its wait
     * (auto-reset). */
    void (*share_work)(void* argument);
    void* share_argument;
    int share_inside;
    int share_came;
    int share_waited;
    HANDLE share_done;
};

static void
list_push(
    struct WireList* list,
    struct TaskWire* wire)
{
    if( list->count == list->cap )
    {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = ToriMem_Realloc(ToriMem_Net(), list->items, (size_t)list->cap * sizeof(*list->items));
        assert(list->items);
    }
    list->items[list->count++] = wire;
}

static void
list_free_all(struct WireList* list)
{
    for( int i = 0; i < list->count; i++ )
        TaskWire_Free(list->items[i]);
    ToriMem_Free(ToriMem_Net(), list->items);
    memset(list, 0, sizeof(*list));
}

void
Platform_Worker_Budget(struct Platform_WorkerBudget* out)
{
    char const* env = getenv("TORIRS_WORKERS");
    SYSTEM_INFO info;

    assert(out);
    memset(out, 0, sizeof(*out));
    GetSystemInfo(&info);
    /* A single core has nothing to spare. */
    out->workers = info.dwNumberOfProcessors >= 2 ? 1 : 0;
    if( env && env[0] )
        out->workers = atoi(env) > 0 ? 1 : 0;
    out->heap_bytes = native_worker_heap_bytes();
}

/* Where the worker thread's turn is left from when its cap is reached. */
static __thread jmp_buf* t_worker_out;

/* ToriMem_WorkerCap's hook, on the worker thread (platform_worker_pthread.c). */
static void
worker_over_cap(
    struct ToriMem_Cap* cap,
    size_t asked)
{
    (void)cap;
    (void)asked;
    assert(t_worker_out);
    longjmp(*t_worker_out, 1);
}

static size_t
worker_cap_bytes(struct Platform_Worker const* worker)
{
    char const* env = getenv("TORIRS_WORKER_CAP_MB");

    if( env && env[0] )
        return (size_t)atol(env) << 20;
    return worker->heap_bytes;
}

static unsigned __stdcall
worker_main(void* arg)
{
    struct Platform_Worker* worker = arg;
    struct ToriMem_Cap* cap = ToriMem_WorkerCap();
    struct ToriPlatform_WorkerHost* volatile host = NULL;
    volatile int busy = 0;
    jmp_buf out;

    ToriMem_CapSetLimit(cap, worker_cap_bytes(worker));
    cap->over = worker_over_cap;
    t_worker_out = &out;
    if( setjmp(out) )
    {
        /* The cap was reached inside a subsystem: lost, as the pthread lane
         * says. */
        ToriMem_CapEnterThread(NULL);
        fprintf(stderr, "worker: it reached its %u MB cap and is lost\n",
            (unsigned)(ToriMem_WorkerCap()->limit >> 20));
        EnterCriticalSection(&worker->lock);
        worker->killed = 1;
        worker->state = PLATFORM_WORKER_DEAD;
        LeaveCriticalSection(&worker->lock);
        ToriMem_Free(ToriMem_Net(), worker->taken.items);
        memset(&worker->taken, 0, sizeof(worker->taken));
        t_worker_out = NULL;
        /* This thread's FRAME group goes with it (else the registry keeps a
         * group in freed thread storage, and the process's end walks it). */
        ToriMem_ThreadExit();
        return 0;
    }
    ToriMem_CapEnterThread(cap);
    host = ToriPlatform_WorkerHost_New();
    ToriMem_CapEnterThread(NULL);
    for( ;; )
    {
        struct TaskWire* reply;
        int idle;

        EnterCriticalSection(&worker->lock);
        if( worker->stop || worker->killed )
        {
            LeaveCriticalSection(&worker->lock);
            break;
        }
        if( worker->share_work )
        {
            void (*const work)(void* argument) = worker->share_work;
            void* const argument = worker->share_argument;

            /* Taken: once, however long the share stays open. */
            worker->share_work = NULL;
            worker->share_inside = 1;
            worker->share_came = 1;
            LeaveCriticalSection(&worker->lock);
            work(argument);
            EnterCriticalSection(&worker->lock);
            worker->share_inside = 0;
            if( worker->share_waited )
                SetEvent(worker->share_done);
            worker->share_waited = 0;
            LeaveCriticalSection(&worker->lock);
            continue;
        }
        idle = worker->in.count == 0 && !busy;
        LeaveCriticalSection(&worker->lock);
        if( idle )
        {
            /* Nothing to do: sleep until a post, a stop or a kill sets it. */
            WaitForSingleObject(worker->wake, INFINITE);
            continue;
        }

        EnterCriticalSection(&worker->lock);
        {
            struct WireList swap = worker->in;

            worker->in = worker->taken;
            worker->taken = swap;
        }
        LeaveCriticalSection(&worker->lock);

        ToriMem_CapEnterThread(cap);
        for( int i = 0; i < worker->taken.count; i++ )
            ToriPlatform_WorkerHost_Message(host, worker->taken.items[i]);
        worker->taken.count = 0;

        busy = ToriPlatform_WorkerHost_Turn(host);
        ToriMem_CapEnterThread(NULL);

        EnterCriticalSection(&worker->lock);
        while( (reply = ToriPlatform_WorkerHost_TakeReply(host)) )
        {
            if( worker->killed )
                TaskWire_Free(reply);
            else
                list_push(&worker->out, reply);
        }
        LeaveCriticalSection(&worker->lock);
    }
    list_free_all(&worker->taken);
    ToriMem_CapEnterThread(cap);
    ToriPlatform_WorkerHost_Free(host);
    ToriMem_CapEnterThread(NULL);
    t_worker_out = NULL;
    ToriMem_ThreadExit();
    return 0;
}

struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes)
{
    struct Platform_Worker* worker;
    uintptr_t thread;

    worker = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*worker));
    assert(worker);
    worker->heap_bytes = heap_bytes;
    InitializeCriticalSection(&worker->lock);
    worker->wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    if( !worker->wake )
    {
        DeleteCriticalSection(&worker->lock);
        ToriMem_Free(ToriMem_Net(), worker);
        return NULL;
    }
    worker->share_done = CreateEventA(NULL, FALSE, FALSE, NULL);
    assert(worker->share_done);
    worker->state = PLATFORM_WORKER_READY;
    /* A RESERVATION, not a commit: a stack size handed to CreateThread /
     * _beginthreadex is committed up front unless this flag says otherwise --
     * 4 MB of private bytes for a stack that rarely goes past a few hundred KB. */
    thread = _beginthreadex(
        NULL, NATIVE_WORKER_STACK_BYTES, worker_main, worker, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if( thread == 0 )
    {
        CloseHandle(worker->share_done);
        CloseHandle(worker->wake);
        DeleteCriticalSection(&worker->lock);
        ToriMem_Free(ToriMem_Net(), worker);
        return NULL;
    }
    worker->thread = (HANDLE)thread;
    return worker;
}

void
Platform_Worker_Post(
    struct Platform_Worker* worker,
    struct TaskWire* wire,
    int size)
{
    assert(worker);
    assert(wire);
    assert(size == (int)sizeof(*wire) + wire->size);
    (void)size;
    EnterCriticalSection(&worker->lock);
    if( worker->killed )
    {
        /* A dead worker reads nothing. */
        LeaveCriticalSection(&worker->lock);
        TaskWire_Free(wire);
        return;
    }
    list_push(&worker->in, wire);
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
}

struct TaskWire*
Platform_Worker_Take(struct Platform_Worker* worker)
{
    struct TaskWire* wire = NULL;

    assert(worker);
    EnterCriticalSection(&worker->lock);
    if( worker->out.count > 0 )
    {
        wire = worker->out.items[0];
        memmove(worker->out.items, worker->out.items + 1, (size_t)(worker->out.count - 1) * sizeof(*worker->out.items));
        worker->out.count--;
    }
    LeaveCriticalSection(&worker->lock);
    return wire;
}

int
Platform_Worker_State(struct Platform_Worker const* worker)
{
    struct Platform_Worker* w = (struct Platform_Worker*)worker;
    int state;

    assert(worker);
    EnterCriticalSection(&w->lock);
    state = w->state;
    /* A thread that ended without being asked to (a crash the CRT let it
     * return from) is a dead worker. */
    if( state != PLATFORM_WORKER_DEAD && !w->stop && WaitForSingleObject(w->thread, 0) == WAIT_OBJECT_0 )
        state = w->state = PLATFORM_WORKER_DEAD;
    LeaveCriticalSection(&w->lock);
    return state;
}

void
Platform_Worker_Kill(struct Platform_Worker* worker)
{
    assert(worker);
    EnterCriticalSection(&worker->lock);
    worker->killed = 1;
    worker->state = PLATFORM_WORKER_DEAD;
    /* What it would have answered is gone with it. */
    list_free_all(&worker->out);
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
}

void
Platform_Worker_Stop(struct Platform_Worker* worker)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !worker )
        return;
    EnterCriticalSection(&worker->lock);
    worker->stop = 1;
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
    WaitForSingleObject(worker->thread, INFINITE);
    CloseHandle(worker->thread);
    CloseHandle(worker->share_done);
    CloseHandle(worker->wake);
    list_free_all(&worker->in);
    list_free_all(&worker->out);
    DeleteCriticalSection(&worker->lock);
    ToriMem_Free(ToriMem_Net(), worker);
}

/* ---- platform_worker_share.h --------------------------------------------- */

void
Platform_WorkerShare_Open(
    struct Platform_Worker* worker,
    void (*work)(void* argument),
    void* argument)
{
    assert(worker);
    assert(work);
    EnterCriticalSection(&worker->lock);
    assert(!worker->share_work);
    assert(!worker->share_inside);
    worker->share_work = work;
    worker->share_argument = argument;
    worker->share_came = 0;
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
}

int
Platform_WorkerShare_Close(struct Platform_Worker* worker)
{
    int came;
    int wait;

    assert(worker);
    EnterCriticalSection(&worker->lock);
    worker->share_work = NULL;
    came = worker->share_came;
    wait = worker->share_inside;
    worker->share_waited = wait;
    LeaveCriticalSection(&worker->lock);
    if( wait )
        WaitForSingleObject(worker->share_done, INFINITE);
    return came;
}

void
Platform_WorkerShare_Yield(void)
{
    if( !SwitchToThread() )
        Sleep(0);
}
