/*
 * Sealed tasks on the client's task queues: a task that
 * awaits one is unsliced where it is needed now and sliced elsewhere; work on the
 * worker comes back when the worker may not be used, or when somebody cannot wait; each unit is asked of
 * the frame's ledger, where there is one. The work is real sound renders of
 * cache.osrs242.
 *
 *   make -C src test-task-workers [TASK_TEST_ROOT=<directory>]
 */
#include "task/workers/task_workers.h"

#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_archive_read.h"
#include "task/kinds/task_sample_decode.h"
#include "task/kinds/task_sound_render.h"
#include "task/test/task_test.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "task/task_runner.h"

#include <assert.h>
#include <string.h>
#include <time.h>

/* A long render, and a short one. */
#define LONG_EFFECT 8787
#define SHORT_EFFECT 2500

struct Rig
{
    struct PlatformX_IO* px;
    struct TaskRunner main;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct ToriPlatform_WorkerThread* worker;
    struct TaskWorkers* task_workers;
    int allowed;
};

static struct RSCache g_profile;
static struct RSCache_Dat2DiskArchive* g_long;
static struct RSCache_Dat2DiskArchive* g_short;

static uint64_t
now_us(void* user)
{
    struct timespec time;

    (void)user;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_nsec / 1000u;
}

static void
runner_open(
    struct Rig* rig,
    struct TaskRunner* runner,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->pass = ToriRS_Pass_New();
    runner->px = rig->px;
    runner->role = role;
    runner->parallel = role != TASK_RUNNER_ROLE_MAIN;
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
    int allowed)
{
    memset(rig, 0, sizeof(*rig));
    rig->px = PlatformX_IO_New();
    runner_open(rig, &rig->main, TASK_RUNNER_ROLE_MAIN);
    runner_open(rig, &rig->parallel, TASK_RUNNER_ROLE_LOAD);
    runner_open(rig, &rig->background, TASK_RUNNER_ROLE_LATER);
    rig->worker = ToriPlatform_WorkerThread_New();
    ToriPlatform_WorkerThread_Start(rig->worker);
    rig->task_workers = TaskWorkers_New(rig->background.queue, rig->parallel.queue, rig->worker);
    rig->allowed = allowed;
    TaskWorkers_Pump(rig->task_workers, allowed);
}

static void
rig_close(struct Rig* rig)
{
    runner_close(&rig->main);
    runner_close(&rig->parallel);
    runner_close(&rig->background);
    TaskWorkers_Free(rig->task_workers);
    ToriPlatform_WorkerThread_Free(rig->worker);
    PlatformX_IO_Free(rig->px);
}

/* A frame: the drained queue, then a 1 ms slice of the other. */
static void
frame(struct Rig* rig)
{
    struct timespec const nap = { 0, 100000 };
    int steps = 0;

    TaskWorkers_Pump(rig->task_workers, rig->allowed);
    (void)TaskRunner_PumpToStandstill(&rig->parallel, 1 << 20, &steps);
    (void)TaskRunner_RunUntil(&rig->background, now_us(NULL) + 1000u);
    nanosleep(&nap, NULL);
}

static struct TaskParcel*
sound(struct RSCache_Dat2DiskArchive const* archive)
{
    return TaskSoundRender_In(&g_profile, archive->data, archive->data_size);
}

/* ---- a task that awaits ---------------------------------------------------- */

struct Awaiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorkers* task_workers;
    struct SealedAnswer answer;
    int* parts;
    int* steps;
};

/* A part that came: counted. */
static void
count_part(
    void* user,
    struct TaskParcel* part)
{
    ++*(int*)user;
    TaskParcel_Free(part);
}

static enum ToriRS_TaskStep
awaiter_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Awaiter* const self = (struct Awaiter*)task;

    ++*self->steps;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self,
        CreateTask_SealedParts(self->task_workers, TASK_KIND_SOUND_RENDER, TaskSoundRender_Share(LONG_EFFECT), sound(g_long),
            count_part, self->parts, &self->answer));
    PT_END(&self->pt);
}

