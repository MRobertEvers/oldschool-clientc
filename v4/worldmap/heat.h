#ifndef V4_WORLDMAP_HEAT_H
#define V4_WORLDMAP_HEAT_H

/*
 * SET_HEATMAP_ENABLED: where the players are that this client knows, as colours in place of the
 * ground of the world map (rev-239 class691; v3: app_worldmap.c). Each is a round spot that fades,
 * spots add up, and a pixel without any is black. A part of WorldMap, which says when it is drawn
 * anew: at once if the map has moved, else once a second.
 */
#include <stdbool.h>
#include <stdint.h>

struct HeatPlace
{
    int box_width;
    int box_height;
    int middle_x; /* the tile in the middle of the box */
    int middle_y;
    int square_px; /* 64 tiles */
};

struct Heat
{
    bool is_on;
    bool is_drawn; /* `sprite` is of this place and step */
    struct HeatPlace place;
    uint64_t step; /* 20 ms each */
    int sprite;    /* 0: none yet */
    /* Drawn and not a sprite yet: ARGB, as large as the box. NULL: no. */
    uint32_t* pixels;
};

bool
Heat_IsStale(
    struct Heat const* h,
    struct HeatPlace const* place,
    uint64_t step);
struct HeatPoint
{
    int x; /* a tile of the map */
    int y;
};
/* Into h->pixels. */
void
Heat_Draw(
    struct Heat* h,
    struct HeatPlace const* place,
    uint64_t step,
    struct HeatPoint const* people,
    int count);
void
Heat_FreePixels(struct Heat* h);

#endif
