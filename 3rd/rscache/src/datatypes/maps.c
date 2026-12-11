#include "maps.h"
#include "../rscache_alloc.h"

#include "../archive.h"
#include "../dat2disk.h"
#include "../filelist.h"
#include "../reference_table.h"
#include "../forms/misc/map_forms.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"
#include "noise.h"
#include "mapsquares.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
generate_height(
    int x,
    int y)
{
    int n = RSCache_NoisePerlinNoise(x + 45365, y + 91923, 4) - 128 +
            ((RSCache_NoisePerlinNoise(x + 10294, y + 37821, 2) - 128) >> 1) +
            ((RSCache_NoisePerlinNoise(x, y, 1) - 128) >> 2);
    n = (int)(0.3 * n) + 35;
    if( n < 10 )
    {
        n = 10;
    }
    else if( n > 60 )
    {
        n = 60;
    }
    return n;
}

int
RSCache_MapProceduralHeight(
    int world_x,
    int world_z)
{
    return -generate_height(world_x + 932731, world_z + 556238) *
           RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
}

void
RSCache_MapTerrainFixup(
    struct RSCache_MapTerrain* map_terrain,
    int map_x,
    int map_z)
{
    int base_x = map_x * 64;
    int base_z = map_z * 64;
    for( int level = 0; level < RSCACHE_MAP_TERRAIN_LEVELS; level++ )
    {
        for( int z = 0; z < RSCACHE_MAP_TERRAIN_Z; z++ )
        {
            for( int x = 0; x < RSCACHE_MAP_TERRAIN_X; x++ )
            {
                struct RSCache_MapFloor* map =
                    &map_terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level)];
                if( map->height == 0 )
                {
                    if( level == 0 )
                    {
                        map->height = RSCache_MapProceduralHeight(base_x + x, base_z + z);
                    }
                    else
                    {
                        int lower = map_terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level - 1)].height;
                        map->height = lower - RSCACHE_MAP_UNITS_LEVEL_HEIGHT;
                    }
                }
                else
                {
                    if( map->height == 1 )
                        map->height = 0;

                    if( level == 0 )
                    {
                        map->height = -map->height * RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
                    }
                    else
                    {
                        int lower = map_terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level - 1)].height;
                        map->height = lower - map->height * RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
                    }
                }
            }
        }
    }
    map_terrain->is_fixedup = true;
}

static int
dat2_map_archive_id(
    struct RSCache_Dat2Disk* cache,
    const char* name_fmt,
    int map_x,
    int map_z)
{
    char name[13];

    snprintf(name, sizeof(name), name_fmt, map_x, map_z);

    int name_hash = RSCache_ArchiveNameHashDat2(name);

    int maps_table = RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS);
    if( maps_table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return -1;

    struct RSCache_ReferenceTable* table =
        RSCache_Dat2DiskReferenceTable(cache, maps_table);
    if( !table )
        return -1;

    for( int i = 0; i < table->archive_count; i++ )
    {
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    }

    return -1;
}

