/* The startup's Task: v3's loaders, one after another. */
#include "cfgstore/cfgstore_disk.h"
#include "configs/configs_internal.h"
#include "engine/dat2/dat2_group_await.h"
#include "engine/dat2/dat2_tasks.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* What Configs_Npc and its like decode from. */
static int const k_groups[] = {
    RSCACHE_DAT2_CONFIG_KIND_LOCS,     RSCACHE_DAT2_CONFIG_KIND_NPC,
    RSCACHE_DAT2_CONFIG_KIND_OBJECT,   RSCACHE_DAT2_CONFIG_KIND_SEQUENCE,
    RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT,
};
#define GROUPS ((int)(sizeof(k_groups) / sizeof(k_groups[0])))

/* Where the bar stands, by the time each part takes. */
enum
{
    PERCENT_STORE = 5,
    PERCENT_STORE_UNPACKED = 45,
    PERCENT_GROUPS = 60,
    PERCENT_TABLES = 90
};

struct Task_ConfigsStartup
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Configs* c;
    struct CfgStore_Containers containers;
    struct CfgStore_Staged* store;
    int pending; /* what was started together */
};

static int
store_percent(struct Task_ConfigsStartup const* self)
{
    uint64_t unpacked;
    uint64_t raw;

    CfgStore_StagedBytes(self->store, &unpacked, &raw);
    return PERCENT_STORE + (int)(unpacked * (PERCENT_STORE_UNPACKED - PERCENT_STORE) /
                                 CfgStore_ContainersBytes(&self->containers));
}

static void
keep_store(struct Task_ConfigsStartup* self)
{
    CacheProvider_SetCfgStore(self->c->provider, CfgStore_StagedFinish(self->store, NULL));
    self->store = NULL;
    CfgStore_ContainersFree(&self->containers);
}

static struct Dat2Group const*
group_at(
    struct Configs* c,
    int kind)
{
    return Dat2GroupCache_Get(c->mounts.dat2_bc->group_cache, RSCACHE_DAT2_TABLE_CONFIGS, kind);
}

/* Every type is asked for without looking whether its group is there: so it is looked at here,
 * once. */
static void
check_groups(struct Configs* c)
{
    struct Dat2Group const* seqs;

    for( int i = 0; i < GROUPS; i++ )
        if( !group_at(c, k_groups[i]) )
        {
            TORIRS_ERR("configs: the cache has no config group %d, or not all fit\n", k_groups[i]);
            abort();
        }
    seqs = group_at(c, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE);
    c->seq_count = seqs->file_ids[seqs->file_count - 1] + 1;
    c->seqs = ToriMem_Calloc(ToriMem_Assets(), (size_t)c->seq_count + 1, sizeof(*c->seqs));
    assert(c->seqs);
}

static void
start_tables(struct Task_ConfigsStartup* self)
{
    struct Configs* const c = self->c;
    struct ToriRS_Task* const tables[] = {
        CreateTask_Dat2HitsplatLoad(c->provider, &c->hitsplats),
        CreateTask_Dat2HealthbarLoad(c->provider, &c->healthbars),
        CreateTask_Dat2SoundscapeLoad(c->provider, &c->soundscapes),
        CreateTask_Dat2WevConfigLoad(c->provider, &c->boats),
        CreateTask_Dat2VarClanTypeLoad(c->provider),
        CreateTask_Dat2GroupTypeLoad(c->provider),
    };

    for( size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++ )
        (void)Task_Spawn(&self->task, tables[i], &self->pending);
}

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ConfigsStartup* const self = (struct Task_ConfigsStartup*)task;
    struct Configs* const c = self->c;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_Dat2CfgStoreGather(c->provider, &self->containers));
    self->store = CfgStore_StagedNew(&self->containers, CacheProvider_Profile(c->provider));
    do
    {
        c->percent = store_percent(self);
        TASK_YIELD_BEFORE(self, LEDGER_CONFIG, 1);
    } while( !CfgStore_StagedStep(self->store) );
    keep_store(self);

    /* Together: over a network one after the other would be a wait for each. */
    for( int i = 0; i < GROUPS; i++ )
        (void)Task_Spawn(
            task,
            CreateTask_Dat2GroupLoad(c->mounts.dat2_bc, RSCACHE_DAT2_TABLE_CONFIGS, k_groups[i]),
            &self->pending);
    while( self->pending > 0 )
    {
        c->percent = PERCENT_TABLES - self->pending * (PERCENT_TABLES - PERCENT_GROUPS) / GROUPS;
        TASK_AWAIT_COUNT_DROP(self, TORIRS_TASK_WAIT_JOIN, &self->pending);
    }
    check_groups(c);

    c->percent = PERCENT_TABLES;
    /* The splats' and the bars' sprites, and the soundscapes' loops, come with them. */
    start_tables(self);
    TASK_AWAIT_TASKS(self, self->pending);
    c->percent = 100;
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    struct Task_ConfigsStartup* const self = (struct Task_ConfigsStartup*)task;

    CfgStore_StagedFree(self->store);
    CfgStore_ContainersFree(&self->containers);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = startup_free };

static void
open_provider(
    struct Configs* c,
    struct RSCache const* cache,
    struct ConfigsKeep keep)
{
    struct CacheProviderBudgets budgets = CacheProvider_BudgetsDefault();

    if( cache->epoch != RSCACHE_EPOCH_DAT2 || cache->game != RSCACHE_GAME_OLDSCHOOL )
    {
        TORIRS_ERR("configs: only an Old School (dat2) cache can be read yet\n");
        exit(1);
    }
    c->provider = CacheMounts_OpenDat2BuildCache(&c->mounts);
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
    struct Task_ConfigsStartup* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    assert(c);
    assert(cache);
    assert(!c->provider && "started once");
    open_provider(c, cache, keep);
    self->task.vtable = &k_startup;
    strcpy(self->task.name, "ConfigsStartup");
    self->c = c;
    PT_INIT(&self->pt);
    return &self->task;
}