static void
awaiter_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_awaiter = { .step = awaiter_step, .free = awaiter_free };

static void
add_awaiter(
    struct Rig* rig,
    struct ToriRS_TaskQueue* queue,
    int* parts,
    int* steps)
{
    struct Awaiter* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    self->task.vtable = &k_awaiter;
    strcpy(self->task.name, "Awaiter");
    self->task_workers = rig->task_workers;
    self->parts = parts;
    self->steps = steps;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(queue, &self->task);
}

static void
test_await(void)
{
    struct Rig rig;
    int parts[2] = { 0 };
    int steps[2] = { 0 };
    int pumped = 0;
    int frames = 0;

    rig_open(&rig, 1);
    add_awaiter(&rig, rig.main.queue, &parts[0], &steps[0]);
    (void)TaskRunner_PumpToStandstill(&rig.main, 1 << 20, &pumped);
    CHECK(parts[0] == 1 && steps[0] == 1 && !rig.main.queue->head, "on the main queue: done on the spot");
    CHECK(TaskWorkers_Stats(rig.task_workers).here == 1, "here, whatever the worker could do");
    rig_close(&rig);

    rig_open(&rig, 0);
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    while( rig.parallel.queue->head && frames++ < 10000 )
        frame(&rig);
    CHECK(parts[1] == 2 && steps[1] == 4, "two awaiters, each stepped at its start and at its part");
    CHECK(TaskWorkers_Stats(rig.task_workers).here == 1, "of one render");
    CHECK(frames > 2, "which is sliced");
    /* Freed while it waits: its work is let go. */
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    frame(&rig);
    rig_close(&rig);
    CHECK(parts[1] == 2, "nothing more came");
}

/* What a wait between frames goes by (TaskWorkers_Busy): the worker has it, and
 * once its last answer is taken, nothing is to be waited for. */
static void
test_worker_busy(void)
{
    struct Rig rig;
    int parts[2] = { 0 };
    int steps[2] = { 0 };
    int pumps = 0;

    rig_open(&rig, 0);
    add_awaiter(&rig, rig.parallel.queue, &parts[0], &steps[0]);
    while( rig.parallel.queue->head )
    {
        frame(&rig);
        CHECK(
            !TaskWorkers_Busy(rig.task_workers),
            "a run that may not use the worker never has it busy");
    }
    rig_close(&rig);

    rig_open(&rig, 1);
    if( ToriPlatform_WorkerThread_Budget(rig.worker)->workers == 0 )
    {
        rig_close(&rig);
        return;
    }
    CHECK(!TaskWorkers_Busy(rig.task_workers), "nothing was asked for");
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    frame(&rig);
    CHECK(TaskWorkers_Stats(rig.task_workers).worker == 1, "the worker's");
    while( TaskWorkers_Busy(rig.task_workers) && pumps++ < 100000 )
    {
        struct timespec const nap = { 0, 100000 };

        CHECK(steps[1] == 1, "no answer while it is busy");
        nanosleep(&nap, NULL);
        TaskWorkers_Pump(rig.task_workers, 1);
    }
    CHECK(pumps > 0, "it was busy");
    frame(&rig);
    CHECK(parts[1] == 1 && !rig.parallel.queue->head, "and not once its answer was taken");
    rig_close(&rig);
}

