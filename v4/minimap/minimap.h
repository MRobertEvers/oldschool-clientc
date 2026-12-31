#ifndef V4_MINIMAP_H
#define V4_MINIMAP_H

/*
 * The round map: its picture of the map in use, what is marked on it, and what the server has said
 * of it. (v3 has the name struct Minimap for a map's lines and colours, world/map/minimap.h.)
 *
 * It reads no World and looks nothing up. What it needs it asks for, and GameCore answers. Sprites
 * are plain numbers here.
 *
 *     while( MiniMap_NextRequest(m, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 *     MiniMap_BeginPicture(m, &ground, level);     a new map, another floor: it asks for its
 *                                                  pieces. The old picture stays meanwhile
 *
 *     MiniMap_BeginMarks(m, x, z, yaw);            every picture of the client
 *     answer the requests that take no time
 *     MiniMap_AddMark(...), MiniMap_AddIconMarks(...), MiniMap_AddHintArrow(...)
 *     MiniMap_FillEntry(m, entry);                 into the interface's list, where its component
 *                                                  is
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

/* ---- what it asks for ----
 *
 * A request stays until it is answered; one without an answer is given once. */

enum MiniMapRequestKind
{
    /* These take no time. */
    MINIMAP_FREE_SPRITE,    /* sprite. No answer */
    MINIMAP_MAKE_SPRITE,    /* that has these pixels, and frees them: MiniMap_SetSprite. Doors are
                               still drawn into them */
    MINIMAP_MEASURE_SPRITE, /* sprite, an icon's; in every picture until it is loaded:
                               MiniMap_SetIconSize */
    /* From here on it takes a piece of a frame, or something may have to be loaded first. */
    MINIMAP_DRAW_PIECE,  /* some 0.1 ms: MiniMap_DrawPiece */
    MINIMAP_DRAW_THINGS, /* the trees, rocks and altars of the map: MiniMap_DrawThing for each, then
                            MiniMap_FinishPicture */
    MINIMAP_FIND_ICON,   /* id, an element's number: MiniMap_SetIcon */
};

struct MiniMapRequest
{
    enum MiniMapRequestKind kind;
    int id;
    int sprite;
    uint32_t* pixels; /* ARGB, of TORIDRAW_MALLOC */
    int width;
    int height;
};

/* On a tile stands a loc that the map marks with an icon: a bank, an altar. */
struct MiniMapIcon
{
    int element;
    int x; /* its tile */
    int z;
    int level;
    bool known;
    int sprite; /* 0: it has none */
    int width;  /* 0: its sprite is not loaded yet */
    int height;
};

struct MiniMap
{
    struct MinimapView view; /* v3's: the flag, a tile of the map in use; MINIMAP_TOGGLE's word;
                                where it is on the canvas */
    struct MinimapDots marks;
    /* The cache's drawings of the things. */
    struct ToriDraw_Sprite** drawings;
    int drawing_count;

    int picture;     /* the sprite that is shown. 0: none yet */
    int unused;      /* one that is to be freed, or 0 */
    uint32_t* shown; /* its pixels. NULL: none yet */
    bool outdated;   /* it is of another map */
    int west;        /* the tile of the map in use that is at its corner */
    int south;

    uint32_t* coming; /* NULL: none is */
    int coming_level;
    int coming_width; /* tiles */
    int coming_height;
    int column;    /* those before it are drawn */
    bool finished; /* the things are, too */

    struct MiniMapIcon* icons; /* of the map in use */
    int icon_count;
    int icon_cap;
    int found;      /* so many of them are known */
    int measured;   /* so many are asked for in this picture, */
    int to_measure; /* of so many */

    int x; /* the middle */
    int z;
    struct MinimapRotation turned;
    int yaw;
};

void
MiniMap_Free(struct MiniMap* m); /* its parts */
/* The session has ended: no flag, no picture, no icon. */
void
MiniMap_Clear(struct MiniMap* m);
/* Takes them. */
void
MiniMap_SetDrawings(
    struct MiniMap* m,
    struct ToriDraw_Sprite** drawings,
    int count);

/* ---- its requests, and the answers ---- */

/* False: nothing is missing. */
bool
MiniMap_NextRequest(
    struct MiniMap* m,
    struct MiniMapRequest* request);
/* It is shown from now on, until the next is whole. */
void
MiniMap_SetSprite(
    struct MiniMap* m,
    int sprite);
/* 0 x 0: it is not loaded yet. */
void
MiniMap_SetIconSize(
    struct MiniMap* m,
    int width,
    int height);
/* What the icon of this element is. `sprite` 0: it has none. */
void
MiniMap_SetIcon(
    struct MiniMap* m,
    int element,
    int sprite);

/* ---- the picture ---- */

void
MiniMap_BeginPicture(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int level);
void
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
/* All the things are drawn into the one that comes: it is whole. */
void
MiniMap_FinishPicture(struct MiniMap* m);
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
 * world. Its icons come with MiniMap_AddIcon. */
void
MiniMap_Shift(
    struct MiniMap* m,
    int tiles_x,
    int tiles_z,
    int size);
/* `element` less than 0: it has none. */
void
MiniMap_AddIcon(
    struct MiniMap* m,
    int element,
    int x,
    int z,
    int level);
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
/* The icons of this floor, as far as they are loaded. */
void
MiniMap_AddIconMarks(
    struct MiniMap* m,
    int level);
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

/* The entry of the minimap's or the compass's component. */
void
MiniMap_FillEntry(
    struct MiniMap* m,
    struct UITreeEmitDesc* entry);

#endif
