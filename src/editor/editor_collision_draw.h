#ifndef SRC_EDITOR_EDITOR_COLLISION_DRAW_H
#define SRC_EDITOR_EDITOR_COLLISION_DRAW_H

/**
 * What the World view DRAWS of the collision layers: the cells of the box
 * the painter draws turned into fills, edges and dots, in tile-corner
 * coordinates, before anything is projected.
 *
 * The rules are the owner's ("no two lines ever cross or overlap"):
 *
 * - ONE FILL PER TILE. A tile's fill class is the highest-priority layer it
 *   is in (EditorCollDraw_TileClass); two layers never alpha-stack on one
 *   tile, and a filled tile gets no outline.
 * - ONE LINE PER EDGE. A tile edge is computed once, from both tiles' bits
 *   (the south tile's NORTH and the north tile's SOUTH), so the edge two
 *   tiles share is never drawn twice. Both sides blocking: centred on the
 *   edge. One side: `side` says which, so the App insets it a little toward
 *   the tile that blocks. An edge between two filled tiles is not drawn.
 * - RUNS MEET AT CORNERS. Unit edges merge into collinear runs of one class
 *   and side, and a run is broken at every corner another edge touches, so
 *   every endpoint is a tile corner, runs share endpoints and never cross,
 *   and nothing overshoots a corner.
 * - LIES ON THE GROUND. A fill rectangle or a run only spans ground that is
 *   one plane / one straight line (the corner heights are linear), so the
 *   App can project its four (two) corners and the quad (line) still sits on
 *   the terrain the painter draws.
 * - Corner bits (a pillar, a wall-corner loc) are ONE DOT per corner, and
 *   none where an edge or a filled tile already shows that corner.
 *
 * Pure C, no App: test-editor-view-state checks these properties.
 */

#include <stdint.h>

enum
{
    /** The largest box, tiles a side: the painter's draw distance is 25..50
     *  tiles round the camera. */
    EDITOR_COLL_DRAW_MAX = 128,
    /** A fill rectangle's longest side, tiles. */
    EDITOR_COLL_DRAW_FILL_MERGE = 16,
    /** Tiles of one class, 4-connected, from which they are a REGION (a
     *  river, a whole interior): drawn as a faint wash with a thin edge
     *  round it, so it reads quieter than an isolated blocked tile. */
    EDITOR_COLL_DRAW_REGION_TILES = 24,
};

/** Fill classes, highest priority first in TileClass. 0 = no fill. */
enum EditorCollDrawFill
{
    EDITOR_COLL_DRAW_FILL_NONE = 0,
    /** Walk: COLL_FLAG_FLOOR (water, a Block setting, blocking floor decor). */
    EDITOR_COLL_DRAW_FILL_FLOOR = 1,
    /** Walk: COLL_FLAG_LOC. */
    EDITOR_COLL_DRAW_FILL_WALK_LOC = 2,
    /** Projectile: COLL_FLAG_LOC_PROJ_BLOCKER. */
    EDITOR_COLL_DRAW_FILL_PROJ_LOC = 3,
    /** Sight blocked from all four sides (the same source, drawn as view). */
    EDITOR_COLL_DRAW_FILL_SIGHT = 4,
    /** Tile settings: 16 + the settings byte (1..15). Lowest priority; not a
     *  blocking fill (an edge beside it is still drawn). */
    EDITOR_COLL_DRAW_FILL_SETTINGS = 16,
};

/** Edge and dot classes. 0 = none. */
enum EditorCollDrawLine
{
    EDITOR_COLL_DRAW_LINE_NONE = 0,
    EDITOR_COLL_DRAW_LINE_WALK = 1,
    EDITOR_COLL_DRAW_LINE_PROJ = 2,
    EDITOR_COLL_DRAW_LINE_SIGHT = 3,
    /** A REGION's boundary: REGION + the region's fill class. Lowest
     *  priority: a wall on the same edge is drawn instead. */
    EDITOR_COLL_DRAW_LINE_REGION = 64,
};