static void
test_finish_now(void)
{
    struct Rig rig;
    int parts = 0;
    int steps = 0;

    for( int allowed = 0; allowed < 2; allowed++ )
    {
        parts = 0;
        rig_open(&rig, allowed);
        CHECK(!TaskWorkers_FinishNow(rig.task_workers, TASK_KIND_SOUND_RENDER, TaskSoundRender_Share(LONG_EFFECT)),
            "nothing is under way");
        add_awaiter(&rig, rig.parallel.queue, &parts, &steps);
        {
            int pumped = 0;
            (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
        }
        CHECK(parts == 0 && TaskWorkers_Stats(rig.task_workers).worker == allowed, "under way, here or on the worker");
        CHECK(TaskWorkers_FinishNow(rig.task_workers, TASK_KIND_SOUND_RENDER, TaskSoundRender_Share(LONG_EFFECT)), "finished");
        CHECK(parts == 1 && !rig.parallel.queue->head, "and its awaiter has run to its end");
        for( int i = 0; i < 20; i++ )
            frame(&rig);
        CHECK(parts == 1, "the worker's own answer is not taken twice");
        rig_close(&rig);
    }
}

/* ---- the worker taken away -------------------------------------------------- */

/* A sound made for one that only looks. */
static struct ToriRS_Task*
add_begun(
    struct Rig* rig,
    struct RSCache_Dat2DiskArchive const* archive,
    struct SealedAnswer* answer)
{
    struct ToriRS_Task* const maker =
        CreateTask_SealedBegun(rig->task_workers, TASK_KIND_SOUND_RENDER, 0, sound(archive), answer);

    ToriRS_TaskQueue_Add(rig->background.queue, maker);
    return maker;
}

/* Work that nobody waits for in a task, some of it on the worker when the run locks: it
 * comes back, and all of it ends. */
static void
test_withdrawn(void)
{
    for( int allowed = 0; allowed < 2; allowed++ )
    {
        struct RSCache_Dat2DiskArchive const* const what[3] = { g_long, g_short, g_long };
        struct SealedAnswer made[4] = { 0 };
        struct ToriRS_Task* maker;
        struct Rig rig;
        int ended = 0;

        rig_open(&rig, allowed);
        for( int i = 0; i < 3; i++ )
            (void)add_begun(&rig, what[i], &made[i]);
        for( int i = 0; i < 10000 && ended < 3; i++ )
        {
            if( i == 1 )
                rig.allowed = 0;
            frame(&rig);
            ended = 0;
            for( int k = 0; k < 3; k++ )
                ended += made[k].ended;
        }
        CHECK(ended == 3, "all three end");
        for( int i = 0; i < 3; i++ )
        {
            CHECK(made[i].part && made[i].status == TASK_OK, "each with its result");
            TaskParcel_Free(made[i].part);
        }
        CHECK(!allowed || TaskWorkers_Stats(rig.task_workers).worker > 0, "the worker was used");
        CHECK(ToriRS_TaskQueue_Empty(rig.background.queue), "nothing is left queued");
        /* One let go half way. */
        maker = add_begun(&rig, g_long, &made[3]);
        frame(&rig);
        CHECK(!made[3].ended, "it is under way");
        ToriRS_TaskQueue_Remove(rig.background.queue, maker);
        rig_close(&rig);
    }
}

/* ---- what the work reads ----------------------------------------------------- */

struct Reader
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorkers* task_workers;
    struct SealedAnswer answer;
    int now;
    int at;
    int samples[2];
    int* parts;
};

static enum ToriRS_TaskStep
reader_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Reader* const self = (struct Reader*)task;

    PT_BEGIN(&self->pt);
    /* Those that somebody waits for now, each a task that answers once. */
    for( self->at = 0; self->now && self->at < 2; self->at++ )
    {
        TASK_AWAIT_TASK(self,
            CreateTask_SealedNow(self->task_workers, TASK_KIND_SAMPLE_DECODE, 0,
                TaskSampleDecode_In(&g_profile, 0, &(struct TaskSampleId){ 1, self->samples[self->at] }, 1), &self->answer));
        CHECK(self->answer.status == TASK_OK, "it ended well");
        ++*self->parts;
        TaskParcel_Free(self->answer.part);
        self->answer.part = NULL;
    }
    if( self->now )
        PT_EXIT(&self->pt);
    TASK_AWAIT_TASK(self,
        CreateTask_SealedParts(self->task_workers, TASK_KIND_SAMPLE_DECODE, 0,
            TaskSampleDecode_In(&g_profile, 0,
                (struct TaskSampleId[2]){ { 1, self->samples[0] }, { 1, self->samples[1] } }, 2),
            count_part, self->parts, &self->answer));
    CHECK(self->answer.status == TASK_OK, "it ended well");
    PT_END(&self->pt);
}

