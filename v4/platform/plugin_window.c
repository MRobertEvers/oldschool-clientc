/*
 * What is in the window is v3's, unchanged: its panel (plugin/torirs_plugin_panel.u.c) keeps the
 * page in its chrome toolkit, and surfaces of the platform's (struct ToriRSChromeExec) show it. It
 * is no part of the canvas, so nothing of the game's picture knows of it.
 *
 * v3's file takes a `struct App`. Here that is the few things of it which the file uses.
 */
#include "platform/plugin_window.h"

#include "game/plugin_window.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "perf/frame_clock.h"
#include "platform/platform_clipboard.h"
#include "platform/platform_io.h"
#include "platform/platform_renderer_soft3d.h"
#include "plugin/plugin_panel.h"
#include "plugin/torirs_plugin_host.h"
#include "render/panel_overlay_stage.h"
#include "render/redraw_request.h"
#include "render/torirs_frame.h"
#include "revconfig/revconfig.h"
#include "sideapp/side_app.h"
#include "toridraw.h"
#include "ui/chrome_compositor.h"
#include "ui/torirs_chrome_bake.h"
#include "ui/torirs_chrome_exec_native.h"
#include "ui/torirs_chrome_panel_draw.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct App
{
    struct ToriRS_PluginHost* plugins;
    struct PluginPanel* plugin_win;
    struct PanelOverlayStage* panel_wells; /* what a plugin draws on its page */
    struct ChromeCompositor* chrome_compositor;
    struct RedrawRequest redraw_request; /* nobody reads it: the window is its own */
    struct
    {
        struct FrameClockSerial serial;
    } frame_clock;
    /* What v3 has besides, for a page that is drawn into the canvas. */
    struct ToriDraw_Scene* scene;
    struct
    {
        Platform_IO* px;
    } load_queue;
    struct SideApps* side_apps;
    /* ---- v4's ---- */
    struct GameCore const* core; /* has the plugins' pictures */
};

/* ---- what v3's file calls ---- */

int
app_plugin_page_surface(
    struct App const* app,
    int* out_w,
    int* out_h);
int
app_plugin_panel_overlay_visible(
    struct App const* app,
    int index,
    struct UITreeEntityOverlay* out);

static int
App_MapEditorOpen(struct App const* app)
{
    (void)app;
    return 0;
}

static int
app_text_input_focused(struct App const* app)
{
    (void)app;
    return 0;
}

static struct App*
app_from_side_app_host(struct SideAppHost* host)
{
    (void)host;
    assert(!"v4 has no side apps");
    return NULL;
}

static int
app_measure_text_cb(
    void* app,
    int font,
    char const* text)
{
    (void)app;
    (void)font;
    (void)text;
    assert(!"only a page in a browser is made into pixels here");
    return 0;
}

static void
app_side_app_deliver_keys(
    struct App* app,
    struct LibToriRS_Input* input,
    enum SideAppPhase phase)
{
    (void)app;
    (void)input;
    (void)phase;
}

static void
app_chrome_route_input(
    struct App* app,
    struct ToriRSChrome* ui,
    struct LibToriRS_Input* input)
{
    (void)app;
    (void)ui;
    (void)input;
    assert(!"the page is never in the canvas");
}

/* ---- keys ---- */

static int
edit_of(int key)
{
    switch( key )
    {
    case TORIRS_OSRSKEY_BACKSPACE:
        return TORIRS_CHROME_KEY_BACKSPACE;
    case TORIRS_OSRSKEY_DELETE:
        return TORIRS_CHROME_KEY_DELETE;
    case TORIRS_OSRSKEY_ENTER:
        return TORIRS_CHROME_KEY_ENTER;
    case TORIRS_OSRSKEY_ESCAPE:
        return TORIRS_CHROME_KEY_ESCAPE;
    case 96:
        return TORIRS_CHROME_KEY_LEFT;
    case 97:
        return TORIRS_CHROME_KEY_RIGHT;
    case 98:
        return TORIRS_CHROME_KEY_UP;
    case 99:
        return TORIRS_CHROME_KEY_DOWN;
    case 102:
        return TORIRS_CHROME_KEY_HOME;
    case 103:
        return TORIRS_CHROME_KEY_END;
    default:
        return TORIRS_CHROME_KEY_NONE;
    }
}

/* All, copy, cut and paste, in the field that is typed into. */
static void
take_chord(
    struct ToriRSChrome* ui,
    struct LibToriRS_Input* input)
{
    char text[TORIRS_CHROME_INPUT_MAX * 4];
    int const field = ToriRSChrome_InputFocused(ui);

