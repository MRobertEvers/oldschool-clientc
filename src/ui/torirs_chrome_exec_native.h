#ifndef SRC_UI_TORIRS_CHROME_EXEC_NATIVE_H
#define SRC_UI_TORIRS_CHROME_EXEC_NATIVE_H

#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_handle.h"
#include "ui/torirs_chrome_protocol.h"

/** Boxes of the game's own interface the handle must not cover. */
#define NATIVE_BLOCKED_MAX 24

/** PlatformWindow_ChromeExecutor (platform/platform_window.h). */
struct PlatformWindow;
typedef struct ToriRSChromeExecutor (*ToriRSChromeNative_MakeExecutor)(
    struct PlatformWindow* platform);

/**
 * The plugin window over the chrome protocol. One at a time.
 *
 * This only binds: it allocates nothing and touches no platform object. The
 * executor is made by NativeShow, which the client calls once it has plugins
 * to show, so a client with none pays nothing.
 */
struct ToriRSChromeExec
ToriRSChromeExec_Native(void* platform, ToriRSChromeNative_MakeExecutor make);

/** Is the plugin window bound to one? */
int
ToriRSChromeExec_NativeActive(void);

/** The host has plugins to show: make the executor, and room for the rail. */
void
ToriRSChromeExec_NativeShow(void);

/** Is a handle standing over the game, so that NativeSetBlocked matters? */
int
ToriRSChromeExec_NativeWantsBlocked(void);

/** What the game has on the screen, in window pixels. */
void
ToriRSChromeExec_NativeSetBlocked(struct ToriRSChromeHandleBox const* blocked, int count);

void
ToriRSChromeExec_NativeShutdown(void);

#endif
