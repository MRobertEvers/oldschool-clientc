/*
 * A worker as a native thread (macOS, Linux, Android). See platform_worker.h.
 *
 * One pthread running the worker thread's host (platform_worker_host.c: the
 * IO harness's commands and the sealed tasks, one channel each,
 * platform_worker_thread.h). Two lists of
 * blocks under one mutex: the game thread appends to `in` and takes from
 * `out`, the worker the reverse. The game thread never waits on the worker
 * for more than the append it is making; the worker sleeps on the condition
 * variable while it has no message and nothing that can run.
 */
#include "platform/platform_worker.h"

#include "task/task_wire.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_share.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Room a native worker is admitted to: it shares the process heap, so this
 * is what its tasks may need at once AND the cap its thread's
 * allocations are held to (ToriMem_WorkerCap): a quarter of the device's
 * memory, between 64 MB and PLATFORM_WORKER_HEAP_MAX (128 MB, the owner's
 * limit for the worker on every platform). TORIRS_WORKER_HEAP_MB sets it (a
 * forced smaller limit: admission refuses more), TORIRS_WORKER_CAP_MB sets
 * the cap alone (a forced smaller cap: the worker is lost at it). */
#define NATIVE_WORKER_HEAP_MIN ((size_t)64u * 1024u * 1024u)
#define NATIVE_WORKER_HEAP_MAX PLATFORM_WORKER_HEAP_MAX

static size_t
native_worker_heap_bytes(void)
{
    long const pages = sysconf(_SC_PHYS_PAGES);
    long const page = sysconf(_SC_PAGESIZE);
    char const* env = getenv("TORIRS_WORKER_HEAP_MB");
    size_t bytes;

    if( env && env[0] )
    {
        /* A forced limit: never above the most. */
        bytes = (size_t)atol(env) << 20;
        return bytes < NATIVE_WORKER_HEAP_MAX ? bytes : NATIVE_WORKER_HEAP_MAX;
    }
    if( pages <= 0 || page <= 0 )
        return NATIVE_WORKER_HEAP_MIN;
    bytes = (size_t)pages * (size_t)page / 4u;
    if( bytes < NATIVE_WORKER_HEAP_MIN )
        bytes = NATIVE_WORKER_HEAP_MIN;
    if( bytes > NATIVE_WORKER_HEAP_MAX )
        bytes = NATIVE_WORKER_HEAP_MAX;
    return bytes;
}
/* A sound render's reference-table decode and synth run deeper than the
 * platform's default secondary-thread stack (512 KB on macOS). */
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
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct WireList in;
    struct WireList out;
    /* The worker thread's: the inbox it swapped out (here, not a local of
     * worker_main, so it is whole after the cap's longjmp). */
    struct WireList taken;
    int stop;
    int killed;
    int state;
    /* platform_worker_share.h: what is offered (NULL: nothing), whether the worker is
     * doing it, whether it took it, and the game thread's wait for that. */
    void (*share_work)(void* argument);
    void* share_argument;
    int share_inside;
    int share_came;
    pthread_cond_t share_done;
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
    long cores = sysconf(_SC_NPROCESSORS_ONLN);

    assert(out);
    memset(out, 0, sizeof(*out));
    /* A single core has nothing to spare. */
    out->workers = cores >= 2 ? 1 : 0;
    if( env && env[0] )
        out->workers = atoi(env) > 0 ? 1 : 0;
    out->heap_bytes = native_worker_heap_bytes();
}

/* Where the worker thread's turn is left from when its cap is reached. */
static _Thread_local jmp_buf* t_worker_out;

/* ToriMem_WorkerCap's hook, on the worker thread: the allocation that would
 * pass the cap does not happen; the thread leaves its turn, and dies. */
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

/* The cap a worker thread is held to: its heap, or TORIRS_WORKER_CAP_MB. */
static size_t
worker_cap_bytes(struct Platform_Worker const* worker)
{
    char const* env = getenv("TORIRS_WORKER_CAP_MB");

    if( env && env[0] )
        return (size_t)atol(env) << 20;
    return worker->heap_bytes;
}

