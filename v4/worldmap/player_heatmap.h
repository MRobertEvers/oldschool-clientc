#ifndef V4_WORLDMAP_PLAYER_HEATMAP_H
#define V4_WORLDMAP_PLAYER_HEATMAP_H

/*
 * SET_HEATMAP_ENABLED: where the players are that this client knows, as colours in place of the
 * ground of the world map (rev-239 class691; v3: app_worldmap.c). Each is a round spot that fades,
 * spots add up, and a pixel without any is black. A part of WorldMap, which says when it is drawn
 * anew: at once if the map has moved, else once a second.
 */
#include <stdbool.h>
#include <stdint.h>

struct HeatmapView
{
    int box_width;
    int box_height;
    int middle_x; /* the tile in the middle of the box */
    int middle_y;
    int square_px; /* 64 tiles */
};

struct Heatmap
{
    bool is_on;
    bool is_drawn; /* `sprite` is of this place and step */
    struct HeatmapView place;
    uint64_t step; /* 20 ms each */
    int sprite;    /* 0: none yet */
    /* Drawn and not a sprite yet: ARGB, as large as the box. NULL: no. */
    uint32_t* pixels;
};

/* The image is older than a second, or shows another section of the map. */
bool
Heatmap_IsStale(
    struct Heatmap const* h,
    struct HeatmapView const* place,
    uint64_t step);
struct HeatmapPoint
{
    int x; /* a tile of the map */
    int y;
};
/* Draws the image into `pixels`. */
void
Heatmap_DrawImage(
    struct Heatmap* h,
    struct HeatmapView const* place,
    uint64_t step,
    struct HeatmapPoint const* people,
    int count);
void
Heatmap_FreePixels(struct Heatmap* h);

#endif
