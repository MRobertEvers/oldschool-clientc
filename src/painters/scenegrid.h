#ifndef PAINTERS_SCENEGRID_H
#define PAINTERS_SCENEGRID_H

/*
 * scenegrid: the painter's per-tile store.
 *
 * Two arrays, shaped like the reference client's Square (which it allocates
 * only where something stands -- 17,781 of the 43,264 positions of a LostCity
 * 289 scene):
 *
 *   cells     one GridCell per tile (width x height x levels), 6 bytes: what
 *             the paint walk reads on every visit -- the level bits and flags,
 *             the span gate, which terrain meshes the tile emits, and an index
 *             into contents.
 *   contents  one GridContent per tile that HOLDS something (a wall, decor, a
 *             ground object, a scenery chain), 18 bytes (36 with the wide
 *             index, PAINTER_INDEX_WIDE in painters.h). contents[0] is the
 *             empty record (every slot -1), shared read-only by every cell
 *             that holds nothing, so a reader never branches on "does this
 *             tile have content": it reads -1s.
 *
 * The tile's coordinates are its index (x + z*width + level*width*height);
 * nothing stores them. The terrain element a tile draws is the world's plane
 * (World.terrain_element, painter_bind_terrain), not a cell field: the world
 * module may not reach a painter type, and the plane is the one copy.
 *
 * Writers go through SceneGrid_ContentEnsure, which gives an empty cell a
 * record of its own. Records made after SceneGrid_MarkStatic (the per-frame
 * dynamic registrations: movers, a runtime-spawned loc) are handed back by
 * SceneGrid_ResetToStatic, and their cells read empty again. A pointer from
 * ContentEnsure is good until the next ContentEnsure (the array may move).
 */

#include "mem/torirs_mem.h"
#include "painters.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

struct GridCell
{
    /* The packed meta (layout below): visible / paintgrid / mesh level
     * and the flag bits, the bridge link among them. */
    uint16_t meta;
    /* Combined span flags of the tile's scenery chain (enum SpanFlag). */
    uint8_t spans;
    /* Which cache levels' terrain meshes the tile's ground pass emits. */
    uint8_t terrain_levels;
    /* Index into SceneGrid.contents; 0 = the shared empty record. */
    uint16_t content;
};

_Static_assert(
    sizeof(struct GridCell) == 6,
    "GridCell is the walk's 6-byte cell");

/*
 * GridCell.meta layout (uint16_t):
 *   bits 0-2:   visible_gte_level, 0-7
 *   bits 3-5:   paintgrid_level, 0-7
 *   bits 6-8:   mesh_level, 0-7
 *   bits 9-15:  PaintersTileFlags (PAINTERS_TILE_FLAG_*, the underpass level among them)
 * What each level means: struct PaintersTileView (painters.h).
 */
#define PAINTERS_TILE_META_VISIBLE_GTE_LEVEL_MASK 0x7u
#define PAINTERS_TILE_META_PAINTGRID_LEVEL_SHIFT 3
#define PAINTERS_TILE_META_PAINTGRID_LEVEL_MASK (0x7u << PAINTERS_TILE_META_PAINTGRID_LEVEL_SHIFT)
#define PAINTERS_TILE_META_MESH_LEVEL_SHIFT 6
#define PAINTERS_TILE_META_MESH_LEVEL_MASK (0x7u << PAINTERS_TILE_META_MESH_LEVEL_SHIFT)
#define PAINTERS_TILE_META_FLAGS_SHIFT 9

static inline uint8_t
painters_tile_get_visible_gte_level(const struct GridCell* t)
{
    return (uint8_t)(t->meta & PAINTERS_TILE_META_VISIBLE_GTE_LEVEL_MASK);
}

static inline void
painters_tile_set_visible_gte_level(
    struct GridCell* t,
    uint8_t v)
{
    t->meta = (uint16_t)((t->meta & ~PAINTERS_TILE_META_VISIBLE_GTE_LEVEL_MASK) | (v & 7u));
}

