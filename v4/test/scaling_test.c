/*
 * Interface scaling on a desktop: `make -C v4 test-scaling`. The real client on a recording with a
 * hidden window, for both renderers, with a fixed window and with one that can be resized. At each
 * percent the picture shows what it shows at 100, as large as the window; and the mouse of the
 * window system, in the window's own points, is on the canvas where that is drawn.
 */
#include "cs2vm2/cs2vm2_host.h"
#include "input/torirs_input.h"
#include "interface/interface.h"
#include "settings/settings.h"
#include "test/client_run.h"

#include <SDL.h>

/* In percent of the pixels: letters are smoothed as they grow, and somebody has moved. */
#define UNLIKE_MOST 8

static int const k_percents[] = { 125, 150, 200 };

static SDL_Window*
the_window(void)
{
    for( Uint32 id = 1; id < 100; id++ )
        if( SDL_GetWindowFromID(id) )
            return SDL_GetWindowFromID(id);
    return NULL;
}

static void
frames(
    struct Run* r,
    int count)
{
    for( ; count > 0; count-- )
        (void)frame(r);
}

static void
set_percent(
    struct Run* r,
    int percent)
{
    Settings_SetDisplayOption(r->core->settings, DISPLAY_INTERFACE_PERCENT, percent);
    frames(r, 4); /* the window follows the picture, and the picture the window */
}

/* The picture as the canvas has it, however many pixels it was drawn with. */
static int*
read_picture(
    struct Run const* r,
    int width,
    int height)
{
    int* const pixels =
        ToriMem_Calloc(ToriMem_Process(), (size_t)(width * height), sizeof(*pixels));

    CHECK(PlatformX_ReadPicture(r->px, pixels, width, height), "a picture of %dx%d", width, height);
    return pixels;
}

static int
percent_unlike(
    int const* a,
    int const* b,
    int count)
{
    int others = 0;

    for( int i = 0; i < count; i++ )
    {
        bool other = false;

        for( int shift = 0; shift < 24; shift += 8 )
            other |= abs((a[i] >> shift & 255) - (b[i] >> shift & 255)) > 48;
        others += other;
    }
    return others * 100 / count;
}

/* Moves the mouse to where that place of the canvas is in the window. */
static void
check_mouse(
    struct Run* r,
    int x,
    int y)
{
    struct GameCore const* const core = r->core;
    struct ClientScalePresent const placed =
        Canvas_PlaceInWindow(&core->canvas, core->window_width, core->window_height);
    int const density = core->features.density_percent;
    SDL_Event event = { .type = SDL_MOUSEMOTION };

    event.motion.windowID = SDL_GetWindowID(the_window());
    event.motion.x =
        (placed.output.x + (2 * x + 1) * placed.output.w / core->canvas.width / 2) * 100 / density;
    event.motion.y =
        (placed.output.y + (2 * y + 1) * placed.output.h / core->canvas.height / 2) * 100 / density;
    SDL_PushEvent(&event);
    frames(r, 1);
    CHECK(
        abs(core->device.input->curr.mouse_x - x) <= 1 &&
            abs(core->device.input->curr.mouse_y - y) <= 1,
        "the mouse at %d,%d of the window is at %d,%d of the canvas: %d,%d",
        event.motion.x,
        event.motion.y,
        x,
        y,
        core->device.input->curr.mouse_x,
        core->device.input->curr.mouse_y);
}

static void
check_mouse_everywhere(struct Run* r)
{
    int const width = r->core->canvas.width;
    int const height = r->core->canvas.height;

    check_mouse(r, 20, 20);
    check_mouse(r, width - 60, 80); /* the minimap */
    check_mouse(r, width / 3, height / 3);
    check_mouse(r, width - 5, height - 5);
}

/* The gameframe has one size, and the window grows. */
static void
test_fixed(
    struct Run* r,
    struct Renderer const* renderer)
{
    struct GameCore* const core = r->core;
    int width;
    int height;
    int* plain;

