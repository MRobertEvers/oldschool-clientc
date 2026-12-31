#ifndef V4_WORLDMAP_H
#define V4_WORLDMAP_H

/*
 * The world map: what is seen of it, and its picture, square by square of 64 x 64 tiles.
 *
 * Which area, which place is in the middle, how large it is, which icons are hidden or flash: that
 * is v3's struct RS_WorldMapState. RS_CS2Host has it and scripts write it (the worldmap_* ops);
 * here it is only read.
 *
 * GameCore asks for each picture, while a component shows the map:
 *     while( (sprite = WorldMap_TakeUnusedSquare(m)) )          a square that is far away by now
 *     if( WorldMap_SetView(m, &box) )
 *         WorldMap_PutSquares(m); while( WorldMap_NextIcon(m, &at, &icon) ) ...
 *         WorldMap_AddEntry(m, ...)
 *     m->tiles, m->tile_count                        into the interface's list
 *
 * and its Task makes what was missing, the nearest to the middle first. A square that was made for
 * another zoom is shown in its place, stretched, or none:
 *     while( WorldMap_BeginSquare(m) )
 *         WorldMap_LoadTiles(m); while( WorldMap_NextFloor(m, &load) ) ...
 *         do ... while( WorldMap_DrawPiece(m) );
 *         WorldMap_TakeSquare(m), WorldMap_SetSquare(m, sprite)
 */
#include "worldmap/square.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct RS_WorldMapState;
struct RS_WorldMapVisits;
struct ToriRS_Task;
struct ToriRS_WorldMapArea;
struct UITreeWorldMapTile;

struct WorldMapSquare
{
    int area;
    int x;
    int y;
    int scale;     /* pixels a tile, as it was drawn */
    int sprite;    /* the caller's number. 0: the cache has nothing there */
    uint32_t seen; /* WorldMap::pictures, when it was in one */
    struct SquareMark* marks;
    int mark_count;
};

/* On the canvas. */
struct WorldMapBox
{
    int x;
    int y;
    int width;
    int height;
};

struct WorldMapIcon
{
    int element;
    int x; /* its middle, on the canvas */
    int y;
};

struct WorldMap
{
    struct RS_WorldMapState* said; /* lent */
    struct CacheProvider* provider;

    struct WorldMapSquare* squares;
    int square_count;
    int square_cap;
    size_t bytes; /* of all of them */
    uint32_t pictures;

    /* ---- what the last picture showed ---- */
    struct WorldMapBox box;
    struct ToriRS_WorldMapArea const* area; /* NULL: none */
    int scale;                              /* that its squares are to be drawn at */
    int square_px; /* how large one is seen now: while it zooms it is another size than that */
    int middle_x;  /* tiles of the map */
    int middle_y;
    struct RS_WorldMapVisits* visits; /* v3's: the squares in it, the nearest first */
    int* shown;                       /* for each of them: of `squares`, or -1 */
    int shown_cap;
    /* The cache's own icons of the area, where they are on the map. */
    struct WorldMapIcon* icons;
    int icon_count;
    struct UITreeWorldMapTile* tiles; /* the entries */
    int tile_count;
    int tile_cap;

    /* ---- the square that is made ---- */
    struct WorldMapSquare coming;
    struct SquareDrawing drawing;
};

void
WorldMap_Init(
    struct WorldMap* m,
    struct RS_WorldMapState* said,
    struct CacheProvider* provider);
void
WorldMap_Free(struct WorldMap* m); /* its parts */

/* ---- a picture ---- */

/* The sprite of a square that is not wanted: one that the last picture did not show, if they are
 * many. 0: none. */
int
WorldMap_TakeUnusedSquare(struct WorldMap* m);
/* The same of all of them, for the map is closed. */
int
WorldMap_TakeAnySquare(struct WorldMap* m);
/* Nobody sees it any more: no square is missing. */
void
WorldMap_Hide(struct WorldMap* m);
/* False: there is nothing to be drawn. */
bool
WorldMap_SetView(
    struct WorldMap* m,
    struct WorldMapBox const* box);
int
WorldMap_Background(struct WorldMap const* m); /* rgb */
void
WorldMap_PutSquares(struct WorldMap* m);
/* `at`: 0 before the first. Only those in the box. */
bool
WorldMap_NextIcon(
    struct WorldMap* m,
    int at[2],
    struct WorldMapIcon* icon);
/* A tile of the world: where it is on the canvas. False: this area has it not, or it is not in the
 * box. */
bool
WorldMap_TileToCanvas(
    struct WorldMap const* m,
    int level,
    int x,
    int z,
    int* out_x,
    int* out_y);
/* One more entry, on top of the others. */
void
WorldMap_AddEntry(
    struct WorldMap* m,
    int sprite,
    struct WorldMapBox const* box,
    bool stretched);

/* ---- a square ---- */

bool
WorldMap_IsComplete(struct WorldMap const* m); /* the last picture missed none */
/* False: so it is. */
bool
WorldMap_BeginSquare(struct WorldMap* m);
/* What its tiles are. NULL: they are here. */
struct ToriRS_Task*
WorldMap_LoadTiles(struct WorldMap* m);
/* A floor's colour that is not here. False: all are. */
bool
WorldMap_NextFloor(
    struct WorldMap* m,
    struct ToriRS_Task** load);
/* Asked of Configs before each piece. -1: no more. */
int
WorldMap_NextLoc(
    struct WorldMap const* m,
    int* at);
/* False: that was the last one. */
bool
WorldMap_DrawPiece(
    struct WorldMap* m,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count);
/* Its pixels (TORIDRAW_FREE), a square of `*side`. NULL: there is nothing on it. */
uint32_t*
WorldMap_TakeSquare(
    struct WorldMap* m,
    int* side);
void
WorldMap_SetSquare(
    struct WorldMap* m,
    int sprite);

#endif
