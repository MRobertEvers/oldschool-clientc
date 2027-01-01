#ifndef TORIDRAW_BRIGHTNESS_H
#define TORIDRAW_BRIGHTNESS_H

/*
 * The player's brightness: the exponent by which the HSL palette is made, and the textures'
 * palettes with it. Sprites, fonts and fixed colours do not follow it.
 *
 * The numbers are the client's (rev 239: Statics.method2606, class147.method5034): a percentage,
 * 0 the darkest and 100 the brightest, and the exponent 0.5 + (100 - percent) / 200. The default is
 * 40, the exponent 0.8.
 *
 * Who reads what:
 *   software kernels   g_hsl16_to_pixel_table, which is made anew. No kernel knows of it.
 *   textures           ToriDraw_TextureApplyBrightness: a copy, for as long as it is not the
 *                      default.
 *   a GPU              its vertices keep the DEFAULT colours (ToriDraw_Hsl16ToDefaultRgb), or all
 *                      of them would have to be made anew. Its vertex program raises a colour to
 *                      ToriDraw_GetGpuBrightness, read for each pass. Direct3D 9's fixed function
 *                      has none: there the colours of now are in the vertices, and are written over
 *                      when it changes (TORIRSRC_BRIGHTNESS).
 *   everything else    ToriDraw_BrightenRgb: from a colour at the default to the same one now.
 *
 * One value for the process, like the palette. It changes between two pictures, on the thread that
 * draws. A background thread reads the default colours alone.
 */

#include "graphics/shared_tables.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Texture;
struct ToriDraw_TextureMap;

#define TORIDRAW_BRIGHTNESS_DEFAULT 40

/** The palette as it is at the default brightness: g_hsl16_to_pixel_table itself until the first
 *  ToriDraw_SetBrightness. */
extern const toripixel_t* g_hsl16_to_default_pixel_table;

/** From a level (0..255) of a colour at the default brightness to its level now. */
extern uint8_t g_toridraw_brightness_levels[256];

/**
 * 0..100. True: it is another one than before, and the palette was made anew. The caller then has
 * the textures follow (ToriDraw_SceneApplyBrightness).
 *
 * The first call keeps the default palette aside (256 KB), whatever its value: call it once before
 * a background thread builds a world. A client that never calls it pays nothing.
 */
bool
ToriDraw_SetBrightness(int percent);

/** The client ends: the default brightness again, and what was kept aside is freed. Nobody draws
 *  or builds any more. */
void
ToriDraw_EndBrightness(void);

int
ToriDraw_GetBrightness(void);

static inline bool
ToriDraw_IsBrightnessDefault(void)
{
    return ToriDraw_GetBrightness() == TORIDRAW_BRIGHTNESS_DEFAULT;
}

/** For a vertex program: the exponent from a colour at the default brightness, as level / 256, to
 *  the same one now. 0: it is the default, and the colour stays as it is, to the last bit. */
float
ToriDraw_GetGpuBrightness(void);

static inline int
ToriDraw_Hsl16ToDefaultRgb(uint16_t hsl16)
{
    return (int)g_hsl16_to_default_pixel_table[hsl16];
}

/** 0xAARRGGBB at the default brightness, as it is now. The alpha stays. */
static inline uint32_t
ToriDraw_BrightenRgb(uint32_t argb)
{
    return (argb & 0xFF000000u) |
           ((uint32_t)g_toridraw_brightness_levels[(argb >> 16) & 0xFFu] << 16) |
           ((uint32_t)g_toridraw_brightness_levels[(argb >> 8) & 0xFFu] << 8) |
           (uint32_t)g_toridraw_brightness_levels[argb & 0xFFu];
}

/** The texels as they are at the brightness of now. At the default they are those that the texture
 *  was made with; else a copy of its own (64 KB for 128 x 128). */
void
ToriDraw_TextureApplyBrightness(struct ToriDraw_Texture* texture);

#endif
