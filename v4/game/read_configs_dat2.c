/* What the types of an Old School cache (dat2) are made from, for Configs: v3's loaders, one after
 * another. */
#include "cfgstore/cfgstore_disk.h"
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/cache_reader.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* What Configs decodes from. */
static int const k_groups[] = {
    RSCACHE_DAT2_CONFIG_KIND_LOCS,     RSCACHE_DAT2_CONFIG_KIND_NPC,
    RSCACHE_DAT2_CONFIG_KIND_OBJECT,   RSCACHE_DAT2_CONFIG_KIND_SEQUENCE,
    RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT,
};
#define GROUPS ((int)(sizeof(k_groups) / sizeof(k_groups[0])))

/* Where the bar stands, by the time each part takes. */
enum
{
    PERCENT_AFTER_STORE_READ = 5,
    PERCENT_AFTER_STORE_UNPACKED = 45,
    PERCENT_AFTER_GROUPS = 60,
    PERCENT_AFTER_TABLES = 90
};

struct Task_ReadConfigs
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheReader* reader;
    struct Configs* configs;
    struct CfgStore_Containers containers;
    struct CfgStore_Staged* store;
    int pending; /* what was started together */
};

static int
calculate_store_percent(struct Task_ReadConfigs const* self)
{
    uint64_t unpacked;
    uint64_t raw;

    CfgStore_StagedBytes(self->store, &unpacked, &raw);
    return PERCENT_AFTER_STORE_READ +
           (int)(unpacked * (PERCENT_AFTER_STORE_UNPACKED - PERCENT_AFTER_STORE_READ) /
                 CfgStore_ContainersBytes(&self->containers));
}

static void
install_store(struct Task_ReadConfigs* self)
{
    CacheProvider_SetCfgStore(self->reader->provider, CfgStore_StagedFinish(self->store, NULL));
    self->store = NULL;
    CfgStore_ContainersFree(&self->containers);
}

/* Every type is asked for without looking whether its group is there: so it is looked at here,
 * once. */
static void
check_groups(struct Dat2GroupCache* groups)
{
    for( int i = 0; i < GROUPS; i++ )
        if( !Dat2GroupCache_Get(groups, RSCACHE_DAT2_TABLE_CONFIGS, k_groups[i]) )
        {
            TORIRS_ERR("cache: there is no config group %d, or not all fit\n", k_groups[i]);
            abort();
        }
}

/* Together: over a network one after the other would be a wait for each. */
static void
start_group_loads(struct Task_ReadConfigs* self)
{
    struct Dat2BuildCache* const cache = self->reader->mounts.dat2_bc;

    for( int i = 0; i < GROUPS; i++ )
        (void)Task_Spawn(
            &self->task,
            CreateTask_Dat2GroupLoad(cache, RSCACHE_DAT2_TABLE_CONFIGS, k_groups[i]),
            &self->pending);
}

static void
start_table_loads(struct Task_ReadConfigs* self)
{
    struct CacheReader* const r = self->reader;
    struct ToriRS_Task* const tables[] = {
        CreateTask_Dat2HitsplatLoad(r->provider, &r->hitsplats),
        CreateTask_Dat2HealthbarLoad(r->provider, &r->healthbars),
        CreateTask_Dat2SoundscapeLoad(r->provider, &r->soundscapes),
        CreateTask_Dat2WevConfigLoad(r->provider, &r->boats),
        CreateTask_Dat2VarClanTypeLoad(r->provider),
        CreateTask_Dat2GroupTypeLoad(r->provider),
    };

    for( size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++ )
        (void)Task_Spawn(&self->task, tables[i], &self->pending);
}

static enum ToriRS_TaskStep
read_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadConfigs* const self = (struct Task_ReadConfigs*)task;
    struct CacheReader* const r = self->reader;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_Dat2CfgStoreGather(r->provider, &self->containers));
    if( r->has_worker_thread )
        start_group_loads(self);
    self->store = CfgStore_StagedNew(&self->containers, CacheProvider_Profile(r->provider));
    do
    {
        r->configs_percent = calculate_store_percent(self);
        TASK_YIELD_BEFORE(self, LEDGER_CONFIG, 1);
    } while( !CfgStore_StagedStep(self->store) );
    install_store(self);

    if( !r->has_worker_thread )
        start_group_loads(self);
    while( self->pending > 0 )
    {
        r->configs_percent = PERCENT_AFTER_TABLES -
                             self->pending * (PERCENT_AFTER_TABLES - PERCENT_AFTER_GROUPS) / GROUPS;
        TASK_AWAIT_COUNT_DROP(self, TORIRS_TASK_WAIT_JOIN, &self->pending);
    }
    check_groups(r->mounts.dat2_bc->group_cache);
    Configs_SetGroupCache(self->configs, r->mounts.dat2_bc->group_cache);

    r->configs_percent = PERCENT_AFTER_TABLES;
    /* The splats' and the bars' sprites, and the soundscapes' loops, come with them. */
    start_table_loads(self);
    TASK_AWAIT_TASKS(self, self->pending);
    CacheReader_SetConfigsTables(r, self->configs);
    r->configs_percent = 100;
    PT_END(&self->pt);
}

static void
read_free(struct ToriRS_Task* task)
{
    struct Task_ReadConfigs* const self = (struct Task_ReadConfigs*)task;

    CfgStore_StagedFree(self->store);
    CfgStore_ContainersFree(&self->containers);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable const k_read = { .step = read_step, .free = read_free };

struct ToriRS_Task*
CreateTask_ReadConfigsDat2(
    struct CacheReader* reader,
    struct Configs* configs)
{
    struct Task_ReadConfigs* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read;
    strcpy(self->task.name, "ReadConfigsDat2");
    self->reader = reader;
    self->configs = configs;
    PT_INIT(&self->pt);
    return &self->task;
}
