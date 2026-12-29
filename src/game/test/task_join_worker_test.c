/*
 * THE JOIN, with its children's work on a worker: a task at the head of the
 * main queue starts four children, whose work ends in the reverse of the order
 * they were started in, and waits for them.
 *
 *   - the task posted behind it does not start until it has ended;
 *   - it is stepped twice: at its start, and once when the last child has
 *     ended, the refused one counted like the rest;
 *   - work it shares with somebody who does not wait -- a row of the want
 *     table -- is done once, and still comes when that row's scope is
 *     cancelled in the middle;
 *   - the cancelled scope's rows apply nothing.
 *
 * Then a head that awaits, itself, work already under way for somebody who does
 * not wait: it is done in the pump that asks, and not a second time. And a head
 * freed while its children are out.
 *
 * On the platform's worker, with a worker that may not be used, and with none.
 * The work is real sound renders of cache.osrs242, a few milliseconds each.
 *
 *   make -C src test-task-join-worker [TASK_TEST_ROOT=<directory>]
 *   make -C src test-task-join-worker-tsan
 */
#include "task/workers/task_workers.h"
#include "task/kinds/task_sequence_decode.h"
#include "task/kinds/task_sound_render.h"
#include "task/test/task_test.h"
#include "engine/asset_requests.h"
#include "game/rs_continuation.h"
#include "platform/platform_worker_thread.h"
#include "task/task_runner.h"

#include <assert.h>
#include <string.h>
#include <time.h>

/* What the children render; the fourth's work is refused. */
#define CHILDREN 4
#define REFUSED (CHILDREN - 1)
static int const k_effect[REFUSED] = { 8787, 2878, 3994 };
/* Rendered for a task of the landing queue alone. */
#define ROW_EFFECT 5852
/* A machine that stalls this thread lets two results land in one frame: the
 * order is then the queue's, and the case is played again. */
#define TRIES 50
/* A backstop: minutes, for a sanitizer on a busy machine. */
#define FRAMES_MAX 1000000
/* The rows' scope. */
#define VIEW 3

enum Where
{
    WHERE_WORKER,
    WHERE_WORKER_HELD,
    WHERE_HERE,
    WHERE_COUNT
};

/* Every read of this test is its own: there are none. */
struct PlatformX_IO
{
    int unused;
};

void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    (void)px;
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IODoor* door)
{
    (void)px;
    assert(door->active_count == 0);
    return 0;
}

struct Rig
{
    struct PlatformX_IO px;
    struct ToriRS_TriggerState triggers;
    struct TaskRunner main;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct ToriPlatform_WorkerThread* worker;
    struct TaskWorkers* task_workers;
    struct Assets* assets;
    struct RS_Pending* wants;
    struct TaskRunner landing;
    int allowed;
    /* What happened, in order: a child's number as it ends, HEAD, BEHIND. */
    int log[16];
    int log_count;
    /* Of the head. */
    int head_steps;
    int status[CHILDREN];
    int rows_applied;
    int rows_freed;
};

#define HEAD 100
#define BEHIND 101

static struct RSCache g_profile;
static struct RSCache_Dat2DiskArchive* g_record[REFUSED];
static struct RSCache_Dat2DiskArchive* g_row_record;

static uint64_t
now_us(void* user)
{
    struct timespec time;

    (void)user;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_nsec / 1000u;
}

static void
note(
    struct Rig* rig,
    int what)
{
    assert(rig->log_count < (int)(sizeof(rig->log) / sizeof(rig->log[0])));
    rig->log[rig->log_count++] = what;
}

/* ---- the rig ---------------------------------------------------------------- */

static void
runner_open(
    struct Rig* rig,
    struct TaskRunner* runner,
    int role)
{
    runner->queue = ToriRS_TaskQueue_New();
    runner->pass = ToriRS_Pass_New();
    runner->px = &rig->px;
    runner->role = role;
    runner->parallel = role != TASK_RUNNER_ROLE_MAIN;
    ToriRS_TaskQueue_SetTriggers(runner->queue, &rig->triggers);
    TaskRunner_SetClock(runner, now_us, NULL);
}

