/*
 * The player's brightness in the picture: `make -C v4 test-brightness`. The real client on a
 * recording, with each of the two renderers that a Mac has: brighter and darker by as much as the
 * client's own arithmetic says, the interface as it was, and back at the default the same picture
 * as in a run in which nobody touched it, to the last bit. It says how long a step of the slider
 * takes.
 *
 * V4_PICTURES=DIR writes the pictures there.
 */
#include "bmp.h"
#include "test/client_run.h"
#include "test/script_option.h"
#include "toridraw_brightness.h"

#include <math.h>
#include <time.h>

#define RECORDING "idx4683.bin"

enum
{
    TICK = 60,     /* in the desert, the whole world in */
    TICK_END = 64, /* of both runs */
    STEP = 5       /* of the slider */
};

/* Pieces of a window of 765 x 503: of the world, and of the chat's text. */
static int const k_world[4] = { 60, 180, 200, 300 };
static int const k_chat[4] = { 10, 380, 400, 450 };

static double
now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

static double
set_brightness(
    struct Run* r,
    int percent)
{
    double const began = now_ms();

    set_option_as_script(r->core, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, percent);
    return now_ms() - began;
}

static void
write_picture(
    int const* pixels,
    char const* renderer,
    char const* name)
{
    char const* const dir = getenv("V4_PICTURES");
    char path[1024];

    if( !dir )
        return;
    snprintf(path, sizeof(path), "%s/brightness_%s_%s.bmp", dir, renderer, name);
    bmp_write_file(path, (int*)pixels, WIDTH, HEIGHT);
}

/* The levels of the piece, all three channels together. */
static double
measure_level(
    int const* pixels,
    int const box[4])
{
    double sum = 0;
    int count = 0;

    for( int y = box[1]; y < box[3]; y++ )
        for( int x = box[0]; x < box[2]; x++ )
            for( int shift = 0; shift < 24; shift += 8, count++ )
                sum += pixels[y * WIDTH + x] >> shift & 255;
    return sum / count;
}

/* The same piece with each pixel raised as the client raises a colour: from 0.8 to `exponent`. */
static double
expect_level(
    int const* pixels,
    int const box[4],
    double exponent)
{
    double sum = 0;
    int count = 0;

    for( int y = box[1]; y < box[3]; y++ )
        for( int x = box[0]; x < box[2]; x++ )
            for( int shift = 0; shift < 24; shift += 8, count++ )
            {
                int const level = pixels[y * WIDTH + x] >> shift & 255;

                sum += floor(pow((level + 0.5) / 256.0, exponent / 0.8) * 256.0);
            }
    return sum / count;
}

/* No frame between: the picture is drawn again as it is, and nobody has moved. */
static int*
draw_again(
    struct Run* r,
    struct Renderer const* renderer)
{
    PlatformX_PresentPicture(r->px, GameCore_GetPicture(r->core));
    return photograph(r, renderer);
}

static void
test_renderer(struct Renderer const* renderer)
{
    static int const k_percents[2] = { 0, 100 };
    struct Run r;
    int* untouched;
    int* before;
    int* after;
    double most = 0;
    double sum = 0;

    open_client_as(&r, RECORDING, renderer, true);
    begin_client(&r);
    to_tick(&r, TICK_END);
    untouched = photograph(&r, renderer);
    write_picture(untouched, renderer->name, "default");
    close_client(&r);

    open_client_as(&r, RECORDING, renderer, true);
    begin_client(&r);
    to_tick(&r, TICK);
    before = draw_again(&r, renderer);
    for( int i = 0; i < 2; i++ )
    {
        double const exponent = 0.5 + (100 - k_percents[i]) / 200.0;
        double const want = expect_level(before, k_world, exponent);
        double is;

        (void)set_brightness(&r, k_percents[i]);
        after = draw_again(&r, renderer);
        write_picture(after, renderer->name, i ? "brightest" : "darkest");
        is = measure_level(after, k_world);
        CHECK(
            fabs(is - want) < 1.5,
            "%s, %d%%: the world's mean level is %.1f, and by the client's arithmetic %.1f (at the "
            "default %.1f)",
            renderer->name,
            k_percents[i],
            is,
            want,
            measure_level(before, k_world));
        CHECK(
            measure_level(after, k_chat) == measure_level(before, k_chat),
            "%s, %d%%: the interface is as it was",
            renderer->name,
            k_percents[i]);
        ToriMem_Free(ToriMem_Process(), after);
    }
    /* Drawn from one end to the other, a step a frame. */
    for( int percent = 0; percent <= 100; percent += STEP )
    {
        double const ms = set_brightness(&r, percent);

        sum += ms;
        most = ms > most ? ms : most;
        (void)frame(&r);
    }
    printf(
        "     %s: a step of the slider takes %.2f ms, at most %.2f\n",
        renderer->name,
        sum / 21,
        most);
    (void)set_brightness(&r, TORIDRAW_BRIGHTNESS_DEFAULT);
    to_tick(&r, TICK_END);
    after = photograph(&r, renderer);
    write_picture(after, renderer->name, "default_again");
    CHECK(
        memcmp(untouched, after, WIDTH * HEIGHT * sizeof(*after)) == 0,
        "%s: back at the default it is the picture of a run in which nobody touched it",
        renderer->name);
    ToriMem_Free(ToriMem_Process(), after);
    ToriMem_Free(ToriMem_Process(), before);
    ToriMem_Free(ToriMem_Process(), untouched);
    close_client(&r);
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    begin_client_test();
    test_renderer(&Renderer_Soft);
    test_renderer(&Renderer_GL3);
    end_client_test();
    printf("brightness_test: PASS\n");
    return 0;
}
