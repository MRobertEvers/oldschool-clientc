/*
 * The page's own controls on the plugin chrome's rail. What they do and what
 * state they are in is the page's (index.html, torirsPageView): the browser
 * leaves fullscreen by itself, and full canvas is remembered there.
 */

#include "platform/platform_web_items.h"

#include "ui/torirs_chrome_icons.h"
#include "ui/torirs_chrome_items.h"

#include <assert.h>
#include <emscripten.h>
#include <stddef.h>

/** index.html's torirsPageView says these. */
enum WebPageView
{
    WEB_PAGE_FULL_CANVAS = 1,
    WEB_PAGE_FULLSCREEN = 2,
    /** This browser has something to offer for it. */
    WEB_PAGE_FULLSCREEN_OFFERED = 4
};

static struct ToriRSChromeItems* g_items;
static int g_full_canvas;
static int g_fullscreen;

/** @return what the page shows, -1 for a page without these controls. */
EM_JS(int, web_items_open, (void), {
  const view = globalThis.torirsPageView;
  return view ? view.onRail(function(state) { Module._torirs_web_page_view(state); }) : -1;
});

EM_JS(void, web_items_close, (void), { globalThis.torirsPageView.offRail(); });

/* On the next frame after the press, which a browser still counts as the
 * person's own doing. */
EM_JS(void, web_items_full_canvas, (void), { globalThis.torirsPageView.fullCanvas(); });
EM_JS(void, web_items_fullscreen, (void), { globalThis.torirsPageView.fullscreen(); });

/** The page says it whenever it changes, between two frames. */
EMSCRIPTEN_KEEPALIVE void
torirs_web_page_view(int state)
{
    if( !g_items )
        return;
    ToriRSChromeItems_SetOn(g_items, g_full_canvas, state & WEB_PAGE_FULL_CANVAS);
    ToriRSChromeItems_SetOn(g_items, g_fullscreen, state & WEB_PAGE_FULLSCREEN);
    ToriRSChromeItems_SetHidden(g_items, g_fullscreen, !(state & WEB_PAGE_FULLSCREEN_OFFERED));
}

static void
web_items_pressed(void* user, int item)
{
    (void)user;
    if( item == g_full_canvas )
        web_items_full_canvas();
    else
        web_items_fullscreen();
}

#if defined(TORIRS_MEMTRACE)
/* ---- the heap profile ---------------------------------------------------- */

enum WebHeapControl
{
    WEB_HEAP_VIEW = 1,
    WEB_HEAP_SAVE
};

EM_JS(void, web_items_memtrace, (int save), {
  if (save) { globalThis.torirsMemtrace.save(); } else { globalThis.torirsMemtrace.view(); }
});

static void
web_heap_build(void* user, struct ToriRSChromeItemPage* page)
{
    (void)user;
    ToriRSChrome_Label(page->ui, page->panel, "Either one ends the recording.");
    ToriRSChromeItemPage_Control(
        page, WEB_HEAP_VIEW, ToriRSChrome_Button(page->ui, page->panel, "Open viewer"));
    ToriRSChromeItemPage_Control(
        page, WEB_HEAP_SAVE, ToriRSChrome_Button(page->ui, page->panel, "Save .bin"));
}

static void
web_heap_event(void* user, struct ToriRSChromeItemEvent const* event)
{
    (void)user;
    web_items_memtrace(event->control == WEB_HEAP_SAVE);
}
#endif

void
PlatformWebItems_Open(struct ToriRSChromeItems* items)
{
    struct ToriRSChromeItemDef const full_canvas = {
        .kind = TORIRS_CHROME_ITEM_TOGGLE,
        .title = "Full canvas",
        .icon = TORIRS_CHROME_ICON_TOOL_RECT,
        .pressed = web_items_pressed,
    };
    struct ToriRSChromeItemDef const fullscreen = {
        .kind = TORIRS_CHROME_ITEM_TOGGLE,
        .title = "Fullscreen",
        .icon = TORIRS_CHROME_ICON_MAXIMISE,
        .pressed = web_items_pressed,
    };
    int state;

    assert(items);
    if( g_items )
        return;
    state = web_items_open();
    if( state < 0 )
        return;
#if defined(TORIRS_MEMTRACE)
    {
        struct ToriRSChromeItemDef const heap = {
            .kind = TORIRS_CHROME_ITEM_VIEW,
            .title = "Heap profile",
            .icon = TORIRS_CHROME_ICON_LAYERS,
            .build = web_heap_build,
            .event = web_heap_event,
        };

        (void)ToriRSChromeItems_Add(items, &heap);
    }
#endif
    g_full_canvas = ToriRSChromeItems_Add(items, &full_canvas);
    g_fullscreen = ToriRSChromeItems_Add(items, &fullscreen);
    g_items = items;
    torirs_web_page_view(state);
}

void
PlatformWebItems_Close(void)
{
    if( !g_items )
        return;
    g_items = NULL;
    web_items_close();
}
