/*
 * The map editor's VIEW glue: what puts an editor/editor_view.c view in a
 * viewer process. It moves the App's free camera to the view's pose and reads
 * it back, feeds the level mask to the painter, and spawns new views (the
 * launch service natively, a tab on the web).
 *
 * One translation unit of the App layer, split out of editor/editor_view.c
 * so the core there names no App (tools/appc_map.py check). Declared in
 * app/app_internal.h; editor_view.h has the view's contract.
 */

#include "telemetry/telemetry.h"
#include <limits.h>
#include "app/app_internal.h"
#include "app/app_mapeditor_state.h"
#include "editor/editor_host.h"
#include "editor/editor_ui.h"
#include "editor/editor_view.h"
#include "editor/panels/edpanels.h"
#include "torirsmaped/torirs_maped_net.h"
#include "task/asyncio.h"
#include "bootmanifest/bootmanifest.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "plugin/task_plugin_io.h"
#include "world/world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

/*
 * One view per process: a viewer process IS one window (platform_sdl2.c holds
 * exactly one), so the view lives in the map editor's state beside it
 * (app_mapeditor_state.h struct MapEditorViewState). The core above takes
 * everything as arguments, which is what lets the three-view test run in one
 * process.
 */
/** The editor boot's App, for the page's "spawn view" (any editor boot, view
 *  or main window): torirs_editor_view_spawn is called with no context. */
static struct App* g_app;

int
EditorView_AppHoldsNoWorld(struct App const* app)
{
    assert(app);
    if( !app->map_editor )
        return 0;
    return app_mapeditor_state(app)->view.no_world;
}


static int64_t
view_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}


/** Put the App's free camera at `pose`. 0 when the point is outside the
 *  loaded scene (the caller loads its square and retries). */
static int
view_apply_to_app(
    struct App* app,
    const struct EditorViewCamera* pose)
{
    struct App_WorldView* frame_view = app->world_views.frame;
    int scene_x;
    int scene_z;
    int extent;
    int target_y;
    int pitch;

    if( !app->world || !frame_view )
        return 0;
    scene_x = pose->x - app->world->_base_tile_x * 128;
    scene_z = pose->z - app->world->_base_tile_z * 128;
    extent = app->world->_scene_size * 128;
    if( scene_x < 0 || scene_z < 0 || scene_x >= extent || scene_z >= extent )
        return 0;

    pitch = app_world_clamp_pitch(app, pose->pitch);
    target_y = app_world_height(app, scene_x, scene_z, pose->level);
    {
        struct EditorViewCamera clamped = *pose;
        clamped.pitch = pitch;
        EditorView_PoseEye(&clamped,
            app->world->_base_tile_x * 128,
            app->world->_base_tile_z * 128,
            target_y,
            &frame_view->world_camera_pos);
    }
    frame_view->world_camera.pitch = pitch;
    frame_view->world_camera.yaw = pose->yaw & 0x7ff;
    /* The free camera: a view has no player to follow. */
    frame_view->camera_unlocked = 1;
    RedrawRequest_Raise(&app->redraw_request);
    app_mapeditor_state(app)->view.applied_valid = 1;
    app_mapeditor_state(app)->view.applied_eye = frame_view->world_camera_pos;
    app_mapeditor_state(app)->view.applied_yaw = frame_view->world_camera.yaw;
    app_mapeditor_state(app)->view.applied_pitch = frame_view->world_camera.pitch;
    return 1;
}

/** Read the App's free camera back as a pose: the point the eye looks at is
 *  where its view ray meets the ground under the eye; the level is the
 *  view's. */
static int
view_read_from_app(
    struct App* app,
    const struct EditorViewCamera* previous,
    struct EditorViewCamera* out)
{
    struct App_WorldView const* frame_view = app->world_views.frame;
    struct ToriDraw_Position const eye = frame_view->world_camera_pos;
    int extent;

    if( !app->world )
        return 0;
    extent = app->world->_scene_size * 128;
    if( eye.x < 0 || eye.z < 0 || eye.x >= extent || eye.z >= extent )
        return 0;
    EditorView_PoseFromEye(&eye,
        frame_view->world_camera.yaw,
        frame_view->world_camera.pitch,
        app_world_height(app, eye.x, eye.z, previous->level),
        app->world->_base_tile_x * 128,
        app->world->_base_tile_z * 128,
        previous->level,
        previous->zoom,
        out);
    return 1;
}

/** Load the square `pose` looks at, then apply it (next frames). */
/** The boot's STATE_SYNC and a SPAWN_VIEW, taken when they are answered
 *  (asked without waiting: EditorView_AppBoot, EditorView_AppSpawnModule). */