static void
reader_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_reader = { .step = reader_step, .free = reader_free };

static struct ToriRS_Task*
add_reader(
    struct Rig* rig,
    int now,
    int a,
    int b,
    int* parts)
{
    struct Reader* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    self->task.vtable = &k_reader;
    strcpy(self->task.name, "Reader");
    self->task_workers = rig->task_workers;
    self->now = now;
    self->samples[0] = a;
    self->samples[1] = b;
    self->parts = parts;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(rig->parallel.queue, &self->task);
    return &self->task;
}

/* Work somebody waits for is read and done in one pump of the drained queue;
 * the rest reads in the time of the sliced one; one read serves both, and what
 * a waiting task waits for is, in the end, a read. */
static void
test_reads(struct RSCache_Dat2Disk* disk)
{
    struct Rig rig;
    struct ToriRS_Task* waiting;
    char chain[512];
    int parts[3] = { 0 };
    int pumped = 0;
    int frames = 0;

    rig_open(&rig, 0);
    PlatformX_IO_InitDat2Disk(rig.px, disk);
    (void)add_reader(&rig, 0, 1, 2, &parts[0]);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    CHECK(parts[0] == 0 && !ToriRS_TaskQueue_Empty(rig.background.queue), "sliced: its reads wait for the sliced queue's time");
    waiting = add_reader(&rig, 1, 2, 3, &parts[1]);
    (void)ToriRS_TaskQueue_RunTask(rig.parallel.queue, rig.parallel.pass, waiting);
    CHECK(ToriRS_TaskChainFormat(waiting, chain, sizeof(chain)) == TORIRS_CHAIN_RUNNING && strstr(chain, "SealedRead"),
        "it waits for the task that reads");
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    CHECK(parts[1] == 2, "now: done in the pump it was started in");
    while( parts[0] < 2 && frames++ < 1000 )
        frame(&rig);
    for( int i = 0; i < 4; i++ )
        frame(&rig);
    CHECK(parts[0] == 2, "and the other in its time");
    CHECK(TaskWorkers_Stats(rig.task_workers).reads == 3, "three effects between them, three reads");
    CHECK(ToriRS_TaskQueue_Empty(rig.parallel.queue) && ToriRS_TaskQueue_Empty(rig.background.queue), "nothing is left queued");
    /* Freed with the reads of both queues still to be made. */
    (void)add_reader(&rig, 0, 4, 5, &parts[2]);
    (void)add_reader(&rig, 1, 6, 7, &parts[2]);
    (void)TaskRunner_Step(&rig.parallel);
    rig_close(&rig);
}

/* Where there is no worker thread and one queue, as a worker's own runner is. */
static void
test_alone(struct RSCache_Dat2Disk* disk)
{
    struct Rig rig;
    int parts = 0;
    int pumped = 0;

    memset(&rig, 0, sizeof(rig));
    rig.px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(rig.px, disk);
    runner_open(&rig, &rig.parallel, TASK_RUNNER_ROLE_LOAD);
    rig.task_workers = TaskWorkers_New(rig.parallel.queue, rig.parallel.queue, NULL);
    (void)add_reader(&rig, 1, 1, 2, &parts);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    CHECK(parts == 2 && !rig.parallel.queue->head, "all of it on the one queue");
    runner_close(&rig.parallel);
    TaskWorkers_Free(rig.task_workers);
    PlatformX_IO_Free(rig.px);
}