/** True when the maps table lists `archive_id` as a present archive. */
static bool
dat2_maps_has_archive(
    struct RSCache_Dat2Disk* cache,
    int archive_id)
{
    int maps_table = RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS);
    if( maps_table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return false;
    struct RSCache_ReferenceTable* table =
        RSCache_Dat2DiskReferenceTable(cache, maps_table);
    if( !table || archive_id < 0 || archive_id >= table->archive_count )
        return false;
    if( !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return false;
    /* A region group carries terrain and locs as files 0 and 1. A one-file
     * archive at that id is some named square's m/l file, not a group: in a
     * named cache whose archive ids run densely from 0 (the launch cache's
     * 0..1851), the numeric region id of every square with x < 8 lands on one,
     * and reading it as a group handed back another square's bytes. */
    return RSCache_ReferenceTableChildCount(table, archive_id) >= 2;
}

/* Declared in maps.h, where its contract is documented. */
int
RSCache_MapDat2ArchiveId(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z,
    bool want_locs,
    int* out_file_index)
{
    assert(out_file_index);
    *out_file_index = -1;

    int named = dat2_map_archive_id(cache, want_locs ? "l%d_%d" : "m%d_%d", map_x, map_z);
    if( named >= 0 )
        return named;

    int region_id = RSCache_MapSquareId(map_x, map_z);
    if( dat2_maps_has_archive(cache, region_id) )
    {
        *out_file_index = want_locs ? 1 : 0;
        return region_id;
    }
    return -1;
}

bool
RSCache_MapSquareExists(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z)
{
    int file_index;

    assert(cache);
    if( map_x < 0 || map_z < 0 || map_x > 0xff || map_z > 0xff )
        return false;
    return RSCache_MapDat2ArchiveId(cache, map_x, map_z, false, &file_index) >= 0 ||
           RSCache_MapDat2ArchiveId(cache, map_x, map_z, true, &file_index) >= 0;
}

bool
RSCache_MapDat2Payload(
    struct RSCache_Dat2Disk* cache,
    struct RSCache_Dat2DiskArchive* archive,
    bool want_locs,
    char** out_data,
    int* out_size,
    struct RSCache_FileList** out_files)
{
    assert(archive);
    assert(out_data);
    assert(out_size);
    assert(out_files);
    *out_files = NULL;
    *out_data = archive->data;
    *out_size = archive->data_size;

    if( archive->file_count < 0 && cache )
        RSCache_Dat2DiskArchiveInitMetadata(cache, archive);

    if( archive->file_count < 2 )
        return true;

    struct RSCache_FileList* files =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files || files->file_count < 2 )
    {
        RSCache_FileListFree(files);
        return false;
    }
    int idx = want_locs ? 1 : 0;
    *out_data = files->files[idx];
    *out_size = files->file_sizes[idx];
    *out_files = files;
    return true;
}

struct RSCache_Dat2DiskArchive*
RSCache_MapTerrainArchiveNewLoad(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z)
{
    struct RSCache_Dat2DiskArchive* archive = NULL;
    int file_index;
    int archive_id = RSCache_MapDat2ArchiveId(cache, map_x, map_z, false, &file_index);

    if( archive_id == -1 )
    {
        printf("Failed to load map terrain %d, %d (archive_id: %d)\n", map_x, map_z, archive_id);
        return NULL;
    }

    archive = RSCache_Dat2DiskArchiveNewLoad(
        cache, RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS), archive_id);
    if( !archive )
    {
        printf("Failed to load map terrain %d, %d cache_load\n", map_x, map_z);
        return NULL;
    }
    RSCache_Dat2DiskArchiveInitMetadata(cache, archive);

    return archive;
}

/* The archive's terrain payload, decoded with `flags`. */
static struct RSCache_MapTerrain*
map_terrain_from_archive(
    struct RSCache_Dat2DiskArchive* archive,
    int map_x,
    int map_z,
    int flags)
{
    char* data;
    int size;
    struct RSCache_FileList* files = NULL;
    assert(archive);
    if( !RSCache_MapDat2Payload(NULL, archive, false, &data, &size, &files) )
    {
        printf("Failed to load map terrain %d, %d (grouped payload)\n", map_x, map_z);
        return NULL;
    }

    struct RSCache_MapTerrain* map_terrain =
        RSCache_MapTerrainNewFromDecodeFlags(data, size, map_x, map_z, flags);
    RSCache_FileListFree(files);
    if( !map_terrain )
    {
        printf("Failed to load map terrain %d, %d terrain_new_from_decode\n", map_x, map_z);
        return NULL;
    }

    return map_terrain;
}

struct RSCache_MapTerrain*
RSCache_MapTerrainNewFromArchive(
    struct RSCache_Dat2DiskArchive* archive,
    int map_x,
    int map_z)
{
    /* Legacy entry point: assumes the modern OSRS width. Callers that know their
     * cache should use the Profile variant — a pre-209 square decodes as void
     * here. M1: this used to hand a NULL profile to RSCache_MapTerrainFlags,
     * which asserts; the width is now named directly. */
    return map_terrain_from_archive(archive, map_x, map_z, RSCACHE_MAP_TERRAIN_DECODE_U16);
}