static void
view_requests_take(struct App* app)
{
    struct MapEditorViewState* state = &app_mapeditor_state(app)->view;
    struct EditorHost* host;
    enum EditorHost_Status status;
    uint32_t extra = 0;

    if( !app->map_editor || !Editor_HostIsMapEd(&app->map_editor->session->host) )
        return;
    host = &app->map_editor->session->host;
    if( state->sync_ticket && Editor_HostMapEdStatusTake(host, state->sync_ticket, &status, &extra) )
    {
        state->sync_ticket = 0;
        state->sync_settle_frames = 2;
    }
    if( state->sync_settle_frames > 0 && --state->sync_settle_frames == 0 && !EditorView_BootPanel() )
        EditorView_ExpectSync(&state->view, 0);
    if( state->spawn_ticket && Editor_HostMapEdStatusTake(host, state->spawn_ticket, &status, &extra) )
    {
        state->spawn_ticket = 0;
        if( status == EDITOR_HOST_OK )
            TORIRS_REPORT("editor view: the server started a view (pid %u)\n", (unsigned)extra);
        else
            TORIRS_ERR("editor view: the server refused SPAWN_VIEW (status %d)\n", (int)status);
    }
}

static void
view_apply_or_load(
    struct App* app,
    const struct EditorViewCamera* pose)
{
    /* A panel-only window keeps no world to put the camera in. */
    if( app_mapeditor_state(app)->view.no_world )
    {
        app_mapeditor_state(app)->view.pending_apply = 0;
        return;
    }
    if( view_apply_to_app(app, pose) )
    {
        app_mapeditor_state(app)->view.pending_apply = 0;
        return;
    }
    app_mapeditor_state(app)->view.pending_camera = *pose;
    app_mapeditor_state(app)->view.pending_apply = 1;
    if( !WorldLoadState_Inflight(&app->world_load) )
    {
        int chunks[2] = { pose->x / (64 * 128), pose->z / (64 * 128) };
        TORIRS_LOG("editor view: loading m%d_%d for the camera\n", chunks[0], chunks[1]);
        app_world_load_begin(app, chunks, 1);
    }
}

void
EditorView_AppBoot(struct App* app)
{
    struct EditorViewCamera boot;
    int boot_set;

    assert(app);
    assert(app->map_editor);
    assert(!app_mapeditor_state(app)->view.live);

    g_app = app;
    if( app->cfg.map_editor.panel != BOOTMANIFEST_EDITOR_PANEL_VIEW )
        return;

    EditorView_Init(&app_mapeditor_state(app)->view.view, app->map_editor->session);
    app_mapeditor_state(app)->view.live = 1;
    /* Photographs of popped-out windows: a window inherits its leader's
     * environment, TORIRS_PRESENT_BMP included, so each takes its own file
     * under TORIRS_EDITOR_VIEW_BMP=<dir>[@<frame>] instead. */
    {
        char const* dir = getenv("TORIRS_EDITOR_VIEW_BMP");
        if( dir && dir[0] )
        {
            char path[512];
            char frame[16];
            int const dir_len = (int)strcspn(dir, "@");
            snprintf(path, sizeof(path), "%.*s/view_%s.bmp", dir_len, dir,
                EditorView_BootPanel() ? EditorView_BootPanel() : "viewer");
            setenv("TORIRS_PRESENT_BMP", path, 1);
            snprintf(frame, sizeof(frame), "%d", dir[dir_len] == '@' ? atoi(dir + dir_len + 1) : 400);
            setenv("TORIRS_PRESENT_BMP_FRAME", frame, 1);
            /* And its exit capture beside it, never over the leader's
             * TORIRS_EXIT_BMP (this window outlives the leader's last frame). */
            if( ToriTelemetry_DumpEnv("TORIRS_EXIT_BMP") )
            {
                snprintf(path, sizeof(path), "%.*s/view_%s_exit.bmp", dir_len, dir,
                    EditorView_BootPanel() ? EditorView_BootPanel() : "viewer");
                setenv("TORIRS_EXIT_BMP", path, 1);
            }
        }
    }
    if( EditorView_BootPanel() )
    {
        /* A popped-out panel: the command panels shown -- so this window's
         * session follows and drives the Client's tool, brush, level and
         * selection like the main window's -- every one but this one hidden
         * by the solo layout. A popped-out World edits: its clicks run the
         * shared tool, and the thin toolbar sits over it. Any other panel
         * draws no world (World is hidden) and has no toolbar. */
        const char* const module = EditorView_BootPanel();
        assert(app->map_editor->editor_panel.built);
        /* Lighter panel windows (design #workbench "Every panel pops out"):
         * a window that holds no World loads no world. World and Preview
         * draw one and are unchanged; any other panel keeps the mirror, the
         * catalog link and the preview raster, which is what it needs, and
         * skips the squares around the camera -- the boot's default load
         * (app_boot.c) and the camera's (view_apply_or_load) both stand
         * down, and the first-sight load in the frame never starts. */
        Editor_PanelSetVisible(&app->map_editor->editor_panel, &app->dev_overlay->ui, 1);
        if( !Editor_UiModuleNeedsWorld(module) )
        {
            app_mapeditor_state(app)->view.no_world = 1;
            WorldLoadState_Attempt(&app->world_load);
            TORIRS_REPORT("editor view: a popped-out %s panel holds no world: skipping the world load around the "
                          "camera (the mirror, the catalog link and the preview raster stay)\n",
                module);
            Editor_UiLog(app->map_editor->editor_panel.ui,
                "editor: this %s window loads no world (the main window's World shows it); squares open there",
                module);
        }
        if( !Editor_UiSetSolo(app->map_editor->editor_panel.ui, module) )
            TORIRS_REPORT("editor view: there is no panel '%s' to show; showing the panels\n", module);
        else
            TORIRS_REPORT("editor view: a popped-out %s panel of Client %u\n", module,
                Editor_HostMapEdClientId(&app->map_editor->session->host));
        if( strcmp(module, "world") == 0 )
            EditorView_ToolbarBuild(&app_mapeditor_state(app)->view.view, &app->dev_overlay->ui);
    }
    else
        EditorView_ToolbarBuild(&app_mapeditor_state(app)->view.view, &app->dev_overlay->ui);
    EditorView_AskSelf(&app_mapeditor_state(app)->view.view);
    /* The Client's state as it stands (selection, tool, brush, palette,
     * the pinned level): a window that joins late starts where the others
     * are. */
    if( Editor_HostIsMapEd(&app->map_editor->session->host) )
    {
        /* Asked, not waited for (EditorView_AppFrame takes the answer): the
         * replayed facts arrive before it, and until it is in every state
         * fact counts as the replay. A plain viewer has no panels to follow
         * the pinned level: it takes it once as its cap. A popped-out
         * panel's session follows the level (and every shared tool) live,
         * so its view adds no cap. */
        app_mapeditor_state(app)->view.sync_ticket = Editor_HostMapEdRequestBegin(
            &app->map_editor->session->host, TORIRSMAPED_REQ_STATE_SYNC, NULL, 0, 0);
        if( app_mapeditor_state(app)->view.sync_ticket && !EditorView_BootPanel() )
            EditorView_ExpectSync(&app_mapeditor_state(app)->view.view, INT_MAX);
    }

    boot_set = EditorView_BootCamera(&boot);
    if( boot_set )
    {
        app_mapeditor_state(app)->view.view.camera = boot;
        app_mapeditor_state(app)->view.view.camera_valid = 1;
        app_mapeditor_state(app)->view.pending_camera = boot;
        /* No world to apply it to in a panel-only window: the pose is kept
         * as the view's (it still says where the Client looks). */
        app_mapeditor_state(app)->view.pending_apply = !app_mapeditor_state(app)->view.no_world;
    }
    if( app->world_views.frame )
        app->world_views.frame->camera_unlocked = 1;
    TORIRS_LOG("editor view: a viewer of Client %u%s\n",
        Editor_HostMapEdClientId(&app->map_editor->session->host),
        boot_set ? " at the --camera pose" : "");
}