static void
runner_close(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_Pass_Free(runner->pass);
}

static void
rig_open(
    struct Rig* rig,
    enum Where where)
{
    memset(rig, 0, sizeof(*rig));
    runner_open(rig, &rig->main, TASK_RUNNER_ROLE_MAIN);
    runner_open(rig, &rig->parallel, TASK_RUNNER_ROLE_LOAD);
    runner_open(rig, &rig->background, TASK_RUNNER_ROLE_LATER);
    ToriRS_TaskQueue_SetChildren(rig->main.queue, rig->parallel.queue);
    ToriRS_TaskQueue_SetLater(rig->background.queue);
    if( where != WHERE_HERE )
        rig->worker = ToriPlatform_WorkerThread_New();
    if( rig->worker )
        ToriPlatform_WorkerThread_Start(rig->worker);
    rig->allowed = where == WHERE_WORKER;
    rig->task_workers = TaskWorkers_New(rig->background.queue, rig->parallel.queue, rig->worker);
    if( rig->worker )
        TaskWorkers_Pump(rig->task_workers, rig->allowed);
    rig->assets = Assets_New(&rig->triggers);
    rig->wants = RS_Pending_New();
    runner_open(rig, &rig->landing, TASK_RUNNER_ROLE_LANDING);
    ToriRS_TaskQueue_SetChildren(rig->landing.queue, rig->parallel.queue);
}

static void
rig_close(struct Rig* rig)
{
    runner_close(&rig->landing);
    RS_Pending_Free(rig->wants);
    runner_close(&rig->main);
    runner_close(&rig->parallel);
    runner_close(&rig->background);
    TaskWorkers_Free(rig->task_workers);
    ToriPlatform_WorkerThread_Free(rig->worker);
    Assets_Free(rig->assets);
}

/* A frame, as App_RunOnce orders it: arrivals, the loads, the landings, the
 * main queue with what it needs, then a slice of the rest. */
static void
frame(struct Rig* rig)
{
    struct timespec const nap = { 0, 100000 };
    int steps = 0;

    if( rig->worker )
        TaskWorkers_Pump(rig->task_workers, rig->allowed);
    (void)TaskRunner_PumpToStandstill(&rig->parallel, 1 << 20, &steps);
    (void)TaskRunner_Land(&rig->landing, 0);
    while( TaskRunner_Step(&rig->main) == TASK_RUNNER_PROGRESSED )
        (void)TaskRunner_PumpToStandstill(&rig->parallel, 1 << 20, &steps);
    (void)TaskRunner_RunNew(&rig->landing);
    (void)TaskRunner_PumpToStandstill(&rig->parallel, 1 << 20, &steps);
    (void)TaskRunner_RunUntil(&rig->background, now_us(NULL) + 500u);
    nanosleep(&nap, NULL);
}

/* ---- a task that awaits one piece of sealed work ----------------------------- */

struct Load
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Rig* rig;
    struct SealedAnswer answer;
    /* What the log is told when it ends; -1: nothing. */
    int number;
    /* Turns it lets the others have before it starts its work: a loop runs its
     * tasks in the order they are started. */
    int turns;
    enum TaskKind kind;
    uint64_t share;
    struct TaskParcel* in;
};

static void
drop_part(
    void* user,
    struct TaskParcel* part)
{
    (void)user;
    TaskParcel_Free(part);
}

