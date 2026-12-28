#include "coop/bridge/coop_bridge.h"

#include "coop/bridge/coop_fetch.h"
#include "coop/coop_carrier_platform.h"
#include "coop/coop_hub.h"
#include "coop/kinds/coop_archive_bytes.h"
#include "library/cache_library.h"
#include "mem/torirs_mem.h"
#include "perf/long_frame.h"
#include "platform/platform_worker_thread.h"
#include "task_order.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* What the tasks on this thread may hold together (one is always let in). */
#define ROOM_HERE ((size_t)64 * 1024 * 1024)
/* What this thread keeps of the cache with no task using it: a parsed setup. */
#define ARCHIVE_HERE ((size_t)256 * 1024)
/* The smallest stored group that is worth the way to the worker and back. */
#define AWAY_BYTES (64 * 1024)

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
    struct CacheLibrary* library;
    /* Who fires a job's wake. */
    struct ToriRS_TriggerOwner owner;
    struct CoopJob* jobs;
    /* The tasks reading a key of the store, by key, and how many more are to
     * name one. */
    struct CoopIdMap reads;
    int pulling;
    /* Of them, those whose group is unpacked in slices or on the worker. */
    int unpacking;
    int (*when)(
        void* user,
        struct ToriRS_Task const* task);
    void* when_user;
    int unpacks_sent;
    int unpacks_answered;
    /* The order trace, in a TASK_PROFILING build that writes one. */
    struct TaskOrder const* order;
    /* The row of each kind among the later queue's tasks. */
    int rows[COOP_KIND_COUNT];
};

/* A task of the bridge's own. */
struct BridgeTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_IOAsk ask;
    struct CoopBridge* bridge;
    /* One that reads: its key, or 1 when it has yet to be given one. */
    uint64_t key;
    int pull;
    struct CoopFetchKey square;
    /* The group it read, as stored, until it is unpacked; and that. */
    struct CoopParcel* stored;
    struct CoopJob unpack;
    int patient;
    int away;
    /* One that carries a need to the library. */
    struct CoopMsg msg;
    int join;
};

static void
turn(struct CoopBridge* bridge);

static struct BridgeTask*
add_task(
    struct CoopBridge* bridge,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskVTable* vtable,
    char const* name)
{
    struct BridgeTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = vtable;
    strcpy(self->task.name, name);
    self->bridge = bridge;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(queue, &self->task);
    return self;
}

static void
bridge_task_free(struct ToriRS_Task* task)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;
    struct CoopBridge* const bridge = self->bridge;

    /* A read dropped with its queue. */
    if( self->pull )
        bridge->pulling--;
    if( self->key != 0u && CoopIdMap_Get(&bridge->reads, self->key) == self )
        CoopIdMap_Remove(&bridge->reads, self->key);
    ToriRS_IO_Drop(&self->ask, task->completed);
    CoopJob_End(&self->unpack);
    bridge->unpacking -= self->patient;
    CoopParcel_Free(self->stored);
    CoopParcel_Free(self->msg.parcel);
    ToriMem_Free(ToriMem_Assets(), task);
}

/* ---- the loop's time ------------------------------------------------------ */

/* What a unit of each kind is to the frame's ledger (ledger/ledger_kinds.h): a
 * sound may be decoded before the picture, the world map waits for it. An
 * archive's read has no unit of its own: whoever awaits it had it stepped. */
static int const k_ledger_kinds[COOP_KIND_COUNT] = {
    [COOP_KIND_SOUND_RENDER] = LEDGER_SOUND,
    [COOP_KIND_SAMPLE_DECODE] = LEDGER_SAMPLE,
    [COOP_KIND_WORLDMAP_DECODE] = LEDGER_MAP,
    [COOP_KIND_MODEL_DECODE] = LEDGER_DECODE,
    [COOP_KIND_SPRITE_DECODE] = LEDGER_DECODE,
    [COOP_KIND_SEQUENCE_DECODE] = LEDGER_DECODE,
    [COOP_KIND_ARCHIVE_READ] = LEDGER_DECODE,
    [COOP_KIND_FONT_DECODE] = LEDGER_DECODE,
    [COOP_KIND_TEXTURE_DECODE] = LEDGER_DECODE,
    [COOP_KIND_WORLDMAP_REGION] = LEDGER_REGION,
    [COOP_KIND_SONG_UNPACK] = LEDGER_MUSIC,
    [COOP_KIND_WORLD_REGION] = LEDGER_BUILD,
    [COOP_KIND_WORLD_ZONE] = LEDGER_BUILD,
    [COOP_KIND_SKELETAL_DECODE] = LEDGER_SKELETAL,
    [COOP_KIND_ARCHIVE_UNPACK] = LEDGER_UNPACK,
};
_Static_assert(COOP_KIND_COUNT == 15, "a new kind has a row in k_ledger_kinds");

