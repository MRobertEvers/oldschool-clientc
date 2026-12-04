#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "world_decode_tile.h"

#include "toridraw_model.h"
#include "toridraw_types.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OVERLAY_HSL_LIGHTNESS_ONLY -1
#define OVERLAY_HSL_TRANSPARENT -2
#define UNDERLAY_HSL_NONE -1

enum VertexType
{
    VERTEX_TYPE_SW = 1,
    VERTEX_TYPE_SOUTHEDGE_MIDDLE = 2,
    VERTEX_TYPE_SE = 3,
    VERTEX_TYPE_EASTEDGE_MIDDLE = 4,
    VERTEX_TYPE_NE = 5,
    VERTEX_TYPE_NORTHEDGE_MIDDLE = 6,
    VERTEX_TYPE_NW = 7,
    VERTEX_TYPE_WESTEDGE_MIDDLE = 8,
    VERTEX_TYPE_SOUTH_QUARTER_MIDLINE = 9,
    VERTEX_TYPE_EAST_QUARTER_MIDLINE = 10,
    VERTEX_TYPE_NORTH_QUARTER_MIDLINE = 11,
    VERTEX_TYPE_WEST_QUARTER_MIDLINE = 12,
    VERTEX_TYPE_SW_QUARTER_CENTER = 13,
    VERTEX_TYPE_SE_QUARTER_CENTER = 14,
    VERTEX_TYPE_NE_QUARTER_CENTER = 15,
    VERTEX_TYPE_NW_QUARTER_CENTER = 16,
};

/**
 * These specify the subtile position on the x-z plane for the tile vertices.
 */
static int g_tile_shape_vertex_types[15][6] = {
    { 1, 3, 5, 7 },
    { 1, 3, 5, 7 }, // PLAIN_SHAPE
    { 1, 3, 5, 7 }, // DIAGONAL_SHAPE
    { 1, 3, 5, 7, 6 }, // LEFT_SEMI_DIAGONAL_SMALL_SHAPE
    { 1, 3, 5, 7, 6 }, // RIGHT_SEMI_DIAGONAL_SMALL_SHAPE
    { 1, 3, 5, 7, 6 }, // LEFT_SEMI_DIAGONAL_BIG_SHAPE
    { 1, 3, 5, 7, 6 }, // RIGHT_SEMI_DIAGONAL_BIG_SHAPE
    { 1, 3, 5, 7, 2, 6 }, // HALF_SQUARE_SHAPE
    { 1, 3, 5, 7, 2, 8 }, // CORNER_SMALL_SHAPE
    { 1, 3, 5, 7, 2, 8 }, // CORNER_BIG_SHAPE
    { 1, 3, 5, 7, 11, 12 }, // FAN_SMALL_SHAPE
    { 1, 3, 5, 7, 11, 12 }, // FAN_BIG_SHAPE
    { 1, 3, 5, 7, 13, 14 }  // TRAPEZIUM_SHAPE
};

static int g_tile_shape_vertex_types_lengths[15] = {
    4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6,
};

static int g_tile_shape_faces[15][25] = {
    { 0, 1, 2, 3, 0, 0, 1, 3 },
    { 1, 1, 2, 3, 1, 0, 1, 3 },
    { 0, 1, 2, 3, 1, 0, 1, 3 },
    { 0, 0, 1, 2, 0, 0, 2, 4, 1, 0, 4, 3 },
    { 0, 0, 1, 4, 0, 0, 4, 3, 1, 1, 2, 4 },
    { 0, 0, 4, 3, 1, 0, 1, 2, 1, 0, 2, 4 },
    { 0, 1, 2, 4, 1, 0, 1, 4, 1, 0, 4, 3 },
    { 0, 4, 1, 2, 0, 4, 2, 5, 1, 0, 4, 5, 1, 0, 5, 3 },
    { 0, 4, 1, 2, 0, 4, 2, 3, 0, 4, 3, 5, 1, 0, 4, 5 },
    { 0, 0, 4, 5, 1, 4, 1, 2, 1, 4, 2, 3, 1, 4, 3, 5 },
    { 0, 0, 1, 5, 0, 1, 4, 5, 0, 1, 2, 4, 1, 0, 5, 3, 1, 5, 4, 3, 1, 4, 2, 3 },
    { 1, 0, 1, 5, 1, 1, 4, 5, 1, 1, 2, 4, 0, 0, 5, 3, 0, 5, 4, 3, 0, 4, 2, 3 },
    { 1, 0, 5, 4, 1, 0, 1, 5, 0, 0, 4, 3, 0, 4, 5, 3, 0, 5, 2, 3, 0, 1, 2, 5 },
};