static enum ToriRS_TaskStep
load_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Load* const self = (struct Load*)task;
    struct TaskParcel* in;

    PT_BEGIN(&self->pt);
    while( self->turns-- > 0 )
        PT_YIELD(&self->pt);
    in = self->in;
    self->in = NULL;
    TASK_AWAIT_TASK(self,
        CreateTask_SealedParts(
            self->rig->task_workers, self->kind, self->share, in, drop_part, NULL, &self->answer));
    if( self->number >= 0 )
        note(self->rig, self->number);
    if( self->number >= 0 && self->number < CHILDREN )
        self->rig->status[self->number] = (int)self->answer.status;
    /* As a load whose record is no good does. */
    if( self->answer.status != TASK_OK )
        PT_EXIT(&self->pt);
    PT_END(&self->pt);
}

static void
load_free(struct ToriRS_Task* task)
{
    struct Load* const self = (struct Load*)task;

    TaskParcel_Free(self->in);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_load = { .step = load_step, .free = load_free };

static struct ToriRS_Task*
new_load(
    struct Rig* rig,
    int number,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in)
{
    struct Load* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_load;
    snprintf(self->task.name, sizeof(self->task.name), "Load:%d", number);
    self->rig = rig;
    self->number = number;
    self->kind = kind;
    self->share = share;
    self->in = in;
    PT_INIT(&self->pt);
    return &self->task;
}

static struct ToriRS_Task*
new_render(
    struct Rig* rig,
    int number,
    int effect,
    struct RSCache_Dat2DiskArchive const* record)
{
    return new_load(rig, number, TASK_KIND_SOUND_RENDER, TaskSoundRender_Share(effect),
        TaskSoundRender_In(&g_profile, record->data, record->data_size));
}

static struct ToriRS_Task*
new_child(
    struct Rig* rig,
    int number)
{
    /* A sequence of no frames: the decode refuses it. */
    static char const k_empty[1] = { 0 };
    struct ToriRS_Task* const child =
        number == REFUSED ? new_load(rig, number, TASK_KIND_SEQUENCE_DECODE, 0,
                                TaskSequenceDecode_In(&g_profile, 1, k_empty, sizeof(k_empty)))
                          : new_render(rig, number, k_effect[number], g_record[number]);

    ((struct Load*)child)->turns = CHILDREN - 1 - number;
    return child;
}

/* ---- the head, and what is behind it ------------------------------------------ */

struct Head
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Rig* rig;
    int pending;
};

static enum ToriRS_TaskStep
head_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Head* const self = (struct Head*)task;

    (void)pass;
    self->rig->head_steps++;
    PT_BEGIN(&self->pt);
    for( int i = 0; i < CHILDREN; i++ )
        (void)Task_Spawn(&self->task, new_child(self->rig, i), &self->pending);
    TASK_AWAIT_TASKS(self, self->pending);
    note(self->rig, HEAD);
    PT_END(&self->pt);
}

static void
plain_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_head = { .step = head_step, .free = plain_free };

static enum ToriRS_TaskStep
behind_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Head* const self = (struct Head*)task;

    (void)pass;
    PT_BEGIN(&self->pt);
    note(self->rig, BEHIND);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_behind = { .step = behind_step, .free = plain_free };

static void
post(
    struct Rig* rig,
    struct ToriRS_TaskVTable* vtable,
    char const* name)
{
    struct Head* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = vtable;
    snprintf(self->task.name, sizeof(self->task.name), "%s", name);
    self->rig = rig;
    PT_INIT(&self->pt);
    TaskRunner_Post(&rig->main, &self->task);
}

/* ---- those who do not wait: rows of the landing queue ------------------------------ */

struct Row
{
    struct RS_Continuation cont;
    struct Rig* rig;
    int effect;
    struct RSCache_Dat2DiskArchive const* record;
};

static enum ToriRS_TaskStep
row_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Row* const self = RS_CONTINUATION_OF(struct Row, task);
    struct RS_Continuation* const row = &self->cont;

    PT_BEGIN(&self->cont.pt);
    (void)Task_Spawn(&row->task, new_render(self->rig, -1, self->effect, self->record), &row->spawned);
    TASK_AWAIT_TASKS(row, row->spawned);
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->cont.pt);
    self->rig->rows_applied++;
    PT_END(&self->cont.pt);
}

