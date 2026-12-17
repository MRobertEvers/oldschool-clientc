/*
 * The collision layers' rasters and the tile inspector.
 * editor_collision_view.h has the contract.
 */

#include "editor/editor_collision_view.h"

#include "editor/editor_view_state.h"
#include "world/map/collision_map.h"

#include <rscache.h>

#include <assert.h>
#include <stdio.h>
#include <string.h>

uint32_t
EditorColl_Cell(
    int coll_flags,
    int settings)
{
    uint32_t cell = 0;
    int const walk_walls = COLL_FLAG_WALL_NORTH_WEST | COLL_FLAG_WALL_NORTH | COLL_FLAG_WALL_NORTH_EAST
                           | COLL_FLAG_WALL_EAST | COLL_FLAG_WALL_SOUTH_EAST | COLL_FLAG_WALL_SOUTH
                           | COLL_FLAG_WALL_SOUTH_WEST | COLL_FLAG_WALL_WEST;
    int const proj_walls = COLL_FLAG_WALL_NORTH_WEST_PROJ | COLL_FLAG_WALL_NORTH_PROJ
                           | COLL_FLAG_WALL_NORTH_EAST_PROJ | COLL_FLAG_WALL_EAST_PROJ
                           | COLL_FLAG_WALL_SOUTH_EAST_PROJ | COLL_FLAG_WALL_SOUTH_PROJ
                           | COLL_FLAG_WALL_SOUTH_WEST_PROJ | COLL_FLAG_WALL_WEST_PROJ;
    int const tile_settings = RSCACHE_FLOFLAG_BLOCK | RSCACHE_FLOFLAG_LINK_BELOW | RSCACHE_FLOFLAG_REMOVE_ROOF
                              | RSCACHE_FLOFLAG_VIS_BELOW;

    _Static_assert(
        (COLL_FLAG_WALL_NORTH_WEST_PROJ >> 9) == COLL_FLAG_WALL_NORTH_WEST
            && (COLL_FLAG_WALL_WEST_PROJ >> 9) == COLL_FLAG_WALL_WEST,
        "the projectile walls are the walk walls shifted up 9: one edge table draws both");

    cell |= (uint32_t)(coll_flags & walk_walls);
    if( coll_flags & COLL_FLAG_LOC )
        cell |= EDITOR_COLL_CELL_WALK_LOC;
    if( coll_flags & COLL_FLAG_FLOOR_BLOCKED )
        cell |= EDITOR_COLL_CELL_WALK_FLOOR;
    cell |= (uint32_t)((coll_flags & proj_walls) >> 9) << EDITOR_COLL_CELL_PROJ_WALLS_SHIFT;
    if( coll_flags & COLL_FLAG_LOC_PROJ_BLOCKER )
        cell |= EDITOR_COLL_CELL_PROJ_LOC;
    /* Block view: what rsmod's rayCastLine tests on a tile a sightline
     * enters, per direction. */
    if( coll_flags & COLL_FLAG_SIGHT_BLOCKED_NORTH )
        cell |= EDITOR_COLL_CELL_SIGHT_N;
    if( coll_flags & COLL_FLAG_SIGHT_BLOCKED_EAST )
        cell |= EDITOR_COLL_CELL_SIGHT_E;
    if( coll_flags & COLL_FLAG_SIGHT_BLOCKED_SOUTH )
        cell |= EDITOR_COLL_CELL_SIGHT_S;
    if( coll_flags & COLL_FLAG_SIGHT_BLOCKED_WEST )
        cell |= EDITOR_COLL_CELL_SIGHT_W;
    cell |= (uint32_t)(settings & tile_settings) << EDITOR_COLL_CELL_SETTINGS_SHIFT;
    return cell;
}

