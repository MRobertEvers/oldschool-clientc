#include "task/workers/task_workers.h"

#include "task/workers/task_fetch.h"
#include "task/workers/task_carrier_platform.h"
#include "task/task_hub.h"
#include "task/kinds/task_archive_bytes.h"
#include "library/cache_library.h"
#include "mem/torirs_mem.h"
#include "perf/long_frame.h"
#include "platform/platform_worker_thread.h"
#include "task/task_order.h"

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

/* A task's wait for one piece of sealed work: storage of the task, zeroed before its
 * start. */
struct SealedWait
{
    struct TaskWorkers* workers;
    struct ToriRS_Task* task;
    enum TaskKind kind;
    uint64_t share;
    struct TaskAwait await;
    struct ToriRS_Trigger wake;
    struct SealedWait* prev;
    struct SealedWait* next;
};

struct TaskWorkers
{
    struct TaskHub hub;
    struct TaskDesk desk;
    struct TaskCarrier* carrier;
    struct ToriPlatform_WorkerThread* thread;
    struct ToriRS_TaskQueue* sliced;
    struct ToriRS_TaskQueue* drained;
    struct CacheLibrary* library;
    /* Who fires a wait's wake. */
    struct ToriRS_TriggerOwner owner;
    struct SealedWait* waits;
    /* The tasks reading a key of the store, by key, and how many more are to
     * name one. */
    struct TaskIdMap reads;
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
    int rows[TASK_KIND_COUNT];
};

/* A task of this one's own. */
struct OwnTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_IOAsk ask;
    struct TaskWorkers* workers;
    /* One that reads: its key, or 1 when it has yet to be given one. */
    uint64_t key;
    int pull;
    struct TaskFetchKey square;
    /* The group it read, as stored, until it is unpacked; and that. */
    struct TaskParcel* stored;
    struct SealedWait unpack;
    int patient;
    int away;
    /* One that carries a need to the library. */
    struct TaskMsg msg;
    int join;
};

static void
turn(struct TaskWorkers* workers);

/* What is still running is let go. Accepts one never started. */
static void
wait_end(struct SealedWait* wait)
{
    assert(wait);
    if( !wait->workers )
        return;
    /* The cancel goes with the next turn: this may be a queue being freed. */
    TaskDesk_LetGo(&wait->workers->desk, &wait->await);
    ToriRS_Trigger_Retire(&wait->wake);
    if( wait->prev )
        wait->prev->next = wait->next;
    else
        wait->workers->waits = wait->next;
    if( wait->next )
        wait->next->prev = wait->prev;
    memset(wait, 0, sizeof(*wait));
}

static struct OwnTask*
add_task(
    struct TaskWorkers* workers,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskVTable* vtable,
    char const* name)
{
    struct OwnTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = vtable;
    strcpy(self->task.name, name);
    self->workers = workers;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(queue, &self->task);
    return self;
}

static void
own_task_free(struct ToriRS_Task* task)
{
    struct OwnTask* const self = (struct OwnTask*)task;
    struct TaskWorkers* const workers = self->workers;

    /* A read dropped with its queue. */
    if( self->pull )
        workers->pulling--;
    if( self->key != 0u && TaskIdMap_Get(&workers->reads, self->key) == self )
        TaskIdMap_Remove(&workers->reads, self->key);
    ToriRS_IO_Drop(&self->ask, task->completed);
    wait_end(&self->unpack);
    workers->unpacking -= self->patient;
    TaskParcel_Free(self->stored);
    TaskParcel_Free(self->msg.parcel);
    ToriMem_Free(ToriMem_Assets(), task);
}

/* ---- the loop's time ------------------------------------------------------ */

/* What a unit of each kind is to the frame's ledger (ledger/ledger_kinds.h): a
 * sound may be decoded before the picture, the world map waits for it. An
 * archive's read has no unit of its own: whoever awaits it had it stepped. */
