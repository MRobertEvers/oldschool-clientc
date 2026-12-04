#ifndef PAINTERS_TEST_PLANES_H
#define PAINTERS_TEST_PLANES_H

/* A standalone painter reads its terrain ids and ground heights from the
 * world's planes (painter_bind_terrain). Tests that build a painter without a
 * world bind these: no tile has a terrain mesh, the ground is flat. Sized for
 * the largest test scene. */

#include "painters/painters.h"

#include <assert.h>
#include <stdint.h>

#define PAINTERS_TEST_PLANES_MAX_SCENE 32
#define PAINTERS_TEST_PLANES_LEVELS 4

static int32_t g_painters_test_terrain
    [PAINTERS_TEST_PLANES_MAX_SCENE * PAINTERS_TEST_PLANES_MAX_SCENE * PAINTERS_TEST_PLANES_LEVELS];
static int16_t g_painters_test_heights
    [(PAINTERS_TEST_PLANES_MAX_SCENE + 1) * (PAINTERS_TEST_PLANES_MAX_SCENE + 1) *
     PAINTERS_TEST_PLANES_LEVELS];

static inline void
painters_test_bind_planes(
    struct Painter* painter,
    int scene)
{
    assert(painter);
    assert(scene > 0 && scene <= PAINTERS_TEST_PLANES_MAX_SCENE);
    for( int i = 0; i < (int)(sizeof(g_painters_test_terrain) / sizeof(g_painters_test_terrain[0])); i++ )
        g_painters_test_terrain[i] = -1;
    painter_bind_terrain(painter, g_painters_test_terrain, g_painters_test_heights, scene + 1, scene + 1);
}

/* One tile's painter state, copied out (the painter keeps no per-tile struct
 * a test could point at). */
static inline struct PaintersTileView
painters_test_tile(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel)
{
    struct PaintersTileView view;
    painter_tile_view(painter, sx, sz, slevel, &view);
    return view;
}

#endif