int
EditorView_AppActivate(
    struct App* app,
    int widget)
{
    enum EditorViewAction action;

    assert(app);
    if( !app_mapeditor_state(app)->view.live || widget < 0 )
        return 0;
    action = EditorView_ToolbarActivate(&app_mapeditor_state(app)->view.view, &app->dev_overlay->ui, widget);
    if( action == EDITOR_VIEW_ACTION_OPEN_PANELS )
    {
        /* Promotion: the same window becomes a full client of the Client
         * (a popped-out World leaves its solo layout for the whole set). */
        Editor_PanelSetVisible(&app->map_editor->editor_panel, &app->dev_overlay->ui, 1);
        if( app->map_editor->editor_panel.ui &&
            app->map_editor->editor_panel.ui->solo_panel >= 0 )
            Editor_UiClearSolo(app->map_editor->editor_panel.ui);
        TORIRS_LOG("editor view: panels opened in this window\n");
    }
    return action != EDITOR_VIEW_ACTION_NONE;
}

/* ---- headless drivers for photographs ------------------------------------
 *
 *   TORIRS_EDITOR_RESIZE=<module>,<l|r|t|b>,<dx>,<dy>[@<frame>]
 *       at main-loop editor frame <frame> (default 200) press the named
 *       panel's border on that edge, move by (dx, dy), release: a real chrome
 *       edge resize.
 *   TORIRS_EDITOR_POPOUT=<module>[,<module>...][@<frame>]
 *       at frame <frame> (default 300) pop each named panel out
 *       (Editor_UiPanelPopOut), exactly as its title-bar button does.
 *
 * One shot each, main window only (a popped-out window ignores them). */

static int
view_drive_at(
    const char* spec,
    int fallback)
{
    char const* at = strchr(spec, '@');
    return at ? atoi(at + 1) : fallback;
}