int
EditorColl_CellIn(
    uint32_t cell,
    enum EditorCollLayer layer)
{
    switch( layer )
    {
    case EDITOR_COLL_LAYER_WALK_WALLS:
        return (cell & EDITOR_COLL_CELL_WALK_WALLS) != 0;
    case EDITOR_COLL_LAYER_WALK_LOCS:
        return (cell & EDITOR_COLL_CELL_WALK_LOC) != 0;
    case EDITOR_COLL_LAYER_WALK_FLOOR:
        return (cell & EDITOR_COLL_CELL_WALK_FLOOR) != 0;
    case EDITOR_COLL_LAYER_PROJ_WALLS:
        return (cell & EDITOR_COLL_CELL_PROJ_WALLS) != 0;
    case EDITOR_COLL_LAYER_PROJ_LOCS:
        return (cell & EDITOR_COLL_CELL_PROJ_LOC) != 0;
    case EDITOR_COLL_LAYER_SIGHT:
        return (cell & EDITOR_COLL_CELL_SIGHT) != 0;
    case EDITOR_COLL_LAYER_TILE_FLAGS:
        return (cell & EDITOR_COLL_CELL_SETTINGS) != 0;
    case EDITOR_COLL_LAYER_COUNT:
        break;
    }
    assert(0 && "not a collision layer");
    return 0;
}

uint32_t
EditorColl_LayerBit(enum EditorCollLayer layer)
{
    static const uint32_t k_bits[EDITOR_COLL_LAYER_COUNT] = {
        EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS, EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS,
        EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR, EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS,
        EDITOR_VIEW_STATE_LAYER_COLL_PROJ_LOCS,  EDITOR_VIEW_STATE_LAYER_COLL_SIGHT,
        EDITOR_VIEW_STATE_LAYER_COLL_TILE_FLAGS,
    };
    assert(layer >= 0 && layer < EDITOR_COLL_LAYER_COUNT);
    return k_bits[layer];
}

const char*
EditorColl_LayerName(enum EditorCollLayer layer)
{
    static const char* const k_names[EDITOR_COLL_LAYER_COUNT] = {
        "Walk: walls", "Walk: locs", "Walk: floor", "Projectile: walls", "Projectile: locs", "View (sight)",
        "Tile flags",
    };
    assert(layer >= 0 && layer < EDITOR_COLL_LAYER_COUNT);
    return k_names[layer];
}

const char*
EditorColl_LayerAbout(enum EditorCollLayer layer)
{
    static const char* const k_about[EDITOR_COLL_LAYER_COUNT] = {
        "WALL_NW..WALL_W: a stroke on the blocked edge",
        "LOC: solid locs",
        "FLOOR: Block setting, blocking floor decor",
        "WALL_*_PROJ: a stroke on the edge",
        "LOC_PROJ_BLOCKER",
        "SIGHT_BLOCKED_*: same source as projectile",
        "B block, L link below, R no roof, V vis below",
    };
    assert(layer >= 0 && layer < EDITOR_COLL_LAYER_COUNT);
    return k_about[layer];
}

uint32_t
EditorColl_LayerColor(enum EditorCollLayer layer)
{
    /* Walk vermillion (walls a lighter line, locs a fill), floor yellow,
     * projectile blue, sight reddish purple, settings bluish green: the
     * Okabe-Ito hues, softened so a fill at a
     * quarter opacity tints the ground rather than hiding it, and apart for
     * the common colour-blindnesses. The World view's fills and lines, the
     * minimap and the legend all read this table. */
    static const uint32_t k_colors[EDITOR_COLL_LAYER_COUNT] = {
        0xF07048, 0xD8603C, 0xE8D24C, 0x4C9AF0, 0x3A84E0, 0xC87CB0, 0x40B090,
    };
    assert(layer >= 0 && layer < EDITOR_COLL_LAYER_COUNT);
    return k_colors[layer];
}

void
EditorCollRaster_Build(
    struct EditorCollRaster* raster,
    int map_x,
    int map_z,
    int level,
    EditorCollTileFn tile_fn,
    void* user)
{
    assert(raster);
    assert(tile_fn);
    assert(level >= 0 && level < COLLISION_LEVELS);

    memset(raster->counts, 0, sizeof(raster->counts));
    raster->map_x = map_x;
    raster->map_z = map_z;
    raster->level = level;
    raster->source = EDITOR_COLL_SOURCE_EDITOR;
    raster->loaded = 0;
    for( int x = 0; x < EDITOR_COLL_SQUARE; x++ )
    {
        for( int z = 0; z < EDITOR_COLL_SQUARE; z++ )
        {
            int flags = 0;
            int settings = 0;
            uint32_t cell = 0;
            if( tile_fn(user, map_x * EDITOR_COLL_SQUARE + x, map_z * EDITOR_COLL_SQUARE + z, level, &flags,
                    &settings) )
            {
                raster->loaded++;
                cell = EditorColl_Cell(flags, settings);
                for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
                    raster->counts[l] += EditorColl_CellIn(cell, (enum EditorCollLayer)l);
            }
            raster->cells[x * EDITOR_COLL_SQUARE + z] = cell;
        }
    }
    raster->valid = 1;
    raster->dirty = 0;
}