static inline uint8_t
painters_tile_get_paintgrid_level(const struct GridCell* t)
{
    return (uint8_t)((t->meta & PAINTERS_TILE_META_PAINTGRID_LEVEL_MASK) >>
                     PAINTERS_TILE_META_PAINTGRID_LEVEL_SHIFT);
}

static inline void
painters_tile_set_paintgrid_level(
    struct GridCell* t,
    uint8_t v)
{
    t->meta = (uint16_t)((t->meta & ~PAINTERS_TILE_META_PAINTGRID_LEVEL_MASK) |
                         ((uint16_t)(v & 7u) << PAINTERS_TILE_META_PAINTGRID_LEVEL_SHIFT));
}

static inline uint8_t
painters_tile_get_mesh_level(const struct GridCell* t)
{
    return (uint8_t)((t->meta & PAINTERS_TILE_META_MESH_LEVEL_MASK) >>
                     PAINTERS_TILE_META_MESH_LEVEL_SHIFT);
}

static inline void
painters_tile_set_mesh_level(
    struct GridCell* t,
    uint8_t v)
{
    t->meta = (uint16_t)((t->meta & ~PAINTERS_TILE_META_MESH_LEVEL_MASK) |
                         ((uint16_t)(v & 7u) << PAINTERS_TILE_META_MESH_LEVEL_SHIFT));
}

static inline uint16_t
painters_tile_get_flags(const struct GridCell* t)
{
    return (uint16_t)(t->meta >> PAINTERS_TILE_META_FLAGS_SHIFT);
}

static inline void
painters_tile_set_flags(
    struct GridCell* t,
    uint16_t f)
{
    t->meta = (uint16_t)((t->meta & ((1u << PAINTERS_TILE_META_FLAGS_SHIFT) - 1u)) |
                         (f << PAINTERS_TILE_META_FLAGS_SHIFT));
}

static inline void
painters_tile_or_flags(
    struct GridCell* t,
    uint16_t f)
{
    painters_tile_set_flags(t, (uint16_t)(painters_tile_get_flags(t) | f));
}

struct GridContent
{
    /* Painter element indices (painter->elements), -1 = none. */
    PainterIndex wall_a;
    PainterIndex wall_b;
    PainterIndex wall_decor_a;
    PainterIndex wall_decor_b;
    PainterIndex ground_decor;
    PainterIndex ground_object_bottom;
    PainterIndex ground_object_middle;
    PainterIndex ground_object_top;
    /* Scenery pool index of the chain's head, -1 = none. */
    PainterIndex scenery_head;
};

_Static_assert(
    sizeof(struct GridContent) == 9 * sizeof(PainterIndex),
    "GridContent is nine indices: 18 bytes narrow, 36 wide");

/* GridCell.content is a uint16 and 0 is the shared empty record, so a grid
 * holds at most this many records, the empty one included. A 4x4-square editor
 * window around Lumbridge makes 42,504; an 8x8 one would need about four times
 * that and is refused past this (the editor opens at most 4x4). The painter
 * checks SceneGrid_ContentRoom before an add and refuses the element when it
 * is full: the cast in ContentEnsure would otherwise wrap to another tile's
 * record in a release build. */
#define SCENEGRID_CONTENT_MAX 0xFFFF

struct SceneGrid
{
    int width;
    int height;
    int levels;
    int tile_count;
    /* ceil(2^32 / width) and ceil(2^32 / height): an index's x, z and level
     * by multiply and shift (SceneGrid_TileXZ). Exact for every index of a
     * grid up to 512 x 512 x 8 (n < 2^32 / d holds by far). */
    uint32_t width_recip;
    uint32_t height_recip;

    struct GridCell* cells;

    struct GridContent* contents;
    int content_count;
    int content_capacity;
    /* content_count at SceneGrid_MarkStatic: every record below it is the
     * static build's. */
    int static_content_count;
    /* The cell each record at or above static_content_count was made for,
     * indexed from static_content_count, so the reset can empty them. */
    int32_t* dynamic_owner;
    int dynamic_owner_capacity;
};

