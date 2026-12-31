#include "platform/plugin_window.h"

#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "pluginpage/plugin_window.h"
#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_exec_native.h"

#include <assert.h>
#include <string.h>

struct PluginWindow
{
    struct ToriRSChromeExec surfaces;
    bool open;
    uint32_t rail_drawn; /* PluginWindowShown's changes: these were drawn */
    uint32_t page_drawn;
    struct PluginWindowSize told;
};

struct PluginWindow*
PluginWindow_New(struct ToriRSChromeExec const* surfaces)
{
    struct PluginWindow* const w = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*w));

    assert(w);
    assert(surfaces);
    w->surfaces = *surfaces;
    return w;
}

static void
close_page(struct PluginWindow* w)
{
    if( w->open )
        w->surfaces.end(w->surfaces.user);
    w->open = false;
}

void
PluginWindow_Free(struct PluginWindow* w)
{
    if( !w )
        return;
    close_page(w);
    ToriMem_Free(ToriMem_Process(), w);
}

/* ---- what was done ---- */

static void
tell_size(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus)
{
    struct PluginWindowSize now = { .scale = ToriRSChromeExec_NativeScaleQ() };
    int width;
    int height;

    if( w->open && w->surfaces.surface_size(w->surfaces.user, &width, &height) )
    {
        now.width = width;
        now.height = height;
    }
    if( memcmp(&now, &w->told, sizeof(now)) != 0 &&
        CmdBus_Push(bus, PLUGIN_WINDOW_RESIZED, &now, sizeof(now)) )
        w->told = now;
}

void
PluginWindow_CollectInput(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus)
{
    struct ToriRSChromeExec const* const on = &w->surfaces;
    struct ToriRSChromeRailIntent presses[8];
    struct ToriRSChromeSurfaceInput input;
    int const count = on->rail_poll(on->user, presses, 8); /* it has its events here, all of them */

    assert(bus);
    for( int i = 0; i < count; i++ )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_PRESSED, &presses[i], sizeof(presses[i]));
    tell_size(w, bus);
    if( on->take_rail_snapshot_request && on->take_rail_snapshot_request(on->user) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_LOST_RAIL, NULL, 0);
    if( !w->open )
        return;
    if( on->surface_stale && on->surface_stale(on->user) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_LOST_PAGE, NULL, 0);
    while( on->surface_input(on->user, &input) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_INPUT, &input, sizeof(input));
}

/* ---- what is shown ---- */

static int
pixels_of(
    void* shown,
    int id,
    uint32_t const** argb,
    int* width,
    int* height)
{
    struct PluginWindowShown const* const s = shown;

    for( int i = 0; i < s->picture_count; i++ )
        if( s->pictures[i].id == id )
        {
            *argb = s->pictures[i].argb;
            *width = s->pictures[i].width;
            *height = s->pictures[i].height;
            return *argb != NULL;
        }
    return 0;
}

static void
draw_rail(
    struct PluginWindow* w,
    struct PluginWindowShown const* shown)
{
    struct ToriRSChromeExec const* const on = &w->surfaces;

    if( shown->rail_change != w->rail_drawn && on->rail_sync(on->user, &shown->rail) )
        w->rail_drawn = shown->rail_change;
    for( int i = 0; i < shown->icon_count && on->rail_icon; i++ )
        (void)on->rail_icon(on->user, &shown->icons[i]);
}

static void
draw_page(
    struct PluginWindow* w,
    struct PluginWindowShown const* shown)
{
    struct ToriRSChromeExec const* const on = &w->surfaces;

    if( w->open && !shown->open )
        close_page(w);
    /* It may not be able to yet: then with the next picture. */
    if( !w->open && shown->open )
        w->open = on->begin(on->user) != 0;
    if( !w->open || shown->page_change == 0 || shown->page_change == w->page_drawn )
        return;
    w->page_drawn = shown->page_change;
    on->surface_prims(
        on->user,
        shown->page,
        shown->page_count,
        shown->page_width,
        shown->page_height,
        shown->page_scale,
        pixels_of,
        (void*)shown);
}

static void
use_clipboard(
    struct ToriRS_CmdBus* bus,
    struct PluginWindowShown const* shown)
{
    char text[TORIRS_CHROME_INPUT_MAX * 4];
    int length;

    if( shown->copied )
        (void)PlatformClipboard_SetText(shown->copied);
    if( !shown->wants_clipboard )
        return;
    length = PlatformClipboard_GetText(text, sizeof(text));
    if( length > 0 )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_PASTED, text, (uint16_t)length);
}

void
PluginWindow_Show(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus,
    struct PluginWindowShown const* shown)
{
    assert(w);
    assert(bus);
    assert(shown);
    draw_rail(w, shown);
    draw_page(w, shown);
    use_clipboard(bus, shown);
}
