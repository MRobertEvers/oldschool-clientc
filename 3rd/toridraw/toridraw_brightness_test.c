/*
 * The player's brightness (toridraw_brightness.h) against the client's own arithmetic, written down
 * here a second time from the rev-239 deob: class147.method5035 (the palette), class147.method5036
 * (the exponent) and Statics.method2606 (from a percentage to the exponent).
 *
 *   make -C src test-toridraw-brightness
 */
#include "toridraw.h"
#include "toridraw_brightness.h"

#include <math.h>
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

enum
{
    PALETTE = 65536,
    STEP = 5 /* of the slider */
};

static toripixel_t g_default[PALETTE];

/* ---- the client's ---- */

static double
client_exponent(int percent)
{
    return (100 - percent) / 200.0 + 0.5;
}

static int
client_raise(
    int rgb,
    double exponent)
{
    int const r = (int)(pow((rgb >> 16) / 256.0, exponent) * 256.0);
    int const g = (int)(pow((rgb >> 8 & 0xFF) / 256.0, exponent) * 256.0);
    int const b = (int)(pow((rgb & 0xFF) / 256.0, exponent) * 256.0);

    return (r << 16) + (g << 8) + b;
}

static double
client_channel(
    double low,
    double high,
    double hue)
{
    if( hue * 6.0 < 1.0 )
        return (high - low) * 6.0 * hue + low;
    if( hue * 2.0 < 1.0 )
        return high;
    if( hue * 3.0 < 2.0 )
        return (high - low) * (0.6666666666666666 - hue) * 6.0 + low;
    return low;
}

/* Before the exponent. */
static int
client_rgb(int hsl)
{
    double const hue = (hsl >> 10) / 64.0 + 0.0078125;
    double const saturation = (hsl >> 7 & 7) / 8.0 + 0.0625;
    double const lightness = (hsl & 127) / 128.0;
    double const high = lightness < 0.5 ? (saturation + 1.0) * lightness
                                        : saturation + lightness - saturation * lightness;
    double const low = lightness * 2.0 - high;
    double red_hue = hue + 0.3333333333333333;
    double blue_hue = hue - 0.3333333333333333;

    if( red_hue > 1.0 )
        red_hue--;
    if( blue_hue < 0.0 )
        blue_hue++;
    return ((int)(client_channel(low, high, red_hue) * 256.0) << 16) +
           ((int)(client_channel(low, high, hue) * 256.0) << 8) +
           (int)(client_channel(low, high, blue_hue) * 256.0);
}

/* ---- ---- */

static int
largest_difference(
    uint32_t a,
    uint32_t b)
{
    int most = 0;

    for( int shift = 0; shift < 24; shift += 8 )
    {
        int const off = abs((int)(a >> shift & 0xFF) - (int)(b >> shift & 0xFF));

        most = off > most ? off : most;
    }
    return most;
}

static void
test_palette(void)
{
    for( int percent = 0; percent <= 100; percent += STEP )
    {
        (void)ToriDraw_SetBrightness(percent);
        CHECK(ToriDraw_GetBrightness() == percent);
        for( int hsl = 0; hsl < PALETTE; hsl++ )
        {
            int const want = client_raise(client_rgb(hsl), client_exponent(percent));

            CHECK((ToriDraw_Hsl16ToRgb((uint16_t)hsl) & 0xFFFFFF) == want);
            CHECK(ToriDraw_Hsl16ToDefaultRgb((uint16_t)hsl) == (int)g_default[hsl]);
            /* What is made from the default one is at most one level of 256 off. */
            CHECK(
                largest_difference(ToriDraw_BrightenRgb((uint32_t)g_default[hsl]), (uint32_t)want) <=
                1);
        }
    }
    printf("ok   the palette is the client's at all 21 steps\n");
}

/* Worked out from the formulas elsewhere, in Python: what a picture can be held against. */
static void
test_three_colours(void)
{
    static struct
    {
        int hsl; /* hue 0..63, saturation 0..7, lightness 0..127 */
        int dark;
        int normal;
        int bright;
    } const k_colours[] = {
        { 21 << 10 | 5 << 7 | 40, 0x19871A, 0x279929, 0x50B951 }, /* grass */
        { 0 << 10 | 0 << 7 | 64,  0x887878, 0x9A8B8B, 0xBAAFAF }, /* stone */
        { 10 << 10 | 7 << 7 | 70, 0xF8F51F, 0xF9F72F, 0xFBFA59 }, /* gold */
    };

    for( size_t i = 0; i < sizeof(k_colours) / sizeof(k_colours[0]); i++ )
        for( int step = 0; step < 3; step++ )
        {
            int const want = step == 0   ? k_colours[i].dark
                             : step == 1 ? k_colours[i].normal
                                         : k_colours[i].bright;
            int is;

            (void)ToriDraw_SetBrightness(step == 0 ? 0 : step == 1 ? 40 : 100);
            is = ToriDraw_Hsl16ToRgb((uint16_t)k_colours[i].hsl) & 0xFFFFFF;
            if( is != want )
                printf("colour %d, step %d: %06X and not %06X\n", (int)i, step, is, want);
            CHECK(is == want);
        }
    printf("ok   three colours\n");
}

