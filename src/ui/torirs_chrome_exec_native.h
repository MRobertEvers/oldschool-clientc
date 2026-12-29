#ifndef SRC_UI_TORIRS_CHROME_EXEC_NATIVE_H
#define SRC_UI_TORIRS_CHROME_EXEC_NATIVE_H

#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_handle.h"
#include "ui/torirs_chrome_protocol.h"

#include <stdbool.h>

/** Boxes of the game's own interface the handle must not cover. */
#define NATIVE_BLOCKED_MAX 24

struct PlatformWindow;

/** The client's window: its executor, and the strip at its right that a desk's
 *  chrome stands in. Each is the PlatformWindow_ function of that name
 *  (platform/platform_window.h), which ui/ does not include. */
struct ToriRSChromeNativeWindow
{
    struct PlatformWindow* window;
    struct ToriRSChromeExecutor (*executor)(struct PlatformWindow* window);
    /** Sizes in dp here, in pixels below. */
    bool (*rail_open)(struct PlatformWindow* window, int width, char const* title);
    bool (*page_open)(struct PlatformWindow* window, int width, int height, char const* title);
    void (*page_close)(struct PlatformWindow* window);
    int (*rail_width)(struct PlatformWindow const* window);
    int (*page_width)(struct PlatformWindow const* window);
};

/**
 * The plugin window over the chrome protocol. One at a time.
 *
 * This only binds: it allocates nothing and touches no platform object. The
 * executor is made by NativeShow, which the client calls once it has plugins
 * to show, so a client with none pays nothing.
 */
struct ToriRSChromeExec
ToriRSChromeExec_Native(struct ToriRSChromeNativeWindow const* window);

/** Is the plugin window bound to one? */
int
ToriRSChromeExec_NativeActive(void);

/** The host has plugins to show: make the executor, and room for the rail. */
void
ToriRSChromeExec_NativeShow(void);

/** Is a handle standing over the game, so that NativeSetBlocked matters? */
int
ToriRSChromeExec_NativeWantsBlocked(void);

/** The window as its executor counts it, which NativeSetBlocked's boxes are in:
 *  on the web the game's canvas has fewer pixels. @return 0 before it is known. */
int
ToriRSChromeExec_NativeWindowSize(int* out_w, int* out_h);

/** The scale the page is laid out at, in quarters: its surface's pixels, not
 *  the canvas's. @return 0 before it is known. */
int
ToriRSChromeExec_NativeScaleQ(void);

/** What the game has on the screen, in window pixels. */
void
ToriRSChromeExec_NativeSetBlocked(struct ToriRSChromeHandleBox const* blocked, int count);

void
ToriRSChromeExec_NativeShutdown(void);

#endif
