#include "configs/configs.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/background_part.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint_part.h"
#include "game/phone_part.h"
#include "game/rs_cs2_host.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "worker/kinds.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

void
GameCore_SetFeatures(
    struct GameCore* core,
    struct PlatformFeatures const* features)
{
    bool const had = core->features.worker.mailbox;
    int moved;

    assert(core);
    assert(features);
    assert(features->density_percent > 0);
    moved = memcmp(&core->features.safe_area, &features->safe_area, sizeof(features->safe_area));
    core->features = *features;
    if( moved )
        GameCore_UpdateSafeArea(core);
    if( core->scene )
        Scene_SetNeeds(core->scene, GameCore_SceneNeeds(core));
    GameCore_TellScriptsRendererChoice(core);
    /* What it was at is done again here: the scheduler sees by itself that it has died. */
    if( had && !features->worker.mailbox )
        TORI_TELEM_LINE(PACER, "background thread: it has died; all is done on this one\n");
    core->seen_changed = true;
}

static bool
is_switched_off(struct GameCore const* core)
{
    return core->cs2 &&
           RS_CS2Host_GetOption(
               core->cs2, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF) != 0;
}

bool
GameCore_HasWorker(struct GameCore const* core)
{
    return core->features.worker.mailbox && !is_switched_off(core);
}

void
GameCore_CheckWorkerSetting(struct GameCore* core)
{
    GameCoreScheduler_AllowWorker(core->scheduler, !is_switched_off(core));
}

void
GameCore_ShareCacheWithWorker(struct GameCore* core)
{
    struct CacheLibraryCache* const cache = &core->cache;
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(*cache));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);
    struct TaskWorkers* const workers = GameCoreScheduler_Workers(core->scheduler);

    cache->profile = TaskCacheProfile_Of(&core->revision->cache);
    if( core->host->cache_dir )
        snprintf(cache->dir, sizeof(cache->dir), "%s", core->host->cache_dir);
    TaskParcel_Write(parcel, at, cache, sizeof(*cache));
    TaskWorkers_Shelve(workers, SHELF_CACHE, parcel);
    if( core->revision->cache.epoch == RSCACHE_EPOCH_DAT2 )
    {
        GameCoreScheduler_ReadOnWorker(core->scheduler);
        return;
    }
    /* That thread reads an Old School cache alone. What this one has read, it still unpacks. */
    TaskWorkers_KeepHere(workers, KIND_WORLD);
    TaskWorkers_KeepHere(workers, KIND_READ);
}

/* v3's library says of a sequence whether its scene has it, for its builder to pose a loc with.
 * Here such a loc is a body of its own (loc_looks.c), and never is one there. */
static struct ToriDraw_Scene* const k_no_scene = NULL;

void
GameCore_OpenLibrary(struct GameCore* core)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);

    assert(!core->library);
    /* v3's table of what is being loaded: who asks for the same waits for the same. */
    core->loading = Assets_New(ToriRS_TaskQueue_Triggers(GameCoreScheduler_Queue(core->scheduler)));
    if( core->revision->cache.epoch == RSCACHE_EPOCH_DAT2 )
        Dat2BuildCache_AttachAssets((struct Dat2BuildCache*)provider, core->loading);
    AssetCache_RegisterLoaders(core->loading, provider);
    core->library = CacheLibrary_NewClient(
        provider, core->host->store, &k_no_scene, GameCoreScheduler_Queue(core->scheduler));
    TaskWorkers_SetLibrary(GameCoreScheduler_Workers(core->scheduler), core->library);
}

void
GameCore_CloseLibrary(struct GameCore* core)
{
    if( core->loading )
        Assets_Close(core->loading);
}

void
GameCore_FreeLibrary(struct GameCore* core)
{
    CacheLibrary_Free(core->library);
    Assets_Free(core->loading);
    core->library = NULL;
    core->loading = NULL;
}
