/*
 * The worker program's runner (taskworker.h, TaskWorker_Runner): the game
 * thread's loading path -- a task queue with its own trigger state, an Assets
 * table on it with the cache loaders, a dat2 cache provider instance, and the
 * worker IO executor over the persisted store -- owned by one program and
 * stepped by it beside its halves.
 *
 * WHY ITS OWN LOOP, not TaskRunner_Step with an executor field: TaskRunner_Step
 * is the game thread's frame contract -- queue roles, the pump guarantee
 * across a frame, RENDER, the paced main queue, its telemetry and profiling
 * rows -- and calls Platform_IO_Pump/Process by name. A worker's runner has
 * one queue, no frame, no role and no telemetry; what it needs of the pass is
 * the part ToriRS_TaskQueue_RunTask already is (run a task, park or reap it)
 * plus the executor. A field on the game thread's runner would have put a
 * branch and a second executor into the one loop every frame runs, for a pass
 * of twenty lines; this way the game thread's runner is not touched at all.
 *
 * Only a program whose halves ask for it links this file (the world rebuild's
 * half): the program reaches it through TaskWorker_RunnerOps.
 */
#include "taskworker/taskworker_internal.h"

#include "coop/bridge/coop_bridge.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_io.h"

#include <rscache.h>

#include <assert.h>
#include <string.h>

/* The runner and what only this file reads. */
struct TaskWorker_RunnerOwn
{
    struct TaskWorker_Runner pub;
    struct Dat2BuildCache* bc;
    struct RSCache profile;
    /* Where its loaders' sealed decodes run: this thread, off its one queue. */
    struct CoopBridge* coop;
};

static uint64_t
runner_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

/* A task of the queue can run now: not parked, not waiting on its read. */
static int
runner_ready(struct TaskWorker_Runner const* runner)
{
    for( struct ToriRS_Task const* t = runner->queue->head; t; t = t->next )
        if( !t->parked && !t->io.pending )
            return 1;
    return 0;
}

/*
 * Passes until `deadline_us` (0: until nothing can run now). A pass runs every
 * task that can run once (a task added during the pass -- a load a gather
 * fanned out -- runs in it too: its read goes out with the rest), then hands
 * the pass's reads to the executor, which natively answers them inside the
 * call and in the browser when the store's transaction lands
 * (Module.torirsWorkerIOLanded schedules the next turn).
 */
static int
runner_step(
    struct TaskWorker_Runner* runner,
    uint64_t deadline_us)
{
    struct ToriRS_IOBatch* io = runner->io;

    assert(runner);
    io->slice.now_us = runner_now_us;
    io->slice.now_ud = NULL;
    io->slice.deadline_us = deadline_us;
    io->slice.spent = 0;
    io->slice.sliced = deadline_us != 0;
    for( ;; )
    {
        int ran = 0;
        struct ToriRS_Task* next;

        for( struct ToriRS_Task* t = runner->queue->head; t; t = next )
        {
            int stat;

            next = t->next;
            if( t->parked || t->io.pending )
                continue;
            /* Every task gets its unit of the first pass; after that the
             * clock decides. */
            if( ran && deadline_us && TaskWorker_NowUs() >= deadline_us )
                break;
            io->slice.grace = 1;
            stat = ToriRS_TaskQueue_RunTask(runner->queue, io, t);
            io->slice.grace = 0;
            ran = 1;
            /* Freed when it ended; otherwise what it queued behind itself
             * this run is this pass's too. */
            if( stat != TORIRS_ASYNCIO_STAT_DONE )
                next = t->next;
        }
        if( io->active_count > 0 )
            runner->read_passes++;
        ToriPlatform_WorkerIOExec_Process(runner->exec, io);
        ToriRS_IOBatch_Reset(io);
        if( !ran || !runner->queue->head )
            break;
        if( deadline_us && TaskWorker_NowUs() >= deadline_us )
            break;
    }
    io->slice.deadline_us = 0;
    io->slice.spent = 0;
    io->slice.sliced = 0;
    /* Drained: the archives the executor shared between this burst's reads
     * are not kept between builds. */
    if( !runner->queue->head && ToriPlatform_WorkerIOExec_InFlight(runner->exec) == 0 )
        ToriPlatform_WorkerIOExec_Forget(runner->exec);
    return runner->queue->head != NULL && runner_ready(runner);
}

static int
runner_drained(struct TaskWorker_Runner const* runner)
{
    assert(runner);
    return runner->queue->head == NULL && ToriPlatform_WorkerIOExec_InFlight(runner->exec) == 0;
}

