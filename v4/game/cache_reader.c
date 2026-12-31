#include "game/cache_reader.h"

#include "configs/configs.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_lowmem.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>

static void
open_store(
    struct CacheReader* reader,
    struct RSCache const* cache,
    struct CacheLimits limits,
    struct ToriRS_TaskQueue* loads,
    struct TaskWorkers* workers)
{
    struct CacheProviderBudgets budgets = CacheProvider_BudgetsDefault();

    if( cache->epoch == RSCACHE_EPOCH_DAT2 )
        reader->provider = CacheMounts_OpenDat2BuildCache(&reader->mounts);
    else
    {
        reader->provider = CacheMounts_OpenDat1BuildCache(&reader->mounts);
        CacheReader_InstallDat1Loaders(reader);
    }
    CacheProvider_SetProfile(reader->provider, cache);
    CacheProvider_SetAssetQueue(reader->provider, loads);
    CacheProvider_SetTaskWorkers(reader->provider, workers);
    budgets.model_keep = (size_t)limits.models;
    budgets.sprite_keep = (size_t)limits.sprites;
    budgets.map_square_keep = (size_t)limits.map_squares;
    budgets.location_keep = (size_t)limits.locs;
    budgets.location_hold_last = 1;
    CacheProvider_SetBudgets(reader->provider, &budgets);
}

struct CacheReader*
CacheReader_New(
    struct RSCache const* cache,
    struct CacheLimits limits,
    struct ToriRS_TaskQueue* loads,
    struct TaskWorkers* workers)
{
    struct CacheReader* const reader = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*reader));

    assert(reader);
    assert(cache);
    assert(loads);
    assert(workers);
    if( cache->epoch == RSCACHE_EPOCH_DAT2 && cache->game != RSCACHE_GAME_OLDSCHOOL )
    {
        TORIRS_ERR("cache: of the newer caches (dat2) only Old School's can be read yet\n");
        exit(1);
    }
    RS_Hitsplats_Init(&reader->hitsplats);
    RS_Healthbars_Init(&reader->healthbars);
    RS_Soundscapes_Init(&reader->soundscapes);
    WevConfigTable_Init(&reader->boats);
    open_store(reader, cache, limits, loads, workers);
    return reader;
}

void
CacheReader_Free(struct CacheReader* reader)
{
    if( !reader )
        return;
    WevConfigTable_Free(&reader->boats);
    RS_Soundscapes_Free(&reader->soundscapes);
    RS_Healthbars_Free(&reader->healthbars);
    RS_Hitsplats_Free(&reader->hitsplats);
    CacheMounts_CloseBuildCaches(&reader->mounts);
    ToriMem_Free(ToriMem_Assets(), reader->dat1_loaders.names);
    ToriMem_Free(ToriMem_Assets(), reader->dat1_loaders.frame_files);
    ToriMem_Free(ToriMem_Assets(), reader);
}

void
CacheReader_SetTextureRules(
    struct CacheReader* reader,
    struct ToriRS_LowMem const* detail,
    bool keeps_archive)
{
    assert(reader);
    assert(detail);
    reader->provider->texture_size_max = detail->texture_size_max;
    reader->provider->texture_anim_off = detail->texture_anim_off;
    reader->provider->bake_all_textures = !keeps_archive;
}

static bool
is_dat2(struct CacheReader const* reader)
{
    return CacheProvider_Profile(reader->provider)->epoch == RSCACHE_EPOCH_DAT2;
}

struct ToriRS_ComponentPack*
CacheReader_ReadInterface(
    struct CacheReader* reader,
    int group)
{
    assert(reader);
    assert(group >= 0);
    return is_dat2(reader) ? Dat2_ComponentPackDecodeResident(reader->provider, group)
                           : CacheReader_ReadDat1Interface(reader, group);
}

struct ToriRS_Task*
CreateTask_ReadConfigs(
    struct CacheReader* reader,
    struct Configs* configs)
{
    assert(reader);
    assert(configs);
    assert(reader->configs_percent == 0 && "read once");
    return is_dat2(reader) ? CreateTask_ReadConfigsDat2(reader, configs)
                           : CreateTask_ReadConfigsDat1(reader, configs);
}

void
CacheReader_SetConfigsTables(
    struct CacheReader* reader,
    struct Configs* configs)
{
    struct ConfigsTables const tables = {
        .hitsplats = &reader->hitsplats,
        .healthbars = &reader->healthbars,
        .soundscapes = &reader->soundscapes,
        .boats = &reader->boats,
    };

    Configs_SetTables(configs, &tables);
}
