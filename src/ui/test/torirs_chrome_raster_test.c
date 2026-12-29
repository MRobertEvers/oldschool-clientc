/*
 * The picture painter for platforms without antialiased drawing
 * (ui/torirs_chrome_raster.c). On macOS it is also held against the Core
 * Graphics executor, which is the look every executor has to match.
 *
 * chrome_raster_test <file.ppm> writes what it painted.
 */

#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_picture.h"
#include "ui/torirs_chrome_raster.h"
#include "ui/uitree_debug_overlay.h"

#if defined(__APPLE__)
#include "platform/platform_macos_chrome.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 320
#define H 260
#define GUARD 0xFF010203u

static int g_fail;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                  \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

static uint32_t g_px[W * H];

static void
paint(struct ToriRSChromeRaster* raster, struct ToriRSChromePaint const* picture)
{
    for( int i = 0; i < W * H; i++ )
        g_px[i] = GUARD;
    ToriRSChromeRaster_Paint(raster, picture->words, picture->count, g_px, W, H);
}

/** Every pixel outside the box is as it was. */
static int
only_inside(int x, int y, int w, int h)
{
    for( int py = 0; py < H; py++ )
        for( int px = 0; px < W; px++ )
            if( (px < x || py < y || px >= x + w || py >= y + h) && g_px[py * W + px] != GUARD )
                return 0;
    return 1;
}

static void
test_shapes(struct ToriRSChromeRaster* raster)
{
    struct ToriRSChromePaint p = { 0 };

    /* A round box: full in the middle and on its sides, empty at a corner, and
     * the same seen from all four. */
    ToriRSChromePaint_Fill(&p, 10, 20, 60, 40, 12, 0xFFA0B0C0u);
    paint(raster, &p);
    CHECK(only_inside(10, 20, 60, 40));
    CHECK(g_px[40 * W + 40] == 0xFFA0B0C0u);
    CHECK(g_px[40 * W + 10] == 0xFFA0B0C0u && g_px[20 * W + 40] == 0xFFA0B0C0u);
    CHECK(g_px[20 * W + 10] == GUARD);
    for( int y = 0; y < 20; y++ )
        for( int x = 0; x < 30; x++ )
        {
            uint32_t const at = g_px[(20 + y) * W + 10 + x];

            CHECK(at == g_px[(20 + y) * W + 69 - x]);
            CHECK(at == g_px[(59 - y) * W + 10 + x]);
        }

    /* A radius larger than the box is a circle, not a fault. */
    ToriRSChromePaint_Begin(&p);
    ToriRSChromePaint_Fill(&p, 5, 5, 7, 7, 40, 0xFFFFFFFFu);
    paint(raster, &p);
    CHECK(only_inside(5, 5, 7, 7) && g_px[8 * W + 8] == 0xFFFFFFFFu);

    /* A stroke is drawn inside its box and leaves the middle alone. */
    ToriRSChromePaint_Begin(&p);
    ToriRSChromePaint_Stroke(&p, 10, 20, 60, 40, 8, 2, 0xFF00FF00u);
    paint(raster, &p);
    CHECK(only_inside(10, 20, 60, 40));
    CHECK(g_px[40 * W + 10] == 0xFF00FF00u && g_px[40 * W + 11] == 0xFF00FF00u);
    CHECK(g_px[40 * W + 12] == GUARD && g_px[40 * W + 69] == 0xFF00FF00u);

    /* Half of white over the guard. */
    ToriRSChromePaint_Begin(&p);
    ToriRSChromePaint_Fill(&p, 0, 0, 4, 4, 0, 0x80FFFFFFu);
    paint(raster, &p);
    CHECK(g_px[0] == 0xFF808181u);
    ToriRSChromePaint_Free(&p);
}

static void
test_clip(struct ToriRSChromeRaster* raster)
{
    static uint32_t const px[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0x00FFFFFFu };
    struct ToriRSChromeImage const image = { 7, 2, 2, px };
    struct ToriRSChromePaint p = { 0 };

    ToriRSChromeRaster_SetImage(raster, &image);
    ToriRSChromePaint_Clip(&p, 50, 50, 30, 20);
    ToriRSChromePaint_Fill(&p, -100, -100, 900, 900, 30, 0xFF445566u);
    ToriRSChromePaint_Stroke(&p, 40, 40, 30, 30, 9, 3, 0xFFFFFFFFu);
    ToriRSChromePaint_Line(&p, 0, 0, 300, 200, 5, 0xFFFFFFFFu);
    ToriRSChromePaint_Text(&p, TORIRS_CHROME_FONT_UI, 8, 20, 62, 0xFFFFFFFFu, "Ground items");
    ToriRSChromePaint_Image(&p, 40, 40, 300, 300, 7, 255);
    paint(raster, &p);
    CHECK(only_inside(50, 50, 30, 20));

    /* A clip with nothing in it, and one off the surface. */
    ToriRSChromePaint_Begin(&p);
    ToriRSChromePaint_Clip(&p, 10, 10, 0, 5);
    ToriRSChromePaint_Fill(&p, 0, 0, W, H, 4, 0xFFFFFFFFu);
    ToriRSChromePaint_Clip(&p, W + 5, -40, 50, 20);
    ToriRSChromePaint_Fill(&p, 0, 0, W + 90, H, 4, 0xFFFFFFFFu);
    paint(raster, &p);
    CHECK(only_inside(0, 0, 0, 0));

    /* The picture's corners, and the pixel that is not there. */
    ToriRSChromePaint_Begin(&p);
    ToriRSChromePaint_Image(&p, 100, 100, 8, 8, 7, 255);
    ToriRSChromePaint_Image(&p, 10, 10, 8, 8, 99, 255);
    paint(raster, &p);
    CHECK(only_inside(100, 100, 8, 8));
    CHECK(g_px[100 * W + 100] == px[0] && g_px[100 * W + 107] == px[1]);
    CHECK(g_px[107 * W + 100] == px[2] && g_px[107 * W + 107] == GUARD);
    ToriRSChromePaint_Free(&p);
}

