#ifndef V4_WORLDMAP_SQUARE_H
#define V4_WORLDMAP_SQUARE_H

/* worldmap/ alone: how one square of the world map is drawn, 64 x 64 tiles, north up. As v3 draws
 * it (game/rs_worldmap_render.c, worldmap_bake_region), but some columns at a time. */
#include <stdbool.h>
#include <stdint.h>

struct CacheProvider;
struct RSCache_WorldMapGeography;
struct ToriDraw_Sprite;

enum
{
    SQUARE_TILES = 64
};

/* On a tile stands a loc that the map marks with an icon: a bank, an altar. */
struct SquareMark
{
    uint16_t element;
    uint8_t x; /* tiles, from the south-west corner */
    uint8_t y;
};

struct SquareDrawing
{
    struct CacheProvider* provider;
    struct RSCache_WorldMapGeography const* of; /* NULL: the cache has nothing there */
    int background;
    int scale;        /* pixels a tile */
    uint32_t* pixels; /* TORIDRAW_MALLOC: they become a sprite's */
    struct SquareMark* marks;
    int mark_count;
    int mark_cap;
    /* What is done: of the floors that are asked for, and of the pieces that are drawn. */
    int floor;
    int asked_kind; /* the last that was asked for: what the cache has not is asked for once */
    int asked_id;
    int plane;
    bool things;
    int column;
};

/* `of` is there. The locs of a piece are asked of Configs before it: Square_NextLoc. */
void
Square_Begin(struct SquareDrawing* d);
void
Square_Forget(struct SquareDrawing* d); /* its parts */
/* Of the piece that is drawn next, from `at` 0 on. -1: no more. */
int
Square_NextLoc(
    struct SquareDrawing const* d,
    int* at);
/* `drawings`: the cache's trees and rocks, by a loc's map_scene_id. False: that was the last
 * piece. */
bool
Square_DrawPiece(
    struct SquareDrawing* d,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count);

#endif