static void
runner_free(struct TaskWorker_Runner* pub)
{
    struct TaskWorker_RunnerOwn* runner = (struct TaskWorker_RunnerOwn*)pub;

    if( !runner )
        return;
    /* The groundwork's order: the table closed (no end, abandonment or unjoin
     * of a freed task is counted), the queue and what is left on it, the
     * table, the provider, the executor. A task still on the queue here (the
     * program's end, mid-load) has its read freed with it; the executor's
     * answer, if one is out, finds no one (the browser's module never ends a
     * program, natively a read is answered inside the pass). */
    Assets_Close(pub->assets);
    ToriRS_TaskQueue_Free(pub->queue);
    CoopBridge_Free(runner->coop);
    ToriRS_IOBatch_Free(pub->io);
    Assets_Free(pub->assets);
    dat2_buildcache_free(runner->bc);
    ToriPlatform_WorkerIOExec_Free(pub->exec);
    ToriMem_Free(ToriMem_Assets(), runner);
}

static struct TaskWorker_RunnerOps const k_runner_ops = {
    .step = runner_step,
    .drained = runner_drained,
    .free = runner_free,
};

/* The worker's ceilings (entry counts; see TaskWorker_RunnerBudgets). */
#define TASKWORKER_RUNNER_MODEL_KEEP 512
#define TASKWORKER_RUNNER_MAP_SQUARE_KEEP 8
#define TASKWORKER_RUNNER_LOCATION_KEEP 1024

/*
 * The worker's budgets, set from measurement (logs/taskq/rebuild_worker_web/
 * NOTES.md, "The worker's caches"): between builds a gather's start trims the
 * models, the squares and the location configs to these (the build holds the
 * provider's trim from its last gather to its end, so nothing it reads is
 * trimmed under it); no insert ceiling (a build's own records are what it
 * reads; the seam bounds what is kept across builds).
 */
struct CacheProviderBudgets
TaskWorker_RunnerBudgets(void)
{
    struct CacheProviderBudgets b = CacheProvider_BudgetsDefault();

    b.model_keep = TASKWORKER_RUNNER_MODEL_KEEP;
    b.sprite_keep = 0;
    b.map_square_keep = TASKWORKER_RUNNER_MAP_SQUARE_KEEP;
    b.location_keep = TASKWORKER_RUNNER_LOCATION_KEEP;
    return b;
}

static struct TaskWorker_RunnerOwn*
runner_new(
    struct TaskWorker_StoreConfig const* config,
    struct RSCache const* profile)
{
    struct TaskWorker_RunnerOwn* runner = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*runner));
    struct TaskWorker_Runner* pub = &runner->pub;
    struct CacheProviderBudgets const budgets = TaskWorker_RunnerBudgets();

    assert(runner);
    runner->profile = *profile;
    pub->queue = ToriRS_TaskQueue_New();
    pub->io = ToriRS_IOBatch_New();
    /* One runner: the table's awaiters park in the queue's trigger state. */
    pub->assets = Assets_New(ToriRS_TaskQueue_Triggers(pub->queue));
    runner->bc = dat2_buildcache_new();
    pub->provider = dat2_buildcache_as_provider(runner->bc);
    CacheProvider_SetAssetQueue(pub->provider, pub->queue);
    CacheProvider_SetComputeQueue(pub->provider, pub->queue);
    runner->coop = CoopBridge_New(pub->queue, pub->queue, NULL);
    CacheProvider_SetCoop(pub->provider, runner->coop);
    CacheProvider_SetProfile(pub->provider, &runner->profile);
    CacheProvider_SetBudgets(pub->provider, &budgets);
    /* No audio loads (the audio pairs read the store themselves) and no
     * boot-mark hook (the boot report is the game thread's). */
    Dat2BuildCache_AttachAssets(runner->bc, pub->assets);
    AssetCache_RegisterLoaders(pub->assets, pub->provider);
    pub->exec = ToriPlatform_WorkerIOExec_New(config->dir, &runner->profile);
    return runner;
}

struct TaskWorker_Runner*
TaskWorker_ProgramRunner(
    struct TaskWorker_Inbox* inbox,
    void const* profile)
{
    struct TaskWorker_Program* program;
    struct RSCache const* want = profile;

    assert(inbox);
    assert(inbox->program);
    assert(profile);
    program = inbox->program;
    /* A store replaced under the runner: a new one for this half, the old
     * one kept for the halves still reading it until they are done. One at a
     * time: a stale runner still in use is what this half gets too. */
    if( program->runner && program->runner_stale )
        taskworker_program_runner_reap(program);
    if( program->runner &&
        memcmp(&((struct TaskWorker_RunnerOwn*)program->runner)->profile, want, sizeof(*want)) != 0 )
    {
        /* Another cache's profile: only a program whose runner is unused can
         * change cache (a session has one; a test may run two). */
        assert(program->runner_users == 0);
        program->runner_stale = 1;
        taskworker_program_runner_reap(program);
        assert(!program->runner);
    }
    if( !program->runner )
    {
        assert(program->config.epoch != 0 && "a runner reads the persisted store: configure the program first");
        program->runner = &runner_new(&program->config, want)->pub;
        program->runner_ops = &k_runner_ops;
        program->runner_stale = 0;
    }
    if( !inbox->runner_user )
    {
        inbox->runner_user = 1;
        program->runner_users++;
    }
    return program->runner;
}
