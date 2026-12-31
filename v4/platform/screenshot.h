#ifndef V4_PLATFORM_SCREENSHOT_H
#define V4_PLATFORM_SCREENSHOT_H

#include <stdbool.h>

/* The picture as a PNG, 0xRRGGBB a pixel; the folders are made. False: it has said why not. */
bool
Screenshot_Write(
    char const* path,
    int const* pixels,
    int width,
    int height);

#endif