static int const k_ledger_kinds[TASK_KIND_COUNT] = {
    [TASK_KIND_SOUND_RENDER] = LEDGER_SOUND,
    [TASK_KIND_SAMPLE_DECODE] = LEDGER_SAMPLE,
    [TASK_KIND_WORLDMAP_DECODE] = LEDGER_MAP,
    [TASK_KIND_MODEL_DECODE] = LEDGER_DECODE,
    [TASK_KIND_SPRITE_DECODE] = LEDGER_DECODE,
    [TASK_KIND_SEQUENCE_DECODE] = LEDGER_DECODE,
    [TASK_KIND_ARCHIVE_READ] = LEDGER_DECODE,
    [TASK_KIND_FONT_DECODE] = LEDGER_DECODE,
    [TASK_KIND_TEXTURE_DECODE] = LEDGER_DECODE,
    [TASK_KIND_WORLDMAP_REGION] = LEDGER_REGION,
    [TASK_KIND_SONG_UNPACK] = LEDGER_MUSIC,
    [TASK_KIND_WORLD_REGION] = LEDGER_BUILD,
    [TASK_KIND_WORLD_ZONE] = LEDGER_BUILD,
    [TASK_KIND_SKELETAL_DECODE] = LEDGER_SKELETAL,
    [TASK_KIND_ARCHIVE_UNPACK] = LEDGER_UNPACK,
};
_Static_assert(TASK_KIND_COUNT == 15, "a new kind has a row in k_ledger_kinds");

/* May the next step of `run` be done now? One that can be cut is told how much of
 * it. `owed`: it may, whatever the clock says. */
static int
step_fits(
    struct TaskLoop const* here,
    struct TaskRun* run,
    struct ToriRS_Slice* slice,
    int owed)
{
    struct TaskSealedKind const* const kind = &here->kinds[run->kind];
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
    struct TaskWorkers const* workers,
    int kind,
    char const* result)
{
    char name[48];

    if( !TASK_PROFILING || !workers->order )
        return;
    snprintf(name, sizeof(name), "Sealed:%s", workers->hub.here.kinds[kind].name);
    TaskOrder_Step(workers->order, "sealed", result, name);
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
    struct TaskWorkers* workers,
    struct TaskRun* run)
{
    int const kind = run->kind;
    int const unpacks = kind == TASK_KIND_ARCHIVE_UNPACK;
    uint64_t const t0 = unpacks ? LongFrame_Now() : 0u;
    enum ToriRS_TaskStep const step = TaskLoop_Step(&workers->hub.here, run);

    trace_unit(workers, kind, step_name(step));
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
    struct TaskWorkers* const workers = user;
    struct TaskLoop* const here = &workers->hub.here;
    struct TaskRun* run = TASK_READY_OF(place, struct TaskRun, ready);
    int const owner = run->owner;
    int const id = run->id;
    int const number = run->run;
    int const kind = run->kind;
    enum ToriRS_TaskStep step;

    do
    {
        if( !step_fits(here, run, slice, owed) )
        {
            trace_unit(workers, kind, "spent");
            *refused = 1;
            return TORIRS_STEP_MORE;
        }
        owed = 0;
        step = step_one(workers, run);
        turn(workers);
        /* What it said may have ended it. */
        run = step == TORIRS_STEP_MORE ? TaskLoop_Find(here, owner, id) : NULL;
        if( !run || run->run != number )
            return TORIRS_STEP_DONE;
    } while( !here->kinds[kind].small_first );
    return TORIRS_STEP_MORE;
}

/* ---- the store's reads ---------------------------------------------------- */

/* The first read under way that `wait`'s task waits for, or NULL: it waits for
 * work, or for a worker's. */
static struct OwnTask*
read_of(
    struct TaskWorkers const* workers,
    struct SealedWait const* wait)
{
    struct TaskRun const* const run = TaskLoop_Find(&workers->hub.here, OWNER_GAME, wait->await.slots[0].id);
    uint64_t key;
    int at = 0;

    while( run && TaskLoop_NextMissing(run, &at, &key) )
    {
        struct OwnTask* const read = TaskIdMap_Get(&workers->reads, key);

        if( read )
            return read;
    }
    return NULL;
}

/* Who will fire `wait`'s wake: the task that reads what it waits for, so that
 * the chain under a waiting task goes on to the read (task_trigger.h). */
static struct ToriRS_TriggerOwner*
owner_of_wake(
    struct TaskWorkers* workers,
    struct SealedWait const* wait)
{
    struct OwnTask* const read = read_of(workers, wait);

    return read ? ToriRS_TaskOwner(&read->task) : &workers->owner;
}

