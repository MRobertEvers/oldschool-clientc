/* The start: which format the cache has is asked here, once. */
#include "configs/configs_internal.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdlib.h>

static void
open_provider(
    struct Configs* c,
    struct RSCache const* cache,
    struct ConfigsKeep keep)
{
    struct CacheProviderBudgets budgets = CacheProvider_BudgetsDefault();

    c->provider = cache->epoch == RSCACHE_EPOCH_DAT2 ? CacheMounts_OpenDat2BuildCache(&c->mounts)
                                                     : CacheMounts_OpenDat1BuildCache(&c->mounts);
    CacheProvider_SetProfile(c->provider, cache);
    CacheProvider_SetAssetQueue(c->provider, c->loads);
    CacheProvider_SetTaskWorkers(c->provider, c->workers);
    budgets.model_keep = (size_t)keep.models;
    budgets.sprite_keep = (size_t)keep.sprites;
    budgets.map_square_keep = (size_t)keep.map_squares;
    budgets.location_keep = (size_t)keep.locs;
    budgets.location_hold_last = 1;
    CacheProvider_SetBudgets(c->provider, &budgets);
}

struct ToriRS_Task*
CreateTask_ConfigsStartup(
    struct Configs* c,
    struct RSCache const* cache,
    struct ConfigsKeep keep)
{
    bool const is_dat2 = cache->epoch == RSCACHE_EPOCH_DAT2;

    assert(c);
    assert(cache);
    assert(!c->provider && "started once");
    if( is_dat2 && cache->game != RSCACHE_GAME_OLDSCHOOL )
    {
        TORIRS_ERR("configs: of the newer caches (dat2) only Old School's can be read yet\n");
        exit(1);
    }
    open_provider(c, cache, keep);
    c->is_dat1 = !is_dat2;
    return is_dat2 ? CreateTask_Dat2ConfigsStartup(c) : CreateTask_Dat1ConfigsStartup(c);
}