struct RSCache_MapTerrain*
RSCache_MapTerrainNewFromArchiveProfile(
    struct RSCache_Dat2DiskArchive* archive,
    int map_x,
    int map_z,
    const struct RSCache* cache)
{
    return RSCache_MapTerrainNewFromArchiveProfileFlags(archive, map_x, map_z, cache, 0);
}

struct RSCache_MapTerrain*
RSCache_MapTerrainNewFromArchiveProfileFlags(
    struct RSCache_Dat2DiskArchive* archive,
    int map_x,
    int map_z,
    const struct RSCache* cache,
    int extra_flags)
{
    assert(cache);
    return map_terrain_from_archive(
        archive, map_x, map_z, RSCache_MapTerrainFlags(cache) | extra_flags);
}

/*
 * The terrain layouts by the width bit of a decode flag word. Every caller's
 * word names one: a revision's own (RSCache_MapTerrainFlags), or a dat1
 * reader's explicit u8. The revision tables state the form
 * (src/forms/misc/map_forms.h); this maps the two names onto each other.
 */
static const struct
{
    int width_flag;
    const struct RSCache_MapTerrainForm* form;
} k_map_terrain_forms[] = {
    { RSCACHE_MAP_TERRAIN_DECODE_U16, &map_terrain_v2 },
    { RSCACHE_MAP_TERRAIN_DECODE_U8, &map_terrain_v1 },
};

static const struct RSCache_MapTerrainForm*
map_terrain_form_for_flags(int flags)
{
    int width_flag = flags & RSCACHE_MAP_TERRAIN_DECODE_U8;
    for( size_t i = 0; i < sizeof(k_map_terrain_forms) / sizeof(k_map_terrain_forms[0]); i++ )
    {
        if( k_map_terrain_forms[i].width_flag == width_flag )
            return k_map_terrain_forms[i].form;
    }
    assert(!"no terrain form for this width flag");
    return NULL;
}

int
RSCache_MapTerrainFlags(const struct RSCache* cache)
{
    /*
     * The revision table's terrain form: u16 tile codes from OldSchool 209
     * (map_terrain_v2), u8 everywhere else (map_terrain_v1) -- RS2 dat2 and
     * dat1 included, whose revision numbers clear 209 on another lineage.
     */
    const struct RSCache_MapTerrainForm* form = RSCache_ProfileRev(cache)->misc.map_terrain;
    assert(form);
    for( size_t i = 0; i < sizeof(k_map_terrain_forms) / sizeof(k_map_terrain_forms[0]); i++ )
    {
        if( k_map_terrain_forms[i].form == form )
            return k_map_terrain_forms[i].width_flag;
    }
    assert(!"terrain slot names a form with no width flag");
    return RSCACHE_MAP_TERRAIN_DECODE_U16;
}

bool
RSCache_MapLocsEncrypted(const struct RSCache* cache)
{
    /* The revision table's loc storage (src/forms/misc/map_locs_forms.c):
     * OldSchool below 237 and RS2 dat2 from 414 are keyed; the Void builds
     * are tables of their own whose locs were stored plain. */
    const struct RSCache_MapLocsForm* form = RSCache_ProfileRev(cache)->misc.map_locs;
    assert(form);
    return form->xtea;
}

struct RSCache_MapTerrain*
RSCache_MapTerrainNewFromDecodeFlags(
    char* data,
    int data_size,
    int map_x,
    int map_z,
    int flags)
{
    struct RSCache_MapTerrain* map_terrain = RSCACHE_MALLOC(sizeof(struct RSCache_MapTerrain));
    assert(map_terrain);
    memset(map_terrain, 0, sizeof(struct RSCache_MapTerrain));

    map_terrain->map_x = map_x;
    map_terrain->map_z = map_z;

    struct RSCache_Buffer buffer = { .data = (uint8_t*)(data), .position = 0, .size = (uint32_t)(data_size) };

    map_terrain_form_for_flags(flags)->decode(map_terrain, &buffer);

    /* A stream that runs out before its last tile is truncated: the reads past
     * the end came back as the zeros that end each tile, so every later tile
     * would read as empty. (The 3-byte square m98_199 of OldSchool 233+ is the
     * one such file in the real caches.) */
    if( buffer.short_read )
    {
        RSCACHE_FREE(map_terrain);
        return NULL;
    }

    /*
     * Whatever the tile loop did not reach. The client stops here too, so this is
     * not data anyone reads — but it is data the file has, and dropping it makes
     * every re-encoded square one byte short of the original.
     */
    if( buffer.position < buffer.size )
    {
        map_terrain->trailing_size = (int)(buffer.size - buffer.position);
        map_terrain->trailing = RSCACHE_MALLOC((size_t)map_terrain->trailing_size);
        assert(map_terrain->trailing);
        memcpy(map_terrain->trailing, buffer.data + buffer.position,
               (size_t)map_terrain->trailing_size);
    }

    /* RSCache_MapTerrainFixup sets is_fixedup itself. */
    if( !(flags & RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP) )
        RSCache_MapTerrainFixup(map_terrain, map_x, map_z);

    return map_terrain;
}

