#include "platform/plugin_window.h"

#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "platform/plugin_handle.h"
#include "pluginwindow/plugin_window.h"
#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_exec_native.h"

#include <assert.h>
#include <string.h>

struct PluginWindow
{
    struct ToriRSChromeExec surfaces;
    bool page_is_open;
    uint32_t drawn_rail_version; /* PluginWindowContent's changes: these were drawn */
    uint32_t drawn_page_version;
    struct PluginWindowSize pushed_size;
    struct PluginHandle handle;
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
    if( w->page_is_open )
        w->surfaces.end(w->surfaces.user);
    w->page_is_open = false;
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
push_page_size(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus)
{
    struct PluginWindowSize now = { .scale = ToriRSChromeExec_NativeScaleQ() };
    int width;
    int height;

    if( w->page_is_open && w->surfaces.surface_size(w->surfaces.user, &width, &height) )
    {
        now.width = width;
        now.height = height;
    }
    if( memcmp(&now, &w->pushed_size, sizeof(now)) != 0 &&
        CmdBus_Push(bus, PLUGIN_WINDOW_RESIZED, &now, sizeof(now)) )
        w->pushed_size = now;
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
    push_page_size(w, bus);
    if( on->take_rail_snapshot_request && on->take_rail_snapshot_request(on->user) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_LOST_RAIL, NULL, 0);
    if( !w->page_is_open )
        return;
    if( on->surface_stale && on->surface_stale(on->user) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_LOST_PAGE, NULL, 0);
    while( on->surface_input(on->user, &input) )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_INPUT, &input, sizeof(input));
}

/* ---- what is shown ---- */

void
PluginWindow_KeepHandleClear(
    struct PluginWindow* w,
    struct Picture const* picture)
{
    assert(w);
    PluginHandle_KeepClear(&w->handle, picture);
}

static int
find_picture_pixels(
    void* shown,
    int id,
    uint32_t const** argb,
    int* width,
    int* height)
{
    struct PluginWindowContent const* const s = shown;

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
    struct PluginWindowContent const* shown)
{
    struct ToriRSChromeExec const* const on = &w->surfaces;

    if( shown->rail_change != w->drawn_rail_version && on->rail_sync(on->user, &shown->rail) )
        w->drawn_rail_version = shown->rail_change;
    for( int i = 0; i < shown->icon_count && on->rail_icon; i++ )
        (void)on->rail_icon(on->user, &shown->icons[i]);
}

static void
draw_page(
    struct PluginWindow* w,
    struct PluginWindowContent const* shown)
{
    struct ToriRSChromeExec const* const on = &w->surfaces;

    if( w->page_is_open && !shown->open )
        close_page(w);
    /* It may not be able to yet: then with the next picture. */
    if( !w->page_is_open && shown->open )
        w->page_is_open = on->begin(on->user) != 0;
    if( !w->page_is_open || shown->page_change == 0 || shown->page_change == w->drawn_page_version )
        return;
    w->drawn_page_version = shown->page_change;
    on->surface_prims(
        on->user,
        shown->page,
        shown->page_count,
        shown->page_width,
        shown->page_height,
        shown->page_scale,
        find_picture_pixels,
        (void*)shown);
}

static void
exchange_clipboard(
    struct ToriRS_CmdBus* bus,
    struct PluginWindowContent const* shown)
{
    char text[TORIRS_CHROME_INPUT_MAX * 4];
    int length;

    if( shown->clipboard_text )
        (void)PlatformClipboard_SetText(shown->clipboard_text);
    if( !shown->requests_clipboard )
        return;
    length = PlatformClipboard_GetText(text, sizeof(text));
    if( length > 0 )
        (void)CmdBus_Push(bus, PLUGIN_WINDOW_PASTED, text, (uint16_t)length);
}

void
PluginWindow_DrawContent(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus,
    struct PluginWindowContent const* shown)
{
    assert(w);
    assert(bus);
    assert(shown);
    draw_rail(w, shown);
    draw_page(w, shown);
    exchange_clipboard(bus, shown);
}
