#include "task/workers/task_carrier_platform.h"

#include "task/task_clock.h"
#include "task/task_loop.h"
#include "task/task_wire.h"
#include "task/kinds/task_kinds.h"
#include "library/cache_library.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker.h"
#include "platform/platform_worker_thread.h"

#include <assert.h>

/* What the worker keeps of the cache with no task using it: the setups and
 * tables that task after task asks for. */
#define WORKER_ARCHIVE_BYTES ((size_t)1024 * 1024)

/* ---- a message as a block ------------------------------------------------ */

/* What is written in a parcel's headroom. */
struct Carried
{
    /* The platform's; `code` 1: the message has a parcel, 0: the block is
     * only there to carry it. */
    struct TaskWire wire;
    struct TaskMsg msg;
};

_Static_assert(sizeof(struct Carried) <= TASK_PARCEL_HEADROOM, "a message fits the headroom");

static struct TaskWire*
wrap(struct TaskMsg msg)
{
    struct TaskLayout const nothing = { 0 };
    int const has_parcel = msg.parcel != NULL;
    struct Carried* carried;
    size_t bytes;

    carried = TaskParcel_ToBlock(has_parcel ? msg.parcel : TaskParcel_New(&nothing), &bytes);
    msg.parcel = NULL;
    carried->wire = (struct TaskWire){ .what = 1,
        .code = has_parcel,
        .size = (int32_t)(bytes - sizeof(carried->wire)),
        .channel = TORIPLATFORM_WORKER_CHANNEL_TASKS };
    carried->msg = msg;
    return &carried->wire;
}

static struct TaskMsg
unwrap(struct TaskWire* wire)
{
    struct Carried const* const carried = (struct Carried const*)wire;
    int const has_parcel = wire->code;
    struct TaskMsg msg = carried->msg;
    struct TaskParcel* const parcel = TaskParcel_FromBlock(wire, sizeof(*wire) + (size_t)wire->size);

    if( has_parcel )
        msg.parcel = parcel;
    else
        TaskParcel_Free(parcel);
    return msg;
}

/* ---- the game thread's end ------------------------------------------------ */

struct PlatformCarrier
{
    struct TaskCarrier carrier;
    struct ToriPlatform_WorkerThread* thread;
};

static void
carrier_send(
    struct TaskCarrier* carrier,
    struct TaskMsg msg)
{
    struct ToriPlatform_WorkerThread* const thread = ((struct PlatformCarrier*)carrier)->thread;

    assert(msg.loop == 1);
    /* It died since it was looked at: `alive` says so from here on. */
    if( !ToriPlatform_WorkerThread_Worker(thread, NULL) )
        TaskParcel_Free(msg.parcel);
    else
        ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_TASKS, wrap(msg));
}

static int
carrier_take(
    struct TaskCarrier* carrier,
    int* loop,
    struct TaskMsg* msg)
{
    struct TaskWire* const wire =
        ToriPlatform_WorkerThread_Take(((struct PlatformCarrier*)carrier)->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS);

    if( !wire )
        return 0;
    /* What it made may be kept here for the session: a sound is. */
    ToriMem_HandoverTaken(wire);
    *loop = 1;
    *msg = unwrap(wire);
    return 1;
}

static int
carrier_alive(
    struct TaskCarrier* carrier,
    int loop)
{
    struct ToriPlatform_WorkerThread* const thread = ((struct PlatformCarrier*)carrier)->thread;

    assert(loop == 1);
    (void)loop;
    /* Asking for its state is what finds it dead. */
    return ToriPlatform_WorkerThread_State(thread) != PLATFORM_WORKER_DEAD && !ToriPlatform_WorkerThread_Lost(thread);
}

struct TaskCarrier*
TaskCarrierPlatform_New(struct ToriPlatform_WorkerThread* thread)
{
    struct PlatformCarrier* self;

    assert(thread);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->carrier = (struct TaskCarrier){ 1, carrier_send, carrier_take, carrier_alive };
    self->thread = thread;
    return &self->carrier;
}

void
TaskCarrierPlatform_Free(struct TaskCarrier* carrier)
{
    ToriMem_Free(ToriMem_Assets(), carrier);
}

/* ---- the worker's end ----------------------------------------------------- */