static inline void
SceneGrid_ContentClear(struct GridContent* content)
{
    content->wall_a = -1;
    content->wall_b = -1;
    content->wall_decor_a = -1;
    content->wall_decor_b = -1;
    content->ground_decor = -1;
    content->ground_object_bottom = -1;
    content->ground_object_middle = -1;
    content->ground_object_top = -1;
    content->scenery_head = -1;
}

static inline void
SceneGrid_Init(
    struct SceneGrid* grid,
    int width,
    int height,
    int levels)
{
    assert(grid);
    /* The reciprocals below need a divisor of at least 2. */
    assert(width >= 2);
    assert(height >= 2);
    assert(levels > 0);
    memset(grid, 0, sizeof(*grid));
    grid->width = width;
    grid->height = height;
    grid->levels = levels;
    grid->tile_count = width * height * levels;
    grid->width_recip = (uint32_t)((((uint64_t)1 << 32) + (uint64_t)width - 1u) / (uint64_t)width);
    grid->height_recip =
        (uint32_t)((((uint64_t)1 << 32) + (uint64_t)height - 1u) / (uint64_t)height);
    /* The reciprocal division's exactness bound, for the largest index. */
    assert((uint64_t)grid->tile_count * (uint64_t)width < ((uint64_t)1 << 32));
    grid->cells =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)grid->tile_count, sizeof(struct GridCell));
    assert(grid->cells);
    grid->content_capacity = 256;
    grid->contents =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)grid->content_capacity * sizeof(struct GridContent));
    assert(grid->contents);
    SceneGrid_ContentClear(&grid->contents[0]);
    grid->content_count = 1;
    grid->static_content_count = 1;
}

static inline void
SceneGrid_Free(struct SceneGrid* grid)
{
    if( !grid )
        return;
    ToriMem_Free(ToriMem_Scene(), grid->cells);
    ToriMem_Free(ToriMem_Scene(), grid->contents);
    ToriMem_Free(ToriMem_Scene(), grid->dynamic_owner);
    memset(grid, 0, sizeof(*grid));
}

static inline int
SceneGrid_Index(
    struct SceneGrid const* grid,
    int x,
    int z,
    int level)
{
    assert(x >= 0 && x < grid->width);
    assert(z >= 0 && z < grid->height);
    assert(level >= 0 && level < grid->levels);
    return x + z * grid->width + level * grid->width * grid->height;
}

/* The tile's x, z and level, from its index: two multiplies, no divide --
 * the paint walk asks this once per tile it pops. */
static inline void
SceneGrid_TileXZ(
    struct SceneGrid const* grid,
    int idx,
    int* out_x,
    int* out_z,
    int* out_level)
{
    uint32_t const row = (uint32_t)(((uint64_t)(uint32_t)idx * grid->width_recip) >> 32);
    uint32_t const level = (uint32_t)(((uint64_t)row * grid->height_recip) >> 32);

    *out_x = idx - (int)row * grid->width;
    *out_z = (int)row - (int)level * grid->height;
    *out_level = (int)level;
}

static inline struct GridCell*
SceneGrid_Cell(
    struct SceneGrid* grid,
    int idx)
{
    assert(idx >= 0 && idx < grid->tile_count);
    return &grid->cells[idx];
}

/* What the tile holds; the shared empty record when it holds nothing. */
static inline struct GridContent const*
SceneGrid_Content(
    struct SceneGrid const* grid,
    int idx)
{
    assert(idx >= 0 && idx < grid->tile_count);
    return &grid->contents[grid->cells[idx].content];
}

