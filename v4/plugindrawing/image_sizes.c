#include "plugindrawing/image_sizes.h"

#include <assert.h>
#include <math.h>

void
PluginImage_CalculateFit(
    int width,
    int height,
    int max_width,
    int max_height,
    int* fit_width,
    int* fit_height)
{
    double scale;

    assert(width > 0);
    assert(height > 0);
    assert(fit_width);
    assert(fit_height);
    scale = fmin(1.0, fmin((double)max_width / width, (double)max_height / height));
    *fit_width = scale * width < 1 ? 1 : (int)(scale * width);
    *fit_height = scale * height < 1 ? 1 : (int)(scale * height);
}

static uint32_t
calculate_mean(
    uint32_t const* from,
    int stride,
    int x0,
    int x1,
    int y0,
    int y1)
{
    uint32_t sum[4] = { 0 };
    uint32_t const count = (uint32_t)((x1 - x0) * (y1 - y0));

    for( int y = y0; y < y1; y++ )
        for( int x = x0; x < x1; x++ )
            for( int channel = 0; channel < 4; channel++ )
                sum[channel] += from[y * stride + x] >> 8 * channel & 0xff;
    return sum[3] / count << 24 | sum[2] / count << 16 | sum[1] / count << 8 | sum[0] / count;
}

void
PluginImage_ShrinkPixels(
    uint32_t const* from,
    int width,
    int height,
    uint32_t* to,
    int to_width,
    int to_height)
{
    assert(from);
    assert(to);
    assert(to_width > 0 && to_width <= width);
    assert(to_height > 0 && to_height <= height);
    for( int y = 0; y < to_height; y++ )
        for( int x = 0; x < to_width; x++ )
            to[y * to_width + x] = calculate_mean(
                from,
                width,
                (int)((int64_t)x * width / to_width),
                (int)((int64_t)(x + 1) * width / to_width),
                (int)((int64_t)y * height / to_height),
                (int)((int64_t)(y + 1) * height / to_height));
}