static void
view_drive(struct App* app)
{
    char const* resize = getenv("TORIRS_EDITOR_RESIZE");
    char const* popout = getenv("TORIRS_EDITOR_POPOUT");
    struct EditorUi* ui = app->map_editor->editor_panel.ui;

    app_mapeditor_state(app)->view.drive_frame++;
    if( !ui || !app->map_editor->editor_panel.visible )
        return;
    if( resize && resize[0] && app_mapeditor_state(app)->view.drive_frame == view_drive_at(resize, 200) )
    {
        char module[32] = { 0 };
        char edge = 0;
        int dx = 0;
        int dy = 0;
        struct EditorUiPanel* panel;
        if( sscanf(resize, "%31[a-z0-9_],%c,%d,%d", module, &edge, &dx, &dy) == 4
            && (panel = Editor_UiFindPanel(ui, module)) && panel->chrome_panel >= 0 )
        {
            struct ToriRSChromeRect const r =
                app->dev_overlay->ui.panels[panel->chrome_panel].last_rect;
            int x = r.x + r.w / 2;
            int y = r.y + r.h / 2;
            if( edge == 'l' )
                x = r.x + 1;
            else if( edge == 'r' )
                x = r.x + r.w - 2;
            else if( edge == 't' )
                y = r.y + 1;
            else
                y = r.y + r.h - 2;
            ToriRSChrome_MouseMove(&app->dev_overlay->ui, x, y);
            ToriRSChrome_MouseDown(&app->dev_overlay->ui, x, y);
            ToriRSChrome_MouseMove(&app->dev_overlay->ui, x + dx, y + dy);
            ToriRSChrome_MouseUp(&app->dev_overlay->ui, x + dx, y + dy);
            TORIRS_REPORT(
                "editor: TORIRS_EDITOR_RESIZE %s edge %c by %d,%d: box %d,%d %dx%d -> %d,%d "
                "%dx%d\n",
                module,
                edge,
                dx,
                dy,
                r.x,
                r.y,
                r.w,
                r.h,
                app->dev_overlay->ui.panels[panel->chrome_panel].x,
                app->dev_overlay->ui.panels[panel->chrome_panel].y,
                app->dev_overlay->ui.panels[panel->chrome_panel].fixed_w,
                app->dev_overlay->ui.panels[panel->chrome_panel].fixed_h);
        }
        else
            TORIRS_REPORT("editor: TORIRS_EDITOR_RESIZE '%s' names no panel edge\n", resize);
    }
    if( popout && popout[0] && app_mapeditor_state(app)->view.drive_frame == view_drive_at(popout, 300) )
    {
        char list[128];
        snprintf(list, sizeof(list), "%.*s", (int)strcspn(popout, "@"), popout);
        for( char* module = strtok(list, ","); module; module = strtok(NULL, ",") )
            (void)Editor_UiPanelPopOut(ui, module);
    }
}