static struct SealedWait*
wait_of(struct ToriRS_Trigger* wake)
{
    return (struct SealedWait*)((char*)wake - offsetof(struct SealedWait, wake));
}

/* `self` has its key's answer: the store's, and who still waits, for another
 * key, waits for that one's read. */
static void
read_ended(
    struct OwnTask* self,
    enum TaskStatus status,
    struct TaskParcel* parcel)
{
    struct TaskWorkers* const workers = self->workers;
    struct ToriRS_Trigger* wake;

    TaskIdMap_Remove(&workers->reads, self->key);
    /* A worker's task asked for it as well, or alone. */
    if( parcel && !TaskStore_OnlyHere(&workers->hub.store, self->key) )
        parcel = TaskArchiveBytes_Crossing(parcel);
    TaskStore_Arrive(&workers->hub.store, self->key, status, parcel);
    turn(workers);
    while( (wake = self->task.owner.primed) && wake != &self->task.ended )
        ToriRS_Trigger_Pass(wake, owner_of_wake(workers, wait_of(wake)));
}

static void
wait_start(
    struct TaskWorkers* workers,
    struct ToriRS_Task* task,
    struct SealedWait* wait,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    int urgent);

/* The next part, the caller's; NULL: that was the last. */
static struct TaskParcel*
wait_take(struct SealedWait* wait)
{
    assert(wait);
    return TaskAwait_TakePart(&wait->await, 0);
}

/* How it ended, once its last part was taken. */
static enum TaskStatus
wait_status(struct SealedWait const* wait)
{
    assert(wait);
    assert(wait->workers);
    assert(wait->await.waiting == 0);
    return wait->await.slots[0].status;
}

/* 1: a part has come, or the end. 0: the task is to wait. */
static int
wait_ready(struct SealedWait* wait)
{
    assert(wait);
    assert(wait->workers);
    if( wait->await.slots[0].parts.count > 0 || wait->await.waiting == 0 )
        return 1;
    if( !ToriRS_Trigger_Primed(&wait->wake) )
        ToriRS_Trigger_Prime(&wait->wake, owner_of_wake(wait->workers, wait));
    ToriRS_TaskAskTrigger(wait->task, TORIRS_TASK_WAIT_WORKER, &wait->wake);
    return 0;
}

/* Wait until `wait` has a part or has ended. */
#define TASK_AWAIT_PART(self, wait)                                                                 \
    do                                                                                             \
    {                                                                                              \
        while( !wait_ready(wait) )                                                                   \
            TASK_AWAIT_ASKED(self);                                                                \
    } while( 0 )

/* What `self` read is unpacked. */
static void
unpack_start(struct OwnTask* self)
{
    struct TaskWorkers* const workers = self->workers;
    int const when = workers->when ? workers->when(workers->when_user, &self->task) : TASK_NOW;
    struct TaskParcel* stored = self->stored;

    self->stored = NULL;
    self->away = when != TASK_NOW && workers->hub.dispatch.loops[WORKER].room_bytes > 0u &&
                 TASK_PARCEL_READ_ROOT(stored, struct TaskArchiveBytes)->size >= AWAY_BYTES;
    self->patient = self->away || when == TASK_WHEN_THERE_IS_TIME;
    workers->unpacking += self->patient;
    if( self->away )
    {
        stored = TaskArchiveBytes_Crossing(stored);
        workers->unpacks_sent++;
    }
    wait_start(workers, &self->task, &self->unpack, TASK_KIND_ARCHIVE_UNPACK, 0, stored, !self->patient);
}

/* The archive, or NULL: the bytes are none. */
static struct TaskParcel*
unpack_end(struct OwnTask* self)
{
    struct TaskParcel* const archive = wait_take(&self->unpack);

    wait_end(&self->unpack);
    self->workers->unpacking -= self->patient;
    self->workers->unpacks_answered += self->away;
    self->patient = 0;
    if( archive )
        LongFrame_Count(
            LONG_FRAME_ARCHIVE_BYTES, (uint64_t)TASK_PARCEL_READ_ROOT(archive, struct TaskArchiveBytes)->size);
    return archive;
}

