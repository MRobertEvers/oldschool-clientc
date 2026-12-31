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
 *     MiniMap_BeginImage(m, &ground, level);     a new map, another floor: it asks for its
 *                                                  pieces. The old picture stays meanwhile
 *
 *     MiniMap_BeginDots(m, x, z, yaw);            every picture of the client
 *     answer the requests that take no time
 *     MiniMap_AddDot(...), MiniMap_AddIconDots(...), MiniMap_AddHintArrow(...)
 *     MiniMap_FillDrawEntry(m, entry);                 into the interface's list, where its
 *                                                      component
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
    struct Minimap* walls; /* and its list of the tiles whose lines have changed */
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
    MINIMAP_MAKE_SPRITE,    /* that has these pixels, and frees them: MiniMap_SetImage. Doors are
                               still drawn into them */
    MINIMAP_MEASURE_SPRITE, /* sprite, an icon's; in every picture until it is loaded:
                               MiniMap_SetIconSize */
    /* From here on it takes a piece of a frame, or something may have to be loaded first. */
    MINIMAP_DRAW_COLUMNS, /* some 0.1 ms: MiniMap_DrawColumns */
    MINIMAP_DRAW_LOCS,    /* the trees, rocks and altars of the map: MiniMap_DrawLoc for each, then
                               MiniMap_FinishImage */
    MINIMAP_FIND_ICON,    /* id, an element's number: MiniMap_SetIconSprite */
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
    struct MinimapDots dots;
    /* The cache's drawings of the things. */
    struct ToriDraw_Sprite** loc_sprites;
    int loc_sprite_count;

    int image_sprite;       /* the sprite that is shown. 0: none yet */
    int sprite_to_free;     /* one that is to be freed, or 0 */
    uint32_t* image_pixels; /* its pixels. NULL: none yet */
    bool image_is_old;      /* it is of another map */
    int image_tile_x;       /* the tile of the map in use that is at its corner */
    int image_tile_z;

    uint32_t* new_pixels; /* NULL: none is */
    int new_level;
    int new_width; /* tiles */
    int new_height;
    int next_column;      /* those before it are drawn */
    bool new_is_complete; /* the things are, too */

    struct MiniMapIcon* icons; /* of the map in use */
    int icon_count;
    int icon_cap;
    int icons_known;      /* so many of them are known */
    int icons_measured;   /* so many are asked for in this picture, */
    int icons_to_measure; /* of so many */

    int x; /* the middle */
    int z;
    struct MinimapRotation rotation;
    int yaw;
};

/* Frees everything that belongs to it. */
void
MiniMap_Free(struct MiniMap* m); /* its parts */
/* The session has ended: no flag, no picture, no icon. */
void
MiniMap_Reset(struct MiniMap* m);
/* The cache's small sprites for trees, rocks and altars. Takes them. */
void
MiniMap_SetLocSprites(
    struct MiniMap* m,
    struct ToriDraw_Sprite** drawings,
    int count);

/* ---- its requests, and the answers ---- */

/* The next thing GameCore has to do for the minimap; the same again until it is answered. False:
 * none. */
bool
MiniMap_NextRequest(
    struct MiniMap* m,
    struct MiniMapRequest* request);
/* The image of the new map as a sprite: shown from now on. */
void
MiniMap_SetImage(
    struct MiniMap* m,
    int sprite);
/* Size of the icon's sprite. 0 x 0: it is not loaded yet. */
void
MiniMap_SetIconSize(
    struct MiniMap* m,
    int width,
    int height);
/* The sprite for this map element. 0: it has none. */
void
MiniMap_SetIconSprite(
    struct MiniMap* m,
    int element,
    int sprite);

/* ---- the picture ---- */

/* Starts a new image of this map and level. */
void
MiniMap_BeginImage(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int level);

/* Draws the next few columns of tiles. */
void
MiniMap_DrawColumns(
    struct MiniMap* m,
    struct MiniMapGround const* ground);
