#ifndef V4_WORLDMAP_H
#define V4_WORLDMAP_H

/*
 * The world map: what is seen of it, and its picture, square by square of 64 x 64 tiles.
 *
 * It has all that belongs to the map: its squares, its icons and what is known of them, where it is
 * on the canvas, and how it is dragged. It looks nothing up and loads nothing: what it needs it
 * asks for, and GameCore answers. Sprites are plain numbers here.
 *
 *     while( WorldMap_NextRequest(m, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 * For every picture in which the map is seen:
 *
 *     WorldMap_BeginFrame(m, &view);
 *     answer the requests that take no time
 *     WorldMap_EndFrame(m);                  m->tiles, m->tile_count: into the interface's list
 *
 * and if there are requests left then, a Task answers them: they are about squares and icons that
 * the picture missed, the nearest to the middle first. A square that was drawn for another zoom is
 * shown in its place, stretched, or none.
 *
 * All zero: closed. The map is a plane of its own, in tiles, north up; its areas (the surface, a
 * dungeon) lie elsewhere on it than in the world.
 */
#include "ui/uitree_worldmap_tile.h"
#include "worldmap/player_heatmap.h"
#include "worldmap/square_drawing.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct RS_WorldMapVisits;

/* ---- what it asks for ----
 *
 * A request stays until it is answered; one without an answer is given once. So a Task may be in
 * the middle of one while a picture is made. */

enum WorldMapRequestKind
{
    /* These take no time. */
    WORLDMAP_FREE_SPRITE,    /* sprite. No answer */
    WORLDMAP_FREE_TILES,     /* area, x, y: they are drawn. No answer */
    WORLDMAP_MAKE_SPRITE,    /* of a copy of these pixels: WorldMap_SetSprite */
    WORLDMAP_LIST_ICONS,     /* area: WorldMap_SetIcons */
    WORLDMAP_LIST_PLAYERS,   /* area: WorldMap_SetPlayers */
    WORLDMAP_UPDATE_ELEMENT, /* id, category, sprite; in every picture: WorldMap_UpdateElement */
    /* From here on something may have to be loaded first. */
    WORLDMAP_FIND_ELEMENT,  /* id: WorldMap_SetElement */
    WORLDMAP_FIND_TILES,    /* area, x, y: WorldMap_SetTiles */
    WORLDMAP_FIND_UNDERLAY, /* id, a floor's number: WorldMap_SetFloorColour */
    WORLDMAP_FIND_OVERLAY,  /* the same */
    WORLDMAP_FIND_LOC,      /* id: WorldMap_AddLocType */
    WORLDMAP_DRAW_COLUMNS,  /* some 0.1 ms: WorldMap_DrawColumns */
};

struct WorldMapRequest
{
    enum WorldMapRequestKind kind;
    int id;
    int category;
    int sprite;
    int area; /* a square of 64 x 64 tiles: x and y count squares */
    int x;
    int y;
    int scale; /* how it is to be drawn: the module's own */
    int background;
    uint32_t const* pixels; /* ARGB, good until the answer */
    int width;
    int height;
};

struct WorldMap;

/* The next thing GameCore has to do for the world map. False: nothing. */
bool
WorldMap_NextRequest(
    struct WorldMap* m,
    struct WorldMapRequest* request);

void
WorldMap_SetSprite(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int sprite);
/* The cache's own icons of the area, where they are on the map. Copied. */
struct WorldMapIcon
{
    int element;
    int x;
    int y;
};
void
WorldMap_SetIcons(
    struct WorldMap* m,
    struct WorldMapIcon const* icons,
    int count);
/* Where the players are, for the heatmap. */
void
WorldMap_SetPlayers(
    struct WorldMap* m,
    struct HeatmapPoint const* people,
    int count);
/* Category and sprite of this map element. `category` -1: it has none. `sprite` 0: it is only a
 * text. */
void
WorldMap_SetElement(
    struct WorldMap* m,
    int id,
    int category,
    int sprite);
/* Whether scripts show the element and let it flash, and its size. 0 x 0: its sprite is not
 * loaded yet. */
void
WorldMap_UpdateElement(
    struct WorldMap* m,
    int id,
    bool visible,
    bool flashes,
    int width,
    int height);
/* The tiles of the requested square; valid until WORLDMAP_FREE_TILES. NULL: the cache has
 * nothing there. */
void
WorldMap_SetTiles(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    struct RSCache_WorldMapGeography const* tiles);
/* `rgb`, or SQUARE_NO_COLOUR. */
void
WorldMap_SetFloorColour(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int rgb);
void
WorldMap_AddLocType(
    struct WorldMap* m,
    struct WorldMapLoc const* loc);
/* `drawings`: the cache's trees and rocks (WorldMapLoc::sprite_index). */
void
WorldMap_DrawColumns(
    struct WorldMap* m,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count);

/* ---- a picture ---- */

/* On the canvas. */
struct WorldMapBox
{
    int x;
    int y;
    int width;
    int height;
};

/* What the scripts have it show. */
struct WorldMapView
{
    int area;         /* its number */
    int background;   /* rgb */
    int min_square_x; /* its squares, from the first to the last */
    int min_square_y;
    int max_square_x;
    int max_square_y;
    int center_x; /* the tile in the middle of the box. -1: none yet */
    int center_y;
    int scale;     /* pixels a tile, that its squares are drawn at */
    int scale_256; /* as it is now, in 256ths of a pixel: while it zooms it is another than that */
    uint32_t const* overview; /* the small picture of all of it. NULL: none */
    int overview_width;
    int overview_height;
    uint64_t step; /* of the game, 20 ms: the colours of the players are made anew by it */
    bool has_hint; /* the hint arrow points there */
    int hint_x;
    int hint_y;
};