uint32_t
RSCache_MapTerrainEncodeBound(int flags)
{
    return map_terrain_form_for_flags(flags)->encode_bound;
}

uint32_t
RSCache_MapTerrainEncodeBoundFor(
    const struct RSCache_MapTerrain* map_terrain,
    int flags)
{
    uint32_t bound = RSCache_MapTerrainEncodeBound(flags);
    if( map_terrain && map_terrain->trailing_size > 0 )
        bound += (uint32_t)map_terrain->trailing_size;
    return bound;
}

/* Codes that would decode as another kind of code: an overlay code outside
 * 2..49, settings past 32 (code 50..81). Ids too wide for their writer are
 * the fits probe's to refuse. */
static bool
map_terrain_fits(const struct RSCache_MapTerrain* map_terrain)
{
    for( int i = 0; i < RSCACHE_CHUNK_TILE_COUNT; i++ )
    {
        const struct RSCache_MapFloor* tile = &map_terrain->tiles_xyz[i];
        if( tile->attr_opcode != 0 && (tile->attr_opcode < 2 || tile->attr_opcode > 49) )
            return false;
        if( tile->settings > 32 )
            return false;
    }
    return map_terrain->trailing_size >= 0;
}

uint32_t
RSCache_MapTerrainEncode(
    const struct RSCache_MapTerrain* map_terrain,
    int flags,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(map_terrain);
    assert(out);
    if( out_capacity < RSCache_MapTerrainEncodeBoundFor(map_terrain, flags) )
        return 0;
    if( !map_terrain_fits(map_terrain) )
        return 0;

    struct RSCache_Buffer buffer;
    /* D3: a value its tile-code width cannot carry (an overlay id, an
     * underlay past the layout's largest code) refuses the square. */
    RSCache_BufferInitProbe(&buffer);
    map_terrain_form_for_flags(flags)->encode(map_terrain, &buffer);
    bool unfit = RSCache_BufferUnfit(&buffer);
    RSCache_BufferRelease(&buffer);
    if( unfit )
        return 0;

    RSCache_BufferInit(&buffer, out, out_capacity);

    map_terrain_form_for_flags(flags)->encode(map_terrain, &buffer);

    if( map_terrain->trailing && map_terrain->trailing_size > 0 )
        pdata(&buffer, map_terrain->trailing, (uint32_t)map_terrain->trailing_size);

    return buffer.position;
}

struct RSCache_MapTerrain*
RSCache_MapTerrainNewDecode(
    char* data,
    int data_size,
    int map_x,
    int map_z)
{
    return RSCache_MapTerrainNewFromDecodeFlags(
        data, data_size, map_x, map_z, RSCACHE_MAP_TERRAIN_DECODE_U16);
}

void
RSCache_MapTerrainFree(struct RSCache_MapTerrain* map_terrain)
{
    if( map_terrain )
    {
        RSCACHE_FREE(map_terrain->trailing);
        RSCACHE_FREE(map_terrain);
    }
}

