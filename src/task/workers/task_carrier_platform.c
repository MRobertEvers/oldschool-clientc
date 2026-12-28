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
    struct CoopWire wire;
    struct CoopMsg msg;
};

_Static_assert(sizeof(struct Carried) <= COOP_PARCEL_HEADROOM, "a message fits the headroom");

static struct CoopWire*
wrap(struct CoopMsg msg)
{
    struct CoopLayout const nothing = { 0 };
    int const has_parcel = msg.parcel != NULL;
    struct Carried* carried;
    size_t bytes;

    carried = CoopParcel_ToBlock(has_parcel ? msg.parcel : CoopParcel_New(&nothing), &bytes);
    msg.parcel = NULL;
    carried->wire = (struct CoopWire){ .what = 1,
        .code = has_parcel,
        .size = (int32_t)(bytes - sizeof(carried->wire)),
        .channel = TORIPLATFORM_WORKER_CHANNEL_COOP };
    carried->msg = msg;
    return &carried->wire;
}

static struct CoopMsg
unwrap(struct CoopWire* wire)
{
    struct Carried const* const carried = (struct Carried const*)wire;
    int const has_parcel = wire->code;
    struct CoopMsg msg = carried->msg;
    struct CoopParcel* const parcel = CoopParcel_FromBlock(wire, sizeof(*wire) + (size_t)wire->size);

    if( has_parcel )
        msg.parcel = parcel;
    else
        CoopParcel_Free(parcel);
    return msg;
}

/* ---- the game thread's end ------------------------------------------------ */

struct PlatformCarrier
{
    struct CoopCarrier carrier;
    struct ToriPlatform_WorkerThread* thread;
};

static void
carrier_send(
    struct CoopCarrier* carrier,
    struct CoopMsg msg)
{
    struct ToriPlatform_WorkerThread* const thread = ((struct PlatformCarrier*)carrier)->thread;

    assert(msg.loop == 1);
    /* It died since it was looked at: `alive` says so from here on. */
    if( !ToriPlatform_WorkerThread_Worker(thread, NULL) )
        CoopParcel_Free(msg.parcel);
    else
        ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_COOP, wrap(msg));
}

static int
carrier_take(
    struct CoopCarrier* carrier,
    int* loop,
    struct CoopMsg* msg)
{
    struct CoopWire* const wire =
        ToriPlatform_WorkerThread_Take(((struct PlatformCarrier*)carrier)->thread, TORIPLATFORM_WORKER_CHANNEL_COOP);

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
    struct CoopCarrier* carrier,
    int loop)
{
    struct ToriPlatform_WorkerThread* const thread = ((struct PlatformCarrier*)carrier)->thread;

    assert(loop == 1);
    (void)loop;
    /* Asking for its state is what finds it dead. */
    return ToriPlatform_WorkerThread_State(thread) != PLATFORM_WORKER_DEAD && !ToriPlatform_WorkerThread_Lost(thread);
}

struct CoopCarrier*
CoopCarrierPlatform_New(struct ToriPlatform_WorkerThread* thread)
{
    struct PlatformCarrier* self;

    assert(thread);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->carrier = (struct CoopCarrier){ 1, carrier_send, carrier_take, carrier_alive };
    self->thread = thread;
    return &self->carrier;
}

void
CoopCarrierPlatform_Free(struct CoopCarrier* carrier)
{
    ToriMem_Free(ToriMem_Assets(), carrier);
}

/* ---- the worker's end ----------------------------------------------------- */

/* The loop, its library, and what is for the client. */
struct WorkerEnd
{
    struct CoopLoop loop;
    struct CacheLibrary* library;
    struct CoopPort to_client;
};

