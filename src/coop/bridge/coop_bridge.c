#include "coop/bridge/coop_bridge.h"

#include "cache/rscache_io.h"
#include "coop/coop_carrier_platform.h"
#include "coop/coop_hub.h"
#include "coop/kinds/coop_archive_bytes.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_thread.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

/* What the tasks on this thread may hold together (one is always let in), and
 * the most of the worker's heap that sealed tasks take: the rest is a world
 * rebuild's, which needs 112 of its 128 MB. */
#define ROOM_HERE ((size_t)8 * 1024 * 1024)
#define ROOM_WORKER ((size_t)16 * 1024 * 1024)
/* What this thread keeps of the cache with no task using it: a parsed setup. */
#define ARCHIVE_HERE ((size_t)256 * 1024)

#define OWNER_GAME 0
#define WORKER 1

struct CoopBridge
{
    struct CoopHub hub;
    struct CoopDesk desk;
    struct CoopCarrier* carrier;
    struct ToriPlatform_WorkerThread* thread;
    struct ToriRS_TaskQueue* sliced;
    struct ToriRS_TaskQueue* drained;
    struct ToriRS_TaskQueue* main;
    void (*land)(
        void* user,
        struct CoopLanding const* landing);
    void* land_user;
    /* Who fires a job's wake. */
    struct ToriRS_TriggerOwner owner;
    struct CoopJob* jobs;
    /* The queued task that steps the loop, and the one that lands. */
    struct ToriRS_Task* stepping;
    struct ToriRS_Task* landing;
};

/* A task of the bridge's own. */
struct BridgeTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CoopBridge* bridge;
    uint64_t key;
};

static void
turn(struct CoopBridge* bridge);

static void
add_task(
    struct CoopBridge* bridge,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskVTable* vtable,
    char const* name,
    uint64_t key,
    struct ToriRS_Task** place)
{
    struct BridgeTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = vtable;
    strcpy(self->task.name, name);
    self->bridge = bridge;
    self->key = key;
    PT_INIT(&self->pt);
    if( place )
        *place = &self->task;
    ToriRS_TaskQueue_Add(queue, &self->task);
}

static void
bridge_task_free(struct ToriRS_Task* task)
{
    struct CoopBridge* const bridge = ((struct BridgeTask*)task)->bridge;

    if( bridge->stepping == task )
        bridge->stepping = NULL;
    if( bridge->landing == task )
        bridge->landing = NULL;
    ToriMem_Free(ToriMem_Assets(), task);
}

/* ---- the loop's time ------------------------------------------------------ */

static int
step_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;
    struct CoopRun* run;

    PT_BEGIN(&self->pt);
    while( (run = CoopLoop_Next(&self->bridge->hub.here, 0, 0)) )
    {
        CoopLoop_Step(&self->bridge->hub.here, run);
        turn(self->bridge);
        TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_step_vtable = { .run = step_run, .free = bridge_task_free };

/* ---- the store's reads ---------------------------------------------------- */

static int
fetch_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&self->pt);
    RSCache_IO_Dat2MusicLoad(io, 0, CoopArchiveBytes_KeyTable(self->key), CoopArchiveBytes_KeyArchive(self->key));
    PT_YIELD(&self->pt);
    archive = RSCache_IO_Dat2MusicDecode(io, 0, CoopArchiveBytes_KeyTable(self->key));
    CoopStore_Arrive(&self->bridge->hub.store, self->key, archive ? COOP_OK : COOP_ABSENT,
        archive ? CoopArchiveBytes_New(archive) : NULL);
    RSCache_Dat2DiskArchiveFree(archive);
    turn(self->bridge);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_fetch_vtable = { .run = fetch_run, .free = bridge_task_free };

/* ---- landings -------------------------------------------------------------- */

