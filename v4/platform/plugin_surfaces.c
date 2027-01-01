/* The surfaces of the plugins' window: beside the game, in the client's own (v3's native chrome).
 */
#include "platform/platform_window.h"
#include "platform/plugin_window.h"
#include "ui/torirs_chrome_exec_native.h"
#include "ui/torirs_chrome_scale_q.h"
#include "ui/uitree_debug_overlay.h"

#include <assert.h>
#include <stddef.h>

#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
/* The surfaces have the display's pixels, also where the game's canvas has fewer. */
static int
to_surface_pixels(
    struct PlatformWindow const* window,
    int width)
{
    /* It is read anew there, and so is not const. */
    struct PlatformWindow* const w = (struct PlatformWindow*)window;

    return width * ToriRSChromeExec_NativeScaleQ() / TORIRS_CHROME_SCALEQ_ONE /
           PlatformWindow_PixelDensity(w);
}

static int
measure_rail_width(struct PlatformWindow const* window)
{
    return to_surface_pixels(window, PlatformWindow_ChromeRailWidth(window));
}

static int
measure_page_width(struct PlatformWindow const* window)
{
    return to_surface_pixels(window, PlatformWindow_ChromePageWidth(window));
}

struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window)
{
    struct ToriRSChromeNativeWindow const of = {
        .window = window,
        .executor = PlatformWindow_ChromeExecutor,
        .rail_open = PlatformWindow_ChromeRailOpen,
        .page_open = PlatformWindow_ChromeOpen,
        .page_close = PlatformWindow_ChromeClose,
        .rail_width = measure_rail_width,
        .page_width = measure_page_width,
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
#else
struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window)
{
    (void)window;
    return NULL;
}

void
PluginWindow_CloseSurfaces(struct PluginWindow* w)
{
    assert(!w); /* there is none to open */
}

/* What the window's own code asks v3's surfaces. On Linux v3 has none, so there is no window, and
 * nobody calls these. */
int
ToriRSChromeExec_NativeWantsBlocked(void)
{
    assert(!"no surfaces");
    return 0;
}

int
ToriRSChromeExec_NativeWindowSize(
    int* out_w,
    int* out_h)
{
    (void)out_w;
    (void)out_h;
    assert(!"no surfaces");
    return 0;
}

int
ToriRSChromeExec_NativeScaleQ(void)
{
    assert(!"no surfaces");
    return TORIRS_CHROME_SCALEQ_ONE;
}

void
ToriRSChromeExec_NativeSetBlocked(
    struct ToriRSChromeHandleBox const* blocked,
    int count)
{
    (void)blocked;
    (void)count;
    assert(!"no surfaces");
}
#endif
