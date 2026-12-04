#ifndef WORLD_DECODE_TILE_H
#define WORLD_DECODE_TILE_H

#include "toridraw_types.h"

#define TERRAIN_OVERLAY_HSL_LIGHTNESS_ONLY -1
#define TERRAIN_OVERLAY_HSL_TRANSPARENT -2
#define TERRAIN_UNDERLAY_HSL_NONE -1

int
terrain_multiply_lightness(
    int hsl,
    int light);

int
terrain_adjust_lightness(
    int hsl,
    int light);

/** A textured floor corner's low-memory colour: `hsl` with its lightness
 *  scaled by `light` / `divisor` and clamped to 2..126 (World.method93,
 *  divisor 160; deob class112.method3919, divisor 128). */
int
terrain_lowmem_ground_colour(
    int hsl,
    int light,
    int divisor);

/* Read the environment switch the decode caches (before a worker builds). */
void
world_decode_tile_prepare(void);

struct ToriDraw_Model*
world_decode_tile(
    int shape,
    int rotation,
    int texture_id,
    int height_sw,
    int height_se,
    int height_ne,
    int height_nw,
    int light_sw,
    int light_se,
    int light_ne,
    int light_nw,
    int underlay_hsl16,
    int overlay_hsl16);

/**
 * A textured tile as the low-memory mode draws it: no texture, every overlay
 * face gouraud in `ground_hsl16` lit by its corners
 * (terrain_lowmem_ground_colour with `ground_light_divisor`). The underlay is
 * as world_decode_tile's.
 */
struct ToriDraw_Model*
world_decode_tile_untextured(
    int shape,
    int rotation,
    int height_sw,
    int height_se,
    int height_ne,
    int height_nw,
    int light_sw,
    int light_se,
    int light_ne,
    int light_nw,
    int underlay_hsl16,
    int ground_hsl16,
    int ground_light_divisor);

#endif
