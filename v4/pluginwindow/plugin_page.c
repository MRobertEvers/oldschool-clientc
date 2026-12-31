/*
 * v3's file takes a `struct App`. Here that is the few things of it which the file uses. It draws
 * on what v3 calls an executor (ui/torirs_chrome_exec.h), a table that only it calls: this one
 * keeps what is drawn, and has what the platform has told.
 */
#include "pluginwindow/plugin_page.h"

#include "input/torirs_input.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "perf/frame_clock.h"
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
#include "ui/torirs_chrome_exec.h"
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
        void* px;
    } load_queue;
    struct SideApps* side_apps;
};

enum
{
    MAX_RAIL_PRESSES = 32, /* of the rail in one frame: v3's own does not ask for more */
    MAX_PASTED_BYTES = TORIRS_CHROME_INPUT_MAX * 4
};

struct PluginPage
{
    struct ToriRSChromeExec surfaces;
    struct App* app; /* NULL: there are no plugins, and `button` is there */
    struct ToriRSChromeRailSync plugins_button;
    bool opens_when_started; /* so the page opens as soon as they have started */
    /* ---- what the platform has said ---- */
    struct PluginWindowSize size;
    struct ToriRSChromeSurfaceInput* input; /* of this frame */
    int input_count;
    int input_cap;
    int input_taken;
    struct ToriRSChromeRailIntent presses[MAX_RAIL_PRESSES];
    int press_count;
    bool rail_is_lost;
    bool page_is_lost;
    /* ---- what is shown ---- */
    struct PluginWindowContent shown;
    struct ToriRSChromeRailIcon* icons; /* only while there are new ones: they are large */
    struct PluginWindowSprite* sprites;
    int sprite_capacity;
    int next_sprite;
    uint32_t page_version;
    char clipboard_text[TORIRS_CHROME_INPUT_MAX];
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
find_edit_key(int key)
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

static void
request_clipboard_copy(
    struct PluginPage* p,
    struct ToriRSChrome* ui)
{
    snprintf(
        p->clipboard_text,
        sizeof(p->clipboard_text),
        "%s",
        ToriRSChrome_Text(ui, ToriRSChrome_InputFocused(ui)));
    p->shown.clipboard_text = p->clipboard_text;
}

/* All, copy, cut and paste, in the field that is typed into. */
static void
handle_clipboard_chord(
    struct PluginPage* p,
    struct ToriRSChrome* ui,
    struct LibToriRS_Input* input)
{
    if( LibToriRS_Input_IsKeyDown(input, TORIRSK_A) )
        (void)ToriRSChrome_InputSelectAll(ui);
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_C) )
        request_clipboard_copy(p, ui);
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_X) )
    {
        if( ToriRSChrome_InputAllSelected(ui) )
        {
            request_clipboard_copy(p, ui);
            (void)ToriRSChrome_KeyEdit(ui, TORIRS_CHROME_KEY_DELETE);
        }
    }
    else if( LibToriRS_Input_IsKeyDown(input, TORIRSK_V) )
        p->shown.requests_clipboard = true;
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
        handle_clipboard_chord(app->plugin_win->sync.exec.user, ui, input);
    for( int i = 0; i < input->key_event_count; i++ )
    {
        struct LibToriRS_KeyEvent const* const key = &input->key_events[i];
        int const edit = find_edit_key(key->key_typed);

        if( key->key_pressed >= 32 && key->key_pressed < 127 )
        {
            if( !chord )
                (void)ToriRSChrome_KeyChar(ui, key->key_pressed);
        }
        else if( edit != TORIRS_CHROME_KEY_NONE )
            (void)ToriRSChrome_KeyEdit(ui, edit);
    }
}

/* ---- the page as a list ---- */

/* What the plugin has drawn on it, as entries of the page. */
static int
append_plugin_drawing(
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
        append_plugin_drawing(
            app, ChromeCompositor_SurfaceLists(app->chrome_compositor, prims, own)),
        prims + own,
        count - own);
    exec->surface_prims(
        exec->user,
        ChromeCompositor_SurfacePrims(app->chrome_compositor),
        count,
        width,
        height,
        ToriRSChrome_ScaleQ(ui),
        NULL,
        NULL);
    ChromeCompositor_SurfaceCommit(app->chrome_compositor, ui->build_serial, drawn, width, height);
}

/* What a plugin draws on its page v3 makes into pixels, for a page in a browser. Here it is in the
 * page's list, and this is never called. */