static void
row_free(struct ToriRS_Task* task)
{
    struct Row* const self = RS_CONTINUATION_OF(struct Row, task);

    self->rig->rows_freed++;
    RS_Continuation_Release(self->rig->wants, self->rig->assets, &self->cont);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct RS_ContinuationDef const k_row = {
    .name = "RowContinuation",
    .vtable = { .step = row_step, .free = row_free },
};

static void
start_row(
    struct Rig* rig,
    int effect,
    struct RSCache_Dat2DiskArchive const* record)
{
    struct Row* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->rig = rig;
    self->effect = effect;
    self->record = record;
    RS_Continuation_Start(rig->wants, rig->landing.queue, &self->cont, &k_row, 1, RS_PendingKey_Id(effect, 0), VIEW, 1, 0);
}

static int
cancel_view(struct Rig* rig)
{
    return RS_Pending_Cancel(rig->wants, (struct RS_PendingScope){ .kind = RS_PENDING_SCOPE_VIEW, .view = VIEW });
}

/* ---- the tests ------------------------------------------------------------------- */

static int
given(struct Rig const* rig)
{
    struct TaskWorkersStats const stats = TaskWorkers_Stats(rig->task_workers);

    return stats.here + stats.worker;
}

/* `cancel`: the scope of those who do not wait ends when the first two children
 * have; else its rows land. 0: the case did not come about: they did not end one
 * by one, or they had before the rows asked. */
static int
join_once(
    enum Where where,
    int cancel)
{
    struct Rig rig;
    int cancelled = 0;
    int one_by_one;
    int steps = 0;

    rig_open(&rig, where);
    post(&rig, &k_head, "Head");
    post(&rig, &k_behind, "Behind");
    frame(&rig);
    CHECK(rig.main.queue->head && rig.head_steps == 1, "the head waits for its children");
    /* The render that ends last, and one of its own. */
    start_row(&rig, k_effect[0], g_record[0]);
    start_row(&rig, ROW_EFFECT, g_row_record);
    (void)TaskRunner_RunNew(&rig.landing);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &steps);
    one_by_one = rig.log_count <= 1;
    for( int i = 0; i < FRAMES_MAX && (rig.main.queue->head || RS_Pending_Listed(rig.wants) > 0); i++ )
    {
        int const ended = rig.log_count;

        frame(&rig);
        one_by_one &= ended >= CHILDREN || rig.log_count - ended < 2 || rig.log[ended + 1] == HEAD;
        if( cancel && !cancelled && rig.log_count >= 2 )
        {
            CHECK(!one_by_one || rig.main.queue->head, "in the middle: the head still waits");
            cancelled = cancel_view(&rig);
        }
    }
    CHECK(rig.log_count == CHILDREN + 2, "all of it ran");
    for( int i = 0; i < CHILDREN; i++ )
        CHECK(!one_by_one || rig.log[i] == CHILDREN - 1 - i, "the children end in the reverse of their start");
    CHECK(rig.log[CHILDREN] == HEAD, "then the head goes on");
    CHECK(rig.log[CHILDREN + 1] == BEHIND, "and only then the task behind it");
    CHECK(rig.head_steps == 2, "the head is stepped at its start and at the last end");
    for( int i = 0; i < CHILDREN; i++ )
        CHECK((rig.status[i] == TASK_OK) == (i != REFUSED), "all but the refused one ended well");
    CHECK(!one_by_one || given(&rig) == CHILDREN + 1, "the shared render was done once");
    CHECK(!cancel || !one_by_one || cancelled == 2, "both rows were cancelled");
    CHECK(rig.rows_applied == 2 - cancelled, "a cancelled row applies nothing");
    for( int i = 0; i < FRAMES_MAX && (rig.parallel.queue->head || rig.background.queue->head); i++ )
        frame(&rig);
    CHECK(rig.rows_freed == 2 && rig.rows_applied == 2 - cancelled, "nor later");
    CHECK(rig.log_count == CHILDREN + 2, "and nothing ran twice");
    CHECK(TaskWorkers_Stats(rig.task_workers).worker == (where == WHERE_WORKER ? given(&rig) : 0), "on the worker, or none of it");
    CHECK(!rig.parallel.queue->head && !rig.background.queue->head, "nothing is left queued");
    rig_close(&rig);
    return one_by_one;
}

