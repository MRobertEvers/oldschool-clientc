/*
 * The platform's worker thread, the game thread's end. See
 * platform_worker_thread.h (what the platform owns, the subsystems, who may
 * send to each).
 *
 * The thread itself is a platform mailbox (Platform_Worker_*: a pthread, a
 * Win32 thread, a Web Worker). This starts it when startup says so, keeps it
 * for the session, stops it at the end, and sorts the blocks it sends back
 * into one queue per subsystem, in the order they came.
 */
#include "platform/platform_worker_thread.h"

#include "platform/platform_features.h"
#include "platform/platform_worker_share.h"

#include "task/task_wire.h"
#include "task/kinds/task_kinds.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct WorkerThreadQueue
{
    struct TaskWire** items;
    int head;
    int count;
    int cap;
};

struct ToriPlatform_WorkerThread
{
    struct Platform_Worker* worker;
    uint32_t generation;
    struct WorkerThreadQueue inbox[TORIPLATFORM_WORKER_CHANNEL_COUNT];
    int budget_asked;
    struct Platform_WorkerBudget budget;
    /* ToriPlatform_WorkerThread_SetHeapLimit's; 0 = not set (a test's
     * thread, which takes the platform's answer). */
    size_t heap_limit;
    /* By channel: ToriPlatform_WorkerThread_SetHeld. */
    size_t held[TORIPLATFORM_WORKER_CHANNEL_COUNT];
    /* Died (or could not start): never started again this session. */
    int lost;
    int allowed;
    /* Between a Signal and its Join; and whether the thread was offered it. */
    int signalled;
    int offered;
};

static void
queue_push(
    struct WorkerThreadQueue* q,
    struct TaskWire* wire)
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

static struct TaskWire*
queue_pop(struct WorkerThreadQueue* q)
{
    struct TaskWire* wire;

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
    struct TaskWire* wire;

    while( (wire = queue_pop(q)) )
        TaskWire_Free(wire);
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
    assert(!thread->signalled);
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
    if( thread->heap_limit > 0u && thread->budget.heap_bytes > thread->heap_limit )
        thread->budget.heap_bytes = thread->heap_limit;
    return &thread->budget;
}

void
ToriPlatform_WorkerThread_SetHeapLimit(
    struct ToriPlatform_WorkerThread* thread,
    size_t heap_bytes)
{
    assert(thread);
    assert(heap_bytes > 0u);
    assert(heap_bytes <= PLATFORM_WORKER_HEAP_MAX);
    /* The started worker's heap is fixed for the session. */
    assert(!thread->worker);
    thread->heap_limit = heap_bytes;
}

int
ToriPlatform_WorkerThread_Start(struct ToriPlatform_WorkerThread* thread)
{
    assert(thread);
    assert(!thread->worker);
    assert(!thread->lost);
    if( ToriPlatform_WorkerThread_Budget(thread)->workers <= 0 )
        return 0;
    /* The statics a sealed task reads are made here, on the game thread,
     * before the thread exists. */
    TaskKinds_Prepare();
    thread->worker = Platform_Worker_Start(thread->budget.heap_bytes);
    if( !thread->worker )
    {
        thread->lost = 1;
        return 0;
    }
    thread->generation++;
    return 1;
}

int
ToriPlatform_WorkerThread_Running(struct ToriPlatform_WorkerThread const* thread)
{
    assert(thread);
    return thread->worker && !thread->lost;
}

struct Platform_Worker*
ToriPlatform_WorkerThread_Worker(
    struct ToriPlatform_WorkerThread* thread,
    uint32_t* generation)
{
    assert(thread);
    if( !ToriPlatform_WorkerThread_Running(thread) )
        return NULL;
    if( generation )
        *generation = thread->generation;
    return thread->worker;
}

void
ToriPlatform_WorkerThread_Post(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    struct TaskWire* wire)
{
    assert(thread);
    assert(wire);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    assert(thread->worker);
    wire->channel = channel;
    Platform_Worker_Post(thread->worker, wire, TaskWire_TotalSize(wire));
}

struct TaskWire*
ToriPlatform_WorkerThread_Take(
    struct ToriPlatform_WorkerThread* thread,
    int channel)
{
    struct TaskWire* wire;

    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    if( !thread->worker )
        return NULL;
    while( (wire = Platform_Worker_Take(thread->worker)) )
    {
        assert(wire->channel >= 0);
        assert(wire->channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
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
ToriPlatform_WorkerThread_SetHeld(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    size_t bytes)
{
    assert(thread);
    assert(channel >= 0);
    assert(channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
    thread->held[channel] = bytes;
}

size_t
ToriPlatform_WorkerThread_Room(
    struct ToriPlatform_WorkerThread* thread,
    int channel)
{
    size_t const heap_bytes = ToriPlatform_WorkerThread_Budget(thread)->heap_bytes;
    size_t held = 0u;

    for( int c = 0; c < TORIPLATFORM_WORKER_CHANNEL_COUNT; c++ )
        held += c == channel ? 0u : thread->held[c];
    return held < heap_bytes ? heap_bytes - held : 0u;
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

void
ToriPlatform_WorkerThread_Signal(
    struct ToriPlatform_WorkerThread* thread,
    void (*work)(void* argument),
    void* argument)
{
    assert(thread);
    assert(work);
    assert(!thread->signalled);
    assert(!thread->offered);
    assert(ToriPlatform_Features_Here()->worker_abilities & TORIPLATFORM_WORKER_SIGNAL);
    thread->signalled = 1;
    thread->offered = thread->allowed && ToriPlatform_WorkerThread_Running(thread);
    if( thread->offered )
        Platform_WorkerShare_Open(thread->worker, work, argument);
}

int
ToriPlatform_WorkerThread_Join(struct ToriPlatform_WorkerThread* thread)
{
    int came = 0;

    assert(thread);
    assert(thread->signalled);
    if( thread->offered )
        came = Platform_WorkerShare_Close(thread->worker);
    thread->signalled = 0;
    thread->offered = 0;
    return came;
}
