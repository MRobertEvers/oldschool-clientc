/*
 * What plugins draw, without a plugin: `make -C v4 test-plugindrawing_alone`. Lines and polygons,
 * where a point and a model of the world are on the canvas, and an image that is made smaller.
 */
#include "mem/torirs_mem.h"
#include "plugindrawing/drawing.h"
#include "plugindrawing/image_sizes.h"
#include "plugindrawing/outlines.h"
#include "toridraw.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static void
draws_lines_and_polygons(void)
{
    static int const xs[4] = { 0, 10, 10, 0 };
    static int const ys[4] = { 0, 0, 10, 10 };
    struct PluginDrawing d = { 0 };

    CHECK(PluginDrawing_AddLine(&d, 5, 9, 1, 2, 0x123456, 3) == 1);
    CHECK(d.items[0].x == 1 && d.items[0].y == 2 && d.items[0].w == 4 && d.items[0].h == 7);
    CHECK(PluginDrawing_AddRect(&d, 1, 2, 3, 4, 0x123456, 200) == 1);
    CHECK(PluginDrawing_AddRect(&d, 1, 2, 3, 4, 0x123456, 0) == 4); /* its border: lines */
    CHECK(PluginDrawing_AddPolygon(&d, xs, ys, 4, 1, 255, 2, 1) == 6 + 4);
    CHECK(d.count == 1 + 1 + 4 + 6 + 4);
    PluginDrawing_Free(&d);
}

/* The camera looks north, level with the ground, from the south of (X, Z). */
enum
{
    X = 54 * 128,
    Z = 50 * 128,
    DISTANCE = 1024,
    LEFT = 4,
    TOP = 4,
    WIDTH = 512,
    HEIGHT = 334
};
static struct PluginProjection const k_projection = {
    .camera = { .projection_scale = 512 },
    .eye = { .x = X, .y = 0, .z = Z - DISTANCE },
    .x = LEFT,
    .y = TOP,
    .width = WIDTH,
    .height = HEIGHT,
};

static void
finds_a_point_on_the_canvas(void)
{
    int x;
    int y;

    CHECK(PluginProjection_FindPoint(&k_projection, X, Z, 0, &x, &y));
    CHECK(x == LEFT + WIDTH / 2 && y == TOP + HEIGHT / 2);
    CHECK(PluginProjection_FindPoint(&k_projection, X + 128, Z, -64, &x, &y));
    CHECK(x == LEFT + WIDTH / 2 + 64 && y == TOP + HEIGHT / 2 - 32);
    CHECK(!PluginProjection_FindPoint(&k_projection, X, Z - 2 * DISTANCE, 0, &x, &y));
    CHECK(!PluginProjection_FindPoint(&k_projection, 100, Z, 0, &x, &y)); /* no ground there */
}

static bool
is_corner(
    int const* xs,
    int const* ys,
    int count,
    int x,
    int y)
{
    for( int i = 0; i < count; i++ )
        if( xs[i] == x && ys[i] == y )
            return true;
    return false;
}

static void
finds_the_outline_of_a_model(void)
{
    /* A square, 128 wide and 128 high, that faces the camera, and a vertex in its middle. */
    vertexint_t vx[5] = { -64, 64, 64, -64, 0 };
    vertexint_t vy[5] = { 0, 0, -128, -128, -64 };
    vertexint_t vz[5] = { 0 };
    struct ToriDraw_Model model = {
        .vertex_count = 5, .vertices_x = vx, .vertices_y = vy, .vertices_z = vz
    };
    struct ToriDraw_ModelHandle const handle = { .kind = TORIDRAWMK_MODEL,
                                                 .u.model.model = &model };
    struct ToriDraw_Position place = { .x = X, .z = Z };
    int const middle_x = LEFT + WIDTH / 2;
    int const middle_y = TOP + HEIGHT / 2;
    int xs[PLUGIN_OUTLINE_POINTS];
    int ys[PLUGIN_OUTLINE_POINTS];
    int count = PluginOutline_FindRoundModel(&k_projection, handle, &place, xs, ys);

    CHECK(count == 4);
    CHECK(is_corner(xs, ys, count, middle_x - 32, middle_y));
    CHECK(is_corner(xs, ys, count, middle_x + 32, middle_y - 64));
    CHECK(PluginOutline_MeasureHeight(handle) == 128);
    CHECK(PluginOutline_FindRoundBox(&k_projection, handle, &place, xs, ys) == 0); /* no bounds */

    ToriDraw_ModelSetBoundsCylinder(&model);
    CHECK(PluginOutline_FindRoundBox(&k_projection, handle, &place, xs, ys) >= 4);
    place.z = Z - 2 * DISTANCE; /* behind the camera */
    CHECK(PluginOutline_FindRoundModel(&k_projection, handle, &place, xs, ys) == 0);
    CHECK(PluginOutline_FindRoundBox(&k_projection, handle, &place, xs, ys) == 0);
}

static void
makes_an_image_smaller(void)
{
    static uint32_t const from[8] = { 0xff000000, 0xff000002, 0x10101010, 0x10101010,
                                      0xff000004, 0xff000006, 0x10101010, 0x10101010 };
    uint32_t to[2];
    int width;
    int height;

    PluginImage_CalculateFit(4, 2, 2, 100, &width, &height);
    CHECK(width == 2 && height == 1);
    PluginImage_ShrinkPixels(from, 4, 2, to, width, height);
    CHECK(to[0] == 0xff000003 && to[1] == 0x10101010);
    PluginImage_CalculateFit(4, 2, 100, 100, &width, &height); /* never larger */
    CHECK(width == 4 && height == 2);
    PluginImage_CalculateFit(1000, 1, 10, 10, &width, &height);
    CHECK(width == 10 && height == 1);
}

int
main(void)
{
    ToriDraw_Init();
    draws_lines_and_polygons();
    finds_a_point_on_the_canvas();
    finds_the_outline_of_a_model();
    makes_an_image_smaller();
    printf("plugindrawing_alone: PASS\n");
    return 0;
}
