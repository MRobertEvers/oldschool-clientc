#ifndef SRC_EDITOR_EDITOR_COLLISION_VIEW_H
#define SRC_EDITOR_EDITOR_COLLISION_VIEW_H

/**
 * The collision layers of the World view (design doc "Collision layers",
 * "Drawing", "Changing collision"): one RASTER per map square per level,
 * built from the editor's own collision (computed locally from the open
 * documents after each edit, world_edit.u.c we_restamp_collision), and the
 * "why is this tile blocked" INSPECTOR.
 *
 * A raster cell is the tile's collision word sorted into the layers the view
 * offers (EDITOR_COLL_CELL_*), every bit named from collision_map.h and the
 * map file's tile settings (RSCACHE_FLOFLAG_*). A raster is rebuilt only when
 * its square's collision changed: the App marks the squares an edit dirtied
 * (and their neighbours, which a wall or a large loc reaches into), and every
 * square when the window is rebaked or moved.
 *
 * Block view is not separate data: line of sight tests the projectile bits
 * through COLL_FLAG_SIGHT_BLOCKED_*, so its cells are those masks read off
 * the same word block projectile reads.
 *
 * NOT HERE (hooks only): the server's collision (ROOF, occupancy) and the
 * editor-vs-server difference need a control-link snapshot another package
 * owns. EDITOR_COLL_SOURCE_SERVER is the seam: a raster built from a server
 * snapshot would carry that source; nothing builds one yet.
 *
 * Pure C, no App: test-editor-view-state stamps a collision map with the
 * collision_map.c primitives and checks the raster against direct queries.
 */

#include <stdint.h>

enum
{
    EDITOR_COLL_SQUARE = 64,
    EDITOR_COLL_TILES = EDITOR_COLL_SQUARE * EDITOR_COLL_SQUARE,
    /** 4x4 squares x 4 levels: the largest loaded window. */
    EDITOR_COLL_CACHE_MAX = 64,
    /** Contributing locs the inspector lists. */
    EDITOR_COLL_INSPECT_LOCS_MAX = 24,
    /** Locs looked at that the inspection keeps (collision candidates=true). */
    EDITOR_COLL_INSPECT_LOOKED_MAX = 256,
    /** How far (tiles) from the asked tile a loc's origin may stand and
     *  still stamp it: the largest loc footprint, and a wall's neighbour. */
    EDITOR_COLL_INSPECT_REACH = 10,
};

/** A raster cell's bits. */
enum
{
    /** The tile's walk-wall bits, COLL_FLAG_WALL_NORTH_WEST..WALL_WEST as
     *  they are (an edge or corner per bit). */
    EDITOR_COLL_CELL_WALK_WALLS = 0xFF,
    /** COLL_FLAG_LOC. */
    EDITOR_COLL_CELL_WALK_LOC = 1u << 8,
    /** COLL_FLAG_FLOOR or COLL_FLAG_ANTIMACRO (COLL_FLAG_FLOOR_BLOCKED). */
    EDITOR_COLL_CELL_WALK_FLOOR = 1u << 9,
    /** The projectile wall bits shifted down to the walk-wall layout:
     *  (flags >> 9) & 0xFF, so one edge table serves both. */
    EDITOR_COLL_CELL_PROJ_WALLS_SHIFT = 10,
    EDITOR_COLL_CELL_PROJ_WALLS = 0xFFu << 10,
    /** COLL_FLAG_LOC_PROJ_BLOCKER. */
    EDITOR_COLL_CELL_PROJ_LOC = 1u << 18,
    /** COLL_FLAG_SIGHT_BLOCKED_NORTH/EAST/SOUTH/WEST hit. */
    EDITOR_COLL_CELL_SIGHT_N = 1u << 19,
    EDITOR_COLL_CELL_SIGHT_E = 1u << 20,
    EDITOR_COLL_CELL_SIGHT_S = 1u << 21,
    EDITOR_COLL_CELL_SIGHT_W = 1u << 22,
    EDITOR_COLL_CELL_SIGHT = 0xFu << 19,
    /** The map file's settings at the tile's DRAWN level (block 1, link
     *  below 2, remove roof 4, visible below 8), shifted up by this. */
    EDITOR_COLL_CELL_SETTINGS_SHIFT = 24,
    EDITOR_COLL_CELL_SETTINGS = 0xFu << 24,
};