    if( LibToriRS_Input_IsKeyDown(input, TORIRSK_A) )
        (void)ToriRSChrome_InputSelectAll(ui);
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_C) )
        (void)PlatformClipboard_SetText(ToriRSChrome_Text(ui, field));
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_X) )
    {
        if( ToriRSChrome_InputAllSelected(ui) &&
            PlatformClipboard_SetText(ToriRSChrome_Text(ui, field)) )
            (void)ToriRSChrome_KeyEdit(ui, TORIRS_CHROME_KEY_DELETE);
    }
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_V) )
    {
        if( PlatformClipboard_GetText(text, sizeof(text)) > 0 )
            (void)ToriRSChrome_InputInsertText(ui, text);
    }
}

static void
app_chrome_route_keys(
    struct App* app,
    struct ToriRSChrome* ui,
    struct LibToriRS_Input* input)
{
    bool const chord = ToriRSChrome_InputFocused(ui) >= 0 &&
                       LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL) &&
                       !LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT);

    if( chord )
        take_chord(ui, input);
    for( int i = 0; i < input->key_event_count; i++ )
    {
        struct LibToriRS_KeyEvent const* const key = &input->key_events[i];
        int const edit = edit_of(key->key_typed);

        if( key->key_pressed >= 32 && key->key_pressed < 127 )
        {
            if( !chord )
                (void)ToriRSChrome_KeyChar(ui, key->key_pressed);
        }
        else if( edit != TORIRS_CHROME_KEY_NONE )
            (void)ToriRSChrome_KeyEdit(ui, edit);
    }
}

/* ---- the page, on the platform's surface ---- */

static int
picture_of(
    void* user,
    int id,
    uint32_t const** argb,
    int* width,
    int* height)
{
    return GameCore_PluginPicture(((struct App const*)user)->core, id, argb, width, height);
}

/* What the plugin has drawn on it, as entries of the page. */
static int
add_drawn(
    struct App* app,
    int count)
{
    struct UITreeEntityOverlay item;
    struct ToriRSChromePrim* prim;

    for( int i = 0; i < PanelOverlayStage_KeptCount(app->panel_wells) &&
                    count < CHROME_COMPOSITOR_SURFACE_PRIMS_MAX;
         i++ )
    {
        prim = ChromeCompositor_SurfaceSlot(app->chrome_compositor, count);
        if( !app_plugin_panel_overlay_visible(app, i, &item) ||
            !ToriRSChromePanelDraw_ToChromePrim(&item, prim) )
            continue;
        if( prim->kind == TORIRS_CHROME_PRIM_TEXT )
            prim->text = PanelOverlayStage_KeptText(app->panel_wells, i);
        count++;
    }
    return count;
}

/* Only when something of it is another. */
static void
app_chrome_plugin_surface_present(struct App* app)
{
    struct ToriRSChromeExec const* const exec = &app->plugin_win->sync.exec;
    struct ToriRSChrome* const ui = &app->plugin_win->ui;
    uint32_t const drawn = PanelOverlayStage_Revision(app->panel_wells);
    struct ToriRSChromePrim const* prims;
    int width;
    int height;
    int count;
    int own; /* before what hangs over the page: a list that is open, a tooltip */

    if( !exec->surface_prims || !app_plugin_page_surface(app, &width, &height) )
        return;
    if( !(exec->surface_stale && exec->surface_stale(exec->user)) &&
        ChromeCompositor_SurfaceFor(
            app->chrome_compositor, ui->build_serial, drawn, width, height) )
        return;
    prims = ToriRSChrome_Prims(ui, &count);
    own = ToriRSChrome_OverlayPrimStart(ui);
    count = ChromeCompositor_SurfaceAppend(
        app->chrome_compositor,
        add_drawn(app, ChromeCompositor_SurfaceLists(app->chrome_compositor, prims, own)),
        prims + own,
        count - own);
    exec->surface_prims(
        exec->user,
        ChromeCompositor_SurfacePrims(app->chrome_compositor),
        count,
        width,
        height,
        ToriRSChrome_ScaleQ(ui),
        picture_of,
        app);
    ChromeCompositor_SurfaceCommit(app->chrome_compositor, ui->build_serial, drawn, width, height);
}

#include "plugin/torirs_plugin_panel.u.c"

/* ---- */

struct PluginWindow
{
    struct ToriRSChromeExec surfaces;
    struct PluginWindowDoor door;
    struct GameCore* core;
    struct App* app; /* NULL: there are no plugins, and `button` is there */
    struct ToriRSChromeRailSync button;
    bool pressed; /* so the page opens as soon as they have started */
};

static void
fit_scale(struct App* app)
{
    struct ToriRSChrome* const ui = &app->plugin_win->ui;
    int const scale = ToriRSChromeExec_NativeScaleQ();

    if( scale && ToriRSChrome_ScaleQ(ui) != scale )
        ToriRSChrome_SetScaleQ(ui, scale);
}