/** One of everything a page has, at a scale. */
static void
test_page(struct ToriRSChromeRaster* raster, int q, char const* file)
{
    static uint32_t px[16 * 16];
    struct ToriRSChromeImage const image = { 3, 16, 16, px };
    struct ToriRSChromePaint p = { 0 };
    int const line = ToriRSChrome_FontLineHeightQ(TORIRS_CHROME_FONT_UI, q);

    for( int i = 0; i < 256; i++ )
        px[i] = (i % 16 + i / 16) % 5 ? 0xFFE0A030u : 0x40FFFFFFu;
    ToriRSChromeRaster_SetImage(raster, &image);
    ToriRSChromePaint_Fill(&p, 0, 0, W, H, 0, 0xFF17191Bu);
    ToriRSChromePaint_Text(
        &p, TORIRS_CHROME_FONT_UI_BOLD, q, 12, 10 + line, 0xFFEEF1F2u, "Ground items");
    ToriRSChromePaint_Text(
        &p, TORIRS_CHROME_FONT_UI, q, 12, 40 + line, 0xFFC9CFD2u, "Show value, 1,250 gp (g)");
    ToriRSChromePaint_Text(
        &p, TORIRS_CHROME_FONT_UI_SMALL, q, 12, 70 + line, 0xFF8A9296u, "Highlight: Yew logs*");
    ToriRSChromePaint_Text(&p, TORIRS_CHROME_FONT_ICON, q, 280, 10 + line, 0xFFA8D4F5u, "$");
    ToriRSChromePaint_Fill(&p, 12, 110, 60, 30, 15, 0xFFA8D4F5u);
    ToriRSChromePaint_Fill(&p, 44, 113, 24, 24, 12, 0xFF0F1A22u);
    ToriRSChromePaint_Stroke(&p, 90, 110, 110, 32, 8, 2, 0xFF3A4044u);
    ToriRSChromePaint_Stroke(&p, 210, 110, 60, 32, 0, 1, 0xFF3A4044u);
    ToriRSChromePaint_Line(&p, 12, 160, 60, 190, 3, 0xFFC9CFD2u);
    ToriRSChromePaint_Line(&p, 70, 175, 160, 175, 2, 0xFFFF8A66u);
    ToriRSChromePaint_Fill(&p, 170, 155, 70, 40, 10, 0x60FFFFFFu);
    ToriRSChromePaint_Clip(&p, 12, 200, 100, 40);
    ToriRSChromePaint_Image(&p, 12, 200, 48, 48, 3, 200);
    ToriRSChromePaint_Text(
        &p, TORIRS_CHROME_FONT_UI, q, 70, 205 + line, 0xFFC9CFD2u, "cut off here");
    paint(raster, &p);
    if( file )
    {
        FILE* f = fopen(file, "wb");

        CHECK(f != NULL);
        fprintf(f, "P6 %d %d 255\n", W, H);
        for( int i = 0; i < W * H; i++ )
        {
            unsigned char const rgb[3] = { (unsigned char)(g_px[i] >> 16),
                                           (unsigned char)(g_px[i] >> 8), (unsigned char)g_px[i] };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
#if defined(__APPLE__)
    {
        static uint32_t want[W * H];
        struct ToriRSChromePicture const picture = { 1, W, H, p.words, p.count };
        long long sum = 0;
        int far_off = 0;

        PlatformMacChrome_Rasterise(&picture, &image, 1, want);
        for( int i = 0; i < W * H; i++ )
        {
            int worst = 0;

            for( int shift = 0; shift < 24; shift += 8 )
            {
                int const d =
                    abs((int)(want[i] >> shift & 0xFF) - (int)(g_px[i] >> shift & 0xFF));
                worst = d > worst ? d : worst;
            }
            sum += worst;
            far_off += worst > 48;
        }
        printf(
            "scale %d/4 against Core Graphics: mean %.3f of 255, %d pixels of %d more than 48 off\n",
            q, (double)sum / (W * H), far_off, W * H);
        CHECK(sum < (long long)W * H / 2);
        CHECK(far_off < W * H / 200);
    }
#endif
    ToriRSChromePaint_Free(&p);
}

int
main(int argc, char** argv)
{
    struct ToriRSChromeRaster* raster = ToriRSChromeRaster_New();

    test_shapes(raster);
    test_clip(raster);
    /* More sizes than are kept, so the old ones are given back. */
    for( int q = 4; q <= 12; q++ )
        test_page(raster, q, NULL);
    test_page(raster, 4, argc > 1 ? argv[1] : NULL);
    ToriRSChromeRaster_Free(raster);
    ToriRSChromeRaster_Free(NULL);
    if( g_fail )
    {
        printf("chrome_raster_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("chrome_raster_test: ok\n");
    return 0;
}
