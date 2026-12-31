#include "game/worker_and_library.h"

#include "configs/configs.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/phone_changes.h"
#include "game/rs_cs2_host.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_thread.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "worker/kinds.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---- sealed tasks and the thread --------------------------------------------------------- */

struct Background
{
    struct GameCoreScheduler* scheduler;
    struct TaskWorkers* workers;
    struct ToriPlatform_WorkerThread* thread;
    bool frame_locked;
    bool allowed;
    bool prefetches_cache;
    int prefetch_count; /* so far */
};

/* It does sealed tasks. */
bool
Background_HasThread(struct Background const* b)
{
    assert(b);
    return b->thread && !b->frame_locked;
}

/* An archive that was read is unpacked in pieces. */
static int
choose_unpack_time(
    void* user,
    struct ToriRS_Task const* read)
{
    return TASK_WHEN_THERE_IS_TIME;
}

struct Background*
Background_New(
    struct GameCoreScheduler* scheduler,
    struct ToriPlatform_WorkerThread* thread,
    bool frame_locked)
{
    struct Background* const b = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*b));
    struct ToriRS_TaskQueue* const tasks = GameCoreScheduler_GetTaskQueue(scheduler);

    assert(b);
    b->scheduler = scheduler;
    b->thread = thread;
    b->frame_locked = frame_locked;
    b->allowed = true;
    b->workers = TaskWorkers_New(tasks, tasks, Background_HasThread(b) ? thread : NULL);
    TaskWorkers_SetPatience(b->workers, choose_unpack_time, NULL);
    /* The one that waits longest goes first, among the sealed ones too. */
    tasks->sealed->small_first = 0;
    return b;
}

void
Background_Free(struct Background* b)
{
    if( !b )
        return;
    TaskWorkers_Free(b->workers);
    ToriMem_Free(ToriMem_Process(), b);
}

struct TaskWorkers*
Background_Workers(struct Background* b)
{
    assert(b);
    return b->workers;
}

/* ---- a read that would wait for the disk ---- */

/* The thread has the system bring it into its memory, and then the platform is asked for it again.
 * Who asked notices nothing: its answer comes later. */
struct Task_CachePrefetch
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Background* b;
    struct BlockedRead read;
    struct SealedAnswer answer;
};

static struct TaskParcel*
make_prefetch_parcel(struct BlockedRead const* read)
{
    struct ReadKindIn const what = { .table = read->table,
                                     .first = read->first,
                                     .count = read->count };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(what));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, &what, sizeof(what));
    return parcel;
}

static enum ToriRS_TaskStep
cache_prefetch_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_CachePrefetch* const self = (struct Task_CachePrefetch*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(
        self,
        CreateTask_Sealed(
            self->b->workers, KIND_READ, 0, make_prefetch_parcel(&self->read), &self->answer));
    GameCoreScheduler_RetryRead(self->b->scheduler, self->read.number);
    PT_END(&self->pt);
}

static void
cache_prefetch_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static void
start_cache_prefetches(struct Background* b)
{
    static struct ToriRS_TaskVTable const k_cache_prefetch = { .step = cache_prefetch_step,
                                                               .free = cache_prefetch_free };
    struct BlockedRead read;

    while( b->prefetches_cache && GameCoreScheduler_NextBlockedRead(b->scheduler, &read) )
    {
        struct Task_CachePrefetch* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

        assert(self);
        self->task.vtable = &k_cache_prefetch;
        strcpy(self->task.name, "CachePrefetch");
        self->b = b;
        self->read = read;
        PT_INIT(&self->pt);
        GameCoreScheduler_StartTask(b->scheduler, &self->task);
        b->prefetch_count++;
    }
}

static void
update_non_blocking_reads(struct Background* b)
{
    GameCoreScheduler_SetNonBlockingReads(b->scheduler, b->prefetches_cache && b->allowed);
}

void
Background_EnableCachePrefetch(struct Background* b)
{
    assert(b);
    b->prefetches_cache = Background_HasThread(b);
    update_non_blocking_reads(b);
}

void
Background_SetThreadAllowed(
    struct Background* b,
    bool allowed)
{
    assert(b);
    if( b->allowed == allowed || !b->thread )
        return;
    b->allowed = allowed;
    ToriPlatform_WorkerThread_SetAllowed(b->thread, allowed); /* for who draws with it */
    update_non_blocking_reads(b);
}

/* ---- turns ---- */

/* One unit of it; frame_locked, all until it waits or ends. */
static void
run_sealed_turn(struct Background* b)
{
    struct ToriRS_TaskQueue* const tasks = GameCoreScheduler_GetTaskQueue(b->scheduler);
    /* v3's words for "no more than one fits". */
    struct ToriRS_Slice slice = { .deadline_us = 1, .sliced = 1, .spent = 1 };
    int refused;

    if( b->frame_locked )
        memset(&slice, 0, sizeof(slice));
    tasks->sealed_turn(
        tasks->sealed_user, GameCoreScheduler_GetSealedTurn(b->scheduler), &slice, 1, &refused);
}

bool
Background_HasPendingWork(struct Background const* b)
{
    assert(b);
    return GameCoreScheduler_HasPendingIo(b->scheduler) ||
           (Background_HasThread(b) && TaskWorkers_Busy(b->workers));
}