    Settings_SetWindowMode(core->settings, CS2VM_WINDOW_MODE_FIXED);
    set_percent(r, 100);
    width = core->canvas.width;
    height = core->canvas.height;
    CHECK(width >= 765 && height == 503, "fixed: %dx%d", width, height);
    plain = read_picture(r, width, height);
    for( size_t i = 0; i < sizeof(k_percents) / sizeof(k_percents[0]); i++ )
    {
        int const percent = k_percents[i];
        SDL_Rect usable = { 0 };
        int window_width;
        int window_height;
        int* scaled;
        int unlike;

        set_percent(r, percent);
        SDL_GetWindowSize(the_window(), &window_width, &window_height);
        (void)SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(the_window()), &usable);
        CHECK(
            abs(window_width - width * percent / 100) <= 1 || window_width >= usable.w - 8 ||
                window_height >= usable.h - 40,
            "%s, fixed, %d%%: the window is %dx%d",
            renderer->name,
            percent,
            window_width,
            window_height);
        CHECK(
            core->canvas.width == width && core->canvas.height == height, "the canvas is the same");
        scaled = read_picture(r, width, height);
        unlike = percent_unlike(plain, scaled, width * height);
        CHECK(unlike <= UNLIKE_MOST, "and so is the picture: %d%% unlike", unlike);
        ToriMem_Free(ToriMem_Process(), scaled);
        core->window_width = window_width * core->features.density_percent / 100;
        core->window_height = window_height * core->features.density_percent / 100;
        check_mouse_everywhere(r);
    }
    ToriMem_Free(ToriMem_Process(), plain);
}

static void
size_window(
    struct Run* r,
    int width,
    int height)
{
    SDL_SetWindowSize(the_window(), width, height);
    frames(r, 4);
}

/* The canvas of a window at 150 is that of one that is so much smaller, at 100. */
static void
test_resizable(
    struct Run* r,
    struct Renderer const* renderer)
{
    enum
    {
        CANVAS_WIDTH = 880,
        CANVAS_HEIGHT = 540
    };
    struct GameCore* const core = r->core;
    int* plain;
    int* scaled;
    int unlike;

    Settings_SetWindowMode(core->settings, CS2VM_WINDOW_MODE_RESIZABLE);
    set_percent(r, 100);
    size_window(r, CANVAS_WIDTH, CANVAS_HEIGHT);
    CHECK(
        core->canvas.width == CANVAS_WIDTH && core->canvas.height == CANVAS_HEIGHT,
        "%s, resizable, 100%%: %dx%d",
        renderer->name,
        core->canvas.width,
        core->canvas.height);
    plain = read_picture(r, CANVAS_WIDTH, CANVAS_HEIGHT);
    set_percent(r, 150);
    size_window(r, CANVAS_WIDTH * 3 / 2, CANVAS_HEIGHT * 3 / 2);
    CHECK(
        core->canvas.width == CANVAS_WIDTH && core->canvas.height == CANVAS_HEIGHT,
        "150%% of a window that is so much larger: %dx%d",
        core->canvas.width,
        core->canvas.height);
    scaled = read_picture(r, CANVAS_WIDTH, CANVAS_HEIGHT);
    unlike = percent_unlike(plain, scaled, CANVAS_WIDTH * CANVAS_HEIGHT);
    CHECK(unlike <= UNLIKE_MOST, "the picture is the same: %d%% unlike", unlike);
    check_mouse_everywhere(r);
    ToriMem_Free(ToriMem_Process(), plain);
    ToriMem_Free(ToriMem_Process(), scaled);
}

static void
test_with(struct Renderer const* renderer)
{
    struct Run run;

    open_client(&run, "idx4684.bin", renderer);
    begin_client(&run);
    to_tick(&run, 1);
    /* Behind the welcome screen. */
    while( !Interface_GetWorldEntry(run.core->interface) )
        to_tick(&run, GameCore_ServerTickCount(run.core) + 1);
    to_tick(&run, GameCore_ServerTickCount(run.core) + 3);
    test_resizable(&run, renderer);
    test_fixed(&run, renderer);
    close_client(&run);
}

int
main(void)
{
    begin_client_test();
    test_with(&Renderer_Soft);
    test_with(&Renderer_GL3);
    end_client_test();
    printf("scaling_test: PASS\n");
    return 0;
}
