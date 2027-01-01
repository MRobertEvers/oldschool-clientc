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

/*
 * One tile of one level, 8 bytes, dense over the scene (it was a 32-byte
 * record carrying two 24-bit colours as 32-bit words and an eight-slot loc
 * list nothing ever wrote). The colours are indices into the minimap's own
 * palette of distinct rgb values (index 0 = no colour): a scene has a few
 * thousand distinct ground colours at most, and the map's bake reads them
 * once per level, never per frame.
 *
 * `bits`: the wall/door lines (MinimapWallFlag, 20 bits), the overlay shape
 * (0 = none, else map shape + 1) and its rotation.
 */
struct MinimapCell
{
    uint16_t background;
    uint16_t foreground;
    uint32_t bits;
};

/* Tiles a runtime change may queue for a one-tile redraw before the next
 * bake gives up and redraws the map. */
#define MINIMAP_DIRTY_MAX 32

#define MINIMAP_CELL_WALL_BITS 20
#define MINIMAP_CELL_WALL_MASK ((1u << MINIMAP_CELL_WALL_BITS) - 1u)
#define MINIMAP_CELL_SHAPE_SHIFT MINIMAP_CELL_WALL_BITS
#define MINIMAP_CELL_SHAPE_MASK (0xFu << MINIMAP_CELL_SHAPE_SHIFT)
#define MINIMAP_CELL_ROTATION_SHIFT (MINIMAP_CELL_SHAPE_SHIFT + 4)
#define MINIMAP_CELL_ROTATION_MASK (0x3u << MINIMAP_CELL_ROTATION_SHIFT)

struct Minimap
{
    int width;
    int height;
    int levels;

    /* width * height * levels, indexed x + z*width + level*width*height. */
    struct MinimapCell* cells;

    /* The palette: colours[0] is "none" (0). A small open-addressed index
     * (palette_slots, a power of two, entries are colour index + 1) finds a
     * colour's index at build. */
    uint32_t* colours;
    int colour_count;
    int colour_capacity;
    uint16_t* palette_slots;
    int palette_slot_count;

    /* Tiles whose cell changed since the map was last baked
     * (minimap_dirty_clear), so a door's line is redrawn on its own tile
     * instead of rebaking the map. A build changes thousands: past
     * MINIMAP_DIRTY_MAX the list only says "overflowed", which means a full
     * bake. */
    int16_t dirty_x[MINIMAP_DIRTY_MAX];
    int16_t dirty_z[MINIMAP_DIRTY_MAX];
    int dirty_count;
    int dirty_overflow;
};

/** Changed tiles since the last bake, or overflow (a full bake). 0 when the
 *  map has nothing new to draw. */
static inline int
minimap_dirty_count(struct Minimap const* minimap)
{
    return minimap->dirty_overflow ? -1 : minimap->dirty_count;
}

/** The map was baked: nothing is outstanding. */
static inline void
minimap_dirty_clear(struct Minimap* minimap)
{
    minimap->dirty_count = 0;
    minimap->dirty_overflow = 0;
}

struct Minimap*
minimap_new(
    int width,
    int height);

void
minimap_free(struct Minimap* minimap);

/** Replace the palette with `colours` (colours[0] must be 0, "none"), as a
 * scene read off the wire states it: the cells that came with it index it. */
void
minimap_palette_restore(
    struct Minimap* minimap,
    uint32_t const* colours,
    int colour_count);

/** Every colour of the palette by this table, one level (0..255) of a channel to
 * another: the player's brightness, when a scene's map is read
 * (toridraw_brightness.h; it is built with the colours of the default one). The
 * client takes it then too, and keeps it until the next scene. */
void
minimap_palette_change_levels(
    struct Minimap* minimap,
    uint8_t const levels[256]);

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