static int g_tile_shape_face_counts[15] = {
    8, 8, 8, 12, 12, 12, 12, 16, 16, 16, 24, 24, 24,
};

/* The shape tables above bound both: six vertices and six faces. Scratch
 * arrays of this size live on the stack rather than costing a malloc a tile. */
#define TILE_MAX_VERTICES 8
#define TILE_MAX_FACES 8

/* Every array the tile block carves is two bytes wide, which is what lets the
 * face and colour slices sit end to end with no padding. A width change breaks
 * this build rather than the alignment. */
#define TORIDRAW_TILE_ARRAYS_ARE_ALL_2_BYTES_CHECK                                                 \
    _Static_assert(                                                                                \
        sizeof(vertexint_t) == 2 && sizeof(faceint_t) == 2 && sizeof(hsl16_t) == 2,                \
        "the tile array block assumes 2-byte vertex, face and colour elements")

/*
 * The three vertex slices are the exception: the NEON projection kernels
 * (projection.perspective.prepared.neon32.impl.h) read them with
 * `vld1.16 {d}, [r:64]` -- an 8-byte alignment qualifier, taken from
 * __builtin_assume_aligned(p, 8) on the promise that every vertex array was
 * malloc'd. So each vertex slice is rounded up to four shorts: a four-vertex
 * tile pads nothing, a five- or six-vertex tile pads to eight. Without this
 * the second and third slices of a five-vertex tile sit at bytes 10 and 20 and
 * the kernel dies with SIGBUS (BUS_ADRALN) on a phone whose kernel signals
 * alignment traps -- measured on the XT1060, 2026-09-03.
 */
#define TILE_BLOCK_VERTEX_SLICE_SHORTS(n) (((size_t)(n) + 3u) & ~(size_t)3u)

#define TILE_SIZE 128
#define LEVEL_HEIGHT 240
#define INVALID_HSL_COLOR 12345678

/* TORIRS_NO_TILE_BLOCK=1 goes back to one malloc per array -- the A/B the
 * block was measured with. Read once, before a worker thread builds
 * (world_decode_tile_prepare). */
static int g_tile_block_off = -1;

static int
world_decode_tile_block_off(void)
{
    if( g_tile_block_off < 0 )
        g_tile_block_off = getenv("TORIRS_NO_TILE_BLOCK") != NULL;
    return g_tile_block_off;
}

void
world_decode_tile_prepare(void)
{
    (void)world_decode_tile_block_off();
}

static void
tile_calculate_bounds_cylinder(
    struct ToriDraw_BoundsCylinder* bounds_cylinder,
    int num_vertices,
    vertexint_t* vertex_x,
    vertexint_t* vertex_y,
    vertexint_t* vertex_z)
{
    memset(bounds_cylinder, 0, sizeof(struct ToriDraw_BoundsCylinder));

    int min_y = INT_MAX;
    int max_y = INT_MIN;
    int radius_squared = 0;

    for( int i = 0; i < num_vertices; i++ )
    {
        int x = (int)vertex_x[i];
        int y = (int)vertex_y[i];
        int z = (int)vertex_z[i];
        if( y < min_y )
            min_y = y;
        if( y > max_y )
            max_y = y;
        int radius_squared_vertex = x * x + z * z;
        if( radius_squared_vertex > radius_squared )
            radius_squared = radius_squared_vertex;
    }

    int center_to_bottom_edge = (int)sqrt(radius_squared + min_y * min_y) + 1;
    int center_to_top_edge = (int)sqrt(radius_squared + max_y * max_y) + 1;
    bounds_cylinder->center_to_bottom_edge = center_to_bottom_edge;
    bounds_cylinder->center_to_top_edge = center_to_top_edge;
    bounds_cylinder->min_y = min_y;
    bounds_cylinder->max_y = max_y;
    bounds_cylinder->radius = (int)sqrt(radius_squared);
    bounds_cylinder->min_z_depth_any_rotation =
        center_to_top_edge > center_to_bottom_edge ? center_to_top_edge : center_to_bottom_edge;
}

int
terrain_multiply_lightness(
    int hsl,
    int light)
{
    if( hsl == -1 )
        return INVALID_HSL_COLOR;

    light = ((hsl & 127) * light) >> 7;
    if( light < 2 )
        light = 2;
    else if( light > 126 )
        light = 126;

    return (hsl & 0xff80) + light;
}

