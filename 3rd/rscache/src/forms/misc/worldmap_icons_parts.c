/*
 * World map compositemap files (`struct RSCache_WorldMapArea` regions and
 * icons): the reader and writer the two forms share (worldmap_forms.h).
 * Moved from src/datatypes/dat2_worldmap.c, with the revision test replaced by
 * the form's group/file-id reader and writer.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "worldmap_forms.h"

#include "../../datatypes/dat2_worldmap.h"
#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

/*
 * A compositemap file starts with two blocks of records describing the map's
 * own geometry, then the icon list. Each record's leading byte repeats its kind
 * (0 for the region block, 1 for the chunk block), which is what the reference
 * validates the stream against.
 *
 * OSRS >= 238 drops the trailing groupId/fileId BigSmart pair from each record:
 * the two forms differ only in `ids_get`.
 */
static void
worldmap_icons_data0_get(
    struct RSCache_Buffer* buffer,
    void (*ids_get)(struct RSCache_Buffer*, struct RSCache_WorldMapRegion*),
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
    ids_get(buffer, out);
}

static void
worldmap_icons_data1_get(
    struct RSCache_Buffer* buffer,
    void (*ids_get)(struct RSCache_Buffer*, struct RSCache_WorldMapRegion*),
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
    ids_get(buffer, out);
}

/* A whole compositemap file, at `buffer`. */
static void
worldmap_icons_get(
    struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer,
    void (*ids_get)(struct RSCache_Buffer*, struct RSCache_WorldMapRegion*))
{
    int count;
    int data0_count;
    int data1_count;

    data0_count = RSCache_BufferG2_12(buffer);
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
            worldmap_icons_data0_get(buffer, ids_get, &entry->regions[i]);
        entry->region_count = data0_count;
    }
    entry->data0_count = data0_count > 0 ? data0_count : 0;

    data1_count = RSCache_BufferG2_12(buffer);
    if( data1_count > 0 )
    {
        struct RSCache_WorldMapRegion* grown = (struct RSCache_WorldMapRegion*)RSCACHE_REALLOC(
            entry->regions, (size_t)(data0_count + data1_count) * sizeof(*entry->regions));
        assert(grown);
        entry->regions = grown;
        for( int i = 0; i < data1_count; i++ )
            worldmap_icons_data1_get(buffer, ids_get, &entry->regions[data0_count + i]);
        entry->region_count = data0_count + data1_count;
    }

    count = RSCache_BufferG2_12(buffer);
    if( count <= 0 )
        return;

    entry->icons = RSCACHE_CALLOC((size_t)count, sizeof(*entry->icons));
    assert(entry->icons);

    for( int i = 0; i < count; i++ )
    {
        entry->icons[i].element = RSCache_BufferGsmart2or4null(buffer);
        entry->icons[i].coord = RSCache_BufferG4_1234(buffer);
        entry->icons[i].hidden = RSCache_BufferG1(buffer) == 1;
    }
    entry->icon_count = count;
}

/* The inverse of worldmap_icons_get; `ids_put` writes (or omits) each
 * record's group/file pair. */
static void
worldmap_icons_put(
    const struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer,
    void (*ids_put)(struct RSCache_Buffer*, const struct RSCache_WorldMapRegion*))
{
    int data0_count = entry->data0_count;
    if( data0_count > entry->region_count )
        data0_count = entry->region_count;
    int data1_count = entry->region_count - data0_count;

    RSCache_BufferP2_12(buffer, data0_count);
    for( int i = 0; i < data0_count; i++ )
    {
        const struct RSCache_WorldMapRegion* region = &entry->regions[i];
        RSCache_BufferP1(buffer, region->kind);
        RSCache_BufferP1(buffer, region->min_plane);
        RSCache_BufferP1(buffer, region->planes);
        RSCache_BufferP2_12(buffer, region->src_region_x);
        RSCache_BufferP2_12(buffer, region->src_region_y);
        RSCache_BufferP2_12(buffer, region->dst_region_x);
        RSCache_BufferP2_12(buffer, region->dst_region_y);
        ids_put(buffer, region);
    }

    RSCache_BufferP2_12(buffer, data1_count);
    for( int i = 0; i < data1_count; i++ )
    {
        const struct RSCache_WorldMapRegion* region = &entry->regions[data0_count + i];
        RSCache_BufferP1(buffer, region->kind);
        RSCache_BufferP1(buffer, region->min_plane);
        RSCache_BufferP1(buffer, region->planes);
        RSCache_BufferP2_12(buffer, region->src_region_x);
        RSCache_BufferP2_12(buffer, region->src_region_y);
        RSCache_BufferP1(buffer, region->src_chunk_x);
        RSCache_BufferP1(buffer, region->src_chunk_y);
        RSCache_BufferP2_12(buffer, region->dst_region_x);
        RSCache_BufferP2_12(buffer, region->dst_region_y);
        RSCache_BufferP1(buffer, region->dst_chunk_x);
        RSCache_BufferP1(buffer, region->dst_chunk_y);
        ids_put(buffer, region);
    }

    RSCache_BufferP2_12(buffer, entry->icon_count);
    for( int i = 0; i < entry->icon_count; i++ )
    {
        RSCache_BufferPsmart2or4null(buffer, entry->icons[i].element);
        RSCache_BufferP4_1234(buffer, entry->icons[i].coord);
        RSCache_BufferP1(buffer, entry->icons[i].hidden ? 1 : 0);
    }
}