void
EditorView_AppFrame(struct App* app)
{
    struct EditorViewCamera pose;

    assert(app);
    /* The embedded server's loopback door: popped-out windows' requests and
     * their broadcasts, a few rounds a frame so a window's boot (one
     * synchronous request after another) is not one round trip per frame. */
    if( app_mapeditor_state(app)->view.embed_listener )
        for( int round = 0; round < 4; round++ )
            if( ToriRSMapEd_ListenerPoll(app_mapeditor_state(app)->view.embed_listener, 0) <= 0 )
                break;
    view_requests_take(app);
    if( !app_mapeditor_state(app)->view.live )
    {
        view_drive(app);
        return;
    }

    /* The title bar's Dock (Editor_UiDockBack): the leader was told, so this
     * window goes -- natively the main loop ends on its next frame
     * (EditorView_ExitRequested), on the web the tab closes itself, which a
     * tab the page opened (torirsSpawnEditorView) may. */
    if( app->map_editor->editor_panel.ui && app->map_editor->editor_panel.ui->dock_exit &&
        !app_mapeditor_state(app)->view.dock_exit_said )
    {
        app_mapeditor_state(app)->view.dock_exit_said = 1;
        TORIRS_REPORT("editor view: docked back into the main window; closing\n");
        EditorView_RequestExit();
#if defined(__EMSCRIPTEN__)
        emscripten_run_script("window.close()");
#endif
    }

    /* A popped-out World: the thin toolbar sits inside the World panel's
     * body, under its title bar (which names the Client's tool and level),
     * wherever the solo layout put the panel for this window's size. */
    if( app_mapeditor_state(app)->view.view.toolbar.built && app->map_editor->editor_panel.ui &&
        app->map_editor->editor_panel.ui->solo_panel >= 0 &&
        app->map_editor->editor_panel.ui->solo_panel ==
            app->map_editor->editor_panel.ui->world_panel )
    {
        struct ToriRSChromeRect const body = ToriRSChrome_PanelBodyRect(
            &app->dev_overlay->ui, app->map_editor->editor_panel.ui->world_panel);
        int const pad = ToriRSChrome_Px(&app->dev_overlay->ui, 8);
        struct ToriRSChromePanel const* bar =
            &app->dev_overlay->ui.panels[app_mapeditor_state(app)->view.view.toolbar.panel];
        if( body.w > 0 && (bar->x != body.x + pad || bar->y != body.y + pad) )
            ToriRSChrome_PanelMove(
                &app->dev_overlay->ui, app_mapeditor_state(app)->view.view.toolbar.panel, body.x + pad, body.y + pad);
    }

    /* The shared view state changed elsewhere (another window, a hotkey):
     * the toolbar's level and layer checks follow it. */
    if( EditorView_SyncFromViewState(&app_mapeditor_state(app)->view.view)
        && app_mapeditor_state(app)->view.view.toolbar.built )
        EditorView_ToolbarRefresh(&app_mapeditor_state(app)->view.view, &app->dev_overlay->ui);

    /* The frame's one activation is ours while the panels are hidden; once
     * they show, their dispatcher drains it and offers it back. */
    if( !app->map_editor->editor_panel.visible )
        EditorView_AppActivate(app, ToriRSChrome_TakeActivated(&app->dev_overlay->ui));

    /* A pose waiting for its world, or one the view changed itself. */
    if( app_mapeditor_state(app)->view.pending_apply && !WorldLoadState_Inflight(&app->world_load) )
        view_apply_or_load(app, &app_mapeditor_state(app)->view.pending_camera);
    if( EditorView_TakeCamera(&app_mapeditor_state(app)->view.view, &pose) )
        view_apply_or_load(app, &pose);

    /* What the user did with the camera this frame, for the broadcast. An
     * untouched camera keeps the pose it was given. */
    {
        int const untouched = app_mapeditor_state(app)->view.applied_valid && app->world_views.frame
                              && app->world_views.frame->world_camera_pos.x == app_mapeditor_state(app)->view.applied_eye.x
                              && app->world_views.frame->world_camera_pos.y == app_mapeditor_state(app)->view.applied_eye.y
                              && app->world_views.frame->world_camera_pos.z == app_mapeditor_state(app)->view.applied_eye.z
                              && app->world_views.frame->world_camera.yaw == app_mapeditor_state(app)->view.applied_yaw
                              && app->world_views.frame->world_camera.pitch == app_mapeditor_state(app)->view.applied_pitch;
        if( !untouched )
            app_mapeditor_state(app)->view.applied_valid = 0;
        if( untouched || app_mapeditor_state(app)->view.pending_apply || !app->world || !app->world_views.frame )
            goto publish;
    }
    {
        struct EditorViewCamera previous = app_mapeditor_state(app)->view.view.camera;
        if( !app_mapeditor_state(app)->view.view.camera_valid )
        {
            memset(&previous, 0, sizeof(previous));
            previous.zoom = 1200;
        }
        if( view_read_from_app(app, &previous, &pose) )
            EditorView_SetCamera(&app_mapeditor_state(app)->view.view, &pose);
    }
publish:
    EditorView_Tick(&app_mapeditor_state(app)->view.view, view_now_ms());
}

int
EditorView_AppOnState(
    struct App* app,
    uint32_t key,
    const int32_t* values,
    int count)
{
    int consumed;

    assert(app);
    if( !app_mapeditor_state(app)->view.live )
        return 0;
    consumed = EditorView_OnState(&app_mapeditor_state(app)->view.view, key, values, count);
    if( (consumed || key == TORIRSMAPED_STATE_EDIT_LEVEL) && app_mapeditor_state(app)->view.view.toolbar.built )
        EditorView_ToolbarRefresh(&app_mapeditor_state(app)->view.view, &app->dev_overlay->ui);
    return consumed;
}

uint8_t
EditorView_AppLevelMask(const struct App* app)
{
    assert(app);
    (void)app; /* one view per process: the App only proves the caller is one */
    if( !app_mapeditor_state(app)->view.live )
        return 0;
    return EditorView_LevelMask(&app_mapeditor_state(app)->view.view);
}

#if defined(__EMSCRIPTEN__)
/* torirs_host.js's torirsSpawnEditorView: the page knows its own maped URL,
 * manifest and servers, and is the only thing that may open a tab. `maped` is
 * this boot's own address, for a page that was not given one; `panel` the
 * popped-out module ("" = the 3D view). */
EM_JS(int, editor_view_web_spawn, (const char* camera, unsigned group, const char* maped, const char* panel), {
    if( typeof window.torirsSpawnEditorView !== 'function' )
        return 0;
    return window.torirsSpawnEditorView(UTF8ToString(camera), group, UTF8ToString(maped), UTF8ToString(panel))
               ? 1
               : 0;
});
#endif

#if !defined(__EMSCRIPTEN__)
/** A launch answer: logged, then freed (the deliver contract). */
static void
view_spawn_delivered(
    void* user,
    int serial,
    char const* path,
    void* data,
    int size)
{
    (void)user;
    (void)serial;
    (void)path;
    /* null-sentinel: NULL: the read found no file */
    if( !data )
    {
        TORIRS_LOG("editor view: no launch service answered %s\n", path);
        return;
    }
    TORIRS_REPORT("editor view: %.*s", size, (const char*)data);
    ToriMem_Free(ToriMem_Net(), data);
}

