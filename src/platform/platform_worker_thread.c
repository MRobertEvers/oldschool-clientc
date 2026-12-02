/*
 * The worker thread, the game thread's end: one platform thread shared by
 * channels. See platform_worker_thread.h (what the thread is, its channels,
 * who may send on each).
 *
 * The thread itself is the platform's (Platform_Worker_*: a pthread, a Win32
 * thread, a Web Worker); this keeps which channels hold it, starts it for the
 * first and stops it after the last, and sorts the blocks it sends back into
 * one queue per channel, in the order they came.
 */
#include "platform/platform_worker_thread.h"

#include "mem/torirs_mem.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <string.h>

struct WorkerThreadQueue
{
    struct TaskWorker_Wire** items;
    int head;
    int count;
    int cap;
};

struct ToriPlatform_WorkerThread
{
    struct Platform_Worker* worker;
    uint32_t generation;
    int held[TORIPLATFORM_WORKER_CHANNEL_COUNT];
    struct WorkerThreadQueue inbox[TORIPLATFORM_WORKER_CHANNEL_COUNT];
    int budget_asked;
    struct Platform_WorkerBudget budget;
    /* Died (or could not start): never started again this session. */
    int lost;
    int allowed;
};

static void
queue_push(
    struct WorkerThreadQueue* q,
    struct TaskWorker_Wire* wire)
{
    if( q->head + q->count == q->cap )
    {
        if( q->head > 0 )
        {
            memmove(q->items, q->items + q->head, (size_t)q->count * sizeof(*q->items));
            q->head = 0;
        }
        if( q->count == q->cap )
        {
            q->cap = q->cap ? q->cap * 2 : 16;
            q->items = ToriMem_Realloc(ToriMem_Net(), q->items, (size_t)q->cap * sizeof(*q->items));
            assert(q->items);
        }
    }
    q->items[q->head + q->count++] = wire;
}

static struct TaskWorker_Wire*
queue_pop(struct WorkerThreadQueue* q)
{
    struct TaskWorker_Wire* wire;

    if( q->count == 0 )
        return NULL;
    wire = q->items[q->head++];
    q->count--;
    if( q->count == 0 )
        q->head = 0;
    return wire;
}

static void
queue_free(struct WorkerThreadQueue* q)
{
    struct TaskWorker_Wire* wire;

    while( (wire = queue_pop(q)) )
        ToriMem_Free(ToriMem_Net(), wire);
    ToriMem_Free(ToriMem_Net(), q->items);
    memset(q, 0, sizeof(*q));
}

struct ToriPlatform_WorkerThread*
ToriPlatform_WorkerThread_New(void)
{
    struct ToriPlatform_WorkerThread* thread = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*thread));

    assert(thread);
    thread->allowed = 1;
    return thread;
}

static void
thread_stop(struct ToriPlatform_WorkerThread* thread)
{
    if( !thread->worker )
        return;
    Platform_Worker_Stop(thread->worker);
    thread->worker = NULL;
    for( int c = 0; c < TORIPLATFORM_WORKER_CHANNEL_COUNT; c++ )
        queue_free(&thread->inbox[c]);
}

void
ToriPlatform_WorkerThread_Free(struct ToriPlatform_WorkerThread* thread)
{
    if( !thread )
        return;
    thread_stop(thread);
    ToriMem_Free(ToriMem_Net(), thread);
}

struct Platform_WorkerBudget const*
ToriPlatform_WorkerThread_Budget(struct ToriPlatform_WorkerThread* thread)
{
    assert(thread);
    if( !thread->budget_asked )
    {
        Platform_Worker_Budget(&thread->budget);
        thread->budget_asked = 1;
    }
    return &thread->budget;
}

struct Platform_Worker*
ToriPlatform_WorkerThread_Acquire(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    uint32_t* generation)
{
    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    if( thread->lost || ToriPlatform_WorkerThread_Budget(thread)->workers <= 0 )
        return NULL;
    if( !thread->worker )
    {
        /* The statics a worker half reads are made here, on the game thread,
         * before the thread exists (taskworker.h). */
        TaskWorker_PrepareStatics();
        thread->worker = Platform_Worker_Start(thread->budget.heap_bytes);
        if( !thread->worker )
        {
            thread->lost = 1;
            return NULL;
        }
        thread->generation++;
    }
    thread->held[channel] = 1;
    if( generation )
        *generation = thread->generation;
    return thread->worker;
}

void
ToriPlatform_WorkerThread_Release(
    struct ToriPlatform_WorkerThread* thread,
    int channel)
{
    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    thread->held[channel] = 0;
    /* What it sent this channel and was not taken goes with the hold. */
    queue_free(&thread->inbox[channel]);
    for( int c = 0; c < TORIPLATFORM_WORKER_CHANNEL_COUNT; c++ )
        if( thread->held[c] )
            return;
    thread_stop(thread);
}

int
ToriPlatform_WorkerThread_Held(
    struct ToriPlatform_WorkerThread const* thread,
    int channel)
{
    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    return thread->held[channel] && thread->worker != NULL;
}

void
ToriPlatform_WorkerThread_Post(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    struct TaskWorker_Wire* wire)
{
    assert(thread);
    assert(wire);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    assert(thread->worker);
    assert(thread->held[channel]);
    wire->channel = channel;
    Platform_Worker_Post(thread->worker, wire, (int)sizeof(*wire) + wire->size);
}

struct TaskWorker_Wire*
ToriPlatform_WorkerThread_Take(
    struct ToriPlatform_WorkerThread* thread,
    int channel)
{
    struct TaskWorker_Wire* wire;

    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    if( !thread->worker )
        return NULL;
    while( (wire = Platform_Worker_Take(thread->worker)) )
    {
        assert(wire->channel >= 0);
        assert(wire->channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
        /* A channel that let go of the thread gets nothing more. */
        if( !thread->held[wire->channel] )
            ToriMem_Free(ToriMem_Net(), wire);
        else
            queue_push(&thread->inbox[wire->channel], wire);
    }
    return queue_pop(&thread->inbox[channel]);
}

int
ToriPlatform_WorkerThread_State(struct ToriPlatform_WorkerThread* thread)
{
    int state;

    assert(thread);
    if( !thread->worker )
        return TORIPLATFORM_WORKER_THREAD_NONE;
    state = Platform_Worker_State(thread->worker);
    if( state == PLATFORM_WORKER_DEAD )
        thread->lost = 1;
    return state;
}

int
ToriPlatform_WorkerThread_Lost(struct ToriPlatform_WorkerThread const* thread)
{
    assert(thread);
    return thread->lost;
}

void
ToriPlatform_WorkerThread_Kill(struct ToriPlatform_WorkerThread* thread)
{
    assert(thread);
    assert(thread->worker);
    Platform_Worker_Kill(thread->worker);
}

void
ToriPlatform_WorkerThread_SetAllowed(
    struct ToriPlatform_WorkerThread* thread,
    int allowed)
{
    assert(thread);
    thread->allowed = allowed ? 1 : 0;
}

int
ToriPlatform_WorkerThread_Allowed(struct ToriPlatform_WorkerThread const* thread)
{
    assert(thread);
    return thread->allowed;
}