/** The layers a raster counts, in legend order (EditorViewStateLayer's
 *  COLL_* bits, one each). */
enum EditorCollLayer
{
    EDITOR_COLL_LAYER_WALK_WALLS = 0,
    EDITOR_COLL_LAYER_WALK_LOCS,
    EDITOR_COLL_LAYER_WALK_FLOOR,
    EDITOR_COLL_LAYER_PROJ_WALLS,
    EDITOR_COLL_LAYER_PROJ_LOCS,
    EDITOR_COLL_LAYER_SIGHT,
    EDITOR_COLL_LAYER_TILE_FLAGS,
    EDITOR_COLL_LAYER_COUNT
};

/** Which collision a raster was read from. */
enum EditorCollSource
{
    /** The editor's own, from the open documents. */
    EDITOR_COLL_SOURCE_EDITOR = 0,
    /** HOOK, not built: the running world's over the control link. */
    EDITOR_COLL_SOURCE_SERVER,
};

/** The cell for a tile whose collision word is `coll_flags` and whose map
 *  settings byte (at its drawn level) is `settings`. */
uint32_t
EditorColl_Cell(
    int coll_flags,
    int settings);

/** 1 when `cell` counts in `layer`. */
int
EditorColl_CellIn(
    uint32_t cell,
    enum EditorCollLayer layer);

/** The view-state bit (EDITOR_VIEW_STATE_LAYER_COLL_*) of a layer. */
uint32_t
EditorColl_LayerBit(enum EditorCollLayer layer);

/** Legend text: a short name and what it draws. */
const char*
EditorColl_LayerName(enum EditorCollLayer layer);
const char*
EditorColl_LayerAbout(enum EditorCollLayer layer);

/** The legend colour (0xRRGGBB) of a layer. */
uint32_t
EditorColl_LayerColor(enum EditorCollLayer layer);

/**
 * Where a raster reads collision: 1 and the collision word and the settings
 * byte at absolute (x, z) on collision level `level`, 0 when the tile is not
 * loaded. The settings are the map file's at the cache level DRAWN there
 * (a bridge's deck tile on level 1 is drawn, and collides, on level 0).
 */
typedef int (*EditorCollTileFn)(
    void* user,
    int abs_x,
    int abs_z,
    int level,
    int* out_flags,
    int* out_settings);

struct EditorCollRaster
{
    int map_x;
    int map_z;
    int level;
    int valid;
    int dirty;
    /** enum EditorCollSource. */
    int source;
    /** Tiles that read as loaded. */
    int loaded;
    /** Tiles in each layer. */
    int counts[EDITOR_COLL_LAYER_COUNT];
    uint32_t cells[EDITOR_COLL_TILES];
};

/** Build `raster` for square (map_x, map_z) on `level`, cell (x, z) at index
 *  x * 64 + z, square-local. */
void
EditorCollRaster_Build(
    struct EditorCollRaster* raster,
    int map_x,
    int map_z,
    int level,
    EditorCollTileFn tile_fn,
    void* user);

/** The rasters of the loaded window, rebuilt on demand when dirty. */
struct EditorCollCache
{
    struct EditorCollRaster rasters[EDITOR_COLL_CACHE_MAX];
    int count;
    /** Rasters rebuilt since start, for the agent API and the frame cost. */
    uint32_t builds;
};

void
EditorCollCache_Init(struct EditorCollCache* cache);

/** The raster of (map_x, map_z, level), built now when it is missing or
 *  dirty. Never NULL: a full cache drops its oldest raster. */
const struct EditorCollRaster*
EditorCollCache_Get(
    struct EditorCollCache* cache,
    int map_x,
    int map_z,
    int level,
    EditorCollTileFn tile_fn,
    void* user);

/** An edit changed square (map_x, map_z): it and its eight neighbours are
 *  rebuilt when next asked for. */
void
EditorCollCache_MarkSquare(
    struct EditorCollCache* cache,
    int map_x,
    int map_z);

/** The window was rebaked or moved: every raster is rebuilt when next asked. */
void
EditorCollCache_MarkAll(struct EditorCollCache* cache);

