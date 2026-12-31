#ifndef V4_PLATFORM_SCREENSHOT_H
#define V4_PLATFORM_SCREENSHOT_H

#include <stdbool.h>

/* One int per pixel, 0xRRGGBB. Makes the folders. False: it has logged why not. */
bool
Screenshot_WritePng(
    char const* path,
    int const* pixels,
    int width,
    int height);

#endif
