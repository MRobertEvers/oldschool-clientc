#include "overlaymap.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
overlaymap_tile_init(struct OverlaymapTile* tile)
{
    assert(tile);
    tile->active = false;
    tile->minimap_rgb_color = -1;
    tile->rgb_color = -1;
    tile->secondary_rgb_color = -1;
    tile->texture_id = -1;
    tile->texture_avg_hsl16 = -1;
}

static inline int
overlaymap_coord_idx(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level)
{
    assert(x >= 0);
    assert(x < overlaymap->width);
    assert(z >= 0);
    assert(z < overlaymap->height);
    assert(level >= 0);
    assert(level < overlaymap->levels);
    return x + z * overlaymap->width + level * overlaymap->width * overlaymap->height;
}

struct Overlaymap*
overlaymap_new(
    int width,
    int height,
    int levels)
{
    struct Overlaymap* overlaymap = ToriMem_Alloc(ToriMem_Scene(), sizeof(struct Overlaymap));
    assert(overlaymap);
    memset(overlaymap, 0, sizeof(struct Overlaymap));
    overlaymap->ids = ToriMem_Calloc(ToriMem_Scene(), (size_t)(width * height * levels), sizeof(uint16_t));
    assert(overlaymap->ids);
    overlaymap->width = width;
    overlaymap->height = height;
    overlaymap->levels = levels;
    return overlaymap;
}

void
overlaymap_free(struct Overlaymap* overlaymap)
{
    if( !overlaymap )
        return;
    ToriMem_Free(ToriMem_Scene(), overlaymap->ids);
    ToriMem_Free(ToriMem_Scene(), overlaymap->kept);
    ToriMem_Free(ToriMem_Scene(), overlaymap);
}

void
overlaymap_set_overlay(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level,
    int overlay_id)
{
    assert(overlaymap);
    assert(overlay_id >= 0);
    assert(overlay_id < 0xFFFF);
    overlaymap->ids[overlaymap_coord_idx(overlaymap, x, z, level)] = (uint16_t)(overlay_id + 1);
}

void
overlaymap_clear(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level)
{
    assert(overlaymap);
    overlaymap->ids[overlaymap_coord_idx(overlaymap, x, z, level)] = 0;
}

int
overlaymap_overlay(
    struct Overlaymap* overlaymap,
    int x,
    int z,
    int level)
{
    assert(overlaymap);
    return (int)overlaymap->ids[overlaymap_coord_idx(overlaymap, x, z, level)] - 1;
}

void
overlaymap_keep(
    struct Overlaymap* overlaymap,
    int overlay_id,
    struct OverlaymapTile const* tile)
{
    assert(overlaymap);
    assert(overlay_id >= 0);
    assert(tile);
    assert(tile->active);
    if( overlay_id >= overlaymap->kept_count )
    {
        int const count = overlay_id + 32;

        overlaymap->kept = ToriMem_Realloc(
            ToriMem_Scene(), overlaymap->kept, (size_t)count * sizeof(*overlaymap->kept));
        assert(overlaymap->kept);
        memset(
            overlaymap->kept + overlaymap->kept_count,
            0,
            (size_t)(count - overlaymap->kept_count) * sizeof(*overlaymap->kept));
        overlaymap->kept_count = count;
    }
    overlaymap->kept[overlay_id] = *tile;
}

struct OverlaymapTile const*
overlaymap_kept(
    struct Overlaymap const* overlaymap,
    int overlay_id)
{
    assert(overlaymap);
    return overlay_id < overlaymap->kept_count && overlaymap->kept[overlay_id].active
               ? &overlaymap->kept[overlay_id]
               : NULL;
}