/** The App's one cache (one World per process). */
struct EditorCollCache*
EditorCollCache_Process(void);

/* ---- the tile inspector -------------------------------------------------- */

/** A loc placement as the inspector is handed it (from the editor document
 *  and the loc's record). */
struct EditorCollLocIn
{
    int loc_id;
    int shape;
    int rotation;
    /** The level the map file places it on. */
    int cache_level;
    /** Absolute origin tile. */
    int x;
    int z;
    /** The record's: size before rotation, blockwalk, blockrange, active;
     *  breakroutefinding -1 when the client's record does not carry it. */
    int size_x;
    int size_z;
    int blockwalk;
    int blockrange;
    int active;
    int breakroutefinding;
    /** Its 1 when the loc's origin column links below (level 1 settings has
     *  RSCACHE_FLOFLAG_LINK_BELOW): its collision goes one level down. */
    int link_below;
    /** The loc the placement draws and collides as: the base's own id for
     *  a plain loc, its var-driven (multiloc) child's otherwise. The fields
     *  above are the child's, as world_collision.u.c stamps them (the size
     *  stays the base's, as the world builder keeps it). */
    int resolved_id;
    char name[48];
};

struct EditorCollContributor
{
    struct EditorCollLocIn loc;
    /** The level its collision is stamped on. */
    int collision_level;
    /** The bits its stamp puts on the asked tile. */
    int bits;
};

struct EditorCollInspect
{
    int x;
    int z;
    /** The level asked: a drawn and collision level. */
    int level;
    /** 1 when the tile's column links below. */
    int link_below;
    /** Per cache level 0..3 at this column: the settings byte, the level it
     *  is drawn on and the level it collides on (-1: none). */
    int settings[4];
    int drawn_level[4];
    int collision_level[4];
    /** The cache level whose content is drawn and collides on `level`. */
    int cache_level;
    /** COLL_FLAG_FLOOR from the tile's own Block setting(s) landing on
     *  `level`: the cache levels, as bits. */
    int terrain_block_levels;
    /** The tile's collision word as the world holds it (-1 not loaded). */
    int flags;
    /** The bits the contributors below and the terrain block explain. */
    int explained;
    /** 1 when the tile is on the loaded window's outer ring: the client's
     *  collision map fills that ring with COLL_FLAG_BOUNDS (collision_map_reset),
     *  so its word there says "edge of the loaded window", not the map. */
    int window_edge;
    /** The tile's set bits (in COLL_FLAG_BOUNDS, the map's own) that nothing
     *  above explains: shown as "unexplained", never dropped. 0 on the ring. */
    int unexplained;
    /** Locs within reach whose record (or var-driven child's) the client
     *  had not got resident: asked for, so a second look lists them. While
     *  this is not 0 an unexplained bit may be theirs. Set by the caller. */
    int records_loading;
    struct EditorCollContributor contributors[EDITOR_COLL_INSPECT_LOCS_MAX];
    int contributor_count;
    /** Locs looked at, and locs past EDITOR_COLL_INSPECT_LOCS_MAX dropped. */
    int candidates;
    /** The first EDITOR_COLL_INSPECT_LOCS_MAX looked at, each with the bits
     *  its stamp puts here (0: none): why a loc nearby is NOT a contributor
     *  (the agent's `collision candidates=true`); the first EDITOR_COLL_INSPECT_LOOKED_MAX. */
    struct EditorCollContributor looked[EDITOR_COLL_INSPECT_LOOKED_MAX];
    int looked_count;
    int dropped;
};

/**
 * Answer "why is (x, z) on `level` blocked": stamp each candidate loc alone
 * with the collision_map.c primitives exactly as world_collision.u.c does
 * (bridge shift, shape rules, blockwalk / blockrange / active), keep those
 * whose stamp reaches the tile on `level`, and read the terrain Block
 * settings through the same bridge shift. `settings[c]` is the map file's
 * settings byte at the tile for cache level c; `flags` its collision word on
 * `level` (-1 unknown).
 */
void
EditorColl_Inspect(
    int x,
    int z,
    int level,
    const int settings[4],
    int flags,
    const struct EditorCollLocIn* locs,
    int loc_count,
    struct EditorCollInspect* out);

#endif