/* The loop, its library, and what is for the client. */
struct WorkerEnd
{
    struct TaskLoop loop;
    struct CacheLibrary* library;
    struct TaskPort to_client;
};

/* Each message to where it goes, until there is none. */
static void
worker_route(struct WorkerEnd* self)
{
    struct TaskMsg msg;
    void* records;
    int moved;

    do
    {
        moved = 0;
        while( TaskPort_Take(&self->loop.out, &msg) )
        {
            moved = 1;
            if( msg.type == TASK_MSG_NEED || msg.type == TASK_MSG_LET_GO )
                CacheLibrary_Take(self->library, msg, NULL);
            else
                TaskPort_Put(&self->to_client, msg);
        }
        while( CacheLibrary_NextHave(self->library, &msg, &records) )
        {
            moved = 1;
            self->loop.library = records;
            TaskLoop_Take(&self->loop, msg);
        }
        while( CacheLibrary_NextNeed(self->library, &msg) )
            TaskPort_Put(&self->to_client, msg);
    } while( moved );
}

static void*
subsystem_start(void)
{
    struct WorkerEnd* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    TaskLoop_Init(&self->loop, TaskKinds(), TASK_KIND_COUNT, WORKER_ARCHIVE_BYTES);
    self->loop.away = 1;
    self->library = CacheLibrary_NewWorker();
    return self;
}

static void
subsystem_stop(void* state)
{
    struct WorkerEnd* const self = state;

    TaskLoop_Clear(&self->loop);
    CacheLibrary_Free(self->library);
    TaskPort_Clear(&self->to_client);
    ToriMem_Free(ToriMem_Assets(), self);
}

static void
subsystem_message(
    void* state,
    struct TaskWire* wire)
{
    struct WorkerEnd* const self = state;
    struct TaskMsg const msg = unwrap(wire);

    if( msg.type == TASK_MSG_HAVE )
        CacheLibrary_Take(self->library, msg, NULL);
    else
    {
        if( msg.type == TASK_MSG_FORGET && msg.key == 0u )
            CacheLibrary_Forget(self->library);
        TaskLoop_Take(&self->loop, msg);
    }
    worker_route(self);
}

static int
subsystem_turn(
    void* state,
    uint64_t slice_us)
{
    struct WorkerEnd* const self = state;
    uint64_t const end_us = TaskClock_NowUs() + slice_us;
    struct TaskRun* run;
    int loads;

    do
    {
        loads = CacheLibrary_Step(self->library, end_us);
        worker_route(self);
        while( (run = TaskLoop_Next(&self->loop, 0, 0)) )
        {
            TaskLoop_Step(&self->loop, run);
            worker_route(self);
            if( TaskClock_NowUs() >= end_us )
                return 1;
        }
        /* What a unit needed may be read at once. */
        loads |= CacheLibrary_Step(self->library, end_us);
        worker_route(self);
    } while( (loads || TaskLoop_Next(&self->loop, 0, 0)) && TaskClock_NowUs() < end_us );
    return loads || TaskLoop_Next(&self->loop, 0, 0) != NULL;
}

static struct TaskWire*
subsystem_take_reply(void* state)
{
    struct TaskMsg msg;

    if( !TaskPort_Take(&((struct WorkerEnd*)state)->to_client, &msg) )
        return NULL;
    /* What this loop still holds, its archive for one, is copied. */
    if( msg.parcel && msg.parcel->holders > 1u )
    {
        struct TaskParcel* const mine = TaskParcel_Copy(msg.parcel);

        TaskParcel_Free(msg.parcel);
        msg.parcel = mine;
    }
    return wrap(msg);
}

struct TaskWorkerCounts
TaskCarrierPlatform_WorkerCounts(void const* state)
{
    struct WorkerEnd const* const self = state;
    struct TaskWorkerCounts counts = { .tasks = self->loop.runs.count };

    CacheLibrary_StoreCounts(self->library, &counts.reads, &counts.not_resident);
    return counts;
}

struct ToriPlatform_WorkerSubsystem const TaskWorker_Subsystem = {
    .name = "tasks",
    .channel = TORIPLATFORM_WORKER_CHANNEL_TASKS,
    .start = subsystem_start,
    .stop = subsystem_stop,
    .message = subsystem_message,
    .turn = subsystem_turn,
    .take_reply = subsystem_take_reply,
};