static int
land_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;
    struct CoopLanding landing;

    (void)io;
    PT_BEGIN(&self->pt);
    while( CoopDesk_Land(&self->bridge->desk, &landing) )
    {
        self->bridge->land(self->bridge->land_user, &landing);
        CoopParcel_Free(landing.parcel);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_land_vtable = { .run = land_run, .free = bridge_task_free };

/* ---- a turn ---------------------------------------------------------------- */

/* Every message to where it goes, and the tasks that they are for made ready:
 * the one place a job's wake is fired. */
static void
turn(struct CoopBridge* bridge)
{
    struct CoopHub* const hub = &bridge->hub;
    struct CoopAwait* await;
    struct CoopRun* urgent;
    struct CoopMsg fetch;

    for( ;; )
    {
        (void)CoopHub_Turn(hub);
        /* What somebody waits for now is not sliced. */
        urgent = CoopLoop_Next(&hub->here, 1, 0);
        if( !urgent )
            break;
        CoopLoop_Step(&hub->here, urgent);
    }
    while( CoopPort_Take(&hub->store.to_platform, &fetch) )
        add_task(bridge, bridge->sliced, &k_fetch_vtable, "CoopFetch", fetch.key, NULL);
    while( (await = CoopDesk_NextWoken(&bridge->desk)) )
    {
        struct CoopJob* const job = (struct CoopJob*)((char*)await - offsetof(struct CoopJob, await));

        if( ToriRS_Trigger_Primed(&job->wake) )
            ToriRS_Trigger_Fire(&job->wake);
    }
    ToriPlatform_WorkerThread_SetHeld(
        bridge->thread, TORIPLATFORM_WORKER_CHANNEL_COOP, hub->dispatch.loops[WORKER].held_bytes);
    if( !bridge->stepping && CoopLoop_Next(&hub->here, 0, 0) )
        add_task(bridge, bridge->sliced, &k_step_vtable, "CoopStep", 0, &bridge->stepping);
    if( !bridge->landing && bridge->desk.pending_count > 0 )
        add_task(bridge, bridge->main, &k_land_vtable, "CoopLand", 0, &bridge->landing);
}

/* ---- the bridge ------------------------------------------------------------ */

struct CoopBridge*
CoopBridge_New(
    struct ToriRS_TaskQueue* sliced,
    struct ToriRS_TaskQueue* drained,
    struct ToriPlatform_WorkerThread* thread)
{
    struct CoopBridge* const bridge = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*bridge));

    assert(bridge);
    assert(sliced);
    assert(drained);
    assert(thread);
    bridge->sliced = sliced;
    bridge->drained = drained;
    bridge->thread = thread;
    bridge->carrier = CoopCarrierPlatform_New(thread);
    CoopHub_Init(&bridge->hub, Coop_Kinds(), COOP_KIND_COUNT, ROOM_HERE, ARCHIVE_HERE, bridge->carrier);
    CoopDesk_Init(&bridge->desk, OWNER_GAME);
    CoopHub_AddDesk(&bridge->hub, &bridge->desk);
    ToriRS_TriggerOwner_Init(&bridge->owner, TORIRS_OWNER_EXTERNAL, "sealed task");
    return bridge;
}

void
CoopBridge_Free(struct CoopBridge* bridge)
{
    if( !bridge )
        return;
    assert(!bridge->jobs);
    CoopDesk_Clear(&bridge->desk);
    CoopHub_Clear(&bridge->hub);
    CoopCarrierPlatform_Free(bridge->carrier);
    ToriRS_TriggerOwner_End(&bridge->owner, 0);
    ToriMem_Free(ToriMem_Assets(), bridge);
}

void
CoopBridge_Pump(
    struct CoopBridge* bridge,
    int worker_allowed)
{
    struct CoopDispatch* dispatch;
    size_t room = 0u;

    assert(bridge);
    dispatch = &bridge->hub.dispatch;
    if( worker_allowed && !bridge->hub.lost[WORKER] &&
        ToriPlatform_WorkerThread_Budget(bridge->thread)->workers > 0 )
        room = ToriPlatform_WorkerThread_Room(bridge->thread, TORIPLATFORM_WORKER_CHANNEL_COOP);
    CoopDispatch_SetRoom(dispatch, WORKER, room < ROOM_WORKER ? room : ROOM_WORKER);
    if( !worker_allowed )
        CoopDispatch_Withdraw(dispatch, WORKER);
    turn(bridge);
}

void
CoopBridge_CacheChanged(struct CoopBridge* bridge)
{
    assert(bridge);
    CoopHub_Forget(&bridge->hub);
}

struct CoopBridgeStats
CoopBridge_Stats(struct CoopBridge const* bridge)
{
    assert(bridge);
    return (struct CoopBridgeStats){ .here = bridge->hub.dispatch.given_here,
        .worker = bridge->hub.dispatch.given_worker,
        .run_again = bridge->hub.dispatch.run_again,
        .urgent_sent = bridge->hub.dispatch.urgent_sent,
        .asks = bridge->hub.here.asks_sent,
        .keys = bridge->hub.here.keys_asked };
}