/**
 * The port a second process dials to join this session: the daemon's under
 * server=tcp; under server=embed the embedded server's own loopback door,
 * opened here the first time (an ephemeral 127.0.0.1 port, so it never
 * contends with a daemon on the manifest's port). 0 with the reason.
 */
static int
view_session_port(
    struct App* app,
    char* why,
    int why_size)
{
    struct ToriRSMapEd* server;

    if( app->cfg.map_editor.server == BOOTMANIFEST_EDITOR_SERVER_TCP )
        return app->cfg.map_editor.server_port > 0 ? app->cfg.map_editor.server_port : TORIRSMAPED_DEFAULT_PORT;
    if( app_mapeditor_state(app)->view.embed_listener )
        return ToriRSMapEd_ListenerPort(app_mapeditor_state(app)->view.embed_listener);
    server = Editor_HostIsMapEd(&app->map_editor->session->host) ? Editor_HostMapEdEmbedServer(&app->map_editor->session->host) : NULL;
    if( !server )
    {
        snprintf(why, (size_t)why_size, "this session has no ToriRSMapEd server another window could join");
        return 0;
    }
    app_mapeditor_state(app)->view.embed_listener = ToriRSMapEd_ListenerOpen(server, 0, "editor: embedded maped");
    if( !app_mapeditor_state(app)->view.embed_listener )
    {
        snprintf(why, (size_t)why_size,
            "the embedded ToriRSMapEd could not open a loopback socket (see the log); "
            "run osrs243-mapeditor-tcp to pop panels out");
        return 0;
    }
    TORIRS_REPORT("editor: the embedded ToriRSMapEd now also listens on 127.0.0.1:%d for popped-out windows\n",
        ToriRSMapEd_ListenerPort(app_mapeditor_state(app)->view.embed_listener));
    return ToriRSMapEd_ListenerPort(app_mapeditor_state(app)->view.embed_listener);
}
#endif

int
EditorView_AppSpawnModule(
    struct App* app,
    const char* module,
    const struct EditorViewCamera* camera,
    char* why,
    int why_size)
{
    uint32_t group;
    /* NULL: a plain viewer window (Open in new view). */
    int const is_viewer = module == NULL;
    struct EditorViewCamera pose;

    assert(app);
    assert(why);
    assert(why_size > 0);
    assert(app->map_editor);

    why[0] = '\0';
    group = Editor_HostMapEdClientId(&app->map_editor->session->host);
    /* No camera (a window with no world yet): the default orbit over the
     * boot square, so the window still loads somewhere sensible. */
    if( camera )
        pose = *camera;
    else
    {
        memset(&pose, 0, sizeof(pose));
        pose.x = (app->cfg.spawn_x * 64 + 32) * 128;
        pose.z = (app->cfg.spawn_z * 64 + 32) * 128;
        pose.pitch = 383;
        pose.zoom = 2600;
    }
#if defined(__EMSCRIPTEN__)
    {
        int32_t values[TORIRSMAPED_CAMERA_VALUES];
        char text[96];
        char maped[192];
        if( app->cfg.map_editor.server != BOOTMANIFEST_EDITOR_SERVER_TCP )
        {
            snprintf(why, (size_t)why_size,
                "a browser tab cannot reach the ToriRSMapEd embedded in this page; "
                "boot the page against a torirsmaped daemon (maped=) to pop panels out");
            return 0;
        }
        EditorView_CameraToValues(&pose, values);
        ToriRSMapEd_CameraFormat(values, text, sizeof(text));
        snprintf(maped,
            sizeof(maped),
            "ws://%s:%d",
            app->cfg.map_editor.server_host && app->cfg.map_editor.server_host[0]
                ? app->cfg.map_editor.server_host
                : "localhost",
            app->cfg.map_editor.server_port > 0 ? app->cfg.map_editor.server_port
                                            : TORIRSMAPED_DEFAULT_PORT);
        if( !editor_view_web_spawn(text, group, maped, is_viewer ? "" : module) )
        {
            snprintf(why, (size_t)why_size, "the page could not open a tab (allow popups for this site)");
            return 0;
        }
        return 1;
    }
#else
    {
        char url[192];
        char body[512];
        int length;
        int port;

        /* A server with a SPAWN_VIEW binding starts a plain viewer on ITS
         * host, with its own binary and manifest -- the only way a remote
         * daemon's view can join it, and as good as the local launch for one
         * beside us. SPAWN_VIEW carries a camera and no panel, so a popped-out
         * panel (World included) is always this host's own launch. */
        if( is_viewer && (app->map_editor->session->capabilities & TORIRSMAPED_CAP_SPAWN_VIEW) )
        {
            int32_t values[TORIRSMAPED_CAMERA_VALUES];
            uint8_t payload[4 * TORIRSMAPED_CAMERA_VALUES];
            EditorView_CameraToValues(&pose, values);
            if( app_mapeditor_state(app)->view.spawn_ticket )
            {
                snprintf(why, (size_t)why_size, "a view the server was asked for is still starting");
                return 0;
            }
            for( int i = 0; i < TORIRSMAPED_CAMERA_VALUES; i++ )
                ToriRSMapEd_WriteU32(payload + 4 * i, (uint32_t)values[i]);
            /* Asked, not waited for: the server's answer (the view's pid, or
             * its refusal) is said when it comes (view_requests_take). */
            app_mapeditor_state(app)->view.spawn_ticket = Editor_HostMapEdRequestBegin(
                &app->map_editor->session->host, TORIRSMAPED_REQ_SPAWN_VIEW, payload, sizeof(payload), 0);
            if( !app_mapeditor_state(app)->view.spawn_ticket )
            {
                snprintf(why, (size_t)why_size, "the editor server is gone");
                return 0;
            }
            return 1;
        }
        port = view_session_port(app, why, why_size);
        if( port <= 0 )
            return 0;
        snprintf(url,
            sizeof(url),
            "tcp://%s:%d",
            app->cfg.map_editor.server == BOOTMANIFEST_EDITOR_SERVER_TCP && app->cfg.map_editor.server_host
                    && app->cfg.map_editor.server_host[0]
                ? app->cfg.map_editor.server_host
                : "127.0.0.1",
            port);
        length = EditorView_SpawnBody(url, group, &pose, module, body, (int)sizeof(body));
        assert(length > 0);
        App_WorkLater(app, CreateTask_PluginLaunch("view", body, length, ++app_mapeditor_state(app)->view.spawn_serial, view_spawn_delivered, NULL));
        return 1;
    }
#endif
}

