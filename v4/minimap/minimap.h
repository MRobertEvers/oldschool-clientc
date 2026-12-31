#ifndef V4_MINIMAP_H
#define V4_MINIMAP_H

/*
 * The round map: its picture of the map in use, what is marked on it, and what the server has said
 * of it. (v3 has the name struct Minimap for a map's lines and colours, world/map/minimap.h.)
 *
 * It reads no World. GameCore hands over the lines and colours of the map, and the marks of a
 * picture one by one:
 *
 *     MiniMap_BeginPicture(m, &ground, level);          a new map, another floor
 *     while( MiniMap_DrawPiece(m, &ground) ) ...        about 0.1 ms each; the old picture stays
 *                                                       meanwhile
 *     MiniMap_DrawThing(m, &ground, &thing, true) ...         trees, rocks, altars
 *     MiniMap_TakePicture(m, ...)                       GameCore shows it from now on
 *
 *     MiniMap_BeginMarks(m, x, z, yaw);                 every picture
 *     MiniMap_AddMark(...), MiniMap_AddHintArrow(...)
 *     MiniMap_FillEntry(m, entry);                           into the interface's list, where its
 *                                                       component is
 *
 * Places are fine units of the map in use, a tile is 128.
 */
#include "ui/minimap_view.h"

#include <stdbool.h>
#include <stdint.h>

struct Minimap;
struct ToriDraw_Sprite;
struct UITreeEmitDesc;

/* What is drawn, of the map in use. */
struct MiniMapGround
{
    struct Minimap* lines; /* and its list of the tiles whose lines have changed */
    uint8_t const* flags;  /* World::tile_flags */
    int size;              /* tiles */
};

struct MiniMap
{
    struct MinimapView view; /* v3's: the flag, a tile of the map in use; MINIMAP_TOGGLE's word;
                                where it is on the canvas */
    struct MinimapDots marks;
    /* The cache's drawings of the things. */
    struct ToriDraw_Sprite** drawings;
    int drawing_count;

    uint32_t* shown; /* GameCore's sprite has them. NULL: none yet */
    bool outdated;   /* it is of another map */
    int west;        /* the tile of the map in use that is at its corner */
    int south;

    uint32_t* coming; /* NULL: none is */
    int coming_level;
    int column; /* those before it are drawn */

    int x; /* the middle */
    int z;
    struct MinimapRotation turned;
    int yaw;
};

void
MiniMap_Free(struct MiniMap* m); /* its parts */
/* The session has ended: no flag, no picture. */
void
MiniMap_Clear(struct MiniMap* m);
/* Takes them. */
void
MiniMap_SetDrawings(
    struct MiniMap* m,
    struct ToriDraw_Sprite** drawings,
    int count);

/* ---- the picture ---- */

void
MiniMap_BeginPicture(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int level);
/* True: there is more of it. */
bool
MiniMap_DrawPiece(
    struct MiniMap* m,
    struct MiniMapGround const* ground);
/* A tree, a rock, an altar. `coming`: over the picture that comes, when that has all its pieces;
 * else over the tiles that MiniMap_DrawChanged has just drawn of the one that is shown. */
struct MiniMapThing
{
    int drawing; /* which of MiniMap_SetDrawings */
    int x;
    int z;
    int level;
    int width;
    int length;
};
void
MiniMap_DrawThing(
    struct MiniMap const* m,
    struct MiniMapGround const* ground,
    struct MiniMapThing const* thing,
    bool coming);
/* The whole one, 4 pixels a tile: the caller's, and shown from now on, until the next is taken. */
uint32_t*
MiniMap_TakePicture(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int* out_width,
    int* out_height);
/* A wall or a door, as a line. */
struct MiniMapLine
{
    int shape;
    int angle;
    bool door; /* it is red */
};
/* On a tile of the map in use, on a floor of the cache's: `was` goes, `now` comes. NULL: there is
 * none. */
void
MiniMap_ChangeLine(
    struct MiniMapGround const* ground,
    int x,
    int z,
    int level,
    struct MiniMapLine const* was,
    struct MiniMapLine const* now);
/* The tiles where that was are drawn again, in both pictures, where they are: a renderer turns the
 * picture anew from its pixels each time. The things come behind them, and then
 * MiniMap_FinishChanges. False: they are too many, and the picture is to be made anew. */
bool
MiniMap_DrawChanged(
    struct MiniMap* m,
    struct MiniMapGround const* ground);
void
MiniMap_FinishChanges(struct MiniMapGround const* ground);
/* Of the picture that is shown or comes. -1: neither. */
int
MiniMap_Level(struct MiniMap const* m);

/* ---- what the server says ---- */

/* Another map is in use: its corner is so many tiles further. The flag stays where it is in the
 * world. */
void
MiniMap_Shift(
    struct MiniMap* m,
    int tiles_x,
    int tiles_z,
    int size);
bool
MiniMap_ShowsMap(struct MiniMap const* m); /* MINIMAP_TOGGLE */
bool
MiniMap_ShowsCompass(struct MiniMap const* m);

/* ---- a picture of the client ---- */

/* `x`, `z`: what is in the middle. `yaw`: the camera's. */
void
MiniMap_BeginMarks(
    struct MiniMap* m,
    int x,
    int z,
    int yaw);

struct MiniMapMark
{
    int sprite; /* Scene's id */
    int frame;
    int width;
    int height;
    int turn; /* clockwise */
};
/* Its middle is there. One that is too far away is left out. */
void
MiniMap_AddMark(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapMark const* mark);
/* The hint arrow: `mark` there; or, too far away for that, `edge` at the rim, turned to it.
 * `width`: of the map. */
void
MiniMap_AddHintArrow(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapMark const* mark,
    struct MiniMapMark const* edge,
    int width);
/* The player's own white square. */
void
MiniMap_AddPlayerMark(struct MiniMap* m);

/* The entry of the minimap's or the compass's component. `sprite`: Scene's id for the picture. */
void
MiniMap_FillEntry(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int sprite,
    struct UITreeEmitDesc* entry);

#endif