void
EditorCollCache_Init(struct EditorCollCache* cache)
{
    assert(cache);
    memset(cache, 0, sizeof(*cache));
}

const struct EditorCollRaster*
EditorCollCache_Get(
    struct EditorCollCache* cache,
    int map_x,
    int map_z,
    int level,
    EditorCollTileFn tile_fn,
    void* user)
{
    struct EditorCollRaster* raster = NULL;

    assert(cache);
    for( int i = 0; i < cache->count; i++ )
    {
        struct EditorCollRaster* r = &cache->rasters[i];
        if( r->map_x == map_x && r->map_z == map_z && r->level == level )
        {
            raster = r;
            break;
        }
    }
    if( !raster )
    {
        if( cache->count < EDITOR_COLL_CACHE_MAX )
            raster = &cache->rasters[cache->count++];
        else
        {
            /* Full: the window moved on. Drop the first and keep the rest in
             * order, so the oldest goes next time too. */
            memmove(&cache->rasters[0], &cache->rasters[1], sizeof(cache->rasters[0]) * (EDITOR_COLL_CACHE_MAX - 1));
            raster = &cache->rasters[EDITOR_COLL_CACHE_MAX - 1];
        }
        raster->valid = 0;
    }
    if( !raster->valid || raster->dirty )
    {
        EditorCollRaster_Build(raster, map_x, map_z, level, tile_fn, user);
        cache->builds++;
    }
    return raster;
}

void
EditorCollCache_MarkSquare(
    struct EditorCollCache* cache,
    int map_x,
    int map_z)
{
    assert(cache);
    for( int i = 0; i < cache->count; i++ )
    {
        struct EditorCollRaster* r = &cache->rasters[i];
        int const dx = r->map_x - map_x;
        int const dz = r->map_z - map_z;
        if( dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1 )
            r->dirty = 1;
    }
}

void
EditorCollCache_MarkAll(struct EditorCollCache* cache)
{
    assert(cache);
    for( int i = 0; i < cache->count; i++ )
        cache->rasters[i].dirty = 1;
}

struct EditorCollCache*
EditorCollCache_Process(void)
{
    /* One World per process, so one cache: 64 rasters of 16 KiB, made once. */
    static struct EditorCollCache s_cache;
    return &s_cache;
}

/* ---- the inspector ------------------------------------------------------- */

enum
{
    /** The scratch map the inspector stamps one loc at a time into: the
     *  asked tile at its centre, room for EDITOR_COLL_INSPECT_REACH and a
     *  wall's neighbour on every side. */
    INSPECT_SCRATCH = 2 * EDITOR_COLL_INSPECT_REACH + 4,
    INSPECT_CENTRE = INSPECT_SCRATCH / 2,
};

/** world_collision.u.c world_collision_apply_loc_into's shape rules, on the
 *  scratch map at (sx, sz). Kept in step with it by hand: the inspector must
 *  explain what that function stamps. */
static void
inspect_stamp(
    struct CollisionMap* cm,
    const struct EditorCollLocIn* loc,
    int sx,
    int sz)
{
    enum CollisionLocAngle const angle = (enum CollisionLocAngle)(loc->rotation & 0x3);
    int const blockrange = loc->blockrange ? 1 : 0;

    switch( loc->shape )
    {
    case RSCACHE_LOC_SHAPE_FLOOR_DECORATION:
        if( loc->blockwalk == 1 && loc->active )
            collision_map_add_floor(cm, sx, sz);
        break;
    case RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE:
    case RSCACHE_LOC_SHAPE_WALL_TRI_CORNER:
    case RSCACHE_LOC_SHAPE_WALL_TWO_SIDES:
    case RSCACHE_LOC_SHAPE_WALL_RECT_CORNER:
        if( loc->blockwalk != 0 )
            collision_map_add_wall(cm, sx, sz, loc->shape, angle, blockrange);
        break;
    case RSCACHE_LOC_SHAPE_WALL_DIAGONAL:
    case RSCACHE_LOC_SHAPE_SCENERY:
    case RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OUTER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_INNER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_INNER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_OUTER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_FLAT:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_OUTER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_INNER_CORNER:
    case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_HARD_OUTER_CORNER:
        if( loc->blockwalk != 0 )
            collision_map_add_loc(cm, sx, sz, loc->size_x, loc->size_z, angle, blockrange);
        break;
    default:
        break;
    }
}