int
EditorView_AppSpawn(
    struct App* app,
    const struct EditorViewCamera* camera)
{
    char why[192];

    assert(app);
    assert(camera);
    if( EditorView_AppSpawnModule(app, NULL, camera, why, (int)sizeof(why)) )
        return 1;
    TORIRS_REPORT("editor view: %s\n", why);
    return 0;
}

int
EditorView_AppWorldCamera(
    void* user_data,
    int level,
    struct EditorViewCamera* out)
{
    struct App* app = user_data;
    struct EditorViewCamera previous;

    assert(app);
    assert(out);
    assert(level >= 0 && level <= 3);
    if( !app->world || !app->world_views.frame )
        return 0;
    memset(&previous, 0, sizeof(previous));
    previous.level = level;
    previous.zoom = 1200;
    return view_read_from_app(app, &previous, out);
}

int
EditorView_AppWorldCameraSet(
    void* user_data,
    const struct EditorViewCamera* pose)
{
    struct App* app = user_data;

    assert(app);
    assert(pose);
    assert(pose->level >= 0 && pose->level <= 3);
    return view_apply_to_app(app, pose);
}

int
EditorView_AppSpawnPanel(
    void* user_data,
    const char* module,
    const struct EditorViewCamera* camera,
    char* why,
    int why_size)
{
    struct App* app = user_data;

    assert(app);
    return EditorView_AppSpawnModule(app, module, camera, why, why_size);
}

void
EditorView_AppShutdown(struct App* app)
{
    assert(app);
    (void)app; /* one listener per process, like the view */
    ToriRSMapEd_ListenerClose(app_mapeditor_state(app)->view.embed_listener);
    app_mapeditor_state(app)->view.embed_listener = NULL;
}

#if defined(__EMSCRIPTEN__)
/**
 * The page's "spawn view" button (index.html, torirs_host.js): a new view of
 * this session looking where this window looks -- the view's own pose in a
 * viewer tab, the free camera's in the main one. 0 when this boot has no
 * editor.
 */
EMSCRIPTEN_KEEPALIVE int
torirs_editor_view_spawn(void)
{
    struct EditorViewCamera camera;

    if( !g_app || !g_app->map_editor )
        return 0;
    if( app_mapeditor_state(g_app)->view.live && app_mapeditor_state(g_app)->view.view.camera_valid )
        camera = app_mapeditor_state(g_app)->view.view.camera;
    else
    {
        struct EditorViewCamera previous;
        memset(&previous, 0, sizeof(previous));
        previous.zoom = 1200;
        if( !g_app->world || !g_app->world_views.frame
            || !view_read_from_app(g_app, &previous, &camera) )
            return 0;
    }
    return EditorView_AppSpawn(g_app, &camera);
}

/** `text` as it is (JSON punctuation). */
static void
web_json_raw(
    struct ToriRSMapEdBuf* out,
    const char* text)
{
    ToriRSMapEd_BufWrite(out, (const uint8_t*)text, (int)strlen(text));
}

/** A JSON string's body: `in` escaped into `out`. */
static void
web_json_text(
    struct ToriRSMapEdBuf* out,
    const char* in)
{
    for( const char* c = in; *c; c++ )
    {
        char esc[8];
        if( *c == '"' || *c == '\\' )
        {
            esc[0] = '\\';
            esc[1] = *c;
            ToriRSMapEd_BufWrite(out, (const uint8_t*)esc, 2);
        }
        else if( (unsigned char)*c < 0x20 )
        {
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)(unsigned char)*c);
            ToriRSMapEd_BufWrite(out, (const uint8_t*)esc, (int)strlen(esc));
        }
        else
            ToriRSMapEd_BufWrite(out, (const uint8_t*)c, 1);
    }
}