struct RSCache_MapLocs*
RSCache_MapLocsNewDecode(
    char* data,
    int data_size)
{
    struct RSCache_MapLocs* map_locs = RSCACHE_MALLOC(sizeof(struct RSCache_MapLocs));
    assert(map_locs);
    memset(map_locs, 0, sizeof(struct RSCache_MapLocs));

    int count = 0;
    int pos = 0;
    int id = -1;
    int id_offset;

    struct RSCache_Buffer buffer = { .data = (uint8_t*)(data), .position = 0, .size = (uint32_t)(data_size) };

    while( pos < data_size &&
           (id_offset = RSCache_BufferGsmart1or2extended(&buffer)) != 0 )
    {
        id += id_offset;

        int position = 0;
        int pos_offset;
        while( (pos_offset = RSCache_BufferGsmart1or2(&buffer)) != 0 )
        {
            g1(&buffer);
            position += pos_offset - 1;
            count++;
            pos++;
        }
        (void)position;
        (void)id;
    }

    /* A stream that runs out before its terminators is truncated, not a
     * square with fewer locs: the reads past the end came back as the zeros
     * that end the loops. */
    if( buffer.short_read )
    {
        RSCACHE_FREE(map_locs);
        return NULL;
    }

    map_locs->locs = NULL;
    if( count > 0 )
    {
        map_locs->locs = RSCACHE_MALLOC(sizeof(struct RSCache_MapLoc) * (size_t)count);
        assert(map_locs->locs);
    }
    map_locs->locs_count = count;

    buffer.position = 0;

    pos = 0;
    id = -1;
    int loc_idx = 0;

    while( pos < data_size &&
           (id_offset = RSCache_BufferGsmart1or2extended(&buffer)) != 0 )
    {
        id += id_offset;

        int position = 0;
        int pos_offset;
        while( (pos_offset = RSCache_BufferGsmart1or2(&buffer)) != 0 )
        {
            position += pos_offset - 1;

            int local_z = position & 0x3F;
            int local_x = (position >> 6) & 0x3F;
            int height = (position >> 12) & 0x3;

            int attributes = g1(&buffer);
            int shape_select = attributes >> 2;
            int orientation = attributes & 0x3;

            map_locs->locs[loc_idx].loc_id = id;
            map_locs->locs[loc_idx].shape_select = shape_select;
            map_locs->locs[loc_idx].orientation = orientation;
            map_locs->locs[loc_idx].chunk_pos_x = local_x;
            map_locs->locs[loc_idx].chunk_pos_z = local_z;
            map_locs->locs[loc_idx].chunk_pos_level = height;

            loc_idx++;
        }
    }

    return map_locs;
}

/** Wire position: level in bits 12-13, x in 6-11, z in 0-5. */
static int
map_loc_packed_position(const struct RSCache_MapLoc* loc)
{
    return ((loc->chunk_pos_level & 0x3) << 12) | ((loc->chunk_pos_x & 0x3F) << 6) |
           (loc->chunk_pos_z & 0x3F);
}

struct map_loc_order
{
    int index;
    int loc_id;
    int position;
};

static int
map_loc_compare(
    const void* lhs,
    const void* rhs)
{
    const struct map_loc_order* left = lhs;
    const struct map_loc_order* right = rhs;
    if( left->loc_id != right->loc_id )
        return left->loc_id < right->loc_id ? -1 : 1;
    if( left->position != right->position )
        return left->position < right->position ? -1 : 1;
    /* Stable on ties: two locs sharing a tile keep the order the caller gave,
     * because the client draws them in stream order. */
    return left->index - right->index;
}

uint32_t
RSCache_MapLocsEncodeBound(const struct RSCache_MapLocs* map_locs)
{
    assert(map_locs);
    /* Worst case per loc: a fresh id run (its id delta, at most loc_id + 1, as
     * an extended smart: two bytes per 32767 escape plus a two-byte rest; and
     * the run's terminator), a 2-byte position smart and the attribute byte.
     * The old fixed 9 bytes a loc undercounted ids past 98301. Saturates at
     * UINT32_MAX; a negative id (which the encoder refuses) counts as 0. */
    uint64_t bound = 8u;
    for( int i = 0; i < map_locs->locs_count; i++ )
    {
        int64_t delta = (int64_t)map_locs->locs[i].loc_id + 1;
        if( delta < 0 )
            delta = 0;
        bound += 2u * (uint64_t)(delta / 32767) + 2u + 1u + 2u + 1u;
    }
    return bound > UINT32_MAX ? UINT32_MAX : (uint32_t)bound;
}