static void
test_join(
    enum Where where,
    int cancel)
{
    int tries = 0;

    while( tries < TRIES && !join_once(where, cancel) )
        tries++;
    CHECK(tries < TRIES, "the children ended one by one");
}

/* The head's own work is under way for a row: done now, here, once. */
static void
test_taken_over(enum Where where)
{
    struct Rig rig;
    int steps = 0;
    int landed = 0;

    rig_open(&rig, where);
    start_row(&rig, k_effect[0], g_record[0]);
    (void)TaskRunner_RunNew(&rig.landing);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &steps);
    CHECK(given(&rig) == 1 && rig.parallel.queue->head, "under way, and nobody waits");
    TaskRunner_Post(&rig.main, new_render(&rig, 0, k_effect[0], g_record[0]));
    post(&rig, &k_behind, "Behind");
    while( !landed && steps++ < FRAMES_MAX )
    {
        frame(&rig);
        landed = rig.log_count > 0;
    }
    CHECK(rig.log_count >= 1 && rig.log[0] == 0, "the head's comes");
    for( int i = 0; i < FRAMES_MAX && (rig.main.queue->head || RS_Pending_Listed(rig.wants) > 0); i++ )
        frame(&rig);
    CHECK(rig.log_count == 2 && rig.log[1] == BEHIND, "then the one behind");
    CHECK(rig.rows_applied == 1, "the row's comes too");
    CHECK(given(&rig) == 1, "of one render");
    rig_close(&rig);
}

/* A session that ends with the head's children out. */
static void
test_freed(enum Where where)
{
    struct Rig rig;

    rig_open(&rig, where);
    start_row(&rig, k_effect[0], g_record[0]);
    (void)TaskRunner_RunNew(&rig.landing);
    post(&rig, &k_head, "Head");
    post(&rig, &k_behind, "Behind");
    frame(&rig);
    CHECK(rig.main.queue->head && rig.head_steps == 1, "it waits");
    rig_close(&rig);
    CHECK(rig.rows_applied == 0 && rig.rows_freed == 1, "the row went without applying");
}

static struct RSCache_Dat2DiskArchive*
record_of(
    struct RSCache_Dat2Disk* disk,
    int effect)
{
    struct RSCache_Dat2DiskArchive* const record = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), effect);

    assert(record);
    return record;
}

int
main(
    int argc,
    char** argv)
{
    int const rounds = argc > 2 ? atoi(argv[2]) : 1;
    char path[1024];
    struct RSCache_Dat2Disk* disk;

    snprintf(path, sizeof(path), "%s/cache.osrs242", argc > 1 ? argv[1] : "..");
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !disk )
    {
        printf("%s is needed\n", path);
        return 2;
    }
    if( !RSCache_ProfileByName("osrs242", &g_profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &g_profile);
    for( int i = 0; i < REFUSED; i++ )
        g_record[i] = record_of(disk, k_effect[i]);
    g_row_record = record_of(disk, ROW_EFFECT);
    for( int round = 0; round < rounds; round++ )
    {
        for( int where = 0; where < WHERE_COUNT; where++ )
        {
            test_join(where, 0);
            test_join(where, 1);
            test_taken_over(where);
            test_freed(where);
        }
    }
    for( int i = 0; i < REFUSED; i++ )
        RSCache_Dat2DiskArchiveFree(g_record[i]);
    RSCache_Dat2DiskArchiveFree(g_row_record);
    RSCache_Dat2DiskFree(disk);
    return test_end("task_join_worker");
}
