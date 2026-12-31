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
 *     WorldMap_BeginPicture(m, &view);
 *     answer the requests that take no time
 *     WorldMap_EndPicture(m);                  m->tiles, m->tile_count: into the interface's list
 *
 * and if there are requests left then, a Task answers them: they are about squares and icons that
 * the picture missed, the nearest to the middle first. A square that was drawn for another zoom is
 * shown in its place, stretched, or none.
 *
 * All zero: closed. The map is a plane of its own, in tiles, north up; its areas (the surface, a
 * dungeon) lie elsewhere on it than in the world.
 */
#include "ui/uitree_worldmap_tile.h"
#include "worldmap/heat.h"
#include "worldmap/square.h"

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
    WORLDMAP_LIST_PEOPLE,    /* area: WorldMap_SetPeople */
    WORLDMAP_UPDATE_ELEMENT, /* id, category, sprite; in every picture: WorldMap_UpdateElement */
    /* From here on something may have to be loaded first. */
    WORLDMAP_FIND_ELEMENT,  /* id: WorldMap_SetElement */
    WORLDMAP_FIND_TILES,    /* area, x, y: WorldMap_SetTiles */
    WORLDMAP_FIND_UNDERLAY, /* id, a floor's number: WorldMap_SetFloor */
    WORLDMAP_FIND_OVERLAY,  /* the same */
    WORLDMAP_FIND_LOC,      /* id: WorldMap_AddLoc */
    WORLDMAP_DRAW_PIECE,    /* some 0.1 ms: WorldMap_DrawPiece */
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

/* False: nothing is missing. */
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
/* Where the players are on the map: for the colours in place of its ground. */
void
WorldMap_SetPeople(
    struct WorldMap* m,
    struct HeatPoint const* people,
    int count);
/* What an icon is, by the number of its element. `category` -1: it has none. `sprite` 0: it is only
 * a word. */
void
WorldMap_SetElement(
    struct WorldMap* m,
    int id,
    int category,
    int sprite);
/* What scripts have it do now, and its size. 0 x 0: its sprite is not loaded yet. */
void
WorldMap_UpdateElement(
    struct WorldMap* m,
    int id,
    bool visible,
    bool flashes,
    int width,
    int height);
/* NULL: the cache has nothing there. Else good until WORLDMAP_FREE_TILES. */
void
WorldMap_SetTiles(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    struct RSCache_WorldMapGeography const* tiles);
/* `rgb`, or SQUARE_NO_COLOUR. */
void
WorldMap_SetFloor(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int rgb);
void
WorldMap_AddLoc(
    struct WorldMap* m,
    struct WorldMapLoc const* loc);
/* `drawings`: the cache's trees and rocks (WorldMapLoc::drawing). */
void
WorldMap_DrawPiece(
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
    int area;       /* its number */
    int background; /* rgb */
    int low_x;      /* its squares, from the first to the last */
    int low_y;
    int high_x;
    int high_y;
    int middle_x; /* the tile in the middle of the box. -1: none yet */
    int middle_y;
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

/* Where it is seen, and its overview: from another list of the interface. NULL: it is not. */
void
WorldMap_SetBoxes(
    struct WorldMap* m,
    struct WorldMapBox const* map,
    struct WorldMapBox const* overview);
bool
WorldMap_IsShown(struct WorldMap const* m);
/* `view` NULL: there is no area yet. Its overview is good until WorldMap_EndPicture. */
void
WorldMap_BeginPicture(
    struct WorldMap* m,
    struct WorldMapView const* view);
void
WorldMap_EndPicture(struct WorldMap* m);
/* The server switches the colours of the players on, or off. */
void
WorldMap_SetHeat(
    struct WorldMap* m,
    bool on);
/* Nobody sees it: it lets go of all that it has, and asks for its sprites to be freed. */
void
WorldMap_Close(struct WorldMap* m);

/* ---- the mouse on it ---- */

struct WorldMapMouse
{
    int x;
    int y;
    bool pressed; /* in this frame */
    bool held;
    bool released;
    bool taken; /* what is pressed is somebody else's: a menu's, a button's on the map */
};
enum WorldMapMouseResult
{
    WORLDMAP_MOUSE_NOTHING,
    WORLDMAP_MOUSE_DRAGGED, /* this tile of the map is to be in the middle */
    WORLDMAP_MOUSE_CLICKED  /* on this one */
};
/* Once a frame. `view` NULL: it is not loaded. */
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
    int scale;     /* pixels a tile, as it was drawn */
    int sprite;    /* 0: the cache has nothing there */
    uint32_t seen; /* WorldMap::pictures, when it was in one */
    struct SquareMark* marks;
    int mark_count;
};

struct WorldMapElement
{
    bool asked;
    bool known;
    int category;
    int sprite;
    /* As of the last picture. */
    bool visible;
    bool flashes;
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
    size_t bytes; /* of all of them */
    uint32_t pictures;

    struct WorldMapElement* elements; /* by number */
    int element_cap;
    int* element_ids; /* those that a picture had, as they came */
    int element_count;
    int element_id_cap;
    int found;     /* so many of them are known */
    int updated;   /* so many are up to date in this picture, */
    int to_update; /* of so many */

    int disc; /* behind an icon that flashes. 0: not yet */
    bool disc_wanted;
    uint32_t* disc_pixels;
    struct Heat heat; /* where the players are */
    bool people_wanted;
    int overview; /* 0: none */
    int overview_area;
    struct UITreeWorldMapTile overview_tile; /* its entry */

    /* ---- the last picture ---- */
    bool has_area;
    struct WorldMapView view;
    int square_px;                    /* how large a square is seen */
    struct RS_WorldMapVisits* visits; /* v3's: the squares in it, the nearest first */
    int* shown;                       /* for each of them: of `squares`, or -1 */
    int shown_cap;
    bool has_icons;
    struct WorldMapIcon* icons;
    int icon_count;
    struct UITreeWorldMapTile* tiles; /* the entries */
    int tile_count;
    int tile_cap;

    /* ---- the square that is drawn ---- */
    struct WorldMapSquare coming;
    struct SquareDrawing drawing;
    bool drawn; /* it is, and is to be made a sprite */

    int* unused; /* sprites that are to be freed */
    int unused_count;
    int unused_cap;
    bool tiles_unused; /* those of `coming` */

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
