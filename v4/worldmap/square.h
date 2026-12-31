#ifndef V4_WORLDMAP_SQUARE_H
#define V4_WORLDMAP_SQUARE_H

/*
 * worldmap/ alone: how one square of the world map is drawn, 64 x 64 tiles, north up. As v3 draws
 * it (game/rs_worldmap_render.c, worldmap_bake_region), but some columns at a time.
 *
 *     Square_Begin(d, tiles, scale, background);
 *     while( Square_NextFloor(d, &overlay, &id) )
 *         Square_SetFloor(d, overlay, id, rgb);
 *     do                                              a piece
 *         while( (id = Square_NextLoc(d)) >= 0 )
 *             Square_AddLoc(d, &loc);
 *     while( Square_DrawPiece(d, drawings, count) );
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
    int element; /* that marks it. -1: none */
    int drawing; /* which of the cache's trees and rocks it is drawn as. -1: none */
    int size_x;
    int size_z;
    bool door; /* its line is red */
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
    int floor;
    int plane;
    bool things;
    int column;
    /* Of the piece that is drawn next, in the order in which they are asked for. */
    struct WorldMapLoc* locs;
    int loc_count;
    int loc_cap;
};

void
Square_Begin(
    struct SquareDrawing* d,
    struct RSCache_WorldMapGeography const* tiles,
    int scale,
    int background);
void
Square_Free(struct SquareDrawing* d); /* its parts */
/* A floor whose colour is not known. False: all are. */
bool
Square_NextFloor(
    struct SquareDrawing* d,
    bool* overlay,
    int* id);
/* `rgb`, or SQUARE_NO_COLOUR. */
void
Square_SetFloor(
    struct SquareDrawing* d,
    bool overlay,
    int id,
    int rgb);
/* The next loc of the piece that is drawn next. -1: all are there. */
int
Square_NextLoc(struct SquareDrawing const* d);
void
Square_AddLoc(
    struct SquareDrawing* d,
    struct WorldMapLoc const* loc);
/* `drawings`: the cache's trees and rocks. False: that was the last piece. */
bool
Square_DrawPiece(
    struct SquareDrawing* d,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count);

#endif