/* A tree, a rock, an altar. `coming`: over the picture that comes, when that has all its pieces;
 * else over the tiles that MiniMap_DrawChangedTiles has just drawn of the one that is shown. */
struct MiniMapLoc
{
    int sprite_index; /* which of MiniMap_SetLocSprites */
    int x;
    int z;
    int level;
    int width;
    int length;
};

/* A tree, a rock, an altar. `coming`: into the new image, once all its tiles are drawn; else
 * over the tiles that MiniMap_DrawChangedTiles has just drawn into the current one. */
void
MiniMap_DrawLoc(
    struct MiniMap const* m,
    struct MiniMapGround const* ground,
    struct MiniMapLoc const* thing,
    bool coming);
/* Tiles and locs are drawn: the new image is complete. */
void
MiniMap_FinishImage(struct MiniMap* m);
/* A wall or a door, as a line. */
struct MiniMapWall
{
    int shape;
    int angle;
    bool is_door; /* it is red */
};
/* On this tile the wall `was` is replaced by `now`; NULL: none. */
void
MiniMap_ReplaceWall(
    struct MiniMapGround const* ground,
    int x,
    int z,
    int level,
    struct MiniMapWall const* was,
    struct MiniMapWall const* now);
/* Draws the changed tiles again, in the current and the new image. Then the caller draws the
 * locs on them, and calls MiniMap_ClearChangedTiles. False: too many have changed, a new image is
 * needed. */
bool
MiniMap_DrawChangedTiles(
    struct MiniMap* m,
    struct MiniMapGround const* ground);
void
MiniMap_ClearChangedTiles(struct MiniMapGround const* ground);
/* The level of the new or the current image. -1: neither. */
int
MiniMap_GetLevel(struct MiniMap const* m);

/* ---- what the server says ---- */

/* Another map is in use, whose corner is so many tiles further. The flag stays at its place in
 * the world. The icons have to be added again. */
void
MiniMap_MoveToMap(
    struct MiniMap* m,
    int tiles_x,
    int tiles_z,
    int size);
/* A loc with an icon (bank, altar) stands on this tile. `element` less than 0: it has none. */
void
MiniMap_AddIcon(
    struct MiniMap* m,
    int element,
    int x,
    int z,
    int level);
bool
MiniMap_IsMapVisible(struct MiniMap const* m); /* MINIMAP_TOGGLE */
bool
MiniMap_IsCompassVisible(struct MiniMap const* m);

/* ---- a picture of the client ---- */

/* Starts the dots and icons of this frame. `x`, `z`: the centre; `yaw`: the camera's. */
void
MiniMap_BeginDots(
    struct MiniMap* m,
    int x,
    int z,
    int yaw);

struct MiniMapDot
{
    int sprite; /* Scene's id */
    int frame;
    int width;
    int height;
    int rotation; /* clockwise */
};
/* A dot or icon at this position; left out if it is too far away. */
void
MiniMap_AddDot(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapDot const* mark);
/* The icons of this level that are loaded. */
void
MiniMap_AddIconDots(
    struct MiniMap* m,
    int level);
/* The hint arrow: `mark` at the place; if that is too far away, `edge` at the rim, pointing to
 * it. `width`: of the minimap. */
void
MiniMap_AddHintArrow(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapDot const* mark,
    struct MiniMapDot const* edge,
    int width);
/* The white square of the player. */
void
MiniMap_AddPlayerDot(struct MiniMap* m);

/* Where on the canvas a point is that lies so far from the middle, in fine units. False: it is not
 * on the round map, or that is not shown. */
bool
MiniMap_FindPoint(
    struct MiniMap const* m,
    int dx,
    int dz,
    int* canvas_x,
    int* canvas_y);

/* Fills in the draw list's entry of the minimap or the compass. */
void
MiniMap_FillDrawEntry(
    struct MiniMap* m,
    struct UITreeEmitDesc* entry);

#endif