/* Each message to where it goes, until there is none. */
static void
worker_route(struct WorkerEnd* self)
{
    struct CoopMsg msg;
    void* records;
    int moved;

    do
    {
        moved = 0;
        while( CoopPort_Take(&self->loop.out, &msg) )
        {
            moved = 1;
            if( msg.type == COOP_MSG_NEED || msg.type == COOP_MSG_LET_GO )
                CacheLibrary_Take(self->library, msg, NULL);
            else
                CoopPort_Put(&self->to_client, msg);
        }
        while( CacheLibrary_NextHave(self->library, &msg, &records) )
        {
            moved = 1;
            self->loop.library = records;
            CoopLoop_Take(&self->loop, msg);
        }
        while( CacheLibrary_NextNeed(self->library, &msg) )
            CoopPort_Put(&self->to_client, msg);
    } while( moved );
}

static void*
subsystem_start(void)
{
    struct WorkerEnd* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    CoopLoop_Init(&self->loop, Coop_Kinds(), COOP_KIND_COUNT, WORKER_ARCHIVE_BYTES);
    self->loop.away = 1;
    self->library = CacheLibrary_NewWorker();
    return self;
}

static void
subsystem_stop(void* state)
{
    struct WorkerEnd* const self = state;

    CoopLoop_Clear(&self->loop);
    CacheLibrary_Free(self->library);
    CoopPort_Clear(&self->to_client);
    ToriMem_Free(ToriMem_Assets(), self);
}

static void
subsystem_message(
    void* state,
    struct CoopWire* wire)
{
    struct WorkerEnd* const self = state;
    struct CoopMsg const msg = unwrap(wire);

    if( msg.type == COOP_MSG_HAVE )
        CacheLibrary_Take(self->library, msg, NULL);
    else
    {
        if( msg.type == COOP_MSG_FORGET && msg.key == 0u )
            CacheLibrary_Forget(self->library);
        CoopLoop_Take(&self->loop, msg);
    }
    worker_route(self);
}

static int
subsystem_turn(
    void* state,
    uint64_t slice_us)
{
    struct WorkerEnd* const self = state;
    uint64_t const end_us = CoopClock_NowUs() + slice_us;
    struct CoopRun* run;
    int loads;

    do
    {
        loads = CacheLibrary_Step(self->library, end_us);
        worker_route(self);
        while( (run = CoopLoop_Next(&self->loop, 0, 0)) )
        {
            CoopLoop_Step(&self->loop, run);
            worker_route(self);
            if( CoopClock_NowUs() >= end_us )
                return 1;
        }
        /* What a unit needed may be read at once. */
        loads |= CacheLibrary_Step(self->library, end_us);
        worker_route(self);
    } while( (loads || CoopLoop_Next(&self->loop, 0, 0)) && CoopClock_NowUs() < end_us );
    return loads || CoopLoop_Next(&self->loop, 0, 0) != NULL;
}

static struct CoopWire*
subsystem_take_reply(void* state)
{
    struct CoopMsg msg;

    if( !CoopPort_Take(&((struct WorkerEnd*)state)->to_client, &msg) )
        return NULL;
    /* What this loop still holds, its archive for one, is copied. */
    if( msg.parcel && msg.parcel->holders > 1u )
    {
        struct CoopParcel* const mine = CoopParcel_Copy(msg.parcel);

        CoopParcel_Free(msg.parcel);
        msg.parcel = mine;
    }
    return wrap(msg);
}

struct CoopWorkerCounts
CoopCarrierPlatform_WorkerCounts(void const* state)
{
    struct WorkerEnd const* const self = state;
    struct CoopWorkerCounts counts = { .tasks = self->loop.runs.count };

    CacheLibrary_StoreCounts(self->library, &counts.reads, &counts.not_resident);
    return counts;
}

struct ToriPlatform_WorkerSubsystem const CoopWorker_Subsystem = {
    .name = "coop",
    .channel = TORIPLATFORM_WORKER_CHANNEL_COOP,
    .start = subsystem_start,
    .stop = subsystem_stop,
    .message = subsystem_message,
    .turn = subsystem_turn,
    .take_reply = subsystem_take_reply,
};