struct EditorCollDrawFillRect
{
    /** Tiles [x0, x1) x [z0, z1), box-local. */
    int16_t x0;
    int16_t z0;
    int16_t x1;
    int16_t z1;
    uint8_t cls;
};

struct EditorCollDrawEdge
{
    /** Corner to corner, box-local corners; x0 == x1 (runs along z) or
     *  z0 == z1 (runs along x), and (x0, z0) < (x1, z1). */
    int16_t x0;
    int16_t z0;
    int16_t x1;
    int16_t z1;
    uint8_t cls;
    /** 0 both sides block (centred); -1 only the tile on the low side
     *  (south / west) blocks; +1 only the high side (north / east). */
    int8_t side;
};

struct EditorCollDrawDot
{
    int16_t x;
    int16_t z;
    uint8_t cls;
};

struct EditorCollDrawIn
{
    /** Box size, tiles (1..EDITOR_COLL_DRAW_MAX each). */
    int w;
    int h;
    /** w * h raster cells (editor_collision_view.h EDITOR_COLL_CELL_*),
     *  index x * h + z. */
    const uint32_t* cells;
    /** w * h, 1 where the painter draws the tile (else it adds nothing);
     *  NULL = all. */
    const uint8_t* drawn;
    /** (w + 1) * (h + 1) corner heights, index cx * (h + 1) + cz; NULL =
     *  flat. */
    const int32_t* heights;
    /** EDITOR_VIEW_STATE_LAYER_COLL_* bits that are on. */
    uint32_t layers;
    /** How far a corner may sit off the plane (line) of a merged fill (run)
     *  and still merge; 0 = exactly on it. */
    int32_t plane_tolerance;
};

struct EditorCollDrawOut
{
    struct EditorCollDrawFillRect fills[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    /** Per fill: 1 when its tiles are part of a region. */
    uint8_t fill_region[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    int fill_count;
    struct EditorCollDrawEdge edges[2 * (EDITOR_COLL_DRAW_MAX + 1) * EDITOR_COLL_DRAW_MAX];
    int edge_count;
    struct EditorCollDrawDot dots[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
    int dot_count;
    /** Working grids (no per-frame allocation). */
    uint8_t tile_cls[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    /** 1 where the tile belongs to a region (EDITOR_COLL_DRAW_REGION_TILES). */
    uint8_t tile_region[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    /** Flood-fill work list. */
    int16_t flood[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX * 2];
    /** Unit edges: along x at corner row cz (index x * (h + 1) + cz) and
     *  along z at corner column cx (index cx * h + z); class and side + 1. */
    uint8_t hx_cls[EDITOR_COLL_DRAW_MAX * (EDITOR_COLL_DRAW_MAX + 1)];
    uint8_t hx_side[EDITOR_COLL_DRAW_MAX * (EDITOR_COLL_DRAW_MAX + 1)];
    uint8_t vz_cls[(EDITOR_COLL_DRAW_MAX + 1) * EDITOR_COLL_DRAW_MAX];
    uint8_t vz_side[(EDITOR_COLL_DRAW_MAX + 1) * EDITOR_COLL_DRAW_MAX];
};

/** The fill class of one cell under `layers` (EDITOR_COLL_DRAW_FILL_*). */
uint8_t
EditorCollDraw_TileClass(
    uint32_t cell,
    uint32_t layers);

/** 1 when `cls` is a blocking fill (it hides the edges inside it). */
int
EditorCollDraw_FillBlocks(uint8_t cls);

/** Build `out` from `in`. Fills are emitted row-major from the south-west;
 *  the caller orders them by distance if it must budget. */
void
EditorCollDraw_Build(
    const struct EditorCollDrawIn* in,
    struct EditorCollDrawOut* out);

#endif