static void*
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
        /* The cap was reached inside a subsystem: its state is mid-step and
         * is not touched again (its memory stays taken until the process
         * ends, at most the cap). The worker is DEAD: what it had is
         * run on the game thread, the session goes on. */
        ToriMem_CapEnterThread(NULL);
        fprintf(stderr, "worker: it reached its %zu MB cap and is lost (%zu MB held)\n",
            ToriMem_WorkerCap()->limit >> 20, ToriMem_CapLive(ToriMem_WorkerCap()) >> 20);
        pthread_mutex_lock(&worker->lock);
        worker->killed = 1;
        worker->state = PLATFORM_WORKER_DEAD;
        pthread_mutex_unlock(&worker->lock);
        /* Its blocks may be a subsystem's now: only the list goes. */
        ToriMem_Free(ToriMem_Net(), worker->taken.items);
        memset(&worker->taken, 0, sizeof(worker->taken));
        t_worker_out = NULL;
        /* This thread's FRAME group goes with it (else the registry keeps a
         * group in freed thread storage, and the process's end walks it). */
        ToriMem_ThreadExit();
        return NULL;
    }
    /* Everything the host allocates is held to the cap; the mailbox's
     * own lists (grown under the lock) are not. */
    ToriMem_CapEnterThread(cap);
    host = ToriPlatform_WorkerHost_New();
    ToriMem_CapEnterThread(NULL);
    for( ;; )
    {
        struct TaskWire* reply;

        pthread_mutex_lock(&worker->lock);
        while( !worker->stop && !worker->killed && worker->in.count == 0 && !busy && !worker->share_work )
            pthread_cond_wait(&worker->wake, &worker->lock);
        if( worker->share_work && !worker->stop && !worker->killed )
        {
            void (*const work)(void* argument) = worker->share_work;
            void* const argument = worker->share_argument;

            /* Taken: once, however long the share stays open. */
            worker->share_work = NULL;
            worker->share_inside = 1;
            worker->share_came = 1;
            pthread_mutex_unlock(&worker->lock);
            work(argument);
            pthread_mutex_lock(&worker->lock);
            worker->share_inside = 0;
            pthread_cond_signal(&worker->share_done);
            pthread_mutex_unlock(&worker->lock);
            continue;
        }
        if( worker->stop || worker->killed )
        {
            pthread_mutex_unlock(&worker->lock);
            break;
        }
        /* Swap the inbox out: what arrives while it works waits for the next
         * round. */
        {
            struct WireList swap = worker->in;

            worker->in = worker->taken;
            worker->taken = swap;
        }
        pthread_mutex_unlock(&worker->lock);

        ToriMem_CapEnterThread(cap);
        for( int i = 0; i < worker->taken.count; i++ )
            ToriPlatform_WorkerHost_Message(host, worker->taken.items[i]);
        worker->taken.count = 0;

        busy = ToriPlatform_WorkerHost_Turn(host);
        ToriMem_CapEnterThread(NULL);

        pthread_mutex_lock(&worker->lock);
        while( (reply = ToriPlatform_WorkerHost_TakeReply(host)) )
            list_push(&worker->out, reply);
        pthread_mutex_unlock(&worker->lock);
    }
    list_free_all(&worker->taken);
    ToriMem_CapEnterThread(cap);
    ToriPlatform_WorkerHost_Free(host);
    ToriMem_CapEnterThread(NULL);
    t_worker_out = NULL;
    ToriMem_ThreadExit();
    return NULL;
}

struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes)
{
    struct Platform_Worker* worker;
    pthread_attr_t attr;

    worker = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*worker));
    assert(worker);
    worker->heap_bytes = heap_bytes;
    pthread_mutex_init(&worker->lock, NULL);
    pthread_cond_init(&worker->wake, NULL);
    pthread_cond_init(&worker->share_done, NULL);
    worker->state = PLATFORM_WORKER_READY;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, NATIVE_WORKER_STACK_BYTES);
    if( pthread_create(&worker->thread, &attr, worker_main, worker) != 0 )
    {
        pthread_attr_destroy(&attr);
        pthread_cond_destroy(&worker->share_done);
        pthread_cond_destroy(&worker->wake);
        pthread_mutex_destroy(&worker->lock);
        ToriMem_Free(ToriMem_Net(), worker);
        return NULL;
    }
    pthread_attr_destroy(&attr);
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
    pthread_mutex_lock(&worker->lock);
    if( worker->killed )
    {
        /* A dead worker reads nothing. */
        pthread_mutex_unlock(&worker->lock);
        TaskWire_Free(wire);
        return;
    }
    list_push(&worker->in, wire);
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
}

struct TaskWire*
Platform_Worker_Take(struct Platform_Worker* worker)
{
    struct TaskWire* wire = NULL;

    assert(worker);
    pthread_mutex_lock(&worker->lock);
    if( worker->out.count > 0 )
    {
        wire = worker->out.items[0];
        memmove(worker->out.items, worker->out.items + 1, (size_t)(worker->out.count - 1) * sizeof(*worker->out.items));
        worker->out.count--;
    }
    pthread_mutex_unlock(&worker->lock);
    return wire;
}

int
Platform_Worker_State(struct Platform_Worker const* worker)
{
    int state;

    assert(worker);
    pthread_mutex_lock((pthread_mutex_t*)&worker->lock);
    state = worker->state;
    pthread_mutex_unlock((pthread_mutex_t*)&worker->lock);
    return state;
}

void
Platform_Worker_Kill(struct Platform_Worker* worker)
{
    assert(worker);
    pthread_mutex_lock(&worker->lock);
    worker->killed = 1;
    worker->state = PLATFORM_WORKER_DEAD;
    /* What it would have answered is gone with it. */
    list_free_all(&worker->out);
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
}

void
Platform_Worker_Stop(struct Platform_Worker* worker)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !worker )
        return;
    pthread_mutex_lock(&worker->lock);
    worker->stop = 1;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
    pthread_join(worker->thread, NULL);
    list_free_all(&worker->in);
    list_free_all(&worker->out);
    pthread_cond_destroy(&worker->share_done);
    pthread_cond_destroy(&worker->wake);
    pthread_mutex_destroy(&worker->lock);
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
    pthread_mutex_lock(&worker->lock);
    assert(!worker->share_work);
    assert(!worker->share_inside);
    worker->share_work = work;
    worker->share_argument = argument;
    worker->share_came = 0;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
}

int
Platform_WorkerShare_Close(struct Platform_Worker* worker)
{
    int came;

    assert(worker);
    pthread_mutex_lock(&worker->lock);
    worker->share_work = NULL;
    while( worker->share_inside )
        pthread_cond_wait(&worker->share_done, &worker->lock);
    came = worker->share_came;
    pthread_mutex_unlock(&worker->lock);
    return came;
}

void
Platform_WorkerShare_Yield(void)
{
    sched_yield();
}