/** The buffer as a malloc'd C string the page frees (Module._free). */
static char*
web_json_take(struct ToriRSMapEdBuf* out)
{
    int const n = ToriRSMapEd_BufAvailable(out);
    /* torimem-bare: the JSON goes to the web page, which frees it with _free */
    char* text = malloc((size_t)n + 1);
    assert(text);
    if( n > 0 )
        memcpy(text, ToriRSMapEd_BufPeek(out), (size_t)n);
    text[n] = '\0';
    ToriRSMapEd_BufFree(out);
    return text;
}

/**
 * The browser test's hands (tools/web/websession_e2e.mjs), as a person's are
 * the command palette's: with `query`, open the palette and type it; then
 * the rows it shows (asked again each call: records and squares come from the
 * editor server on later frames); with `run_kind` >= 0 (enum
 * Editor_CmdPalItemKind), run the first row of that kind. JSON, malloc'd.
 */
EMSCRIPTEN_KEEPALIVE char*
torirs_editor_palette(
    const char* query,
    int run_kind)
{
    struct ToriRSMapEdBuf out;
    struct EditorUi* ui = g_app && g_app->map_editor ? g_app->map_editor->editor_panel.ui : NULL;
    const struct Editor_CmdPalList* list;
    int ran = 0;

    memset(&out, 0, sizeof(out));
    if( !ui )
    {
        web_json_raw(&out, "{\"editor\":false}");
        return web_json_take(&out);
    }
    if( query && query[0] )
    {
        if( !Editor_CmdPalette_IsOpen(ui) )
            (void)Editor_CmdPalette_Open(ui);
        Editor_CmdPalette_SetQuery(ui, query);
    }
    list = Editor_CmdPalette_List(ui);
    web_json_raw(&out, "{\"editor\":true,\"rows\":[");
    for( int r = 0; list && r < list->row_count; r++ )
    {
        const struct Editor_CmdPalItem* item;
        char head[48];
        if( list->row_kind[r] != EDITOR_CMDPAL_ROW_ITEM )
            continue;
        item = &list->items[list->row_item[r]];
        if( run_kind >= 0 && !ran && item->kind == run_kind )
        {
            ran = 1;
            (void)Editor_CmdPalette_RunRow(ui, r);
            break;
        }
        snprintf(head, sizeof(head), "%s{\"kind\":%d,\"label\":\"", ToriRSMapEd_BufAvailable(&out) > 24 ? "," : "", item->kind);
        ToriRSMapEd_BufWrite(&out, (const uint8_t*)head, (int)strlen(head));
        web_json_text(&out, item->label);
        ToriRSMapEd_BufWrite(&out, (const uint8_t*)"\"}", 2);
    }
    {
        char tail[32];
        snprintf(tail, sizeof(tail), "],\"ran\":%s}", ran ? "true" : "false");
        ToriRSMapEd_BufWrite(&out, (const uint8_t*)tail, (int)strlen(tail));
    }
    RedrawRequest_Raise(&g_app->redraw_request);
    return web_json_take(&out);
}

/** What the window still waits for from its editor server (the browser
 *  test's `wait until=settled`): {"busy": sentence or "", "unsaved": n,
 *  "squares": n}. malloc'd. */
EMSCRIPTEN_KEEPALIVE char*
torirs_editor_state(void)
{
    struct ToriRSMapEdBuf out;
    char line[96];
    const char* busy = NULL;
    int unsaved = 0;
    int squares = 0;

    memset(&out, 0, sizeof(out));
    if( g_app && g_app->map_editor && g_app->map_editor->session )
    {
        struct Editor* editor = g_app->map_editor->session;
        struct EditorUi* ui = g_app->map_editor->editor_panel.ui;
        busy = Editor_BusyWith(editor);
        if( !busy && ui && (ui->edits_wait.deferred_key[0] || ui->edits_wait.deferred_ask) )
            busy = "an action waits for its document or record";
        for( int i = 0; i < editor->doc.square_count; i++ )
            squares += editor->doc.squares[i].loaded;
        unsaved = App_MapEditorUnsavedCount(g_app);
    }
    web_json_raw(&out, "{\"editor\":");
    web_json_raw(&out, g_app && g_app->map_editor ? "true" : "false");
    web_json_raw(&out, ",\"busy\":\"");
    web_json_text(&out, busy ? busy : "");
    snprintf(line, sizeof(line), "\",\"unsaved\":%d,\"squares\":%d}", unsaved, squares);
    ToriRSMapEd_BufWrite(&out, (const uint8_t*)line, (int)strlen(line));
    return web_json_take(&out);
}
#endif