/* May the next step of `run` be done now? One that can be cut is told how much of
 * it. `owed`: it may, whatever the clock says. */
static int
step_fits(
    struct CoopLoop const* here,
    struct CoopRun* run,
    struct ToriRS_Slice* slice,
    int owed)
{
    struct CoopSealedKind const* const kind = &here->kinds[run->kind];
    int const id = k_ledger_kinds[run->kind];
    uint32_t least;
    uint32_t most;

    if( owed )
    {
        run->sealed.work = kind->work_most;
        return 1;
    }
    if( kind->work_most == 0u )
        return ToriRS_SliceFits(slice, id, 1);
    most = (uint32_t)(kind->work_most / 1000u);
    least = (uint32_t)(kind->work_least / 1000u);
    /* The last of it is asked for as what it is. */
    if( run->sealed.left > 0u && run->sealed.left < kind->work_most )
        most = (uint32_t)(run->sealed.left / 1000u) + 1u;
    run->sealed.work =
        (uint64_t)1000u * ToriRS_SliceAllows(slice, id, least < most ? least : most, most);
    return run->sealed.work > 0u;
}

/* The order trace's line for a unit of a sealed task of `kind`, or for one that was
 * refused (task_order.h). */
static void
trace_unit(
    struct CoopBridge const* bridge,
    int kind,
    char const* result)
{
    char name[48];

    if( !TASK_PROFILING || !bridge->order )
        return;
    snprintf(name, sizeof(name), "Sealed:%s", bridge->hub.here.kinds[kind].name);
    TaskOrder_Step(bridge->order, "sealed", result, name);
}

static char const*
step_name(enum ToriRS_TaskStep step)
{
    if( step == TORIRS_STEP_MORE )
        return "more";
    return step == TORIRS_STEP_WAIT ? "wait" : "done";
}

/* A unit of `run`; the unpacking among them is counted for a long frame. */
static enum ToriRS_TaskStep
step_one(
    struct CoopBridge* bridge,
    struct CoopRun* run)
{
    int const kind = run->kind;
    int const unpacks = kind == COOP_KIND_ARCHIVE_UNPACK;
    uint64_t const t0 = unpacks ? LongFrame_Now() : 0u;
    enum ToriRS_TaskStep const step = CoopLoop_Step(&bridge->hub.here, run);

    trace_unit(bridge, kind, step_name(step));
    if( unpacks )
        LongFrame_Archive(0u, t0);
    return step;
}

/* The later queue's turn of a sealed task (ToriRS_TaskQueue::sealed_turn): units, each
 * asked for, until it waits, ends or one is refused; of a kind of which small ones go
 * first, one. `owed`: the first is not asked for. */
static enum ToriRS_TaskStep
sealed_turn(
    void* user,
    struct TaskReady* place,
    struct ToriRS_Slice* slice,
    int owed,
    int* refused)
{
    struct CoopBridge* const bridge = user;
    struct CoopLoop* const here = &bridge->hub.here;
    struct CoopRun* run = TASK_READY_OF(place, struct CoopRun, ready);
    int const owner = run->owner;
    int const id = run->id;
    int const number = run->run;
    int const kind = run->kind;
    enum ToriRS_TaskStep step;

    do
    {
        if( !step_fits(here, run, slice, owed) )
        {
            trace_unit(bridge, kind, "spent");
            *refused = 1;
            return TORIRS_STEP_MORE;
        }
        owed = 0;
        step = step_one(bridge, run);
        turn(bridge);
        /* What it said may have ended it. */
        run = step == TORIRS_STEP_MORE ? CoopLoop_Find(here, owner, id) : NULL;
        if( !run || run->run != number )
            return TORIRS_STEP_DONE;
    } while( !here->kinds[kind].small_first );
    return TORIRS_STEP_MORE;
}

/* ---- the store's reads ---------------------------------------------------- */

/* The first read under way that `job`'s task waits for, or NULL: it waits for
 * work, or for a worker's. */