// export function adjustOverlayLight(hsl: number, light: number) {
//     if (hsl === -2) {
//         return INVALID_HSL_COLOR;
//     } else if (hsl === -1) {
//         if (light < 2) {
//             light = 2;
//         } else if (light > 126) {
//             light = 126;
//         }

//         return light;
//     } else {
//         light = ((hsl & 127) * light) >> 7;
//         if (light < 2) {
//             light = 2;
//         } else if (light > 126) {
//             light = 126;
//         }

//         return (hsl & 0xff80) + light;
//     }
// }

int
terrain_adjust_lightness(
    int hsl,
    int light)
{
    if( hsl == -2 )
        return INVALID_HSL_COLOR;

    if( hsl == -1 )
    {
        if( light < 2 )
            light = 2;
        else if( light > 126 )
            light = 126;

        return light;
    }

    light = ((hsl & 127) * light) >> 7;
    if( light < 2 )
        light = 2;
    else if( light > 126 )
        light = 126;

    return (hsl & 0xff80) + light;
}

/*
 * A textured floor's corner drawn gouraud in low memory: the texture's colour
 * with its lightness scaled by the corner's light. `light` is what a textured
 * overlay's corner carries (its lightness, 2..126).
 *
 *   2004 (World.method93, divisor 160): (127 - c) * (hsl & 0x7F) / 160, where
 *     c is the corner the 2004 build stores for a textured tile, 127 - light;
 *   Old School (deob class112.method3919, divisor 128): (hsl & 0x7F) * c >> 7.
 *
 * Both are `light * (hsl & 0x7F) / divisor`, clamped to 2..126.
 */
int
terrain_lowmem_ground_colour(
    int hsl,
    int light,
    int divisor)
{
    int lightness;

    assert(divisor > 0);
    lightness = light * (hsl & 0x7F) / divisor;
    if( lightness < 2 )
        lightness = 2;
    else if( lightness > 126 )
        lightness = 126;
    return (hsl & 0xFF80) + lightness;
}

// export function mixHsl(hslA: number, hslB: number): number {
//     if (hslA === INVALID_HSL_COLOR || hslB === INVALID_HSL_COLOR) {
//         return INVALID_HSL_COLOR;
//     }
//     if (hslA === -1) {
//         return hslB;
//     } else if (hslB === -1) {
//         return hslA;
//     } else {
//         let hue = (hslA >> 10) & 0x3f;
//         let saturation = (hslA >> 7) & 0x7;
//         let lightness = hslA & 0x7f;

//         let hueB = (hslB >> 10) & 0x3f;
//         let saturationB = (hslB >> 7) & 0x7;
//         let lightnessB = hslB & 0x7f;

//         hue += hueB;
//         saturation += saturationB;
//         lightness += lightnessB;

//         hue >>= 1;
//         saturation >>= 1;
//         lightness >>= 1;

//         return (hue << 10) + (saturation << 7) + lightness;
//     }
// }

static int
mix_hsl(
    int hsl_a,
    int hsl_b)
{
    return (hsl_a + hsl_b) >> 1;
    if( hsl_a == INVALID_HSL_COLOR || hsl_b == INVALID_HSL_COLOR )
        return INVALID_HSL_COLOR;

    if( hsl_a == INVALID_HSL_COLOR )
        return hsl_b;
    else if( hsl_b == INVALID_HSL_COLOR )
        return hsl_a;

    int hue = (hsl_a >> 10) & 0x3f;
    int saturation = (hsl_a >> 7) & 0x7;
    int lightness = hsl_a & 0x7f;

    int hue_b = (hsl_b >> 10) & 0x3f;
    int saturation_b = (hsl_b >> 7) & 0x7;
    int lightness_b = hsl_b & 0x7f;

    hue += hue_b;
    saturation += saturation_b;
    lightness += lightness_b;

    hue >>= 1;
    saturation >>= 1;
    lightness >>= 1;

    return (hue << 10) + (saturation << 7) + lightness;
}

