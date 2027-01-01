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

static inline struct MinimapCell*
minimap_cell(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);
    return &minimap->cells[minimap_coord_idx(minimap, sx, sz, level)];
}

/* Every write to a cell names its column here: whatever level it touched, the
 * baked level's 4x4 at (sx, sz) may show it (own level or VisBelow above). */
static void
minimap_note_dirty(
    struct Minimap* minimap,
    int sx,
    int sz)
{
    if( minimap->dirty_overflow )
        return;
    for( int i = 0; i < minimap->dirty_count; i++ )
        if( minimap->dirty_x[i] == sx && minimap->dirty_z[i] == sz )
            return;
    if( minimap->dirty_count == MINIMAP_DIRTY_MAX )
    {
        minimap->dirty_overflow = 1;
        return;
    }
    minimap->dirty_x[minimap->dirty_count] = (int16_t)sx;
    minimap->dirty_z[minimap->dirty_count] = (int16_t)sz;
    minimap->dirty_count++;
}

/* Starting palette: the ground colours of one dense scene fit without a
 * regrow more often than not. */
#define MINIMAP_PALETTE_INITIAL 1024

static inline uint32_t
minimap_palette_hash(uint32_t rgb)
{
    return (rgb * 2654435761u) >> 7;
}

static void
minimap_palette_rehash(
    struct Minimap* minimap,
    int slot_count)
{
    uint16_t* slots = ToriMem_Calloc(ToriMem_Scene(), (size_t)slot_count, sizeof(uint16_t));
    assert(slots);
    for( int i = 1; i < minimap->colour_count; i++ )
    {
        uint32_t at = minimap_palette_hash(minimap->colours[i]) & (uint32_t)(slot_count - 1);
        while( slots[at] != 0 )
            at = (at + 1u) & (uint32_t)(slot_count - 1);
        slots[at] = (uint16_t)i;
    }
    ToriMem_Free(ToriMem_Scene(), minimap->palette_slots);
    minimap->palette_slots = slots;
    minimap->palette_slot_count = slot_count;
}

/* The palette index of `rgb`, added when new. 0 is "no colour". */
static uint16_t
minimap_palette_index(
    struct Minimap* minimap,
    uint32_t rgb)
{
    uint32_t mask;
    uint32_t at;

    if( rgb == 0u )
        return 0;
    mask = (uint32_t)(minimap->palette_slot_count - 1);
    at = minimap_palette_hash(rgb) & mask;
    while( minimap->palette_slots[at] != 0 )
    {
        uint16_t const index = minimap->palette_slots[at];
        if( minimap->colours[index] == rgb )
            return index;
        at = (at + 1u) & mask;
    }

    /* A uint16 index: 0 is "none", the rest are colours. */
    assert(minimap->colour_count < 0xFFFF);
    if( minimap->colour_count == minimap->colour_capacity )
    {
        minimap->colour_capacity *= 2;
        minimap->colours = ToriMem_Realloc(
            ToriMem_Scene(), minimap->colours, (size_t)minimap->colour_capacity * sizeof(uint32_t));
        assert(minimap->colours);
    }
    minimap->colours[minimap->colour_count] = rgb;
    minimap->palette_slots[at] = (uint16_t)minimap->colour_count;
    minimap->colour_count++;
    /* Load factor at most one half. */
    if( minimap->colour_count * 2 > minimap->palette_slot_count )
        minimap_palette_rehash(minimap, minimap->palette_slot_count * 2);
    return (uint16_t)(minimap->colour_count - 1);
}

struct Minimap*
minimap_new(
    int width,
    int height)
{
    struct Minimap* minimap = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(struct Minimap));
    assert(minimap);

    minimap->width = width;
    minimap->height = height;
    minimap->levels = MINIMAP_LEVELS;

    minimap->cells = ToriMem_Calloc(
        ToriMem_Scene(),
        (size_t)width * (size_t)height * MINIMAP_LEVELS,
        sizeof(struct MinimapCell));
    assert(minimap->cells);

    minimap->colours =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)MINIMAP_PALETTE_INITIAL * sizeof(uint32_t));
    assert(minimap->colours);
    minimap->colours[0] = 0u;
    minimap->colour_count = 1;
    minimap->colour_capacity = MINIMAP_PALETTE_INITIAL;
    minimap_palette_rehash(minimap, MINIMAP_PALETTE_INITIAL * 2);

    return minimap;
}

void
minimap_free(struct Minimap* minimap)
{
    if( !minimap )
        return;
    ToriMem_Free(ToriMem_Scene(), minimap->cells);
    ToriMem_Free(ToriMem_Scene(), minimap->colours);
    ToriMem_Free(ToriMem_Scene(), minimap->palette_slots);
    ToriMem_Free(ToriMem_Scene(), minimap);
}

