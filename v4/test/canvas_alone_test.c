/*
 * How large the canvas is, by the window and the settings: `make -C v4 test-canvas_alone`. The
 * module by itself. The sizes are what v3 makes of the same (platform/test/client_scale_test.c has
 * its rules); 765x503 is the gameframe, 42 the strip that scripts lay beside it.
 */
#include "canvas/canvas.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d, row %d: %s\n", __LINE__, g_row, #is);                            \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static int g_row;

static struct
{
    int window_width;
    int window_height;
    int density;
    int percent;
    bool points;
    bool fixed;
    enum ClientScaleFit fit;
    int most_height;
    /* ---- and so ---- */
    int width;
    int height;
    int shown;
    int asked_width; /* of the window, in points */
    int asked_height;
    int filled_width; /* by the renderer */
    int filled_height;
} const k_rows[] = {
    /* An ordinary display. */
    { 1920, 1080, 100, 100, true,  false, 0,                        0,   1920, 1080, 100, 807,  503,  1920, 1080 },
    { 1920, 1080, 100, 125, true,  false, 0,                        0,   1536, 864,  125, 1008, 628,  1920, 1080 },
    { 1920, 1080, 100, 150, true,  false, 0,                        0,   1280, 720,  150, 1210, 754,  1920, 1080 },
    { 1920, 1080, 100, 200, true,  false, 0,                        0,   960,  540,  200, 1614, 1006, 1920, 1080 },
    /* One with two pixels for a point: by points, and by pixels. */
    { 2000, 1400, 200, 100, true,  false, 0,                        0,   1000, 700,  100, 807,  503,  1000, 700  },
    { 2000, 1400, 200, 100, false, false, 0,                        0,   2000, 1400, 100, 404,  252,  2000, 1400 },
    { 2000, 1400, 200, 200, false, false, 0,                        0,   1000, 700,  200, 807,  503,  2000, 1400 },
    /* No room for the frame at 200: it is as large as fits. */
    { 1210, 754,  100, 200, true,  false, 0,                        0,   812,  506,  149, 1614, 1006, 1209, 754  },
    /* No buffer of more than 720 rows: 100 is of that. */
    { 1920, 1080, 100, 100, true,  false, 0,                        720, 1280, 720,  150, 807,  503,  1280, 720  },
    /* Fixed: the frame stays, the window grows. */
    { 807,  503,  100, 100, true,  true,  0,                        0,   807,  503,  100, 807,  503,  807,  503  },
    { 1008, 628,  100, 125, true,  true,  0,                        0,   807,  503,  125, 1008, 628,  1007, 628  },
    { 3228, 2012, 200, 200, true,  true,  0,                        0,   807,  503,  200, 1614, 1006, 1614, 1006 },
    /* Only whole multiples. */
    { 807,
     503,         100,
     150,                   true,
     true,                                CLIENT_SCALE_FIT_INTEGER,
     0,                                                                  807,
     503,                                                                            100,
     807,                                                                                       503,
     807,                                                                                                   503  },
};

int
main(void)
{
    enum
    {
        ROWS = (int)(sizeof(k_rows) / sizeof(k_rows[0]))
    };

    for( g_row = 0; g_row < ROWS; g_row++ )
    {
        struct CanvasConstraints const ask = {
            .window_width = k_rows[g_row].window_width,
            .window_height = k_rows[g_row].window_height,
            .density_percent = k_rows[g_row].density,
            .frame_width = 765,
            .frame_height = 503,
            .strip_width = 42,
            .fixed = k_rows[g_row].fixed,
            .percent = k_rows[g_row].percent,
            .percent_of_points = k_rows[g_row].points,
            .fit = k_rows[g_row].fit,
            .max_height = k_rows[g_row].most_height,
        };
        struct Canvas const canvas = Canvas_CalculateSize(&ask);
        struct ClientScalePresent const placed =
            Canvas_PlaceInWindow(&canvas, ask.window_width, ask.window_height);

        CHECK(canvas.width == k_rows[g_row].width);
        CHECK(canvas.height == k_rows[g_row].height);
        CHECK(canvas.actual_percent == k_rows[g_row].shown);
        CHECK(canvas.window_width == k_rows[g_row].asked_width);
        CHECK(canvas.window_height == k_rows[g_row].asked_height);
        CHECK(placed.render_w == k_rows[g_row].filled_width);
        CHECK(placed.render_h == k_rows[g_row].filled_height);
        CHECK(canvas.width >= 807 && canvas.height >= 503);
        CHECK(
            !canvas.lowered_to_fit ==
            (canvas.actual_percent >= ask.percent || canvas.rounded_to_whole));
        CHECK(canvas.rounded_to_whole == (ask.fit == CLIENT_SCALE_FIT_INTEGER));
        CHECK(canvas.lowered_to_max_size == (ask.max_height > 0));
    }
    printf("ok   %d windows and settings: canvas, window and buffer\n", ROWS);
    printf("canvas_alone_test: PASS\n");
    return 0;
}