static enum ToriRS_TaskStep
read_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct OwnTask* const self = (struct OwnTask*)task;
    enum TaskStatus status;
    struct TaskParcel* archive;

    PT_BEGIN(&self->pt);
    if( self->pull )
    {
        self->pull = 0;
        self->workers->pulling--;
        /* What it was for was wanted sooner, and is read by another. */
        if( !TaskStore_NextRead(&self->workers->hub.store, 0, &self->key) )
            PT_EXIT(&self->pt);
        TaskIdMap_Put(&self->workers->reads, self->key, self);
    }
    if( TaskFetch_NeedsKey(self->key) )
    {
        TaskFetch_AskKey(pass->door, &self->ask, self->key);
        TASK_AWAIT_READ(self, &self->ask);
        status = TaskFetch_TakeKey(&self->ask, &self->square);
        if( status != TASK_OK )
        {
            read_ended(self, status, NULL);
            PT_EXIT(&self->pt);
        }
    }
    TaskFetch_Ask(pass->door, &self->ask, self->key);
    TASK_AWAIT_READ(self, &self->ask);
    self->stored = TaskFetch_Take(&self->ask, self->key, &self->square, &status);
    if( !self->stored || !TaskArchiveBytes_KeyUnpacks(self->key) )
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
        TaskFetch_RefuseKey(pass->door, &self->ask, self->key, &self->square);
        TASK_AWAIT_READ(self, &self->ask);
        ToriRS_IO_ClearItem(&self->ask.item);
        read_ended(self, TASK_FAILED, NULL);
        PT_EXIT(&self->pt);
    }
    read_ended(self, archive ? TASK_OK : TASK_ABSENT, archive);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_read_vtable = { .step = read_step, .free = own_task_free };

int
TaskWorkers_IsRead(struct ToriRS_Task const* task)
{
    assert(task);
    return task->vtable == &k_read_vtable;
}

/* A task for each key nobody reads yet. They ask for theirs in one pass of
 * their queue, so what was asked for in one turn goes to the executor
 * together. One that nobody waits for names its key when it first runs: it may
 * be wanted sooner by then. */
static void
start_reads(struct TaskWorkers* workers)
{
    struct TaskStore* const store = &workers->hub.store;
    uint64_t key;

    while( TaskStore_NextRead(store, 1, &key) )
    {
        struct OwnTask* const read = add_task(workers, workers->drained, &k_read_vtable, "SealedRead");

        read->key = key;
        TaskIdMap_Put(&workers->reads, key, read);
    }
    for( int more = TaskStore_Unread(store, 0) - workers->pulling; more > 0; more-- )
    {
        add_task(workers, workers->sliced, &k_read_vtable, "SealedRead")->pull = 1;
        workers->pulling++;
    }
}

/* ---- records --------------------------------------------------------------- */

/* What the library has answered, on to the loop it is for. */
static void
from_library(struct TaskWorkers* workers)
{
    struct TaskMsg have;
    void* records;

    while( workers->library && CacheLibrary_NextHave(workers->library, &have, &records) )
    {
        if( have.loop == 0 )
            workers->hub.here.library = records;
        TaskHub_Have(&workers->hub, have);
    }
}

/* One need, carried to the library and its answer back. */
static enum ToriRS_TaskStep
need_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct OwnTask* const self = (struct OwnTask*)task;

    (void)pass;
    PT_BEGIN(&self->pt);
    CacheLibrary_Take(self->workers->library, self->msg, &self->join);
    self->msg.parcel = NULL;
    TASK_AWAIT_TASKS(self, self->join);
    turn(self->workers);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_need_vtable = { .step = need_step, .free = own_task_free };

static void
to_library(struct TaskWorkers* workers)
{
    struct TaskMsg msg;

    while( TaskPort_Take(&workers->hub.to_library, &msg) )
    {
        assert(workers->library);
        if( msg.type == TASK_MSG_NEED )
            add_task(workers, workers->sliced, &k_need_vtable, "SealedNeed")->msg = msg;
        else if( msg.loop == 0 )
            CacheLibrary_Take(workers->library, msg, NULL);
    }
}

/* ---- a turn ---------------------------------------------------------------- */

/* Every message to where it goes, and the tasks that they are for made ready:
 * the one place a wait's wake is fired. */