void
minimap_palette_restore(
    struct Minimap* minimap,
    uint32_t const* colours,
    int colour_count)
{
    int slots = MINIMAP_PALETTE_INITIAL * 2;

    assert(minimap);
    assert(colours);
    assert(colour_count >= 1);
    assert(colour_count <= 0xFFFF);
    assert(colours[0] == 0u);
    if( colour_count > minimap->colour_capacity )
    {
        minimap->colours =
            ToriMem_Realloc(ToriMem_Scene(), minimap->colours, (size_t)colour_count * sizeof(uint32_t));
        assert(minimap->colours);
        minimap->colour_capacity = colour_count;
    }
    memcpy(minimap->colours, colours, (size_t)colour_count * sizeof(uint32_t));
    minimap->colour_count = colour_count;
    while( colour_count * 2 > slots )
        slots *= 2;
    minimap_palette_rehash(minimap, slots);
    /* The cells that come with it are all new. */
    minimap->dirty_overflow = 1;
}

void
minimap_palette_change_levels(
    struct Minimap* minimap,
    uint8_t const levels[256])
{
    assert(minimap);
    assert(levels);
    assert(levels[0] == 0);
    for( int i = 1; i < minimap->colour_count; i++ )
    {
        uint32_t const rgb = minimap->colours[i];

        minimap->colours[i] = (rgb & 0xFF000000u) | ((uint32_t)levels[(rgb >> 16) & 0xFFu] << 16) |
                              ((uint32_t)levels[(rgb >> 8) & 0xFFu] << 8) | levels[rgb & 0xFFu];
    }
    minimap_palette_rehash(minimap, minimap->palette_slot_count);
}

void
minimap_add_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall)
{
    assert((uint32_t)wall <= MINIMAP_CELL_WALL_MASK);
    minimap_cell(minimap, sx, sz, level)->bits |= (uint32_t)wall;
    minimap_note_dirty(minimap, sx, sz);
}

void
minimap_del_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall)
{
    assert((uint32_t)wall <= MINIMAP_CELL_WALL_MASK);
    minimap_cell(minimap, sx, sz, level)->bits &= ~(uint32_t)wall;
    minimap_note_dirty(minimap, sx, sz);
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
    struct MinimapCell* cell = minimap_cell(minimap, sx, sz, level);
    uint16_t const index = minimap_palette_index(minimap, color_rgb);

    if( is_foreground == MINIMAP_FOREGROUND )
        cell->foreground = index;
    else
        cell->background = index;
    minimap_note_dirty(minimap, sx, sz);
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
    struct MinimapCell* cell = minimap_cell(minimap, sx, sz, level);

    assert(shape >= 0 && shape < 16);
    assert(rotation >= 0 && rotation < 4);
    cell->bits = (cell->bits & MINIMAP_CELL_WALL_MASK) |
                 ((uint32_t)shape << MINIMAP_CELL_SHAPE_SHIFT) |
                 ((uint32_t)rotation << MINIMAP_CELL_ROTATION_SHIFT);
    minimap_note_dirty(minimap, sx, sz);
}

void
minimap_push_down_tiles(
    struct Minimap* minimap,
    int sx,
    int sz)
{
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);

    struct MinimapCell tmp = minimap->cells[minimap_coord_idx(minimap, sx, sz, 0)];
    minimap_note_dirty(minimap, sx, sz);
    for( int level = 0; level < minimap->levels - 1; level++ )
        minimap->cells[minimap_coord_idx(minimap, sx, sz, level)] =
            minimap->cells[minimap_coord_idx(minimap, sx, sz, level + 1)];
    minimap->cells[minimap_coord_idx(minimap, sx, sz, minimap->levels - 1)] = tmp;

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
        struct MinimapCell* base = &minimap->cells[minimap_coord_idx(minimap, sx, sz, 0)];
        if( base->foreground == 0 && base->background == 0 )
        {
            base->foreground = tmp.foreground;
            base->background = tmp.background;
            base->bits = (base->bits & MINIMAP_CELL_WALL_MASK) |
                         (tmp.bits & ~MINIMAP_CELL_WALL_MASK);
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
    struct MinimapCell const* cell = minimap_cell(minimap, sx, sz, level);
    return (int)minimap->colours[is_foreground == MINIMAP_FOREGROUND ? cell->foreground : cell->background];
}

int
minimap_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    return (int)(minimap_cell(minimap, sx, sz, level)->bits & MINIMAP_CELL_WALL_MASK);
}

int
minimap_tile_shape(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    return (int)((minimap_cell(minimap, sx, sz, level)->bits & MINIMAP_CELL_SHAPE_MASK) >>
                 MINIMAP_CELL_SHAPE_SHIFT);
}

int
minimap_tile_rotation(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level)
{
    return (int)((minimap_cell(minimap, sx, sz, level)->bits & MINIMAP_CELL_ROTATION_MASK) >>
                 MINIMAP_CELL_ROTATION_SHIFT);
}