/* An empty window (v3: app_debug_overlay_init, App_SetPluginChromeExec). */
static void
configure(
    struct PluginPanel* panel,
    struct ToriRSChromeExec const* surfaces)
{
    ToriRSChrome_Init(&panel->ui);
    /* By which it knows how wide the margins are. */
    for( int i = 0; i < TORIRS_CHROME_SKIN_SLOT_COUNT && i < ToriRSChromeSkin_Count(); i++ )
        ToriRSChrome_SetSkinAvailable(&panel->ui, i, 1);
    ToriRSChrome_SetTheme(&panel->ui, &torirs_chrome_theme_graphite);
    ToriRSChromeShell_Init(&panel->shell, 320);
    ToriRSChromeRailSync_Init(&panel->rail);
    panel->built_for = panel->built_rev = -1;
    panel->exec_pending = *surfaces;
    panel->exec_kind = TORIRS_CHROME_EXEC_BUFFER;
    panel->exec_logged_kind = -1;
    /* These are v3's file's own; another client in this process may have left them. */
    g_plugin_page = g_plugin_page_built = -1;
    g_plugin_fullscreen = g_plugin_fullscreen_built = 0;
}

static void
press_button(struct PluginWindow* w)
{
    struct AppPluginRailDrainResult drained;
    struct ToriRSChromeRailSnapshot rail;

    if( !w->button.primed )
    {
        ToriRSChromeRailSnapshot_Init(&rail);
        rail.selection_generation = 1;
        (void)ToriRSChromeRailSnapshot_AddManage(
            &rail, TORIRS_CHROME_SHELL_PAGE_MANAGE, "Manage Plugins");
        (void)ToriRSChromeRailSync_Run(&w->button, &w->surfaces, &rail);
    }
    AppPluginRailRoute_Drain(&w->surfaces, 1, &drained);
    if( !drained.have_select )
        return;
    w->pressed = true;
    GameCore_LoadAllPlugins(w->core);
}

static void
let_go(struct PluginWindow* w)
{
    struct App* const app = w->app;

    if( !app )
        return;
    app_plugin_window_set_open(app, 0);
    ToriRSChromeSync_Free(&app->plugin_win->sync);
    PluginPanel_Free(app->plugin_win);
    ToriRSChrome_AdvanceTablesFree(); /* how wide each letter is: nobody else has such a page */
    ChromeCompositor_Free(app->chrome_compositor);
    ToriMem_Free(ToriMem_Plugins(), app);
    w->app = NULL;
}

static void
show(
    void* user,
    struct GameCore* core,
    struct ToriRS_PluginHost* plugins,
    struct PanelOverlayStage* drawn)
{
    struct PluginWindow* const w = user;
    struct App* app;

    let_go(w);
    ToriRSChromeRailSync_Init(&w->button);
    w->core = core;
    if( !plugins )
        return;
    assert(drawn);
    app = w->app = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app));
    assert(app);
    app->plugins = plugins;
    app->panel_wells = drawn;
    app->core = core;
    app->plugin_win = PluginPanel_Create();
    /* Not made by its own Create, which wants v3's software renderer: here only the list of a
     * surface is kept in it. */
    app->chrome_compositor = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*app->chrome_compositor));
    assert(app->chrome_compositor);
    configure(app->plugin_win, &w->surfaces);
}

static void
frame(
    void* user,
    struct LibToriRS_Input* input,
    uint64_t step)
{
    struct PluginWindow* const w = user;

    if( !w->app )
        press_button(w);
    if( !w->app || !PluginHost_Started(w->app->plugins) )
        return;
    fit_scale(w->app);
    if( w->pressed )
    {
        app_plugin_page_select(w->app, -1, APP_PLUGIN_VIEW_SETTINGS);
        app_plugin_window_set_open(w->app, 1);
    }
    w->pressed = false;
    w->app->frame_clock.serial.logic_cycle = step;
    app_plugin_panel_tick(w->app, input);
}

static bool
has_keys(void* user)
{
    struct App const* const app = ((struct PluginWindow*)user)->app;

    return app && app->plugin_win->visible && ToriRSChrome_InputFocused(&app->plugin_win->ui) >= 0;
}

struct PluginWindow*
PluginWindow_New(struct ToriRSChromeExec const* surfaces)
{
    struct PluginWindow* const w = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*w));

    assert(w);
    assert(surfaces);
    w->surfaces = *surfaces;
    w->door =
        (struct PluginWindowDoor){ .user = w, .show = show, .frame = frame, .has_keys = has_keys };
    return w;
}

void
PluginWindow_Free(struct PluginWindow* w)
{
    if( !w )
        return;
    assert(!w->app); /* the game has said that there are no plugins any more */
    ToriMem_Free(ToriMem_Plugins(), w);
}

struct PluginWindowDoor const*
PluginWindow_Callbacks(struct PluginWindow const* w)
{
    assert(w);
    return &w->door;
}