static struct BridgeTask*
read_of(
    struct CoopBridge const* bridge,
    struct CoopJob const* job)
{
    struct CoopRun const* const run = CoopLoop_Find(&bridge->hub.here, OWNER_GAME, job->await.slots[0].id);
    uint64_t key;
    int at = 0;

    while( run && CoopLoop_NextMissing(run, &at, &key) )
    {
        struct BridgeTask* const read = CoopIdMap_Get(&bridge->reads, key);

        if( read )
            return read;
    }
    return NULL;
}

/* Who will fire `job`'s wake: the task that reads what it waits for, so that
 * the chain under a waiting task goes on to the read (task_trigger.h). */
static struct ToriRS_TriggerOwner*
owner_of_wake(
    struct CoopBridge* bridge,
    struct CoopJob const* job)
{
    struct BridgeTask* const read = read_of(bridge, job);

    return read ? ToriRS_TaskOwner(&read->task) : &bridge->owner;
}

static struct CoopJob*
job_of_wake(struct ToriRS_Trigger* wake)
{
    return (struct CoopJob*)((char*)wake - offsetof(struct CoopJob, wake));
}

/* `self` has its key's answer: the store's, and who still waits, for another
 * key, waits for that one's read. */
static void
read_ended(
    struct BridgeTask* self,
    enum CoopStatus status,
    struct CoopParcel* parcel)
{
    struct CoopBridge* const bridge = self->bridge;
    struct ToriRS_Trigger* wake;

    CoopIdMap_Remove(&bridge->reads, self->key);
    /* A worker's task asked for it as well, or alone. */
    if( parcel && !CoopStore_OnlyHere(&bridge->hub.store, self->key) )
        parcel = CoopArchiveBytes_Crossing(parcel);
    CoopStore_Arrive(&bridge->hub.store, self->key, status, parcel);
    turn(bridge);
    while( (wake = self->task.owner.primed) && wake != &self->task.ended )
        ToriRS_Trigger_Pass(wake, owner_of_wake(bridge, job_of_wake(wake)));
}

static void
job_start(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    int urgent);

/* 1: a part has come, or the end. 0: the task is to wait. */
static int
job_ready(struct CoopJob* job)
{
    assert(job);
    assert(job->bridge);
    if( job->await.slots[0].parts.count > 0 || job->await.waiting == 0 )
        return 1;
    if( !ToriRS_Trigger_Primed(&job->wake) )
        ToriRS_Trigger_Prime(&job->wake, owner_of_wake(job->bridge, job));
    ToriRS_TaskAskTrigger(job->task, TORIRS_TASK_WAIT_WORKER, &job->wake);
    return 0;
}

/* Wait until `job` has a part or has ended. */
#define TASK_AWAIT_PART(self, job)                                                                 \
    do                                                                                             \
    {                                                                                              \
        while( !job_ready(job) )                                                                   \
            PT_WAIT(&(self)->pt);                                                                  \
    } while( 0 )

/* What `self` read is unpacked. */
static void
unpack_start(struct BridgeTask* self)
{
    struct CoopBridge* const bridge = self->bridge;
    int const when = bridge->when ? bridge->when(bridge->when_user, &self->task) : COOP_NOW;
    struct CoopParcel* stored = self->stored;

    self->stored = NULL;
    self->away = when != COOP_NOW && bridge->hub.dispatch.loops[WORKER].room_bytes > 0u &&
                 COOP_PARCEL_READ_ROOT(stored, struct CoopArchiveBytes)->size >= AWAY_BYTES;
    self->patient = self->away || when == COOP_WHEN_THERE_IS_TIME;
    bridge->unpacking += self->patient;
    if( self->away )
    {
        stored = CoopArchiveBytes_Crossing(stored);
        bridge->unpacks_sent++;
    }
    job_start(bridge, &self->task, &self->unpack, COOP_KIND_ARCHIVE_UNPACK, 0, stored, !self->patient);
}

/* The archive, or NULL: the bytes are none. */
static struct CoopParcel*
unpack_end(struct BridgeTask* self)
{
    struct CoopParcel* const archive = CoopJob_TakePart(&self->unpack);

    CoopJob_End(&self->unpack);
    self->bridge->unpacking -= self->patient;
    self->bridge->unpacks_answered += self->away;
    self->patient = 0;
    if( archive )
        LongFrame_Count(
            LONG_FRAME_ARCHIVE_BYTES, (uint64_t)COOP_PARCEL_READ_ROOT(archive, struct CoopArchiveBytes)->size);
    return archive;
}