// /Users/matthewevers/Documents/git_repos/meteor-client/osrs/src/main/java/SceneTileModel.java
static struct ToriDraw_Model*
decode_tile(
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
    int overlay_hsl16,
    int ground_hsl16,
    int ground_light_divisor)
{
    // memset(tile, 0, sizeof(struct SceneTile));
    int tile_x = 0; // tile_coord_x * TILE_SIZE;
    int tile_z = 0; // tile_coord_z * TILE_SIZE;

    int* vertex_indices = g_tile_shape_vertex_types[shape];
    int vertex_count = g_tile_shape_vertex_types_lengths[shape];
    int face_count = g_tile_shape_face_counts[shape] / 4;

    /*
     * Every array this tile's model will own, carved out of ONE allocation.
     *
     * A tile is four to six vertices and two to six faces -- a hundred-odd
     * bytes -- and it used to arrive as thirteen mallocs. A scene is eleven
     * thousand tiles, so the allocator was called a hundred and forty thousand
     * times per rebuild, and again as many times to free them, to move about a
     * megabyte. The model carries the block and frees it in one call; see
     * ToriDraw_Model::arrays_block, which is also what forbids replacing or
     * growing any of these arrays afterwards.
     *
     * Every element type here is two bytes wide, so consecutive slices stay
     * 2-byte aligned without padding. The static assert is what keeps that
     * true if one of them ever changes width. The vertex slices alone are
     * padded to 8 bytes, for the NEON kernels' contract -- see
     * TILE_BLOCK_VERTEX_SLICE_SHORTS.
     */
    TORIDRAW_TILE_ARRAYS_ARE_ALL_2_BYTES_CHECK;
    int const textured = texture_id != -1;
    size_t const vertex_slice_shorts = TILE_BLOCK_VERTEX_SLICE_SHORTS(vertex_count);
    size_t const tile_block_shorts =
        vertex_slice_shorts * 3 +                       /* vertices x, y, z (8-byte slices) */
        (size_t)face_count * 3 +                        /* face indices a, b, c */
        (size_t)face_count * 3 +                        /* face colours a, b, c */
        (textured ? (size_t)face_count * 2 + 3 : 0);    /* textures, coords, p/m/n */
    int const tile_block_off = world_decode_tile_block_off();

    /* lib:toridraw: the block (or each array) is the tile model's, released by
     * ToriDraw_ModelFree with the model. */
    int16_t* tile_block = tile_block_off ? NULL
                                         : (int16_t*)TORIDRAW_MALLOC(tile_block_shorts * sizeof(int16_t));
    size_t tile_block_at = 0;
    assert(tile_block || tile_block_off);

#define TILE_BLOCK_TAKE(type, n)                                                                   \
    (tile_block ? (type*)(tile_block + tile_block_at)                                              \
                : (type*)TORIDRAW_MALLOC((size_t)(n) * sizeof(type)));         \
    tile_block_at += (size_t)(n)

    /* Taken at the padded width so each slice starts on an 8-byte boundary
     * (malloc gives the block's own start); the model still reads only
     * vertex_count of each. */
    vertexint_t* vertices_x = TILE_BLOCK_TAKE(vertexint_t, vertex_slice_shorts);
    vertexint_t* vertices_y = TILE_BLOCK_TAKE(vertexint_t, vertex_slice_shorts);
    vertexint_t* vertices_z = TILE_BLOCK_TAKE(vertexint_t, vertex_slice_shorts);
    assert(((uintptr_t)vertices_x & 7u) == 0);
    assert(((uintptr_t)vertices_y & 7u) == 0);
    assert(((uintptr_t)vertices_z & 7u) == 0);

    /*
     * Scratch, and it stays scratch: these three never reach the model, and a
     * tile's counts are bounded by the shape tables above (six of each), so
     * they cost nothing on the stack and three mallocs on the heap.
     */
    int underlay_colors_hsl[TILE_MAX_VERTICES];
    int overlay_colors_hsl[TILE_MAX_VERTICES];
    assert(vertex_count <= TILE_MAX_VERTICES);
    assert(face_count <= TILE_MAX_FACES);

    int underlay_hsl_sw = terrain_multiply_lightness(underlay_hsl16, light_sw);
    int underlay_hsl_se = terrain_multiply_lightness(underlay_hsl16, light_se);
    int underlay_hsl_ne = terrain_multiply_lightness(underlay_hsl16, light_ne);
    int underlay_hsl_nw = terrain_multiply_lightness(underlay_hsl16, light_nw);

    // Assumes the overlay hsl is simply lightness.
    // If overlay_hsl16 is -1, then these are just lightnesses.
    int overlay_hsl_sw = terrain_adjust_lightness(overlay_hsl16, light_sw);
    int overlay_hsl_se = terrain_adjust_lightness(overlay_hsl16, light_se);
    int overlay_hsl_ne = terrain_adjust_lightness(overlay_hsl16, light_ne);
    int overlay_hsl_nw = terrain_adjust_lightness(overlay_hsl16, light_nw);

    for( int i = 0; i < vertex_count; i++ )
    {
        int vertex_type = vertex_indices[i];
        if( (vertex_type & 1) == 0 && vertex_type <= 8 )
        {
            vertex_type = ((vertex_type - rotation - rotation - 1) & 7) + 1;
        }

        if( vertex_type > 8 && vertex_type <= 12 )
        {
            vertex_type = ((vertex_type - 9 - rotation) & 3) + 9;
        }

        if( vertex_type > 12 && vertex_type <= 16 )
        {
            vertex_type = ((vertex_type - 13 - rotation) & 3) + 13;
        }

        int vert_x = 0;
        int vert_z = 0;
        int vert_y = 0;
        int vert_underlay_color_hsl = underlay_hsl_sw;
        int vert_overlay_color_hsl = overlay_hsl_sw;

        if( vertex_type == 1 )
        {
            vert_x = tile_x;
            vert_z = tile_z;
            vert_y = height_sw;

            vert_underlay_color_hsl = underlay_hsl_sw;
            vert_overlay_color_hsl = overlay_hsl_sw;
        }
        else if( vertex_type == 2 )
        {
            vert_x = tile_x + TILE_SIZE / 2;
            vert_z = tile_z;
            vert_y = (height_se + height_sw) >> 1;
            // vert_y = height_sw;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_se, underlay_hsl_sw);
            vert_overlay_color_hsl = (overlay_hsl_se + overlay_hsl_sw) >> 1;
        }
        else if( vertex_type == 3 )
        {
            vert_x = tile_x + TILE_SIZE;
            vert_z = tile_z;
            vert_y = height_se;

            vert_underlay_color_hsl = underlay_hsl_se;
            vert_overlay_color_hsl = overlay_hsl_se;
        }
        else if( vertex_type == 4 )
        {
            vert_x = tile_x + TILE_SIZE;
            vert_z = tile_z + TILE_SIZE / 2;
            vert_y = (height_ne + height_se) >> 1;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_se, underlay_hsl_ne);
            vert_overlay_color_hsl = (overlay_hsl_ne + overlay_hsl_se) >> 1;
        }
        else if( vertex_type == 5 )
        {
            vert_x = tile_x + TILE_SIZE;
            vert_z = tile_z + TILE_SIZE;
            vert_y = height_ne;

            vert_underlay_color_hsl = underlay_hsl_ne;
            vert_overlay_color_hsl = overlay_hsl_ne;
        }
        else if( vertex_type == 6 )
        {
            vert_x = tile_x + TILE_SIZE / 2;
            vert_z = tile_z + TILE_SIZE;
            vert_y = (height_ne + height_nw) >> 1;
            // vert_y = height_sw;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_ne, underlay_hsl_nw);
            vert_overlay_color_hsl = (overlay_hsl_ne + overlay_hsl_nw) >> 1;
        }
        else if( vertex_type == 7 )
        {
            vert_x = tile_x;
            vert_z = tile_z + TILE_SIZE;
            vert_y = height_nw;

            vert_underlay_color_hsl = underlay_hsl_nw;
            vert_overlay_color_hsl = overlay_hsl_nw;
        }
        else if( vertex_type == 8 )
        {
            vert_x = tile_x;
            vert_z = tile_z + TILE_SIZE / 2;
            vert_y = (height_nw + height_sw) >> 1;
            // vert_y = height_sw;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_nw, underlay_hsl_sw);
            vert_overlay_color_hsl = (overlay_hsl_nw + overlay_hsl_sw) >> 1;
        }
        else if( vertex_type == 9 )
        {
            vert_x = tile_x + TILE_SIZE / 2;
            vert_z = tile_z + TILE_SIZE / 4;
            vert_y = (height_sw + height_se) >> 1;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_sw, underlay_hsl_se);
            vert_overlay_color_hsl = (overlay_hsl_sw + overlay_hsl_se) >> 1;
        }
        else if( vertex_type == 10 )
        {
            vert_x = tile_x + TILE_SIZE * 3 / 4;
            vert_z = tile_z + TILE_SIZE / 2;
            vert_y = (height_se + height_ne) >> 1;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_se, underlay_hsl_ne);
            vert_overlay_color_hsl = (overlay_hsl_se + overlay_hsl_ne) >> 1;
        }
        else if( vertex_type == 11 )
        {
            vert_x = tile_x + TILE_SIZE / 2;
            vert_z = tile_z + TILE_SIZE * 3 / 4;

            vert_y = (height_ne + height_nw) >> 1;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_ne, underlay_hsl_nw);
            vert_overlay_color_hsl = (overlay_hsl_ne + overlay_hsl_nw) >> 1;
        }
        else if( vertex_type == 12 )
        {
            vert_x = tile_x + TILE_SIZE / 4;
            vert_z = tile_z + TILE_SIZE / 2;
            vert_y = (height_nw + height_sw) >> 1;

            vert_underlay_color_hsl = mix_hsl(underlay_hsl_nw, underlay_hsl_sw);
            vert_overlay_color_hsl = (overlay_hsl_nw + overlay_hsl_sw) >> 1;
        }
        else if( vertex_type == 13 )
        {
            vert_x = tile_x + TILE_SIZE / 4;
            vert_z = tile_z + TILE_SIZE / 4;
            vert_y = height_sw;

            vert_underlay_color_hsl = underlay_hsl_sw;
            vert_overlay_color_hsl = overlay_hsl_sw;
        }
        else if( vertex_type == 14 )
        {
            vert_x = tile_x + TILE_SIZE * 3 / 4;
            vert_z = tile_z + TILE_SIZE / 4;
            vert_y = height_se;

            vert_underlay_color_hsl = underlay_hsl_se;
            vert_overlay_color_hsl = overlay_hsl_se;
        }
        else if( vertex_type == 15 )
        {
            vert_x = tile_x + TILE_SIZE * 3 / 4;
            vert_z = tile_z + TILE_SIZE * 3 / 4;
            vert_y = height_ne;

            vert_underlay_color_hsl = underlay_hsl_ne;
            vert_overlay_color_hsl = overlay_hsl_ne;
        }
        else
        {
            vert_x = tile_x + TILE_SIZE / 4;
            vert_z = tile_z + TILE_SIZE * 3 / 4;
            vert_y = height_nw;

            vert_underlay_color_hsl = underlay_hsl_nw;
            vert_overlay_color_hsl = overlay_hsl_nw;
        }

        // TODO: For the target level, subtract LEVEL_HEIGHT from the vertex y.
        vertices_x[i] = vert_x;
        vertices_y[i] = vert_y;
        vertices_z[i] = vert_z;

        underlay_colors_hsl[i] = vert_underlay_color_hsl;
        overlay_colors_hsl[i] = vert_overlay_color_hsl;
    }

    int* face_indices = g_tile_shape_faces[shape];

    faceint_t* faces_a = TILE_BLOCK_TAKE(faceint_t, face_count);
    faceint_t* faces_b = TILE_BLOCK_TAKE(faceint_t, face_count);
    faceint_t* faces_c = TILE_BLOCK_TAKE(faceint_t, face_count);

    int valid_faces[TILE_MAX_FACES];

    hsl16_t* face_colors_hsl_a = TILE_BLOCK_TAKE(hsl16_t, face_count);
    hsl16_t* face_colors_hsl_b = TILE_BLOCK_TAKE(hsl16_t, face_count);
    hsl16_t* face_colors_hsl_c = TILE_BLOCK_TAKE(hsl16_t, face_count);

    int* face_texture_ids = NULL;
    // int* face_texture_u_a = NULL;
    // int* face_texture_v_a = NULL;
    // int* face_texture_u_b = NULL;
    // int* face_texture_v_b = NULL;
    // int* face_texture_u_c = NULL;
    // int* face_texture_v_c = NULL;
    if( texture_id != -1 )
    {
        face_texture_ids = (int*)ToriMem_Alloc(ToriMem_Frame(), face_count * sizeof(int));

        //     face_texture_u_a = (int*)malloc(face_count * sizeof(int));
        //     face_texture_v_a = (int*)malloc(face_count * sizeof(int));
        //     face_texture_u_b = (int*)malloc(face_count * sizeof(int));
        //     face_texture_v_b = (int*)malloc(face_count * sizeof(int));
        //     face_texture_u_c = (int*)malloc(face_count * sizeof(int));
        //     face_texture_v_c = (int*)malloc(face_count * sizeof(int));
    }

    for( int i = 0; i < face_count; i++ )
    {
        bool is_overlay = face_indices[i * 4] == 1;
        int a = face_indices[i * 4 + 1];
        int b = face_indices[i * 4 + 2];
        int c = face_indices[i * 4 + 3];

        if( a < 4 )
            a = (a - rotation) & 3;

        if( b < 4 )
            b = (b - rotation) & 3;

        if( c < 4 )
            c = (c - rotation) & 3;

        faces_a[i] = a;
        faces_b[i] = b;
        faces_c[i] = c;

        int color_a;
        int color_b;
        int color_c;

        int face_texture_id = -1;
        if( is_overlay )
        {
            color_a = overlay_colors_hsl[a];
            color_b = overlay_colors_hsl[b];
            color_c = overlay_colors_hsl[c];
            /* Low memory: the texture's colour, lit by the corner's light
             * (world_decode_tile_untextured). The texture id is -1 here. */
            if( ground_hsl16 >= 0 )
            {
                color_a = terrain_lowmem_ground_colour(ground_hsl16, color_a, ground_light_divisor);
                color_b = terrain_lowmem_ground_colour(ground_hsl16, color_b, ground_light_divisor);
                color_c = terrain_lowmem_ground_colour(ground_hsl16, color_c, ground_light_divisor);
            }

            face_texture_id = texture_id;
            if( texture_id != -1 )
                face_texture_ids[i] = texture_id;
        }
        else
        {
            color_a = underlay_colors_hsl[a];
            color_b = underlay_colors_hsl[b];
            color_c = underlay_colors_hsl[c];

            face_texture_id = -1;
            if( texture_id != -1 )
                face_texture_ids[i] = -1;
        }

        face_colors_hsl_a[i] = (hsl16_t)(unsigned)(color_a & 0xffff);
        face_colors_hsl_b[i] = (hsl16_t)(unsigned)(color_b & 0xffff);
        face_colors_hsl_c[i] = (hsl16_t)(unsigned)(color_c & 0xffff);

        if( color_a == INVALID_HSL_COLOR && face_texture_id == -1 )
        {
            valid_faces[i] = 0;
            continue;
        }
        else if(
            color_a == INVALID_HSL_COLOR || color_b == INVALID_HSL_COLOR ||
            color_c == INVALID_HSL_COLOR )
        {
            valid_faces[i] = 0;
            continue;
        }
        else
            valid_faces[i] = 1;

        // int u0 = (vertex_x[a] - tile_x) / TILE_SIZE;
        // int v0 = (vertex_z[a] - tile_z) / TILE_SIZE;

        // int u1 = (vertex_x[b] - tile_x) / TILE_SIZE;
        // int v1 = (vertex_z[b] - tile_z) / TILE_SIZE;

        // int u2 = (vertex_x[c] - tile_x) / TILE_SIZE;
        // int v2 = (vertex_z[c] - tile_z) / TILE_SIZE;

        // if( texture_id != -1 )
        // {
        //     face_texture_u_a[i] = u0;
        //     face_texture_v_a[i] = v0;

        //     face_texture_u_b[i] = u1;
        //     face_texture_v_b[i] = v1;

        //     face_texture_u_c[i] = u2;
        //     face_texture_v_c[i] = v2;
        // }
    }

    struct ToriDraw_Model* td = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Model));
    assert(td);

    td->arrays_block = tile_block;

    td->vertex_count = vertex_count;
    td->vertices_x = vertices_x;
    td->vertices_y = vertices_y;
    td->vertices_z = vertices_z;

    td->face_count = face_count;
    td->face_indices_a = faces_a;
    td->face_indices_b = faces_b;
    td->face_indices_c = faces_c;

    for( int i = 0; i < face_count; i++ )
    {
        if( !valid_faces[i] )
            face_colors_hsl_c[i] = TORIDRAWHSL16_HIDDEN;
    }

    td->face_colors_a = face_colors_hsl_a;
    td->face_colors_b = face_colors_hsl_b;
    td->face_colors_c = face_colors_hsl_c;

    if( face_texture_ids )
    {
        td->face_textures = TILE_BLOCK_TAKE(faceint_t, face_count);
        for( int i = 0; i < face_count; i++ )
            td->face_textures[i] = (faceint_t)face_texture_ids[i];

        /* Tile overlay UVs use SW/SE/NW corners (vertices 0,1,3), not per-face corners. */
        td->textured_face_count = 1;
        td->textured_p_coordinate = TILE_BLOCK_TAKE(faceint_t, 1);
        td->textured_m_coordinate = TILE_BLOCK_TAKE(faceint_t, 1);
        td->textured_n_coordinate = TILE_BLOCK_TAKE(faceint_t, 1);
        td->face_texture_coords = TILE_BLOCK_TAKE(faceint_t, face_count);
        for( int i = 0; i < face_count; i++ )
            td->face_texture_coords[i] = 0;

        /* Scratch only: the ids live in td->face_textures now, which came out
         * of the tile block and dies with the model. The model does NOT own
         * this buffer, so nothing downstream will ever release it — a textured
         * tile leaked one of these on every rebuild, which is ~2,000 blocks per
         * world load and the single largest source of live blocks in a session
         * (macOS `leaks`: 207,643 unreachable blocks after 98 rebuilds). */
        ToriMem_Free(ToriMem_Frame(), face_texture_ids);
        face_texture_ids = NULL;
        td->textured_p_coordinate[0] = 0;
        td->textured_m_coordinate[0] = 1;
        td->textured_n_coordinate[0] = 3;

        /* A textured tile is drawn with the AFFINE texture kernels: the tile
         * lies nearly flat to the game camera, so the perspective divide the
         * stock kernels pay every eight pixels buys nothing a span-linear
         * walk does not already give. This is the one place that knows the
         * model is terrain, so this is where the policy is set; the raster
         * reads it per model (see TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES). */
        td->flags |= TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES;
    }

    /* Every tile is terrain, which only the rev-241 rasterizer reads: it
     * draws tiles down the client's tile path (no near clip, linear texture
     * spans, opaque pass only). See TORIDRAW_MODEL_FLAG_TERRAIN. */
    td->flags |= TORIDRAW_MODEL_FLAG_TERRAIN;

    /* Nothing else is set. This builds a ToriDraw_Model directly, so
     * `flags` is the RENDERER's word (TORIDRAW_MODEL_FLAG_*), not the ToriRS
     * decode bookkeeping this used to mirror: bit 0 there is
     * TORIDRAW_MODEL_FLAG_ZBUFFER, which routes the tile through the
     * depth-tested kernels, and bit 1 means nothing at all. Terrain is
     * painter-sorted like the rest of the scene. */

    /*
     * Shapes 0, 1 and 2 are the three that read { 1, 3, 5, 7 } vertices and
     * { (1,2,3), (0,1,3) } faces -- four corners, two triangles, identical
     * triples; only the underlay/overlay selector differs between them, and
     * that is spent above on colour. A census of a loaded Lumbridge square
     * says they are 94% of the tiles built, so the sort gets a kernel with
     * those triples resolved at compile time
     * (toridraw_face_sort_bitonic_radix_tile2_scalar), and this is the flag
     * that says the model is eligible for it.
     *
     * The rotation goes with it because the face loop above has already turned
     * the triples by it: a corner index a became (a - rotation) & 3, so the
     * kernel's shuffles have to be turned the same way. The other ten shapes
     * stay 0 and take the general path.
     */
    if( shape <= 2 )
    {
        assert(vertex_count == 4);
        assert(face_count == 2);
        assert(rotation >= 0 && rotation <= 3);
        td->tile_sort_kernel = (uint8_t)(1 + rotation);
    }

    tile_calculate_bounds_cylinder(
        &td->bounds_cylinder, vertex_count, vertices_x, vertices_y, vertices_z);
    td->has_bounds_cylinder = true;

    /* The block is exactly the slices that were taken from it. */
    assert(tile_block_at == tile_block_shorts);
    (void)tile_block_shorts;
#undef TILE_BLOCK_TAKE

    ToriDraw_ModelAssertPnmTextureInvariant(td);
    return td;
}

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
    int overlay_hsl16)
{
    return decode_tile(
        shape,
        rotation,
        texture_id,
        height_sw,
        height_se,
        height_ne,
        height_nw,
        light_sw,
        light_se,
        light_ne,
        light_nw,
        underlay_hsl16,
        overlay_hsl16,
        -1,
        0);
}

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
    int ground_light_divisor)
{
    assert(ground_hsl16 >= 0);
    assert(ground_hsl16 <= 0xFFFF);
    assert(ground_light_divisor > 0);
    /* The overlay as a textured one would be -- its corners carry only their
     * lightness (TERRAIN_OVERLAY_HSL_LIGHTNESS_ONLY) -- but with no texture,
     * and every overlay face recoloured from the ground colour. */
    return decode_tile(
        shape,
        rotation,
        -1,
        height_sw,
        height_se,
        height_ne,
        height_nw,
        light_sw,
        light_se,
        light_ne,
        light_nw,
        underlay_hsl16,
        TERRAIN_OVERLAY_HSL_LIGHTNESS_ONLY,
        ground_hsl16,
        ground_light_divisor);
}