/* ---- the frame's ledger ----------------------------------------------------- */

/* A render the ledger has no room for waits, without holding the frame, and is
 * let through when it has waited its frames. */
static void
test_ledger(void)
{
    struct Rig rig;
    struct Ledger ledger;
    struct SealedAnswer made = { 0 };
    int frames = 0;

    rig_open(&rig, 0);
    Ledger_Init(&ledger, now_us, NULL);
    ledger.kind[LEDGER_SOUND].us_per_amount = 1000000.0f;
    (void)add_begun(&rig, g_short, &made);
    while( !made.ended && frames < 1000 )
    {
        uint64_t const start = now_us(NULL);

        Ledger_Open(&ledger, start, 16667);
        Ledger_Drawn(&ledger, start + 16667);
        rig.background.ledger = &ledger;
        frame(&rig);
        rig.background.ledger = NULL;
        frames++;
    }
    CHECK(made.part, "it is made");
    TaskParcel_Free(made.part);
    CHECK(frames > 4 && frames < 100, "after it was passed over, and not for long");
    CHECK(!rig.background.queue->head, "nothing is left queued");
    rig_close(&rig);
}

/* ---- unpacking what was read ------------------------------------------------ */

/* Awaits one archive. */
struct Unpacked
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorkers* task_workers;
    struct SealedAnswer answer;
    uint64_t key;
    int* size;
};

static enum ToriRS_TaskStep
unpacked_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Unpacked* const self = (struct Unpacked*)task;
    struct TaskParcel* part;

    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self,
        CreateTask_SealedNow(
            self->task_workers, TASK_KIND_ARCHIVE_READ, 0, TaskArchiveRead_In(&self->key, 1), &self->answer));
    part = self->answer.part;
    *self->size = TASK_PARCEL_READ_ROOT(part, struct TaskArchiveBytes)->size;
    TaskParcel_Free(part);
    PT_END(&self->pt);
}

static void
unpacked_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_unpacked = { .step = unpacked_step, .free = unpacked_free };

static void
add_unpacked(
    struct Rig* rig,
    int table,
    int archive,
    int* size)
{
    struct Unpacked* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    self->task.vtable = &k_unpacked;
    strcpy(self->task.name, "Unpacked");
    self->task_workers = rig->task_workers;
    self->key = TaskArchiveBytes_Key(table, archive);
    self->size = size;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(rig->parallel.queue, &self->task);
}

static int
when(
    void* user,
    struct ToriRS_Task const* task)
{
    CHECK(TaskWorkers_IsRead(task), "asked of the task that read it");
    return *(int*)user;
}

static struct ToriRS_Task*
read_task(struct Rig* rig)
{
    for( struct ToriRS_Task* task = rig->parallel.queue->head; task; task = task->next )
        if( TaskWorkers_IsRead(task) )
            return task;
    return NULL;
}

/* A config group of 5 MB, and a sprite asked for behind it. `how`: 0: neither may
 * wait; 1: both, with no worker; 2: with one; 3 and 4: as 1 and 2, and then the group is
 * wanted at once. */