static enum ToriRS_TaskStep
read_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;
    enum CoopStatus status;
    struct CoopParcel* archive;

    PT_BEGIN(&self->pt);
    if( self->pull )
    {
        self->pull = 0;
        self->bridge->pulling--;
        /* What it was for was wanted sooner, and is read by another. */
        if( !CoopStore_NextRead(&self->bridge->hub.store, 0, &self->key) )
            PT_EXIT(&self->pt);
        CoopIdMap_Put(&self->bridge->reads, self->key, self);
    }
    if( CoopFetch_NeedsKey(self->key) )
    {
        CoopFetch_AskKey(pass->door, &self->ask, self->key);
        TASK_AWAIT_READ(self, &self->ask);
        status = CoopFetch_TakeKey(&self->ask, &self->square);
        if( status != COOP_OK )
        {
            read_ended(self, status, NULL);
            PT_EXIT(&self->pt);
        }
    }
    CoopFetch_Ask(pass->door, &self->ask, self->key);
    TASK_AWAIT_READ(self, &self->ask);
    self->stored = CoopFetch_Take(&self->ask, self->key, &self->square, &status);
    if( !self->stored || !CoopArchiveBytes_KeyUnpacks(self->key) )
    {
        archive = self->stored;
        self->stored = NULL;
        read_ended(self, status, archive);
        PT_EXIT(&self->pt);
    }
    unpack_start(self);
    TASK_AWAIT_PART(self, &self->unpack);
    archive = unpack_end(self);
    if( !archive && self->square.known )
    {
        CoopFetch_RefuseKey(pass->door, &self->ask, self->key, &self->square);
        TASK_AWAIT_READ(self, &self->ask);
        ToriRS_IO_ClearItem(&self->ask.item);
        read_ended(self, COOP_FAILED, NULL);
        PT_EXIT(&self->pt);
    }
    read_ended(self, archive ? COOP_OK : COOP_ABSENT, archive);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_read_vtable = { .step = read_step, .free = bridge_task_free };

int
CoopBridge_IsRead(struct ToriRS_Task const* task)
{
    assert(task);
    return task->vtable == &k_read_vtable;
}

/* A task for each key nobody reads yet. They ask for theirs in one pass of
 * their queue, so what was asked for in one turn goes to the executor
 * together. One that nobody waits for names its key when it first runs: it may
 * be wanted sooner by then. */
static void
start_reads(struct CoopBridge* bridge)
{
    struct CoopStore* const store = &bridge->hub.store;
    uint64_t key;

    while( CoopStore_NextRead(store, 1, &key) )
    {
        struct BridgeTask* const read = add_task(bridge, bridge->drained, &k_read_vtable, "CoopRead");

        read->key = key;
        CoopIdMap_Put(&bridge->reads, key, read);
    }
    for( int more = CoopStore_Unread(store, 0) - bridge->pulling; more > 0; more-- )
    {
        add_task(bridge, bridge->sliced, &k_read_vtable, "CoopRead")->pull = 1;
        bridge->pulling++;
    }
}

/* ---- records --------------------------------------------------------------- */

/* What the library has answered, on to the loop it is for. */
static void
from_library(struct CoopBridge* bridge)
{
    struct CoopMsg have;
    void* records;

    while( bridge->library && CacheLibrary_NextHave(bridge->library, &have, &records) )
    {
        if( have.loop == 0 )
            bridge->hub.here.library = records;
        CoopHub_Have(&bridge->hub, have);
    }
}

/* One need, carried to the library and its answer back. */
static enum ToriRS_TaskStep
need_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct BridgeTask* const self = (struct BridgeTask*)task;

    (void)pass;
    PT_BEGIN(&self->pt);
    CacheLibrary_Take(self->bridge->library, self->msg, &self->join);
    self->msg.parcel = NULL;
    TASK_AWAIT_TASKS(self, self->join);
    turn(self->bridge);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_need_vtable = { .step = need_step, .free = bridge_task_free };

