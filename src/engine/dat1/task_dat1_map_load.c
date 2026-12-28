#include "engine/dat1/dat1_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/store_read.h"
#include "engine/torirs_map_from_rscache.h"

#include "asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Dat1 map chunk loads. Unlike dat2 there is no reference table to consult:
 * the region -> archive mapping lives in the versionlist "map_index" the disk
 * decoded at open, so the IO layer resolves it (see load_cache_item_dat1) and
 * these tasks ask by the square's id and only decode.
 */

struct Task_Dat1MapLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    struct StoreRead read;
    int map_x;
    int map_z;
};

static enum ToriRS_TaskStep
Task_Dat1MapTerrainLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat1MapLoad* task = (struct Task_Dat1MapLoad*)task_base;
    struct RSCache_MapTerrain* rscache_terrain = NULL;
    struct ToriRS_MapTerrain* torirs_terrain = NULL;
    int map_id = CacheProvider_MapId(task->map_x, task->map_z);
    char* data;
    int size;

    PT_BEGIN(&task->pt);

    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
        CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1_TERRAIN, RSCACHE_DAT1_DISK_TABLE_MAPS,
            RSCache_MapSquareId(task->map_x, task->map_z)));
    data = StoreRead_Dat1(&task->read, &size);
    /* Dat1 terrain stores overlay/underlay ids in one byte; the dat2 format
     * widened them to two. Raw: the client's square derives its own resolved
     * heights (ToriRS_MapTerrainColumn), so a fixup here would be dropped. */
    if( data )
        rscache_terrain = RSCache_MapTerrainNewFromDecodeFlags(data, size, task->map_x, task->map_z,
            RSCACHE_MAP_TERRAIN_DECODE_U8 | RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP);
    StoreRead_End(&task->read);
    if( !rscache_terrain )
    {
        TORIRS_ERR("Failed to load dat1 terrain for map (%d,%d)\n",
            task->map_x,
            task->map_z);
        PT_EXIT(&task->pt);
    }

    torirs_terrain = ToriRS_MapTerrainFromRSCache(task->map_x, task->map_z, rscache_terrain);
    CacheProvider_MapTerrainAdd(&task->bc->base, map_id, torirs_terrain);

    /* The ToriRS copy is what every reader uses; the buildcache's raw
     * terrain store has no reader in the client, so the decode is done with. */
    RSCache_MapTerrainFree(rscache_terrain);
    rscache_terrain = NULL;

    PT_END(&task->pt);
}

static enum ToriRS_TaskStep
Task_Dat1MapSceneryLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat1MapLoad* task = (struct Task_Dat1MapLoad*)task_base;
    struct RSCache_MapLocs* rscache_locs = NULL;
    struct ToriRS_MapLocs* torirs_locs = NULL;
    int map_id = CacheProvider_MapId(task->map_x, task->map_z);
    char* data;
    int size;

    PT_BEGIN(&task->pt);

    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
        CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1_SCENERY, RSCACHE_DAT1_DISK_TABLE_MAPS,
            RSCache_MapSquareId(task->map_x, task->map_z)));
    data = StoreRead_Dat1(&task->read, &size);
    if( data )
        rscache_locs = RSCache_MapLocsNewDecode(data, size);
    StoreRead_End(&task->read);
    if( !rscache_locs )
    {
        TORIRS_ERR("Failed to load dat1 scenery for map (%d,%d)\n",
            task->map_x,
            task->map_z);
        PT_EXIT(&task->pt);
    }

    /* The loc stream carries only chunk-relative positions; the world builder
     * places the chunk from these (same fixup the dat2 task does). */
    rscache_locs->chunk_mapx = task->map_x;
    rscache_locs->chunk_mapz = task->map_z;

    torirs_locs = ToriRS_MapLocsFromRSCache(rscache_locs);
    CacheProvider_MapSceneryAdd(&task->bc->base, map_id, torirs_locs);

    /* Same as the terrain task: consumed, not stashed in a store nobody reads. */
    RSCache_MapLocsFree(rscache_locs);
    rscache_locs = NULL;

    PT_END(&task->pt);
}

static void
Task_Dat1MapLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1MapTerrainLoad_VTable = {
    .step = Task_Dat1MapTerrainLoad_Step,
    .free = Task_Dat1MapLoad_Free,
};

static struct ToriRS_TaskVTable Task_Dat1MapSceneryLoad_VTable = {
    .step = Task_Dat1MapSceneryLoad_Step,
    .free = Task_Dat1MapLoad_Free,
};

static struct Task_Dat1MapLoad*
task_dat1_map_load_new(
    struct Dat1BuildCache* bc,
    struct ToriRS_TaskVTable* vtable,
    char const* name,
    int map_x,
    int map_z)
{
    struct Task_Dat1MapLoad* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = vtable;
    strncpy(task->task.name, name, sizeof(task->task.name) - 1);
    task->bc = bc;
    task->map_x = map_x;
    task->map_z = map_z;
    PT_INIT(&task->pt);
    return task;
}

struct ToriRS_Task*
CreateTask_Dat1MapTerrainLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    assert(provider);

    if( CacheProvider_MapTerrainHas(provider, CacheProvider_MapId(map_x, map_z)) )
        return NULL;

    return &task_dat1_map_load_new(
                (struct Dat1BuildCache*)provider,
                &Task_Dat1MapTerrainLoad_VTable,
                "Dat1MapTerrainLoad",
                map_x,
                map_z)
                ->task;
}

struct ToriRS_Task*
CreateTask_Dat1MapSceneryLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    assert(provider);

    if( CacheProvider_MapSceneryHas(provider, CacheProvider_MapId(map_x, map_z)) )
        return NULL;

    return &task_dat1_map_load_new(
                (struct Dat1BuildCache*)provider,
                &Task_Dat1MapSceneryLoad_VTable,
                "Dat1MapSceneryLoad",
                map_x,
                map_z)
                ->task;
}
