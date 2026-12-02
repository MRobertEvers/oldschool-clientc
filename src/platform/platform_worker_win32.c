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
 * Nothing the worker touches is the game thread's: its own program, its own
 * store handles (taskworker_store_native.c), blocks that change owner under
 * the lock.
 */
#include "platform/platform_worker.h"

#include "taskworker/taskworker.h"

#include <assert.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* As the pthread lane: a bound on the open conversations, not a
 * reservation -- a quarter of physical memory, 64 MB .. 1 GB (256 MB at most
 * in a 32-bit process, whose address space is the tighter limit). */
static size_t
native_worker_heap_bytes(void)
{
    MEMORYSTATUSEX status;
    char const* env = getenv("TORIRS_WORKER_HEAP_MB");
    size_t const min = (size_t)64u << 20;
    size_t const max = sizeof(void*) == 4 ? (size_t)256u << 20 : (size_t)1024u << 20;
    unsigned long long bytes;

    if( env && env[0] )
        return (size_t)atol(env) << 20;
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
    struct TaskWorker_Wire** items;
    int count;
    int cap;
};

struct Platform_Worker
{
    HANDLE thread;
    CRITICAL_SECTION lock;
    HANDLE wake;
    struct WireList in;
    struct WireList out;
    int stop;
    int killed;
    int state;
};

static void
list_push(
    struct WireList* list,
    struct TaskWorker_Wire* wire)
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
        ToriMem_Free(ToriMem_Net(), list->items[i]);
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

static unsigned __stdcall
worker_main(void* arg)
{
    struct Platform_Worker* worker = arg;
    struct TaskWorker_Program* program = TaskWorker_ProgramNew();
    struct WireList taken;
    int busy = 0;

    memset(&taken, 0, sizeof(taken));
    for( ;; )
    {
        struct TaskWorker_Wire* reply;
        int idle;

        EnterCriticalSection(&worker->lock);
        if( worker->stop || worker->killed )
        {
            LeaveCriticalSection(&worker->lock);
            break;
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

            worker->in = taken;
            taken = swap;
        }
        LeaveCriticalSection(&worker->lock);

        for( int i = 0; i < taken.count; i++ )
            TaskWorker_ProgramMessage(program, taken.items[i]);
        taken.count = 0;

        busy = TaskWorker_ProgramTurn(program, TASKWORKER_TURN_SLICE_US);

        EnterCriticalSection(&worker->lock);
        while( (reply = TaskWorker_ProgramTakeReply(program)) )
        {
            if( worker->killed )
                ToriMem_Free(ToriMem_Net(), reply);
            else
                list_push(&worker->out, reply);
        }
        LeaveCriticalSection(&worker->lock);
    }
    list_free_all(&taken);
    TaskWorker_ProgramFree(program);
    return 0;
}

struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes)
{
    struct Platform_Worker* worker;
    uintptr_t thread;

    (void)heap_bytes;
    worker = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*worker));
    assert(worker);
    InitializeCriticalSection(&worker->lock);
    worker->wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    if( !worker->wake )
    {
        DeleteCriticalSection(&worker->lock);
        ToriMem_Free(ToriMem_Net(), worker);
        return NULL;
    }
    worker->state = PLATFORM_WORKER_READY;
    thread = _beginthreadex(NULL, NATIVE_WORKER_STACK_BYTES, worker_main, worker, 0, NULL);
    if( thread == 0 )
    {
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
    struct TaskWorker_Wire* wire,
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
        ToriMem_Free(ToriMem_Net(), wire);
        return;
    }
    list_push(&worker->in, wire);
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
}

struct TaskWorker_Wire*
Platform_Worker_Take(struct Platform_Worker* worker)
{
    struct TaskWorker_Wire* wire = NULL;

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
    if( !worker )
        return;
    EnterCriticalSection(&worker->lock);
    worker->stop = 1;
    LeaveCriticalSection(&worker->lock);
    SetEvent(worker->wake);
    WaitForSingleObject(worker->thread, INFINITE);
    CloseHandle(worker->thread);
    CloseHandle(worker->wake);
    list_free_all(&worker->in);
    list_free_all(&worker->out);
    DeleteCriticalSection(&worker->lock);
    ToriMem_Free(ToriMem_Net(), worker);
}