static void
to_library(struct CoopBridge* bridge)
{
    struct CoopMsg msg;

    while( CoopPort_Take(&bridge->hub.to_library, &msg) )
    {
        assert(bridge->library);
        if( msg.type == COOP_MSG_NEED )
            add_task(bridge, bridge->sliced, &k_need_vtable, "CoopNeed")->msg = msg;
        else if( msg.loop == 0 )
            CacheLibrary_Take(bridge->library, msg, NULL);
    }
}

/* ---- a turn ---------------------------------------------------------------- */

/* Every message to where it goes, and the tasks that they are for made ready:
 * the one place a job's wake is fired. */
static void
turn(struct CoopBridge* bridge)
{
    struct CoopHub* const hub = &bridge->hub;
    struct CoopAwait* await;
    struct CoopRun* urgent;

    from_library(bridge);
    for( ;; )
    {
        (void)CoopHub_Turn(hub);
        /* What somebody waits for now is not sliced. */
        urgent = CoopLoop_Next(&hub->here, 1, 0);
        if( !urgent )
            break;
        (void)step_one(bridge, urgent);
    }
    to_library(bridge);
    start_reads(bridge);
    while( (await = CoopDesk_NextWoken(&bridge->desk)) )
    {
        struct CoopJob* const job = (struct CoopJob*)((char*)await - offsetof(struct CoopJob, await));

        if( ToriRS_Trigger_Primed(&job->wake) )
            ToriRS_Trigger_Fire(&job->wake);
    }
    if( bridge->thread )
        ToriPlatform_WorkerThread_SetHeld(
            bridge->thread, TORIPLATFORM_WORKER_CHANNEL_COOP, hub->dispatch.loops[WORKER].held_bytes);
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
    bridge->sliced = sliced;
    bridge->drained = drained;
    bridge->thread = thread;
    if( thread )
        bridge->carrier = CoopCarrierPlatform_New(thread);
    CoopHub_Init(&bridge->hub, Coop_Kinds(), COOP_KIND_COUNT, ROOM_HERE, ARCHIVE_HERE, bridge->carrier);
    for( int kind = 0; kind < COOP_KIND_COUNT; kind++ )
        bridge->rows[kind] = ToriRS_ReadyRow(k_ledger_kinds[kind]);
    CoopLoop_RunBeside(&bridge->hub.here, &sliced->ready, bridge->rows);
    sliced->sealed = &bridge->hub.here.ready[0];
    sliced->sealed_turn = sealed_turn;
    sliced->sealed_user = bridge;
    CoopDesk_Init(&bridge->desk, OWNER_GAME);
    CoopHub_AddDesk(&bridge->hub, &bridge->desk);
    /* It only hands on what the store answers. */
    CoopBridge_KeepHere(bridge, COOP_KIND_ARCHIVE_READ);
    ToriRS_TriggerOwner_Init(&bridge->owner, TORIRS_OWNER_EXTERNAL, "sealed task");
    return bridge;
}

void
CoopBridge_SetLibrary(
    struct CoopBridge* bridge,
    struct CacheLibrary* library)
{
    assert(bridge);
    assert(library);
    assert(!bridge->library);
    bridge->library = library;
}

void
CoopBridge_KeepHere(
    struct CoopBridge* bridge,
    enum CoopKind kind)
{
    assert(bridge);
    bridge->hub.dispatch.here_kinds |= 1u << kind;
}

void
CoopBridge_SetOrder(
    struct CoopBridge* bridge,
    struct TaskOrder const* order)
{
    assert(bridge);
    bridge->order = order;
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
    CoopIdMap_Clear(&bridge->reads);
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
    assert(bridge->thread);
    dispatch = &bridge->hub.dispatch;
    if( worker_allowed && !bridge->hub.lost[WORKER] &&
        ToriPlatform_WorkerThread_Running(bridge->thread) )
        room = ToriPlatform_WorkerThread_Room(bridge->thread, TORIPLATFORM_WORKER_CHANNEL_COOP);
    /* A quarter of its memory is for what it keeps between them, its library's
     * caches the most of it. */
    CoopDispatch_SetRoom(dispatch, WORKER, room - room / 4);
    if( !worker_allowed )
        CoopDispatch_Withdraw(dispatch, WORKER);
    (void)CoopHub_Listen(&bridge->hub);
    if( bridge->library )
        CacheLibrary_LookAtStore(bridge->library);
    turn(bridge);
}

int
CoopBridge_WorkerBusy(struct CoopBridge const* bridge)
{
    assert(bridge);
    return bridge->hub.dispatch.loops[WORKER].job_count > 0;
}