#define UNREACHABLE_RENDERER(frame) ((void)(frame), assert(!"no renderer is here"))
#define ToriPlatform_Renderer_Soft3D_Init(...) UNREACHABLE_RENDERER(0)
#define ToriPlatform_Renderer_Soft3D_Execute(...) UNREACHABLE_RENDERER(0)
#define ToriRS_FrameInit(frame) UNREACHABLE_RENDERER(frame)
#define ToriRS_FrameSetCanvas(...) UNREACHABLE_RENDERER(0)
#define ToriRS_FrameSetEmit(...) UNREACHABLE_RENDERER(0)
#define ToriRS_FrameSetScene(...) UNREACHABLE_RENDERER(0)
#define ToriRS_FrameBegin(...) UNREACHABLE_RENDERER(0)
#define ToriRS_FrameNextCommand(frame, command) ((void)(command), 0)
#define ToriRS_FrameEnd(...) UNREACHABLE_RENDERER(0)
#define ToriDraw_SceneFontGet(...) NULL

/* v3's page in a browser asks whether its server of files is there. */
static int
is_file_server_reachable(void const* server)
{
    (void)server;
    return 1;
}
#define Platform_IO_ServerReachable is_file_server_reachable

#include "plugin/torirs_plugin_panel.u.c"

/* ---- what v3 draws on ---- */

static int
open_page(void* user)
{
    struct PluginPage* const p = user;

    p->shown.open = true;
    p->shown.page_change = 0;
    return 1;
}

static void
close_page(void* user)
{
    struct PluginPage* const p = user;

    p->shown.open = false;
    p->shown.page_change = 0;
    p->shown.page = NULL;
    p->shown.page_count = p->shown.picture_count = 0;
}

static int
read_page_size(
    void* user,
    int* width,
    int* height)
{
    struct PluginPage const* const p = user;

    if( !p->shown.open || p->size.width <= 0 || p->size.height <= 0 )
        return 0;
    *width = p->size.width;
    *height = p->size.height;
    return 1;
}

static int
take_page_input(
    void* user,
    struct ToriRSChromeSurfaceInput* out)
{
    struct PluginPage* const p = user;

    if( p->input_taken == p->input_count )
        return 0;
    *out = p->input[p->input_taken++];
    return 1;
}

static void
add_picture_once(
    struct PluginPage* p,
    int id)
{
    for( int i = 0; i < p->shown.picture_count; i++ )
        if( p->sprites[i].id == id )
            return;
    if( p->shown.picture_count == p->sprite_capacity )
    {
        p->sprite_capacity = p->sprite_capacity ? p->sprite_capacity * 2 : 16;
        p->sprites = ToriMem_Realloc(
            ToriMem_Plugins(), p->sprites, (size_t)p->sprite_capacity * sizeof(*p->sprites));
        assert(p->sprites);
    }
    p->sprites[p->shown.picture_count++] = (struct PluginWindowSprite){ .id = id };
}

static void
store_page_list(
    void* user,
    struct ToriRSChromePrim const* list,
    int count,
    int width,
    int height,
    int scale,
    ToriRSChromeNative_Pixels no_pixels,
    void* no_user)
{
    struct PluginPage* const p = user;
    struct PluginWindowContent* const shown = &p->shown;

    shown->page = list;
    shown->page_count = count;
    shown->page_width = width;
    shown->page_height = height;
    shown->page_scale = scale;
    shown->page_change = ++p->page_version;
    shown->picture_count = p->next_sprite = 0;
    for( int i = 0; i < count; i++ )
        if( list[i].kind == TORIRS_CHROME_PRIM_SPRITE && list[i].sprite_scene_id > 0 )
            add_picture_once(p, list[i].sprite_scene_id);
    shown->pictures = p->sprites;
    p->page_is_lost = false;
}

static int
is_page_lost(void* user)
{
    return ((struct PluginPage const*)user)->page_is_lost;
}

static int
store_rail(
    void* user,
    struct ToriRSChromeRailSnapshot const* rail)
{
    struct PluginPage* const p = user;

    p->shown.rail = *rail;
    p->shown.rail_change++;
    return 1;
}

static int
store_rail_icon(
    void* user,
    struct ToriRSChromeRailIcon const* icon)
{
    struct PluginPage* const p = user;

    p->icons = ToriMem_Realloc(
        ToriMem_Plugins(), p->icons, (size_t)(p->shown.icon_count + 1) * sizeof(*p->icons));
    assert(p->icons);
    p->icons[p->shown.icon_count++] = *icon;
    p->shown.icons = p->icons;
    return 1;
}