static void
turn(struct TaskWorkers* workers)
{
    struct TaskHub* const hub = &workers->hub;
    struct TaskAwait* await;
    struct TaskRun* urgent;

    from_library(workers);
    for( ;; )
    {
        (void)TaskHub_Turn(hub);
        /* What somebody waits for now is not sliced. */
        urgent = TaskLoop_Next(&hub->here, 1, 0);
        if( !urgent )
            break;
        (void)step_one(workers, urgent);
    }
    to_library(workers);
    start_reads(workers);
    while( (await = TaskDesk_NextWoken(&workers->desk)) )
    {
        struct SealedWait* const wait = (struct SealedWait*)((char*)await - offsetof(struct SealedWait, await));

        if( ToriRS_Trigger_Primed(&wait->wake) )
            ToriRS_Trigger_Fire(&wait->wake);
    }
    if( workers->thread )
        ToriPlatform_WorkerThread_SetHeld(
            workers->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS, hub->dispatch.loops[WORKER].held_bytes);
}

/* ---- the whole ------------------------------------------------------------ */

struct TaskWorkers*
TaskWorkers_New(
    struct ToriRS_TaskQueue* sliced,
    struct ToriRS_TaskQueue* drained,
    struct ToriPlatform_WorkerThread* thread)
{
    struct TaskWorkers* const workers = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*workers));

    assert(workers);
    assert(sliced);
    assert(drained);
    workers->sliced = sliced;
    workers->drained = drained;
    workers->thread = thread;
    if( thread )
        workers->carrier = TaskCarrierPlatform_New(thread);
    TaskHub_Init(&workers->hub, TaskKinds(), TASK_KIND_COUNT, ROOM_HERE, ARCHIVE_HERE, workers->carrier);
    for( int kind = 0; kind < TASK_KIND_COUNT; kind++ )
        workers->rows[kind] = ToriRS_ReadyRow(k_ledger_kinds[kind]);
    TaskLoop_RunBeside(&workers->hub.here, &sliced->ready, workers->rows);
    sliced->sealed = &workers->hub.here.ready[0];
    sliced->sealed_turn = sealed_turn;
    sliced->sealed_user = workers;
    TaskDesk_Init(&workers->desk, OWNER_GAME);
    TaskHub_AddDesk(&workers->hub, &workers->desk);
    /* It only hands on what the store answers. */
    TaskWorkers_KeepHere(workers, TASK_KIND_ARCHIVE_READ);
    ToriRS_TriggerOwner_Init(&workers->owner, TORIRS_OWNER_EXTERNAL, "sealed task");
    return workers;
}

void
TaskWorkers_SetLibrary(
    struct TaskWorkers* workers,
    struct CacheLibrary* library)
{
    assert(workers);
    assert(library);
    assert(!workers->library);
    workers->library = library;
}

void
TaskWorkers_KeepHere(
    struct TaskWorkers* workers,
    enum TaskKind kind)
{
    assert(workers);
    workers->hub.dispatch.here_kinds |= 1u << kind;
}

void
TaskWorkers_SetOrder(
    struct TaskWorkers* workers,
    struct TaskOrder const* order)
{
    assert(workers);
    workers->order = order;
}

void
TaskWorkers_Free(struct TaskWorkers* workers)
{
    if( !workers )
        return;
    assert(!workers->waits);
    TaskDesk_Clear(&workers->desk);
    TaskHub_Clear(&workers->hub);
    TaskCarrierPlatform_Free(workers->carrier);
    TaskIdMap_Clear(&workers->reads);
    ToriRS_TriggerOwner_End(&workers->owner, 0);
    ToriMem_Free(ToriMem_Assets(), workers);
}

void
TaskWorkers_Pump(
    struct TaskWorkers* workers,
    int worker_allowed)
{
    struct TaskDispatch* dispatch;
    size_t room = 0u;

    assert(workers);
    assert(workers->thread);
    dispatch = &workers->hub.dispatch;
    if( worker_allowed && !workers->hub.lost[WORKER] &&
        ToriPlatform_WorkerThread_Running(workers->thread) )
        room = ToriPlatform_WorkerThread_Room(workers->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS);
    /* A quarter of its memory is for what it keeps between them, its library's
     * caches the most of it. */
    TaskDispatch_SetRoom(dispatch, WORKER, room - room / 4);
    if( !worker_allowed )
        TaskDispatch_Withdraw(dispatch, WORKER);
    (void)TaskHub_Listen(&workers->hub);
    if( workers->library )
        CacheLibrary_LookAtStore(workers->library);
    turn(workers);
}

