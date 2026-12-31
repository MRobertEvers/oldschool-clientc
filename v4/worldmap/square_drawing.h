#ifndef V4_WORLDMAP_SQUARE_DRAWING_H
#define V4_WORLDMAP_SQUARE_DRAWING_H

/*
 * worldmap/ alone: how one square of the world map is drawn, 64 x 64 tiles, north up. As v3 draws
 * it (game/rs_worldmap_render.c, worldmap_bake_region), but some columns at a time.
 *
 *     SquareDrawing_Begin(d, tiles, scale, background);
 *     while( SquareDrawing_NextMissingFloor(d, &overlay, &id) )
 *         SquareDrawing_SetFloorColour(d, overlay, id, rgb);
 *     do                                              a piece
 *         while( (id = SquareDrawing_NextMissingLoc(d)) >= 0 )
 *             SquareDrawing_AddLocType(d, &loc);
 *     while( SquareDrawing_DrawColumns(d, drawings, count) );
 */
#include <stdbool.h>
#include <stdint.h>

struct RSCache_WorldMapGeography;
struct ToriDraw_Sprite;

enum
{
    SQUARE_TILES = 64,
    SQUARE_NO_COLOUR = -1 /* of a floor: the background is seen */
};

/* On a tile stands a loc that the map marks with an icon: a bank, an altar. */
struct SquareMark
{
    uint16_t element;
    uint8_t x; /* tiles, from the south-west corner */
    uint8_t y;
};

/* What the map must know of a loc. */
struct WorldMapLoc
{
    int element;      /* that marks it. -1: none */
    int sprite_index; /* which of the cache's trees and rocks it is drawn as. -1: none */
    int size_x;
    int size_z;
    bool is_door; /* its line is red */
};

/* By the number of a floor. */
struct FloorColours
{
    int* rgb;
    int count;
};

struct SquareDrawing
{
    struct RSCache_WorldMapGeography const* tiles; /* lent. NULL: none is drawn */
    int scale;                                     /* pixels a tile */
    int background;
    uint32_t* pixels; /* for one square after another */
    int pixels_cap;
    struct SquareMark* marks;
    int mark_count;
    int mark_cap;
    /* They are good for every square. */
    struct FloorColours underlays;
    struct FloorColours overlays;
    /* What is done: of the floors that are asked for, and of the pieces that are drawn. */
    int next_floor;
    int plane;
    bool draws_locs;
    int column;
    /* Of the piece that is drawn next, in the order in which they are asked for. */
    struct WorldMapLoc* locs;
    int loc_count;
    int loc_cap;
};

/* Starts to draw this square. */
void
SquareDrawing_Begin(
    struct SquareDrawing* d,
    struct RSCache_WorldMapGeography const* tiles,
    int scale,
    int background);
void
SquareDrawing_Free(struct SquareDrawing* d); /* its parts */
/* The next floor whose colour is not known: underlays first, then the overlays of each plane.
 * False: all are known. */
bool
SquareDrawing_NextMissingFloor(
    struct SquareDrawing* d,
    bool* overlay,
    int* id);
/* `rgb`, or SQUARE_NO_COLOUR. */
void
SquareDrawing_SetFloorColour(
    struct SquareDrawing* d,
    bool overlay,
    int id,
    int rgb);
/* The next loc whose type is needed for the columns drawn next. -1: all are there. */
int
SquareDrawing_NextMissingLoc(struct SquareDrawing const* d);
void
SquareDrawing_AddLocType(
    struct SquareDrawing* d,
    struct WorldMapLoc const* loc);
/* Draws the next columns: the floors of all planes first, then the locs. `drawings`: the cache's
 * sprites of trees and rocks. False: that was the last. */
bool
SquareDrawing_DrawColumns(
    struct SquareDrawing* d,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count);

#endif
