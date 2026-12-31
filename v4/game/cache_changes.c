/*
 * CACHE_INVALIDATE: our server has made groups of the cache anew while the client plays (an
 * editor's live reload), and says which. As v3: what was unpacked of them is let go of, and the
 * next use has the new one. What things that live hold (scripts, the values' types) changes with
 * the next login.
 *
 *     the packet       the platform is told, and asks the server for the table's new list
 *     a Task           waits for that, then for the new bytes of the config groups, for these are
 *                      asked for without waiting
 *     the main strand  puts them in the old ones' place, and has the map made again if it was made
 *                      of them. The server's own REBUILD behind the packet comes too early for it
 */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_cache.h"
#include "engine/store_read.h"
#include "engine/world_builder/world_builder.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/world_part.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/torirs_control.h"
#include "scheduler/game_core_scheduler.h"
#include "task/workers/task_workers.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

struct Task_CacheChange
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int table;
    int count;
    int* groups;
    int at;
    struct StoreRead read;
    struct RSCache_Dat2DiskArchive** fresh; /* by group; NULL: it is read when it is used */
};

static void
change_free(struct ToriRS_Task* task)
{
    struct Task_CacheChange* const self = (struct Task_CacheChange*)task;

    StoreRead_End(&self->read);
    for( int i = 0; self->fresh && i < self->count; i++ )
        RSCache_Dat2DiskArchiveFree(self->fresh[i]);
    ToriMem_Free(ToriMem_Assets(), self->fresh);
    ToriMem_Free(ToriMem_Assets(), self->groups);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct Task_CacheChange*
new_change(
    struct GameCore* core,
    struct ToriRS_TaskVTable const* does)
{
    struct Task_CacheChange* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = does;
    strcpy(self->task.name, "CacheChange");
    self->core = core;
    PT_INIT(&self->pt);
    return self;
}

/* ---- on the main strand ---- */

static bool
changes_map(struct Task_CacheChange const* self)
{
    if( self->table == RSCACHE_DAT2_TABLE_MAPS )
        return true;
    for( int i = 0; self->table == RSCACHE_DAT2_TABLE_CONFIGS && i < self->count; i++ )
        if( self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_LOCS ||
            self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY ||
            self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_OVERLAY )
            return true;
    return false;
}

static bool
changes_world_map(struct Task_CacheChange const* self)
{
    if( self->table == RSCACHE_DAT2_OSRS_TABLE_WORLDMAP_GEOGRAPHY ||
        self->table == RSCACHE_DAT2_OSRS_TABLE_WORLDMAP_GROUND )
        return true;
    for( int i = 0; self->table == RSCACHE_DAT2_TABLE_CONFIGS && i < self->count; i++ )
        if( self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_AREA ||
            self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_UNDERLAY ||
            self->groups[i] == RSCACHE_DAT2_CONFIG_KIND_OVERLAY )
            return true;
    return false;
}

static enum ToriRS_TaskStep
put_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_CacheChange* const self = (struct Task_CacheChange*)task;
    struct GameCore* const core = self->core;
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int gone = 0;

    for( int i = 0; i < self->count; i++ )
    {
        gone += CacheProvider_InvalidateArchive(provider, self->table, self->groups[i]) ==
                CACHE_PROVIDER_INVALIDATE_EVICTED;
        /* In the same step: who asks for a record next does not wait for it. */
        if( self->fresh[i] )
            (void)Dat2GroupCache_Put(
                ((struct Dat2BuildCache*)provider)->group_cache,
                self->table,
                self->groups[i],
                self->fresh[i]);
    }
    WorldBuilder_SharedModelsForget();
    if( changes_map(self) )
        GameCore_RebuildMap(core);
    if( changes_world_map(self) )
    {
        GameCore_FreeWorldMap(core);
        GameCore_OpenWorldMap(core);
    }
    TORIRS_LOG(
        "cache: table %d has %d groups anew; %d were let go of, the rest change at the next "
        "login\n",
        self->table,
        self->count,
        gone);
    return TORIRS_STEP_DONE;
}

static struct ToriRS_TaskVTable const k_put = { .step = put_step, .free = change_free };

/* ---- before it ---- */

/* The kinds that v3 lets go of. */
static bool
is_kept_group(
    int table,
    int group)
{
    return table == RSCACHE_DAT2_TABLE_CONFIGS &&
           (group == RSCACHE_DAT2_CONFIG_KIND_LOCS || group == RSCACHE_DAT2_CONFIG_KIND_NPC ||
            group == RSCACHE_DAT2_CONFIG_KIND_OBJECT);
}

static enum ToriRS_TaskStep
wait_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_CacheChange* const self = (struct Task_CacheChange*)task;
    struct GameCore* const core = self->core;
    struct GameHost const* const host = core->host;
    struct Task_CacheChange* put;

    PT_BEGIN(&self->pt);
    if( host->cache_changed )
        host->cache_changed(host->user, self->table);
    while( host->cache_percent && host->cache_percent(host->user) < 100 )
        TASK_AWAIT_NEXT_FRAME(self, core->scheduler);
    /* What was read before this is not used for what is asked for after it. */
    TaskWorkers_CacheChanged(GameCoreScheduler_Workers(core->scheduler));
    for( self->at = 0; self->at < self->count; self->at++ )
        if( is_kept_group(self->table, self->groups[self->at]) )
        {
            TASK_AWAIT_STORE(
                self,
                Configs_Provider(core->configs),
                &self->read,
                TaskArchiveBytes_Key(self->table, self->groups[self->at]));
            self->fresh[self->at] = StoreRead_KeepDat2(&self->read);
        }
    put = new_change(core, &k_put);
    put->table = self->table;
    put->count = self->count;
    put->groups = self->groups;
    put->fresh = self->fresh;
    self->groups = NULL;
    self->fresh = NULL;
    Strand_Post(core->main, &put->task);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable const k_wait = { .step = wait_step, .free = change_free };

void
GameCore_HandleCacheChange(
    struct GameCore* core,
    struct TorirsControlFrame const* frame)
{
    struct Task_CacheChange* self;
    int table;
    int count;

    assert(core);
    if( !torirs_control_invalidate_decode(frame, &table, &count) )
    {
        TORIRS_ERR("cache: a CACHE_INVALIDATE of %d bytes is not one\n", frame->length);
        return;
    }
    self = new_change(core, &k_wait);
    self->table = table;
    self->count = count;
    self->groups = ToriMem_Calloc(ToriMem_Assets(), (size_t)count + 1, sizeof(*self->groups));
    self->fresh = ToriMem_Calloc(ToriMem_Assets(), (size_t)count + 1, sizeof(*self->fresh));
    assert(self->groups);
    assert(self->fresh);
    for( int i = 0; i < count; i++ )
        self->groups[i] = torirs_control_invalidate_archive(frame, i);
    GameCoreScheduler_Start(core->scheduler, &self->task);
}