int
TaskWorkers_Busy(struct TaskWorkers const* workers)
{
    assert(workers);
    return workers->hub.dispatch.loops[WORKER].job_count > 0;
}

int
TaskWorkers_Owns(
    struct TaskWorkers const* workers,
    struct ToriRS_Task const* task)
{
    assert(workers);
    assert(task);
    return task->vtable == &k_read_vtable ||
           task->vtable == &k_need_vtable ||
           (workers->library && CacheLibrary_Owns(workers->library, task));
}

void
TaskWorkers_CacheChanged(struct TaskWorkers* workers)
{
    assert(workers);
    TaskHub_Forget(&workers->hub);
}

struct TaskWorkersStats
TaskWorkers_Stats(struct TaskWorkers const* workers)
{
    assert(workers);
    return (struct TaskWorkersStats){ .here = workers->hub.dispatch.given_here,
        .worker = workers->hub.dispatch.given_worker,
        .run_again = workers->hub.dispatch.run_again,
        .lacked = workers->hub.dispatch.lacked,
        .lacked_what = workers->hub.dispatch.lacked_what,
        .urgent_sent = workers->hub.dispatch.urgent_sent,
        .reads = workers->hub.store.reads,
        .unpacks_sent = workers->unpacks_sent,
        .unpacks_answered = workers->unpacks_answered,
        .asks = workers->hub.here.asks_sent,
        .keys = workers->hub.here.keys_asked };
}

/* ---- a sealed task as a task ----------------------------------------------- */

static void
wait_start(
    struct TaskWorkers* workers,
    struct ToriRS_Task* task,
    struct SealedWait* wait,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    int urgent)
{
    assert(workers);
    assert(wait);
    assert(!wait->workers);
    wait->workers = workers;
    wait->task = task;
    wait->kind = kind;
    wait->share = share;
    ToriRS_Trigger_Init(&wait->wake, "sealed task's part");
    wait->next = workers->waits;
    if( wait->next )
        wait->next->prev = wait;
    workers->waits = wait;
    TaskDesk_Await(
        &workers->desk, kind, share, in, urgent || (task && ToriRS_TaskWaited(task)), &wait->await);
    turn(workers);
}

/* One of them. */
struct SealedTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorkers* workers;
    enum TaskKind kind;
    uint64_t share;
    int now;
    int begun;
    struct TaskParcel* in;
    /* NULL: it answers once. */
    void (*take)(
        void* user,
        struct TaskParcel* part);
    void* user;
    struct SealedAnswer* answer;
    struct SealedWait wait;
};

static enum ToriRS_TaskStep
sealed_task_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct SealedTask* const self = (struct SealedTask*)task;
    struct ToriRS_TaskQueue const* const queue = Task_QueueOf(task);
    struct TaskParcel* part;

    (void)pass;
    PT_BEGIN(&self->pt);
    if( !self->begun )
    {
        part = self->in;
        self->in = NULL;
        wait_start(self->workers, task, &self->wait, self->kind, self->share, part,
            self->now || (queue != self->workers->sliced && queue != self->workers->drained));
    }
    for( ;; )
    {
        TASK_AWAIT_PART(self, &self->wait);
        part = wait_take(&self->wait);
        if( !part || !self->take )
            break;
        self->take(self->user, part);
    }
    self->answer->part = part;
    self->answer->status = part ? TASK_OK : wait_status(&self->wait);
    self->answer->ended = 1;
    PT_END(&self->pt);
}

