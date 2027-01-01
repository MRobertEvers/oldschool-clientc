#include "toridraw_brightness.h"

#include "toridraw_alloc.h"
#include "toridraw_types.h"

#include <assert.h>
#include <math.h>
#include <string.h>

#define TORIDRAW_BRIGHTNESS_EXPONENT_DEFAULT 0.8

static int g_brightness = TORIDRAW_BRIGHTNESS_DEFAULT;

const toripixel_t* g_hsl16_to_default_pixel_table = g_hsl16_to_pixel_table;

#define LEVELS_4(n) n, n + 1, n + 2, n + 3
#define LEVELS_16(n) LEVELS_4(n), LEVELS_4(n + 4), LEVELS_4(n + 8), LEVELS_4(n + 12)
#define LEVELS_64(n) LEVELS_16(n), LEVELS_16(n + 16), LEVELS_16(n + 32), LEVELS_16(n + 48)
uint8_t g_toridraw_brightness_levels[256] = {
    LEVELS_64(0), LEVELS_64(64), LEVELS_64(128), LEVELS_64(192)
};
#undef LEVELS_64
#undef LEVELS_16
#undef LEVELS_4

static double
brightness_exponent(int percent)
{
    return 0.5 + (100 - percent) / 200.0;
}

int
ToriDraw_GetBrightness(void)
{
    return g_brightness;
}

float
ToriDraw_GetGpuBrightness(void)
{
    if( g_brightness == TORIDRAW_BRIGHTNESS_DEFAULT )
        return 0.0f;
    return (float)(brightness_exponent(g_brightness) / TORIDRAW_BRIGHTNESS_EXPONENT_DEFAULT);
}

/* The client has the colour's own level c, and takes (c / 256) ^ exponent. Here the level at the
 * default is given, and c is looked for. 20 levels at the bright end have two, one apart: the lower
 * one is taken. A level that no c gives is in no palette; it is taken for the next one. */
static void
make_levels(double exponent)
{
    int from = 0;

    for( int level = 0; level < 256; level++ )
    {
        while( from < 255 &&
               (int)(pow(from / 256.0, TORIDRAW_BRIGHTNESS_EXPONENT_DEFAULT) * 256.0) < level )
            from++;
        g_toridraw_brightness_levels[level] = (uint8_t)(pow(from / 256.0, exponent) * 256.0);
    }
}

bool
ToriDraw_SetBrightness(int percent)
{
#ifdef TORIDRAW_TABLES_PRECOMPUTED
    /* The palette is in ROM. */
    assert(percent == TORIDRAW_BRIGHTNESS_DEFAULT);
    return false;
#else
    assert(percent >= 0);
    assert(percent <= 100);
    if( g_hsl16_to_default_pixel_table == g_hsl16_to_pixel_table )
    {
        toripixel_t* const kept = TORIDRAW_MALLOC(sizeof(g_hsl16_to_pixel_table));

        assert(kept);
        assert(g_brightness == TORIDRAW_BRIGHTNESS_DEFAULT);
        memcpy(kept, g_hsl16_to_pixel_table, sizeof(g_hsl16_to_pixel_table));
        g_hsl16_to_default_pixel_table = kept;
    }
    if( percent == g_brightness )
        return false;
    g_brightness = percent;
    if( percent == TORIDRAW_BRIGHTNESS_DEFAULT )
    {
        memcpy(
            g_hsl16_to_pixel_table, g_hsl16_to_default_pixel_table, sizeof(g_hsl16_to_pixel_table));
        for( int level = 0; level < 256; level++ )
            g_toridraw_brightness_levels[level] = (uint8_t)level;
        return true;
    }
    pix3d_init_palette(g_hsl16_to_pixel_table, brightness_exponent(percent));
    make_levels(brightness_exponent(percent));
    return true;
#endif
}

void
ToriDraw_EndBrightness(void)
{
    if( g_hsl16_to_default_pixel_table == g_hsl16_to_pixel_table )
        return;
    (void)ToriDraw_SetBrightness(TORIDRAW_BRIGHTNESS_DEFAULT);
    TORIDRAW_FREE((void*)g_hsl16_to_default_pixel_table);
    g_hsl16_to_default_pixel_table = g_hsl16_to_pixel_table;
}

void
ToriDraw_TextureApplyBrightness(struct ToriDraw_Texture* texture)
{
    size_t count;

    assert(texture);
    assert(texture->texels);
    if( ToriDraw_IsBrightnessDefault() )
    {
        if( !texture->default_texels )
            return;
        TORIDRAW_FREE(texture->texels);
        texture->texels = texture->default_texels;
        texture->default_texels = NULL;
        return;
    }
    count = (size_t)texture->width * (size_t)texture->height;
    if( !texture->default_texels )
    {
        texture->default_texels = texture->texels;
        texture->texels = TORIDRAW_MALLOC(count * sizeof(*texture->texels));
        assert(texture->texels);
    }
    for( size_t i = 0; i < count; i++ )
        texture->texels[i] = (int)ToriDraw_BrightenRgb((uint32_t)texture->default_texels[i]);
}
