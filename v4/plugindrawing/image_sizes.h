#ifndef V4_PLUGINDRAWING_IMAGE_SIZES_H
#define V4_PLUGINDRAWING_IMAGE_SIZES_H

/* A plugin's image made smaller, so that it fits into a box. */
#include <stdint.h>

/* The largest size that fits, with the sides in the same ratio; never larger than the image is, and
 * at least 1 x 1. */
void
PluginImage_CalculateFit(
    int width,
    int height,
    int max_width,
    int max_height,
    int* fit_width,
    int* fit_height);
/* Each pixel of `to` is the mean of those of `from` that it stands for. ARGB; `to` is not larger
 * than `from` in either direction. */
void
PluginImage_ShrinkPixels(
    uint32_t const* from,
    int width,
    int height,
    uint32_t* to,
    int to_width,
    int to_height);

#endif
