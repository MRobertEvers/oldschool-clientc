/*
 * The surfaces of the plugins' window in a browser: canvases, which v3's page makes and paints
 * (src/platform/platform_web_chrome.js). With a mouse the rail and the page stand beside the game;
 * on a phone they open over it, from a handle at the edge.
 *
 * At the rail's foot is a button more, for fullscreen. It is the page's own (fullscreen.js), and
 * the game hears nothing of it: it is added to the rail that the game has given, and its presses
 * are taken out of those that go to the game.
 */
#include "mem/torirs_mem.h"
#include "platform/platform_web_chrome.h"
#include "platform/plugin_window.h"
#include "platform/web/browser_page.h"
#include "ui/torirs_chrome_exec_native.h"
#include "ui/torirs_chrome_icons.h"
#include "ui/torirs_chrome_rail.h"
#include "ui/uitree_debug_overlay.h"

#include <assert.h>
#include <emscripten.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum
{
    FULLSCREEN_BUTTON = 1 /* its number on the rail. The game puts no button of its own there */
};

/* One page has one rail. NULL: it has none. */
static struct FullscreenRail
{
    struct ToriRSChromeExec surfaces;           /* v3's */
    struct ToriRSChromeRailSnapshot game_rail;  /* without the button */
    struct ToriRSChromeRailSnapshot drawn_rail; /* with it */
    bool has_game_rail;
    int fullscreen; /* enum BrowserFullscreen */
}* g_rail;

static int
draw_rail_with_button(void)
{
    struct ToriRSChromeRailSnapshot* const rail = &g_rail->drawn_rail;

    *rail = g_rail->game_rail;
    if( g_rail->fullscreen & BROWSER_FULLSCREEN_OFFERED )
        ToriRSChromeRailSnapshot_AddItem(
            rail,
            FULLSCREEN_BUTTON,
            "Fullscreen",
            TORIRS_CHROME_ICON_MAXIMISE,
            1,
            (g_rail->fullscreen & BROWSER_FULLSCREEN_ON) != 0,
            0);
    return g_rail->surfaces.rail_sync(g_rail->surfaces.user, rail);
}

static int
take_game_rail(
    void* user,
    struct ToriRSChromeRailSnapshot const* rail)
{
    (void)user;
    g_rail->game_rail = *rail;
    g_rail->has_game_rail = true;
    return draw_rail_with_button();
}

/* A press of the button is answered in the next frame after it: a browser still counts that as the
 * player's own doing, without which there is no fullscreen. */
static int
poll_game_presses(
    void* user,
    struct ToriRSChromeRailIntent* presses,
    int most)
{
    int const count = g_rail->surfaces.rail_poll(user, presses, most);
    int for_game = 0;

    for( int i = 0; i < count; i++ )
        if( presses[i].kind == TORIRS_CHROME_RAIL_INTENT_PRESS )
            BrowserPage_ToggleFullscreen();
        else
            presses[for_game++] = presses[i];
    return for_game;
}

/* The page says it whenever it is another: the browser leaves fullscreen by itself, too. */
EMSCRIPTEN_KEEPALIVE void
WebClient_SetFullscreen(int fullscreen)
{
    assert(g_rail);
    g_rail->fullscreen = fullscreen;
    if( g_rail->has_game_rail )
        (void)draw_rail_with_button();
}

struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window)
{
    struct ToriRSChromeNativeWindow const strip = {
        .window = window,
        .executor = PlatformWebChrome_Executor,
        .rail_open = PlatformWebChrome_RailOpen,
        .page_open = PlatformWebChrome_PageOpen,
        .page_close = PlatformWebChrome_PageClose,
        .rail_width = PlatformWebChrome_RailWidth,
        .page_width = PlatformWebChrome_PageWidth,
    };
    struct ToriRSChromeExec surfaces;

    assert(!g_rail);
    g_rail = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*g_rail));
    assert(g_rail);
    surfaces = g_rail->surfaces = ToriRSChromeExec_Native(&strip);
    surfaces.rail_sync = take_game_rail;
    surfaces.rail_poll = poll_game_presses;
    ToriRSChromeExec_NativeShow();
    BrowserPage_PutFullscreenOnRail();
    return PluginWindow_New(&surfaces);
}

/* A page's client is closed with the page; this is for one that does not start. */
void
PluginWindow_CloseSurfaces(struct PluginWindow* w)
{
    if( !w )
        return;
    BrowserPage_TakeFullscreenOffRail();
    PluginWindow_Free(w);
    ToriRSChromeExec_NativeShutdown();
    ToriRSChrome_AdvanceTablesFree();
    ToriMem_Free(ToriMem_Process(), g_rail);
    g_rail = NULL;
}
