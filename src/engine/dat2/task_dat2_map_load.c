#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/store_read.h"

#include "asyncio.h"

#include <rscache.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2MapLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct StoreRead read;
    int map_x;
    int map_z;
    /* The maps reference table's load, while this square waits on it. */
    int ref_join;
    /* How the maps reference table's attempt ended (Assets_AwaitOutcome). */
    enum AssetOutcome ref_outcome;
};

static int
task_dat2_map_resolve_archive_id(
    struct RSCache_ReferenceTable* table,
    const char* name_fmt,
    int map_x,
    int map_z)
{
    char name[16];
    int name_hash;

    assert(table);

    snprintf(name, sizeof(name), name_fmt, map_x, map_z);
    name_hash = RSCache_ArchiveNameHashDat2(name);

    for( int i = 0; i < table->archive_count; i++ )
    {
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    }
    return -1;
}

/** Named m/l lookup, else region-id archive used by modern nameless maps tables. */
static int
task_dat2_map_resolve(
    struct RSCache_ReferenceTable* table,
    int map_x,
    int map_z,
    int want_locs)
{
    int named = task_dat2_map_resolve_archive_id(
        table, want_locs ? "l%d_%d" : "m%d_%d", map_x, map_z);
    if( named >= 0 )
        return named;

    /* A region group holds terrain and locs as files 0 and 1; a one-file
     * archive at the region id is another square's named m/l file. The launch
     * cache numbers its named archives 0..1851, so without this every square
     * with x < 8 would resolve to some other square's bytes. */
    int region_id = RSCache_MapSquareId(map_x, map_z);
    if( region_id >= 0 && region_id < table->archive_count &&
        RSCache_ReferenceTableHasArchive(table, region_id) &&
        RSCache_ReferenceTableChildCount(table, region_id) >= 2 )
        return region_id;
    return -1;
}