static int
take_rail_presses(
    void* user,
    struct ToriRSChromeRailIntent* out,
    int most)
{
    struct PluginPage* const p = user;
    int const count = p->press_count < most ? p->press_count : most;

    memcpy(out, p->presses, (size_t)count * sizeof(*out));
    p->press_count -= count;
    memmove(p->presses, p->presses + count, (size_t)p->press_count * sizeof(*out));
    return count;
}

static int
take_rail_lost(void* user)
{
    struct PluginPage* const p = user;
    bool const lost = p->rail_is_lost;

    p->rail_is_lost = false;
    return lost;
}

/* ---- */

static void
apply_display_scale(struct PluginPage* p)
{
    struct ToriRSChrome* const ui = &p->app->plugin_win->ui;

    if( p->size.scale && ToriRSChrome_ScaleQ(ui) != p->size.scale )
        ToriRSChrome_SetScaleQ(ui, p->size.scale);
}

/* An empty window (v3: app_debug_overlay_init, App_SetPluginChromeExec). */
static void
init_empty_panel(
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

/* True: it was pressed. */
static bool
publish_manage_button(struct PluginPage* p)
{
    struct AppPluginRailDrainResult drained;
    struct ToriRSChromeRailSnapshot rail;

    if( take_rail_lost(p) )
        ToriRSChromeRailSync_Init(&p->plugins_button);
    if( !p->plugins_button.primed )
    {
        ToriRSChromeRailSnapshot_Init(&rail);
        rail.selection_generation = 1;
        (void)ToriRSChromeRailSnapshot_AddManage(
            &rail, TORIRS_CHROME_SHELL_PAGE_MANAGE, "Manage Plugins");
        (void)ToriRSChromeRailSync_Run(&p->plugins_button, &p->surfaces, &rail);
    }
    AppPluginRailRoute_Drain(&p->surfaces, 1, &drained);
    p->opens_when_started |= drained.have_select != 0;
    return drained.have_select != 0;
}

static void
free_panel(struct PluginPage* p)
{
    struct App* const app = p->app;

    if( !app )
        return;
    app_plugin_window_set_open(app, 0);
    ToriRSChromeSync_Free(&app->plugin_win->sync);
    PluginPanel_Free(app->plugin_win);
    ToriRSChrome_AdvanceTablesFree(); /* how wide each letter is: nobody else has such a page */
    ChromeCompositor_Free(app->chrome_compositor);
    ToriMem_Free(ToriMem_Plugins(), app);
    p->app = NULL;
}

struct PluginPage*
PluginPage_New(void)
{
    struct PluginPage* const p = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*p));

    assert(p);
    p->surfaces = (struct ToriRSChromeExec){
        .user = p,
        .begin = open_page,
        .end = close_page,
        .rail_sync = store_rail,
        .rail_icon = store_rail_icon,
        .rail_poll = take_rail_presses,
        .rail_items = 1,
        .take_rail_snapshot_request = take_rail_lost,
        .surface_size = read_page_size,
        .surface_input = take_page_input,
        .surface_prims = store_page_list,
        .surface_stale = is_page_lost,
    };
    ToriRSChromeRailSync_Init(&p->plugins_button);
    return p;
}

void
PluginPage_Free(struct PluginPage* p)
{
    if( !p )
        return;
    free_panel(p);
    ToriMem_Free(ToriMem_Plugins(), p->input);
    ToriMem_Free(ToriMem_Plugins(), p->icons);
    ToriMem_Free(ToriMem_Plugins(), p->sprites);
    ToriMem_Free(ToriMem_Plugins(), p);
}

void
PluginPage_SetPlugins(
    struct PluginPage* p,
    struct ToriRS_PluginHost* plugins,
    struct PanelOverlayStage* drawn)
{
    struct App* app;

    assert(p);
    free_panel(p);
    ToriRSChromeRailSync_Init(&p->plugins_button);
    if( !plugins )
        return;
    assert(drawn);
    app = p->app = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app));
    assert(app);
    app->plugins = plugins;
    app->panel_wells = drawn;
    app->plugin_win = PluginPanel_Create();
    /* Not made by its own Create, which wants v3's software renderer: here only the list of the
     * page is kept in it. */
    app->chrome_compositor = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*app->chrome_compositor));
    assert(app->chrome_compositor);
    init_empty_panel(app->plugin_win, &p->surfaces);
}

/* ---- what was done ---- */

