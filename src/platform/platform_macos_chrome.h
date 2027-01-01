#ifndef SRC_PLATFORM_PLATFORM_MACOS_CHROME_H
#define SRC_PLATFORM_PLATFORM_MACOS_CHROME_H

/*
 * The macOS executor of the chrome protocol (docs/CHROME_PROTOCOL.md).
 *
 * RAIL, PAGE and CARD are borderless child windows of the client's window, so
 * the game's view keeps its own compositing; WINDOW is an ordinary NSWindow.
 * Everything is painted with Core Graphics. Main thread only.
 *
 * Under TORIRS_WINDOW_HIDDEN=1 every surface is made and painted and none is
 * put on the screen. TORIRS_CHROME_DUMP=<folder> writes each picture there.
 */

#include "ui/torirs_chrome_protocol.h"

/** `native_window` answers the client's NSWindow, or NULL while it has none;
 *  it is asked again later, because SDL replaces it on a renderer switch. */
struct ToriRSChromeExecutor
PlatformMacChrome_Executor(void* (*native_window)(void* user), void* user);

/** The bar of an NSWindow in this colour, 0xAARRGGBB, with its own buttons and
 *  title, which are light. Again after SDL has replaced the window. */
void
PlatformMacChrome_StyleTitleBar(void* native_window, uint32_t argb);

/** Paint one picture off screen, w * h ARGB. For tests. */
void
PlatformMacChrome_Rasterise(
    struct ToriRSChromePicture const* picture, struct ToriRSChromeImage const* images,
    int image_count, uint32_t* argb);

#endif
