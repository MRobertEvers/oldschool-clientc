#ifndef SRC_PLATFORM_PLATFORM_WIN32_CHROME_H
#define SRC_PLATFORM_PLATFORM_WIN32_CHROME_H

/* Win32-only seams of the plugin chrome: the native executor's, and those of
 * the browser-backed child it is to replace. */

#include "ui/torirs_chrome_protocol.h"

#include <stdbool.h>
#include <stdint.h>

struct PlatformWindow;
struct ToriRSChromeRailIcon;
struct ToriRSChromeRailIntent;
struct ToriRSChromeRailSnapshot;

/* Two class-extra LONG_PTRs publish the game inset without coupling D3D9 to
 * PlatformWindow's private layout structure.  The magic keeps an arbitrary
 * HWND used by a renderer probe from treating its own class-extra word as an
 * inset. */
#define TORIRS_WIN32_CHROME_EXTRA_MAGIC_OFFSET 0
#define TORIRS_WIN32_CHROME_EXTRA_RESERVED_OFFSET ((int)sizeof(intptr_t))
#define TORIRS_WIN32_CHROME_EXTRA_MAGIC ((intptr_t)UINT32_C(0x54524348))

/** The Windows executor of the chrome protocol, over the client's HWND. */
struct ToriRSChromeExecutor
PlatformWin32Chrome_Executor(void* native_window);

/** A WM_MOUSEWHEEL the client's window got with the pointer over the chrome:
 *  before Windows 10 the wheel goes to the window with the keyboard. @return 1
 *  when it was the chrome's. */
int
PlatformWin32Chrome_TakesWheel(uintptr_t wparam, intptr_t lparam);

/** The client area is `client_w` wide now: the docked surfaces go with its
 *  right side, while Windows' own resize loop holds up the next surface list.
 *  The size may have been seen, and the list sent, before Windows said so. */
void
PlatformWin32Chrome_Slide(void* native_window, int client_w);

/** The window's DPI (96 = 100 %); 96 where the system cannot say (XP). */
int
PlatformWin32_WindowDpi(void* native_window);

/** The one persistent attached browser-container child. */
void*
PlatformWindow_Win32ChromeHandle(struct PlatformWindow* platform);

/**
 * Size available to the game, excluding the persistent rail and open page.
 * D3D9 uses this rather than the top-level HWND's full client size so its one
 * renderer never draws underneath the attached chrome child.
 */
bool
PlatformWindow_Win32GameClientSize(
    void* native_window, int* out_width, int* out_height);

/**
 * Persistent rail presentation.  These remain valid while the selected page
 * executor is stopped: the rail is application chrome owned by the main HWND,
 * not a child of the currently mounted plugin page.
 */
void PlatformWindow_Win32ChromeRailSync(
    struct PlatformWindow* platform,
    struct ToriRSChromeRailSnapshot const* snapshot);
void PlatformWindow_Win32ChromeRailIcon(
    struct PlatformWindow* platform,
    struct ToriRSChromeRailIcon const* icon);
int PlatformWindow_Win32ChromeRailPoll(
    struct PlatformWindow* platform,
    struct ToriRSChromeRailIntent* out,
    int max);

#if defined(TORIRS_WIN32_GDI_TEST_API)
void*
PlatformWindow_Win32TestRailHandle(struct PlatformWindow* platform);
int PlatformWindow_Win32TestBitmapFileCount(
    struct PlatformWindow* platform);
bool PlatformWindow_Win32TestBitmapRevisionExists(
    struct PlatformWindow* platform, char const* key, uint32_t revision);
void* PlatformWindow_Win32TestBitmapLock(
    struct PlatformWindow* platform, char const* key, uint32_t revision);
#endif

#if defined(TORIRS_WIN32_BROWSER_CAPTURE_API)
/** Deterministic production-view capture used by the Windows runtime harness.
 * Status is 0 while pending, 1 on success and -1 on failure. */
bool PlatformWindow_Win32BrowserCapturePng(
    struct PlatformWindow* platform, char const* path);
int PlatformWindow_Win32BrowserCaptureStatus(
    struct PlatformWindow const* platform);
#endif

#endif
