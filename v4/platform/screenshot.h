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

/* Its half that is another on each platform: a folder has it (screenshot_file.c), or a browser's
 * own store. False: it was not kept. */
bool
Screenshot_SaveFile(
    char const* path,
    void const* png,
    int size);

#endif
