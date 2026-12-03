#ifndef WORLD_MAP_MINIMAP_H
#define WORLD_MAP_MINIMAP_H

#include <stdbool.h>
#include <stdint.h>

struct Minimap;

/* DOOR_* are the same ten wall positions as WALL_* shifted by
 * MINIMAP_DOOR_SHIFT: an interactive (active) wall loc — a door — draws its
 * line red instead of white (reference minimapBuildBuffer activeRgb,
 * Client.ts:5548 / drawDetail rgb pick). The four CORNER_* bits are the single
 * pixel a rect-corner wall (shape 3) plots in that corner of its tile (rev239
 * drawObject: rotation 0 NW, 1 NE, 2 SE, 3 SW) — it is what closes the gap
 * where two straight walls meet. */
#define MINIMAP_DOOR_SHIFT 10
#define MINIMAP_WALL_MASK ((1 << MINIMAP_DOOR_SHIFT) - 1)
enum MinimapWallFlag
{
    MINIMAP_WALL_NONE = 0,
    MINIMAP_WALL_NORTH = 1 << 0,
    MINIMAP_WALL_EAST = 1 << 1,
    MINIMAP_WALL_SOUTH = 1 << 2,
    MINIMAP_WALL_WEST = 1 << 3,
    MINIMAP_WALL_NORTHEAST_SOUTHWEST = 1 << 4,
    MINIMAP_WALL_NORTHWEST_SOUTHEAST = 1 << 5,
    MINIMAP_WALL_CORNER_NORTHWEST = 1 << 6,
    MINIMAP_WALL_CORNER_NORTHEAST = 1 << 7,
    MINIMAP_WALL_CORNER_SOUTHEAST = 1 << 8,
    MINIMAP_WALL_CORNER_SOUTHWEST = 1 << 9,
    MINIMAP_DOOR_NORTH = MINIMAP_WALL_NORTH << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_EAST = MINIMAP_WALL_EAST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_SOUTH = MINIMAP_WALL_SOUTH << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_WEST = MINIMAP_WALL_WEST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_NORTHEAST_SOUTHWEST = MINIMAP_WALL_NORTHEAST_SOUTHWEST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_NORTHWEST_SOUTHEAST = MINIMAP_WALL_NORTHWEST_SOUTHEAST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_CORNER_NORTHWEST = MINIMAP_WALL_CORNER_NORTHWEST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_CORNER_NORTHEAST = MINIMAP_WALL_CORNER_NORTHEAST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_CORNER_SOUTHEAST = MINIMAP_WALL_CORNER_SOUTHEAST << MINIMAP_DOOR_SHIFT,
    MINIMAP_DOOR_CORNER_SOUTHWEST = MINIMAP_WALL_CORNER_SOUTHWEST << MINIMAP_DOOR_SHIFT,
};

struct MinimapTile
{
    uint32_t background_rgb;
    uint32_t foreground_rgb;
    uint32_t wall;
    uint16_t locs[8];
    uint8_t shape;
    uint8_t rotation;
    uint8_t locs_count;
};

enum MinimapLocType
{
    MINIMAP_LOC_TYPE_NONE = 0,
    MINIMAP_LOC_TYPE_PLAYER = 1,
    MINIMAP_LOC_TYPE_NPC = 2,
    MINIMAP_LOC_TYPE_OBJECT = 3,
};

struct MinimapLoc
{
    int tile_sx;
    int tile_sz;
    enum MinimapLocType type;
};

/** Cache land-settings bits the bake composition reads (Client-TS MapFlag);
 * the same values RSCACHE_FLOFLAG_* uses, redeclared so this stays leaf. */
enum MinimapTileFlag
{
    MINIMAP_FLAG_VIS_BELOW = 0x08,
    MINIMAP_FLAG_FORCE_HIGH_DETAIL = 0x10,
};

/** Terrain levels stored per tile (matches WORLD_MAP_TERRAIN_LEVELS). */
#define MINIMAP_LEVELS 4

/** The two overlay shapes the reference stores as a single-colour QuickGround
 * rather than a two-colour Ground (Client-TS TerrainOverlayShape / setGround).
 * A tile's shape is 0 with no overlay, else the map's stored shape + 1. */
#define MINIMAP_TILE_SHAPE_PLAIN 0
#define MINIMAP_TILE_SHAPE_DIAGONAL 1

struct Minimap
{
    int width;
    int height;
    int levels;

    struct MinimapTile* tiles;
    int tiles_count;
    int tiles_capacity;

    struct MinimapLoc* locs;
    int locs_count;
    int locs_capacity;
};

struct Minimap*
minimap_new(
    int width,
    int height);

void
minimap_free(struct Minimap* minimap);

void
minimap_add_loc(
    struct Minimap* minimap,
    int sx,
    int sz,
    enum MinimapLocType type);

void
minimap_add_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall);

/** Clear wall/door line bits on a tile (exact inverse of add: AND-NOT). Used
 * by the runtime loc change so an opened door's old line disappears. */
void
minimap_del_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    enum MinimapWallFlag wall);

#define MINIMAP_FOREGROUND 1
#define MINIMAP_BACKGROUND 0

int
minimap_tile_rgb(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    int is_foreground);

int
minimap_tile_wall(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level);

int
minimap_tile_shape(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level);

int
minimap_tile_rotation(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level);

enum MinimapLocType
minimap_loc_type(
    struct Minimap* minimap,
    int idx);

void
minimap_set_tile_color(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    uint32_t color_rgb,
    int is_foreground);

void
minimap_set_tile_shape(
    struct Minimap* minimap,
    int sx,
    int sz,
    int level,
    int shape,
    int rotation);

/** Plane-shift one column's tiles down a level, the way the geometry painter
 * and reference World.pushDown treat a LinkBelow bridge column: level 0 takes
 * the former cache level 1 (the deck), 1←2, 2←3, and the old level 0 (the
 * underpass floor) wraps to the top plane. The land-settings (tile_flags) are
 * intentionally NOT shifted — the bake's VisBelow composite reads raw mapl, so
 * once the deck tile sits at level 0 it draws on the player's map.
 *
 * A deck that states no floor of its own (a pier whose planks are loc geometry
 * over the 0xFF00FF hole flo) keeps the displaced underpass colour rather than
 * blanking the column — the reference's `linkedSquare`, see the function. */
void
minimap_push_down_tiles(
    struct Minimap* minimap,
    int sx,
    int sz);

#endif
