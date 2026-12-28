#ifndef RSCACHE_IO_H
#define RSCACHE_IO_H

#include <assert.h>
#include <asyncio.h>
#include <rscache.h>

/*
 * Dat2 loads name a table by role, not by number.
 *
 * `item->u.cache.table_id` on a dat2 item therefore holds an enum RSCache_Dat2Table, and
 * the on-disk id is settled in the platform layer, which holds the open cache and knows
 * its branch (see dat2_resolve_table in platform_x_io.c). Ids are not portable: 19 is
 * OldSchool's worldmap and RS2's objs, so a shim that queued a number would be queueing a
 * different thing depending on which cache happened to be open.
 *
 * Dat1 items are unaffected — they carry RSCACHE_DAT1_DISK_TABLE_* ids, a separate
 * container with its own layout.
 */

/** Does this cache have `table` at all? Tasks for a table only one branch or era has
 *  (world map, db index, materials) gate on this rather than queueing a load that the
 *  platform layer will only refuse.
 *
 *  The branch decides first. Then the one era test: the OldSchool launch build (revision
 *  1) ships idx0..idx15 and nothing past them -- its client opens exactly those sixteen
 *  (openJs5(0..15) in the launch Client's loading step 30), so every table it is told of
 *  beyond the music patches is one it predates. When later OldSchool revisions grew the
 *  rest is not established in this tree, so they keep the branch's answer. */
static inline bool
RSCache_IO_ProfileHasDat2Table(
    const struct RSCache* profile,
    enum RSCache_Dat2Table table)
{
    int game = profile ? profile->game : RSCACHE_GAME_OLDSCHOOL;
    int disk = RSCache_Dat2DiskTableForGame(game, table);
    if( disk == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return false;
    if( profile && profile->game == RSCACHE_GAME_OLDSCHOOL && profile->revision == 1 )
        return disk <= RSCACHE_DAT2_OSRS_TABLE_MUSIC_PATCHES;
    return true;
}

/*
 * Dat1 map chunk. archive_id carries the map square id, not a cache archive
 * id: only the disk layer holds the versionlist map_index that maps a region
 * to its terrain and loc archives (see load_cache_item_dat1). Both decoders
 * return NULL when the cache ships no square for that region.
 */
static inline void
RSCache_IO_Dat1MapTerrainLoad(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int map_x,
    int map_z)
{
    assert(io);
    assert(ToriRS_IO_TaskSlot(io, slot_id)->kind == TORIRS_IOK_NONE);
    ToriRS_IO_QueueCache(
        io,
        slot_id,
        0,
        RSCACHE_DAT1_DISK_TABLE_MAPS,
        RSCache_MapSquareId(map_x, map_z),
        TORIRS_IO_CACHE_DAT1_MAP_TERRAIN);
}

static inline struct RSCache_MapTerrain*
RSCache_IO_Dat1MapTerrainDecode(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int map_x,
    int map_z)
{
    assert(io);
    struct RSCache_MapTerrain* terrain = NULL;
    struct RSCache_Dat1DiskArchive* archive = NULL;
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, slot_id);
    assert(item->kind == TORIRS_IOK_CACHE);
    assert(item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN);

    archive = item->data;
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    if( !archive )
        return NULL;

    /* Dat1 terrain stores overlay/underlay ids in one byte; the dat2 format
     * widened them to two. Raw: the client's square derives its own resolved
     * heights (ToriRS_MapTerrainColumn), so a fixup here would be dropped. */
    terrain = RSCache_MapTerrainNewFromDecodeFlags(
        archive->data,
        archive->data_size,
        map_x,
        map_z,
        RSCACHE_MAP_TERRAIN_DECODE_U8 | RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP);
    RSCache_Dat1DiskArchiveFree(archive);
    return terrain;
}

static inline void
RSCache_IO_Dat1MapSceneryLoad(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int map_x,
    int map_z)
{
    assert(io);
    assert(ToriRS_IO_TaskSlot(io, slot_id)->kind == TORIRS_IOK_NONE);
    ToriRS_IO_QueueCache(
        io,
        slot_id,
        0,
        RSCACHE_DAT1_DISK_TABLE_MAPS,
        RSCache_MapSquareId(map_x, map_z),
        TORIRS_IO_CACHE_DAT1_MAP_SCENERY);
}

static inline struct RSCache_MapLocs*
RSCache_IO_Dat1MapSceneryDecode(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    assert(io);
    struct RSCache_MapLocs* locs = NULL;
    struct RSCache_Dat1DiskArchive* archive = NULL;
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, slot_id);
    assert(item->kind == TORIRS_IOK_CACHE);
    assert(item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY);

    archive = item->data;
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    if( !archive )
        return NULL;

    locs = RSCache_MapLocsNewDecode(archive->data, archive->data_size);
    RSCache_Dat1DiskArchiveFree(archive);
    return locs;
}

static inline void
RSCache_IO_Dat2ReferenceTableLoad(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int table_id)
{
    assert(io);
    assert(ToriRS_IO_TaskSlot(io, slot_id)->kind == TORIRS_IOK_NONE);
    ToriRS_IO_QueueReferenceTable(io, slot_id, table_id);
}

static inline struct RSCache_ReferenceTable*
RSCache_IO_Dat2ReferenceTableDecode(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    assert(io);
    struct RSCache_ReferenceTable* table = NULL;
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, slot_id);
    assert(item->kind == TORIRS_IOK_REFERENCE_TABLE);

    table = item->data;
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    return table;
}

static inline void
RSCache_IO_Dat2MapArchiveLoad(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int archive_id)
{
    assert(io);
    assert(ToriRS_IO_TaskSlot(io, slot_id)->kind == TORIRS_IOK_NONE);
    ToriRS_IO_QueueCache(
        io, slot_id, 0, RSCACHE_DAT2_TABLE_MAPS, archive_id, TORIRS_IO_CACHE_DAT2);
}

static inline struct RSCache_Dat2DiskArchive*
RSCache_IO_Dat2MapArchiveDecode(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    assert(io);
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, slot_id);
    assert(item->kind == TORIRS_IOK_CACHE);
    assert(item->u.cache.table_id == RSCACHE_DAT2_TABLE_MAPS);
    assert(item->u.cache.flags == TORIRS_IO_CACHE_DAT2);

    archive = item->data;
    if( !archive )
    {
        ToriRS_IO_ClearItem(item);
        return NULL;
    }
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    return archive;
}

#endif
