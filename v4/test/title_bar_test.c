/*
 * The bar at the window's top: `make -C v4 test-title_bar`. Where its buttons are, that they are
 * drawn where they are pressed, and that a pointer under the bar is where the picture is. With
 * TORIRS_TITLE_BAR_OUT=FOLDER it writes what it has drawn there.
 */
#include "bmp.h"
#include "mem/torirs_mem.h"
#include "platform/platform_pointer_map.h"
#include "platform/platform_window.h"
#include "platform/title_bar.h"
#include "ui/torirs_chrome_native_colors.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct PlatformTitleBarState
make_state(int dp_milli)
{
    return (struct PlatformTitleBarState){ .width = 800 * dp_milli / 1000,
                                           .height = 32 * dp_milli / 1000,
                                           .dp_milli = dp_milli,
                                           .focused = true };
}

static uint32_t*
paint(
    struct PlatformTitleBarState const* state,
    char const* name)
{
    size_t const count = (size_t)state->width * (size_t)state->height;
    uint32_t* const pixels = calloc(count, sizeof(*pixels));
    char const* const folder = getenv("TORIRS_TITLE_BAR_OUT");
    char path[512];

    CHECK(pixels);
    TitleBar_PaintPixels(state, pixels);
    for( size_t i = 0; i < count; i++ )
        CHECK(pixels[i] >> 24 == 255);
    if( folder )
    {
        snprintf(path, sizeof(path), "%s/%s_%d.bmp", folder, name, state->dp_milli);
        bmp_write_file(path, (int*)pixels, state->width, state->height);
    }
    return pixels;
}

static void
test_buttons(int dp_milli)
{
    struct PlatformTitleBarState plain = make_state(dp_milli);
    uint32_t* const before = paint(&plain, "plain");
    int const middle = plain.height / 2;

    CHECK(before[0] == NATIVE_C_RAIL);
    CHECK(TitleBar_FindButton(&plain, 5, middle) == PLATFORM_TITLE_NONE);
    CHECK(TitleBar_FindButton(&plain, plain.width - 1, 0) == PLATFORM_TITLE_CLOSE);
    CHECK(TitleBar_FindButton(&plain, plain.width, middle) == PLATFORM_TITLE_NONE);
    CHECK(TitleBar_FindButton(&plain, plain.width - 1, plain.height) == PLATFORM_TITLE_NONE);
    for( int part = PLATFORM_TITLE_MINIMISE; part <= PLATFORM_TITLE_CLOSE; part++ )
    {
        struct PlatformTitleBarState lit = plain;
        int changed = 0;

        lit.hovered = part;
        uint32_t* const after = paint(
            &lit,
            part == PLATFORM_TITLE_CLOSE      ? "close"
            : part == PLATFORM_TITLE_MAXIMISE ? "maximise"
                                              : "minimise");
        for( int i = 0; i < plain.width * plain.height; i++ )
            if( before[i] != after[i] )
            {
                changed++;
                CHECK(TitleBar_FindButton(&plain, i % plain.width, i / plain.width) == part);
            }
        CHECK(changed > 0);
        free(after);
    }
    plain.maximised = true;
    plain.focused = false;
    free(paint(&plain, "maximised"));
    free(before);
}

/* A point that is drawn there is pressed there, and the bar's are above all. */
static void
test_pointer(int density)
{
    struct ClientScaleSettings settings;
    struct PlatformPointerGeometry const window = { .point_w = 900,
                                                    .point_h = 632,
                                                    .drawable_w = 900 * density,
                                                    .drawable_h = 632 * density,
                                                    .pane_point_w = 44,
                                                    .top_point_h = 32,
                                                    .layout_w = 856 * density,
                                                    .layout_h = 600 * density };
    int width;
    int height;
    int x;
    int y;

    memset(&settings, 0, sizeof(settings));
    PlatformPointer_GameArea(&window, &width, &height);
    CHECK(width == window.layout_w && height == window.layout_h);
    CHECK(PlatformPointer_WindowToLayout(&settings, &window, 10, 32, &x, &y));
    CHECK(x == 10 * density && y == 0);
    CHECK(PlatformPointer_WindowToLayout(&settings, &window, 10, 631, &x, &y));
    CHECK(y == 599 * density);
    for( int at = 0; at < 600; at += 7 )
    {
        int window_x;
        int window_y;

        CHECK(PlatformPointer_LayoutToWindow(
            &settings, &window, at * density, at * density, &window_x, &window_y));
        CHECK(window_x == at && window_y == at + 32);
    }
}

int
main(void)
{
    static int const k_scales[] = { 1000, 1250, 1500, 2000, 3000 };

    for( size_t i = 0; i < sizeof(k_scales) / sizeof(k_scales[0]); i++ )
        test_buttons(k_scales[i]);
    test_pointer(1);
    test_pointer(2);
    TitleBar_Close();
    printf("title_bar: ok\n");
    return 0;
}