/* The tile's own record to write, made when it has none. */
static inline struct GridContent*
SceneGrid_ContentEnsure(
    struct SceneGrid* grid,
    int idx)
{
    struct GridCell* cell = SceneGrid_Cell(grid, idx);
    int at;

    if( cell->content != 0 )
        return &grid->contents[cell->content];

    /* A uint16 index, 0 taken by the empty record: the caller asked
     * SceneGrid_ContentRoom first. */
    assert(grid->content_count < SCENEGRID_CONTENT_MAX);
    if( grid->content_count == grid->content_capacity )
    {
        /* A quarter more: the build adds records one tile at a time and the
         * slack of a doubling would be most of what the cells saved. */
        grid->content_capacity += grid->content_capacity / 4 + 256;
        if( grid->content_capacity > SCENEGRID_CONTENT_MAX )
            grid->content_capacity = SCENEGRID_CONTENT_MAX;
        grid->contents = ToriMem_Realloc(
            ToriMem_Scene(),
            grid->contents,
            (size_t)grid->content_capacity * sizeof(struct GridContent));
        assert(grid->contents);
    }
    at = grid->content_count++;
    if( at >= grid->static_content_count )
    {
        int const dynamic = at - grid->static_content_count;
        if( dynamic >= grid->dynamic_owner_capacity )
        {
            grid->dynamic_owner_capacity =
                grid->dynamic_owner_capacity ? grid->dynamic_owner_capacity * 2 : 64;
            grid->dynamic_owner = ToriMem_Realloc(
                ToriMem_Scene(),
                grid->dynamic_owner,
                (size_t)grid->dynamic_owner_capacity * sizeof(int32_t));
            assert(grid->dynamic_owner);
        }
        grid->dynamic_owner[dynamic] = idx;
    }
    SceneGrid_ContentClear(&grid->contents[at]);
    cell->content = (uint16_t)at;
    return &grid->contents[at];
}

/* Records a ContentEnsure on `count` tiles that hold nothing would make
 * still fit under `limit` (at most SCENEGRID_CONTENT_MAX). */
static inline int
SceneGrid_ContentRoom(
    struct SceneGrid const* grid,
    int count,
    int limit)
{
    assert(count >= 0);
    assert(limit <= SCENEGRID_CONTENT_MAX);
    return grid->content_count + count <= limit;
}

/* Every record made so far is the static scene's. */
static inline void
SceneGrid_MarkStatic(struct SceneGrid* grid)
{
    int fit;

    assert(grid);
    grid->static_content_count = grid->content_count;
    /* The build's records are the static set now: no cell of theirs is
     * handed back, so the owners noted for them are dropped (the list
     * regrows from nothing for a frame's dynamics). */
    ToriMem_Free(ToriMem_Scene(), grid->dynamic_owner);
    grid->dynamic_owner = NULL;
    grid->dynamic_owner_capacity = 0;
    /* The static set is done: keep what it uses and a frame's worth of
     * dynamic registrations (a mover on a tile that holds nothing). */
    fit = grid->content_count + 256;
    if( fit > SCENEGRID_CONTENT_MAX )
        fit = SCENEGRID_CONTENT_MAX;
    if( fit < grid->content_capacity )
    {
        grid->contents = ToriMem_Realloc(
            ToriMem_Scene(), grid->contents, (size_t)fit * sizeof(struct GridContent));
        assert(grid->contents);
        grid->content_capacity = fit;
    }
}

/* Hand back the records made since SceneGrid_MarkStatic: their cells read
 * empty again. The caller has already unlinked what it put in them (every
 * field is -1 by now). */
static inline void
SceneGrid_ResetToStatic(struct SceneGrid* grid)
{
    assert(grid);
    for( int at = grid->static_content_count; at < grid->content_count; at++ )
    {
        int32_t const owner = grid->dynamic_owner[at - grid->static_content_count];
        struct GridContent const* content = &grid->contents[at];

        assert(grid->cells[owner].content == at);
        assert(content->wall_a == -1);
        assert(content->wall_b == -1);
        assert(content->wall_decor_a == -1);
        assert(content->wall_decor_b == -1);
        assert(content->ground_decor == -1);
        assert(content->ground_object_bottom == -1);
        assert(content->ground_object_middle == -1);
        assert(content->ground_object_top == -1);
        assert(content->scenery_head == -1);
        (void)content;
        grid->cells[owner].content = 0;
    }
    grid->content_count = grid->static_content_count;
}

#endif
