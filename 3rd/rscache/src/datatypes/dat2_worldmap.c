#include "dat2_worldmap.h"
#include "../rscache_alloc.h"

#include <assert.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
RSCache_WorldMapFlags(const struct RSCache* cache)
{
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_WORLDMAP, 238, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        return RSCACHE_WORLDMAP_DECODE_REV238_NO_GROUP_FILE;
    return 0;
}

static bool
rscache_worldmap_section_decode(
    struct RSCache_Buffer* buffer,
    struct RSCache_WorldMapSection* out)
{
    int type = RSCache_BufferG1(buffer);

    memset(out, 0, sizeof(*out));
    out->type = type;

    switch( type )
    {
    case RSCACHE_WORLDMAP_SECTION_REGION_RANGE:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_region_x_end = RSCache_BufferG2_12(buffer);
        out->src_region_y_end = RSCache_BufferG2_12(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_region_x_end = RSCache_BufferG2_12(buffer);
        out->dst_region_y_end = RSCache_BufferG2_12(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_REGION:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_CHUNK_RANGE:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_chunk_x_low = RSCache_BufferG1(buffer);
        out->src_chunk_x_high = RSCache_BufferG1(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_chunk_y_low = RSCache_BufferG1(buffer);
        out->src_chunk_y_high = RSCache_BufferG1(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_chunk_x_low = RSCache_BufferG1(buffer);
        out->dst_chunk_x_high = RSCache_BufferG1(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_chunk_y_low = RSCache_BufferG1(buffer);
        out->dst_chunk_y_high = RSCache_BufferG1(buffer);
        return true;

    case RSCACHE_WORLDMAP_SECTION_CHUNK:
        out->min_plane = RSCache_BufferG1(buffer);
        out->planes = RSCache_BufferG1(buffer);
        out->src_region_x = RSCache_BufferG2_12(buffer);
        out->src_chunk_x_low = RSCache_BufferG1(buffer);
        out->src_region_y = RSCache_BufferG2_12(buffer);
        out->src_chunk_y_low = RSCache_BufferG1(buffer);
        out->dst_region_x = RSCache_BufferG2_12(buffer);
        out->dst_chunk_x_low = RSCache_BufferG1(buffer);
        out->dst_region_y = RSCache_BufferG2_12(buffer);
        out->dst_chunk_y_low = RSCache_BufferG1(buffer);
        return true;

    default:
        printf("RSCache_WorldMapAreaDecodeInplace: unknown section type %d\n", type);
        return false;
    }
}

bool
RSCache_WorldMapAreaDecodeInplace(
    struct RSCache_WorldMapArea* entry,
    int area_id,
    const void* data,
    int data_size)
{
    struct RSCache_Buffer buffer;
    int section_count;

    assert(entry);
    assert(data_size >= 0);
    /* An empty record is a real cache state (a file with nothing in it), not
     * a caller's mistake: there is no area in it. */
    if( data_size == 0 )
        return false;
    assert(data);

    memset(entry, 0, sizeof(*entry));
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);

    entry->id = area_id;
    entry->internal_name = RSCache_BufferGjstr(&buffer);
    entry->external_name = RSCache_BufferGjstr(&buffer);
    entry->origin = RSCache_BufferG4_1234(&buffer);
    entry->unknown_int = RSCache_BufferG4_1234(&buffer); /* unused by the client; kept to re-encode */
    entry->background_colour = RSCache_BufferG4_1234(&buffer);
    entry->unknown_byte = RSCache_BufferG1(&buffer);
    entry->is_main = RSCache_BufferG1(&buffer) == 1;
    entry->zoom = RSCache_BufferG1(&buffer);

    section_count = RSCache_BufferG1(&buffer);
    if( section_count <= 0 )
        return true;

    entry->sections = RSCACHE_CALLOC((size_t)section_count, sizeof(*entry->sections));
    assert(entry->sections);

    for( int i = 0; i < section_count; i++ )
    {
        if( !rscache_worldmap_section_decode(&buffer, &entry->sections[i]) )
            return false;
        entry->section_count++;
    }
    return true;
}

/*
 * A compositemap file starts with two blocks of records describing the map's
 * own geometry, then the icon list. Each record's leading byte repeats its kind
 * (0 for the region block, 1 for the chunk block), which is what the reference
 * validates the stream against.
 *
 * OSRS >= 238 drops the trailing groupId/fileId BigSmart pair from each record.
 */
static void
rscache_worldmap_read_data0(
    struct RSCache_Buffer* buffer,
    bool has_group_file_ids,
    struct RSCache_WorldMapRegion* out)
{
    memset(out, 0, sizeof(*out));
    out->kind = RSCache_BufferG1(buffer);
    out->min_plane = RSCache_BufferG1(buffer);
    out->planes = RSCache_BufferG1(buffer);
    out->src_region_x = RSCache_BufferG2_12(buffer);
    out->src_region_y = RSCache_BufferG2_12(buffer);
    out->dst_region_x = RSCache_BufferG2_12(buffer);
    out->dst_region_y = RSCache_BufferG2_12(buffer);
    out->group_id = has_group_file_ids ? RSCache_BufferGsmart2or4null(buffer) : -1;
    out->file_id = has_group_file_ids ? RSCache_BufferGsmart2or4null(buffer) : -1;
}

static void
rscache_worldmap_read_data1(
    struct RSCache_Buffer* buffer,
    bool has_group_file_ids,
    struct RSCache_WorldMapRegion* out)
{
    memset(out, 0, sizeof(*out));
    out->kind = RSCache_BufferG1(buffer);
    out->min_plane = RSCache_BufferG1(buffer);
    out->planes = RSCache_BufferG1(buffer);
    out->src_region_x = RSCache_BufferG2_12(buffer);
    out->src_region_y = RSCache_BufferG2_12(buffer);
    out->src_chunk_x = RSCache_BufferG1(buffer);
    out->src_chunk_y = RSCache_BufferG1(buffer);
    out->dst_region_x = RSCache_BufferG2_12(buffer);
    out->dst_region_y = RSCache_BufferG2_12(buffer);
    out->dst_chunk_x = RSCache_BufferG1(buffer);
    out->dst_chunk_y = RSCache_BufferG1(buffer);
    out->group_id = has_group_file_ids ? RSCache_BufferGsmart2or4null(buffer) : -1;
    out->file_id = has_group_file_ids ? RSCache_BufferGsmart2or4null(buffer) : -1;
}

void
RSCache_WorldMapAreaDecodeIconsInplace(
    struct RSCache_WorldMapArea* entry,
    const void* data,
    int data_size,
    int flags)
{
    struct RSCache_Buffer buffer;
    int count;
    int data0_count;
    int data1_count;
    bool has_group_file_ids = (flags & RSCACHE_WORLDMAP_DECODE_REV238_NO_GROUP_FILE) == 0;

    assert(entry);
    assert(data_size >= 0);
    /* An empty record is a real cache state: no regions and no icons. */
    if( data_size == 0 )
        return;
    assert(data);

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);

    data0_count = RSCache_BufferG2_12(&buffer);
    entry->regions = NULL;
    entry->region_count = 0;

    /* Both blocks land in one array: they describe the same surface at two
     * granularities, and every consumer wants "what covers this region". The
     * allocation happens before the first block is read, so the second block's
     * count has to wait — read data0 into the array, then grow for data1. */
    if( data0_count > 0 )
    {
        entry->regions = RSCACHE_CALLOC((size_t)data0_count, sizeof(*entry->regions));
        assert(entry->regions);
        for( int i = 0; i < data0_count; i++ )
            rscache_worldmap_read_data0(&buffer, has_group_file_ids, &entry->regions[i]);
        entry->region_count = data0_count;
    }
    entry->data0_count = data0_count > 0 ? data0_count : 0;

    data1_count = RSCache_BufferG2_12(&buffer);
    if( data1_count > 0 )
    {
        struct RSCache_WorldMapRegion* grown = (struct RSCache_WorldMapRegion*)RSCACHE_REALLOC(
            entry->regions, (size_t)(data0_count + data1_count) * sizeof(*entry->regions));
        assert(grown);
        entry->regions = grown;
        for( int i = 0; i < data1_count; i++ )
            rscache_worldmap_read_data1(
                &buffer, has_group_file_ids, &entry->regions[data0_count + i]);
        entry->region_count = data0_count + data1_count;
    }

    count = RSCache_BufferG2_12(&buffer);
    if( count <= 0 )
        return;

    entry->icons = RSCACHE_CALLOC((size_t)count, sizeof(*entry->icons));
    assert(entry->icons);

    for( int i = 0; i < count; i++ )
    {
        entry->icons[i].element = RSCache_BufferGsmart2or4null(&buffer);
        entry->icons[i].coord = RSCache_BufferG4_1234(&buffer);
        entry->icons[i].hidden = RSCache_BufferG1(&buffer) == 1;
    }
    entry->icon_count = count;
}

void
RSCache_WorldMapAreaFreeInplace(struct RSCache_WorldMapArea* entry)
{
    if( !entry )
        return;
    RSCACHE_FREE(entry->internal_name);
    RSCACHE_FREE(entry->external_name);
    RSCACHE_FREE(entry->regions);
    RSCACHE_FREE(entry->sections);
    RSCACHE_FREE(entry->icons);
    memset(entry, 0, sizeof(*entry));
}

/* ---- encode -------------------------------------------------------------- */

static bool
rscache_worldmap_section_encode(
    struct RSCache_Buffer* buffer,
    const struct RSCache_WorldMapSection* section)
{
    RSCache_BufferP1(buffer, section->type);
    switch( section->type )
    {
    case RSCACHE_WORLDMAP_SECTION_REGION_RANGE:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP2_12(buffer, section->src_region_x_end);
        RSCache_BufferP2_12(buffer, section->src_region_y_end);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP2_12(buffer, section->dst_region_x_end);
        RSCache_BufferP2_12(buffer, section->dst_region_y_end);
        return true;
    case RSCACHE_WORLDMAP_SECTION_REGION:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        return true;
    case RSCACHE_WORLDMAP_SECTION_CHUNK_RANGE:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP1(buffer, section->src_chunk_x_low);
        RSCache_BufferP1(buffer, section->src_chunk_x_high);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP1(buffer, section->src_chunk_y_low);
        RSCache_BufferP1(buffer, section->src_chunk_y_high);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP1(buffer, section->dst_chunk_x_low);
        RSCache_BufferP1(buffer, section->dst_chunk_x_high);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP1(buffer, section->dst_chunk_y_low);
        RSCache_BufferP1(buffer, section->dst_chunk_y_high);
        return true;
    case RSCACHE_WORLDMAP_SECTION_CHUNK:
        RSCache_BufferP1(buffer, section->min_plane);
        RSCache_BufferP1(buffer, section->planes);
        RSCache_BufferP2_12(buffer, section->src_region_x);
        RSCache_BufferP1(buffer, section->src_chunk_x_low);
        RSCache_BufferP2_12(buffer, section->src_region_y);
        RSCache_BufferP1(buffer, section->src_chunk_y_low);
        RSCache_BufferP2_12(buffer, section->dst_region_x);
        RSCache_BufferP1(buffer, section->dst_chunk_x_low);
        RSCache_BufferP2_12(buffer, section->dst_region_y);
        RSCache_BufferP1(buffer, section->dst_chunk_y_low);
        return true;
    default:
        return false;
    }
}

uint32_t
RSCache_WorldMapAreaEncodeBound(const struct RSCache_WorldMapArea* entry)
{
    assert(entry);
    uint32_t bound = 32;
    bound += (uint32_t)(entry->internal_name ? strlen(entry->internal_name) : 0) + 1;
    bound += (uint32_t)(entry->external_name ? strlen(entry->external_name) : 0) + 1;
    /* The widest section is CHUNK_RANGE at 21 bytes including its type byte. */
    bound += (uint32_t)entry->section_count * 24u;
    return bound;
}

uint32_t
RSCache_WorldMapAreaEncode(
    const struct RSCache_WorldMapArea* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(entry);
    assert(out);
    assert(out_capacity >= RSCache_WorldMapAreaEncodeBound(entry));

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    RSCache_BufferPjstr(
        &buffer, entry->internal_name ? entry->internal_name : "");
    RSCache_BufferPjstr(
        &buffer, entry->external_name ? entry->external_name : "");
    RSCache_BufferP4_1234(&buffer, entry->origin);
    RSCache_BufferP4_1234(&buffer, entry->unknown_int);
    RSCache_BufferP4_1234(&buffer, entry->background_colour);
    RSCache_BufferP1(&buffer, entry->unknown_byte);
    RSCache_BufferP1(&buffer, entry->is_main ? 1 : 0);
    RSCache_BufferP1(&buffer, entry->zoom);

    RSCache_BufferP1(&buffer, entry->section_count);
    for( int i = 0; i < entry->section_count; i++ )
    {
        if( !rscache_worldmap_section_encode(&buffer, &entry->sections[i]) )
            return 0;
    }
    return buffer.position;
}

uint32_t
RSCache_WorldMapAreaEncodeIconsBound(const struct RSCache_WorldMapArea* entry)
{
    assert(entry);
    /* Per region: 15 fixed bytes plus two BigSmarts at 4 each. Per icon: a
     * BigSmart, a coord and a flag. */
    return 8u + (uint32_t)entry->region_count * 24u + (uint32_t)entry->icon_count * 10u;
}

uint32_t
RSCache_WorldMapAreaEncodeIcons(
    const struct RSCache_WorldMapArea* entry,
    int flags,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(entry);
    assert(out);
    assert(out_capacity >= RSCache_WorldMapAreaEncodeIconsBound(entry));
    bool has_group_file_ids = (flags & RSCACHE_WORLDMAP_DECODE_REV238_NO_GROUP_FILE) == 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    int data0_count = entry->data0_count;
    if( data0_count > entry->region_count )
        data0_count = entry->region_count;
    int data1_count = entry->region_count - data0_count;

    RSCache_BufferP2_12(&buffer, data0_count);
    for( int i = 0; i < data0_count; i++ )
    {
        const struct RSCache_WorldMapRegion* region = &entry->regions[i];
        RSCache_BufferP1(&buffer, region->kind);
        RSCache_BufferP1(&buffer, region->min_plane);
        RSCache_BufferP1(&buffer, region->planes);
        RSCache_BufferP2_12(&buffer, region->src_region_x);
        RSCache_BufferP2_12(&buffer, region->src_region_y);
        RSCache_BufferP2_12(&buffer, region->dst_region_x);
        RSCache_BufferP2_12(&buffer, region->dst_region_y);
        if( has_group_file_ids )
        {
            RSCache_BufferPsmart2or4null(&buffer, region->group_id);
            RSCache_BufferPsmart2or4null(&buffer, region->file_id);
        }
    }

    RSCache_BufferP2_12(&buffer, data1_count);
    for( int i = 0; i < data1_count; i++ )
    {
        const struct RSCache_WorldMapRegion* region = &entry->regions[data0_count + i];
        RSCache_BufferP1(&buffer, region->kind);
        RSCache_BufferP1(&buffer, region->min_plane);
        RSCache_BufferP1(&buffer, region->planes);
        RSCache_BufferP2_12(&buffer, region->src_region_x);
        RSCache_BufferP2_12(&buffer, region->src_region_y);
        RSCache_BufferP1(&buffer, region->src_chunk_x);
        RSCache_BufferP1(&buffer, region->src_chunk_y);
        RSCache_BufferP2_12(&buffer, region->dst_region_x);
        RSCache_BufferP2_12(&buffer, region->dst_region_y);
        RSCache_BufferP1(&buffer, region->dst_chunk_x);
        RSCache_BufferP1(&buffer, region->dst_chunk_y);
        if( has_group_file_ids )
        {
            RSCache_BufferPsmart2or4null(&buffer, region->group_id);
            RSCache_BufferPsmart2or4null(&buffer, region->file_id);
        }
    }

    RSCache_BufferP2_12(&buffer, entry->icon_count);
    for( int i = 0; i < entry->icon_count; i++ )
    {
        RSCache_BufferPsmart2or4null(&buffer, entry->icons[i].element);
        RSCache_BufferP4_1234(&buffer, entry->icons[i].coord);
        RSCache_BufferP1(&buffer, entry->icons[i].hidden ? 1 : 0);
    }
    return buffer.position;
}