static void
sealed_task_free(struct ToriRS_Task* task)
{
    struct SealedTask* const self = (struct SealedTask*)task;

    wait_end(&self->wait);
    TaskParcel_Free(self->in);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_sealed_task_vtable = { .step = sealed_task_step, .free = sealed_task_free };

static struct SealedTask*
sealed_task_new(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer,
    int now)
{
    struct SealedTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    assert(workers);
    assert(answer);
    assert(!answer->part);
    self->task.vtable = &k_sealed_task_vtable;
    snprintf(self->task.name, sizeof(self->task.name), "Make:%s", workers->hub.here.kinds[kind].name);
    self->workers = workers;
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
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer)
{
    return &sealed_task_new(workers, kind, share, in, answer, 0)->task;
}

struct ToriRS_Task*
CreateTask_SealedNow(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer)
{
    return &sealed_task_new(workers, kind, share, in, answer, 1)->task;
}

struct ToriRS_Task*
CreateTask_SealedParts(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    void (*take)(
        void* user,
        struct TaskParcel* part),
    void* user,
    struct SealedAnswer* answer)
{
    struct SealedTask* const self = sealed_task_new(workers, kind, share, in, answer, 0);

    assert(take);
    self->take = take;
    self->user = user;
    return &self->task;
}

struct ToriRS_Task*
CreateTask_SealedBegun(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer)
{
    struct SealedTask* const self = sealed_task_new(workers, kind, share, NULL, answer, 0);

    self->begun = 1;
    self->task.owner_answers = 1;
    wait_start(workers, &self->task, &self->wait, kind, share, in, 0);
    return &self->task;
}

/* ---- the shelf ------------------------------------------------------------ */

void
TaskWorkers_Shelve(
    struct TaskWorkers* workers,
    uint64_t key,
    struct TaskParcel* parcel)
{
    assert(workers);
    TaskStore_Shelve(&workers->hub.store, key, parcel);
}

void
TaskWorkers_Unshelve(
    struct TaskWorkers* workers,
    uint64_t key)
{
    assert(workers);
    TaskHub_Unshelve(&workers->hub, key);
}

/* ---- a deadline ----------------------------------------------------------- */

/* Run the queued task that `wait`'s is, or is awaited by, once. */
static void
run_waiter(struct SealedWait* wait)
{
    struct ToriRS_Task* task = wait->task;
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
    struct TaskWorkers* workers,
    int id)
{
    TaskDispatch_BringHere(&workers->hub.dispatch, OWNER_GAME, id);
    TaskDesk_Urgent(&workers->desk, id);
    turn(workers);
}

void
TaskWorkers_SetPatience(
    struct TaskWorkers* workers,
    int (*when)(
        void* user,
        struct ToriRS_Task const* task),
    void* user)
{
    assert(workers);
    assert(when);
    workers->when = when;
    workers->when_user = user;
}

int
TaskWorkers_Unpacking(struct TaskWorkers const* workers)
{
    assert(workers);
    return workers->unpacking;
}

void
TaskWorkers_WaitedFor(
    struct TaskWorkers* workers,
    struct ToriRS_Task* task)
{
    struct ToriRS_Trigger* const wake = task->park.trigger;
    struct SealedWait* wait = workers->waits;
    struct OwnTask* read;

    assert(workers);
    assert(task);
    assert(task->parked);
    while( wait && &wait->wake != wake )
        wait = wait->next;
    /* Another thread's work that is not a sealed task. */
    if( !wait || (wait->await.waiting == 0) )
        return;
    if( wait->kind == TASK_KIND_ARCHIVE_UNPACK )
    {
        bring_here(workers, wait->await.slots[0].id);
        return;
    }
    TaskDesk_Urgent(&workers->desk, wait->await.slots[0].id);
    turn(workers);
    /* A read that nobody waited for had not named its key: it is under way now. */
    read = task->parked && task->park.trigger == wake ? read_of(workers, wait) : NULL;
    if( read && wake->owner != ToriRS_TaskOwner(&read->task) )
        ToriRS_Trigger_Pass(wake, ToriRS_TaskOwner(&read->task));
}

int
TaskWorkers_FinishNow(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share)
{
    struct SealedWait* wait;
    struct SealedWait* next;
    int id;

    assert(workers);
    if( TaskDesk_Find(&workers->desk, kind, share) == 0 )
        return 0;
    /* It may have come already. */
    (void)TaskHub_Listen(&workers->hub);
    turn(workers);
    id = TaskDesk_Find(&workers->desk, kind, share);
    if( id != 0 )
        bring_here(workers, id);
    if( TaskDesk_Find(&workers->desk, kind, share) != 0 )
        return 0;
    for( wait = workers->waits; wait; wait = next )
    {
        next = wait->next;
        if( wait->kind == kind && wait->share == share && wait->task )
            run_waiter(wait);
    }
    return 1;
}
