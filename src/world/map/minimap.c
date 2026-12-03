#include "world/map/minimap.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

static inline int
minimap_coord_idx(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    if( level < 0 )
        level = 0;
    if( level >= minimap->levels )
        level = minimap->levels - 1;
    return sx + sz * minimap->width + level * minimap->width * minimap->height;
}


struct Minimap*
minimap_new(
    int width,
    int height)
{
    struct Minimap* minimap = ToriMem_Alloc(ToriMem_Scene(), sizeof(struct Minimap));
    memset(minimap, 0, sizeof(struct Minimap));

    minimap->width = width;
    minimap->height = height;
    minimap->levels = MINIMAP_LEVELS;

    size_t const tile_bytes =
        (size_t)width * (size_t)height * MINIMAP_LEVELS * sizeof(struct MinimapTile);
    minimap->tiles = ToriMem_Alloc(ToriMem_Scene(), tile_bytes);
    memset(minimap->tiles, 0, tile_bytes);

    minimap->locs = ToriMem_Alloc(ToriMem_Scene(), 1024 * sizeof(struct MinimapLoc));
    minimap->locs_count = 0;
    minimap->locs_capacity = 1024;

    return minimap;
}

void
minimap_free(struct Minimap* minimap)
{
    if( !minimap )
        return;
    ToriMem_Free(ToriMem_Scene(), minimap->tiles);
    ToriMem_Free(ToriMem_Scene(), minimap->locs);
    ToriMem_Free(ToriMem_Scene(), minimap);
}

static void
ensure_loc_capacity(
    struct Minimap* minimap,
    int count)
{
    if( minimap->locs_count + count > minimap->locs_capacity )
    {
        minimap->locs_capacity *= 2;
        minimap->locs = ToriMem_Realloc(
            ToriMem_Scene(), minimap->locs, minimap->locs_capacity * sizeof(struct MinimapLoc));
    }
}

void
minimap_add_loc(
    struct Minimap* minimap,
    int sx,
    int sz,
    enum MinimapLocType type)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    ensure_loc_capacity(minimap, 1);
    assert(minimap->locs_count < minimap->locs_capacity);
    struct MinimapLoc* loc = &minimap->locs[minimap->locs_count++];
    loc->tile_sx = sx;
    loc->tile_sz = sz;
    loc->type = type;
}

void
minimap_add_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);

    struct MinimapTile* tile = &minimap->tiles[idx];
    tile->wall |= wall;
}

void
minimap_del_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);

    struct MinimapTile* tile = &minimap->tiles[idx];
    tile->wall &= ~(uint32_t)wall;
}

void
minimap_set_tile_color(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    uint32_t color_rgb,
    int is_foreground)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);

    struct MinimapTile* tile = &minimap->tiles[idx];
    if( is_foreground == MINIMAP_FOREGROUND )
        tile->foreground_rgb = color_rgb;
    else
        tile->background_rgb = color_rgb;
}

void
minimap_set_tile_shape(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    int shape,
    int rotation)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);

    struct MinimapTile* tile = &minimap->tiles[idx];
    tile->shape = shape;
    tile->rotation = rotation;
}

void
minimap_push_down_tiles(
    struct Minimap* minimap,
    int sx,
    int sz)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    struct MinimapTile tmp = minimap->tiles[minimap_coord_idx(minimap, sx, sz, 0)];
    for( int level = 0; level < minimap->levels - 1; level++ )
        minimap->tiles[minimap_coord_idx(minimap, sx, sz, level)] =
            minimap->tiles[minimap_coord_idx(minimap, sx, sz, level + 1)];
    minimap->tiles[minimap_coord_idx(minimap, sx, sz, minimap->levels - 1)] = tmp;

    /*
     * A deck that states no floor of its own keeps the underpass colour.
     *
     * Not every LinkBelow column carries its deck as terrain. Lumbridge's
     * bridges do — cache level 1 names a plank overlay flo, that colour lands
     * on level 0 above, and the shift is the whole story. Port Sarim's piers do
     * not: their level-1 flo is the 0xFF00FF "hole" (overlay 42, no texture, no
     * underlay), because the deck is loc geometry — the plank models — and the
     * gaps between the planks are meant to show the sea. The shift then moves an
     * EMPTY tile onto the paint level and the water underneath, the only colour
     * the column ever had, wraps out of sight: every pier bakes as a black hole
     * in the middle of the harbour.
     *
     * The reference does not lose it either. World.pushDown (World.ts:213) hangs
     * the displaced square off the new one as `linkedSquare`, and the renderer
     * draws that link's ground under the deck (World.ts:1533) — which is why the
     * sea is visible through the planks in 3D here too. Keeping the colour is
     * that same link, applied to the plane the map bakes from; the wall lines the
     * shift brought down (the pier railings) stay on top of it.
     */
    {
        struct MinimapTile* base = &minimap->tiles[minimap_coord_idx(minimap, sx, sz, 0)];
        if( base->foreground_rgb == 0 && base->background_rgb == 0 )
        {
            base->foreground_rgb = tmp.foreground_rgb;
            base->background_rgb = tmp.background_rgb;
            base->shape = tmp.shape;
            base->rotation = tmp.rotation;
        }
    }
}

int
minimap_tile_rgb(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    int is_foreground)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);
    struct MinimapTile* tile = &minimap->tiles[idx];
    return is_foreground == MINIMAP_FOREGROUND ? tile->foreground_rgb : tile->background_rgb;
}

int
minimap_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);
    struct MinimapTile* tile = &minimap->tiles[idx];
    return tile->wall;
}
int
minimap_tile_shape(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);
    struct MinimapTile* tile = &minimap->tiles[idx];
    return tile->shape;
}

int
minimap_tile_rotation(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    int idx = minimap_coord_idx(minimap, sx, sz, level);
    struct MinimapTile* tile = &minimap->tiles[idx];
    return tile->rotation;
}

enum MinimapLocType
minimap_loc_type(
    struct Minimap* minimap,
    int idx)
{
    assert(idx >= 0 && idx < minimap->locs_count);
    return minimap->locs[idx].type;
}
