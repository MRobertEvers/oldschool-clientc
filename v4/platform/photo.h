#ifndef V4_PLATFORM_PHOTO_H
#define V4_PLATFORM_PHOTO_H

#include <stdbool.h>

/* The picture as a PNG, 0xRRGGBB a pixel; the folders are made. False: it has said why not. */
bool
Photo_Write(
    char const* path,
    int const* pixels,
    int width,
    int height);

#endif