int
CoopBridge_Owns(
    struct CoopBridge const* bridge,
    struct ToriRS_Task const* task)
{
    assert(bridge);
    assert(task);
    return task->vtable == &k_read_vtable ||
           task->vtable == &k_need_vtable ||
           (bridge->library && CacheLibrary_Owns(bridge->library, task));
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
        .lacked = bridge->hub.dispatch.lacked,
        .lacked_what = bridge->hub.dispatch.lacked_what,
        .urgent_sent = bridge->hub.dispatch.urgent_sent,
        .reads = bridge->hub.store.reads,
        .unpacks_sent = bridge->unpacks_sent,
        .unpacks_answered = bridge->unpacks_answered,
        .asks = bridge->hub.here.asks_sent,
        .keys = bridge->hub.here.keys_asked };
}

/* ---- jobs ------------------------------------------------------------------ */

static void
job_start(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    int urgent)
{
    assert(bridge);
    assert(job);
    assert(!job->bridge);
    job->bridge = bridge;
    job->task = task;
    job->kind = kind;
    job->share = share;
    ToriRS_Trigger_Init(&job->wake, "sealed task's part");
    job->next = bridge->jobs;
    if( job->next )
        job->next->prev = job;
    bridge->jobs = job;
    CoopDesk_Await(
        &bridge->desk, kind, share, in, urgent || (task && ToriRS_TaskWaited(task)), &job->await);
    turn(bridge);
}

/* Sealed work as a task. */
struct SealedTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CoopBridge* bridge;
    enum CoopKind kind;
    uint64_t share;
    int now;
    struct CoopParcel* in;
    /* NULL: it answers once. */
    void (*take)(
        void* user,
        struct CoopParcel* part);
    void* user;
    struct SealedAnswer* answer;
    struct CoopJob job;
};

static enum ToriRS_TaskStep
sealed_task_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct SealedTask* const self = (struct SealedTask*)task;
    struct ToriRS_TaskQueue const* const queue = Task_QueueOf(task);
    struct CoopParcel* part;

    (void)pass;
    PT_BEGIN(&self->pt);
    part = self->in;
    self->in = NULL;
    job_start(self->bridge, task, &self->job, self->kind, self->share, part,
        self->now || (queue != self->bridge->sliced && queue != self->bridge->drained));
    for( ;; )
    {
        TASK_AWAIT_PART(self, &self->job);
        part = CoopJob_TakePart(&self->job);
        if( !part || !self->take )
            break;
        self->take(self->user, part);
    }
    self->answer->part = part;
    self->answer->status = part ? COOP_OK : CoopJob_Status(&self->job);
    PT_END(&self->pt);
}

