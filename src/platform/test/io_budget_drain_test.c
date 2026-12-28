/*
 * test-io-budget-drain: work the MAIN queue waits on is never budgeted.
 *
 * Three real queues (main FIFO, parallel, deferred) on one real PlatformX_IO
 * reading a real dat1 cache, on a clock the test drives
 * (PlatformX_IO_SetBudgetClock: every clock read is 100 us later). A deferred
 * "gather" fans 30 loads out on the parallel queue, and the parallel pump
 * answers what one 1,000-us window pays for: the rest is held. Then two
 * main-queue tasks wait:
 *
 *   - one on a load the GATHER started, whose read is held (it waits on that
 *     load's end: a trigger the load owns);
 *   - one on a load of its own, started in the drain's own pass of the
 *     parallel queue, while the held list is long (its read joins the tail).
 *
 * The drain below is the App's (app_main_queue.c app_drain_main_body), step for
 * step: settle the main queue; while its head is parked, one BUDGETED pass of the
 * parallel queue. What the head waits for has the mark (task_trigger.h): its held read
 * is answered when it gets it, and none it asks for later is held. Both
 * tasks must end in ONE drain, with the window long spent and the gather's
 * reads still held behind them: neither waited for a window, and nothing was
 * flushed to get them through.
 */

#include "asyncio.h"
#include "engine/asset_load_task.h"
#include "engine/asset_requests.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
static int g_ok;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
            g_ok++;                                                                                \
        else                                                                                       \
        {                                                                                          \
            g_fail++;                                                                              \
            printf("FAIL: %s:%d: %s -- ", __FILE__, __LINE__, #cond);                              \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static uint64_t g_now = 1000;

static uint64_t
test_clock(void* ud)
{
    (void)ud;
    g_now += 100;
    return g_now;
}

static void
test_task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

/* A load: one dat1 model read, then it ends. */
struct Load
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    int model;
    int* ended;
};

static enum ToriRS_TaskStep
Load_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Load* self = (struct Load*)base;

    PT_BEGIN(&self->pt);
    ToriRS_IO_QueueCache(pass->door, &self->ask, 0, RSCACHE_DAT1_DISK_TABLE_MODELS, self->model, TORIRS_IO_CACHE_DAT1);
    PT_TASK_AWAIT_READ(&self->ask);
    if( self->ask.item.data )
        RSCache_Dat1DiskArchiveFree(self->ask.item.data);
    self->ask.item.data = NULL;
    ToriRS_IO_ClearItem(&self->ask.item);
    if( self->ended )
        (*self->ended)++;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_load_vtable = { .step = Load_Step, .free = test_task_free_libc };

static struct Load*
new_load(
    int model,
    int* ended)
{
    struct Load* t = calloc(1, sizeof(*t));
    assert(t);
    t->task.vtable = &k_load_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "load:%d", model);
    t->model = model;
    t->ended = ended;
    PT_INIT(&t->pt);
    return t;
}

/* The gather: 30 loads on the parallel queue, counted on its join. */
struct Gather
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* parallel;
    struct Load* loads[30];
    int pending;
};

/* Set as the gather ends: the task itself is freed with its end. */
static int g_gather_ended;

static enum ToriRS_TaskStep
Gather_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Gather* self = (struct Gather*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    for( int i = 0; i < 30; i++ )
    {
        self->loads[i] = new_load(100 + i, NULL);
        ToriRS_TaskQueue_AddParallelPoolSubTask(self->parallel, &self->loads[i]->task, &self->pending);
    }
    TASK_AWAIT_COUNT(&self->task, &self->pt, TORIRS_TASK_WAIT_JOIN, &self->pending);
    g_gather_ended = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_gather_vtable = { .step = Gather_Step, .free = test_task_free_libc };

/* A main-queue task: waits for the end of `shared` (a load the gather
 * started), or starts a load of its own and joins it. */
struct Waiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* parallel;
    struct Load* shared;
    int own_model;
    int pending;
    int* done;
};

static enum ToriRS_TaskStep
Waiter_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Waiter* self = (struct Waiter*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    if( self->shared )
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_ASSET, ToriRS_TaskEnded(&self->shared->task));
    else
    {
        ToriRS_TaskQueue_AddParallelPoolSubTask(self->parallel, &new_load(self->own_model, NULL)->task, &self->pending);
        TASK_AWAIT_COUNT(&self->task, &self->pt, TORIRS_TASK_WAIT_JOIN, &self->pending);
    }
    (*self->done)++;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_waiter_vtable = { .step = Waiter_Step, .free = test_task_free_libc };