/* ---- jobs ------------------------------------------------------------------ */

void
CoopJob_Start(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in)
{
    struct ToriRS_TaskQueue const* queue;

    assert(bridge);
    assert(task);
    assert(job);
    assert(!job->bridge);
    queue = Task_QueueOf(task);
    job->bridge = bridge;
    job->task = task;
    job->kind = kind;
    job->share = share;
    ToriRS_Trigger_Init(&job->wake, "sealed task's part");
    job->next = bridge->jobs;
    if( job->next )
        job->next->prev = job;
    bridge->jobs = job;
    CoopDesk_Await(&bridge->desk, kind, share, in, COOP_SCOPE_ROOT, queue != bridge->sliced && queue != bridge->drained,
        &job->await);
    turn(bridge);
}

int
CoopJob_Ready(struct CoopJob* job)
{
    assert(job);
    assert(job->bridge);
    if( job->await.slots[0].parts.count > 0 || job->await.waiting == 0 )
        return 1;
    if( !ToriRS_Trigger_Primed(&job->wake) )
        ToriRS_Trigger_Prime(&job->wake, &job->bridge->owner);
    ToriRS_TaskAskTrigger(job->task, TORIRS_TASK_WAIT_WORKER, &job->wake);
    return 0;
}

struct CoopParcel*
CoopJob_TakePart(struct CoopJob* job)
{
    assert(job);
    return CoopAwait_TakePart(&job->await, 0);
}

void
CoopJob_End(struct CoopJob* job)
{
    assert(job);
    if( !job->bridge )
        return;
    /* The cancel goes with the next turn: this may be a queue being freed. */
    CoopDesk_LetGo(&job->bridge->desk, &job->await);
    ToriRS_Trigger_Retire(&job->wake);
    if( job->prev )
        job->prev->next = job->next;
    else
        job->bridge->jobs = job->next;
    if( job->next )
        job->next->prev = job->prev;
    memset(job, 0, sizeof(*job));
}

/* Run the queued task that `job`'s is, or is awaited by, once. */
static void
run_waiter(struct CoopJob* job)
{
    struct ToriRS_Task* task = job->task;
    struct ToriRS_TaskQueue* const queue = Task_QueueOf(task);
    struct ToriRS_IOBatch* io;

    while( task->inline_parent )
        task = task->inline_parent;
    if( !queue || task->parked )
        return;
    io = ToriRS_IOBatch_New();
    (void)ToriRS_TaskQueue_RunTask(queue, io, task);
    assert(io->active_count == 0);
    ToriRS_IOBatch_Free(io);
}

int
CoopBridge_FinishNow(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share)
{
    struct CoopJob* job;
    struct CoopJob* next;
    int id;

    assert(bridge);
    if( CoopDesk_Find(&bridge->desk, kind, share) == 0 )
        return 0;
    /* It may have come already. */
    turn(bridge);
    id = CoopDesk_Find(&bridge->desk, kind, share);
    if( id != 0 )
    {
        CoopDispatch_BringHere(&bridge->hub.dispatch, OWNER_GAME, id);
        CoopDesk_Urgent(&bridge->desk, id);
        turn(bridge);
    }
    if( CoopDesk_Find(&bridge->desk, kind, share) != 0 )
        return 0;
    for( job = bridge->jobs; job; job = next )
    {
        next = job->next;
        if( job->kind == kind && job->share == share )
            run_waiter(job);
    }
    return 1;
}

/* ---- detaching ------------------------------------------------------------- */

void
CoopBridge_SetLanding(
    struct CoopBridge* bridge,
    struct ToriRS_TaskQueue* main,
    void (*land)(
        void* user,
        struct CoopLanding const* landing),
    void* user)
{
    assert(bridge);
    assert(main);
    assert(land);
    bridge->main = main;
    bridge->land = land;
    bridge->land_user = user;
}

void
CoopBridge_Detach(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    int scope,
    uint64_t target,
    int what,
    int arg)
{
    assert(bridge);
    assert(bridge->land);
    CoopDesk_Detach(&bridge->desk, kind, share, in, scope, target, what, arg);
    turn(bridge);
}