static void
sealed_task_free(struct ToriRS_Task* task)
{
    struct SealedTask* const self = (struct SealedTask*)task;

    CoopJob_End(&self->job);
    CoopParcel_Free(self->in);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_sealed_task_vtable = { .step = sealed_task_step, .free = sealed_task_free };

static struct SealedTask*
sealed_task_new(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    struct SealedAnswer* answer,
    int now)
{
    struct SealedTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    assert(bridge);
    assert(answer);
    assert(!answer->part);
    self->task.vtable = &k_sealed_task_vtable;
    snprintf(self->task.name, sizeof(self->task.name), "Make:%s", bridge->hub.here.kinds[kind].name);
    self->bridge = bridge;
    self->kind = kind;
    self->share = share;
    self->now = now;
    self->in = in;
    self->answer = answer;
    PT_INIT(&self->pt);
    return self;
}

struct ToriRS_Task*
CreateTask_Sealed(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    struct SealedAnswer* answer)
{
    return &sealed_task_new(bridge, kind, share, in, answer, 0)->task;
}

struct ToriRS_Task*
CreateTask_SealedNow(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    struct SealedAnswer* answer)
{
    return &sealed_task_new(bridge, kind, share, in, answer, 1)->task;
}

struct ToriRS_Task*
CreateTask_SealedParts(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    void (*take)(
        void* user,
        struct CoopParcel* part),
    void* user,
    struct SealedAnswer* answer)
{
    struct SealedTask* const self = sealed_task_new(bridge, kind, share, in, answer, 0);

    assert(take);
    self->take = take;
    self->user = user;
    return &self->task;
}

enum CoopStatus
CoopJob_Status(struct CoopJob const* job)
{
    assert(job);
    assert(job->bridge);
    assert(job->await.waiting == 0);
    return job->await.slots[0].status;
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

/* ---- looked at -------------------------------------------------------------- */

void
CoopJob_Open(
    struct CoopBridge* bridge,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in)
{
    job_start(bridge, NULL, job, kind, share, in, 0);
}

int
CoopJob_HasPart(struct CoopJob const* job)
{
    assert(job);
    assert(job->bridge);
    return job->await.slots[0].parts.count > 0;
}

uint32_t
CoopJob_PartKb(struct CoopJob const* job)
{
    struct CoopPort const* parts;

    assert(CoopJob_HasPart(job));
    parts = &job->await.slots[0].parts;
    return (parts->items[parts->first].parcel->size >> 10) + 1u;
}

int
CoopJob_Ended(struct CoopJob const* job)
{
    assert(job);
    assert(job->bridge);
    return job->await.waiting == 0;
}

/* ---- the shelf ------------------------------------------------------------ */

void
CoopBridge_Shelve(
    struct CoopBridge* bridge,
    uint64_t key,
    struct CoopParcel* parcel)
{
    assert(bridge);
    CoopStore_Shelve(&bridge->hub.store, key, parcel);
}

void
CoopBridge_Unshelve(
    struct CoopBridge* bridge,
    uint64_t key)
{
    assert(bridge);
    CoopHub_Unshelve(&bridge->hub, key);
}

/* ---- a deadline ----------------------------------------------------------- */

/* Run the queued task that `job`'s is, or is awaited by, once. */
static void
run_waiter(struct CoopJob* job)
{
    struct ToriRS_Task* task = job->task;
    struct ToriRS_TaskQueue* const queue = Task_QueueOf(task);
    struct ToriRS_Pass* pass;

    while( task->inline_parent )
        task = task->inline_parent;
    if( !queue || task->parked )
        return;
    pass = ToriRS_Pass_New();
    (void)ToriRS_TaskQueue_RunTask(queue, pass, task);
    assert(pass->door->active_count == 0);
    ToriRS_Pass_Free(pass);
}

/* The task `id` to its end now, on this thread, unless it waits for bytes. */
static void
bring_here(
    struct CoopBridge* bridge,
    int id)
{
    CoopDispatch_BringHere(&bridge->hub.dispatch, OWNER_GAME, id);
    CoopDesk_Urgent(&bridge->desk, id);
    turn(bridge);
}

void
CoopBridge_SetPatience(
    struct CoopBridge* bridge,
    int (*when)(
        void* user,
        struct ToriRS_Task const* task),
    void* user)
{
    assert(bridge);
    assert(when);
    bridge->when = when;
    bridge->when_user = user;
}

int
CoopBridge_Unpacking(struct CoopBridge const* bridge)
{
    assert(bridge);
    return bridge->unpacking;
}

void
CoopBridge_WaitedFor(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task)
{
    struct ToriRS_Trigger* const wake = task->park.trigger;
    struct CoopJob* job = bridge->jobs;
    struct BridgeTask* read;

    assert(bridge);
    assert(task);
    assert(task->parked);
    while( job && &job->wake != wake )
        job = job->next;
    /* Another thread's work that is not a sealed task. */
    if( !job || CoopJob_Ended(job) )
        return;
    if( job->kind == COOP_KIND_ARCHIVE_UNPACK )
    {
        bring_here(bridge, job->await.slots[0].id);
        return;
    }
    CoopDesk_Urgent(&bridge->desk, job->await.slots[0].id);
    turn(bridge);
    /* A read that nobody waited for had not named its key: it is under way now. */
    read = task->parked && task->park.trigger == wake ? read_of(bridge, job) : NULL;
    if( read && wake->owner != ToriRS_TaskOwner(&read->task) )
        ToriRS_Trigger_Pass(wake, ToriRS_TaskOwner(&read->task));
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
    (void)CoopHub_Listen(&bridge->hub);
    turn(bridge);
    id = CoopDesk_Find(&bridge->desk, kind, share);
    if( id != 0 )
        bring_here(bridge, id);
    if( CoopDesk_Find(&bridge->desk, kind, share) != 0 )
        return 0;
    for( job = bridge->jobs; job; job = next )
    {
        next = job->next;
        if( job->kind == kind && job->share == share && job->task )
            run_waiter(job);
    }
    return 1;
}