static void
add_input(
    struct PluginPage* p,
    struct ToriRSChromeSurfaceInput const* input)
{
    if( p->input_count == p->input_cap )
    {
        p->input_cap = p->input_cap ? p->input_cap * 2 : 16;
        p->input =
            ToriMem_Realloc(ToriMem_Plugins(), p->input, (size_t)p->input_cap * sizeof(*p->input));
        assert(p->input);
    }
    p->input[p->input_count++] = *input;
}

static void
insert_clipboard_text(
    struct PluginPage* p,
    char const* bytes,
    int length)
{
    char text[MAX_PASTED_BYTES];

    /* The page may have been closed since it was asked for. */
    if( !PluginPage_HasFocus(p) )
        return;
    snprintf(text, sizeof(text), "%.*s", length, bytes);
    (void)ToriRSChrome_InputInsertText(&p->app->plugin_win->ui, text);
}

void
PluginPage_HandleCommand(
    struct PluginPage* p,
    int type,
    void const* payload,
    int length)
{
    assert(p);
    assert(type >= PLUGIN_WINDOW_RESIZED);
    assert(type < PLUGIN_WINDOW_COMMANDS_END);
    if( type == PLUGIN_WINDOW_RESIZED )
    {
        assert(length == (int)sizeof(p->size));
        memcpy(&p->size, payload, sizeof(p->size));
    }
    else if( type == PLUGIN_WINDOW_INPUT )
    {
        struct ToriRSChromeSurfaceInput input;

        assert(length == (int)sizeof(input));
        memcpy(&input, payload, sizeof(input));
        add_input(p, &input);
    }
    else if( type == PLUGIN_WINDOW_PRESSED )
    {
        assert(length == (int)sizeof(p->presses[0]));
        if( p->press_count < MAX_RAIL_PRESSES ) /* one hand has no more in a frame */
            memcpy(&p->presses[p->press_count++], payload, sizeof(p->presses[0]));
    }
    else if( type == PLUGIN_WINDOW_PASTED )
        insert_clipboard_text(p, payload, length);
    else if( type == PLUGIN_WINDOW_LOST_RAIL )
        p->rail_is_lost = true;
    else
        p->page_is_lost = true;
}

/* ---- once a frame ---- */

/* What was new in the last frame has been seen. */
static void
clear_one_frame_requests(struct PluginPage* p)
{
    ToriMem_Free(ToriMem_Plugins(), p->icons);
    p->icons = NULL;
    p->shown.icons = NULL;
    p->shown.icon_count = 0;
    p->shown.clipboard_text = NULL;
    p->shown.requests_clipboard = false;
}

static void
update_panel(
    struct PluginPage* p,
    struct LibToriRS_Input* input,
    uint64_t step)
{
    apply_display_scale(p);
    if( p->opens_when_started )
    {
        app_plugin_page_select(p->app, -1, APP_PLUGIN_VIEW_SETTINGS);
        app_plugin_window_set_open(p->app, 1);
    }
    p->opens_when_started = false;
    p->app->frame_clock.serial.logic_cycle = step;
    app_plugin_panel_tick(p->app, input);
}

void
PluginPage_ToggleOpen(struct PluginPage* p)
{
    assert(p);
    if( p->app && p->app->plugin_win->visible )
        app_plugin_window_set_open(p->app, 0);
    else
        p->opens_when_started = !p->opens_when_started;
}

bool
PluginPage_Update(
    struct PluginPage* p,
    struct LibToriRS_Input* input,
    uint64_t step)
{
    bool wanted = false;

    assert(p);
    assert(input);
    clear_one_frame_requests(p);
    if( !p->app )
        wanted = publish_manage_button(p) || p->opens_when_started;
    else if( PluginHost_Started(p->app->plugins) )
        update_panel(p, input, step);
    p->input_count = p->input_taken = 0;
    return wanted;
}

bool
PluginPage_HasFocus(struct PluginPage const* p)
{
    assert(p);
    return p->app && p->app->plugin_win->visible &&
           ToriRSChrome_InputFocused(&p->app->plugin_win->ui) >= 0;
}

struct PluginWindowContent const*
PluginPage_GetContent(struct PluginPage const* p)
{
    assert(p);
    return &p->shown;
}

struct PluginWindowSprite*
PluginPage_NextMissingSprite(struct PluginPage* p)
{
    assert(p);
    return p->next_sprite < p->shown.picture_count ? &p->sprites[p->next_sprite++] : NULL;
}