enum TasksStopReason
Background_RunTasks(
    struct Background* b,
    struct IoQueue* io,
    uint64_t until_us)
{
    enum TasksStopReason why;

    assert(b);
    start_cache_prefetches(b);
    while( (why = GameCoreScheduler_RunUntil(b->scheduler, io, until_us)) ==
           TASKS_HAVE_SEALED_TURN )
        run_sealed_turn(b);
    return why != TASKS_NEED_IO && Background_HasPendingWork(b) ? TASKS_WAIT_FOR_IO : why;
}

void
Background_CollectResults(struct Background* b)
{
    assert(b);
    start_cache_prefetches(b);
    GameCoreScheduler_CollectIoAnswers(b->scheduler);
    if( Background_HasThread(b) )
        TaskWorkers_Pump(b->workers, b->allowed);
}

void
Background_PrintJobCounts(struct Background const* b)
{
    struct TaskWorkersStats stats;

    assert(b);
    if( !b->thread )
        return;
    stats = TaskWorkers_Stats(b->workers);
    TORI_TELEM_LINE(
        PACER,
        "background thread: %d sealed tasks, %d of them reads for the system's memory; %d were "
        "done here, %d again\n",
        stats.worker,
        b->prefetch_count,
        stats.here,
        stats.run_again);
}

/* ---- the game's -------------------------------------------------------------------------- */

void
GameCore_SetFeatures(
    struct GameCore* core,
    struct PlatformFeatures const* features)
{
    bool const had = core->features.worker.runs_sealed_tasks;
    int moved;

    assert(core);
    assert(features);
    assert(features->density_percent > 0);
    moved = memcmp(&core->features.safe_area, &features->safe_area, sizeof(features->safe_area));
    core->features = *features;
    if( moved )
        GameCore_UpdateSafeArea(core);
    if( core->scene )
        Scene_SetRendererNeeds(core->scene, GameCore_GetSceneNeeds(core));
    GameCore_NotifyScriptsRendererChoice(core);
    /* What it was at is done again here: v3's carrier sees by itself that it has died. */
    if( had && !features->worker.runs_sealed_tasks )
        TORI_TELEM_LINE(PACER, "background thread: it has died; all is done on this one\n");
    core->picture_dirty = true;
}

static bool
is_worker_disabled(struct GameCore const* core)
{
    return core->cs2 &&
           RS_CS2Host_GetOption(
               core->cs2, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF) != 0;
}

bool
GameCore_HasWorker(struct GameCore const* core)
{
    return core->features.worker.runs_sealed_tasks && !is_worker_disabled(core);
}

void
GameCore_CheckWorkerSetting(struct GameCore* core)
{
    Background_SetThreadAllowed(core->background, !is_worker_disabled(core));
}

void
GameCore_ShareCacheWithWorker(struct GameCore* core)
{
    struct CacheLibraryCache* const cache = &core->cache;
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(*cache));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);
    struct TaskWorkers* const workers = Background_Workers(core->background);

    cache->profile = TaskCacheProfile_Of(&core->revision->cache);
    if( core->host->cache_dir )
        snprintf(cache->dir, sizeof(cache->dir), "%s", core->host->cache_dir);
    TaskParcel_Write(parcel, at, cache, sizeof(*cache));
    TaskWorkers_Shelve(workers, SHELF_CACHE, parcel);
    if( core->revision->cache.epoch == RSCACHE_EPOCH_DAT2 )
    {
        Background_EnableCachePrefetch(core->background);
        return;
    }
    /* That thread reads an Old School cache alone. What this one has read, it still unpacks. */
    TaskWorkers_KeepHere(workers, KIND_WORLD);
    TaskWorkers_KeepHere(workers, KIND_READ);
}

/* v3's library says of a sequence whether its scene has it, for its builder to pose a loc with.
 * Here such a loc is a body of its own (loc_model_changes.c), and never is one there. */
static struct ToriDraw_Scene* const k_no_scene = NULL;

void
GameCore_CreateMapLibrary(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);

    assert(!core->library);
    /* v3's table of what is being loaded: who asks for the same waits for the same. */
    core->assets_loading =
        Assets_New(ToriRS_TaskQueue_Triggers(GameCoreScheduler_GetTaskQueue(core->scheduler)));
    if( core->revision->cache.epoch == RSCACHE_EPOCH_DAT2 )
        Dat2BuildCache_AttachAssets((struct Dat2BuildCache*)provider, core->assets_loading);
    AssetCache_RegisterLoaders(core->assets_loading, provider);
    core->library = CacheLibrary_NewClient(
        provider, core->host->v3_io, &k_no_scene, GameCoreScheduler_GetTaskQueue(core->scheduler));
    TaskWorkers_SetLibrary(Background_Workers(core->background), core->library);
}

void
GameCore_StopMapLibrary(struct GameCore* core)
{
    if( core->assets_loading )
        Assets_Close(core->assets_loading);
}

void
GameCore_FreeMapLibrary(struct GameCore* core)
{
    CacheLibrary_Free(core->library);
    Assets_Free(core->assets_loading);
    core->library = NULL;
    core->assets_loading = NULL;
}
