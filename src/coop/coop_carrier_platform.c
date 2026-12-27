#include "coop/coop_carrier_platform.h"

#include "coop/coop_loop.h"
#include "coop/kinds/coop_kinds.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"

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
    struct TaskWorker_Wire wire;
    struct CoopMsg msg;
};

_Static_assert(sizeof(struct Carried) <= COOP_PARCEL_HEADROOM, "a message fits the headroom");

static struct TaskWorker_Wire*
wrap(struct CoopMsg msg)
{
    struct CoopLayout const nothing = { 0 };
    int const has_parcel = msg.parcel != NULL;
    struct Carried* carried;
    size_t bytes;

    carried = CoopParcel_ToBlock(has_parcel ? msg.parcel : CoopParcel_New(&nothing), &bytes);
    msg.parcel = NULL;
    carried->wire = (struct TaskWorker_Wire){ .what = 1,
        .code = has_parcel,
        .size = (int32_t)(bytes - sizeof(carried->wire)),
        .channel = TORIPLATFORM_WORKER_CHANNEL_COOP };
    carried->msg = msg;
    return &carried->wire;
}

static struct CoopMsg
unwrap(struct TaskWorker_Wire* wire)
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
    /* It would not start, or died: `alive` says so from here on. */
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
    struct TaskWorker_Wire* const wire =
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

static void*
subsystem_start(void)
{
    struct CoopLoop* const loop = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*loop));

    assert(loop);
    CoopLoop_Init(loop, Coop_Kinds(), COOP_KIND_COUNT, WORKER_ARCHIVE_BYTES);
    return loop;
}

static void
subsystem_stop(void* state)
{
    CoopLoop_Clear(state);
    ToriMem_Free(ToriMem_Assets(), state);
}

static void
subsystem_message(
    void* state,
    struct TaskWorker_Wire* wire)
{
    CoopLoop_Take(state, unwrap(wire));
}

static int
subsystem_turn(
    void* state,
    uint64_t slice_us)
{
    struct CoopLoop* const loop = state;
    struct CoopRun* run = CoopLoop_Next(loop, 0, 0);
    uint64_t end_us;

    if( !run )
        return 0;
    end_us = TaskWorker_NowUs() + slice_us;
    do
    {
        CoopLoop_Step(loop, run);
        run = CoopLoop_Next(loop, 0, 0);
    } while( run && TaskWorker_NowUs() < end_us );
    return run != NULL;
}

static struct TaskWorker_Wire*
subsystem_take_reply(void* state)
{
    struct CoopMsg msg;

    if( !CoopPort_Take(&((struct CoopLoop*)state)->out, &msg) )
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

struct ToriPlatform_WorkerSubsystem const CoopWorker_Subsystem = {
    .name = "coop",
    .channel = TORIPLATFORM_WORKER_CHANNEL_COOP,
    .start = subsystem_start,
    .stop = subsystem_stop,
    .message = subsystem_message,
    .turn = subsystem_turn,
    .take_reply = subsystem_take_reply,
};