void
EditorColl_Inspect(
    int x,
    int z,
    int level,
    const int settings[4],
    int flags,
    const struct EditorCollLocIn* locs,
    int loc_count,
    struct EditorCollInspect* out)
{
    int scratch_flags[INSPECT_SCRATCH * INSPECT_SCRATCH];
    struct CollisionMap scratch;

    assert(settings);
    assert(out);
    assert(locs || loc_count == 0);
    assert(level >= 0 && level < COLLISION_LEVELS);

    memset(out, 0, sizeof(*out));
    out->x = x;
    out->z = z;
    out->level = level;
    out->flags = flags;
    out->link_below = (settings[1] & RSCACHE_FLOFLAG_LINK_BELOW) != 0;
    for( int c = 0; c < 4; c++ )
    {
        out->settings[c] = settings[c];
        if( out->link_below )
        {
            /* The deck (cache 1) comes down to 0 and so does everything
             * above it; what was on 0 is drawn under it and collides nowhere. */
            out->drawn_level[c] = c > 0 ? c - 1 : 0;
            out->collision_level[c] = c - 1;
        }
        else
        {
            out->drawn_level[c] = c;
            out->collision_level[c] = c;
        }
        if( (settings[c] & RSCACHE_FLOFLAG_BLOCK) && out->collision_level[c] == level )
        {
            out->terrain_block_levels |= 1 << c;
            out->explained |= COLL_FLAG_FLOOR;
        }
    }
    out->cache_level = out->link_below ? (level + 1 <= 3 ? level + 1 : -1) : level;

    memset(&scratch, 0, sizeof(scratch));
    scratch.flags = scratch_flags;
    scratch.size_x = INSPECT_SCRATCH;
    scratch.size_z = INSPECT_SCRATCH;
    for( int i = 0; i < loc_count; i++ )
    {
        const struct EditorCollLocIn* loc = &locs[i];
        int const sx = loc->x - x + INSPECT_CENTRE;
        int const sz = loc->z - z + INSPECT_CENTRE;
        int collision_level = loc->cache_level - (loc->link_below ? 1 : 0);
        int bits;

        if( collision_level != level )
            continue;
        if( sx < 1 || sz < 1 || sx >= INSPECT_SCRATCH - EDITOR_COLL_INSPECT_REACH
            || sz >= INSPECT_SCRATCH - EDITOR_COLL_INSPECT_REACH )
            continue;
        out->candidates++;
        memset(scratch_flags, 0, sizeof(scratch_flags));
        inspect_stamp(&scratch, loc, sx, sz);
        bits = scratch_flags[collision_map_index_at(&scratch, INSPECT_CENTRE, INSPECT_CENTRE)];
        if( out->looked_count < EDITOR_COLL_INSPECT_LOOKED_MAX )
        {
            out->looked[out->looked_count].loc = *loc;
            out->looked[out->looked_count].collision_level = collision_level;
            out->looked[out->looked_count].bits = bits;
            out->looked_count++;
        }
        if( bits == 0 )
            continue;
        out->explained |= bits;
        if( out->contributor_count >= EDITOR_COLL_INSPECT_LOCS_MAX )
        {
            out->dropped++;
            continue;
        }
        out->contributors[out->contributor_count].loc = *loc;
        out->contributors[out->contributor_count].collision_level = collision_level;
        out->contributors[out->contributor_count].bits = bits;
        out->contributor_count++;
    }
    /* What is left is shown, never silent: a cause this list does not know
     * yet (a loc the documents do not hold, a stamp rule that differs). The
     * ring of the loaded window is the map's own sentinel: the caller, which
     * knows the window, marks it and clears this (window_edge). */
    if( flags > 0 )
        out->unexplained = flags & COLL_FLAG_BOUNDS & ~out->explained;
}