static enum ToriRS_TaskStep
Task_Dat2MapTerrainLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2MapLoad* task = (struct Task_Dat2MapLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_MapTerrain* rscache_terrain = NULL;
    struct ToriRS_MapTerrain* torirs_terrain = NULL;
    int map_id = CacheProvider_MapId(task->map_x, task->map_z);
    int archive_id = -1;

    PT_BEGIN(&task->pt);

    /* One fetch for the whole fan-out: the table is awaited through the
     * assets table (ASSET_KIND_REF_TABLE), which holds the one load every
     * square waits on. A load abandoned mid-read (its task freed) leaves the
     * entry wanted, and the square asks again; one that ended without the
     * table is a failure. */
    while( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_MAPS) )
    {
        assert(task->bc->assets);
        Assets_AwaitOutcome(
            task->bc->assets,
            AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MAPS, 0),
            &task->ref_join,
            &task->ref_outcome);
        TASK_AWAIT_ASSETS(&task->task, &task->pt, task->ref_join);
        /* Not resident, nothing fetched (a worker's IO): the square is not
         * here for the same reason, and says so (ASSET_OUTCOME_NOT_RESIDENT). */
        if( task->ref_outcome == ASSET_OUTCOME_NOT_RESIDENT )
        {
            ToriRS_TaskNotResident(&task->task);
            PT_EXIT(&task->pt);
        }
        if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_MAPS) &&
            Assets_State(
                task->bc->assets,
                AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MAPS, 0)) ==
                ASSET_STATE_NONE )
        {
            TORIRS_ERR("Failed to load maps reference table\n");
            PT_EXIT(&task->pt);
        }
    }

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_MAPS);
    assert(table);

    archive_id = task_dat2_map_resolve(table, task->map_x, task->map_z, 0);
    if( archive_id < 0 )
    {
        TORIRS_LOG("No terrain archive for map (%d,%d)\n", task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }

    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MAPS, archive_id));
    archive = StoreRead_Dat2(&task->read);
    if( !archive )
    {
        StoreRead_End(&task->read);
        TORIRS_ERR("Failed to load terrain archive for map (%d,%d)\n", task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }

    /*
     * Decoded raw, and left raw.
     *
     * The square keeps what the FILE said -- `authored_height` /
     * `has_authored_height` ride across into the ToriRS copy -- and no
     * resolved height at all: ToriRS_MapTerrainColumn derives that where the
     * world is built, by the same rule RSCache_MapTerrainFixup applies. So the
     * fixup is not run here; its answer would be dropped.
     *
     * Tile attribute/overlay widths are era-dependent (u8 until OldSchool 209),
     * so the profile picks them — not the container, which is dat2 for both.
     * Region-grouped archives are split inside the archive decoder.
     */
    rscache_terrain = RSCache_MapTerrainNewFromArchiveProfileFlags(
        archive,
        task->map_x,
        task->map_z,
        CacheProvider_Profile(&task->bc->base),
        RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP);
    StoreRead_End(&task->read);
    if( !rscache_terrain )
    {
        TORIRS_ERR("Failed to decode terrain for map (%d,%d)\n", task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }

    torirs_terrain =
        ToriRS_MapTerrainFromRSCache(task->map_x, task->map_z, rscache_terrain);
    CacheProvider_MapTerrainAdd(&task->bc->base, map_id, torirs_terrain);

    /*
     * The decode is done with. Everything the client reads terrain for comes
     * off the ToriRS copy just made — including has_authored_height and
     * authored_height, which every resolved height is derived from. This
     * used to go into the buildcache's terrain map instead, which no caller
     * has ever read from: 1.7 MB per loaded region held for a lookup nobody
     * makes.
     */
    RSCache_MapTerrainFree(rscache_terrain);
    rscache_terrain = NULL;

    PT_END(&task->pt);
}

/* The archive of a square's locs. In a cache whose map locs are encrypted (OldSchool
 * below 237) the store reads it with the key of the square that the platform has: a
 * key file of this cache's, or what a REBUILD sent (platform/platform_map_keys.h).
 *
 * One that nobody has a key of is read plain, and that is not yet an error: a cache
 * of the encrypted era still ships some squares so. The launch cache (OldSchool 1) has
 * 145 of its 926 loc archives unencrypted, 88 of them holding locs (165,335 in all),
 * and a key file says so with an all-zero key, which the key store drops on Put. An
 * encrypted one read without its key fails to inflate, so it is never taken for
 * locs. */
static uint64_t
scenery_key(
    struct Task_Dat2MapLoad const* task,
    int archive_id)
{
    if( !RSCache_MapLocsEncrypted(CacheProvider_Profile(&task->bc->base)) )
        return CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MAPS, archive_id);
    return CoopArchiveBytes_KeyedKey(RSCACHE_DAT2_TABLE_MAPS, archive_id, task->map_x, task->map_z);
}

/* Why there are no locs to read: not that there are none. */
static void
scenery_missing(
    struct Task_Dat2MapLoad const* task,
    enum CoopStatus status)
{
    if( status == COOP_FAILED )
        TORIRS_ERR("map (%d,%d): its loc key does not decrypt its scenery archive (refused; the "
                   "square's other key, or the next one a server sends, is used)\n",
                   task->map_x, task->map_z);
    if( status == COOP_ABSENT && RSCache_MapLocsEncrypted(CacheProvider_Profile(&task->bc->base)) )
        TORIRS_ERR("map (%d,%d): no loc key for its encrypted scenery (no key file has one and no "
                   "server sent one, and it does not read plain)\n",
                   task->map_x, task->map_z);
    else if( status != COOP_NOT_RESIDENT )
        TORIRS_ERR("Failed to load scenery archive for map (%d,%d)\n", task->map_x, task->map_z);
}