static struct Waiter*
new_waiter(
    char const* name,
    struct ToriRS_TaskQueue* parallel,
    struct Load* shared,
    int own_model,
    int* done)
{
    struct Waiter* t = calloc(1, sizeof(*t));
    assert(t);
    t->task.vtable = &k_waiter_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "%s", name);
    t->parallel = parallel;
    t->shared = shared;
    t->own_model = own_model;
    t->done = done;
    PT_INIT(&t->pt);
    return t;
}

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int parallel,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->pass = ToriRS_Pass_New();
    runner->px = px;
    runner->parallel = parallel;
    runner->role = role;
}

/* What the App's hooks do (app/work/app_waited.c). */
struct Hooked
{
    struct PlatformX_IO* px;
    struct Assets* assets;
    struct ToriRS_TaskQueue* parallel;
    struct ToriRS_TaskQueue* deferred;
};

static struct Hooked g_hooked;

static void
waited_counted(
    void* user,
    int const* count)
{
    struct Hooked* const h = user;

    AssetLoadTask_MarkCounted(h->assets, count, h->parallel, h->deferred);
}

static void
waited_parked(
    void* user,
    struct ToriRS_Task* task)
{
    struct Hooked* const h = user;

    if( task->park.kind == TORIRS_TASK_WAIT_READ )
        (void)PlatformX_IO_Expedite(h->px, &ToriRS_IO_AskOfTrigger(task->park.trigger)->item);
}

static int
may_hold(
    void* user,
    struct ToriRS_IOItem const* item)
{
    (void)user;
    return !ToriRS_TaskWaited(ToriRS_IO_AskOf(item)->landed.subs);
}

/* The App's drain, step for step (app_drain_main_body). Returns its rounds. */
static int
drain(
    struct TaskRunner* main_queue,
    struct TaskRunner* parallel,
    struct PlatformX_IO* px)
{
    int rounds = 0;

    for( ;; )
    {
        enum TaskRunnerStat stat = TaskRunner_SettleFrame(main_queue);
        int scope;

        if( stat != TASK_RUNNER_WAITING || !TaskRunner_HeadParked(main_queue) )
            break;
        scope = PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
        (void)TaskRunner_Step(parallel);
        (void)PlatformX_IO_BudgetScope(px, scope);
        rounds++;
        if( !parallel->progressed || rounds > 100 )
            break;
    }
    return rounds;
}

/* A frame with room for `us` of sliced work. */
static struct Ledger g_ledger;

static void
window(
    struct PlatformX_IO* px,
    uint32_t us)
{
    Ledger_Open(&g_ledger, test_clock(NULL), us * LEDGER_FLOOR_DIV);
    Ledger_Drawn(&g_ledger, 0);
    PlatformX_IO_BudgetWindow(px, &g_ledger);
}