static void
test_unpacking(
    struct RSCache_Dat2Disk* disk,
    int how)
{
    int patience = how > 0 ? TASK_WHEN_THERE_IS_TIME : TASK_NOW;
    int sizes[2] = { 0 };
    int small_first = 0;
    int frames = 0;
    int pumped = 0;
    struct Rig rig;

    rig_open(&rig, how == 2 || how == 4);
    PlatformX_IO_InitDat2Disk(rig.px, disk);
    TaskWorkers_SetPatience(rig.task_workers, when, &patience);
    add_unpacked(&rig, RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_LOCS, &sizes[0]);
    add_unpacked(&rig, RSCACHE_DAT2_TABLE_SPRITES, 0, &sizes[1]);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    CHECK((rig.parallel.queue->head == NULL) == (how == 0), "at once only what may not wait");
    CHECK(TaskWorkers_Unpacking(rig.task_workers) == (how == 0 ? 0 : 2), "the rest is being unpacked");
    CHECK(TaskWorkers_Stats(rig.task_workers).unpacks_sent == (how == 2 || how == 4), "the large one alone on the worker");
    if( how >= 3 )
    {
        TaskWorkers_WaitedFor(rig.task_workers, read_task(&rig));
        (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
        CHECK(sizes[0] > 2000000 && sizes[1] == 0, "the one it was asked of, and no other");
        TaskWorkers_WaitedFor(rig.task_workers, read_task(&rig));
        (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
        CHECK(!rig.parallel.queue->head, "without a frame");
    }
    for( ; rig.parallel.queue->head && frames < 10000; frames++ )
    {
        frame(&rig);
        small_first |= sizes[1] > 0 && sizes[0] == 0;
    }
    CHECK(sizes[0] > 2000000 && sizes[1] > 0, "both archives");
    CHECK(how != 1 || (small_first && frames > 3), "in slices, the small one past the large one");
    CHECK(TaskWorkers_Unpacking(rig.task_workers) == 0, "nothing is left");
    rig_close(&rig);
}

/* The first read an executor ever makes is one that the frame budget holds, as at the
 * map editor's start: nothing went to the worker before it. It goes there once it is
 * answered, like any other; or is unpacked in slices, with no worker. */
static void
test_first_read_held(
    struct RSCache_Dat2Disk* disk,
    int allowed)
{
    int patience = TASK_WHEN_THERE_IS_TIME;
    int size = 0;
    int frames = 0;
    int pumped = 0;
    struct PlatformIOBudgetStats budget;
    struct Ledger ledger;
    struct Rig rig;

    rig_open(&rig, allowed);
    PlatformX_IO_InitDat2Disk(rig.px, disk);
    TaskWorkers_SetPatience(rig.task_workers, when, &patience);
    /* A frame that was over a second ago: it has room for no read. */
    Ledger_Init(&ledger, now_us, NULL);
    Ledger_Open(&ledger, now_us(NULL) - 1000000u, 16667);
    Ledger_Drawn(&ledger, 0);
    PlatformX_IO_BudgetWindow(rig.px, &ledger);
    (void)PlatformX_IO_BudgetScope(rig.px, PLATFORM_IO_SCOPE_BUDGETED);
    add_unpacked(&rig, RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_LOCS, &size);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    PlatformX_IO_BudgetStats(rig.px, &budget);
    CHECK(budget.held_total == 1, "the first read is held");
    (void)PlatformX_IO_BudgetScope(rig.px, PLATFORM_IO_SCOPE_FLUSH);
    (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
    CHECK(PlatformX_IO_BudgetHeld(rig.px) == 0, "and answered");
    CHECK(TaskWorkers_Stats(rig.task_workers).unpacks_sent == allowed, "on the worker, if there is one");
    for( ; rig.parallel.queue->head && frames < 10000; frames++ )
        frame(&rig);
    CHECK(size > 2000000, "the archive");
    PlatformX_IO_BudgetWindow(rig.px, NULL);
    rig_close(&rig);
}

int
main(
    int argc,
    char** argv)
{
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
    g_long = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), LONG_EFFECT);
    g_short = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), SHORT_EFFECT);
    assert(g_long);
    assert(g_short);
    test_await();
    test_worker_busy();
    test_finish_now();
    test_withdrawn();
    test_reads(disk);
    test_alone(disk);
    test_ledger();
    for( int how = 0; how < 5; how++ )
        test_unpacking(disk, how);
    test_first_read_held(disk, 0);
    test_first_read_held(disk, 1);
    RSCache_Dat2DiskArchiveFree(g_long);
    RSCache_Dat2DiskArchiveFree(g_short);
    RSCache_Dat2DiskFree(disk);
    return test_end("task_workers");
}
