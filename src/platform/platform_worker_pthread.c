/*
 * A worker as a native thread (macOS, Linux, Android). See platform_worker.h.
 *
 * One pthread hosting one worker program (TaskWorker_Program). Two lists of
 * blocks under one mutex: the game thread appends to `in` and takes from
 * `out`, the worker the reverse. The game thread never waits on the worker
 * for more than the append it is making; the worker sleeps on the condition
 * variable while it has no message and no half that can run.
 */
#include "platform/platform_worker.h"

#include "taskworker/taskworker.h"

#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Room a native worker is admitted to: it shares the process heap, so this
 * is a bound on what its open conversations may need at once, not a
 * reservation: a quarter of the device's memory, between 64 MB and 1 GB. A
 * 2 GB phone admits 512 MB, a desktop 1 GB. (It was a flat 64 MB while the
 * sound render, 4 MB a conversation, was the only pair.) */
#define NATIVE_WORKER_HEAP_MIN ((size_t)64u * 1024u * 1024u)
#define NATIVE_WORKER_HEAP_MAX ((size_t)1024u * 1024u * 1024u)

static size_t
native_worker_heap_bytes(void)
{
    long const pages = sysconf(_SC_PHYS_PAGES);
    long const page = sysconf(_SC_PAGESIZE);
    char const* env = getenv("TORIRS_WORKER_HEAP_MB");
    size_t bytes;

    if( env && env[0] )
        return (size_t)atol(env) << 20;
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
    struct TaskWorker_Wire** items;
    int count;
    int cap;
};

struct Platform_Worker
{
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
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
    long cores = sysconf(_SC_NPROCESSORS_ONLN);

    assert(out);
    memset(out, 0, sizeof(*out));
    /* A single core has nothing to spare. */
    out->workers = cores >= 2 ? 1 : 0;
    if( env && env[0] )
        out->workers = atoi(env) > 0 ? 1 : 0;
    out->heap_bytes = native_worker_heap_bytes();
}

static void*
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

        pthread_mutex_lock(&worker->lock);
        while( !worker->stop && !worker->killed && worker->in.count == 0 && !busy )
            pthread_cond_wait(&worker->wake, &worker->lock);
        if( worker->stop || worker->killed )
        {
            pthread_mutex_unlock(&worker->lock);
            break;
        }
        /* Swap the inbox out: what arrives while it works waits for the next
         * round. */
        {
            struct WireList swap = worker->in;

            worker->in = taken;
            taken = swap;
        }
        pthread_mutex_unlock(&worker->lock);

        for( int i = 0; i < taken.count; i++ )
            TaskWorker_ProgramMessage(program, taken.items[i]);
        taken.count = 0;

        busy = TaskWorker_ProgramTurn(program, TASKWORKER_TURN_SLICE_US);

        pthread_mutex_lock(&worker->lock);
        while( (reply = TaskWorker_ProgramTakeReply(program)) )
            list_push(&worker->out, reply);
        pthread_mutex_unlock(&worker->lock);
    }
    list_free_all(&taken);
    TaskWorker_ProgramFree(program);
    return NULL;
}

struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes)
{
    struct Platform_Worker* worker;
    pthread_attr_t attr;

    (void)heap_bytes;
    worker = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*worker));
    assert(worker);
    pthread_mutex_init(&worker->lock, NULL);
    pthread_cond_init(&worker->wake, NULL);
    worker->state = PLATFORM_WORKER_READY;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, NATIVE_WORKER_STACK_BYTES);
    if( pthread_create(&worker->thread, &attr, worker_main, worker) != 0 )
    {
        pthread_attr_destroy(&attr);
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
    struct TaskWorker_Wire* wire,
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
        ToriMem_Free(ToriMem_Net(), wire);
        return;
    }
    list_push(&worker->in, wire);
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
}

struct TaskWorker_Wire*
Platform_Worker_Take(struct Platform_Worker* worker)
{
    struct TaskWorker_Wire* wire = NULL;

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
    if( !worker )
        return;
    pthread_mutex_lock(&worker->lock);
    worker->stop = 1;
    pthread_cond_signal(&worker->wake);
    pthread_mutex_unlock(&worker->lock);
    pthread_join(worker->thread, NULL);
    list_free_all(&worker->in);
    list_free_all(&worker->out);
    pthread_cond_destroy(&worker->wake);
    pthread_mutex_destroy(&worker->lock);
    ToriMem_Free(ToriMem_Net(), worker);
}
