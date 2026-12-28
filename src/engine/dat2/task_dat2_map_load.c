#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_map_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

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
    int map_x;
    int map_z;
    /* The maps reference table's load, while this square waits on it. */
    int ref_join;
    /* How the maps reference table's attempt ended (Assets_AwaitOutcome). */
    enum AssetOutcome ref_outcome;
    /* The scenery load of a cache whose map locs are encrypted: the square's
     * loc key, as the platform's key store answered it (TORIRS_IOK_MAP_KEY). */
    int keyed;
    /* No key for a square of an encrypted cache: read plain instead, and if
     * that fails too say the key is what is missing. */
    int keyless;
    int32_t key[4];
    /* The scenery archive, kept across the key read's yield (a protothread's
     * locals do not survive one). */
    int locs_archive;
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
    struct ToriRS_IOBatch* io)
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
            ToriRS_IO_NotResident(io);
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

    RSCache_IO_Dat2MapArchiveLoad(io, 0, archive_id);
    TASK_AWAIT_READ(&task->pt, io);

    archive = RSCache_IO_Dat2MapArchiveDecode(io, 0);
    if( !archive )
    {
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
    RSCache_Dat2DiskArchiveFree(archive);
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

/* The answer to the scenery load's TORIRS_IOK_MAP_KEY read, taken into the
 * task: 1 with the key; 0 when the store has none; -1 when the store is a
 * worker's that has not been given it (NOT_RESIDENT, counted on the item).
 *
 * "None" is not yet an error. A cache of the encrypted era still ships some
 * squares plain: the launch cache (OldSchool 1) has 145 of its 926 loc
 * archives unencrypted, 88 of them holding locs (165,335 in all), and a key
 * file says so with an all-zero key -- which the key store drops on Put. The
 * caller reads such a square plain and reports only if that fails too. */
static int
map_key_take(
    struct ToriRS_IOBatch* io,
    struct Task_Dat2MapLoad* task)
{
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, 0);
    int const error = item->error_code;

    assert(item->kind == TORIRS_IOK_MAP_KEY);
    memcpy(task->key, item->u.map_key.key, sizeof(task->key));
    ToriRS_IO_ClearItem(item);
    if( error == 0 )
        return 1;
    if( error == TORIRS_IO_ERR_NOT_RESIDENT )
        return -1;
    return 0;
}

static enum ToriRS_TaskStep
Task_Dat2MapSceneryLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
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
    int key_answer;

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
            ToriRS_IO_NotResident(io);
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

    /* A cache whose map locs are encrypted (OldSchool below 237): the
     * square's loc key from the platform's key store first -- a key file of
     * this cache's, or what a REBUILD sent (platform/platform_map_keys.h) --
     * then the archive read decrypted with it. A worker's store that has not
     * been given the key yet answers NOT_RESIDENT, and so does this load. */
    task->keyed = RSCache_MapLocsEncrypted(CacheProvider_Profile(&task->bc->base));
    task->keyless = 0;
    task->locs_archive = archive_id;
    if( task->keyed )
    {
        ToriRS_IO_QueueMapKey(io, 0, task->map_x, task->map_z);
        TASK_AWAIT_READ(&task->pt, io);
        key_answer = map_key_take(io, task);
        if( key_answer < 0 )
            PT_EXIT(&task->pt);
        if( key_answer > 0 )
            ToriRS_IO_QueueCacheKeyed(io, 0, 0, RSCACHE_DAT2_TABLE_MAPS, task->locs_archive,
                                      TORIRS_IO_CACHE_DAT2, task->key);
        else
        {
            /* A plain square of an encrypted-era cache (map_key_take says
             * why). An encrypted archive read without its key fails to
             * inflate, so this cannot hand back garbage as locs. */
            task->keyless = 1;
            RSCache_IO_Dat2MapArchiveLoad(io, 0, task->locs_archive);
        }
    }
    else
        RSCache_IO_Dat2MapArchiveLoad(io, 0, archive_id);
    TASK_AWAIT_READ(&task->pt, io);

    /* A key that does not open the archive is not "no locs": say whose. */
    if( ToriRS_IO_TaskSlot(io, 0)->error_code == TORIRS_IO_ERR_BAD_KEY )
        TORIRS_ERR("map (%d,%d): its loc key does not decrypt its scenery archive (refused; the "
                   "square's other key, or the next one a server sends, is used)\n",
                   task->map_x, task->map_z);
    archive = RSCache_IO_Dat2MapArchiveDecode(io, 0);
    if( !archive && task->keyless )
    {
        TORIRS_ERR("map (%d,%d): no loc key for its encrypted scenery (no key file has one and no "
                   "server sent one, and it does not read plain)\n",
                   task->map_x, task->map_z);
        PT_EXIT(&task->pt);
    }
    if( !archive )
    {
        TORIRS_ERR("Failed to load scenery archive for map (%d,%d)\n", task->map_x, task->map_z);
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
            RSCache_Dat2DiskArchiveFree(archive);
            PT_EXIT(&task->pt);
        }
        data = files->files[1];
        size = files->file_sizes[1];
    }

    rscache_locs = RSCache_MapLocsNewDecode(data, size);
    RSCache_FileListFree(files);
    RSCache_Dat2DiskArchiveFree(archive);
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