static void
test_default_is_untouched(void)
{
    CHECK(!ToriDraw_SetBrightness(ToriDraw_GetBrightness()));
    (void)ToriDraw_SetBrightness(0);
    CHECK(ToriDraw_GetGpuBrightness() > 1.24f);
    CHECK(ToriDraw_SetBrightness(TORIDRAW_BRIGHTNESS_DEFAULT));
    CHECK(ToriDraw_IsBrightnessDefault());
    CHECK(ToriDraw_GetGpuBrightness() == 0.0f);
    CHECK(memcmp(g_hsl16_to_pixel_table, g_default, sizeof(g_default)) == 0);
    for( int level = 0; level < 256; level++ )
        CHECK(g_toridraw_brightness_levels[level] == level);
    CHECK(client_exponent(TORIDRAW_BRIGHTNESS_DEFAULT) == 0.8);
    printf("ok   the default is what it was, to the last bit\n");
}

static void
test_textures(void)
{
    enum
    {
        COUNT = 128 * 128
    };
    int* const given = TORIDRAW_MALLOC(COUNT * sizeof(*given));
    int* const first = malloc(COUNT * sizeof(*first));
    int* const scratch = malloc(COUNT * sizeof(*scratch));
    struct ToriDraw_Texture* const texture = TORIDRAW_CALLOC(1, sizeof(*texture));
    struct ToriDraw_Scene* const scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);

    CHECK(given && first && scratch && texture && scene);
    /* As a loader makes them: the sprite's colour at 0.8, and a hole. */
    for( int i = 0; i < COUNT; i++ )
        given[i] = i % 7 ? (int)(0xFF000000u | (uint32_t)client_raise(i * 1021 & 0xFFFFFF, 0.8)) : 0;
    memcpy(first, given, COUNT * sizeof(*first));
    *texture = (struct ToriDraw_Texture){ .texels = given,
                                          .width = 128,
                                          .height = 128,
                                          .animation_direction = TORIDRAW_TEXANIM_DIRECTION_V_DOWN,
                                          .animation_speed = 1 };

    /* One that comes later is of the brightness that there is then. */
    (void)ToriDraw_SetBrightness(100);
    ToriDraw_SceneSetTexture(scene, 1, texture);
    CHECK(texture->texels != given);
    for( int i = 0; i < COUNT; i++ )
        CHECK(
            i % 7 ? largest_difference(
                        (uint32_t)texture->texels[i],
                        (uint32_t)client_raise(i * 1021 & 0xFFFFFF, 0.5)) <= 1 &&
                        (uint32_t)texture->texels[i] >> 24 == 0xFF
                  : texture->texels[i] == 0);

    (void)ToriDraw_SetBrightness(0);
    ToriDraw_SceneApplyBrightness(scene);
    CHECK(
        largest_difference((uint32_t)texture->texels[1], (uint32_t)client_raise(1021, 1.0)) <= 1);

    /* Water runs on meanwhile, and the default one is its own again. */
    ToriDraw_TextureAnimate(texture, 3, scratch);
    (void)ToriDraw_SetBrightness(TORIDRAW_BRIGHTNESS_DEFAULT);
    ToriDraw_SceneApplyBrightness(scene);
    CHECK(texture->texels == given);
    CHECK(!texture->default_texels);
    for( int i = 0; i < COUNT; i++ )
        CHECK(given[i] == first[(i - 3 * 128) & (COUNT - 1)]);

    /* It is freed with its copy. */
    (void)ToriDraw_SetBrightness(60);
    ToriDraw_SceneApplyBrightness(scene);
    ToriDraw_SceneFree(scene);
    free(first);
    free(scratch);
    printf("ok   textures\n");
}

int
main(void)
{
    ToriDraw_Init();
    memcpy(g_default, g_hsl16_to_pixel_table, sizeof(g_default));
    CHECK(g_hsl16_to_default_pixel_table == g_hsl16_to_pixel_table);
    test_palette();
    test_three_colours();
    test_default_is_untouched();
    test_textures();
    ToriDraw_Init(); /* a client that starts again begins with the default one */
    CHECK(ToriDraw_IsBrightnessDefault());
    (void)ToriDraw_SetBrightness(10);
    ToriDraw_EndBrightness();
    CHECK(g_hsl16_to_default_pixel_table == g_hsl16_to_pixel_table);
    CHECK(memcmp(g_hsl16_to_pixel_table, g_default, sizeof(g_default)) == 0);
    printf("toridraw_brightness_test: all passed\n");
    return 0;
}