static enum ToriRS_TaskStep
Task_Dat2MapSceneryLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2MapLoad* task = (struct Task_Dat2MapLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_MapLocs* rscache_locs = NULL;
    struct ToriRS_MapLocs* torirs_locs = NULL;
    struct RSCache_FileList* files = NULL;
    char* data;
    int size;
    int map_id = CacheProvider_MapId(task->map_x, task->map_z);
    int archive_id = -1;

    PT_BEGIN(&task->pt);

    /* One fetch for the whole fan-out: the table is awaited through the
     * assets table (ASSET_KIND_REF_TABLE), which holds the one load every
     * square waits on. A load abandoned mid-read (its task freed) leaves the
     * entry wanted, and the square asks again; one that ended without the
     * table is a failure. */
    while( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_MAPS) )
    {
        assert(task->bc->assets);
        Assets_AwaitOutcome(
            task->bc->assets,
            AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MAPS, 0),
            &task->ref_join,
            &task->ref_outcome);
        TASK_AWAIT_ASSETS(&task->task, &task->pt, task->ref_join);
        /* Not resident, nothing fetched (a worker's IO): the square is not
         * here for the same reason, and says so (ASSET_OUTCOME_NOT_RESIDENT). */
        if( task->ref_outcome == ASSET_OUTCOME_NOT_RESIDENT )
        {
            ToriRS_TaskNotResident(&task->task);
            PT_EXIT(&task->pt);
        }
        if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_MAPS) &&
            Assets_State(
                task->bc->assets,
                AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MAPS, 0)) ==
                ASSET_STATE_NONE )
        {
            TORIRS_ERR("Failed to load maps reference table\n");
            PT_EXIT(&task->pt);
        }
    }

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_MAPS);
    assert(table);

    archive_id = task_dat2_map_resolve(table, task->map_x, task->map_z, 1);
    if( archive_id < 0 )
    {
        TORIRS_LOG("No scenery archive for map (%d,%d)\n", task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }

    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read, scenery_key(task, archive_id));
    archive = StoreRead_Dat2(&task->read);
    if( !archive )
    {
        scenery_missing(task, StoreRead_Status(&task->read));
        StoreRead_End(&task->read);
        PT_EXIT(&task->pt);
    }

    data = archive->data;
    size = archive->data_size;
    if( archive->file_count >= 2 )
    {
        files = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( !files || files->file_count < 2 )
        {
            TORIRS_ERR("Failed to split scenery archive for map (%d,%d)\n", task->map_x, task->map_z);
            RSCache_FileListFree(files);
            StoreRead_End(&task->read);
            PT_EXIT(&task->pt);
        }
        data = files->files[1];
        size = files->file_sizes[1];
    }

    rscache_locs = RSCache_MapLocsNewDecode(data, size);
    RSCache_FileListFree(files);
    StoreRead_End(&task->read);
    if( !rscache_locs )
    {
        TORIRS_ERR("Failed to decode scenery for map (%d,%d)\n", task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }

    rscache_locs->chunk_mapx = task->map_x;
    rscache_locs->chunk_mapz = task->map_z;

    torirs_locs = ToriRS_MapLocsFromRSCache(rscache_locs);
    CacheProvider_MapSceneryAdd(&task->bc->base, map_id, torirs_locs);

    /* Same as the terrain task above: the ToriRS copy is what every reader
     * uses, and the buildcache's raw scenery store had no reader at all. */
    RSCache_MapLocsFree(rscache_locs);
    rscache_locs = NULL;

    PT_END(&task->pt);
}

static void
Task_Dat2MapLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2MapLoad* task = (struct Task_Dat2MapLoad*)task_base;
    /* Freed while it waited on the maps table: stop counting that load on
     * this task. */
    if( task->ref_join > 0 )
        Assets_Unjoin(task->bc->assets, &task->ref_join);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2MapTerrainLoad_VTable = {
    .step = Task_Dat2MapTerrainLoad_Step,
    .free = Task_Dat2MapLoad_Free,
};

static struct ToriRS_TaskVTable Task_Dat2MapSceneryLoad_VTable = {
    .step = Task_Dat2MapSceneryLoad_Step,
    .free = Task_Dat2MapLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2MapTerrainLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2MapLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_MapTerrainHas(provider, CacheProvider_MapId(map_x, map_z)) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MapTerrainLoad_VTable;
    strcpy(task->task.name, "Dat2MapTerrainLoad");
    task->bc = dat2_buildcache;
    task->map_x = map_x;
    task->map_z = map_z;
    PT_INIT(&task->pt);
    return &task->task;
}

struct ToriRS_Task*
CreateTask_Dat2MapSceneryLoad(
    struct CacheProvider* provider,
    int map_x,
    int map_z)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2MapLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_MapSceneryHas(provider, CacheProvider_MapId(map_x, map_z)) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2MapSceneryLoad_VTable;
    strcpy(task->task.name, "Dat2MapSceneryLoad");
    task->bc = dat2_buildcache;
    task->map_x = map_x;
    task->map_z = map_z;
    PT_INIT(&task->pt);
    return &task->task;
}