/* Where the map and its overview are on the canvas. NULL: not visible. */
void
WorldMap_SetBoxes(
    struct WorldMap* m,
    struct WorldMapBox const* map,
    struct WorldMapBox const* overview);
bool
WorldMap_IsShown(struct WorldMap const* m);
/* Starts this frame's map. `view` NULL: no area is loaded yet. The view's overview has to stay
 * valid until WorldMap_EndFrame. */
void
WorldMap_BeginFrame(
    struct WorldMap* m,
    struct WorldMapView const* view);

/* Lists what is drawn: the squares, the icons of locs, then the cache's own icons. */
void
WorldMap_EndFrame(struct WorldMap* m);
/* The server switches the heatmap on or off. */
void
WorldMap_SetHeatmapOn(
    struct WorldMap* m,
    bool on);
/* Frees everything, and asks for its sprites to be freed. */
void
WorldMap_Close(struct WorldMap* m);

/* Where on the canvas the middle of a tile is that lies so many tiles east and north of the tile in
 * the middle of `map`; it may be outside of that. `scale_256`: as WorldMapView's. False: it is too
 * far away for a number. */
bool
WorldMap_FindPoint(
    struct WorldMapBox const* map,
    int scale_256,
    int tiles_east,
    int tiles_north,
    int* canvas_x,
    int* canvas_y);

/* ---- the mouse on it ---- */

struct WorldMapMouse
{
    int x;
    int y;
    bool pressed; /* in this frame */
    bool held;
    bool released;
    bool is_blocked; /* what is pressed is somebody else's: a menu's, a button's on the map */
};
enum WorldMapMouseResult
{
    WORLDMAP_MOUSE_NOTHING,
    WORLDMAP_MOUSE_DRAGGED, /* this tile of the map is to be in the middle */
    WORLDMAP_MOUSE_CLICKED  /* on this one */
};
/* Dragging and clicking, once a frame, as v3 (game/rs_worldmap_drag.c). While it is dragged, the
 * centre is where it was plus the whole way of the mouse, so that no part of a tile is lost.
 * `view` NULL: nothing is loaded. */
enum WorldMapMouseResult
WorldMap_HandleMouse(
    struct WorldMap* m,
    struct WorldMapView const* view,
    struct WorldMapMouse const* mouse,
    int* out_x,
    int* out_y);

/* ---- its data ---- */

struct WorldMapSquare
{
    int area;
    int x;
    int y;
    int scale;           /* pixels a tile, as it was drawn */
    int sprite;          /* 0: the cache has nothing there */
    uint32_t last_frame; /* WorldMap::frame_count, when it was in one */
    struct SquareMark* marks;
    int mark_count;
};

struct WorldMapElement
{
    bool is_requested;
    bool is_known;
    int category;
    int sprite;
    /* As of the last picture. */
    bool is_visible;
    bool is_flashing;
    int width; /* 0: its sprite is not loaded yet */
    int height;
};

struct WorldMap
{
    bool has_box; /* it is shown there */
    struct WorldMapBox box;
    bool has_overview_box;
    struct WorldMapBox overview_box;
    struct WorldMapSquare* squares;
    int square_count;
    int square_cap;
    size_t squares_bytes; /* of all of them */
    uint32_t frame_count;

    struct WorldMapElement* elements; /* by number */
    int element_cap;
    int* element_ids; /* those that a picture had, as they came */
    int element_count;
    int element_id_cap;
    int elements_known;     /* so many of them are known */
    int elements_updated;   /* so many are up to date in this picture, */
    int elements_to_update; /* of so many */

    int disc_sprite; /* behind an icon that flashes. 0: not yet */
    bool disc_is_needed;
    uint32_t* disc_pixels;
    struct Heatmap heatmap; /* where the players are */
    bool players_requested;
    int overview_sprite; /* 0: none */
    int overview_area;
    struct UITreeWorldMapTile overview_tile; /* its entry */

    /* ---- the last picture ---- */
    bool has_area;
    struct WorldMapView view;
    int square_size;                          /* how large a square is seen */
    struct RS_WorldMapVisits* visible_places; /* v3's: the squares in it, the nearest first */
    int* visible_squares;                     /* for each of them: of `squares`, or -1 */
    int visible_square_capacity;
    bool has_icons;
    struct WorldMapIcon* icons;
    int icon_count;
    struct UITreeWorldMapTile* tiles; /* the entries */
    int tile_count;
    int tile_cap;

    /* ---- the square that is drawn ---- */
    struct WorldMapSquare new_square;
    struct SquareDrawing drawing;
    bool new_square_is_drawn; /* it is, and is to be made a sprite */

    int* sprites_to_free; /* sprites that are to be freed */
    int sprites_to_free_count;
    int sprites_to_free_capacity;
    bool tiles_to_free; /* those of `coming` */

    struct
    {
        bool active;
        bool moved; /* so it is no click */
        int from_x; /* the mouse, when it was pressed */
        int from_y;
        int middle_x; /* the map, then */
        int middle_y;
    } drag;
};

#endif