uint32_t
RSCache_MapLocsEncode(
    const struct RSCache_MapLocs* map_locs,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(map_locs);
    assert(out);
    if( out_capacity < RSCache_MapLocsEncodeBound(map_locs) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    int count = map_locs->locs_count;
    if( count <= 0 )
    {
        /* An empty square is a bare terminator, not an empty file — the decoder
         * loops until it reads a zero id delta. */
        p1(&buffer, 0);
        return buffer.position;
    }

    struct map_loc_order* order = RSCACHE_MALLOC((size_t)count * sizeof(*order));
    assert(order);
    for( int i = 0; i < count; i++ )
    {
        const struct RSCache_MapLoc* loc = &map_locs->locs[i];
        /* Fields that do not fit the wire would encode as a different loc rather
         * than fail, so they are refused. */
        if( loc->loc_id < 0 || loc->chunk_pos_x < 0 || loc->chunk_pos_x > 63 ||
            loc->chunk_pos_z < 0 || loc->chunk_pos_z > 63 || loc->chunk_pos_level < 0 ||
            loc->chunk_pos_level > 3 || loc->shape_select < 0 || loc->shape_select > 63 ||
            loc->orientation < 0 || loc->orientation > 3 )
        {
            RSCACHE_FREE(order);
            return 0;
        }
        order[i].index = i;
        order[i].loc_id = loc->loc_id;
        order[i].position = map_loc_packed_position(loc);
    }
    qsort(order, (size_t)count, sizeof(*order), map_loc_compare);

    int previous_id = -1;
    int index = 0;
    while( index < count )
    {
        int loc_id = order[index].loc_id;
        psmart1or2extended(&buffer, loc_id - previous_id);
        previous_id = loc_id;

        int previous_position = 0;
        while( index < count && order[index].loc_id == loc_id )
        {
            const struct RSCache_MapLoc* loc = &map_locs->locs[order[index].index];
            /* The reader does `position += offset - 1`, so the offset carries the
             * delta plus one — which is also why a zero offset can terminate the
             * run without colliding with a repeated tile. */
            psmart1or2(&buffer, order[index].position - previous_position + 1);
            previous_position = order[index].position;
            p1(&buffer, (loc->shape_select << 2) | (loc->orientation & 0x3));
            index++;
        }
        p1(&buffer, 0);
    }
    p1(&buffer, 0);

    RSCACHE_FREE(order);
    return buffer.position;
}

void
RSCache_MapLocsFree(struct RSCache_MapLocs* map_locs)
{
    if( map_locs )
    {
        RSCACHE_FREE(map_locs->locs);
        RSCACHE_FREE(map_locs);
    }
}

struct RSCache_Dat2DiskArchive*
RSCache_MapLocsArchiveNewLoad(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z)
{
    assert(cache);
    const struct RSCache* profile = RSCache_Dat2DiskProfile(cache);
    assert(profile && "Dat2DiskSetProfile required before map loc load");

    uint32_t* xtea_key = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    int file_index;
    int archive_id = RSCache_MapDat2ArchiveId(cache, map_x, map_z, true, &file_index);
    int maps_table = RSCache_Dat2DiskTableId(cache, RSCACHE_DAT2_TABLE_MAPS);
    if( archive_id < 0 )
    {
        printf("Failed to load map %d, %d (archive_id)\n", map_x, map_z);
        goto error;
    }
    if( RSCache_MapLocsEncrypted(profile) )
    {
        xtea_key = RSCache_Dat2DiskArchiveXteaKey(cache, maps_table, archive_id);
        if( !xtea_key )
        {
            printf("Failed to load xtea key for map %d, %d\n", map_x, map_z);
            goto error;
        }
    }

    archive =
        RSCache_Dat2DiskArchiveNewLoadDecrypted(cache, maps_table, archive_id, xtea_key);
    if( !archive )
    {
        printf("Failed to load map %d, %d\n", map_x, map_z);
        goto error;
    }
    RSCache_Dat2DiskArchiveInitMetadata(cache, archive);

    return archive;

error:
    RSCache_Dat2DiskArchiveFree(archive);
    return NULL;
}