int
main(
    int argc,
    char** argv)
{
    char const* dat1_dir = argc > 1 ? argv[1] : "../cache254.lostcity";
    struct PlatformX_IO* px = PlatformX_IO_New();
    struct RSCache_Dat1Disk* dat1 = RSCache_Dat1DiskNewFromDirectory(dat1_dir);
    struct TaskRunner main_queue;
    struct TaskRunner parallel;
    struct TaskRunner deferred;
    struct Assets* assets;
    struct Gather* gather;
    struct PlatformIOBudgetStats s;
    int steps = 0;
    int done = 0;
    int held_after_gather;

    assert(px);
    if( !dat1 )
    {
        fprintf(stderr, "io_budget_drain_test: no dat1 cache at %s\n", dat1_dir);
        return 1;
    }
    PlatformX_IO_InitDat1Disk(px, dat1);
    PlatformX_IO_SetBudgetClock(px, test_clock, NULL);
    Ledger_Init(&g_ledger, test_clock, NULL);
    runner_init(&main_queue, px, 0, TASK_RUNNER_ROLE_NONE);
    runner_init(&parallel, px, 1, TASK_RUNNER_ROLE_NONE);
    runner_init(&deferred, px, 1, TASK_RUNNER_ROLE_NONE);
    ToriRS_TaskQueue_SetDeferred(deferred.queue);
    /* One trigger state for the three queues and the assets table, as the
     * App's runners share theirs: a task parked on a load wakes wherever it
     * waits. */
    ToriRS_TaskQueue_SetTriggers(parallel.queue, ToriRS_TaskQueue_Triggers(main_queue.queue));
    ToriRS_TaskQueue_SetTriggers(deferred.queue, ToriRS_TaskQueue_Triggers(main_queue.queue));
    assets = Assets_New(ToriRS_TaskQueue_Triggers(main_queue.queue));
    g_hooked = (struct Hooked){ px, assets, parallel.queue, deferred.queue };
    ToriRS_TaskQueue_Triggers(main_queue.queue)->hooks = (struct ToriRS_WaitedHooks){
        .counted = waited_counted, .parked = waited_parked, .user = &g_hooked };
    ToriRS_TaskQueue_SetWaitedFor(main_queue.queue);
    PlatformX_IO_SetHoldFilter(px, may_hold, NULL);
    assert(assets);

    /* The REBUILD's frame: the gather fans out, the parallel pump answers
     * one window's worth. */
    window(px, 1000);
    gather = calloc(1, sizeof(*gather));
    assert(gather);
    gather->task.vtable = &k_gather_vtable;
    snprintf(gather->task.name, sizeof(gather->task.name), "gather");
    gather->parallel = parallel.queue;
    PT_INIT(&gather->pt);
    ToriRS_TaskQueue_Add(deferred.queue, &gather->task);
    (void)TaskRunner_Step(&deferred);
    {
        int const scope = PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
        (void)TaskRunner_PumpToStandstill(&parallel, 1000, &steps);
        (void)PlatformX_IO_BudgetScope(px, scope);
    }
    held_after_gather = PlatformX_IO_BudgetHeld(px);
    printf("drain: the gather's 30 loads, %d held after one window\n", held_after_gather);
    CHECK(held_after_gather >= 20, "only %d of 30 held: the window paid for too many", held_after_gather);
    CHECK(gather->loads[29]->ask.item.pending == 1, "the gather's last load is not held");

    /* Packets: one waits on the gather's last (held) load; one starts its own
     * load in the drain's own pass. The window is spent. */
    TaskRunner_Post(&main_queue, &new_waiter("waits-on-gather", parallel.queue, gather->loads[29], 0, &done)->task);
    TaskRunner_Post(&main_queue, &new_waiter("own-load", parallel.queue, NULL, 500, &done)->task);
    {
        int const rounds = drain(&main_queue, &parallel, px);
        printf("drain: %d rounds, %d of 2 main tasks done, %d still held\n", rounds, done,
            PlatformX_IO_BudgetHeld(px));
    }
    CHECK(done == 2, "%d of 2 main-queue tasks ended in one drain", done);
    CHECK(main_queue.queue->head == NULL, "the main queue still has %s", main_queue.queue->head ? main_queue.queue->head->name : "-");
    PlatformX_IO_BudgetStats(px, &s);
    CHECK(s.expedited == 1, "expedited %llu (the gather's load; the main task's own is never held)", (unsigned long long)s.expedited);
    CHECK(s.flushed == 0, "flushed %llu: the drain answered everything held", (unsigned long long)s.flushed);
    CHECK(PlatformX_IO_BudgetHeld(px) >= held_after_gather - 2,
        "the drain answered %d of the gather's held reads (it needed 1)", held_after_gather - PlatformX_IO_BudgetHeld(px));
    CHECK(!g_gather_ended, "the gather ended inside the drain");

    /* Then the windows answer the rest; the gather ends. */
    for( int w = 0; w < 100 && !g_gather_ended; w++ )
    {
        int const scope = PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
        window(px, 1000);
        (void)TaskRunner_PumpToStandstill(&parallel, 1000, &steps);
        (void)PlatformX_IO_BudgetScope(px, scope);
        (void)TaskRunner_Step(&deferred);
    }
    CHECK(g_gather_ended, "the gather did not end in 100 windows (%d held)", PlatformX_IO_BudgetHeld(px));

    PlatformX_IO_Free(px);
    RSCache_Dat1DiskFree(dat1);
    printf("io_budget_drain_test: %d ok, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
