#ifndef SHADEMAP_H
#define SHADEMAP_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

struct Shademap2
{
    /* A shade is 0..255 (the reference's byte levelShademap): 50 under a
     * wall, at most 30 under a sized loc, 127 at the scene edge. */
    uint8_t* map;
    int width;
    int height;
    int levels;
};

struct Shademap2*
shademap2_new(
    int tile_width,
    int tile_height,
    int levels);

void
shademap2_free(struct Shademap2* shademap);

/** One corner's shade, outright (deob rl4.method11046's `= 127`). */
void
shademap2_set(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int level,
    int shade);

bool
shademap2_in_bounds(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int level);

void
shademap2_set_wall_corner(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int orientation,
    int shade);

void
shademap2_set_wall(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int orientation,
    int shade);

void
shademap2_set_sized(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int size_x,
    int size_z,
    int shade);

int
shademap2_get(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel);

#endif
