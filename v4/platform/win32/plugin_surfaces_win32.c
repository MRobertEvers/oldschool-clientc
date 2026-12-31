/* The surfaces of the plugins' window on Windows: child windows at the right of the client's own,
 * by v3's platform_win32_chrome.c. As platform/plugin_surfaces.c, but for the widths: here the
 * window already counts them in the display's pixels. To make pixels of them once more would be
 * right at 100 % alone, and at 150 % the page would hang over the rail. */
#include "platform/platform_window.h"
#include "platform/plugin_window.h"
#include "ui/torirs_chrome_exec_native.h"
#include "ui/uitree_debug_overlay.h"

struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window)
{
    struct ToriRSChromeNativeWindow const of = {
        .window = window,
        .executor = PlatformWindow_ChromeExecutor,
        .rail_open = PlatformWindow_ChromeRailOpen,
        .page_open = PlatformWindow_ChromeOpen,
        .page_close = PlatformWindow_ChromeClose,
        .rail_width = PlatformWindow_ChromeRailWidth,
        .page_width = PlatformWindow_ChromePageWidth,
    };
    struct ToriRSChromeExec const surfaces = ToriRSChromeExec_Native(&of);

    ToriRSChromeExec_NativeShow();
    return PluginWindow_New(&surfaces);
}

void
PluginWindow_CloseSurfaces(struct PluginWindow* w)
{
    if( !w )
        return;
    PluginWindow_Free(w);
    ToriRSChromeExec_NativeShutdown();
    ToriRSChrome_AdvanceTablesFree(); /* the rail has measured its letters, too */
}
