/*
 * The map editor: ghost placement, the preview, square loads, and the editor
 * panel drain.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "app/app_internal.h"
#include "app/app_mapeditor_state.h"
#include "editor/editor_view_state.h"
#include "app/app_editor_campath.h"
#include "app/app_record_thumbs.h"
#include "perf/frame_stats.h"
#include "world/map/collision_map.h"
#include "editor/builder/builder_panels.h"
#include "editor/builder/builder_shell.h"
#include "editor/editor_derive.h"
#include "editor/editor_sessionrecs.h"
#include "editor/accounts/accounts_panel.h"
#include "app/app_camera_clamp.h"
#include "editor/editor_view.h"
#include "app/app_camera_clamp.h"
#include "editor/editor_world_gesture.h"
#include "input/torirs_gesture.h"
#include "editor/panels/edpanel_common.h"
#include "editor/panels/edpanel_ops.h"
#include "editor/panels/edpanel_ops_stamps.h"
#include "editor/panels/edpanel_ops_building.h"
#include "editor/loc_editor_selection.h"
#include "editor/panels/edpanels.h"
#include "editor/task_editor_layout_io.h"
#include "editor/task_editor_prefs_io.h"
#include "engine/world_builder/edit/world_edit.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/entity_model_build.h"
#include "engine/player_appearance.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "game/rs_worldmap_overview.h"
#include "graphics/pixel_format.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_math.h"
#include "toridraw_raster_kernel.h"
#include "toridraw_sprite.h"

#include <ctype.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include "ui/torirs_chrome_exec_web.h"
#endif

/* Private to this unit, declared up front so definition order is free. */
static void
app_map_editor_ghost_forget(struct App* app);
static void
app_map_editor_ghost_remove(struct App* app);
static int
app_map_editor_ghost_is_edit(struct App const* app);
static void
app_map_editor_spawn_ghost_remove(struct App* app);

static int
app_map_editor_spawn_preview_click(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level,
    enum Editor_LocSelectMode mode);
/* Ctrl (Command) + drag moves the thing under the pointer (workbench 7.2). */
static int
app_map_editor_move_press(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level);
static int
app_map_editor_move_drag(
    struct App* app,
    struct LibToriRS_Input* input);
/* The move gizmo's press and drag (workbench 6.3, the gizmo section). */
/* The Height brush's wheel (Ctrl/Cmd+wheel moves the grid and the ground
 * follows): a run of notches is one undo step, closed when the wheel rests
 * this long, Ctrl is let go, or another gesture starts. */
#define APP_EDITOR_HEIGHT_WHEEL_REST_MS 600
/* A Height drag in progress: the History's command count at its press, and
 * whether the grid stood at the ground under the pointer then. A drag that
 * ends having changed no tile while it did is the brush's first-use trap
 * (T9, 2026-11-09): the grid STARTS at the ground, so pulling the ground to
 * it does nothing, and only a status-bar token named Ctrl+wheel. The release
 * says what to do, once a drag. */
/* The History's command count at a brush stroke's press: a Scatter drag's
 * release says how many edits it made. */
static int
app_map_editor_gizmo_press(
    struct App* app,
    struct LibToriRS_Input* input);
static void
app_map_editor_gizmo_drag(
    struct App* app,
    struct LibToriRS_Input* input);
static struct ToriDraw_Sprite*
app_preview_raster(
    struct App* app,
    struct ToriDraw_ModelHandle hnd,
    int width,
    int height);

/** Keyboard belongs to the catalog's model view? (Focused via a click; the
 *  chrome holds the focus, the app routes the keys.) */
int
app_modelview_focused(struct App const* app)
{
    /* No developer chrome ([memory] debug=0): no model view to focus. */
    if( !app->dev_overlay )
        return 0;
    int const f = app->dev_overlay->ui.focus;
    return f >= 0 && f < app->dev_overlay->ui.widget_count &&
           app->dev_overlay->ui.widgets[f].kind == TORIRS_CHROME_W_MODELVIEW;
}

/** Shared-state facts from this connection's Client land on the panel — the
 *  receiving half of the selection relay. Registered at editor construction;
 *  fires from Editor_PumpFacts inside the per-frame drain below, and for the
 *  common single-connection boot that includes this panel's own echoes,
 *  which apply idempotently. */
void
app_editor_on_state(
    void* user_data,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct App* app = user_data;

    assert(app);
    /* STATE_VIEW_SELF or a camera key is the view's alone; STATE_SELECTION
     * answers 0 here, so the panels still get it. */
    /* The shared view state is the session's link's alone; a viewer's
     * toolbar mirrors it on its next frame (EditorView_AppFrame). */
    if( app->map_editor && app->map_editor->session->view_state.initialised
        && EditorViewStateLink_OnFact(&app->map_editor->session->view_state, key, values, count) )
    {
        /* Still counted against a joining viewer's STATE_SYNC replay. */
        (void)EditorView_AppOnState(app, key, values, count);
        return;
    }
    if( EditorView_AppOnState(app, key, values, count) )
        return;
    /* The var preview is the world's too: every shell keyed on a listed var
     * resolves with its value (the panels still hear it below). */
    if( key == TORIRSMAPED_STATE_VAR_PREVIEW )
        (void)app_map_editor_var_preview(&app->varps, values, count);
    Editor_PanelApplySharedState(&app->map_editor->editor_panel, app, key, values, count);
}

/*
 * STATE_VAR_PREVIEW (the shell editor's layout, builder_shell.h) into the
 * varps the world resolves multilocs and multinpcs with, App-free so
 * edit_world_test drives it: VarPManager_SetPreview takes the listed vars,
 * and its change callback (app_varp_change in the client) re-resolves every
 * placed loc and npc that depends on one, so scrubbing the shell editor's
 * slider changes the placed multiloc's child. A malformed field clears the
 * preview rather than leave a stale one. Returns how many vars are
 * previewed now.
 */
int
app_map_editor_var_preview(
    struct VarPManager* varps,
    const int32_t* values,
    int count)
{
    struct Builder_PreviewVar vars[BUILDER_PREVIEW_MAX];
    struct VarPManagerPreview preview[VARP_MANAGER_PREVIEW_MAX];
    int n;

    assert(varps);
    assert(values || count == 0);
    n = Builder_PreviewDecode(values, count, vars, BUILDER_PREVIEW_MAX);
    if( n > VARP_MANAGER_PREVIEW_MAX )
        n = VARP_MANAGER_PREVIEW_MAX;
    for( int i = 0; i < n; i++ )
    {
        preview[i].is_varbit = vars[i].kind == BUILDER_PREVIEW_VARBIT;
        preview[i].id = vars[i].id;
        preview[i].value = vars[i].value;
    }
    (void)VarPManager_SetPreview(varps, preview, n);
    return n;
}

/* ---- the EDIT world's flush path ---------------------------------------- */

/*
 * What the EDIT world was last told about one open square: its authored tiles,
 * its loc list, and the EDIT placement handle of every loc in that list.
 *
 * The mirror applies the authority's commands to the document; this is how the
 * per-frame flush finds out which tiles and locs those commands touched, by
 * comparing the document with what it last pushed. Comparing rather than
 * listening keeps the path whole for every way a document changes -- a
 * command, an undo, a resync that re-opens it -- and a square costs a 16k-tile
 * compare, microseconds, only on a frame its square was queued.
 *
 * The invariant that makes it safe: for every square with a shadow, the
 * provider's map records were derived from exactly the shadow, so a window
 * bake (pan, bridge flag, first load) shows what EDIT shows. The seed below
 * and the sync update the two together.
 *
 * One App per process, so the set is file-static rather than an App field.
 * The core below takes what it touches as arguments (struct AppEditCtx) and
 * not the App, so edit_world_test drives the same code through a real
 * embedded ToriRSMapEd without a window.
 */
struct AppMapEditShadow
{
    int used;
    int map_x;
    int map_z;
    struct Editor_Tile* tiles; /* EDITOR_SQUARE_TILES */
    struct Editor_Loc* locs;
    int* handles;
    int loc_count;
    int loc_cap;
};

static struct
{
    struct AppMapEditShadow squares[EDITOR_DOC_MAX_SQUARES];
    /* The EDIT bake the handles belong to; another serial means rebind. */
    uint32_t handle_serial;
    int handles_bound;
} g_app_edit_mirror;

/* What the EDIT sync reads and writes. */
struct AppEditCtx
{
    struct Editor* editor;
    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    struct World* world;
    struct ToriDraw_Scene* scene;
};

void
app_map_editor_free(struct App* app)
{
    assert(app);
    (void)app; /* the mirror is a file-scope global; app is the contract */
    for( int i = 0; i < EDITOR_DOC_MAX_SQUARES; i++ )
    {
        struct AppMapEditShadow* sh = &g_app_edit_mirror.squares[i];
        ToriMem_Free(ToriMem_Editor(), sh->tiles);
        ToriMem_Free(ToriMem_Editor(), sh->locs);
        ToriMem_Free(ToriMem_Editor(), sh->handles);
    }
    memset(&g_app_edit_mirror, 0, sizeof(g_app_edit_mirror));
}

/* The editor's shutdown, in the order it needs: the dock layout and hotkeys
 * files are written while the panel still exists, the panel (and every
 * registered module) is freed, then the EDIT shadows. App_Shutdown calls this
 * before it closes the session. */
void
app_map_editor_shutdown(struct App* app)
{
    assert(app);
    assert(app->map_editor);
    app_map_editor_layout_flush(app);
    /* The var preview is the editor's: the world resolves with the
     * player's vars again once it closes. */
    (void)VarPManager_SetPreview(&app->varps, NULL, 0);
    /* The session's records stop being defined from a session that is closing
     * (editor/editor_sessionrecs.h). */
    Editor_SessionRecords_Detach();
    /* The embedded server's loopback listener, before the session it serves
     * goes (app/app_editor_view.c). */
    EditorView_AppShutdown(app);
    Editor_PanelFree(&app->map_editor->editor_panel);
    app_map_editor_free(app);
}

/* ---- the App-bound panels' services (editor_ui.h struct EditorUiAppServices)
 *
 * The catalog, inspector and areas modules name no App: what they need of it
 * is these, with the App as user_data. */

static struct ToriRS_Location*
ui_service_loc_record(
    void* user_data,
    int loc_id)
{
    struct App* app = user_data;
    assert(app);
    if( !app->provider )
        return NULL;
    return CacheProvider_LocationGet(app->provider, loc_id);
}

static void
ui_service_loc_request(
    void* user_data,
    int loc_id)
{
    struct App* app = user_data;
    struct ToriRS_Task* task;

    assert(app);
    if( !app->provider )
        return;
    task = CreateTask_LocLoad(app->provider, loc_id);
    if( task )
        App_TaskDetach(app, task);
}

static int
ui_service_hover_tile(
    void* user_data,
    int* out_world_x,
    int* out_world_z,
    int* out_level)
{
    struct App* app = user_data;
    int scene_x;
    int scene_z;

    assert(app);
    assert(out_world_x);
    assert(out_world_z);
    assert(out_level);
    /* A photograph's parked hover (TORIRS_EDITOR_HOVER) is the pointer. */
    if( app_map_editor_hover_env_tile(app, out_world_x, out_world_z) )
    {
        *out_level = Editor_PanelEditLevel(&app->map_editor->editor_panel, app);
        return 1;
    }
    if( !app->world ||
        !Editor_PanelHoverTile(&app->map_editor->editor_panel, app, &scene_x, &scene_z) )
        return 0;
    *out_world_x = scene_x + app->world->_base_tile_x;
    *out_world_z = scene_z + app->world->_base_tile_z;
    *out_level = Editor_PanelEditLevel(&app->map_editor->editor_panel, app);
    return 1;
}

static int
ui_service_scene_window(
    void* user_data,
    int* out_base_x,
    int* out_base_z,
    int* out_size)
{
    struct App* app = user_data;

    assert(app);
    assert(out_base_x);
    assert(out_base_z);
    assert(out_size);
    if( !app->world )
        return 0;
    *out_base_x = app->world->_base_tile_x;
    *out_base_z = app->world->_base_tile_z;
    *out_size = app->world->_scene_size;
    return 1;
}

static void
ui_service_select_terrain(
    void* user_data,
    int world_x,
    int world_z,
    int level)
{
    struct App* app = user_data;

    assert(app);
    if( !app->world )
        return;
    Editor_PanelSelectTerrain(
        &app->map_editor->editor_panel,
        app,
        world_x - app->world->_base_tile_x,
        world_z - app->world->_base_tile_z,
        level);
}

int
app_map_editor_camera_to_tile(
    struct App* app,
    int tile_x,
    int tile_z,
    int level,
    int zoom)
{
    struct App_WorldView* view;
    struct EditorViewCamera pose;
    int scene_x;
    int scene_z;
    int extent;
    int ground;

    assert(app);
    if( !app->world || !app->world_views.frame )
        return 0;
    view = app->world_views.frame;
    scene_x = (tile_x - app->world->_base_tile_x) * 128 + 64;
    scene_z = (tile_z - app->world->_base_tile_z) * 128 + 64;
    extent = app->world->_scene_size * 128;
    if( scene_x < 0 || scene_z < 0 || scene_x >= extent || scene_z >= extent )
        return 0;
    ground = app_world_height(app, scene_x, scene_z, level);
    memset(&pose, 0, sizeof(pose));
    if( zoom <= 0 )
    {
        /* The distance the camera has now: the pose of its own view ray
         * against the ground it is over (a level or climbing ray reads as
         * the default). */
        struct EditorViewCamera now;
        int const cam_x = app_camera_clamp_axis(view->world_camera_pos.x, 0, extent - 1);
        int const cam_z = app_camera_clamp_axis(view->world_camera_pos.z, 0, extent - 1);
        EditorView_PoseFromEye(&view->world_camera_pos, view->world_camera.yaw, view->world_camera.pitch,
            app_world_height(app, cam_x, cam_z, level), app->world->_base_tile_x * 128,
            app->world->_base_tile_z * 128, level, 2600, &now);
        zoom = now.zoom;
    }
    pose.x = tile_x * 128 + 64;
    pose.z = tile_z * 128 + 64;
    pose.level = level;
    pose.yaw = view->world_camera.yaw & 0x7ff;
    pose.pitch = app_world_clamp_pitch(app, view->world_camera.pitch > 0 ? view->world_camera.pitch : 383);
    pose.zoom = zoom;
    EditorView_PoseEye(&pose, app->world->_base_tile_x * 128, app->world->_base_tile_z * 128, ground,
        &view->world_camera_pos);
    view->world_camera.pitch = pose.pitch;
    view->camera_unlocked = 1;
    RedrawRequest_Raise(&app->redraw_request);
    return 1;
}

/* The areas panel's Go to: over the tile, the current yaw, the pitch clamped
 * (383 when the camera has none yet), the eye 2600 units out. */
static int
ui_service_camera_to_tile(
    void* user_data,
    int tile_x,
    int tile_z,
    int level)
{
    struct App* app = user_data;

    assert(app);
    return app_map_editor_camera_to_tile(app, tile_x, tile_z, level, 2600);
}

/** The NPC editor's minimap: a scene tile's collision flags. */
static int
ui_service_tile_flags(
    void* user_data,
    int world_x,
    int world_z,
    int level,
    int* out_flags)
{
    struct App* app = user_data;
    struct CollisionMap* cm;
    int sx;
    int sz;

    assert(app);
    assert(out_flags);
    if( !app->world || level < 0 || level >= COLLISION_LEVELS )
        return 0;
    cm = app->world->collision_maps[level];
    sx = world_x - app->world->_base_tile_x;
    sz = world_z - app->world->_base_tile_z;
    if( !cm || sx < 0 || sz < 0 || sx >= cm->size_x || sz >= cm->size_z )
        return 0;
    *out_flags = cm->flags[sx * cm->size_z + sz];
    return 1;
}

/** The NPC editor's route legs: the BFS steps between two scene tiles. */
static int
ui_service_path_steps(
    void* user_data,
    int ax,
    int az,
    int bx,
    int bz,
    int level)
{
    struct App* app = user_data;
    struct CollisionMap* cm;
    static int path_x[256];
    static int path_z[256];
    int sax;
    int saz;
    int sbx;
    int sbz;
    int steps;

    assert(app);
    if( !app->world || level < 0 || level >= COLLISION_LEVELS )
        return -2;
    cm = app->world->collision_maps[level];
    if( !cm )
        return -2;
    sax = ax - app->world->_base_tile_x;
    saz = az - app->world->_base_tile_z;
    sbx = bx - app->world->_base_tile_x;
    sbz = bz - app->world->_base_tile_z;
    if( sax < 0 || saz < 0 || sax >= cm->size_x || saz >= cm->size_z || sbx < 0 || sbz < 0 || sbx >= cm->size_x
        || sbz >= cm->size_z )
        return -2;
    if( sax == sbx && saz == sbz )
        return 0;
    steps = collision_map_bfs_path(cm, sax, saz, sbx, sbz, path_x, path_z, 256);
    return steps < 0 ? -1 : steps;
}

/** The NPC editor's patrol walk: one step of the server's npc movement
 *  (npc_take_step tests ToriRSServer_SceneCanTravelTyped, which is this
 *  call on the server's copy of the same collision). */
static int
ui_service_can_step(
    void* user_data,
    int x,
    int z,
    int dx,
    int dz,
    int level,
    int size)
{
    struct App* app = user_data;
    struct CollisionMap* cm;
    int sx;
    int sz;

    assert(app);
    if( !app->world || level < 0 || level >= COLLISION_LEVELS )
        return -1;
    cm = app->world->collision_maps[level];
    if( !cm )
        return -1;
    sx = x - app->world->_base_tile_x;
    sz = z - app->world->_base_tile_z;
    if( sx < 0 || sz < 0 || sx >= cm->size_x || sz >= cm->size_z || sx + dx < 0 || sz + dz < 0
        || sx + dx >= cm->size_x || sz + dz >= cm->size_z )
        return -1;
    return collision_map_can_travel_typed(cm, sx, sz, dx, dz, size > 0 ? size : 1, 0, COLL_TYPE_NORMAL) ? 1 : 0;
}

static void
ui_service_preview_invalidate(void* user_data)
{
    struct App* app = user_data;
    assert(app);
    EditorPreviewCamera_Invalidate(&app->dev_overlay->preview_camera, false);
}

static void
ui_service_preview_orbit(
    void* user_data,
    int pitch_step,
    int yaw_step)
{
    struct App* app = user_data;
    assert(app);
    EditorPreviewCamera_Orbit(&app->dev_overlay->preview_camera, pitch_step, yaw_step);
    RedrawRequest_Raise(&app->redraw_request);
}

static void
ui_service_preview_zoom(
    void* user_data,
    int ratio_q16)
{
    struct App* app = user_data;
    assert(app);
    EditorPreviewCamera_ZoomBy(&app->dev_overlay->preview_camera, ratio_q16);
    RedrawRequest_Raise(&app->redraw_request);
}

static void
ui_service_preview_pan(
    void* user_data,
    int dx,
    int dy)
{
    struct App* app = user_data;
    assert(app);
    EditorPreviewCamera_Pan(&app->dev_overlay->preview_camera, dx, dy);
    RedrawRequest_Raise(&app->redraw_request);
}

static int
ui_service_world_busy(void* user_data)
{
    struct App* app = user_data;
    assert(app);
    /* The camera move an open still owes (sq_goto_pending) is part of the
     * open: a caller that waits for "not busy" to put the camera somewhere
     * of its own (a scene's Enter, a placed scratch square's view) would
     * otherwise be overwritten by it a frame later (2026-11-09). */
    return WorldLoadState_Inflight(&app->world_load) || app->map_editor->editor_panel.sq_open_pending ||
           app->map_editor->editor_panel.sq_set_count > 0 ||
           app->map_editor->editor_panel.sq_close_pending ||
           app->map_editor->editor_panel.sq_goto_pending;
}

static void
ui_service_request_redraw(void* user_data)
{
    struct App* app = user_data;
    assert(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/* ---- the square picker's world map (editor/editor_worldmap.h) ----------
 *
 * The overview's bakes live for the process; the overview is kept in the
 * map editor's state (MapEditorWells worldmap). Created on first use.
 * On the web too since workbench 6.4: every picture also goes to the DOM
 * executor (ToriRSChromeExecWeb_GraphImage), which draws the well's IMAGE
 * items from it. */

_Static_assert(
    EDITOR_UI_MAP_IMAGE_SLOTS == UITREE_SCENE_EDITOR_PICKER_MAP_SLOTS,
    "the picker's map slots are the scene's reserved picker range");


static struct ToriRS_WorldMapArea*
ui_service_worldmap_area_of(
    struct App* app,
    int area_id)
{
    struct ToriRS_WorldMapAreas* areas;

    if( !app->provider || area_id < 0 || area_id == EDITOR_UI_MAP_AREA_ALL )
        return NULL;
    areas = CacheProvider_WorldMapGet(app->provider);
    if( !areas )
        return NULL;
    return ToriRS_WorldMapAreasGet(areas, area_id);
}

static int
ui_service_worldmap_area(
    void* user_data,
    const char* internal_name)
{
    struct App* app = user_data;
    struct ToriRS_WorldMapAreas* areas;

    assert(app);
    assert(internal_name);
    if( !app->provider )
        return -1;
    areas = CacheProvider_WorldMapGet(app->provider);
    if( !areas )
    {
        /* Asked for once; a cache with no world map never publishes any,
         * and the picker keeps asking every half second, harmlessly. */
        if( !app_mapeditor_state(app)->wells.worldmap_load_asked )
        {
            struct ToriRS_Task* task = CreateTask_WorldMapLoad(app->provider);
            app_mapeditor_state(app)->wells.worldmap_load_asked = 1;
            if( !task )
                return -1;
            App_TaskDetach(app, task);
        }
        return -2;
    }
    if( strcmp(internal_name, "*") == 0 )
        return EDITOR_UI_MAP_AREA_ALL;
    for( int i = 0; i < areas->count; i++ )
    {
        /* The atlas's names are the content tree's .wma blocks, written
         * from these; compared without case all the same. */
        const char* a = areas->areas[i].internal_name;
        const char* b = internal_name;
        if( !a )
            continue;
        while( *a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b) )
        {
            a++;
            b++;
        }
        if( *a == '\0' && *b == '\0' )
            return areas->areas[i].id;
    }
    return -1;
}

static int
ui_service_worldmap_poll(
    void* user_data,
    int area_id,
    int square_x0,
    int square_z0,
    int squares_w,
    int squares_h,
    double px_per_square,
    int* out_missing)
{
    struct App* app = user_data;
    struct ToriRS_WorldMapArea* area;
    struct RS_WorldMapOverviewWindow window;
    struct timespec poll_t0;

    assert(app);
    assert(out_missing);
    area = ui_service_worldmap_area_of(app, area_id);
    if( !area && !(area_id == EDITOR_UI_MAP_AREA_ALL && app->provider && CacheProvider_WorldMapGet(app->provider)) )
        return -1;
    if( !app_mapeditor_state(app)->wells.worldmap )
        app_mapeditor_state(app)->wells.worldmap = RS_WorldMapOverview_New(app->assets);
    window.square_x0 = square_x0;
    window.square_z0 = square_z0;
    window.squares_w = squares_w;
    window.squares_h = squares_h;
    clock_gettime(CLOCK_MONOTONIC, &poll_t0);
    if( area_id == EDITOR_UI_MAP_AREA_ALL )
        *out_missing = RS_WorldMapOverview_PollAll(app_mapeditor_state(app)->wells.worldmap, app->provider, app->scene,
            UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_MAPSCENE),
            CacheProvider_WorldMapGet(app->provider), &window, px_per_square);
    else
        *out_missing = RS_WorldMapOverview_Poll(app_mapeditor_state(app)->wells.worldmap, app->provider, app->scene,
            UITreeSceneBridge_StaticSpriteSceneId(&app->bridge, STATIC_SPRITE_MAPSCENE), area, &window,
            px_per_square);
    /* TORIRS_WORLDMAP_STATS=1: how long a window takes to arrive, from its
     * first poll to the one that finds nothing missing (stderr in every
     * build: it is asked for). */
    if( TORI_TELEM_ON(WORLDMAP) )
    {
        static struct timespec started;
        static int timing;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if( !timing && *out_missing > 0 )
        {
            started = now;
            timing = 1;
        }
        if( timing )
            TORI_TELEM_LINE(WORLDMAP, "worldmap picker: area %d squares %d,%d %dx%d: %d regions to come, %ld ms (poll %ld us)\n",
                area_id, square_x0, square_z0, squares_w, squares_h, *out_missing,
                (long)((now.tv_sec - started.tv_sec) * 1000 + (now.tv_nsec - started.tv_nsec) / 1000000),
                (long)((now.tv_sec - poll_t0.tv_sec) * 1000000 + (now.tv_nsec - poll_t0.tv_nsec) / 1000));
        if( timing && *out_missing == 0 )
            timing = 0;
    }
    return RS_WorldMapOverview_Serial(app_mapeditor_state(app)->wells.worldmap);
}

static int
ui_service_worldmap_render_tile(
    void* user_data,
    int area_id,
    double px_per_square,
    int pixel_x0,
    int pixel_y0,
    int size,
    uint32_t* out_argb)
{
    struct App* app = user_data;
    struct ToriRS_WorldMapArea* area;
    struct RS_WorldMapOverviewTile tile;

    assert(app);
    assert(out_argb);
    assert(size > 0);
    area = ui_service_worldmap_area_of(app, area_id);
    if( !area && !(area_id == EDITOR_UI_MAP_AREA_ALL && app->provider && CacheProvider_WorldMapGet(app->provider)) )
        return 0;
    if( !app_mapeditor_state(app)->wells.worldmap )
        app_mapeditor_state(app)->wells.worldmap = RS_WorldMapOverview_New(app->assets);
    tile.pixels_per_square = px_per_square;
    tile.pixel_x0 = pixel_x0;
    tile.pixel_y0 = pixel_y0;
    tile.width = size;
    tile.height = size;
    if( area_id == EDITOR_UI_MAP_AREA_ALL )
        RS_WorldMapOverview_RenderTileAll(app_mapeditor_state(app)->wells.worldmap, CacheProvider_WorldMapGet(app->provider), &tile, out_argb);
    else
        RS_WorldMapOverview_RenderTile(app_mapeditor_state(app)->wells.worldmap, area, &tile, out_argb);
    return 1;
}

static int
ui_service_worldmap_icons(
    void* user_data,
    int area_id,
    int square_x0,
    int square_z0,
    int squares_w,
    int squares_h,
    struct EditorUiMapIcon* out,
    int capacity,
    int* out_pending)
{
    struct App* app = user_data;
    struct ToriRS_WorldMapArea* area;
    struct RS_WorldMapOverviewWindow window;
    struct RS_WorldMapOverviewIcon found[1536];
    int found_count;
    int count = 0;

    assert(app);
    assert(out);
    assert(out_pending);
    *out_pending = 0;
    area = ui_service_worldmap_area_of(app, area_id);
    if( !app_mapeditor_state(app)->wells.worldmap )
        return 0;
    if( !area && !(area_id == EDITOR_UI_MAP_AREA_ALL && app->provider && CacheProvider_WorldMapGet(app->provider)) )
        return 0;
    window.square_x0 = square_x0;
    window.square_z0 = square_z0;
    window.squares_w = squares_w;
    window.squares_h = squares_h;
    found_count = area_id == EDITOR_UI_MAP_AREA_ALL
                      ? RS_WorldMapOverview_IconsAll(app_mapeditor_state(app)->wells.worldmap, CacheProvider_WorldMapGet(app->provider),
                            &window, found, (int)(sizeof(found) / sizeof(found[0])))
                      : RS_WorldMapOverview_Icons(
                            app_mapeditor_state(app)->wells.worldmap, area, &window, found, (int)(sizeof(found) / sizeof(found[0])));
    for( int i = 0; i < found_count && count < capacity; i++ )
    {
        struct ToriRS_MapElement* element = NULL;
        /* The element's config and sprite, asked for when cold (the same
         * binding the 595 map's icons go through). */
        int const scene_id = app_mapfunction_scene_id(app, found[i].element_id, &element);
        struct EditorUiMapIcon* icon = &out[count];

        if( !element )
        {
            (*out_pending)++;
            continue;
        }
        memset(icon, 0, sizeof(*icon));
        icon->tile_x = found[i].tile_x;
        icon->tile_z = found[i].tile_z;
        icon->text_size = element->text_size;
        if( scene_id > 0 )
        {
            int frame_count = 0;
            struct ToriDraw_Sprite** frames = ToriDraw_SceneSpriteGet(app->scene, scene_id, &frame_count);
            if( !frames || frame_count <= 0 || !frames[0] )
            {
                (*out_pending)++;
                continue;
            }
            icon->scene_id = scene_id;
            icon->w = frames[0]->crop_width > 0 ? frames[0]->crop_width : frames[0]->width;
            icon->h = frames[0]->crop_height > 0 ? frames[0]->crop_height : frames[0]->height;
        }
        else if( element->sprite_id >= 0 )
        {
            /* An icon whose sprite is still loading. */
            (*out_pending)++;
            continue;
        }
        else if( element->name && element->name[0] )
            snprintf(icon->label, sizeof(icon->label), "%s", element->name);
        else
            continue;
        count++;
    }
    return count;
}

static int
ui_service_image_publish(
    void* user_data,
    int slot,
    const uint32_t* argb,
    int w,
    int h)
{
    struct App* app = user_data;
    int const id = UITREE_SCENE_EDITOR_PICKER_MAP_BASE + slot;
    struct ToriDraw_Sprite* sprite;
    struct ToriDraw_Sprite** sprites;
    uint32_t* copy;

    assert(app);
    assert(argb);
    assert(w > 0);
    assert(h > 0);
    assert(slot >= 0);
    assert(slot < UITREE_SCENE_EDITOR_PICKER_MAP_SLOTS);
    if( !app->scene )
        return 0;
    copy = TORIDRAW_MALLOC((size_t)w * (size_t)h * sizeof(*copy)); /* the sprite owns it */
    assert(copy);
    memcpy(copy, argb, (size_t)w * (size_t)h * sizeof(*copy));
    sprite = ToriDraw_SpriteNewFromArgbOwned(copy, w, h);
    assert(sprite);
    sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
    assert(sprites);
    sprites[0] = sprite;
    if( ToriDraw_SceneSpriteHas(app->scene, id) )
        ToriDraw_SceneSpriteRemove(app->scene, id);
    ToriDraw_SceneSpriteAdd(app->scene, id, sprites, 1);
#if defined(__EMSCRIPTEN__)
    {
        /* The DOM well has no scene: the picture goes to it by id. A page
         * without the hook keeps the in-canvas sprite only. */
        uint32_t* const versions = app_mapeditor_state(app)->wells.map_versions;
        versions[slot]++;
        (void)ToriRSChromeExecWeb_GraphImage(id, versions[slot], w, h, argb);
    }
#endif
    RedrawRequest_Raise(&app->redraw_request);
    return id;
}

#if !defined(__EMSCRIPTEN__)
/** The quest board's screenshot: the PNG decoded (engine/png_decode.h) and
 *  box-filtered down to fit max_w x max_h, as scene sprite
 *  UITREE_SCENE_EDITOR_SHOT_BASE + slot. One decode a click: the board asks
 *  only when a ledger row is picked. */
static int
ui_service_png_publish(
    void* user_data,
    int slot,
    const char* path,
    int max_w,
    int max_h,
    int* out_w,
    int* out_h)
{
    struct App* app = user_data;
    int const id = UITREE_SCENE_EDITOR_SHOT_BASE + slot;
    FILE* f;
    long size;
    uint8_t* data;
    uint32_t* pixels = NULL;
    uint32_t* fitted;
    int w = 0;
    int h = 0;
    int fw;
    int fh;
    struct ToriDraw_Sprite* sprite;
    struct ToriDraw_Sprite** sprites;

    assert(app);
    assert(path);
    assert(slot >= 0);
    assert(slot < UITREE_SCENE_EDITOR_SHOT_SLOTS);
    assert(max_w > 0);
    assert(max_h > 0);
    assert(out_w);
    assert(out_h);
    if( !app->scene )
        return 0;
    f = fopen(path, "rb");
    if( !f )
        return 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if( size <= 0 || size > 64L * 1024 * 1024 )
    {
        fclose(f);
        return 0;
    }
    data = ToriMem_Alloc(ToriMem_Editor(), (size_t)size);
    assert(data);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        ToriMem_Free(ToriMem_Editor(), data);
        return 0;
    }
    fclose(f);
    if( !PngDecode_Argb(ToriMem_Editor(), data, (int)size, &w, &h, &pixels) )
    {
        ToriMem_Free(ToriMem_Editor(), data);
        return 0;
    }
    ToriMem_Free(ToriMem_Editor(), data);
    /* Fit, never enlarge: a source pixel box per target pixel, averaged. */
    fw = w;
    fh = h;
    if( fw > max_w || fh > max_h )
    {
        if( (long)w * max_h > (long)h * max_w )
        {
            fw = max_w;
            fh = (int)((long)h * max_w / w);
        }
        else
        {
            fh = max_h;
            fw = (int)((long)w * max_h / h);
        }
        if( fw < 1 )
            fw = 1;
        if( fh < 1 )
            fh = 1;
    }
    fitted = TORIDRAW_MALLOC((size_t)fw * (size_t)fh * sizeof(*fitted)); /* the sprite owns it */
    assert(fitted);
    for( int y = 0; y < fh; y++ )
    {
        int const y0 = (int)((long)y * h / fh);
        int const y1 = (int)((long)(y + 1) * h / fh) > y0 ? (int)((long)(y + 1) * h / fh) : y0 + 1;
        for( int x = 0; x < fw; x++ )
        {
            int const x0 = (int)((long)x * w / fw);
            int const x1 = (int)((long)(x + 1) * w / fw) > x0 ? (int)((long)(x + 1) * w / fw) : x0 + 1;
            uint32_t sum[4] = { 0, 0, 0, 0 };
            uint32_t n = 0;
            for( int sy = y0; sy < y1; sy++ )
                for( int sx = x0; sx < x1; sx++ )
                {
                    uint32_t const p = pixels[sy * w + sx];
                    sum[0] += p >> 24;
                    sum[1] += (p >> 16) & 0xFF;
                    sum[2] += (p >> 8) & 0xFF;
                    sum[3] += p & 0xFF;
                    n++;
                }
            fitted[y * fw + x] = ((sum[0] / n) << 24) | ((sum[1] / n) << 16) | ((sum[2] / n) << 8) | (sum[3] / n);
        }
    }
    ToriMem_Free(ToriMem_Editor(), pixels);
    sprite = ToriDraw_SpriteNewFromArgbOwned(fitted, fw, fh);
    assert(sprite);
    sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
    assert(sprites);
    sprites[0] = sprite;
    if( ToriDraw_SceneSpriteHas(app->scene, id) )
        ToriDraw_SceneSpriteRemove(app->scene, id);
    ToriDraw_SceneSpriteAdd(app->scene, id, sprites, 1);
    RedrawRequest_Raise(&app->redraw_request);
    *out_w = fw;
    *out_h = fh;
    return id;
}
#endif

/** A monotonic clock for the picker's background loads. */
static uint64_t
ui_service_now_us(void* user_data)
{
    struct timespec now;
    (void)user_data;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u;
}

/** The last frame's work (App_LastFrameUs), what the picker measures its
 *  cold open against. */
static uint64_t
ui_service_last_frame_us(void* user_data)
{
    struct App* app = user_data;
    assert(app);
    return App_LastFrameUs(app);
}

/* A well's icons and sprites are asked for once each: the sets are
 * app_mapeditor_state.h struct MapEditorIconAsked. */

/** 1 the first time `id` is asked for in `set` (and remembers it). */
static int
app_icon_ask_once(
    int* set,
    int* count,
    int id)
{
    for( int i = 0; i < *count; i++ )
        if( set[i] == id )
            return 0;
    if( *count >= APP_ICON_ASKED_MAX )
        *count = 0;
    set[(*count)++] = id;
    return 1;
}

/** Obj `obj_id`'s config, asked for when absent. */
static struct ToriRS_Objtype*
app_icon_obj(
    struct App* app,
    int obj_id,
    int* missing)
{
    struct ToriRS_Objtype* obj;

    if( obj_id < 0 )
        return NULL;
    obj = CacheProvider_ObjtypeGet(app->provider, obj_id);
    if( obj )
        return obj;
    *missing = 1;
    if( app_icon_ask_once(app_mapeditor_state(app)->wells.icon_asked.obj, &app_mapeditor_state(app)->wells.icon_asked.obj_count, obj_id) )
    {
        struct ToriRS_Task* task = CreateTask_ObjLoad(app->provider, obj_id);
        if( task )
            App_TaskDetach(app, task);
    }
    return NULL;
}

/** Model `model_id`, asked for when absent. */
static void
app_icon_model(
    struct App* app,
    int model_id,
    int* missing)
{
    if( model_id <= 0 || CacheProvider_ModelHas(app->provider, model_id) )
        return;
    *missing = 1;
    if( app_icon_ask_once(app_mapeditor_state(app)->wells.icon_asked.model, &app_mapeditor_state(app)->wells.icon_asked.model_count, model_id) )
    {
        struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, model_id);
        if( task )
            App_TaskDetach(app, task);
    }
}

#if !defined(__EMSCRIPTEN__)
static int
ui_service_loc_thumbnail(
    void* user_data,
    int loc_id,
    int shape);

/** Everything bridge_ensure_obj_icon reads for (obj_id, count): the
 *  config, its count variant, a note's paper and base, a placeholder's
 *  item, and each one's inventory model. 1 when all are resident. */
static int
app_icon_resident(
    struct App* app,
    int obj_id,
    int count)
{
    struct ToriRS_Objtype* obj;
    int missing = 0;

    obj = app_icon_obj(app, obj_id, &missing);
    if( !obj )
        return 0;
    if( count > 1 )
        for( int i = 0; i < 10; i++ )
            if( obj->count_co[i] != 0 && count >= obj->count_co[i] && obj->count_obj[i] > 0 )
            {
                struct ToriRS_Objtype* variant = app_icon_obj(app, obj->count_obj[i], &missing);
                if( variant )
                    app_icon_model(app, variant->inventory_model_id, &missing);
            }
    app_icon_model(app, obj->inventory_model_id, &missing);
    if( obj->inventory_model_id <= 0 && obj->cert_template > 0 )
    {
        struct ToriRS_Objtype* paper = app_icon_obj(app, obj->cert_template, &missing);
        struct ToriRS_Objtype* base = app_icon_obj(app, obj->cert_link, &missing);
        if( paper )
            app_icon_model(app, paper->inventory_model_id, &missing);
        if( base )
            app_icon_model(app, base->inventory_model_id, &missing);
    }
    if( obj->inventory_model_id <= 0 && obj->placeholder_template >= 0 && obj->placeholder_link >= 0 )
    {
        struct ToriRS_Objtype* item = app_icon_obj(app, obj->placeholder_link, &missing);
        if( item )
            app_icon_model(app, item->inventory_model_id, &missing);
    }
    return !missing;
}

static int
ui_service_obj_icon(
    void* user_data,
    int obj_id,
    int count,
    char* out_name,
    int name_size)
{
    struct App* app = user_data;
    struct ToriRS_Objtype* obj;
    int scene_id;

    assert(app);
    assert(obj_id >= 0);
    if( out_name && name_size > 0 )
        out_name[0] = '\0';
    if( !app->provider || !app->scene )
        return 0;
    obj = CacheProvider_ObjtypeGet(app->provider, obj_id);
    if( obj && out_name && name_size > 0 )
        snprintf(out_name, (size_t)name_size, "%s", obj->name);
    if( !app_icon_resident(app, obj_id, count) )
        return 0;
    scene_id = UITreeSceneBridge_EnsureObjIcon(&app->bridge, obj_id, count);
    if( scene_id > 0 )
        app_sync_textures(app);
    return scene_id > 0 ? scene_id : -1;
}

/** EditorUiAppServices.record_thumb: the shared renderer (app_record_thumbs.c). */
static int
ui_service_record_thumb(
    void* user_data,
    uint32_t kind,
    int id,
    int px)
{
    struct App* app = user_data;

    assert(app);
    assert(id >= 0);
    assert(px > 0);
    return app_record_thumb(app, kind, id, px);
}

static int
ui_service_cache_sprite(
    void* user_data,
    int archive)
{
    struct App* app = user_data;
    int scene_id;

    assert(app);
    assert(archive >= 0);
    if( !app->provider || !app->scene )
        return 0;
    if( !CacheProvider_SpriteHas(app->provider, archive) )
    {
        if( app_icon_ask_once(app_mapeditor_state(app)->wells.icon_asked.sprite, &app_mapeditor_state(app)->wells.icon_asked.sprite_count, archive) )
        {
            struct ToriRS_Task* task = CreateTask_SpriteLoad(app->provider, archive);
            if( task )
                App_TaskDetach(app, task);
        }
        return 0;
    }
    scene_id = UITreeSceneBridge_EnsureSprite(&app->bridge, archive);
    return scene_id > 0 ? scene_id : -1;
}

/* The Palette's Textures well (edpanel_palette.c): one scene sprite a ground
 * texture, between the shape strip's id and the thumbnails'. */
#define APP_EDITOR_TEXTURE_SPRITE_BASE 0x40001000
#define APP_EDITOR_TEXTURE_SPRITE_PX 24

static int
ui_service_overlay_texture(
    void* user_data,
    int id,
    int* out_texture)
{
    /* Asked once each (MapEditorWells asked_overlay / asked_texture). */
    struct App* app = user_data;
    struct ToriRS_Flotype* flo;
    struct ToriRS_Texture* texture;
    struct ToriDraw_Sprite** sprites;
    uint32_t* argb;
    int scene_id;

    assert(app);
    assert(out_texture);
    *out_texture = -1;
    if( id <= 0 )
        return -1;
    if( !app->provider || !app->scene )
        return 0;
    /* A `.jm2` id is the config id + 1 (0 is "none"). */
    flo = CacheProvider_FlotypeGet(app->provider, id - 1);
    if( !flo )
    {
        if( id < APP_EDITOR_TEXTURE_OVERLAY_MAX && !app_mapeditor_state(app)->wells.asked_overlay[id] )
        {
            struct ToriRS_Task* task = CreateTask_FlotypeLoad(app->provider, id - 1);
            app_mapeditor_state(app)->wells.asked_overlay[id] = 1;
            if( task )
                App_TaskDetach(app, task);
        }
        return 0;
    }
    if( flo->texture < 0 || flo->texture >= APP_EDITOR_TEXTURE_SPRITE_MAX )
        return -1;
    *out_texture = flo->texture;
    scene_id = APP_EDITOR_TEXTURE_SPRITE_BASE + flo->texture;
    if( ToriDraw_SceneSpriteHas(app->scene, scene_id) )
        return scene_id;
    texture = CacheProvider_TextureGet(app->provider, flo->texture);
    if( !texture || !texture->texels || texture->width <= 0 || texture->height <= 0 )
    {
        if( !app_mapeditor_state(app)->wells.asked_texture[flo->texture] )
        {
            struct ToriRS_Task* task = CreateTask_TextureLoad(app->provider, flo->texture);
            app_mapeditor_state(app)->wells.asked_texture[flo->texture] = 1;
            if( task )
                App_TaskDetach(app, task);
        }
        return 0;
    }
    /* The texture sampled down to the well's cell: a texel of 0 is the
     * texture's transparent one, drawn black as the ground under it would
     * show through. */
    argb = TORIDRAW_MALLOC((size_t)APP_EDITOR_TEXTURE_SPRITE_PX * APP_EDITOR_TEXTURE_SPRITE_PX * sizeof(uint32_t));
    assert(argb);
    for( int y = 0; y < APP_EDITOR_TEXTURE_SPRITE_PX; y++ )
    {
        int const sy = y * texture->height / APP_EDITOR_TEXTURE_SPRITE_PX;
        for( int x = 0; x < APP_EDITOR_TEXTURE_SPRITE_PX; x++ )
        {
            int const sx = x * texture->width / APP_EDITOR_TEXTURE_SPRITE_PX;
            argb[y * APP_EDITOR_TEXTURE_SPRITE_PX + x] =
                ((uint32_t)texture->texels[sy * texture->width + sx] & 0xFFFFFFu) | 0xFF000000u;
        }
    }
    sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
    assert(sprites);
    sprites[0] = ToriDraw_SpriteNewFromArgbOwned(argb, APP_EDITOR_TEXTURE_SPRITE_PX, APP_EDITOR_TEXTURE_SPRITE_PX);
    assert(sprites[0]);
    ToriDraw_SceneSpriteAdd(app->scene, scene_id, sprites, 1);
    return scene_id;
}
#endif

void
app_map_editor_ui_services(
    struct App* app,
    struct EditorUiAppServices* out)
{
    assert(app);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->user_data = app;
    out->loc_record = ui_service_loc_record;
    out->loc_request = ui_service_loc_request;
    out->hover_tile = ui_service_hover_tile;
    out->scene_window = ui_service_scene_window;
    out->select_terrain = ui_service_select_terrain;
    out->camera_to_tile = ui_service_camera_to_tile;
    out->tile_flags = ui_service_tile_flags;
    out->path_steps = ui_service_path_steps;
    out->can_step = ui_service_can_step;
    out->preview_invalidate = ui_service_preview_invalidate;
    out->preview_orbit = ui_service_preview_orbit;
    out->preview_zoom = ui_service_preview_zoom;
    out->preview_pan = ui_service_preview_pan;
    out->world_busy = ui_service_world_busy;
    out->request_redraw = ui_service_request_redraw;
    /* The square picker's world map, native and web: the web's DOM well
     * draws the pictures image_publish hands the page (graph.image,
     * src/plugin_chrome/runtime-source.js). */
    out->worldmap_area = ui_service_worldmap_area;
    out->worldmap_poll = ui_service_worldmap_poll;
    out->worldmap_render_tile = ui_service_worldmap_render_tile;
    out->image_publish = ui_service_image_publish;
    out->worldmap_icons = ui_service_worldmap_icons;
    out->now_us = ui_service_now_us;
    out->last_frame_us = ui_service_last_frame_us;
#if !defined(__EMSCRIPTEN__)
    /* The Catalog's row thumbnails: scene sprites, which a DOM page has no
     * pixels for (its cells list draws the empty cell). */
    out->loc_thumbnail = ui_service_loc_thumbnail;
    /* The Accounts panel's wells: item icons and the worn slots'
     * silhouettes, scene sprites as the thumbnails are. */
    out->obj_icon = ui_service_obj_icon;
    out->cache_sprite = ui_service_cache_sprite;
    out->overlay_texture = ui_service_overlay_texture;
    /* The Gallery's tiles and the Catalog's npc rows: one renderer for the
     * small pictures of loc, npc and obj records (app_record_thumbs.c). */
    out->record_thumb = ui_service_record_thumb;
    /* The quest board's screenshots: decoded from disk, which a page has no
     * path to (its board lists the paths). */
    out->png_publish = ui_service_png_publish;
#endif
    /* Pop out (app/app_editor_view.c). */
    out->world_camera = EditorView_AppWorldCamera;
    /* A scene's Enter (editor/panels/edpanel_scenes.c). */
    out->world_camera_set = EditorView_AppWorldCameraSet;
    out->spawn_panel = EditorView_AppSpawnPanel;
    /* The Camera path panel (app/app_editor_campath.c): the camera read and
     * put exactly, and the ground its heights are measured from. */
    out->world_eye = EditorCamPath_AppEye;
    out->world_eye_set = EditorCamPath_AppEyeSet;
    out->world_ground = EditorCamPath_AppGround;
    /* The Minimap view (app/app_editor_minimap.c): the client's bake without
     * a player, and the map icons' sprites. */
    out->minimap_blocks = EditorMinimap_AppBlocks;
    out->mapelement_icon = EditorMinimap_AppElementIcon;
    /* The Tile panel: the collision inspector and its actions. */
    out->tile_inspect = app_tile_inspect_service;
    out->tile_inspect_at = app_tile_inspect_at_service;
    out->tile_action = app_tile_action_service;
}

static struct AppMapEditShadow*
app_edit_shadow_find(
    int map_x,
    int map_z)
{
    for( int i = 0; i < EDITOR_DOC_MAX_SQUARES; i++ )
    {
        struct AppMapEditShadow* sh = &g_app_edit_mirror.squares[i];
        if( sh->used && sh->map_x == map_x && sh->map_z == map_z )
            return sh;
    }
    return NULL;
}

static void
app_edit_shadow_reserve(
    struct AppMapEditShadow* sh,
    int loc_count)
{
    if( loc_count <= sh->loc_cap )
        return;
    sh->loc_cap = loc_count + 256;
    sh->locs = ToriMem_Realloc(ToriMem_Editor(), sh->locs, (size_t)sh->loc_cap * sizeof(*sh->locs));
    assert(sh->locs);
    sh->handles =
        ToriMem_Realloc(ToriMem_Editor(), sh->handles, (size_t)sh->loc_cap * sizeof(*sh->handles));
    assert(sh->handles);
}

/* The provider's two records for a square, from the document -- what
 * Editor_LoadSquare seeds, done here so the shadow and the provider are
 * written together. */
static void
app_edit_seed_provider(
    const struct AppEditCtx* ctx,
    const struct Editor_Square* square)
{
    int map_id = CacheProvider_MapId(square->map_x, square->map_z);
    struct ToriRS_MapTerrain* terrain = CacheProvider_MapTerrainGet(ctx->provider, map_id);
    struct ToriRS_MapLocs* locs = CacheProvider_MapSceneryGet(ctx->provider, map_id);

    if( !terrain )
    {
        terrain = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*terrain));
        assert(terrain);
        CacheProvider_MapTerrainAdd(ctx->provider, map_id, terrain);
    }
    Editor_SquareDeriveTerrain(square, ctx->editor->doc.profile, terrain);
    if( !locs )
    {
        locs = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*locs));
        assert(locs);
        CacheProvider_MapSceneryAdd(ctx->provider, map_id, locs);
    }
    ToriMem_Free(ToriMem_Assets(), locs->locs);
    locs->locs = NULL;
    Editor_SquareDeriveLocs(square, locs);
}

static void
app_edit_shadow_take(
    struct AppMapEditShadow* sh,
    const struct Editor_Square* square)
{
    if( !sh->tiles )
    {
        sh->tiles = ToriMem_Alloc(ToriMem_Editor(), sizeof(*sh->tiles) * EDITOR_SQUARE_TILES);
        assert(sh->tiles);
    }
    memcpy(sh->tiles, square->tiles, sizeof(*sh->tiles) * EDITOR_SQUARE_TILES);
    app_edit_shadow_reserve(sh, square->loc_count);
    if( square->loc_count > 0 )
        memcpy(sh->locs, square->locs, sizeof(*sh->locs) * (size_t)square->loc_count);
    for( int i = 0; i < square->loc_count; i++ )
        sh->handles[i] = WORLD_BUILDER_HANDLE_NONE;
    sh->loc_count = square->loc_count;
}

/*
 * A square the world is about to load: give it a shadow, and the provider the
 * records the shadow describes. A square that already has one keeps it -- the
 * provider already holds what it says, edits included. No-op under STATIC.
 *
 * The App-free core of app_map_editor_shadow_seed; edit_world_test calls it.
 */
void
app_map_editor_edit_seed(
    struct Editor* editor,
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    int map_x,
    int map_z)
{
    struct AppEditCtx ctx = { editor, provider, builder, NULL, NULL };
    struct Editor_Square* square;

    assert(editor);
    assert(provider);
    assert(builder);
    if( WorldBuilder_GetLayout(builder) != WORLD_BUILDER_LAYOUT_EDIT )
        return;
    square = Editor_DocFindSquare(&editor->doc, map_x, map_z);
    if( !square || !square->loaded || app_edit_shadow_find(map_x, map_z) )
        return;
    for( int i = 0; i < EDITOR_DOC_MAX_SQUARES; i++ )
    {
        struct AppMapEditShadow* sh = &g_app_edit_mirror.squares[i];
        if( sh->used )
            continue;
        sh->used = 1;
        sh->map_x = map_x;
        sh->map_z = map_z;
        app_edit_seed_provider(&ctx, square);
        app_edit_shadow_take(sh, square);
        return;
    }
    /* The document holds at most EDITOR_DOC_MAX_SQUARES, and so does this. */
    assert(0 && "app_map_editor: more shadowed squares than the document can hold");
}

/* app_world_load_begin, after Editor_LoadSquare: the square's first shadow,
 * taken with the seed so the flush can tell what later commands changed. */
void
app_map_editor_shadow_seed(
    struct App* app,
    int map_x,
    int map_z)
{
    assert(app);
    assert(app->map_editor);
    app_map_editor_edit_seed(app->map_editor->session, app->provider, app->world_builder, map_x, map_z);
}

/* Squares one world load takes (app_world_load.c's APP_WORLD_MAP_SQUARE_MAX). */
#define APP_MAP_EDITOR_OPEN_MAX 16
_Static_assert(EDITOR_DOC_WORLD_SQUARES_MAX <= APP_MAP_EDITOR_OPEN_MAX, "a fitted world is one load");

/** Whether square (map_x, map_z) is one the window's world was built from
 *  (not merely inside its bounding box). */
static int
app_map_editor_square_shown(
    struct App* app,
    int map_x,
    int map_z)
{
    if( !app->world_builder || !app->world || !WorldLoadState_Active(&app->world_load) )
        return 0;
    if( WorldBuilder_GetLayout(app->world_builder) == WORLD_BUILDER_LAYOUT_EDIT )
        return WorldEdit_SquareInWindow(app->world_builder, map_x, map_z);
    /* STATIC keeps no list of what it baked: its box is all it knows. */
    return map_x >= app->world->_chunk_sw_x && map_x <= app->world->_chunk_ne_x
           && map_z >= app->world->_chunk_sw_z && map_z <= app->world->_chunk_ne_z;
}

/** The squares of the mirror the window's world shows now, as (x, z) pairs
 *  into `out` (at most `max` pairs). */
static int
app_map_editor_shown_squares(
    struct App* app,
    int* out,
    int max)
{
    struct Editor_Doc const* doc = &app->map_editor->session->doc;
    int count = 0;

    for( int i = 0; i < doc->square_count && count < max; i++ )
    {
        if( !doc->squares[i].loaded || !app_map_editor_square_shown(app, doc->squares[i].map_x, doc->squares[i].map_z) )
            continue;
        out[count * 2] = doc->squares[i].map_x;
        out[count * 2 + 1] = doc->squares[i].map_z;
        count++;
    }
    return count;
}

/**
 * The mirror lets go of every square that is not in `kept_xz` and owes
 * nothing: no unsaved edit, or a scratch slot a Place cleared. Its shadow
 * goes with it, so a later open seeds the provider from the text again. A
 * square with unsaved edits stays an open document (the picker's strip shows
 * it, dotted) until it is saved or undone.
 *
 * Without this the mirror kept every square it ever opened, and the next
 * "add to the open set" built one scene around all of them: the boot square
 * rode along for the whole session (F10, 2026-11-11).
 */
static void
app_map_editor_release_squares(
    struct App* app,
    const int* kept_xz,
    int kept_count)
{
    struct Editor_Doc* doc = &app->map_editor->session->doc;

    for( int i = doc->square_count - 1; i >= 0; i-- )
    {
        struct Editor_Square const* square = &doc->squares[i];
        struct AppMapEditShadow* sh;
        char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
        int const map_x = square->map_x;
        int const map_z = square->map_z;
        int kept = 0;

        for( int k = 0; k < kept_count && !kept; k++ )
            kept = kept_xz[k * 2] == map_x && kept_xz[k * 2 + 1] == map_z;
        if( kept || !square->loaded )
            continue;
        if( (square->dirty_map || square->dirty_loc)
            && !(Editor_DocStorageIsScratch(doc->square_storage[i]) && Editor_SquareIsBlank(square)) )
            continue;
        if( doc->square_storage[i][0] )
            snprintf(key, sizeof(key), "%s/m%d_%d", doc->square_storage[i], map_x, map_z);
        else
            snprintf(key, sizeof(key), "m%d_%d", map_x, map_z);
        Editor_CloseDoc(app->map_editor->session, EDITOR_DOC_SQUARE, key);
        sh = app_edit_shadow_find(map_x, map_z);
        if( sh )
            sh->used = 0;
        (void)Editor_DocCloseSquare(doc, map_x, map_z);
        TORIRS_LOG("editor: %s left the window's world with nothing unsaved; its document is closed\n", key);
    }
}

/**
 * Load `count` squares as the window's world, built around
 * `chunks_xz[anchor]` -- the square being opened. A world is one grid over
 * the bounding box of its squares (EDITOR_DOC_WORLD_SIDE_MAX), so squares
 * too far from the anchor to share one are left out, said in a sentence, and
 * stay open documents when they hold unsaved edits. Every open, add and
 * close goes through here: a far-apart set is never a scene (it was a
 * "single allocation over 4 GB" abort, F7).
 */
static void
app_map_editor_world_begin(
    struct App* app,
    struct Editor_Panel* panel,
    const int* chunks_xz,
    int count,
    int anchor)
{
    int kept[EDITOR_DOC_WORLD_SQUARES_MAX * 2];
    int dropped[(EDITOR_DOC_MAX_SQUARES + 1) * 2];
    int dropped_count = 0;
    int kept_count;

    assert(count > 0);
    assert(count <= EDITOR_DOC_MAX_SQUARES + 1);

    kept_count = Editor_DocWorldFit(chunks_xz, count, anchor, kept, dropped, &dropped_count);
    if( dropped_count > 0 && panel->ui )
    {
        char names[96];
        int used = 0;

        names[0] = '\0';
        for( int i = 0; i < dropped_count && used < (int)sizeof(names) - 24; i++ )
            used += snprintf(names + used, sizeof(names) - (size_t)used, "%sm%d_%d", i ? ", " : "", dropped[i * 2],
                dropped[i * 2 + 1]);
        if( used >= (int)sizeof(names) - 24 )
            snprintf(names + used, sizeof(names) - (size_t)used, ", ...");
        Editor_UiStatus(panel->ui,
            "%s left this window's world: too far from m%d_%d for one scene (at most %d x %d squares); unsaved "
            "edits stay open",
            names, chunks_xz[anchor * 2], chunks_xz[anchor * 2 + 1], EDITOR_DOC_WORLD_SIDE_MAX,
            EDITOR_DOC_WORLD_SIDE_MAX);
    }
    app_map_editor_release_squares(app, kept, kept_count);
    WorldLoadState_ForgetAttempt(&app->world_load);
    app_world_load_begin(app, kept, kept_count);
}

/**
 * Close one square of the window's world (the Squares pane's Close square,
 * File > Close square, the strip's Shift+click; past the save guard): the
 * world reloads with every other square it shows now. A square with nothing
 * unsaved leaves the mirror too (app_map_editor_release_squares); one whose
 * edits the guard was told not to save stays an open document until saved or
 * undone. Refused, with the reason in the status bar, when it is the only
 * square shown (a window always shows one) or not shown at all.
 */
static void
app_map_editor_close_square(
    struct App* app,
    struct Editor_Panel* panel)
{
    struct Editor_Doc* doc = &app->map_editor->session->doc;
    int chunks[APP_MAP_EDITOR_OPEN_MAX * 2];
    int count = 0;
    int shown = 0;

    if( !app->world_builder )
    {
        if( panel->ui )
            Editor_UiStatus(panel->ui, "Close refused: this window has no world yet");
        return;
    }
    for( int i = 0; i < doc->square_count && count < APP_MAP_EDITOR_OPEN_MAX; i++ )
    {
        struct Editor_Square const* square = &doc->squares[i];
        if( !square->loaded || !app_map_editor_square_shown(app, square->map_x, square->map_z) )
            continue;
        if( square->map_x == panel->sq_close_x && square->map_z == panel->sq_close_z )
        {
            shown = 1;
            continue;
        }
        chunks[count * 2] = square->map_x;
        chunks[count * 2 + 1] = square->map_z;
        count++;
    }
    if( !shown )
    {
        if( panel->ui )
            Editor_UiStatus(panel->ui, "Close refused: m%d_%d is not in this window's world", panel->sq_close_x,
                panel->sq_close_z);
        return;
    }
    if( count == 0 )
    {
        if( panel->ui )
            Editor_UiStatus(panel->ui, "Close refused: m%d_%d is the only square this window shows; open another first",
                panel->sq_close_x, panel->sq_close_z);
        return;
    }
    TORIRS_LOG("editor: closing m%d_%d (%d square%s left)\n", panel->sq_close_x, panel->sq_close_z, count,
        count == 1 ? "" : "s");
    if( panel->ui )
        Editor_UiStatus(panel->ui, "Closed m%d_%d: %d square%s left in this window", panel->sq_close_x,
            panel->sq_close_z, count, count == 1 ? "" : "s");
    /* What is left is what was shown, so it fits; the closed square's
     * document goes too when it owes nothing (the save guard came first). */
    app_map_editor_world_begin(app, panel, chunks, count, 0);
}

/**
 * Load the working set the Square map's Open squares asked for: those
 * squares together, in place of what the window shows. A square from a session
 * (or a created one) opens in the mirror by its full key first, as a single
 * open does; the camera goes to the first square's centre once it lands.
 */
static void
app_map_editor_open_square_set(
    struct App* app,
    struct Editor_Panel* panel)
{
    int chunks[EDITOR_UI_OPEN_SET_MAX * 2];
    int count = 0;
    int waiting = 0;
    struct AppEditCtx ctx = { app->map_editor->session, app->provider, app->world_builder, app->world, app->scene };

    /* Every square's document first, without waiting: the set opens on the
     * frame the last one is in (app_map_editor_open_pending_square asks again
     * each frame while sq_set_count holds it). */
    for( int i = 0; i < panel->sq_set_count; i++ )
    {
        struct EditorUiSquareRef const* ref = &panel->sq_set[i];
        char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
        if( ref->storage[0] )
            snprintf(key, sizeof(key), "%s/m%d_%d", ref->storage, ref->map_x, ref->map_z);
        else
            snprintf(key, sizeof(key), "m%d_%d", ref->map_x, ref->map_z);
        waiting += Editor_OpenDocAsync(app->map_editor->session, EDITOR_DOC_SQUARE, key) == 0;
    }
    if( waiting > 0 )
        return;

    for( int i = 0; i < panel->sq_set_count; i++ )
    {
        struct EditorUiSquareRef const* ref = &panel->sq_set[i];
        if( ref->storage[0] )
        {
            char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
            snprintf(key, sizeof(key), "%s/m%d_%d", ref->storage, ref->map_x, ref->map_z);
            /* Answered above (loaded, or refused): this reads it, never
             * asks again and waits. */
            if( Editor_OpenDocAsync(app->map_editor->session, EDITOR_DOC_SQUARE, key) <= 0 )
            {
                TORIRS_ERR("editor: cannot open %s\n", key);
                continue;
            }
        }
        chunks[count * 2] = ref->map_x;
        chunks[count * 2 + 1] = ref->map_z;
        count++;
    }
    panel->sq_set_count = 0;
    if( count == 0 )
        return;
    for( int i = 0; i < count; i++ )
    {
        struct Editor_Square* square = Editor_DocFindSquare(&app->map_editor->session->doc, chunks[i * 2], chunks[i * 2 + 1]);
        if( square && square->loaded && app->provider )
            app_edit_seed_provider(&ctx, square);
    }
    TORIRS_LOG("editor: opening a working set of %d square%s\n", count, count == 1 ? "" : "s");
    /* The first is the one nearest the set's middle: the scene is built
     * around it, and a set too wide for one scene loses its far squares. */
    app_map_editor_world_begin(app, panel, chunks, count, 0);
    panel->sq_goto_pending = 1;
    panel->sq_goto_level = 0;
    panel->sq_goto_x = chunks[0] * 64 + 32;
    panel->sq_goto_z = chunks[1] * 64 + 32;
}

/**
 * Start a load the square picker asked for. Runs on the frame boundary with
 * the other editor drains, so a panel click never loads a world mid-tick.
 *
 * Replace opens the one square; add keeps every square the document has open
 * and adds this one (a world load names its whole square list). A square from
 * a session (or one DOC_CREATE just made) is opened in the mirror by its full
 * key first and its provider records seeded from the document, because the
 * load's own seeding only reads maps/ by coordinates.
 */
void
app_map_editor_open_pending_square(struct App* app)
{
    struct Editor_Panel* panel;
    int chunks[(APP_MAP_EDITOR_OPEN_MAX + 1) * 2];
    int count = 0;

    assert(app);

    panel = &app->map_editor->editor_panel;
    if( !app->map_editor )
        return;
    /* A load that went on without squares whose documents were still on
     * their way (Editor_LoadSquare -1, the editor's start-up among them)
     * showed the cache there: once every one is in, the scene loads again
     * from the text, the camera held. Nothing waited meanwhile. */
    if( app->map_editor->session->squares_deferred && Editor_OpensPending(app->map_editor->session) == 0
        && !WorldLoadState_Inflight(&app->world_load) && !panel->sq_open_pending && panel->sq_set_count == 0 )
    {
        int shown[APP_MAP_EDITOR_OPEN_MAX * 2];
        int const shown_count = app_map_editor_shown_squares(app, shown, APP_MAP_EDITOR_OPEN_MAX);
        struct AppEditCtx ctx = { app->map_editor->session, app->provider, app->world_builder, app->world, app->scene };

        app->map_editor->session->squares_deferred = 0;
        if( shown_count > 0 && app->provider )
        {
            for( int i = 0; i < shown_count; i++ )
            {
                struct Editor_Square* square =
                    Editor_DocFindSquare(&app->map_editor->session->doc, shown[i * 2], shown[i * 2 + 1]);
                if( square && square->loaded )
                    app_edit_seed_provider(&ctx, square);
            }
            TORIRS_LOG("editor: %d square%s arrived; the scene loads them from their text\n", shown_count,
                shown_count == 1 ? "" : "s");
            WorldLoadState_ForgetAttempt(&app->world_load);
            app_world_load_begin(app, shown, shown_count);
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }
    }
    /* The camera move an Open asked for, once the square's load has landed.
     * Cleared whether or not the tile turned out to be in the scene, so a
     * square the load could not bring does not keep a stale request. */
    if( panel->sq_goto_pending && !WorldLoadState_Inflight(&app->world_load) && app->world )
    {
        panel->sq_goto_pending = 0;
        if( ui_service_camera_to_tile(app, panel->sq_goto_x, panel->sq_goto_z, panel->sq_goto_level) )
            RedrawRequest_Raise(&app->redraw_request);
        else if( panel->ui )
            Editor_UiLog(panel->ui, "editor: m%d_%d is not in the scene after its open", panel->sq_goto_x / 64,
                panel->sq_goto_z / 64);
    }
    /* A close waits for the load in flight and for an open asked before it. */
    if( panel->sq_close_pending && !panel->sq_open_pending && panel->sq_set_count == 0
        && !WorldLoadState_Inflight(&app->world_load) )
    {
        panel->sq_close_pending = 0;
        app_map_editor_close_square(app, panel);
        return;
    }
    if( panel->sq_set_count > 0 )
    {
        if( !WorldLoadState_Inflight(&app->world_load) )
            app_map_editor_open_square_set(app, panel);
        return;
    }
    if( !panel->sq_open_pending )
        return;
    if( WorldLoadState_Inflight(&app->world_load) )
        return; /* the request waits for the load in flight */
    if( panel->sq_open_add )
    {
        /* The squares ADDED (editor_openset.h): every document asked for at
         * once -- the server answers them back to back -- and the set opens
         * as one load, with what the window shows, once all are in. The
         * status line counts them meanwhile; nothing waits. */
        struct Editor_OpenSet* adds = &panel->sq_adds;
        int waiting = 0;
        int shown[APP_MAP_EDITOR_OPEN_MAX * 2];
        int shown_count;

        if( adds->count == 0 )
        {
            panel->sq_open_pending = 0; /* every add was cancelled */
            return;
        }
        for( int i = 0; i < adds->count; i++ )
        {
            char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
            if( adds->refs[i].storage[0] )
                snprintf(key, sizeof(key), "%s/m%d_%d", adds->refs[i].storage, adds->refs[i].map_x,
                    adds->refs[i].map_z);
            else
                snprintf(key, sizeof(key), "m%d_%d", adds->refs[i].map_x, adds->refs[i].map_z);
            waiting += Editor_OpenDocAsync(app->map_editor->session, EDITOR_DOC_SQUARE, key) == 0;
        }
        if( waiting > 0 )
            return;
        panel->sq_open_pending = 0;
        /* What the window shows stays (as many as fit beside the adds), then
         * the adds in the order asked; the last asked is the anchor. */
        shown_count = app_map_editor_shown_squares(app, shown, APP_MAP_EDITOR_OPEN_MAX);
        for( int i = 0; i < shown_count && count < APP_MAP_EDITOR_OPEN_MAX - adds->count; i++ )
        {
            int in_set = 0;
            for( int k = 0; k < adds->count; k++ )
                in_set |= adds->refs[k].map_x == shown[i * 2] && adds->refs[k].map_z == shown[i * 2 + 1];
            if( in_set )
                continue;
            chunks[count * 2] = shown[i * 2];
            chunks[count * 2 + 1] = shown[i * 2 + 1];
            count++;
        }
        for( int i = 0; i < adds->count && count < APP_MAP_EDITOR_OPEN_MAX; i++ )
        {
            chunks[count * 2] = adds->refs[i].map_x;
            chunks[count * 2 + 1] = adds->refs[i].map_z;
            count++;
        }
        Editor_OpenSetClear(adds);
        {
            struct AppEditCtx ctx = { app->map_editor->session, app->provider, app->world_builder, app->world,
                app->scene };
            for( int i = 0; i < count; i++ )
            {
                struct Editor_Square* square =
                    Editor_DocFindSquare(&app->map_editor->session->doc, chunks[i * 2], chunks[i * 2 + 1]);
                if( square && square->loaded && app->provider )
                    app_edit_seed_provider(&ctx, square);
            }
        }
        TORIRS_LOG("editor: adding squares: %d in the window\n", count);
        app_map_editor_world_begin(app, panel, chunks, count, count - 1);
        if( panel->sq_open_goto_valid )
        {
            panel->sq_goto_pending = 1;
            panel->sq_goto_x = panel->sq_open_goto_x;
            panel->sq_goto_z = panel->sq_open_goto_z;
            panel->sq_goto_level = panel->sq_open_goto_level;
            panel->sq_open_goto_valid = 0;
        }
        return;
    }
    {
        /* The square's document first, without waiting: the open stays
         * pending (the window drawing) until its DOC_OPEN is answered, and
         * the load then seeds from the mirror instead of waiting inside
         * Editor_LoadSquare. A failure falls through to the old path, which
         * says why. */
        char key[EDITOR_DOC_KEY_MAX + EDITOR_DOC_STORAGE_MAX];
        if( panel->sq_open_storage[0] )
            snprintf(key, sizeof(key), "%s/m%d_%d", panel->sq_open_storage, panel->sq_open_x, panel->sq_open_z);
        else
            snprintf(key, sizeof(key), "m%d_%d", panel->sq_open_x, panel->sq_open_z);
        if( Editor_OpenDocAsync(app->map_editor->session, EDITOR_DOC_SQUARE, key) == 0 )
            return;
    }
    panel->sq_open_pending = 0;

    if( panel->sq_open_storage[0] )
    {
        char key[EDITOR_DOC_KEY_MAX];
        snprintf(key, sizeof(key), "%s/m%d_%d", panel->sq_open_storage, panel->sq_open_x, panel->sq_open_z);
        /* Answered above (loaded, or refused): read, never waited for. */
        if( Editor_OpenDocAsync(app->map_editor->session, EDITOR_DOC_SQUARE, key) <= 0 )
        {
            TORIRS_ERR("editor: cannot open %s\n", key);
            return;
        }
    }

    if( panel->sq_open_add )
    {
        /* Add keeps what the window SHOWS, not every square the mirror has
         * open: a square opened for a copy, or left behind by an Open
         * elsewhere, is not part of this scene. */
        int shown[APP_MAP_EDITOR_OPEN_MAX * 2];
        int const shown_count = app_map_editor_shown_squares(app, shown, APP_MAP_EDITOR_OPEN_MAX);
        for( int i = 0; i < shown_count; i++ )
        {
            if( shown[i * 2] == panel->sq_open_x && shown[i * 2 + 1] == panel->sq_open_z )
                continue;
            chunks[count * 2] = shown[i * 2];
            chunks[count * 2 + 1] = shown[i * 2 + 1];
            count++;
        }
    }
    chunks[count * 2] = panel->sq_open_x;
    chunks[count * 2 + 1] = panel->sq_open_z;
    count++;

    /* Every square already in the mirror seeds the provider from the
     * document (an open session square, a created one, unsaved edits). */
    {
        struct AppEditCtx ctx = { app->map_editor->session, app->provider, app->world_builder, app->world, app->scene };
        for( int i = 0; i < count; i++ )
        {
            struct Editor_Square* square = Editor_DocFindSquare(&app->map_editor->session->doc, chunks[i * 2], chunks[i * 2 + 1]);
            if( square && square->loaded && app->provider )
                app_edit_seed_provider(&ctx, square);
        }
    }

    TORIRS_LOG("editor: opening m%d_%d%s (%d square%s)\n", panel->sq_open_x, panel->sq_open_z,
        panel->sq_open_add ? ", added" : "", count, count == 1 ? "" : "s");
    /* Adds asked while this replace was pending open after it, as a set. */
    if( panel->sq_adds.count > 0 )
    {
        panel->sq_open_pending = 1;
        panel->sq_open_add = 1;
    }
    /* The square asked for is the last of the list and the scene's anchor. */
    app_map_editor_world_begin(app, panel, chunks, count, count - 1);
    /* Open brings the camera: to the tile the open asked for (the palette's
     * coordinates), else the square's centre. Add to open set keeps the view
     * where it is -- unless a tile was asked for. */
    if( !panel->sq_open_add || panel->sq_open_goto_valid )
    {
        panel->sq_goto_pending = 1;
        panel->sq_goto_level = 0;
        if( panel->sq_open_goto_valid )
        {
            panel->sq_goto_x = panel->sq_open_goto_x;
            panel->sq_goto_z = panel->sq_open_goto_z;
            panel->sq_goto_level = panel->sq_open_goto_level;
        }
        else
        {
            panel->sq_goto_x = panel->sq_open_x * 64 + 32;
            panel->sq_goto_z = panel->sq_open_z * 64 + 32;
        }
        panel->sq_open_goto_valid = 0;
    }
}

static int
app_edit_scene_of(
    const struct AppEditCtx* ctx,
    int map_x,
    int map_z,
    int local_x,
    int local_z,
    int* out_x,
    int* out_z)
{
    struct World* world = ctx->world;
    *out_x = World_ToSceneX(world, map_x, local_x);
    *out_z = World_ToSceneZ(world, map_z, local_z);
    return *out_x >= 0 && *out_z >= 0 && *out_x < world->_scene_size &&
           *out_z < world->_scene_size;
}

/* After an EDIT bake, every shadowed square in the window learns its
 * placement handles: the bake placed the provider's list, which is the
 * shadow's, in order. */
static void
app_edit_bind_handles(const struct AppEditCtx* ctx)
{
    struct WorldBuilder* wb = ctx->builder;
    uint32_t serial;

    if( !WorldEdit_Ready(wb) )
        return;
    serial = WorldEdit_BakeSerial(wb);
    if( g_app_edit_mirror.handles_bound && g_app_edit_mirror.handle_serial == serial )
        return;
    for( int i = 0; i < EDITOR_DOC_MAX_SQUARES; i++ )
    {
        struct AppMapEditShadow* sh = &g_app_edit_mirror.squares[i];
        int in_window;
        if( !sh->used )
            continue;
        in_window = WorldEdit_SquareInWindow(wb, sh->map_x, sh->map_z);
        for( int k = 0; k < sh->loc_count; k++ )
            sh->handles[k] = in_window ? WorldEdit_SquarePlacement(wb, sh->map_x, sh->map_z, k)
                                       : WORLD_BUILDER_HANDLE_NONE;
    }
    g_app_edit_mirror.handle_serial = serial;
    g_app_edit_mirror.handles_bound = 1;
}

/* A floor the EDIT world can apply now: what it names is resident. A config
 * the provider lacks would mesh differently from the window bake, which loads
 * it -- so that edit goes through a rebake instead. */
static int
app_edit_floor_ready(
    const struct AppEditCtx* ctx,
    const struct ToriRS_MapFloor* floor)
{
    struct CacheProvider* p = ctx->provider;

    if( floor->underlay_id > 0 && !CacheProvider_UnderlayHas(p, floor->underlay_id - 1) )
        return 0;
    if( floor->overlay_id > 0 )
    {
        struct ToriRS_Flotype* flo;
        if( !CacheProvider_FlotypeHas(p, floor->overlay_id - 1) )
            return 0;
        flo = CacheProvider_FlotypeGet(p, floor->overlay_id - 1);
        if( flo && flo->texture >= 0 && !CacheProvider_TextureHas(p, flo->texture) )
            return 0;
    }
    return 1;
}

/* A loc the EDIT world can place now: its config, every model it names, and
 * its animation are resident, and it is no multiloc (whose rungs the window
 * load resolves and fetches as a closure). */
static int
app_edit_loc_ready(
    const struct AppEditCtx* ctx,
    int loc_id)
{
    struct ToriRS_Location* cfg;

    if( !CacheProvider_LocationHas(ctx->provider, loc_id) )
        return 0;
    cfg = CacheProvider_LocationGet(ctx->provider, loc_id);
    if( !cfg )
        return 0;
    if( cfg->transform_count > 0 )
        return 0;
    for( int row = 0; row < cfg->shapes_and_model_count; row++ )
        for( int k = 0; cfg->models && cfg->lengths && k < cfg->lengths[row]; k++ )
            if( cfg->models[row][k] > 0 && !CacheProvider_ModelHas(ctx->provider, cfg->models[row][k]) )
                return 0;
    if( cfg->seq_id >= 0 && !ToriDraw_SceneAnimationGet(ctx->scene, cfg->seq_id) )
        return 0;
    return 1;
}

static int
app_edit_tile_equal(
    const struct Editor_Tile* a,
    const struct Editor_Tile* b)
{
    return a->has_height == b->has_height && a->height == b->height &&
           a->has_overlay == b->has_overlay && a->overlay_id == b->overlay_id &&
           a->shape == b->shape && a->rotation == b->rotation && a->settings == b->settings &&
           a->underlay_id == b->underlay_id;
}

static int
app_edit_loc_equal(
    const struct Editor_Loc* a,
    const struct Editor_Loc* b)
{
    return a->loc_id == b->loc_id && a->shape == b->shape && a->rotation == b->rotation &&
           a->level == b->level && a->x == b->x && a->z == b->z;
}

/** A bucket for a loc by value (app_edit_loc_equal's fields); `buckets` is a
 *  power of two. */
static int
app_edit_loc_bucket(
    const struct Editor_Loc* loc,
    int buckets)
{
    uint32_t h = 2166136261u;
    int const fields[6] = { loc->loc_id, loc->shape, loc->rotation, loc->level, loc->x, loc->z };

    for( int k = 0; k < 6; k++ )
    {
        h ^= (uint32_t)fields[k];
        h *= 16777619u;
    }
    return (int)(h & (uint32_t)(buckets - 1));
}

/*
 * One queued square: the tiles and locs the document changed since the shadow
 * go to the provider and, where the square is in the EDIT window, to the world
 * as tile_set / loc_remove / loc_place. Returns 1 when the window has to be
 * baked again instead (an asset the world does not hold yet).
 */
static int
app_edit_sync_square(
    const struct AppEditCtx* ctx,
    const struct Editor_Square* square,
    struct AppMapEditShadow* sh)
{
    static uint8_t columns[EDITOR_SQUARE_X * EDITOR_SQUARE_Z];
    struct WorldBuilder* wb = ctx->builder;
    int in_window = WorldEdit_SquareInWindow(wb, square->map_x, square->map_z);
    int rebake = 0;
    int map_id = CacheProvider_MapId(square->map_x, square->map_z);
    struct ToriRS_MapTerrain* terrain = CacheProvider_MapTerrainGet(ctx->provider, map_id);
    struct ToriRS_MapLocs* provider_locs = CacheProvider_MapSceneryGet(ctx->provider, map_id);
    int* handles;

    assert(terrain);
    assert(provider_locs);

    /* Tiles: every column with a changed level is derived whole -- a height
     * on level 0 moves every floor stacked on it. */
    memset(columns, 0, sizeof(columns));
    for( int i = 0; i < EDITOR_SQUARE_TILES; i++ )
        if( !app_edit_tile_equal(&square->tiles[i], &sh->tiles[i]) )
            columns[i % (EDITOR_SQUARE_X * EDITOR_SQUARE_Z)] = 1;
    for( int c = 0; c < EDITOR_SQUARE_X * EDITOR_SQUARE_Z; c++ )
    {
        struct ToriRS_MapFloor column[EDITOR_SQUARE_LEVELS];
        int x = c % EDITOR_SQUARE_X;
        int z = c / EDITOR_SQUARE_X;
        int sx;
        int sz;

        if( !columns[c] )
            continue;
        Editor_TileDeriveColumn(square, x, z, column);
        for( int l = 0; l < EDITOR_SQUARE_LEVELS; l++ )
        {
            ToriRS_MapTerrainSetTile(terrain, x, z, l, ToriRS_MapFloorTile(&column[l]));
            if( !app_edit_floor_ready(ctx, &column[l]) )
                rebake = 1;
        }
        if( in_window && !rebake &&
            app_edit_scene_of(ctx, square->map_x, square->map_z, x, z, &sx, &sz) )
            for( int l = 0; l < EDITOR_SQUARE_LEVELS; l++ )
                WorldBuilder_TileSet(wb, sx, sz, l, &column[l]);
    }

    /* Locs: each document loc takes the handle of an equal shadow loc, so
     * only what really went is removed and only what really came is placed.
     * The document inserts in cache order (an undone delete lands back in the
     * middle of the list), so the lists are matched by value, not walked in
     * step -- a walk would read every loc after an insertion as gone and come
     * back, re-placing the rest of the square and renumbering its elements.
     * Removals go first: a replace frees its tile+shape before the new loc
     * lands there. */
    handles = ToriMem_Alloc(ToriMem_Editor(), sizeof(int) * (size_t)(square->loc_count + 1));
    assert(handles);
    {
        int const buckets = 1024;
        int* head = ToriMem_Alloc(ToriMem_Editor(), sizeof(int) * (size_t)buckets);
        int* next = ToriMem_Alloc(ToriMem_Editor(), sizeof(int) * (size_t)(sh->loc_count + 1));
        unsigned char* taken = ToriMem_Calloc(ToriMem_Editor(), (size_t)(sh->loc_count + 1), 1);
        unsigned char* matched = ToriMem_Calloc(ToriMem_Editor(), (size_t)(square->loc_count + 1), 1);

        assert(head);
        assert(next);
        assert(taken);
        assert(matched);
        for( int b = 0; b < buckets; b++ )
            head[b] = -1;
        /* Chained newest-first; walked below in the shadow's order. */
        for( int i = sh->loc_count - 1; i >= 0; i-- )
        {
            int const b = app_edit_loc_bucket(&sh->locs[i], buckets);
            next[i] = head[b];
            head[b] = i;
        }
        for( int j = 0; j < square->loc_count; j++ )
        {
            handles[j] = WORLD_BUILDER_HANDLE_NONE;
            for( int i = head[app_edit_loc_bucket(&square->locs[j], buckets)]; i >= 0; i = next[i] )
                if( !taken[i] && app_edit_loc_equal(&sh->locs[i], &square->locs[j]) )
                {
                    taken[i] = 1;
                    matched[j] = 1;
                    handles[j] = sh->handles[i];
                    break;
                }
        }
        for( int i = 0; i < sh->loc_count; i++ )
            if( !taken[i] && in_window && !rebake && sh->handles[i] != WORLD_BUILDER_HANDLE_NONE )
                WorldBuilder_LocRemove(wb, sh->handles[i]);
        /* Last first, each ahead of the loc after it in the list (matched,
         * or placed a step ago): EDIT files a placement in map order, and the
         * list's order is the order a fresh bake would place them in. */
        for( int j = square->loc_count - 1; j >= 0; j-- )
        {
            const struct Editor_Loc* loc = &square->locs[j];
            struct World_LocPlacement placement;
            int before = WORLD_BUILDER_HANDLE_NONE;

            if( matched[j] || !in_window || rebake )
                continue;
            if( !app_edit_loc_ready(ctx, loc->loc_id) )
            {
                rebake = 1;
                continue;
            }
            if( !app_edit_scene_of(
                    ctx, square->map_x, square->map_z, loc->x, loc->z, &placement.scene_x,
                    &placement.scene_z) )
                continue;
            placement.level = loc->level;
            placement.loc_id = loc->loc_id;
            placement.shape = loc->shape;
            placement.angle = loc->rotation;
            for( int k = j + 1; k < square->loc_count && before == WORLD_BUILDER_HANDLE_NONE; k++ )
                before = handles[k];
            handles[j] = WorldEdit_LocPlaceBefore(wb, &placement, before);
        }
        ToriMem_Free(ToriMem_Editor(), matched);
        ToriMem_Free(ToriMem_Editor(), taken);
        ToriMem_Free(ToriMem_Editor(), next);
        ToriMem_Free(ToriMem_Editor(), head);
    }
    ToriMem_Free(ToriMem_Assets(), provider_locs->locs);
    provider_locs->locs = NULL;
    Editor_SquareDeriveLocs(square, provider_locs);

    app_edit_shadow_take(sh, square);
    memcpy(sh->handles, handles, sizeof(int) * (size_t)square->loc_count);
    ToriMem_Free(ToriMem_Editor(), handles);
    return rebake;
}

/*
 * The EDIT layout's per-frame step, App-free: every square the mirror queued
 * since the last step reaches the world as tile-local edits, then one
 * WorldBuilder_Flush shows them. Call it after Editor_PumpFacts, with no world
 * load in flight. Returns 1 when the window must be baked again from the
 * provider (which already holds every edit) instead -- an asset the world
 * lacks, a bridge flag, a square it never shadowed.
 */
int
app_map_editor_edit_step(
    struct Editor* editor,
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    struct AppEditCtx ctx = { editor, provider, builder, world, scene };
    int rebake = 0;

    assert(editor);
    assert(provider);
    assert(builder);
    assert(world);
    assert(scene);

    app_edit_bind_handles(&ctx);
    for( int i = 0; i < editor->rebuild_count; i++ )
    {
        int map_x = editor->rebuild_queue[i * 2];
        int map_z = editor->rebuild_queue[i * 2 + 1];
        struct Editor_Square* square = Editor_DocFindSquare(&editor->doc, map_x, map_z);
        struct AppMapEditShadow* sh;

        /* Its collision rasters (and its neighbours', which a wall or a
         * large loc reaches into) are stale. */
        app_map_editor_collision_mark_square(map_x, map_z);
        /* A neighbour across the seam the document never opened. */
        if( !square || !square->loaded )
            continue;
        sh = app_edit_shadow_find(map_x, map_z);
        if( !sh )
        {
            /* Never pushed: nothing to compare with, so the provider takes the
             * whole square and, if the world shows it, the window rebakes. */
            app_map_editor_edit_seed(editor, provider, builder, map_x, map_z);
            if( WorldEdit_SquareInWindow(builder, map_x, map_z) )
                rebake = 1;
            continue;
        }
        rebake |= app_edit_sync_square(&ctx, square, sh);
    }
    editor->rebuild_count = 0;

    if( !rebake && WorldBuilder_Flush(builder) == WORLD_BUILDER_FLUSH_REBUILD )
        rebake = 1;
    return rebake;
}

/** A floor record the editor defined since the last flush is one ground in
 *  the window may wear: the window is baked again (hooks.floor_define). */

void
app_map_editor_floor_define(
    struct App* app,
    int is_overlay,
    int config_id,
    uint32_t rgb,
    int texture,
    int blend_rgb,
    int hide_underlay,
    int rebake)
{
    struct ToriRS_Flotype* held;
    struct ToriRS_Flotype* flo;

    assert(app);
    assert(config_id >= 0);
    if( !app->provider )
        return;
    /* An underlay is a colour and nothing else (ToriRS_FlotypeFromRSCache
     * Underlay). */
    if( !is_overlay )
    {
        texture = -1;
        blend_rgb = -1;
        hide_underlay = 0;
    }
    held = is_overlay ? CacheProvider_FlotypeGet(app->provider, config_id)
                      : CacheProvider_UnderlayGet(app->provider, config_id);
    if( held && held->rgb_color == (int)(rgb & 0xffffff) && held->texture == texture
        && held->secondary_rgb_color == blend_rgb && held->hide_underlay == (hide_underlay != 0) )
        return;
    /* As the load tasks make one (torirs_flotype_from_rscache.c): the Add
     * takes it, and frees the record it replaces. */
    flo = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*flo));
    assert(flo);
    flo->id = config_id;
    flo->rgb_color = (int)(rgb & 0xffffff);
    flo->texture = texture;
    flo->secondary_rgb_color = blend_rgb;
    flo->hide_underlay = hide_underlay != 0;
    if( is_overlay )
        CacheProvider_FlotypeAdd(app->provider, config_id, flo);
    else
        CacheProvider_UnderlayAdd(app->provider, config_id, flo);
    if( rebake )
        app_mapeditor_state(app)->edit.floor_rebake = 1;
    RedrawRequest_Raise(&app->redraw_request);
}

/* Bake the window the world shows again, from the provider. */
static void
app_edit_rebake_window(struct App* app)
{
    int chunks[APP_MAP_EDITOR_OPEN_MAX * 2];
    /* The squares it was built from, not every cell of its bounding box: an
     * L of three squares stays three, and a rebake opens no document. */
    int const count = app_map_editor_shown_squares(app, chunks, APP_MAP_EDITOR_OPEN_MAX);

    if( count == 0 )
        return;
    WorldLoadState_ForgetAttempt(&app->world_load);
    app_world_load_begin(app, chunks, count);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * The EDIT layout's frame (design #world: Editor_DrainRebuilds becomes
 * Editor_Flush). The document's changes since last frame reach the world as
 * tile-local edits, and one WorldBuilder_Flush shows them all; a square is
 * never remeshed whole.
 */
static void
app_map_editor_flush_edits(struct App* app)
{
    int had_work;

    if( WorldLoadState_Inflight(&app->world_load) )
        return; /* the load lands first; the queue waits for it */
    if( !app->world || !WorldLoadState_Active(&app->world_load) )
        return;
    had_work = app->map_editor->session->rebuild_count > 0;
    /* The document changed under the ghost: take it down first, so the sync
     * never meets an occupant the ghost has hidden. It is back next frame. */
    if( had_work && app->map_editor->map_ghost.active )
        app_map_editor_ghost_remove(app);
    /* A floor record the ground may wear was defined: the tiles baked
     * without it (a hole) or with its old colour are only right again from
     * a bake. The queued edits are in the provider's squares by the same
     * step, so the bake shows them too. */
    if( app_mapeditor_state(app)->edit.floor_rebake )
    {
        app_mapeditor_state(app)->edit.floor_rebake = 0;
        (void)app_map_editor_edit_step(app->map_editor->session, app->provider, app->world_builder, app->world, app->scene);
        app_edit_rebake_window(app);
        return;
    }
    if( app_map_editor_edit_step(
            app->map_editor->session, app->provider, app->world_builder, app->world, app->scene) )
    {
        app_edit_rebake_window(app);
        return;
    }
    if( had_work )
        RedrawRequest_Raise(&app->redraw_request);
}

static void
app_map_editor_flush(struct App* app)
{
    uint64_t t;

    /* Other clients' edits land here, queued by square like ours. The pump
     * is also where an embedded editor server runs its slice (the catalog's
     * warm build among it): the frame stats count it as pump, not flush. */
    t = FrameStats_Now();
    Editor_PumpFacts(app->map_editor->session);
    FrameStats_Span(FRAME_STATS_PUMP, t);
    t = FrameStats_Now();
    /* A session record the world may show was decoded again from its text (a
     * field set in the Record panel, a copy undone or redone,
     * editor/editor_sessionrecs.h): what stands of it was built from the old
     * record, and only a bake of the window shows the new one -- the floor
     * records' rule, and its flag. */
    if( Editor_SessionRecords_Tick() )
    {
        app_mapeditor_state(app)->edit.floor_rebake = 1;
        TorirsModelInstCache_Clear(&app->model_inst_cache);
    }
    app_map_editor_flush_edits(app);
    FrameStats_Span(FRAME_STATS_EDIT_FLUSH, t);
}

/* ---- the World panel and the saved layout --------------------------------- */

/**
 * The world's screen rect follows the editor's World panel.
 *
 * Called by app_update_world_viewport (app_viewport.c) right after it latched
 * the UI tree's WORLD emit into `world_views.emit_desc`, and before the projection
 * scale is derived from it. Every consumer of the world rect reads that one
 * desc -- the 3D paint and the renderers' viewport, app_world_mouse_gate and
 * the hover pick, the overlays (app_overlay.c: brush footprint, editor ghosts,
 * selection marks project through app_world_project.c on the same desc), the
 * minimenu -- so rewriting it here is what makes all of them follow the
 * panel. While the editor's panels show and the World panel is hidden, the
 * world is not drawn and not picked (world_views.emit_valid = 0).
 *
 * Untouched while the panels are hidden (a viewer window, panel=tab, the
 * editor closed) and before the first layout: the world keeps the game's own
 * rect, the whole frame.
 */
/** The editor owns the world rect now: its panels show, and laid out. */
static struct EditorUi const*
app_map_editor_world_owner(struct App const* app)
{
    if( !app->map_editor || !app->map_editor->editor_panel.built ||
        !app->map_editor->editor_panel.visible || !app->map_editor->editor_panel.ui )
        return NULL;
    if( app->map_editor->editor_panel.ui->layout_surface_w <= 0 )
        return NULL;
    return app->map_editor->editor_panel.ui;
}

/** The World body cut to the widget box (surface pixels); 0 when nothing of
 *  it is left (the panel hidden, or dragged off the box). */
static int
app_map_editor_world_cut(
    struct App const* app,
    struct EditorUi const* ui,
    int box_x,
    int box_y,
    int box_w,
    int box_h,
    struct EditorUiRect* out)
{
    struct EditorUiRect const r = Editor_UiWorldRect(ui);
    int const x0 = r.x > box_x ? r.x : box_x;
    int const y0 = r.y > box_y ? r.y : box_y;
    int const x1 = r.x + r.w < box_x + box_w ? r.x + r.w : box_x + box_w;
    int const y1 = r.y + r.h < box_y + box_h ? r.y + r.h : box_y + box_h;

    (void)app;
    if( r.w <= 0 || r.h <= 0 || x1 <= x0 || y1 <= y0 )
        return 0;
    out->x = x0;
    out->y = y0;
    out->w = x1 - x0;
    out->h = y1 - y0;
    return 1;
}

/**
 * The world widget's letterbox while the editor owns the world
 * (UITREE_HOST_GET_WORLD_LETTERBOX, answered from app_host_request.c): the
 * reference's own mechanism for drawing the world into PART of its widget
 * (VIEWPORT_CLAMPFOV, class159.method5357) -- the emit desc becomes the cut
 * rectangle, the rest of the widget's box is painted black by the frame
 * (torirs_frame.c frame_world_letterbox_fill), and every reader of the world
 * rect sees the cut. The cut here is the World panel's body. Hidden World:
 * a 1x1 cut just past the box, so the frame paints only the band (black) and
 * the 3D pass's clip is empty; App_MapEditorWorldView also drops the world
 * (no paint, no pick). The box's origin is last frame's (the request carries
 * only its size); the editor's world widget is the whole canvas.
 *
 * Returns 0 when the editor does not own the world (the reference's answer
 * stands).
 */
int
App_MapEditorWorldLetterbox(
    struct App const* app,
    int box_w,
    int box_h,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    struct EditorUi const* ui;
    struct EditorUiRect cut;
    int box_x;
    int box_y;

    assert(app);
    assert(out_x);
    assert(out_y);
    assert(out_w);
    assert(out_h);
    ui = app_map_editor_world_owner(app);
    if( !ui )
        return 0;
    box_x = app->world_views.emit_desc.world_box_w > 0 ? app->world_views.emit_desc.world_box_x : 0;
    box_y = app->world_views.emit_desc.world_box_h > 0 ? app->world_views.emit_desc.world_box_y : 0;
    if( !app_map_editor_world_cut(app, ui, box_x, box_y, box_w, box_h, &cut) )
    {
        *out_x = box_w;
        *out_y = 0;
        *out_w = 1;
        *out_h = 1;
        return 1;
    }
    *out_x = cut.x - box_x;
    *out_y = cut.y - box_y;
    *out_w = cut.w;
    *out_h = cut.h;
    return 1;
}

/** What the letterbox above depends on, for the emit retain gate's camera
 *  signature (app_ui_host.c): a moved or resized World re-walks the emit. */
int
App_MapEditorWorldSignature(struct App const* app)
{
    struct EditorUi const* ui;
    struct EditorUiRect r;

    assert(app);
    ui = app_map_editor_world_owner(app);
    if( !ui )
        return 0;
    r = Editor_UiWorldRect(ui);
    return 1 + (int)(((uint32_t)r.x * 2654435761u) ^ ((uint32_t)r.y * 40503u) ^ ((uint32_t)r.w << 16)
                     ^ (uint32_t)r.h);
}

void
App_MapEditorWorldView(struct App* app)
{
    struct EditorUi const* ui;
    struct UITreeEmitDesc* desc;
    struct EditorUiRect cut;

    assert(app);
    ui = app_map_editor_world_owner(app);
    if( !ui || !app->world_views.emit_valid )
        return;
    desc = &app->world_views.emit_desc;
    if( !app_map_editor_world_cut(app, ui, desc->world_box_w > 0 ? desc->world_box_x : desc->x,
            desc->world_box_h > 0 ? desc->world_box_y : desc->y, desc->world_box_w > 0 ? desc->world_box_w : desc->w,
            desc->world_box_h > 0 ? desc->world_box_h : desc->h, &cut) )
    {
        app->world_views.emit_valid = 0;
        return;
    }
    /* The emit walk later this frame cuts the same rectangle (the letterbox
     * above); this desc is last frame's walk, so restate it now and the
     * picks, the overlays and the paint agree with what is drawn. */
    desc->x = cut.x;
    desc->y = cut.y;
    desc->w = cut.w;
    desc->h = cut.h;
}

/* Frames the layout must hold still before it is written: one drag is one
 * write, and a burst of View toggles is one too. */
#define APP_EDITOR_LAYOUT_SETTLE_FRAMES 6

/* The saved layout's state for this process (one editor window per process).
 * File-static, never freed: a load task in flight at shutdown still has
 * somewhere to land. */

/**
 * Once per frame: read the layout file at boot (holding the default layout
 * until it lands), then write it whenever the layout settles in a new shape
 * -- a drag or resize released, a View toggle, Reset layout, Snap to grid, a
 * surface resize -- and once after boot so the file states this surface.
 * Both trips go through the App's task queue and the platform IO queue
 * (task_editor_layout_io.h), so the desktop writes a file and the web an
 * IndexedDB record through the same code.
 */
static void
app_map_editor_layout_tick(struct App* app)
{
    struct EditorUi* ui = app->map_editor->editor_panel.ui;

    if( !app->map_editor->editor_panel.built || !ui || app_mapeditor_state(app)->files.layout.state == 3 )
        return;
    if( app_mapeditor_state(app)->files.layout.state == 0 )
    {
        app_mapeditor_state(app)->files.layout.path = EditorLayout_Path();
        if( !app_mapeditor_state(app)->files.layout.path || !app->frame_runner.queue )
        {
            app_mapeditor_state(app)->files.layout.state = 3;
            return;
        }
        Editor_UiLayoutHold(ui);
        App_TaskDetach(
            app, CreateTask_EditorLayoutLoad(&app_mapeditor_state(app)->files.layout.load, app_mapeditor_state(app)->files.layout.path));
        app_mapeditor_state(app)->files.layout.state = 1;
        return;
    }
    if( app_mapeditor_state(app)->files.layout.state == 1 )
    {
        if( !app_mapeditor_state(app)->files.layout.load.done )
            return;
        Editor_UiLayoutLoaded(ui, app_mapeditor_state(app)->files.layout.load.found ? &app_mapeditor_state(app)->files.layout.load.file : NULL);
        if( app_mapeditor_state(app)->files.layout.load.found )
            TORIRS_LOG("editor: layout from %s (saved at %dx%d, scale %d)\n", app_mapeditor_state(app)->files.layout.path,
                app_mapeditor_state(app)->files.layout.load.file.surface_w, app_mapeditor_state(app)->files.layout.load.file.surface_h,
                app_mapeditor_state(app)->files.layout.load.file.scale);
        app_mapeditor_state(app)->files.layout.state = 2;
        return;
    }
    if( Editor_UiLayoutBusy(ui) )
    {
        app_mapeditor_state(app)->files.layout.still_frames = 0;
        return;
    }
    {
        uint32_t const now = Editor_UiLayoutFingerprint(ui);
        if( now != app_mapeditor_state(app)->files.layout.last )
        {
            app_mapeditor_state(app)->files.layout.last = now;
            app_mapeditor_state(app)->files.layout.still_frames = 0;
            return;
        }
        if( ++app_mapeditor_state(app)->files.layout.still_frames < APP_EDITOR_LAYOUT_SETTLE_FRAMES )
            return;
        if( app_mapeditor_state(app)->files.layout.saved_valid && now == app_mapeditor_state(app)->files.layout.saved )
            return;
        {
            struct EditorLayoutFile file;
            Editor_UiLayoutCapture(ui, &file);
            App_TaskDetachSave(app, CreateTask_EditorLayoutSave(&file, app_mapeditor_state(app)->files.layout.path));
        }
        app_mapeditor_state(app)->files.layout.saved = now;
        app_mapeditor_state(app)->files.layout.saved_valid = 1;
    }
}

/**
 * At shutdown: write the layout one last time. The tick above waits for the
 * layout to hold still for APP_EDITOR_LAYOUT_SETTLE_FRAMES before it writes,
 * so a drag released just before quitting would otherwise be lost; and a save
 * the tick queued in the last frame may still sit in the task queue, which is
 * about to be freed, not stepped. So this does not trust the digest: it runs
 * a save by hand on its own IO batch, the way app_prefs_flush does. One small
 * file per quit is the cost. A drag still in progress is not written -- the
 * panel is not where the user left it yet.
 */
void
app_map_editor_layout_flush(struct App* app)
{
    struct EditorUi* ui;
    struct EditorLayoutFile file;
    struct ToriRS_IOBatch* io;
    struct ToriRS_Task* task;
    int guard = 0;

    assert(app);
    /* The hotkeys file rides the same shutdown (src/app.c calls this). */
    app_editor_hotkeys_flush(app);
    ui = app->map_editor->editor_panel.ui;
    if( app_mapeditor_state(app)->files.layout.state != 2 || !ui )
        return;
    if( Editor_UiLayoutBusy(ui) )
        return;
    Editor_UiLayoutCapture(ui, &file);
    io = ToriRS_IOBatch_New();
    task = CreateTask_EditorLayoutSave(&file, app_mapeditor_state(app)->files.layout.path);
    io->task = task;
    while( task_step(task, io) != TORIRS_STEP_DONE && guard++ < 8 )
        Platform_IO_Process(app->frame_runner.px, io);
    task_free(task);
    ToriRS_IOBatch_Free(io);
    app_mapeditor_state(app)->files.layout.saved = Editor_UiLayoutFingerprint(ui);
    app_mapeditor_state(app)->files.layout.saved_valid = 1;
}

/*
 * editor_prefs.ini (editor/editor_prefs.h): View > Chrome scale and View >
 * Text size, this device's and not the Client's. Read once at boot -- a
 * window popped out of this one reads the same file at ITS boot, which is how
 * it inherits the leader's values -- and written whenever the user changes
 * either (EditorUi::prefs_serial moved), at once: a change is one click, never
 * a stream, so there is nothing to settle. Same IO queue as the layout file.
 */

static void
app_map_editor_prefs_tick(struct App* app)
{
    struct EditorUi* ui = app->map_editor->editor_panel.ui;

    if( !app->map_editor->editor_panel.built || !ui || app_mapeditor_state(app)->files.prefs.state == 3 )
        return;
    if( app_mapeditor_state(app)->files.prefs.state == 0 )
    {
        app_mapeditor_state(app)->files.prefs.path = Editor_PrefsPath();
        if( !app_mapeditor_state(app)->files.prefs.path || !app->frame_runner.queue )
        {
            app_mapeditor_state(app)->files.prefs.state = 3;
            return;
        }
        App_TaskDetach(
            app, CreateTask_EditorPrefsLoad(&app_mapeditor_state(app)->files.prefs.load, app_mapeditor_state(app)->files.prefs.path));
        app_mapeditor_state(app)->files.prefs.state = 1;
        return;
    }
    if( app_mapeditor_state(app)->files.prefs.state == 1 )
    {
        if( !app_mapeditor_state(app)->files.prefs.load.done )
            return;
        /* A choice the user made while the read was in flight stands. */
        if( ui->prefs_serial == 0 )
            Editor_UiApplyPrefs(ui, &app_mapeditor_state(app)->files.prefs.load.prefs);
        if( app_mapeditor_state(app)->files.prefs.load.found )
        {
            char scale[16];
            if( ui->prefs.chrome_scale_q == EDITOR_PREFS_SCALE_AUTO )
                snprintf(scale, sizeof(scale), "Auto");
            else
                snprintf(scale, sizeof(scale), "%d %%", ui->prefs.chrome_scale_q * 100 / EDITOR_UI_SCALEQ_ONE);
            TORIRS_LOG("editor: view preferences from %s (chrome scale %s, text %s)%s\n", app_mapeditor_state(app)->files.prefs.path,
                scale, ui->prefs.text_large ? "Large" : "Normal",
                app_mapeditor_state(app)->files.prefs.load.skipped ? "; malformed lines skipped" : "");
        }
        app_mapeditor_state(app)->files.prefs.state = 2;
        app_mapeditor_state(app)->files.prefs.saved_serial = 0;
        return;
    }
    if( ui->prefs_serial == app_mapeditor_state(app)->files.prefs.saved_serial )
        return;
    App_TaskDetachSave(app, CreateTask_EditorPrefsSave(&ui->prefs, app_mapeditor_state(app)->files.prefs.path));
    app_mapeditor_state(app)->files.prefs.saved_serial = ui->prefs_serial;
}

void
app_map_editor_drain(struct App* app)
{
    int squares[EDITOR_REBUILD_QUEUE_MAX * 2];
    int count;

    assert(app);

    if( !app->map_editor )
        return;
    app_map_editor_layout_tick(app);
    app_map_editor_prefs_tick(app);
    /* EDIT: tile-local edits and one flush per frame. STATIC (the fallback,
     * and every game manifest): the queued squares rebuild through the load
     * path, as before. */
    if( app->world_builder && WorldBuilder_GetLayout(app->world_builder) == WORLD_BUILDER_LAYOUT_EDIT )
    {
        app_map_editor_flush(app);
        return;
    }
    if( app->map_editor->session->rebuild_count == 0 )
        return;
    if( WorldLoadState_Inflight(&app->world_load) )
        return; /* A load is already rewriting the scene; let it land first. */

    count = Editor_DrainRebuilds(app->map_editor->session, app->provider, squares, EDITOR_REBUILD_QUEUE_MAX);
    if( count <= 0 )
        return;

    /* The chunklist rebuild path -- the same one an offline world load uses,
     * given only the squares whose meshes the edit invalidated. */
    WorldLoadState_ForgetAttempt(&app->world_load);
    app_world_load_begin(app, squares, count);
    RedrawRequest_Raise(&app->redraw_request);
}
/*
 * The MAP EDITOR's client half -- placing and previewing map edits against the
 * live scene, and the ghost placements that show what an edit will look like
 * before it is committed.
 *
 * A unity fragment of app.c, not a module. It is textually part of app.c's
 * translation unit and included at exactly the point it was cut from, so every
 * helper here stays static and every App field it reads stays where it was.
 * The split is for the reader: this is a developer tool, it is off in every
 * player-facing build, and it should not be in the way of the code that runs
 * every frame.
 *
 * The document and the wire are elsewhere -- editor_doc.c owns the edit model
 * and editor_host_*.c the local and remote hosts. What stays here is the part
 * that needs a scene: which tile the pointer is on, what a ghost looks like
 * standing in it, and how to rebuild the preview when it moves.
 *
 * @see src/app.c, src/editor/editor.h
 */

/* ---- the world click ---------------------------------------------------- */

/** The world tile under the cursor, absolute: on the pinned plane when a
 *  level is pinned (Editor_PanelHoverTile). */
static int
app_map_editor_hover_world(
    struct App* app,
    int* out_x,
    int* out_z)
{
    int scene_x;
    int scene_z;

    if( !Editor_PanelHoverTile(&app->map_editor->editor_panel, app, &scene_x, &scene_z) )
        return 0;
    *out_x = app->world->_base_tile_x + scene_x;
    *out_z = app->world->_base_tile_z + scene_z;
    return 1;
}

/* ---- the active level: the pinned plane under the pointer, keys, camera --- */

/** How far (tiles, Chebyshev) from the pick's tile the pinned plane is
 *  searched. Level 3 sits 720 units over the ground; at the flattest free-
 *  camera pitch that is ~14 tiles of slant. */
#define APP_PIN_HOVER_REACH 16

/** (px, py) inside or on triangle a b c (either winding); 0 for a
 *  degenerate one, which would otherwise contain every point. */
static int
app_pin_in_tri(
    int px,
    int py,
    int ax,
    int ay,
    int bx,
    int by,
    int cx,
    int cy)
{
    long long const area = (long long)(bx - ax) * (cy - ay) - (long long)(by - ay) * (cx - ax);
    long long const d1 = (long long)(bx - ax) * (py - ay) - (long long)(by - ay) * (px - ax);
    long long const d2 = (long long)(cx - bx) * (py - by) - (long long)(cy - by) * (px - bx);
    long long const d3 = (long long)(ax - cx) * (py - cy) - (long long)(ay - cy) * (px - cx);

    if( area == 0 )
        return 0;
    if( area > 0 )
        return d1 >= 0 && d2 >= 0 && d3 >= 0;
    return d1 <= 0 && d2 <= 0 && d3 <= 0;
}

/** Does scene tile (tx, tz) of `level`'s height field cover screen point
 *  (mx, my)? Its four corners projected at that level's heights, as the
 *  terrain is drawn. */
static int
app_pin_tile_covers(
    struct App* app,
    int tx,
    int tz,
    int level,
    int mx,
    int my)
{
    static const int k_corner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    int sx[4];
    int sy[4];

    for( int k = 0; k < 4; k++ )
    {
        int const fx = (tx + k_corner[k][0]) << 7;
        int const fz = (tz + k_corner[k][1]) << 7;
        if( !app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &sx[k], &sy[k]) )
            return 0;
    }
    return app_pin_in_tri(mx, my, sx[0], sy[0], sx[1], sy[1], sx[2], sy[2])
           || app_pin_in_tri(mx, my, sx[0], sy[0], sx[2], sy[2], sx[3], sy[3]);
}

/**
 * A tile with no floor draws nothing, so the pick cannot name it: an Empty
 * square was a black view every tool ignored (and the first paint had nowhere
 * to land). When the pick found no surface under the pointer, the level 0
 * tile of an open square with no floor under it is the hover, from the height
 * field as app_pin_tile_covers projects it. Only a miss pays for this, and
 * only a floorless tile is projected.
 */
static void
app_map_editor_void_hover(struct App* app)
{
    struct Editor_Doc const* doc;
    int size;

    if( !app->map_editor || !app->world || !app->world_views.emit_valid || !app->world_views.frame->world_mouse_in_viewport
        || app->world_views.frame->world_hover_tile_x >= 0 )
        return;
    doc = &app->map_editor->session->doc;
    size = app->world->_scene_size;
    for( int i = 0; i < doc->square_count; i++ )
    {
        struct Editor_Square const* square = &doc->squares[i];
        int const base_x = square->map_x * EDITOR_SQUARE_X - app->world->_base_tile_x;
        int const base_z = square->map_z * EDITOR_SQUARE_Z - app->world->_base_tile_z;

        if( !square->loaded )
            continue;
        for( int z = 0; z < EDITOR_SQUARE_Z; z++ )
            for( int x = 0; x < EDITOR_SQUARE_X; x++ )
            {
                struct Editor_Tile const* tile = &square->tiles[Editor_TileIndex(x, z, 0)];
                int const tx = base_x + x;
                int const tz = base_z + z;

                if( tile->has_overlay || tile->underlay_id || tx < 1 || tz < 1 || tx >= size - 1 || tz >= size - 1 )
                    continue;
                if( !app_pin_tile_covers(
                        app, tx, tz, 0, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y) )
                    continue;
                app->world_views.frame->world_hover_tile_x = tx;
                app->world_views.frame->world_hover_tile_z = tz;
                app->world_views.frame->world_hover_tile_level = 0;
                return;
            }
    }
}

/**
 * With a level pinned, the tile of THAT plane under the pointer, into
 * panel->pin_hover_*. The pick reports the first surface drawn: the pinned
 * plane where it has floor, but over an empty upper floor (a flat roof to
 * be, a new storey) the ground beneath, which at a slant is tiles away from
 * where the pinned plane passes under the pointer. A pick on the pinned
 * level is taken as it is; otherwise the tiles around it are tested ring by
 * ring against the pinned level's height field (what an empty level
 * derives to: the plane below, raised). Once per frame, before anything
 * reads the hover.
 */
static void
app_map_editor_pin_hover(
    struct App* app,
    struct Editor_Panel* panel)
{
    int const level = panel->ui ? panel->ui->tools.edit_level : -1;
    int const cx = app->world_views.frame->world_hover_tile_x;
    int const cz = app->world_views.frame->world_hover_tile_z;
    int const mx = app->world_views.frame->world_mouse_x;
    int const my = app->world_views.frame->world_mouse_y;
    int size;

    panel->pin_hover_valid = 0;
    panel->pin_hover_level = level;
    if( level < 0 || !app->world || !app->world_views.emit_valid || cx < 0 || cz < 0 )
        return;
    if( app->world_views.frame->world_hover_tile_level == level )
    {
        panel->pin_hover_valid = 1;
        panel->pin_hover_x = cx;
        panel->pin_hover_z = cz;
        return;
    }
    size = app->world->_scene_size;
    for( int r = 0; r <= APP_PIN_HOVER_REACH; r++ )
        for( int dz = -r; dz <= r; dz++ )
            for( int dx = -r; dx <= r; dx++ )
            {
                int const tx = cx + dx;
                int const tz = cz + dz;
                if( (dx != -r && dx != r && dz != -r && dz != r) || tx < 1 || tz < 1 || tx >= size - 1
                    || tz >= size - 1 )
                    continue;
                if( !app_pin_tile_covers(app, tx, tz, level, mx, my) )
                    continue;
                panel->pin_hover_valid = 1;
                panel->pin_hover_x = tx;
                panel->pin_hover_z = tz;
                return;
            }
}


/*
 * The camera keeps the pinned plane where it was on screen: pinning level 2
 * from level 0 lifts the eye by the height between the two planes under it,
 * so the floor the tools now edit sits where the ground did and the tile
 * picked is the one under the pointer. Auto leaves the eye alone (and
 * remembers the plane it was framed for); a pinned level owns the height
 * until the next pin. The free camera's eye is absolute
 * (world_views.frame->world_camera_pos), so this is a shift of its y.
 */

static void
app_map_editor_level_camera(
    struct App* app,
    struct EditorUi* ui)
{
    int const level = ui->tools.edit_level;
    int extent;
    int ex;
    int ez;

    if( level < 0 || level == app_mapeditor_state(app)->env.level_camera_framed )
        return;
    if( app->world && app->world_views.frame )
    {
        extent = app->world->_scene_size * 128;
        ex = app->world_views.frame->world_camera_pos.x;
        ez = app->world_views.frame->world_camera_pos.z;
        ex = ex < 128 ? 128 : ex > extent - 129 ? extent - 129 : ex;
        ez = ez < 128 ? 128 : ez > extent - 129 ? extent - 129 : ez;
        app->world_views.frame->world_camera_pos.y +=
            app_world_height(app, ex, ez, level) - app_world_height(app, ex, ez, app_mapeditor_state(app)->env.level_camera_framed);
        RedrawRequest_Raise(&app->redraw_request);
    }
    app_mapeditor_state(app)->env.level_camera_framed = level;
}

/** How a Select click or marquee joins the selection: the modifiers held
 *  (Shift adds, Ctrl toggles, Alt subtracts; none replaces). */
static enum Editor_LocSelectMode
app_map_editor_select_mode(
    struct App* app,
    struct LibToriRS_Input* input)
{
    return Editor_LocSelectModeOf(
        app->map_editor->editor_panel.ui->shift_held,
        LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL),
        LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT));
}

/** A Place (a click, or a run's release) landed where the ghost stood.
 *  STATIC: the real add replaced the ghost's element, so the ghost is
 *  FORGOTTEN, not removed (removing would delete the placed loc). EDIT: the
 *  placed loc arrives through the flush as its own placement, so the ghost
 *  is removed and whatever it hid comes back. */
static void
app_map_editor_place_landed(struct App* app)
{
    if( app_map_editor_ghost_is_edit(app) )
        app_map_editor_ghost_remove(app);
    else
        app_map_editor_ghost_forget(app);
}

/** A second click on the same loc within this is the double-click. */
#define APP_EDITOR_DOUBLE_CLICK_MS 400

/** An open drag -- a brush stroke, a rectangle, a marquee, a Place run --
 *  runs to the button's release wherever the pointer wanders, and closes
 *  there. Returns 1 when the release ends a press that never became a drag
 *  (a Place press or a press on empty ground that stayed on its tile): the
 *  caller then handles it as the click it is. */
static int
app_map_editor_drag(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct EditorUi* ui = panel->ui;
    int const released =
        input->curr.mouse_button_up[TORIRSM_LEFT] || !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    int click = 0;
    int world_x;
    int world_z;

    if( panel->run.active )
    {
        int hx;
        int hz;
        /* Each new tile re-plans the run (the overlay draws the plan); a
         * frame on the same tile costs nothing. */
        /* Shift keeps the run to one axis; with the diagonal wall picked it
         * keeps it to a diagonal instead (a diagonal fence, corner to corner). */
        int const constrain = app_editor_hotkeys_active(app, EDITOR_HK_PLACE_CONSTRAIN)
                                  ? (ui->tools.place_shape == 9 ? 2 : 1)
                                  : 0;
        if( Editor_PanelHoverTile(panel, app, &hx, &hz) && Editor_PanelRunTo(panel, app, hx, hz, constrain) )
            RedrawRequest_Raise(&app->redraw_request);
        if( released )
        {
            if( Editor_PanelRunEnd(panel, app) < 0 )
                click = 1;
            else
                app_map_editor_place_landed(app);
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    if( panel->path.active )
    {
        int hx;
        int hz;
        if( Editor_PanelHoverTile(panel, app, &hx, &hz) && Editor_PanelPathTo(panel, app, hx, hz) )
            RedrawRequest_Raise(&app->redraw_request);
        if( released )
        {
            (void)Editor_PanelPathEnd(panel, app);
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    /* The Region brush's stroke, a freehand loop, a lasso corner's click:
     * the release lays it (or drops the corner). */
    if( panel->region.active && panel->region.held )
    {
        if( Editor_PanelRegionTrack(panel, app) )
            RedrawRequest_Raise(&app->redraw_request);
        if( released )
        {
            (void)Editor_PanelRegionRelease(panel, app);
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    if( panel->marquee_pending )
    {
        /* Off its first tile, the press on empty ground is a marquee: the
         * Rect tool's rectangle, dragged from there. */
        if( app_map_editor_hover_world(app, &world_x, &world_z)
            && (world_x != panel->marquee_x || world_z != panel->marquee_z) )
        {
            ui->tools.rect.valid = 1;
            ui->tools.rect.x0 = panel->marquee_x;
            ui->tools.rect.z0 = panel->marquee_z;
            ui->tools.rect.x1 = world_x;
            ui->tools.rect.z1 = world_z;
            ui->tools.rect.level = panel->marquee_level;
            panel->marquee_pending = 0;
            panel->marquee_active = 1;
            panel->rect_dragging = 1;
        }
        else if( released )
        {
            panel->marquee_pending = 0;
            click = 1;
        }
    }

    if( panel->stroke_active )
    {
        int hx = -1;
        int hz = -1;
        if( !Editor_PanelHoverTile(panel, app, &hx, &hz) )
            hx = -1;
        if( hx >= 0 && (hx != panel->stroke_last_x || hz != panel->stroke_last_z) )
        {
            Editor_PanelApplyToolAt(panel, app, hx, hz, Editor_PanelEditLevel(panel, app));
            panel->stroke_last_x = hx;
            panel->stroke_last_z = hz;
            RedrawRequest_Raise(&app->redraw_request);
        }
        if( released )
        {
            /* One drag, one undo step: the stroke opened on press. */
            ui->tools.stroke_open = 0;
            Editor_StrokeEnd(app->map_editor->session);
            panel->stroke_active = 0;
            /* A Height drag that moved nothing because the grid is where the
             * ground is: say how to move the grid, once for the drag. */
            if( app_mapeditor_state(app)->height.drag.armed && ui->tools.height_mode == EDITOR_HEIGHT_MODE_LOWER
                && app_mapeditor_state(app)->height.drag.ground >= 0
                && Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session)) == app_mapeditor_state(app)->height.drag.applied_before )
                Editor_UiStatus(ui, "Height: this ground is at 0, the lowest it goes; raise the land around it "
                                    "(a new square's Flat fill starts at h20 for this)");
            else if( app_mapeditor_state(app)->height.drag.armed && app_mapeditor_state(app)->height.drag.grid_at_ground
                && Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session)) == app_mapeditor_state(app)->height.drag.applied_before )
                Editor_UiStatus(ui, "Height: this ground is already at the grid; Ctrl+wheel moves the grid");
            /* A one-way mode with the grid on the far side moves nothing
             * either: say which way the grid is. */
            else if( app_mapeditor_state(app)->height.drag.armed && ui->tools.height_mode != EDITOR_HEIGHT_MODE_BOTH
                     && Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session))
                            == app_mapeditor_state(app)->height.drag.applied_before )
                Editor_UiStatus(ui, "Height: nothing moved; %s, and the grid (h%d) is %s this ground. Ctrl+click sets it here",
                    ui->tools.height_mode == EDITOR_HEIGHT_MODE_LOWER ? "lower only never lifts" : "raise only never sinks",
                    -ui->tools.height_target / EDITOR_HEIGHT_UNIT,
                    ui->tools.height_mode == EDITOR_HEIGHT_MODE_LOWER ? "above" : "below");
            app_mapeditor_state(app)->height.drag.armed = 0;
            /* A Scatter drag says what it put down (2026-11-11: it said
             * nothing, and a stroke that placed nothing looked the same as
             * one that filled the yard). */
            if( ui->tools.tool == EDITOR_TOOL_SCATTER )
            {
                int const placed = Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session))
                                   - app_mapeditor_state(app)->height.scatter_drag_before;
                if( placed > 0 )
                    Editor_UiStatus(ui, "Scatter: %d edit%s in one step (Ctrl+Z undoes it; Alt+drag erases)", placed,
                        placed == 1 ? "" : "s");
                /* Bare ground only refuses roads, floors, roofed tiles and
                 * taken ones: a cave whose template is roofed throughout took
                 * nothing, and "raise Density" sent the user the wrong way. */
                else if( ui->tools.scatter_bare && !panel->scatter_erase )
                    Editor_UiStatus(ui, "Scatter: nothing laid; Bare ground only skips roads, floors, roofed and "
                                        "taken tiles (untick it), else raise Density");
                else
                    Editor_UiStatus(ui, "Scatter: nothing laid; raise Density in the Terrain panel or drag wider");
            }
            /* The paint brushes say what a stroke did, as Scatter and Path
             * do: a soft underlay stroke at a low Mix is hard to see, and a
             * silent bar left the user to guess whether it took
             * (2026-11-11). */
            else if( ui->tools.tool == EDITOR_TOOL_PAINT_UNDERLAY || ui->tools.tool == EDITOR_TOOL_PAINT_OVERLAY
                     || ui->tools.tool == EDITOR_TOOL_PAINT_FLAGS )
            {
                int const edits = Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session))
                                  - app_mapeditor_state(app)->height.scatter_drag_before;
                char what[48];
                if( ui->tools.tool == EDITOR_TOOL_PAINT_UNDERLAY )
                    snprintf(what, sizeof(what), "underlay %d, mix %d%%", ui->tools.underlay_id, ui->tools.paint_mix);
                else if( ui->tools.tool == EDITOR_TOOL_PAINT_OVERLAY )
                    snprintf(what, sizeof(what), "overlay %d", ui->tools.overlay_id);
                else
                    snprintf(what, sizeof(what), "flags %d", ui->tools.flags_value);
                if( edits > 0 )
                    Editor_UiStatus(ui, "%s: %d edit%s, %s, in one step (Ctrl+Z undoes it)",
                        Editor_ToolName(ui->tools.tool), edits, edits == 1 ? "" : "s", what);
                else
                    Editor_UiStatus(ui, "%s: nothing changed; the ground already has %s", Editor_ToolName(ui->tools.tool),
                        what);
            }
        }
    }
    if( panel->rect_dragging )
    {
        if( app_map_editor_hover_world(app, &world_x, &world_z) )
        {
            ui->tools.rect.x1 = world_x;
            ui->tools.rect.z1 = world_z;
        }
        if( released )
        {
            struct Editor_TileRect r;
            panel->rect_dragging = 0;
            if( panel->marquee_active )
            {
                /* The marquee selects what it touches; the rectangle stays
                 * for copy, fill and clear. */
                panel->marquee_active = 0;
                (void)Editor_PanelMarqueeSelect(panel, app, app_map_editor_select_mode(app, input));
            }
            /* The Building tool: the rectangle is the house (or the wall
             * line), laid as one undo step. */
            else if( ui->tools.tool == EDITOR_TOOL_BUILDING )
                (void)edp_building_build(ui, &ui->tools.rect);
            /* Said in the status bar, with what it is for (2026-11-11: it
             * went to the console only, and the bar kept the last door's
             * sentence while the person looked for Save as stamp). */
            else if( Editor_TileRectNormalise(&ui->tools.rect, &r) )
                Editor_UiStatus(ui, "Rectangle %dx%d at %d,%d L%d: Ctrl+C copies it; the Rectangle panel saves it as a stamp",
                    r.x1 - r.x0 + 1, r.z1 - r.z0 + 1, r.x0, r.z0, r.level);
            else
                Editor_UiStatus(ui, "Rectangle refused: it is larger than 64x64 tiles");
        }
        RedrawRequest_Raise(&app->redraw_request);
    }
    return click && input->curr.mouse_button_up[TORIRSM_LEFT];
}

/* ---- gesture frames (workbench 6.1, design section 14) -------------------- */

int
App_EditorOwnsTouch(struct App const* app)
{
    assert(app);
    return app->map_editor && app->map_editor->editor_panel.visible;
}

/** The World's camera is the free one, which the editor's gestures move:
 *  offline, in a cutscene, or unlocked online -- app_camera.c's own test for
 *  the free camera's keys. Online and locked it is the follow camera, whose
 *  anchor is the player's. */
static int
app_map_editor_free_camera(struct App const* app)
{
    return !app->net || CamScript_IsScripted(&app->cam_script) || (app->world_views.frame && app->world_views.frame->camera_unlocked);
}

int
App_EditorOwnsGestureFrames(struct App const* app)
{
    assert(app);
    return App_EditorOwnsTouch(app) && app_map_editor_free_camera(app);
}

/** The ground's height under canvas (x, y) for the World's camera: the
 *  pinned level's (level 0 while Auto), sampled where the pointer's ray
 *  meets the ground under the eye -- one refinement, which on the editor's
 *  hills is within a few units of the true hit. */
static int
app_map_editor_gesture_ground(
    struct App* app,
    int x,
    int y)
{
    struct App_WorldView* view = app->world_views.frame;
    int const extent = app->world->_scene_size * 128;
    int const level = app->map_editor->editor_panel.ui &&
                              app->map_editor->editor_panel.ui->tools.edit_level >= 0
                          ? app->map_editor->editor_panel.ui->tools.edit_level
                          : 0;
    int ground;
    double hit_x;
    double hit_z;

    assert(extent > 0);
    ground = app_world_height(app, app_camera_clamp_axis(view->world_camera_pos.x, 0, extent - 1),
        app_camera_clamp_axis(view->world_camera_pos.z, 0, extent - 1), level);
    if( ToriRS_WorldUnprojectPlane(&view->world_camera, &view->world_camera_pos, app->world_views.emit_desc.x,
            app->world_views.emit_desc.y, app->world_views.emit_desc.w, app->world_views.emit_desc.h, x, y, ground, &hit_x, &hit_z) )
    {
        int const fx = app_camera_clamp_axis((int)hit_x, 0, extent - 1);
        int const fz = app_camera_clamp_axis((int)hit_z, 0, extent - 1);
        ground = app_world_height(app, fx, fz, level);
    }
    return ground;
}

/** The World's share of a frame the chrome did not take: the free camera,
 *  over the scene, with the editor's panels up. */
static void
app_map_editor_world_gesture(
    struct App* app,
    const struct LibToriRS_Gesture* frame)
{
    struct EditorWorldGestureView view;

    if( !app->map_editor->editor_panel.visible || !app->world || !app->world_views.emit_valid ||
        !app->world_views.frame )
        return;
    if( app->world->_scene_size <= 0 || WorldLoadState_Inflight(&app->world_load) )
        return;
    /* The orbit follow camera's anchor is the player's (online, locked, out
     * of a cutscene): the World's gestures move the free camera only. With
     * the follow camera up the touch layer is not making these frames
     * anyway (App_EditorOwnsGestureFrames): its wheel notches and arrow
     * keys turn and zoom that camera, as they do in the game. */
    if( !app_map_editor_free_camera(app) )
        return;
    if( app->world_views.frame->minimenu->visible )
        return;
    if( !app_world_mouse_gate(app, frame->x, frame->y) )
        return;
    view.viewport_x = app->world_views.emit_desc.x;
    view.viewport_y = app->world_views.emit_desc.y;
    view.viewport_w = app->world_views.emit_desc.w;
    view.viewport_h = app->world_views.emit_desc.h;
    if( view.viewport_w <= 0 || view.viewport_h <= 0 )
        return;
    view.ground_y = app_map_editor_gesture_ground(app, frame->x, frame->y);
    if( EditorWorldGesture_Apply(&app->world_views.frame->world_camera, &app->world_views.frame->world_camera_pos, &view, frame) )
        RedrawRequest_Raise(&app->redraw_request);
}

/*
 * A middle-drag that began on a chrome model view (the Preview's well, the
 * NPC editor's, any MODELVIEW): it orbits that view the way it orbits the
 * World, and holds the pointer until its release -- so sweeping off the well
 * mid-turn keeps turning it, and nothing behind it takes the drag.
 *
 * A mouse had no way to turn the Preview but a click and then WASD: the well
 * only orbited under a touch pan (ToriRSChrome_Gesture). The drag is handed
 * to the chrome as that same pan, anchored at the PRESS point, so the view is
 * found there every frame and the gearing, the scale and a modal over it are
 * the chrome's own answers.
 */

static void
app_map_editor_view_middle_drag(
    struct App* app,
    struct LibToriRS_Input* input,
    struct EditorUi* ui)
{
    int const x = input->curr.mouse_x;
    int const y = input->curr.mouse_y;
    struct ToriRSChromeGesture gesture;

    if( !app_mapeditor_state(app)->drag.view_mmb.active )
    {
        int hit;

        if( !input->curr.mouse_button_down[TORIRSM_MIDDLE] || !ToriRSChrome_HasVisiblePanel(ui->chrome) )
            return;
        hit = ToriRSChrome_HitTest(ui->chrome, x, y);
        /* A GRAPH well too: the chrome hands it the pan as a scroll
         * (GRAPH_SCROLL, the content following the pointer), so a
         * middle-drag pans the Minimap view, the square picker and the
         * dialogue graph the way it pans the World. */
        if( hit < 0
            || (ui->chrome->widgets[hit].kind != TORIRS_CHROME_W_MODELVIEW
                && ui->chrome->widgets[hit].kind != TORIRS_CHROME_W_GRAPH) )
            return;
        app_mapeditor_state(app)->drag.view_mmb.active = 1;
        app_mapeditor_state(app)->drag.view_mmb.press_x = x;
        app_mapeditor_state(app)->drag.view_mmb.press_y = y;
        app_mapeditor_state(app)->drag.view_mmb.last_x = x;
        app_mapeditor_state(app)->drag.view_mmb.last_y = y;
        ToriRS_InputClaimsTakeFrame(&app->input_claims);
        return;
    }
    if( !LibToriRS_Input_IsMouseHeld(input, TORIRSM_MIDDLE) || input->curr.mouse_button_up[TORIRSM_MIDDLE] )
    {
        app_mapeditor_state(app)->drag.view_mmb.active = 0;
        return;
    }
    ToriRS_InputClaimsTakeFrame(&app->input_claims);
    if( x == app_mapeditor_state(app)->drag.view_mmb.last_x && y == app_mapeditor_state(app)->drag.view_mmb.last_y )
        return;
    memset(&gesture, 0, sizeof(gesture));
    gesture.kind = TORIRS_CHROME_GESTURE_PAN;
    gesture.x = app_mapeditor_state(app)->drag.view_mmb.press_x;
    gesture.y = app_mapeditor_state(app)->drag.view_mmb.press_y;
    gesture.dx = x - app_mapeditor_state(app)->drag.view_mmb.last_x;
    gesture.dy = y - app_mapeditor_state(app)->drag.view_mmb.last_y;
    /* A GRAPH well pans under two fingers (one is its own drag): the
     * middle button is that pan. A MODELVIEW orbits under one. */
    {
        int const hit = ToriRSChrome_HitTest(ui->chrome, gesture.x, gesture.y);
        gesture.fingers = hit >= 0 && ui->chrome->widgets[hit].kind == TORIRS_CHROME_W_GRAPH ? 2 : 1;
    }
    gesture.scale_q16 = 65536;
    gesture.phase = TORIRS_CHROME_GESTURE_UPDATE;
    app_mapeditor_state(app)->drag.view_mmb.last_x = x;
    app_mapeditor_state(app)->drag.view_mmb.last_y = y;
    (void)ToriRSChrome_Gesture(ui->chrome, &gesture);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * A double middle-click on a chrome model view frames it again, as its
 * panel's Reset view does (the editor's pointer convention,
 * editor/editor_pointer.h). Beside the middle-drag rather than inside it: the
 * drag is the turn, this only watches the presses, and a press that turned
 * the model is never half of a double. The frame is claimed on the second
 * press, so nothing behind the well hears it either.
 */
static void
app_map_editor_view_middle_double(
    struct App* app,
    struct LibToriRS_Input* input,
    struct EditorUi* ui)
{
    struct EditorPointerDrag* click = &app_mapeditor_state(app)->drag.view_mmb_click;
    unsigned const now = (unsigned)ui->chrome->now_ms;
    int const x = input->curr.mouse_x;
    int const y = input->curr.mouse_y;
    int dx;
    int dy;

    if( input->curr.mouse_button_down[TORIRSM_MIDDLE] )
    {
        int const hit = ToriRSChrome_HasVisiblePanel(ui->chrome) ? ToriRSChrome_HitTest(ui->chrome, x, y) : -1;
        if( hit < 0 || ui->chrome->widgets[hit].kind != TORIRS_CHROME_W_MODELVIEW )
        {
            memset(click, 0, sizeof(*click));
            return;
        }
        if( EditorPointerDrag_Press(click, x, y, now) && ToriRSChrome_ViewReset(ui->chrome, x, y) )
        {
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }
    if( !click->active )
        return;
    (void)EditorPointerDrag_Move(click, x, y, &dx, &dy);
    if( input->curr.mouse_button_up[TORIRSM_MIDDLE] || !LibToriRS_Input_IsMouseHeld(input, TORIRSM_MIDDLE) )
        EditorPointerDrag_Release(click, now);
}

void
app_map_editor_gestures(
    struct App* app,
    struct LibToriRS_Input* input)
{
    const struct LibToriRS_Gesture* frames = NULL;
    struct EditorUi* ui;
    int count;

    assert(app);
    assert(input);
    if( !app->map_editor || !app->map_editor->editor_panel.ui )
        return;
    ui = app->map_editor->editor_panel.ui;
    /* The touch flag: the hint strip spells gestures while it is up. */
    Editor_UiSetTouchInput(ui, ToriRS_InputLastWasTouch(input));
    app_map_editor_view_middle_drag(app, input, ui);
    app_map_editor_view_middle_double(app, input, ui);
    count = ToriRS_InputGestures(input, &frames);
    if( count <= 0 )
        return;
    assert(frames);
    /* Chrome first, then the World: a pinch over the picker's well zooms
     * the picker and never the camera behind it. */
    for( int i = 0; i < count; i++ )
    {
        /* A trackpad scroll, a ctrl+wheel, a browser pinch: the same motion
         * ALSO reached this frame as the wheel / TORIRS_CMD_INPUT_SCROLL /
         * TORIRS_CMD_INPUT_PINCH, which the chrome (ToriRSChrome_WheelFrame,
         * in app_dev_panels_tick, before this) and the camera's wheel
         * already took. Taking the frame too would scroll a list twice and
         * pan the World while the wheel zooms it, so these stay the legacy
         * route's; the touchscreen's frames (and a touchpad's twist) are not
         * flagged and come here. */
        if( frames[i].flags & LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY )
            continue;
        if( Editor_UiGesture(ui, &frames[i]) )
        {
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
            continue;
        }
        app_map_editor_world_gesture(app, &frames[i]);
    }
}

/**
 * A press or click in the world applies the armed tool.
 *
 * Brushes paint from the PRESS and keep painting while the button is held, a
 * tile once per visit, the whole drag one undo step (the stroke opens on
 * press and closes on release). The rectangle tool drags its rectangle the
 * same way. The click tools (select, place, move, rotate, delete) act on the
 * RELEASE, as before -- except that a Place press with a loc pick opens a
 * RUN (a wall run, or the pose along the tiles crossed; previewed while
 * held, placed on release as one undo step), and a Select press on empty
 * ground becomes the MARQUEE once the pointer leaves its tile (workbench 6.3,
 * design #placing). A press that stays on its tile is still the click.
 *
 * Gated on the frame claim (`input_claims`) so a click that landed on a panel does not
 * also edit the tile behind it, and on the minimenu owning the gesture: both
 * `minimenu.visible` and `interact.swallow_left_click` -- the menu selects on
 * mousedown and hides itself, so the release a frame later must still be
 * recognised as the menu's (see the old note on "Select Object" latching
 * terrain).
 *
 * The tile is the one under the cursor this frame; the level is the one the
 * Level row pins (Editor_PanelEditLevel), not the hover's -- for EVERY tool,
 * select included -- and with a level pinned the tile is that plane's under
 * the pointer (app_map_editor_pin_hover), not the first surface the pick met.
 */
void
app_map_editor_world_click(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct Editor_Panel* panel;
    struct EditorUi* ui;
    enum Editor_Tool tool;
    int level;
    int hx;
    int hz;

    assert(app);
    assert(input);

    panel = &app->map_editor->editor_panel;
    if( !app->map_editor || !panel->ui )
        return;
    ui = panel->ui;
    /* The wheel's stroke closes at rest, at Ctrl's release, under another
     * tool or with the editor hidden; a press closes it below. */
    if( app_mapeditor_state(app)->height.wheel.open
        && (ui->chrome->now_ms - app_mapeditor_state(app)->height.wheel.last_ms > APP_EDITOR_HEIGHT_WHEEL_REST_MS
            || !LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL) || ui->tools.tool != EDITOR_TOOL_HEIGHT
            || !panel->visible || input->curr.mouse_button_down[TORIRSM_LEFT]) )
    {
        app_mapeditor_state(app)->height.wheel.open = 0;
        if( ui->tools.stroke_open )
        {
            ui->tools.stroke_open = 0;
            Editor_StrokeEnd(app->map_editor->session);
        }
    }
    /* ui->shift_held is set by the hotkey dispatcher (app_editor_hotkeys.c),
     * the one reader of the editor's keys. */
    /* First: every reader below (and the previews after) takes the pinned
     * plane's tile from here. */
    app_map_editor_level_camera(app, ui);
    app_map_editor_void_hover(app);
    app_map_editor_pin_hover(app, panel);

    /* A gizmo drag holds the pointer until its release (workbench 6.3). */
    if( app_mapeditor_state(app)->drag.gizmo.active )
    {
        if( !panel->visible )
        {
            app_mapeditor_state(app)->drag.gizmo.active = 0;
            MapEditorPieceGhost_Clear(&app->map_editor->map_ghost.pieces);
            return;
        }
        app_map_editor_gizmo_drag(app, input);
        return;
    }

    /* A Ctrl+press on a loc, a spawn or the player holds the pointer: off
     * its tile it moves the thing; let go on it, it is the click it was. */
    if( app_mapeditor_state(app)->drag.move.pending || app_mapeditor_state(app)->drag.move.active )
    {
        if( !app_map_editor_move_drag(app, input) )
            return;
    }

    if( panel->stroke_active || panel->rect_dragging || panel->run.active || panel->marquee_pending
        || panel->path.active || (panel->region.active && panel->region.held) )
    {
        /* The editor closing mid-drag still closes the stroke: an open
         * stroke would fold every later edit into one undo step. A run or a
         * marquee placed nothing yet: it is dropped. */
        if( !panel->visible )
        {
            if( panel->stroke_active )
            {
                ui->tools.stroke_open = 0;
                Editor_StrokeEnd(app->map_editor->session);
            }
            panel->stroke_active = 0;
            panel->rect_dragging = 0;
            panel->marquee_pending = 0;
            panel->marquee_active = 0;
            panel->path.active = 0;
            (void)Editor_PanelRegionCancel(panel, NULL);
            edp_run_cancel(&panel->run);
            return;
        }
        /* A press that never left its tile is the click it was: on. */
        if( !app_map_editor_drag(app, input) )
            return;
    }
    if( !panel->visible )
        return;
    if( app->world_views.frame->minimenu->visible || app->interact.swallow_left_click )
        return;
    if( ToriRS_InputClaimsFrameTaken(&app->input_claims) )
        return;
    /* The gizmo is hit-tested before the world click: a press on one of
     * its handles is the gizmo's, never also a tile latch or a marquee. */
    if( input->curr.mouse_button_down[TORIRSM_LEFT] && !ToriRS_InputClaimsChromePointer(&app->input_claims)
        && app_map_editor_gizmo_press(app, input) )
        return;

    tool = ui->tools.tool;
    /* The Region tools follow the point under the pointer every frame: the
     * brush's disc, the lasso's rubber band and Tidy's run are previewed
     * before any press. */
    if( (tool == EDITOR_TOOL_REGION || tool == EDITOR_TOOL_LASSO || tool == EDITOR_TOOL_TIDY
            || panel->region.active)
        && Editor_PanelRegionTrack(panel, app) )
        RedrawRequest_Raise(&app->redraw_request);
    if( !Editor_PanelHoverTile(panel, app, &hx, &hz) )
        return;
    level = Editor_PanelEditLevel(panel, app);

    /* The Height brush's wheel: Ctrl (Command on a Mac) + wheel moves the
     * grid a step a notch and the ground under the brush follows it, a run
     * of notches one stroke; with Shift as well only the grid moves (set it
     * up before touching the ground). Either way the camera never sees the
     * wheel: it is taken out of the frame's input, the trackpad's precise
     * scroll included. */
    if( tool == EDITOR_TOOL_HEIGHT && LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL) && !ToriRS_InputClaimsChromePointer(&app->input_claims)
        && (input->curr.mouse_wheel_y != 0 || input->curr.scroll_dx != 0.0f || input->curr.scroll_dy != 0.0f) )
    {
        int const notches = input->curr.mouse_wheel_y;
        int const ground = !LibToriRS_Input_IsKeyHeld(input, TORIRSK_SHIFT);

        input->curr.mouse_wheel_y = 0;
        input->curr.scroll_dx = 0.0f;
        input->curr.scroll_dy = 0.0f;
        if( notches == 0 )
            return;
        if( ground && !app_mapeditor_state(app)->height.wheel.open && !ui->tools.stroke_open )
        {
            Editor_StrokeBegin(app->map_editor->session);
            Editor_HistoryName(app->map_editor->session, "Height");
            ui->tools.stroke_open = 1;
            app_mapeditor_state(app)->height.wheel.open = 1;
        }
        if( app_mapeditor_state(app)->height.wheel.open )
            app_mapeditor_state(app)->height.wheel.last_ms = ui->chrome->now_ms;
        (void)Editor_PanelHeightWheel(panel, app, hx, hz, level, notches, ground);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* The palette's eyedropper takes the click whatever the tool: the press
     * opens no stroke, marquee or run, the release picks. */
    if( Editor_Palette_DropperArmed(ui) )
    {
        int world_x;
        int world_z;
        if( input->curr.mouse_button_up[TORIRSM_LEFT] && app_map_editor_hover_world(app, &world_x, &world_z) )
        {
            (void)Editor_Palette_DropperAt(ui, world_x, world_z, level);
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }

    /* The NPC editor's Add / Move waypoint tools take the World's left
     * button whatever map tool is armed, as the eyedropper does: a press on
     * a waypoint carries it, the release drops it or lays a new one
     * (builder_panels.h Builder_RoutePointer). Told every frame the pointer
     * is over a tile, so the next-waypoint ghost follows it. */
    if( Builder_RouteArmed(ui) )
    {
        int world_x;
        int world_z;
        if( !ToriRS_InputClaimsChromePointer(&app->input_claims) && app_map_editor_hover_world(app, &world_x, &world_z)
            && Builder_RoutePointer(ui, world_x, world_z, level, input->curr.mouse_button_down[TORIRSM_LEFT],
                   LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT), input->curr.mouse_button_up[TORIRSM_LEFT]) )
            RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* The press opens a drag for the brushes and the rectangle. */
    if( input->curr.mouse_button_down[TORIRSM_LEFT] )
    {
        /* Ctrl/Cmd+click under Path: the path's height off the ground there,
         * as the Height brush's Ctrl/Cmd+click sets its grid. */
        if( tool == EDITOR_TOOL_PAINT_PATH && LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL) )
        {
            (void)Editor_PanelPathHeightPick(panel, app, hx, hz, level);
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        /* The Path tool: the drag is the path, laid on release. */
        if( tool == EDITOR_TOOL_PAINT_PATH )
        {
            if( Editor_PanelPathBegin(panel, app, hx, hz, level) )
                RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        /* The Region brush and the Lasso: the drag (or the lasso's clicks)
         * is the region, laid on release; Alt at the press takes the overlay
         * off. Tidy acts on the release, below. */
        if( tool == EDITOR_TOOL_REGION || tool == EDITOR_TOOL_LASSO )
        {
            if( Editor_PanelRegionPress(panel, app, LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT),
                    LibToriRS_Input_IsKeyHeld(input, TORIRSK_SHIFT)) )
                RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        /* Ctrl/Cmd+click under Height: the grid to the ground there, no
         * edit (Alt+click is the Unity scheme's orbit). */
        if( tool == EDITOR_TOOL_HEIGHT && LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL) )
        {
            (void)Editor_PanelHeightPick(panel, app, hx, hz, level);
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        if( Editor_ToolIsBrush(tool) )
        {
            Editor_StrokeBegin(app->map_editor->session);
            /* The History panel's row says which brush made the stroke. */
            Editor_HistoryName(app->map_editor->session, Editor_ToolName(tool));
            ui->tools.stroke_open = 1;
            ui->tools.flatten_valid = 0;
            /* Scatter with Alt held erases; every Roughen and Scatter stroke
             * draws from a fresh seed, so a second drag over the same ground
             * is not the first one again. */
            panel->scatter_erase = tool == EDITOR_TOOL_SCATTER && LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT);
            if( tool == EDITOR_TOOL_NOISE || (tool == EDITOR_TOOL_PAINT_UNDERLAY && ui->tools.paint_mix < 100) )
                ui->tools.noise_seed = ui->tools.noise_seed * 1664525u + 1013904223u;
            if( tool == EDITOR_TOOL_SCATTER && !panel->scatter_erase )
                ui->tools.scatter_seed = ui->tools.scatter_seed * 1664525u + 1013904223u;
            panel->stroke_active = 1;
            panel->stroke_last_x = hx;
            panel->stroke_last_z = hz;
            app_mapeditor_state(app)->height.scatter_drag_before = Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session));
            app_mapeditor_state(app)->height.drag.armed = tool == EDITOR_TOOL_HEIGHT;
            if( app_mapeditor_state(app)->height.drag.armed )
            {
                int const ground = app_world_height(app, hx * 128 + 64, hz * 128 + 64, level);
                app_mapeditor_state(app)->height.drag.applied_before = Editor_HistoryAppliedCommands(Editor_GetHistory(app->map_editor->session));
                app_mapeditor_state(app)->height.drag.ground = ground;
            }
            Editor_PanelApplyToolAt(panel, app, hx, hz, level);
            /* After the press, which sets the grid when none was set (one
             * Step off this ground): judged before it, "no grid yet" read as
             * "grid at the ground" and the release blamed the grid for a
             * drag the press had armed correctly. */
            if( app_mapeditor_state(app)->height.drag.armed )
                app_mapeditor_state(app)->height.drag.grid_at_ground =
                    ui->tools.height_valid && ui->tools.height_target == app_mapeditor_state(app)->height.drag.ground;
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        /* The Building tool's Shell and Wall line drag the same rectangle
         * (the overlay draws it); its release builds on it. */
        if( tool == EDITOR_TOOL_RECT_SELECT || (tool == EDITOR_TOOL_BUILDING && edp_building_drags(ui)) )
        {
            int world_x;
            int world_z;
            if( app_map_editor_hover_world(app, &world_x, &world_z) )
            {
                ui->tools.rect.valid = 1;
                ui->tools.rect.x0 = ui->tools.rect.x1 = world_x;
                ui->tools.rect.z0 = ui->tools.rect.z1 = world_z;
                ui->tools.rect.level = level;
                panel->rect_dragging = 1;
            }
            return;
        }
        /* The held click accelerators act on the release, on one tile; so
         * does a click whose press and release land in one frame. */
        if( !input->curr.mouse_button_up[TORIRSM_LEFT] && !app_editor_hotkeys_active(app, EDITOR_HK_HOLD_PLACE)
            && !app_editor_hotkeys_active(app, EDITOR_HK_HOLD_DELETE)
            && !app_editor_hotkeys_active(app, EDITOR_HK_HOLD_CLEAR) )
        {
            /* Place with a loc pick: the press opens a run (design #placing,
             * "Drag along tiles"); a release on the same tile is the click. */
            if( tool == EDITOR_TOOL_LOC_PLACE && ui->tools.pick_kind == 0
                && Editor_PanelRunBegin(panel, app, hx, hz, level) )
                return;
            /* Ctrl (Command on a Mac) + press on a loc, a previewed spawn
             * or the play account's preview: a drag off the tile moves it. */
            if( tool == EDITOR_TOOL_SELECT && LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL)
                && app_map_editor_move_press(app, ui, hx, hz, level) )
                return;
            /* Select on empty ground: a marquee once the pointer moves off
             * the tile. Over a loc the press stays a click. */
            if( tool == EDITOR_TOOL_SELECT )
            {
                struct Editor_LocRef under;
                int world_x;
                int world_z;
                if( !Editor_PanelPointedLoc(panel, app, hx, hz, level, &under)
                    && app_map_editor_hover_world(app, &world_x, &world_z) )
                {
                    panel->marquee_pending = 1;
                    panel->marquee_x = world_x;
                    panel->marquee_z = world_z;
                    panel->marquee_level = level < 0 ? 0 : level > 3 ? 3 : level;
                    return;
                }
            }
        }
    }
    if( !input->curr.mouse_button_up[TORIRSM_LEFT] )
        return;

    /*
     * Click accelerators: hold a key to act on a layer without changing the
     * tool first -- the hotkey table's held actions (L places the catalog's
     * loc, K deletes the loc under the cursor, C clears every loc on the
     * tile; rebindable, docs/MAPED_HOTKEYS.md). They reach the same functions
     * the tools do. The dispatcher's gates apply: `L` typed into a search box
     * is never active.
     */
    if( app_editor_hotkeys_active(app, EDITOR_HK_HOLD_PLACE) )
    {
        Editor_PanelPlaceLocAt(panel, app, hx, hz, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    if( app_editor_hotkeys_active(app, EDITOR_HK_HOLD_DELETE) )
    {
        Editor_PanelDeleteLocAt(panel, app, hx, hz, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    if( app_editor_hotkeys_active(app, EDITOR_HK_HOLD_CLEAR) )
    {
        Editor_PanelClearLocsAt(panel, app, hx, hz, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    if( tool == EDITOR_TOOL_SELECT )
    {
        /* A previewed spawn under the pointer is what the click means; an
         * armed spawn move wants the tile instead. */
        if( !Editor_Spawns_MoveArmed(ui)
            && app_map_editor_spawn_preview_click(app, ui, hx, hz, level, app_map_editor_select_mode(app, input)) )
        {
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }

        /* A plain click latches the TILE and selects the loc the pointer is
         * on (2026-11-11: a click on a chair selected the floor under it, and
         * the chair needed Shift; the minimenu's "Select wall" rows still pick
         * exactly where a wall, a decor and a ground loc share a tile). Ground
         * decor is the floor itself -- grass, a rug -- and stays the tile's.
         * With a modifier the loc under the pointer joins the
         * selection: Shift adds, Ctrl toggles, Alt takes it out. A second
         * click on the same loc soon after is the double-click: select same,
         * every loc of its id on the edit level. A double-click on no loc
         * recentres the camera on the tile, at the distance it has (every
         * editor's "focus"). */
        enum Editor_LocSelectMode const mode = app_map_editor_select_mode(app, input);
        struct Editor_LocRef under;
        int const pointed = Editor_PanelPointedLoc(panel, app, hx, hz, level, &under);
        int64_t const now = ui->chrome->now_ms;

        if( pointed && panel->click_valid && now - panel->click_ms <= APP_EDITOR_DOUBLE_CLICK_MS
            && under.map_x == panel->click_ref.map_x && under.map_z == panel->click_ref.map_z
            && under.x == panel->click_ref.x && under.z == panel->click_ref.z
            && under.level == panel->click_ref.level && under.shape == panel->click_ref.shape )
        {
            panel->click_valid = 0;
            (void)Editor_PanelSelectSameAt(panel, app, hx, hz, level, mode);
            RedrawRequest_Raise(&app->redraw_request);
            return;
        }
        panel->click_valid = pointed;
        panel->click_ms = now;
        if( pointed )
            panel->click_ref = under;
        if( mode == EDITOR_LOC_SELECT_REPLACE )
        {
            Editor_PanelSelectTerrain(panel, app, hx, hz, level);
            if( pointed && under.shape != 22 )
                (void)Editor_PanelSelectPointed(panel, app, hx, hz, level, mode);
        }
        else if( !Editor_PanelSelectPointed(panel, app, hx, hz, level, mode) )
            Editor_UiStatus(ui, "Select refused: no loc under the pointer to add, toggle or take out");
        if( mode == EDITOR_LOC_SELECT_REPLACE && !pointed && LibToriRS_Input_IsDoubleClick(input, TORIRSM_LEFT)
            && app->world
            && app_map_editor_camera_to_tile(app, app->world->_base_tile_x + hx, app->world->_base_tile_z + hz,
                level, 0) )
            Editor_UiLog(ui, "editor: camera on %d,%d L%d (double-click)", app->world->_base_tile_x + hx,
                app->world->_base_tile_z + hz, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    if( Editor_ToolIsBrush(tool) || tool == EDITOR_TOOL_RECT_SELECT )
        return;
    if( tool == EDITOR_TOOL_REGION || tool == EDITOR_TOOL_LASSO )
        return;

    /* Building: in its Door and Window modes the click swaps the wall piece
     * under the pointer (its drag modes ended in app_map_editor_drag). */
    if( tool == EDITOR_TOOL_BUILDING )
    {
        struct Editor_LocRef under;
        int world_x;
        int world_z;
        if( !edp_building_drags(ui) && app_map_editor_hover_world(app, &world_x, &world_z) )
            (void)edp_building_click(ui, world_x, world_z, level,
                Editor_PanelPointedLoc(panel, app, hx, hz, level, &under) ? &under : NULL);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* Tidy: the click refits the run of overlay under it, one undo step. */
    if( tool == EDITOR_TOOL_TIDY )
    {
        (void)Editor_PanelTidyAt(panel, app, hx, hz, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* Place player: the session's play account onto the tile, through the
     * Accounts panel's server request (::tele online, the save offline; the
     * answer lands in the console). Nothing of the document changes. */
    if( tool == EDITOR_TOOL_PLACE_PLAYER )
    {
        int world_x;
        int world_z;
        if( app_map_editor_hover_world(app, &world_x, &world_z) )
            (void)Editor_Accounts_PlacePlayer(ui, world_x, world_z, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    /* Place with an npc / obj pick commits what the spawn ghost showed: a row
     * in the square's edited .spawn. The ghost comes down first -- it is a
     * scene entity of its own, not the spawn. */
    if( tool == EDITOR_TOOL_LOC_PLACE && (ui->tools.pick_kind == 1 || ui->tools.pick_kind == 2)
        && ui->tools.pick_id >= 0 )
    {
        int world_x;
        int world_z;
        app_map_editor_spawn_ghost_remove(app);
        if( app_map_editor_hover_world(app, &world_x, &world_z) )
            (void)Editor_Locs_PlaceSpawn(ui, world_x, world_z, level);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }

    Editor_PanelApplyToolAt(panel, app, hx, hz, level);

    /* A Place or Move landed where the ghost stood. */
    if( tool == EDITOR_TOOL_LOC_PLACE || tool == EDITOR_TOOL_LOC_MOVE )
        app_map_editor_place_landed(app);
    RedrawRequest_Raise(&app->redraw_request);
}

/* ---- the hover ghost ---------------------------------------------------- */

/*
 * Under the EDIT layout the ghost is a placement of its own, by handle: the
 * occupant of its slot is hidden by removing ITS placement (and put back as
 * a fresh one, whose handle the shadow then adopts), and the ghost is
 * removed by its handle. A runtime App_WorldLocChange would evict the
 * occupant behind EDIT's back and leave its records naming an element that
 * is gone (edit-world's phase-2 note).
 */

static int
app_map_editor_ghost_is_edit(struct App const* app)
{
    return app->world_builder
           && WorldBuilder_GetLayout(app->world_builder) == WORLD_BUILDER_LAYOUT_EDIT;
}

/** A shadow loc that named `old_handle` now names `new_handle`. Returns 0
 *  when no shadow loc named it. */
static int
app_edit_shadow_rebind(
    int old_handle,
    int new_handle)
{
    assert(old_handle != WORLD_BUILDER_HANDLE_NONE);
    for( int i = 0; i < EDITOR_DOC_MAX_SQUARES; i++ )
    {
        struct AppMapEditShadow* sh = &g_app_edit_mirror.squares[i];
        if( !sh->used )
            continue;
        for( int k = 0; k < sh->loc_count; k++ )
            if( sh->handles[k] == old_handle )
            {
                sh->handles[k] = new_handle;
                return 1;
            }
    }
    return 0;
}

/** Forget the ghost WITHOUT removing it (STATIC commit). */
static void
app_map_editor_ghost_forget(struct App* app)
{
    assert(app);
    MapEditorGhost_Commit(&app->map_editor->map_ghost);
}

/** Remove the ghost, put back whatever it displaced, forget. */
static void
app_map_editor_ghost_remove(struct App* app)
{
    struct MapEditorGhostSpec removed;
    struct MapEditorGhostSpec restore;
    bool has_restore = false;

    assert(app);
    if( !MapEditorGhost_Remove(&app->map_editor->map_ghost, &removed, &has_restore, &restore) )
        return;
    if( app_map_editor_ghost_is_edit(app) )
    {
        struct WorldBuilder* wb = app->world_builder;
        struct World_LocPlacement live;
        int const same_bake =
            WorldEdit_Ready(wb) && WorldEdit_BakeSerial(wb) == app_mapeditor_state(app)->edit.ghost.bake_serial;

        if( !same_bake )
        {
            app_mapeditor_state(app)->edit.ghost.ghost_handle = WORLD_BUILDER_HANDLE_NONE;
            app_mapeditor_state(app)->edit.ghost.occupant_handle = WORLD_BUILDER_HANDLE_NONE;
            app_mapeditor_state(app)->edit.ghost.occupant_next = WORLD_BUILDER_HANDLE_NONE;
            return;
        }
        if( app_mapeditor_state(app)->edit.ghost.ghost_handle != WORLD_BUILDER_HANDLE_NONE
            && WorldEdit_PlacementGet(wb, app_mapeditor_state(app)->edit.ghost.ghost_handle, &live) )
            WorldBuilder_LocRemove(wb, app_mapeditor_state(app)->edit.ghost.ghost_handle);
        if( has_restore )
        {
            struct World_LocPlacement place = { restore.scene_x, restore.scene_z, restore.level,
                                                restore.loc_id, restore.shape, restore.angle };
            struct World_LocPlacement next_live;
            int next = app_mapeditor_state(app)->edit.ghost.occupant_next;
            int handle;
            int adopted;
            if( next != WORLD_BUILDER_HANDLE_NONE && !WorldEdit_PlacementGet(wb, next, &next_live) )
                next = WORLD_BUILDER_HANDLE_NONE;
            handle = WorldEdit_LocPlaceBefore(wb, &place, next);
            adopted = app_edit_shadow_rebind(app_mapeditor_state(app)->edit.ghost.occupant_handle, handle);
            /* An occupant in a square the document has open is one of its
             * locs, bound to this bake when the ghost went up: a put-back
             * no shadow adopts is a placement nothing will take down again
             * -- the loc a Delete reports deleted and leaves standing. */
            assert(adopted
                   || !app_edit_shadow_find(
                       (app->world->_base_tile_x + restore.scene_x) / EDITOR_SQUARE_X,
                       (app->world->_base_tile_z + restore.scene_z) / EDITOR_SQUARE_Z));
            (void)adopted;
        }
        app_mapeditor_state(app)->edit.ghost.ghost_handle = WORLD_BUILDER_HANDLE_NONE;
        app_mapeditor_state(app)->edit.ghost.occupant_handle = WORLD_BUILDER_HANDLE_NONE;
        app_mapeditor_state(app)->edit.ghost.occupant_next = WORLD_BUILDER_HANDLE_NONE;
        (void)WorldBuilder_Flush(wb);
        RedrawRequest_Raise(&app->redraw_request);
        return;
    }
    App_WorldLocChange(
        app, removed.scene_x, removed.scene_z, removed.level, -1, removed.shape, removed.angle);
    /* Scene-only, like the ghost itself -- the document never knew about
     * either. */
    if( has_restore )
        App_WorldLocChange(
            app, restore.scene_x, restore.scene_z, restore.level, restore.loc_id, restore.shape,
            restore.angle);
    RedrawRequest_Raise(&app->redraw_request);
}

/** Put the ghost up under EDIT: hide the occupant by handle, place the ghost
 *  as its own placement. 0 when EDIT cannot place it this frame. */
static int
app_map_editor_ghost_place_edit(
    struct App* app,
    const struct MapEditorGhostSpec* wanted)
{
    struct WorldBuilder* wb = app->world_builder;
    struct AppEditCtx ctx = { app->map_editor->session, app->provider, wb, app->world, app->scene };
    struct MapEditorGhostSpec displaced;
    struct World_LocPlacement place;
    int has_displaced = 0;
    int occupant;

    if( !WorldEdit_Ready(wb) || !app_edit_loc_ready(&ctx, wanted->loc_id) )
    {
        /* Not resident yet: ask for it, show the ghost once it lands. */
        if( app->provider && !CacheProvider_LocationHas(app->provider, wanted->loc_id) )
        {
            struct ToriRS_Task* task = CreateTask_LocLoad(app->provider, wanted->loc_id);
            if( task )
                App_TaskDetach(app, task);
        }
        return 0;
    }
    /*
     * The shadow names this bake's placements BEFORE the occupant comes down.
     * It learns them lazily, at the first sync after a bake -- and a bake is
     * what the first Place of a loc whose model was not resident asks for.
     * With the pointer still on the tile, the ghost went up over the new loc
     * before any sync had bound the new bake: the put-back's rebind then
     * searched the OLD bake's handles and found nothing, and the late bind
     * read the taken-down placement as NONE. The loc stood in the world under
     * no shadow handle; a Delete took it out of the document, said "Deleted",
     * and left it standing and unselectable (2026-11-11).
     */
    app_edit_bind_handles(&ctx);
    app_mapeditor_state(app)->edit.ghost.occupant_next = WORLD_BUILDER_HANDLE_NONE;
    occupant = WorldEdit_FindPlacement(wb, wanted->scene_x, wanted->scene_z, wanted->level, wanted->shape);
    if( occupant != WORLD_BUILDER_HANDLE_NONE )
    {
        struct World_LocPlacement held;
        if( WorldEdit_PlacementGet(wb, occupant, &held) )
        {
            displaced = *wanted;
            displaced.loc_id = held.loc_id;
            displaced.shape = held.shape;
            displaced.angle = held.angle;
            has_displaced = 1;
            app_mapeditor_state(app)->edit.ghost.occupant_next = WorldEdit_PlacementNext(wb, occupant);
            WorldBuilder_LocRemove(wb, occupant);
        }
    }
    place.scene_x = wanted->scene_x;
    place.scene_z = wanted->scene_z;
    place.level = wanted->level;
    place.loc_id = wanted->loc_id;
    place.shape = wanted->shape;
    place.angle = wanted->angle;
    app_mapeditor_state(app)->edit.ghost.ghost_handle = WorldBuilder_LocPlace(wb, &place);
    app_mapeditor_state(app)->edit.ghost.occupant_handle = has_displaced ? occupant : WORLD_BUILDER_HANDLE_NONE;
    app_mapeditor_state(app)->edit.ghost.bake_serial = WorldEdit_BakeSerial(wb);
    (void)WorldBuilder_Flush(wb);
    MapEditorGhost_Place(&app->map_editor->map_ghost, wanted, has_displaced ? &displaced : NULL);
    return 1;
}

/* ---- the pointer, and the spawn ghost ------------------------------------ */

/*
 * TORIRS_EDITOR_HOVER=<x>,<z>[,<tool>[,npc|obj|loc,<id>]] -- a headless
 * photograph has no pointer, so this parks the editor's hover on ABSOLUTE
 * tile (x, z) for every frame, and once, at the first frame with panels,
 * arms the named tool (Editor_ToolName, case-insensitive, spaces as '_':
 * height, paint_underlay, place, move) and the catalog pick. Only the
 * previews (the brush footprint, the loc / spawn ghosts, the move
 * footprints) and the Inspector's hovered tile read it; clicks still need a
 * real pointer. Read once per process.
 */

static void
app_map_editor_hover_env_resolve(struct App const* app)
{
    const char* value;

    if( app_mapeditor_state(app)->env.hover.resolved )
        return;
    app_mapeditor_state(app)->env.hover.resolved = 1;
    app_mapeditor_state(app)->env.hover.pick_id = -1;
    value = getenv("TORIRS_EDITOR_HOVER");
    if( !value || !value[0] )
        return;
    if( sscanf(value, "%d,%d,%31[^,],%7[^,],%d", &app_mapeditor_state(app)->env.hover.abs_x, &app_mapeditor_state(app)->env.hover.abs_z,
            app_mapeditor_state(app)->env.hover.tool, app_mapeditor_state(app)->env.hover.pick_kind, &app_mapeditor_state(app)->env.hover.pick_id)
        >= 2 )
        app_mapeditor_state(app)->env.hover.on = 1;
}

/** TORIRS_EDITOR_HOVER's parked tile, ABSOLUTE: 1 when one is parked. */
int
app_map_editor_hover_env_tile(
    struct App const* app,
    int* out_world_x,
    int* out_world_z)
{
    assert(app);
    assert(out_world_x);
    assert(out_world_z);
    app_map_editor_hover_env_resolve(app);
    if( !app_mapeditor_state(app)->env.hover.on )
        return 0;
    *out_world_x = app_mapeditor_state(app)->env.hover.abs_x;
    *out_world_z = app_mapeditor_state(app)->env.hover.abs_z;
    return 1;
}

/** Arm TORIRS_EDITOR_HOVER's tool and pick, once. */
static void
app_map_editor_hover_env_arm(
    struct App const* app,
    struct EditorUi* ui)
{
    if( !app_mapeditor_state(app)->env.hover.on || app_mapeditor_state(app)->env.hover.armed )
        return;
    app_mapeditor_state(app)->env.hover.armed = 1;
    if( app_mapeditor_state(app)->env.hover.tool[0] )
    {
        for( int t = 0; t < EDITOR_TOOL_COUNT; t++ )
        {
            const char* name = Editor_ToolName((enum Editor_Tool)t);
            int i = 0;
            for( ; name[i] && app_mapeditor_state(app)->env.hover.tool[i]; i++ )
            {
                char a = name[i] == ' ' ? '_' : (char)(name[i] | 0x20);
                char b = app_mapeditor_state(app)->env.hover.tool[i] == '_' ? '_' : (char)(app_mapeditor_state(app)->env.hover.tool[i] | 0x20);
                if( a != b )
                    break;
            }
            if( !name[i] && !app_mapeditor_state(app)->env.hover.tool[i] )
            {
                Editor_UiSetTool(ui, (enum Editor_Tool)t);
                break;
            }
        }
    }
    if( app_mapeditor_state(app)->env.hover.pick_id >= 0 )
    {
        ui->tools.pick_kind = strcmp(app_mapeditor_state(app)->env.hover.pick_kind, "npc") == 0   ? 1
                              : strcmp(app_mapeditor_state(app)->env.hover.pick_kind, "obj") == 0 ? 2
                                                                                      : 0;
        ui->tools.pick_id = app_mapeditor_state(app)->env.hover.pick_id;
    }
}

/*
 * TORIRS_EDITOR_LEVEL=<level>[,<x>,<z>[,<yaw>,<pitch>,<zoom>]] -- a headless
 * photograph of a pinned level: once, at the first frame with panels, pins
 * <level> (-1 = Auto) as the Level row would; with a tile, also puts the free
 * camera on ABSOLUTE tile (x, z) of that level (defaults yaw 0, pitch 400,
 * zoom 1800 fine units) once the scene holds it. Read once per process.
 */

static void
app_map_editor_level_env(
    struct App* app,
    struct EditorUi* ui)
{
    if( !app_mapeditor_state(app)->env.level.resolved )
    {
        const char* value = getenv("TORIRS_EDITOR_LEVEL");
        int x = 0;
        int z = 0;
        int yaw = 0;
        int pitch = 400;
        int zoom = 1800;
        int n;

        app_mapeditor_state(app)->env.level.resolved = 1;
        if( value && value[0] )
        {
            n = sscanf(value, "%d,%d,%d,%d,%d,%d", &app_mapeditor_state(app)->env.level.level, &x, &z, &yaw, &pitch, &zoom);
            app_mapeditor_state(app)->env.level.on = n >= 1 && app_mapeditor_state(app)->env.level.level >= EDP_LEVEL_AUTO
                                        && app_mapeditor_state(app)->env.level.level < EDITOR_SQUARE_LEVELS;
            app_mapeditor_state(app)->env.level.has_camera = n >= 3;
            app_mapeditor_state(app)->env.level.camera.x = x * 128 + 64;
            app_mapeditor_state(app)->env.level.camera.z = z * 128 + 64;
            app_mapeditor_state(app)->env.level.camera.level = app_mapeditor_state(app)->env.level.level < 0 ? 0 : app_mapeditor_state(app)->env.level.level;
            app_mapeditor_state(app)->env.level.camera.yaw = yaw & 0x7ff;
            app_mapeditor_state(app)->env.level.camera.pitch = pitch;
            app_mapeditor_state(app)->env.level.camera.zoom = zoom;
        }
    }
    if( !app_mapeditor_state(app)->env.level.on )
        return;
    if( !app_mapeditor_state(app)->env.level.level_done )
    {
        app_mapeditor_state(app)->env.level.level_done = 1;
        edp_level_set(ui, app_mapeditor_state(app)->env.level.level);
        TORIRS_REPORT("editor: TORIRS_EDITOR_LEVEL pins level %d\n", app_mapeditor_state(app)->env.level.level);
    }
    if( app_mapeditor_state(app)->env.level.has_camera && !app_mapeditor_state(app)->env.level.camera_done && app->world && app->world_views.frame )
    {
        struct EditorViewCamera pose = app_mapeditor_state(app)->env.level.camera;
        int const base_x = app->world->_base_tile_x * 128;
        int const base_z = app->world->_base_tile_z * 128;
        int const sx = pose.x - base_x;
        int const sz = pose.z - base_z;
        int const extent = app->world->_scene_size * 128;

        if( sx < 128 || sz < 128 || sx >= extent - 128 || sz >= extent - 128 )
            return;
        pose.pitch = app_world_clamp_pitch(app, pose.pitch);
        EditorView_PoseEye(
            &pose, base_x, base_z, app_world_height(app, sx, sz, pose.level), &app->world_views.frame->world_camera_pos);
        app->world_views.frame->world_camera.pitch = pose.pitch;
        app->world_views.frame->world_camera.yaw = pose.yaw;
        app->world_views.frame->camera_unlocked = 1;
        /* Framed for that level: the level camera has nothing to add. */
        app_mapeditor_state(app)->env.level_camera_framed = pose.level;
        app_mapeditor_state(app)->env.level.camera_done = 1;
        RedrawRequest_Raise(&app->redraw_request);
        TORIRS_REPORT("editor: TORIRS_EDITOR_LEVEL camera at %d,%d level %d\n", pose.x / 128, pose.z / 128,
            pose.level);
    }
}

/*
 * TORIRS_EDITOR_VIEW=<layers>[,<level mode>[,<roof mode>[,<active level>]]]
 * -- a photograph of the view state where no agent API reaches (the web
 * build): once, as soon as the session has its view link, sets the layer
 * bits (EDITOR_VIEW_STATE_LAYER_*, a number in any C base: 0x39f is the
 * world, collision on and the three walk layers; | 0x10000 is x-ray) and the modes by their
 * agent names (all, active_only, ...; shown, hidden_above, as_in_game).
 * The window then leaves the session's group, so a state the editor server
 * still holds from another window does not replace it. Read once per
 * process.
 */
static void
app_map_editor_view_env(struct App* app)
{
    static int resolved;
    struct EditorViewStateLink* link;
    struct EditorViewState next;
    char const* value;
    char level_mode[24] = "";
    char roof_mode[24] = "";
    unsigned layers = 0u;
    int active = -1;
    int n;

    if( resolved )
        return;
    link = App_MapEditorViewLink(app);
    if( !link || !link->initialised )
        return;
    resolved = 1;
    value = getenv("TORIRS_EDITOR_VIEW");
    if( !value || !value[0] )
        return;
    n = sscanf(value, "%i,%23[^,],%23[^,],%d", (int*)&layers, level_mode, roof_mode, &active);
    if( n < 1 || (layers & ~(unsigned)EDITOR_VIEW_STATE_LAYER_KNOWN) != 0u )
    {
        TORIRS_REPORT("editor: TORIRS_EDITOR_VIEW=%s: not <layers>[,<level mode>[,<roof mode>[,<level>]]]\n", value);
        return;
    }
    next = link->state;
    next.layers = layers;
    if( n >= 2 && EditorViewState_LevelModeByName(level_mode) >= 0 )
        next.level_mode = EditorViewState_LevelModeByName(level_mode);
    if( n >= 3 && EditorViewState_RoofModeByName(roof_mode) >= 0 )
        next.roof_mode = EditorViewState_RoofModeByName(roof_mode);
    if( n >= 4 && active >= 0 && active <= 3 )
        next.active_level = active;
    EditorViewStateLink_SetGrouped(link, 0);
    (void)EditorViewStateLink_Set(link, &next);
    RedrawRequest_Raise(&app->redraw_request);
    TORIRS_REPORT("editor: TORIRS_EDITOR_VIEW layers 0x%x, levels %s, roofs %s, level %d (out of the group)\n",
        next.layers, EditorViewState_LevelModeName(next.level_mode), EditorViewState_RoofModeName(next.roof_mode),
        next.active_level);
}

/** This frame's pointer for the previews: the hover tile (or the env's), the
 *  level the next edit writes. Not valid over a panel or the minimenu. */
static void
app_map_editor_hover_update(
    struct App* app,
    struct Editor_Panel* panel)
{
    struct MapEditorHover* hover = &app->map_editor->map_ghost.hover;

    app_map_editor_hover_env_resolve(app);
    memset(hover, 0, sizeof(*hover));
    if( !app->world || !panel->visible )
        return;
    if( app_mapeditor_state(app)->env.hover.on )
    {
        hover->scene_x = app_mapeditor_state(app)->env.hover.abs_x - app->world->_base_tile_x;
        hover->scene_z = app_mapeditor_state(app)->env.hover.abs_z - app->world->_base_tile_z;
        hover->valid = hover->scene_x >= 0 && hover->scene_z >= 0 && hover->scene_x < app->world->_scene_size
                       && hover->scene_z < app->world->_scene_size;
        if( app_mapeditor_state(app)->env.hover.logged != hover->valid + 1 )
        {
            /* Once per change: a shot whose preview is missing says why. */
            app_mapeditor_state(app)->env.hover.logged = hover->valid + 1;
            TORIRS_REPORT("editor: TORIRS_EDITOR_HOVER parks at %d,%d (scene %d,%d of %d): %s\n",
                app_mapeditor_state(app)->env.hover.abs_x, app_mapeditor_state(app)->env.hover.abs_z, hover->scene_x, hover->scene_z,
                app->world->_scene_size, hover->valid ? "in the scene" : "outside the scene");
        }
    }
    else
    {
        hover->valid = Editor_PanelHoverTile(panel, app, &hover->scene_x, &hover->scene_z)
                       && !app->world_views.frame->minimenu->visible && !ToriRS_InputClaimsFrameTaken(&app->input_claims);
    }
    hover->level = Editor_PanelEditLevel(panel, app);
}

/** Take the spawn ghost down: despawn exactly the entity it became. */
static void
app_map_editor_spawn_ghost_remove(struct App* app)
{
    struct MapEditorSpawnSpec spec;
    int entity;

    if( !MapEditorSpawnGhost_Remove(
            &app->map_editor->map_ghost.spawn,
            app->world ? app->world->load_seq : 0,
            &spec,
            &entity) )
        return;
    if( entity < 0 || !app->world )
        return;
    if( spec.kind == MAP_EDITOR_SPAWN_NPC )
        World_NpcDespawn(app->world, entity);
    else
        App_WorldObjStackDel(app, spec.scene_x, spec.scene_z, spec.level, spec.id);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * Ask once per id for what a spawn ghost needs resident: the npc's config and
 * body (through the multinpc loader the spawn task uses), the obj's config
 * and ground model. A request outlives the frame that made it, so the out
 * slot it writes is file-static.
 */

/** Place the pending spawn ghost if its assets are resident; 1 when landed. */
static int
app_map_editor_spawn_ghost_land(struct App* app)
{
    struct MapEditorSpawnGhost* ghost = &app->map_editor->map_ghost.spawn;
    struct MapEditorSpawnSpec const* spec = &ghost->spec;

    if( !app->world || !app->provider )
        return 0;
    if( spec->kind == MAP_EDITOR_SPAWN_NPC )
    {
        struct ToriRS_Npctype* npctype;
        struct WorldEntity_NPC* npc;
        int idx;

        if( app_mapeditor_state(app)->spawns.ghost_loads.npc_requested != spec->id )
        {
            struct ToriRS_Task* task;
            app_mapeditor_state(app)->spawns.ghost_loads.npc_requested = spec->id;
            app_mapeditor_state(app)->spawns.ghost_loads.npc_resolved = -1;
            task = CreateTask_NpcMultiLoad(app, spec->id, &app_mapeditor_state(app)->spawns.ghost_loads.npc_resolved);
            if( task )
                App_TaskDetach(app, task);
        }
        npctype = CacheProvider_NpctypeGet(app->provider, spec->id);
        if( !npctype || !app_world_npc_models_resident(app, npctype) )
            return 0;
        idx = app_world_spawn_npc_announced(app, spec->id, -1, spec->scene_x, spec->scene_z, spec->level);
        npc = idx >= 0 ? World_EntityPoolGet(&app->world->entities.npc, idx) : NULL;
        if( !npc )
            return 0;
        /* Translucent through the npc fade the frame loop already applies
         * (rev-241 transparency): it survives the idle animation re-posing
         * the body every frame, which a one-off write would not. */
        WorldEntityTransparency_Set(&npc->transparency, app->world->cycle, app->world->cycle,
            app->world->cycle, 150, 150, 1);
        MapEditorSpawnGhost_Land(ghost, idx, app->world->load_seq, npc->size);
        ghost->faded = true;
        RedrawRequest_Raise(&app->redraw_request);
        return 1;
    }
    {
        struct ToriRS_Objtype* obj;
        int idx;

        if( app_mapeditor_state(app)->spawns.ghost_loads.obj_requested != spec->id )
        {
            struct ToriRS_Task* task = CreateTask_ObjLoad(app->provider, spec->id);
            app_mapeditor_state(app)->spawns.ghost_loads.obj_requested = spec->id;
            if( task )
                App_TaskDetach(app, task);
        }
        obj = CacheProvider_ObjtypeGet(app->provider, spec->id);
        if( !obj )
            return 0;
        if( obj->inventory_model_id > 0 && !CacheProvider_ModelHas(app->provider, obj->inventory_model_id) )
        {
            if( app_mapeditor_state(app)->spawns.ghost_loads.model_requested != obj->inventory_model_id )
            {
                struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, obj->inventory_model_id);
                app_mapeditor_state(app)->spawns.ghost_loads.model_requested = obj->inventory_model_id;
                if( task )
                    App_TaskDetach(app, task);
            }
            return 0;
        }
        idx = App_WorldObjStackAdd(app, spec->scene_x, spec->scene_z, spec->level, spec->id, 1);
        if( idx < 0 )
            return 0;
        MapEditorSpawnGhost_Land(ghost, idx, app->world->load_seq, 1);
        RedrawRequest_Raise(&app->redraw_request);
        return 1;
    }
}

/** An obj stack's fade: written once onto the element's own model (ForWrite:
 *  the obj's models are shared). 1 when written. */
static int
app_map_editor_obj_stack_fade(
    struct App* app,
    int entity)
{
    struct WorldEntity_ObjStack* stack = World_EntityPoolGet(&app->world->entities.obj_stack, entity);
    struct ToriDraw_Model* model = stack ? ToriDraw_SceneElementModelForWrite(app->scene, stack->element_id) : NULL;

    if( !model || model->face_count <= 0 )
        return 0;
    if( !model->face_alphas )
    {
        /* lib:toridraw: the model's array; ToriDraw_ModelFree frees it. */
        model->face_alphas = TORIDRAW_MALLOC((size_t)model->face_count);
        assert(model->face_alphas);
    }
    memset(model->face_alphas, 150, (size_t)model->face_count);
    RedrawRequest_Raise(&app->redraw_request);
    return 1;
}

static void
app_map_editor_spawn_ghost_fade(struct App* app)
{
    struct MapEditorSpawnGhost* ghost = &app->map_editor->map_ghost.spawn;

    if( !ghost->active || ghost->entity < 0 || ghost->faded || !app->world || !app->scene )
        return;
    if( app_map_editor_obj_stack_fade(app, ghost->entity) )
        ghost->faded = true;
}

/**
 * The Place tool with an NPC or OBJ catalog pick: a translucent npc (its
 * idle pose, its size) or ground item on the hovered tile, scene only -- the
 * document hears nothing until the click places the row.
 */
static void
app_map_editor_spawn_ghost_update(
    struct App* app,
    struct EditorUi* ui)
{
    struct MapEditorHover const* hover = &app->map_editor->map_ghost.hover;
    struct MapEditorSpawnSpec want;
    /* A Ctrl+drag of a spawn (below, "Ctrl+drag"): its own body at the tile
     * under the pointer, as Place previews a pick -- not on its own tile,
     * where a translucent double of itself reads as flicker. */
    int const moving = app_mapeditor_state(app)->drag.move.active && app_mapeditor_state(app)->drag.move.kind == APP_MOVE_SPAWN && app_mapeditor_state(app)->drag.move.spawn_id >= 0
                       && !(hover->scene_x == app_mapeditor_state(app)->drag.move.start_x && hover->scene_z == app_mapeditor_state(app)->drag.move.start_z);
    int const wanted = hover->valid
                       && (moving
                           || (ui->tools.tool == EDITOR_TOOL_LOC_PLACE
                               && (ui->tools.pick_kind == 1 || ui->tools.pick_kind == 2) && ui->tools.pick_id >= 0));

    memset(&want, 0, sizeof(want));
    if( wanted && moving )
    {
        want.kind = app_mapeditor_state(app)->drag.move.spawn_kind;
        want.id = app_mapeditor_state(app)->drag.move.spawn_id;
        want.scene_x = hover->scene_x;
        want.scene_z = hover->scene_z;
        want.level = app_mapeditor_state(app)->drag.move.level;
    }
    else if( wanted )
    {
        want.kind = ui->tools.pick_kind == 1 ? MAP_EDITOR_SPAWN_NPC : MAP_EDITOR_SPAWN_OBJ;
        want.id = ui->tools.pick_id;
        want.scene_x = hover->scene_x;
        want.scene_z = hover->scene_z;
        want.level = hover->level;
    }
    /* A rebuild that did not start here (app_map_editor_world_load_begin
     * took down its own): forget it, place it again. */
    if( app->map_editor->map_ghost.spawn.active && app->map_editor->map_ghost.spawn.entity >= 0
        && (!app->world || app->map_editor->map_ghost.spawn.load_seq != app->world->load_seq) )
        app_map_editor_spawn_ghost_remove(app);
    if( !wanted || !MapEditorSpawnGhost_Matches(&app->map_editor->map_ghost.spawn, &want) )
        app_map_editor_spawn_ghost_remove(app);
    if( wanted && !app->map_editor->map_ghost.spawn.active )
        MapEditorSpawnGhost_Place(&app->map_editor->map_ghost.spawn, &want);
    if( MapEditorSpawnGhost_Pending(&app->map_editor->map_ghost.spawn) )
        (void)app_map_editor_spawn_ghost_land(app);
    app_map_editor_spawn_ghost_fade(app);
}

static int
app_player_preview_take_element(
    struct App* app,
    struct EditorUi* ui,
    int element_id);

static int
app_player_preview_take_tile(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level);

static void
app_player_preview_deselect(struct App const* app);

/* ---- the spawn preview -----------------------------------------------------
 *
 * The open squares' spawns as scene entities, while the Spawns panel's Show
 * spawns is on (map_editor_ghost.h has the table's rules). Ids come from the
 * server's catalog and bodies from the cache, so an item lands when its
 * assets do; a frame spends a bounded amount of either, and a quiet frame
 * spends nothing but the walk of the rows' serial.
 */

/** Catalog lookups one frame may make (each is a request to the server). */
#define APP_SPAWN_PREVIEW_LOOKUPS_PER_FRAME 4
/** Items a frame may land, and may look at to find them. */
#define APP_SPAWN_PREVIEW_LANDS_PER_FRAME 8
#define APP_SPAWN_PREVIEW_VISITS_PER_FRAME 128
/** Waiting on Task_NpcMultiLoad: its answer is an npc id, or -1 for a hidden
 *  variant, so "not yet" needs a value of its own. */
#define APP_SPAWN_PREVIEW_LOADING (-2)



struct MapEditorSpawnPreview*
app_map_editor_spawn_preview(struct App const* app)
{
    return &app_mapeditor_state(app)->spawns.preview.preview;
}

/** The session's request for this id, made if it is the first; NULL when the
 *  table is full (the item waits, which the panel's count shows). */
static struct AppSpawnPreviewLoad*
app_spawn_preview_load(
    struct App* app,
    int is_obj,
    int id)
{
    struct AppSpawnPreviewLoad* load;
    struct ToriRS_Task* task;

    for( int i = 0; i < app_mapeditor_state(app)->spawns.preview.load_count; i++ )
    {
        load = &app_mapeditor_state(app)->spawns.preview.loads[i];
        if( load->id == id && load->is_obj == is_obj )
            return load;
    }
    if( app_mapeditor_state(app)->spawns.preview.load_count == MAP_EDITOR_SPAWN_PREVIEW_MAX )
        return NULL;
    load = &app_mapeditor_state(app)->spawns.preview.loads[app_mapeditor_state(app)->spawns.preview.load_count++];
    load->id = id;
    load->is_obj = is_obj;
    load->npc_resolved = APP_SPAWN_PREVIEW_LOADING;
    load->model_requested = -1;
    /* The map editor's loads (this preview, the ghost, the npc preview, the
     * player kit) are an editor-only path with its own preview table: not
     * the assets table's, which the game's packets and scripts use. */
    task = is_obj ? CreateTask_ObjLoad(app->provider, id) : CreateTask_NpcMultiLoad(app, id, &load->npc_resolved);
    /* NULL is an answer, not a failure: the type is resident already (an obj
     * the editor registered from its own block, a Copy to new; the other
     * ObjLoad callers above read it the same way), so there is nothing to
     * wait for. */
    if( task )
        App_TaskDetach(app, task);
    return load;
}

/** Land one pending npc if its assets are in; 1 when it did. */
static int
app_spawn_preview_land_npc(
    struct App* app,
    struct MapEditorSpawnPreviewItem* item,
    int scene_x,
    int scene_z)
{
    struct AppSpawnPreviewLoad* load = app_spawn_preview_load(app, 0, item->id);
    struct WorldEntity_NPC* npc;
    int body;
    int idx;

    if( !load || load->npc_resolved == APP_SPAWN_PREVIEW_LOADING )
        return 0;
    /* A multinpc shows the form the editor's zeroed varps select; one whose
     * form at zero is hidden still takes its shell, for the marker and pick. */
    body = load->npc_resolved >= 0 ? load->npc_resolved : item->id;
    {
        struct ToriRS_Npctype const* npctype = CacheProvider_NpctypeGet(app->provider, body);
        if( !npctype )
            return 0;
        /* The spawn path gives an npc whose models are not in an EMPTY body
         * and leaves the real one to the game's NpcBodyLand, which never
         * comes for a preview: the preview stood as an invisible entity under
         * its marker. Ask for the models once and land when they are in. */
        if( !app_world_npc_models_resident(app, npctype) )
        {
            if( load->model_requested != body )
            {
                load->model_requested = body;
                for( int i = 0; i < npctype->models_count; i++ )
                    if( npctype->models[i] >= 0 && !CacheProvider_ModelHas(app->provider, npctype->models[i]) )
                    {
                        struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, npctype->models[i]);
                        if( task )
                            App_TaskDetach(app, task);
                    }
            }
            return 0;
        }
    }
    idx = app_world_spawn_npc_announced(app, body, body == item->id ? -1 : item->id, scene_x, scene_z, item->want.row.level);
    npc = idx >= 0 ? World_EntityPoolGet(&app->world->entities.npc, idx) : NULL;
    if( !npc )
        return 0;
    npc->editor_preview = true;
    /* Held on the ready pose's first frame: the cycle steps nothing further. */
    npc->animation.secondary.anim_id = (int32_t)npc->idle_animations.readyanim;
    npc->animation.secondary.frame = 0;
    npc->animation.secondary.cycle = 0;
    npc->animation.held = true;
    /* Set here, not through World: the pose's frames are asked for here. */
    app_request_entity_seq(app, npc->idle_animations.readyanim);
    if( item->want.suppressed )
        WorldEntityTransparency_Set(
            &npc->transparency, app->world->cycle, app->world->cycle, app->world->cycle, 150, 150, 1);
    item->entity = idx;
    item->element_id = npc->element_id;
    item->size = npc->size > 0 ? npc->size : 1;
    return 1;
}

/** Land one pending ground item if its assets are in; 1 when it did. */
static int
app_spawn_preview_land_obj(
    struct App* app,
    struct MapEditorSpawnPreviewItem* item,
    int scene_x,
    int scene_z)
{
    struct AppSpawnPreviewLoad* load = app_spawn_preview_load(app, 1, item->id);
    struct ToriRS_Objtype* obj = load ? CacheProvider_ObjtypeGet(app->provider, item->id) : NULL;
    struct WorldEntity_ObjStack* stack;
    int idx;

    if( !obj )
        return 0;
    if( obj->inventory_model_id > 0 && !CacheProvider_ModelHas(app->provider, obj->inventory_model_id) )
    {
        if( load->model_requested != obj->inventory_model_id )
        {
            struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, obj->inventory_model_id);
            assert(task);
            load->model_requested = obj->inventory_model_id;
            App_TaskDetach(app, task);
        }
        return 0;
    }
    idx = App_WorldObjStackAdd(app, scene_x, scene_z, item->want.row.level, item->id, 1);
    stack = idx >= 0 ? World_EntityPoolGet(&app->world->entities.obj_stack, idx) : NULL;
    if( !stack )
        return 0;
    stack->editor_preview = true;
    item->entity = idx;
    item->element_id = stack->element_id;
    return 1;
}

/** Take down what the table no longer wants. */
static void
app_spawn_preview_despawn(
    struct App* app,
    struct MapEditorSpawnPreviewItem const* item)
{
    if( item->want.row.is_obj )
        App_WorldObjStackDel(app, item->want.row.abs_x - app->world->_base_tile_x,
            item->want.row.abs_z - app->world->_base_tile_z, item->want.row.level, item->id);
    else
        World_NpcDespawn(app->world, item->entity);
    RedrawRequest_Raise(&app->redraw_request);
}

static void
app_map_editor_spawn_preview_update(
    struct App* app,
    struct EditorUi* ui)
{
    struct MapEditorSpawnPreview* preview = &app_mapeditor_state(app)->spawns.preview.preview;
    struct MapEditorSpawnPreviewRow const* rows;
    int count = 0;
    uint32_t serial = 0;
    int lookups = APP_SPAWN_PREVIEW_LOOKUPS_PER_FRAME;
    int lands = APP_SPAWN_PREVIEW_LANDS_PER_FRAME;
    int landed = 0;
    int waiting = 0;
    int missing = 0;

    if( !app->world || !app->provider || !app->scene )
        return;
    rows = Editor_Spawns_PreviewRows(ui, &count, &serial);
    if( preview->load_seq != app->world->load_seq )
    {
        /* Empty after a load that started here; a server rebuild comes
         * straight here, with what stood already shifted to its base. */
        int const removed = MapEditorSpawnPreview_TakeDown(preview, app_mapeditor_state(app)->spawns.preview.removed);
        for( int i = 0; i < removed; i++ )
            app_spawn_preview_despawn(app, &app_mapeditor_state(app)->spawns.preview.removed[i]);
        preview->load_seq = app->world->load_seq;
    }
    if( serial != preview->rows_serial )
    {
        int const removed = MapEditorSpawnPreview_Reconcile(preview, rows, count, app_mapeditor_state(app)->spawns.preview.removed);
        for( int i = 0; i < removed; i++ )
            app_spawn_preview_despawn(app, &app_mapeditor_state(app)->spawns.preview.removed[i]);
        preview->rows_serial = serial;
    }

    /* Bounded, from where the last frame stopped, so a spawn whose assets
     * never come cannot starve the rest. */
    for( int visit = 0; visit < APP_SPAWN_PREVIEW_VISITS_PER_FRAME && visit < preview->count && lands > 0; visit++ )
    {
        struct MapEditorSpawnPreviewItem* item;
        int scene_x;
        int scene_z;

        if( preview->cursor >= preview->count )
            preview->cursor = 0;
        item = &preview->items[preview->cursor++];
        if( item->entity >= 0 )
            continue;
        if( item->id == MAP_EDITOR_SPAWN_PREVIEW_ID_UNKNOWN )
        {
            if( lookups == 0 )
                continue;
            lookups--;
            item->id = Editor_Spawns_PreviewResolve(ui, &item->want.row);
        }
        if( item->id == MAP_EDITOR_SPAWN_PREVIEW_ID_MISSING )
            continue;
        scene_x = item->want.row.abs_x - app->world->_base_tile_x;
        scene_z = item->want.row.abs_z - app->world->_base_tile_z;
        if( scene_x < 0 || scene_z < 0 || scene_x >= app->world->_scene_size || scene_z >= app->world->_scene_size )
            continue;
        if( item->want.row.is_obj ? app_spawn_preview_land_obj(app, item, scene_x, scene_z)
                                  : app_spawn_preview_land_npc(app, item, scene_x, scene_z) )
        {
            lands--;
            RedrawRequest_Raise(&app->redraw_request);
        }
    }

    for( int i = 0; i < preview->count; i++ )
    {
        struct MapEditorSpawnPreviewItem* item = &preview->items[i];
        if( item->entity >= 0 )
        {
            landed++;
            if( item->want.row.is_obj && item->want.suppressed && !item->faded
                && app_map_editor_obj_stack_fade(app, item->entity) )
                item->faded = true;
        }
        else if( item->id == MAP_EDITOR_SPAWN_PREVIEW_ID_MISSING )
            missing++;
        else
            waiting++;
    }
    Editor_Spawns_PreviewCounts(ui, landed, waiting, missing);
    /* TORIRS_SPAWN_PREVIEW_LOG=1: the counts on stderr when they move (a
     * headless photograph has no View tab to read them off). */
    {
        static int log_on = -1;
        static int said_landed = -1;
        static int said_waiting = -1;
        static int said_missing = -1;
        if( log_on < 0 )
            log_on = getenv("TORIRS_SPAWN_PREVIEW_LOG") ? 1 : 0;
        if( log_on && (landed != said_landed || waiting != said_waiting || missing != said_missing) )
        {
            said_landed = landed;
            said_waiting = waiting;
            said_missing = missing;
            fprintf(stderr, "spawn preview: %d shown, %d loading, %d not found (%d rows)\n", landed, waiting, missing, count);
            /* Every item once all landed: what each stands as. */
            if( waiting == 0 && landed == count && count > 0 )
                for( int i = 0; i < preview->count; i++ )
                {
                    struct MapEditorSpawnPreviewItem const* item = &preview->items[i];
                    struct ToriRS_Npctype const* npctype =
                        !item->want.row.is_obj && item->id >= 0 ? CacheProvider_NpctypeGet(app->provider, item->id) : NULL;
                    fprintf(stderr, "  %s %s id %d entity %d level %d at %d,%d%s%s\n", item->want.row.is_obj ? "obj" : "npc",
                        item->want.row.name, item->id, item->entity, item->want.row.level, item->want.row.abs_x,
                        item->want.row.abs_z, npctype && npctype->models_count <= 0 ? " MODEL-LESS" : "",
                        npctype && npctype->models_count > 0 && !app_world_npc_models_resident(app, npctype) ? " NOT-RESIDENT"
                                                                                                                : "");
                }
        }
    }
}

/* The painter refuses an element at its ceiling rather than wrap its index
 * (painters.h PAINTER_INDEX_WIDE; the 4x4-window hang of 2026-12-13): say so
 * in the status bar and the console when the count changes, so a user who
 * misses spawn previews (or locs) knows why. */
static void
app_map_editor_painter_refusals(
    struct App* app,
    struct EditorUi* ui)
{
    static int said = 0;
    enum PainterPool pool;
    int used;
    int limit;
    int refused;

    if( !app->world_builder || !app->world_builder->paint || !app->world_builder->paint->painter )
        return;
    refused = painter_refused_count(app->world_builder->paint->painter, &pool, &used, &limit);
    if( refused == said )
        return;
    said = refused;
    if( refused > 0 )
        Editor_UiStatus(ui, "%d element%s not drawn: the painter's %s is full (%d of %d); close squares or hide "
                            "spawns in the world",
            refused, refused == 1 ? " is" : "s are", painter_pool_name(pool), used, limit);
    else
        Editor_UiStatus(ui, "Every element is drawn again (the painter has room)");
}

/** A previewed spawn into the Spawns selection. */
static void
app_spawn_preview_select(
    struct App* app,
    struct EditorUi* ui,
    struct MapEditorSpawnPreviewItem const* item,
    enum Editor_LocSelectMode mode)
{
    /* The latch is what the panel's list follows, so a selection that has
     * replaced the old one latches its spawn's tile. */
    if( Editor_Spawns_SelectFromWorld(ui, &item->want.row, mode) )
        Editor_PanelSelectTerrain(
            &app->map_editor->editor_panel,
            app,
            item->want.row.abs_x - app->world->_base_tile_x,
            item->want.row.abs_z - app->world->_base_tile_z,
            item->want.row.level);
    RedrawRequest_Raise(&app->redraw_request);
}

void
app_map_editor_spawn_preview_select_element(
    struct App* app,
    int element_id)
{
    struct MapEditorSpawnPreviewItem* item;
    struct EditorUi* ui;

    assert(app);
    ui = app->map_editor->editor_panel.ui;
    if( !ui || !app->world )
        return;
    if( app_player_preview_take_element(app, ui, element_id) )
        return;
    app_player_preview_deselect(app);
    item = MapEditorSpawnPreview_FindElement(&app_mapeditor_state(app)->spawns.preview.preview, element_id);
    if( item )
        app_spawn_preview_select(app, ui, item, ui->shift_held ? EDITOR_LOC_SELECT_ADD : EDITOR_LOC_SELECT_REPLACE);
}

/**
 * A Select click: the spawn whose model is under the pointer (nearest first),
 * else, with the tile markers drawn, the spawn whose marker holds the clicked
 * tile -- how a model-less npc is reached at all. 1 when it took the click.
 */
static int
app_map_editor_spawn_preview_click(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level,
    enum Editor_LocSelectMode mode)
{
    struct MapEditorSpawnPreview* preview = &app_mapeditor_state(app)->spawns.preview.preview;
    struct World_PickSet const* picks = &app->world_views.frame->world_pickset;
    struct MapEditorSpawnPreviewItem* item = NULL;

    if( !app->world )
        return 0;
    app_player_preview_deselect(app);
    if( picks->mouse_valid && picks->mouse_x == app->world_views.frame->world_mouse_x
        && picks->mouse_y == app->world_views.frame->world_mouse_y )
        for( int i = picks->count - 1; i >= 0 && !item; i-- )
        {
            if( picks->items[i].view_id != 0 )
                continue;
            if( picks->items[i].type == WORLD_PICK_PLAYER
                && app_player_preview_take_element(app, ui, picks->items[i].element_id) )
                return 1;
            if( picks->items[i].type == WORLD_PICK_NPC || picks->items[i].type == WORLD_PICK_OBJSTACK )
                item = MapEditorSpawnPreview_FindElement(preview, picks->items[i].element_id);
        }
    if( !item && Editor_Spawns_PreviewMarkers(ui) )
    {
        if( app_player_preview_take_tile(app, ui, scene_x, scene_z, level) )
            return 1;
        for( int i = 0; i < preview->count && !item; i++ )
        {
            struct Editor_SpawnRow const* row = &preview->items[i].want.row;
            int const x = row->abs_x - app->world->_base_tile_x;
            int const z = row->abs_z - app->world->_base_tile_z;
            if( row->level == level && scene_x >= x && scene_x < x + preview->items[i].size && scene_z >= z
                && scene_z < z + preview->items[i].size )
                item = &preview->items[i];
        }
    }
    if( !item )
        return 0;
    app_spawn_preview_select(app, ui, item, mode);
    return 1;
}

/* ---- the Place player ghost -----------------------------------------------------
 *
 * While Place player is armed, the play account stands translucent on the
 * hovered tile in its own body and gear: the save's look (the server's
 * resolution of its kits, Editor_Accounts_PlayLook) dressed in its worn
 * items the way the game server dresses it (torirs_server_encode.c
 * appearance_slots: a worn item blanks the positions its wearpos 2 / 3
 * claim, an unclaimed position falls back to the kit). A scene player of its
 * own, never the document's; it comes down when the tool, the look or the
 * world changes.
 */


static void
app_map_editor_player_ghost_remove(struct App* app)
{
    if( app_mapeditor_state(app)->spawns.player_ghost.entity < 0 )
        return;
    if( app->world && app_mapeditor_state(app)->spawns.player_ghost.load_seq == app->world->load_seq
        && World_EntityPoolIsActive(&app->world->entities.player, app_mapeditor_state(app)->spawns.player_ghost.entity) )
        World_PlayerDespawn(app->world, app_mapeditor_state(app)->spawns.player_ghost.entity);
    app_mapeditor_state(app)->spawns.player_ghost.entity = -1;
    RedrawRequest_Raise(&app->redraw_request);
}

/** The appearance slots `look` wears; 0 while an obj config it needs is
 *  still loading (asked for). */
static int
app_player_ghost_slots(
    struct App* app,
    const struct Editor_AccountLook* look,
    int slots[APPEARANCE_SLOT_COUNT])
{
    int covered[APPEARANCE_SLOT_COUNT] = { 0 };
    int worn_at[APPEARANCE_SLOT_COUNT];
    int missing = 0;

    for( int i = 0; i < APPEARANCE_SLOT_COUNT; i++ )
        worn_at[i] = -1;
    for( int s = 0; s < TORIRSMAPED_ACCT_WORN_SLOTS; s++ )
    {
        struct ToriRS_Objtype* obj;
        if( look->worn[s] < 0 )
            continue;
        obj = app_icon_obj(app, look->worn[s], &missing);
        if( !obj )
            continue;
        if( obj->wearpos2 >= 0 && obj->wearpos2 < APPEARANCE_SLOT_COUNT )
            covered[obj->wearpos2] = 1;
        if( obj->wearpos3 >= 0 && obj->wearpos3 < APPEARANCE_SLOT_COUNT )
            covered[obj->wearpos3] = 1;
        if( obj->wearpos >= 0 && obj->wearpos < APPEARANCE_SLOT_COUNT )
            worn_at[obj->wearpos] = look->worn[s];
    }
    if( missing )
        return 0;
    for( int w = 0; w < APPEARANCE_SLOT_COUNT; w++ )
    {
        if( worn_at[w] >= 0 )
            slots[w] = Appearance_PackObj(worn_at[w]);
        else if( !covered[w] && w < TORIRSMAPED_ACCT_LOOK_SLOTS && look->kits[w] >= 0 )
            slots[w] = Appearance_PackKit(look->kits[w]);
        else
            slots[w] = APPEARANCE_SLOT_EMPTY;
    }
    return 1;
}

/**
 * A scene player in `look`'s body and gear, on the tile: the Place player ghost
 * and the active player's preview. Returns the player-pool index, or -1 while
 * something it wears is still loading (asked for). `out_slots` and
 * `out_colours` are what it was dressed in.
 */
static int
app_player_body_spawn(
    struct App* app,
    const struct Editor_AccountLook* look,
    int scene_x,
    int scene_z,
    int level,
    const char* name,
    int out_slots[APPEARANCE_SLOT_COUNT],
    int out_colours[APPEARANCE_COLOUR_COUNT])
{
    static const struct WorldEntityFacet_IdleAnimations idle = {
        .readyanim = APP_PLAYER_SEQ_READY,
        .walkanim = APP_PLAYER_SEQ_WALK,
        .turnanim = APP_PLAYER_SEQ_TURN,
        .turnanim_r = APP_PLAYER_SEQ_TURN,
        .runanim = APP_PLAYER_SEQ_RUN,
        .walkanim_b = APP_PLAYER_SEQ_WALK_B,
        .walkanim_r = APP_PLAYER_SEQ_WALK_R,
        .walkanim_l = APP_PLAYER_SEQ_WALK_L,
        .runanim_b = -1,
        .runanim_r = -1,
        .runanim_l = -1,
        .crawlanim = -1,
        .crawlanim_b = -1,
        .crawlanim_r = -1,
        .crawlanim_l = -1,
    };
    int idx;

    /* The identity kits (every idk config) and the gear's configs and models. */
    if( !app_mapeditor_state(app)->spawns.player_ghost.idk_asked )
    {
        struct ToriRS_Task* task = CreateTask_PlayerAppearanceLoad(app->provider);
        if( task )
            App_TaskDetach(app, task);
        app_mapeditor_state(app)->spawns.player_ghost.idk_asked = 1;
    }
    if( !app_player_ghost_slots(app, look, out_slots) )
        return -1;
    if( !PlayerModel_AppearanceResident(app->provider, out_slots, look->gender) )
    {
        int ids[64];
        int missing = 0;
        int const n = PlayerModel_CollectAppearanceModelIds(app->provider, out_slots, look->gender, ids, 64);
        for( int i = 0; i < n; i++ )
            app_icon_model(app, ids[i], &missing);
        return -1;
    }
    idx = app_world_spawn_player_now(app, scene_x, scene_z, level);
    if( idx < 0 )
        return -1;
    for( int i = 0; i < APPEARANCE_COLOUR_COUNT; i++ )
        out_colours[i] = i < TORIRSMAPED_ACCT_LOOK_COLOURS ? look->colours[i] : 0;
    /* The body is built from these by the frame's reconcile, every part
     * being resident (checked above). */
    World_PlayerSetAppearance(app->world, idx, out_slots, out_slots, out_colours, &idle, name, 0, look->gender);
    return idx;
}

static void
app_map_editor_player_ghost_update(
    struct App* app,
    struct EditorUi* ui)
{
    struct MapEditorHover const* hover = &app->map_editor->map_ghost.hover;
    struct Editor_AccountLook look;
    int look_serial = -1;
    int slots[APPEARANCE_SLOT_COUNT];
    /* A Ctrl+drag of the play account's preview ("Ctrl+drag" below): the
     * account's body at the tile under the pointer, as Place player shows
     * it -- not on the preview's own tile. */
    int const moving = app_mapeditor_state(app)->drag.move.active && app_mapeditor_state(app)->drag.move.kind == APP_MOVE_PLAYER
                       && !(hover->scene_x == app_mapeditor_state(app)->drag.move.start_x && hover->scene_z == app_mapeditor_state(app)->drag.move.start_z);
    int const level = moving ? app_mapeditor_state(app)->drag.move.level : hover->level;
    int const wanted = hover->valid && (moving || ui->tools.tool == EDITOR_TOOL_PLACE_PLAYER) && app->world
                       && app->provider && Editor_Accounts_PlayLook(ui, &look, &look_serial);

    /* A rebuild that did not start here. */
    if( app_mapeditor_state(app)->spawns.player_ghost.entity >= 0 && (!app->world || app_mapeditor_state(app)->spawns.player_ghost.load_seq != app->world->load_seq) )
        app_mapeditor_state(app)->spawns.player_ghost.entity = -1;
    if( !wanted )
    {
        app_map_editor_player_ghost_remove(app);
        return;
    }
    if( app_mapeditor_state(app)->spawns.player_ghost.entity >= 0
        && (app_mapeditor_state(app)->spawns.player_ghost.look_serial != look_serial || app_mapeditor_state(app)->spawns.player_ghost.level != level) )
        app_map_editor_player_ghost_remove(app);
    if( app_mapeditor_state(app)->spawns.player_ghost.entity >= 0 )
    {
        struct WorldEntity_Player* player =
            World_EntityPoolGet(&app->world->entities.player, app_mapeditor_state(app)->spawns.player_ghost.entity);
        if( player
            && (player->grid_position.x != hover->scene_x || player->grid_position.z != hover->scene_z) )
        {
            World_PlayerPathJump(app->world, app_mapeditor_state(app)->spawns.player_ghost.entity, true, hover->scene_x, hover->scene_z);
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }
    {
        int colours[APPEARANCE_COLOUR_COUNT];
        int const idx = app_player_body_spawn(app, &look, hover->scene_x, hover->scene_z, level, "", slots, colours);
        if( idx < 0 )
            return;
        World_PlayerSetTransparency(app->world, idx, 0, 0, 150, 150, true);
        app_mapeditor_state(app)->spawns.player_ghost.entity = idx;
        app_mapeditor_state(app)->spawns.player_ghost.load_seq = app->world->load_seq;
        app_mapeditor_state(app)->spawns.player_ghost.level = level;
        app_mapeditor_state(app)->spawns.player_ghost.look_serial = look_serial;
        memcpy(app_mapeditor_state(app)->spawns.player_ghost.slots, slots, sizeof(slots));
        memcpy(app_mapeditor_state(app)->spawns.player_ghost.colours, colours, sizeof(colours));
        app_mapeditor_state(app)->spawns.player_ghost.gender = look.gender;
        RedrawRequest_Raise(&app->redraw_request);
    }
}

/* ---- the active player in the spawn preview ---------------------------------
 *
 * The play account where the server says it stands, in its own body and gear
 * and held still like the spawns round it: the View tab's Active player. It
 * follows the account (a Place player, the play client walking); selecting it
 * brings up the Accounts panel on it.
 */

static void
app_map_editor_player_preview_remove(struct App* app)
{
    if( app_mapeditor_state(app)->spawns.player_preview.entity < 0 )
        return;
    if( app->world && app_mapeditor_state(app)->spawns.player_preview.load_seq == app->world->load_seq
        && World_EntityPoolIsActive(&app->world->entities.player, app_mapeditor_state(app)->spawns.player_preview.entity) )
        World_PlayerDespawn(app->world, app_mapeditor_state(app)->spawns.player_preview.entity);
    app_mapeditor_state(app)->spawns.player_preview.entity = -1;
    app_mapeditor_state(app)->spawns.player_preview.element_id = -1;
    RedrawRequest_Raise(&app->redraw_request);
}

static void
app_map_editor_player_preview_update(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_AccountLook look;
    struct WorldEntity_Player* player;
    int look_serial = -1;
    int abs_x = 0;
    int abs_z = 0;
    int level = 0;
    int slots[APPEARANCE_SLOT_COUNT];
    int colours[APPEARANCE_COLOUR_COUNT];
    int scene_x;
    int scene_z;
    int idx;
    int wanted = app->world && app->provider && app->scene && Editor_Spawns_PreviewPlayer(ui)
                 && Editor_Accounts_PlayPosition(ui, &abs_x, &abs_z, &level)
                 && Editor_Accounts_PlayLook(ui, &look, &look_serial);

    if( app_mapeditor_state(app)->spawns.player_preview.entity >= 0 && (!app->world || app_mapeditor_state(app)->spawns.player_preview.load_seq != app->world->load_seq) )
    {
        app_mapeditor_state(app)->spawns.player_preview.entity = -1;
        app_mapeditor_state(app)->spawns.player_preview.element_id = -1;
    }
    if( wanted )
    {
        scene_x = abs_x - app->world->_base_tile_x;
        scene_z = abs_z - app->world->_base_tile_z;
        wanted = scene_x >= 0 && scene_z >= 0 && scene_x < app->world->_scene_size && scene_z < app->world->_scene_size;
    }
    if( !wanted )
    {
        app_mapeditor_state(app)->spawns.player_preview.selected = 0;
        app_map_editor_player_preview_remove(app);
        return;
    }
    if( app_mapeditor_state(app)->spawns.player_preview.entity >= 0
        && (app_mapeditor_state(app)->spawns.player_preview.look_serial != look_serial || app_mapeditor_state(app)->spawns.player_preview.level != level) )
        app_map_editor_player_preview_remove(app);
    if( app_mapeditor_state(app)->spawns.player_preview.entity >= 0 )
    {
        if( app_mapeditor_state(app)->spawns.player_preview.scene_x != scene_x || app_mapeditor_state(app)->spawns.player_preview.scene_z != scene_z )
        {
            World_PlayerPathJump(app->world, app_mapeditor_state(app)->spawns.player_preview.entity, true, scene_x, scene_z);
            app_mapeditor_state(app)->spawns.player_preview.scene_x = scene_x;
            app_mapeditor_state(app)->spawns.player_preview.scene_z = scene_z;
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }
    idx = app_player_body_spawn(app, &look, scene_x, scene_z, level, look.name, slots, colours);
    player = idx >= 0 ? World_EntityPoolGet(&app->world->entities.player, idx) : NULL;
    if( !player )
        return;
    player->editor_preview = true;
    player->animation.secondary.anim_id = APP_PLAYER_SEQ_READY;
    player->animation.secondary.frame = 0;
    player->animation.secondary.cycle = 0;
    player->animation.held = true;
    /* Set here, not through World: the pose's frames are asked for here. */
    app_request_entity_seq(app, APP_PLAYER_SEQ_READY);
    app_mapeditor_state(app)->spawns.player_preview.entity = idx;
    app_mapeditor_state(app)->spawns.player_preview.element_id = player->element_id;
    app_mapeditor_state(app)->spawns.player_preview.load_seq = app->world->load_seq;
    app_mapeditor_state(app)->spawns.player_preview.look_serial = look_serial;
    app_mapeditor_state(app)->spawns.player_preview.scene_x = scene_x;
    app_mapeditor_state(app)->spawns.player_preview.scene_z = scene_z;
    app_mapeditor_state(app)->spawns.player_preview.level = level;
    RedrawRequest_Raise(&app->redraw_request);
}

void
app_map_editor_world_load_begin(struct App* app)
{
    assert(app);
    if( !app->world )
        return;
    {
        int const removed = MapEditorSpawnPreview_TakeDown(&app_mapeditor_state(app)->spawns.preview.preview, app_mapeditor_state(app)->spawns.preview.removed);
        for( int i = 0; i < removed; i++ )
            app_spawn_preview_despawn(app, &app_mapeditor_state(app)->spawns.preview.removed[i]);
    }
    app_map_editor_spawn_ghost_remove(app);
    app_map_editor_player_ghost_remove(app);
    app_map_editor_player_preview_remove(app);
}

static void
app_player_preview_select(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_SpawnRow none;

    memset(&none, 0, sizeof(none));
    (void)Editor_Spawns_Select(ui, &none, 0);
    app_mapeditor_state(app)->spawns.player_preview.selected = 1;
    Editor_PanelSelectTerrain(
        &app->map_editor->editor_panel,
        app,
        app_mapeditor_state(app)->spawns.player_preview.scene_x,
        app_mapeditor_state(app)->spawns.player_preview.scene_z,
        app_mapeditor_state(app)->spawns.player_preview.level);
    Editor_Accounts_RevealPlay(ui);
    RedrawRequest_Raise(&app->redraw_request);
}

static int
app_player_preview_take_element(
    struct App* app,
    struct EditorUi* ui,
    int element_id)
{
    if( element_id < 0 || element_id != app_mapeditor_state(app)->spawns.player_preview.element_id )
        return 0;
    app_player_preview_select(app, ui);
    return 1;
}

static int
app_player_preview_take_tile(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level)
{
    if( app_mapeditor_state(app)->spawns.player_preview.entity < 0 || app_mapeditor_state(app)->spawns.player_preview.scene_x != scene_x
        || app_mapeditor_state(app)->spawns.player_preview.scene_z != scene_z || app_mapeditor_state(app)->spawns.player_preview.level != level )
        return 0;
    app_player_preview_select(app, ui);
    return 1;
}

static void
app_player_preview_deselect(struct App const* app)
{
    app_mapeditor_state(app)->spawns.player_preview.selected = 0;
}

void
app_map_editor_player_preview_deselect(struct App* app)
{
    assert(app);
    if( !app_mapeditor_state(app)->spawns.player_preview.selected )
        return;
    app_player_preview_deselect(app);
    RedrawRequest_Raise(&app->redraw_request);
}

int
app_map_editor_player_preview_view(
    struct App const* app,
    int* out_scene_x,
    int* out_scene_z,
    int* out_level,
    int* out_element_id,
    int* out_selected)
{
    assert(out_scene_x);
    assert(out_scene_z);
    assert(out_level);
    assert(out_element_id);
    assert(out_selected);
    if( app_mapeditor_state(app)->spawns.player_preview.entity < 0 )
        return 0;
    *out_scene_x = app_mapeditor_state(app)->spawns.player_preview.scene_x;
    *out_scene_z = app_mapeditor_state(app)->spawns.player_preview.scene_z;
    *out_level = app_mapeditor_state(app)->spawns.player_preview.level;
    *out_element_id = app_mapeditor_state(app)->spawns.player_preview.element_id;
    *out_selected = app_mapeditor_state(app)->spawns.player_preview.selected;
    return 1;
}

/* ---- the move gizmo and the multi-piece ghost (workbench 6.3) ----------------
 *
 * The gizmo (editor/loc_editor_selection.h) stands on the primary selected
 * loc under Select or Move: its points are computed in world units there and
 * projected through this window's camera every frame, the overlay draws what
 * this projects, and a press is hit-tested against the same points BEFORE
 * the world click, so a handle never also latches the tile under it. A drag
 * proposes; the release is one action, one undo step (edp_locs_nudge for an
 * arrow or the centre -- the swap rule applies --, edp_locs_duplicate_by for
 * Alt on an arrow, edp_locs_rotate_by for the ring). While it is held the
 * multi-piece ghost shows each selected loc's destination, orange where its
 * key is held by a loc the move does not carry.
 *
 * The same ghost shows an armed stamp at the hovered tile (its LOC pieces,
 * turned as Q left it), orange where a piece would replace a loc.
 */

/* (app_mapeditor_state(app)->drag.gizmo is declared at the top of this unit: the world click reads
 * it.) */

/** A loc's PLACED footprint from the cache: centrepieces only (a wall or a
 *  decor is one tile), turned with the loc; 1x1 while it is not resident. */
static void
app_gizmo_loc_size(
    struct App* app,
    const struct Editor_LocRef* ref,
    int* out_x,
    int* out_z)
{
    struct ToriRS_Location* cfg;

    *out_x = 1;
    *out_z = 1;
    if( ref->shape != 10 && ref->shape != 11 )
        return;
    cfg = app->provider ? CacheProvider_LocationGet(app->provider, ref->loc_id) : NULL;
    if( !cfg )
        return;
    *out_x = (ref->rotation & 1) ? cfg->size_z : cfg->size_x;
    *out_z = (ref->rotation & 1) ? cfg->size_x : cfg->size_z;
    if( *out_x < 1 )
        *out_x = 1;
    if( *out_z < 1 )
        *out_z = 1;
}

static int
app_gizmo_project(
    struct App* app,
    int fine_x,
    int fine_z,
    int level,
    int* out_x,
    int* out_y)
{
    return app_world_project_at(app, fine_x, fine_z, app_world_height(app, fine_x, fine_z, level), out_x, out_y);
}

int
App_MapEditorGizmoScreen(
    struct App* app,
    struct LocEditorGizmoScreen* out,
    int* out_hot)
{
    struct Editor_Panel* panel;
    struct EditorUi* ui;
    struct LocEditorGizmoWorld world;
    const struct Editor_LocRef* ref;
    int size_x;
    int size_z;
    int sx;
    int sz;

    assert(app);
    assert(out);
    assert(out_hot);
    memset(out, 0, sizeof(*out));
    *out_hot = app_mapeditor_state(app)->drag.gizmo.active ? (int)app_mapeditor_state(app)->drag.gizmo.drag.handle : app_mapeditor_state(app)->drag.gizmo.hot;
    panel = &app->map_editor->editor_panel;
    ui = panel->ui;
    if( !panel->visible || !ui || !app->world || ui->tools.loc_count == 0 )
        return 0;
    if( ui->tools.tool != EDITOR_TOOL_SELECT && ui->tools.tool != EDITOR_TOOL_LOC_MOVE )
        return 0;
    ref = &ui->tools.locs[0];
    sx = ref->map_x * 64 + ref->x - app->world->_base_tile_x;
    sz = ref->map_z * 64 + ref->z - app->world->_base_tile_z;
    if( sx < 0 || sz < 0 )
        return 0;
    app_gizmo_loc_size(app, ref, &size_x, &size_z);
    LocEditorGizmo_World(sx, sz, size_x, size_z, &world);
    if( !app_gizmo_project(app, world.centre_x, world.centre_z, ref->level, &out->centre_x, &out->centre_y) )
        return 0;
    for( int a = 0; a < 4; a++ )
        out->arrow_ok[a] = app_gizmo_project(app, world.arrow_base_x[a], world.arrow_base_z[a], ref->level,
                               &out->arrow_x0[a], &out->arrow_y0[a])
                           && app_gizmo_project(app, world.arrow_tip_x[a], world.arrow_tip_z[a], ref->level,
                               &out->arrow_x1[a], &out->arrow_y1[a]);
    for( int i = 0; i < LOC_EDITOR_GIZMO_RING_POINTS; i++ )
    {
        /* 2048 a turn, the engine's own sine table. */
        int const angle = i * 2048 / LOC_EDITOR_GIZMO_RING_POINTS;
        int const fx = world.centre_x + ((ToriDraw_Cos(angle) * world.ring_radius) >> 16);
        int const fz = world.centre_z + ((ToriDraw_Sin(angle) * world.ring_radius) >> 16);
        if( app_gizmo_project(app, fx, fz, ref->level, &out->ring_x[out->ring_count], &out->ring_y[out->ring_count]) )
            out->ring_count++;
    }
    out->valid = 1;
    return 1;
}

/** The status sentence for the handle under the pointer, once per change. */
static void
app_gizmo_say_hot(
    struct App const* app,
    struct EditorUi* ui,
    int hot)
{
    static const char* const k_arrow[4] = { "north", "south", "west", "east" };

    if( hot == app_mapeditor_state(app)->drag.gizmo.said )
        return;
    app_mapeditor_state(app)->drag.gizmo.said = hot;
    if( hot >= LOC_EDITOR_GIZMO_ARROW_N && hot <= LOC_EDITOR_GIZMO_ARROW_E )
        Editor_UiStatus(ui, "Gizmo: drag to move the selection %s a tile at a time; Alt+drag copies it",
            k_arrow[hot - LOC_EDITOR_GIZMO_ARROW_N]);
    else if( hot == LOC_EDITOR_GIZMO_RING )
        Editor_UiStatus(ui, "Gizmo: click to turn the selection a quarter; drag round for more");
    else if( hot == LOC_EDITOR_GIZMO_CENTRE )
        Editor_UiStatus(ui, "Gizmo: drag to move the selection to the tile under the pointer");
}

/** The drag's destinations as the multi-piece ghost. */
static void
app_gizmo_preview(
    struct App* app,
    struct EditorUi* ui)
{
    struct LocEditorGizmoResult result;
    struct MapEditorPieceGhost* ghost = &app->map_editor->map_ghost.pieces;

    LocEditorGizmo_DragResult(&app_mapeditor_state(app)->drag.gizmo.drag, &result);
    if( result.action != LOC_EDITOR_GIZMO_DO_MOVE && result.action != LOC_EDITOR_GIZMO_DO_DUPLICATE )
    {
        MapEditorPieceGhost_Clear(ghost);
        if( result.action == LOC_EDITOR_GIZMO_DO_ROTATE && result.quarters != app_mapeditor_state(app)->drag.gizmo.said_quarters )
        {
            app_mapeditor_state(app)->drag.gizmo.said_quarters = result.quarters;
            Editor_UiStatus(ui, "Turn %d degrees: release to apply", result.quarters * 90);
        }
        return;
    }
    if( MapEditorPieceGhost_Matches(ghost, MAP_EDITOR_PIECE_GHOST_DRAG, result.dx, result.dz, 0,
            (int)result.action, (unsigned)ui->tools.loc_count) )
        return;
    MapEditorPieceGhost_Begin(
        ghost, MAP_EDITOR_PIECE_GHOST_DRAG, result.dx, result.dz, 0, (int)result.action, (unsigned)ui->tools.loc_count);
    for( int i = 0; i < ui->tools.loc_count; i++ )
    {
        const struct Editor_LocRef* ref = &ui->tools.locs[i];
        struct MapEditorPieceGhostPiece piece;
        struct Editor_Square* square;
        int const wx = ref->map_x * 64 + ref->x + result.dx;
        int const wz = ref->map_z * 64 + ref->z + result.dz;
        int held = -1;

        if( wx < 0 || wz < 0 )
            continue;
        memset(&piece, 0, sizeof(piece));
        piece.scene_x = wx - app->world->_base_tile_x;
        piece.scene_z = wz - app->world->_base_tile_z;
        piece.level = ref->level;
        app_gizmo_loc_size(app, ref, &piece.size_x, &piece.size_z);
        square = Editor_DocFindSquare(&app->map_editor->session->doc, wx / 64, wz / 64);
        if( square && square->loaded )
            held = Editor_SquareLocFind(square, ref->level, wx % 64, wz % 64, ref->shape);
        /* Held by a loc the move carries along is free: it leaves first. */
        if( held >= 0 && result.action == LOC_EDITOR_GIZMO_DO_MOVE )
        {
            struct Editor_LocRef at;
            Editor_LocRefAt(&at, wx, wz, ref->level, ref->shape, -1, 0);
            if( Editor_UiFindLoc(ui, &at) >= 0 )
                held = -1;
        }
        piece.taken = held >= 0 || !square || !square->loaded;
        (void)MapEditorPieceGhost_Add(ghost, &piece);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

/* ---- Ctrl+drag: move the thing under the pointer (workbench 7.2) -------------
 *
 * With Ctrl (Command on a Mac) held, a Select press on a loc, a previewed
 * spawn or the play account's preview, dragged off its tile, MOVES it: the
 * loc (or the loc selection it is in; an unselected loc becomes the
 * selection first) through the gizmo's centre drag -- the same preview, the
 * same one-step move on release; the spawn as "Move: click a tile" moves the
 * Spawns selection (the dragged spawn made the selection when it was not in
 * it; one undo step "move spawn"); the player as the Place player tool
 * places the play account (ACCOUNT_PLACE). Let go on the press's own tile it
 * is the Ctrl+click it always was (the selection toggles).
 */

/** The previewed spawn under the pointer: the pick set's model, else -- with
 *  the markers drawn -- the one whose marker holds the tile. NULL for none. */
static struct MapEditorSpawnPreviewItem*
app_spawn_preview_item_under(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level)
{
    struct MapEditorSpawnPreview* preview = &app_mapeditor_state(app)->spawns.preview.preview;
    struct World_PickSet const* picks = &app->world_views.frame->world_pickset;

    if( picks->mouse_valid && picks->mouse_x == app->world_views.frame->world_mouse_x
        && picks->mouse_y == app->world_views.frame->world_mouse_y )
        for( int i = picks->count - 1; i >= 0; i-- )
        {
            struct MapEditorSpawnPreviewItem* item;
            if( picks->items[i].view_id != 0
                || (picks->items[i].type != WORLD_PICK_NPC && picks->items[i].type != WORLD_PICK_OBJSTACK) )
                continue;
            item = MapEditorSpawnPreview_FindElement(preview, picks->items[i].element_id);
            if( item )
                return item;
        }
    if( !Editor_Spawns_PreviewMarkers(ui) )
        return NULL;
    for( int i = 0; i < preview->count; i++ )
    {
        struct Editor_SpawnRow const* row = &preview->items[i].want.row;
        int const x = row->abs_x - app->world->_base_tile_x;
        int const z = row->abs_z - app->world->_base_tile_z;
        if( row->level == level && scene_x >= x && scene_x < x + preview->items[i].size && scene_z >= z
            && scene_z < z + preview->items[i].size )
            return &preview->items[i];
    }
    return NULL;
}

/** The play account's preview is under the pointer: its model in the pick
 *  set, or its tile. */
static int
app_player_preview_under(
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct World_PickSet const* picks = &app->world_views.frame->world_pickset;

    if( app_mapeditor_state(app)->spawns.player_preview.entity < 0 )
        return 0;
    if( picks->mouse_valid && picks->mouse_x == app->world_views.frame->world_mouse_x
        && picks->mouse_y == app->world_views.frame->world_mouse_y )
        for( int i = picks->count - 1; i >= 0; i-- )
            if( picks->items[i].view_id == 0 && picks->items[i].type == WORLD_PICK_PLAYER
                && picks->items[i].element_id == app_mapeditor_state(app)->spawns.player_preview.element_id )
                return 1;
    return app_mapeditor_state(app)->spawns.player_preview.scene_x == scene_x && app_mapeditor_state(app)->spawns.player_preview.scene_z == scene_z
           && app_mapeditor_state(app)->spawns.player_preview.level == level;
}

static int
app_spawn_row_same(
    const struct Editor_SpawnRow* a,
    const struct Editor_SpawnRow* b)
{
    return a->is_obj == b->is_obj && a->abs_x == b->abs_x && a->abs_z == b->abs_z && a->level == b->level
           && strcmp(a->name, b->name) == 0;
}

static int
app_map_editor_move_press(
    struct App* app,
    struct EditorUi* ui,
    int scene_x,
    int scene_z,
    int level)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct MapEditorSpawnPreviewItem* item;
    struct Editor_LocRef under;

    memset(&app_mapeditor_state(app)->drag.move, 0, sizeof(app_mapeditor_state(app)->drag.move));
    if( !app->world )
        return 0;
    if( app_player_preview_under(app, scene_x, scene_z, level) )
    {
        app_mapeditor_state(app)->drag.move.kind = APP_MOVE_PLAYER;
        app_mapeditor_state(app)->drag.move.size = 1;
    }
    else if( (item = app_spawn_preview_item_under(app, ui, scene_x, scene_z, level)) != NULL )
    {
        struct Editor_SpawnRow rows[32];
        int const count = Editor_Spawns_Selection(ui, rows, 32);
        int selected = 0;
        for( int i = 0; i < count && !selected; i++ )
            selected = app_spawn_row_same(&rows[i], &item->want.row);
        if( !selected )
            app_spawn_preview_select(app, ui, item, EDITOR_LOC_SELECT_REPLACE);
        app_mapeditor_state(app)->drag.move.kind = APP_MOVE_SPAWN;
        app_mapeditor_state(app)->drag.move.size = item->size > 0 ? item->size : 1;
        app_mapeditor_state(app)->drag.move.spawn_kind = item->want.row.is_obj ? MAP_EDITOR_SPAWN_OBJ : MAP_EDITOR_SPAWN_NPC;
        app_mapeditor_state(app)->drag.move.spawn_id = item->id;
    }
    else if( Editor_PanelPointedLoc(panel, app, scene_x, scene_z, level, &under) )
    {
        if( Editor_UiFindLoc(ui, &under) < 0 )
            Editor_UiSelectLoc(ui, &under);
        app_mapeditor_state(app)->drag.move.kind = APP_MOVE_LOC;
        app_mapeditor_state(app)->drag.move.size = 1;
    }
    else
        return 0;
    app_mapeditor_state(app)->drag.move.pending = 1;
    app_mapeditor_state(app)->drag.move.start_x = scene_x;
    app_mapeditor_state(app)->drag.move.start_z = scene_z;
    app_mapeditor_state(app)->drag.move.level = level;
    return 1;
}

/** The held press: 1 when it ended as the click it was (let go on its own
 *  tile), 0 when it is a move (pending, dragging, or just done). */
static int
app_map_editor_move_drag(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct EditorUi* ui = panel->ui;
    struct MapEditorPieceGhost* ghost = &app->map_editor->map_ghost.pieces;
    int const released =
        input->curr.mouse_button_up[TORIRSM_LEFT] || !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    int hx;
    int hz;

    if( !panel->visible || !app->world )
    {
        memset(&app_mapeditor_state(app)->drag.move, 0, sizeof(app_mapeditor_state(app)->drag.move));
        MapEditorPieceGhost_Clear(ghost);
        return 0;
    }
    /* Off the world (the sky, a panel) the tile stays where it was. */
    if( !Editor_PanelHoverTile(panel, app, &hx, &hz) )
    {
        hx = app_mapeditor_state(app)->drag.move.start_x;
        hz = app_mapeditor_state(app)->drag.move.start_z;
    }
    if( app_mapeditor_state(app)->drag.move.pending )
    {
        if( hx == app_mapeditor_state(app)->drag.move.start_x && hz == app_mapeditor_state(app)->drag.move.start_z )
        {
            if( released )
            {
                app_mapeditor_state(app)->drag.move.pending = 0;
                return 1;
            }
            return 0;
        }
        app_mapeditor_state(app)->drag.move.pending = 0;
        if( app_mapeditor_state(app)->drag.move.kind == APP_MOVE_LOC )
        {
            /* The gizmo's centre drag from the press's tile: its preview and
             * its one-step move on release. */
            struct LocEditorGizmoScreen screen;
            int hot = LOC_EDITOR_GIZMO_NONE;
            int cx = app->world_views.frame->world_mouse_x;
            int cy = app->world_views.frame->world_mouse_y;
            if( ui->tools.loc_count == 0 )
            {
                memset(&app_mapeditor_state(app)->drag.move, 0, sizeof(app_mapeditor_state(app)->drag.move));
                return 0;
            }
            if( App_MapEditorGizmoScreen(app, &screen, &hot) )
            {
                cx = screen.centre_x;
                cy = screen.centre_y;
            }
            LocEditorGizmo_DragBegin(&app_mapeditor_state(app)->drag.gizmo.drag, LOC_EDITOR_GIZMO_CENTRE, app_mapeditor_state(app)->drag.move.start_x, app_mapeditor_state(app)->drag.move.start_z,
                cx, cy, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y,
                LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT));
            app_mapeditor_state(app)->drag.gizmo.active = 1;
            app_mapeditor_state(app)->drag.gizmo.said_quarters = -1;
            (void)LocEditorGizmo_DragUpdate(
                &app_mapeditor_state(app)->drag.gizmo.drag, hx, hz, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
            app_gizmo_preview(app, ui);
            RedrawRequest_Raise(&app->redraw_request);
            memset(&app_mapeditor_state(app)->drag.move, 0, sizeof(app_mapeditor_state(app)->drag.move));
            return 0;
        }
        app_mapeditor_state(app)->drag.move.active = 1;
    }
    /* A spawn or the player: the destination footprint under the pointer. */
    if( !MapEditorPieceGhost_Matches(ghost, MAP_EDITOR_PIECE_GHOST_DRAG, hx, hz, app_mapeditor_state(app)->drag.move.level, (int)app_mapeditor_state(app)->drag.move.kind, 7u) )
    {
        struct MapEditorPieceGhostPiece piece;
        MapEditorPieceGhost_Begin(ghost, MAP_EDITOR_PIECE_GHOST_DRAG, hx, hz, app_mapeditor_state(app)->drag.move.level, (int)app_mapeditor_state(app)->drag.move.kind, 7u);
        memset(&piece, 0, sizeof(piece));
        piece.scene_x = hx;
        piece.scene_z = hz;
        piece.level = app_mapeditor_state(app)->drag.move.level;
        piece.size_x = app_mapeditor_state(app)->drag.move.size;
        piece.size_z = app_mapeditor_state(app)->drag.move.size;
        (void)MapEditorPieceGhost_Add(ghost, &piece);
        RedrawRequest_Raise(&app->redraw_request);
    }
    if( !released )
        return 0;
    MapEditorPieceGhost_Clear(ghost);
    RedrawRequest_Raise(&app->redraw_request);
    if( hx != app_mapeditor_state(app)->drag.move.start_x || hz != app_mapeditor_state(app)->drag.move.start_z )
    {
        int const dx = hx - app_mapeditor_state(app)->drag.move.start_x;
        int const dz = hz - app_mapeditor_state(app)->drag.move.start_z;
        if( app_mapeditor_state(app)->drag.move.kind == APP_MOVE_PLAYER )
            (void)Editor_Accounts_PlacePlayer(
                ui, app->world->_base_tile_x + hx, app->world->_base_tile_z + hz, app_mapeditor_state(app)->drag.move.level);
        else
        {
            struct Editor_SpawnRow first;
            if( Editor_Spawns_Selection(ui, &first, 1) > 0 )
                (void)Editor_Spawns_MoveTo(ui, first.abs_x + dx, first.abs_z + dz, first.level);
        }
    }
    memset(&app_mapeditor_state(app)->drag.move, 0, sizeof(app_mapeditor_state(app)->drag.move));
    return 0;
}

/** A press on a handle starts its drag (and takes the press from the world
 *  click). 0 when the press is not on the gizmo. */
static int
app_map_editor_gizmo_press(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct LocEditorGizmoScreen screen;
    enum LocEditorGizmoHandle handle;
    int hot;
    int hx;
    int hz;

    if( !App_MapEditorGizmoScreen(app, &screen, &hot) )
        return 0;
    handle = LocEditorGizmo_HitTest(
        &screen, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y, LOC_EDITOR_GIZMO_SLOP);
    if( handle == LOC_EDITOR_GIZMO_NONE )
        return 0;
    if( !Editor_PanelHoverTile(panel, app, &hx, &hz) )
    {
        hx = panel->ui->tools.locs[0].map_x * 64 + panel->ui->tools.locs[0].x - app->world->_base_tile_x;
        hz = panel->ui->tools.locs[0].map_z * 64 + panel->ui->tools.locs[0].z - app->world->_base_tile_z;
    }
    LocEditorGizmo_DragBegin(&app_mapeditor_state(app)->drag.gizmo.drag, handle, hx, hz, screen.centre_x, screen.centre_y,
        app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y,
        LibToriRS_Input_IsKeyHeld(input, TORIRSK_ALT));
    app_mapeditor_state(app)->drag.gizmo.active = 1;
    app_mapeditor_state(app)->drag.gizmo.said_quarters = -1;
    app_gizmo_preview(app, panel->ui);
    RedrawRequest_Raise(&app->redraw_request);
    return 1;
}

/** The held drag: follow the pointer; on the release, act once. */
static void
app_map_editor_gizmo_drag(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct EditorUi* ui = panel->ui;
    int const released =
        input->curr.mouse_button_up[TORIRSM_LEFT] || !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    struct LocEditorGizmoResult result;
    int hx;
    int hz;

    /* Off the world (the sky, a panel) the tile stays where it was; the
     * ring still follows the pointer. */
    if( !Editor_PanelHoverTile(panel, app, &hx, &hz) )
    {
        hx = app_mapeditor_state(app)->drag.gizmo.drag.start_x + app_mapeditor_state(app)->drag.gizmo.drag.dx;
        hz = app_mapeditor_state(app)->drag.gizmo.drag.start_z + app_mapeditor_state(app)->drag.gizmo.drag.dz;
    }
    if( LocEditorGizmo_DragUpdate(
            &app_mapeditor_state(app)->drag.gizmo.drag, hx, hz, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y) )
        app_gizmo_preview(app, ui);
    if( !released )
        return;
    app_mapeditor_state(app)->drag.gizmo.active = 0;
    MapEditorPieceGhost_Clear(&app->map_editor->map_ghost.pieces);
    RedrawRequest_Raise(&app->redraw_request);
    /* The selection may have gone while the button was held (an undo from
     * another window): nothing to act on is not an edit. */
    if( ui->tools.loc_count == 0 )
        return;
    LocEditorGizmo_DragResult(&app_mapeditor_state(app)->drag.gizmo.drag, &result);
    if( result.action == LOC_EDITOR_GIZMO_DO_MOVE )
        (void)edp_locs_nudge(ui, result.dx, result.dz);
    else if( result.action == LOC_EDITOR_GIZMO_DO_DUPLICATE )
        (void)edp_locs_duplicate_by(ui, result.dx, result.dz);
    else if( result.action == LOC_EDITOR_GIZMO_DO_ROTATE )
        (void)edp_locs_rotate_by(ui, result.quarters);
}

/** The armed stamp's pieces at the hovered tile, and the handle under the
 *  pointer; once per frame. */
static void
app_map_editor_piece_ghost_update(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct MapEditorPieceGhost* ghost = &app->map_editor->map_ghost.pieces;
    const struct Editor_Stamp* stamp = edp_stamp_armed(ui);
    const struct Editor_History* history = Editor_GetHistory(app->map_editor->session);
    unsigned serial;
    int wx;
    int wz;
    int level;

    /* The hover tells (R5): which handle a click would take. */
    if( !app_mapeditor_state(app)->drag.gizmo.active )
    {
        struct LocEditorGizmoScreen screen;
        int hot = LOC_EDITOR_GIZMO_NONE;
        if( App_MapEditorGizmoScreen(app, &screen, &hot) && !ToriRS_InputClaimsChromePointer(&app->input_claims) )
            hot = (int)LocEditorGizmo_HitTest(
                &screen, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y, LOC_EDITOR_GIZMO_SLOP);
        else
            hot = LOC_EDITOR_GIZMO_NONE;
        if( hot != app_mapeditor_state(app)->drag.gizmo.hot )
        {
            app_mapeditor_state(app)->drag.gizmo.hot = hot;
            RedrawRequest_Raise(&app->redraw_request);
        }
        app_gizmo_say_hot(app, ui, hot);
        if( ghost->source == MAP_EDITOR_PIECE_GHOST_DRAG )
            MapEditorPieceGhost_Clear(ghost);
    }
    if( app_mapeditor_state(app)->drag.gizmo.active )
        return;
    if( !stamp || !panel->visible || !app->map_editor->map_ghost.hover.valid || !app->world )
    {
        if( ghost->source == MAP_EDITOR_PIECE_GHOST_STAMP )
        {
            MapEditorPieceGhost_Clear(ghost);
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }
    wx = app->world->_base_tile_x + app->map_editor->map_ghost.hover.scene_x;
    wz = app->world->_base_tile_z + app->map_editor->map_ghost.hover.scene_z;
    level = Editor_PanelEditLevel(panel, app);
    /* Rebuilt when the tile, the turn or the document moves. */
    serial = (unsigned)history->applied * 2654435761u ^ (unsigned)history->count;
    if( MapEditorPieceGhost_Matches(ghost, MAP_EDITOR_PIECE_GHOST_STAMP, wx, wz, level, stamp->turned, serial) )
        return;
    MapEditorPieceGhost_Begin(ghost, MAP_EDITOR_PIECE_GHOST_STAMP, wx, wz, level, stamp->turned, serial);
    for( int i = 0; i < stamp->count; i++ )
    {
        struct MapEditorPieceGhostPiece piece;
        int px;
        int pz;
        int pl;
        int holder;
        if( stamp->pieces[i].kind != EDITOR_STAMP_LOC
            || !Editor_StampPieceLanding(&app->map_editor->session->doc, stamp, i, wx, wz, level, &px, &pz, &pl, &holder) )
            continue;
        memset(&piece, 0, sizeof(piece));
        piece.scene_x = px - app->world->_base_tile_x;
        piece.scene_z = pz - app->world->_base_tile_z;
        piece.level = pl;
        piece.size_x = stamp->pieces[i].size_x;
        piece.size_z = stamp->pieces[i].size_z;
        piece.taken = holder >= 0;
        (void)MapEditorPieceGhost_Add(ghost, &piece);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

/**
 * Keep the Place / Move hover ghost current. Once per frame, with the other
 * editor drains.
 */
void
app_map_editor_ghost_update(struct App* app)
{
    struct Editor_Panel* panel;
    struct EditorUi* ui;
    int want = 0;
    int id = -1;
    int shape = 0;
    int angle = 0;
    int level = 0;
    int gx;
    int gz;

    assert(app);

    panel = &app->map_editor->editor_panel;
    if( !app->map_editor || !panel->ui )
        return;
    ui = panel->ui;
    app_map_editor_hover_update(app, panel);
    app_map_editor_hover_env_arm(app, ui);
    app_map_editor_level_env(app, ui);
    app_map_editor_view_env(app);
    /* Nothing lands while a load rewrites the scene: its origin is already
     * the new one, and what stood is down until the load finishes. */
    if( app->world && app->world->load_complete && !WorldLoadState_Inflight(&app->world_load) )
    {
        app_map_editor_spawn_ghost_update(app, ui);
        app_map_editor_spawn_preview_update(app, ui);
        app_map_editor_painter_refusals(app, ui);
        app_map_editor_player_ghost_update(app, ui);
        app_map_editor_player_preview_update(app, ui);
    }
    app_map_editor_piece_ghost_update(app, ui);

    /* Place previews the CATALOG pick; Move previews the first selected loc
     * at the tile it would land on (not on its own tile: a translucent double
     * of itself reads as flicker). An armed stamp is the multi-piece ghost's,
     * and so is a gizmo drag. */
    {
        int const hover_ok = app->map_editor->map_ghost.hover.valid && !app_mapeditor_state(app)->drag.gizmo.active;

        gx = app->map_editor->map_ghost.hover.scene_x;
        gz = app->map_editor->map_ghost.hover.scene_z;
        if( panel->visible && hover_ok && ui->tools.tool == EDITOR_TOOL_LOC_PLACE && !edp_stamp_armed(ui)
            && ui->tools.pick_kind == CACHEPROVIDER_CATALOG_LOC && ui->tools.pick_id >= 0 )
        {
            want = 1;
            id = ui->tools.pick_id;
            Editor_PanelGhostSpec(panel, app, &shape, &angle);
            level = Editor_PanelEditLevel(panel, app);
            /* At the ghost's own tile (the hover a photograph parks too):
             * with Fit walls to neighbours on, the pose that joins the wall
             * line there -- what the click will place. */
            if( app->world )
                edp_place_pose_at(
                    ui,
                    app->world->_base_tile_x + app->map_editor->map_ghost.hover.scene_x,
                    app->world->_base_tile_z + app->map_editor->map_ghost.hover.scene_z,
                    level,
                    &shape,
                    &angle);
        }
        else if( panel->visible && hover_ok && ui->tools.tool == EDITOR_TOOL_LOC_MOVE
                 && panel->sel_kind == EDITOR_SELECTION_LOC
                 && !(app->map_editor->map_ghost.hover.scene_x == panel->sel_scene_x
                      && app->map_editor->map_ghost.hover.scene_z == panel->sel_scene_z) )
        {
            want = 1;
            id = panel->sel_loc_id;
            shape = panel->sel_shape;
            angle = panel->sel_angle;
            level = panel->sel_level;
        }
        else if( panel->visible && app_mapeditor_state(app)->drag.gizmo.active && app->world && panel->sel_kind == EDITOR_SELECTION_LOC )
        {
            /* The gizmo's centre drag (a Ctrl+drag on a loc is one): the
             * first selected loc's body at the tile it would land on, over
             * the footprints the gizmo draws -- as the Move tool previews
             * it. Not at rest on its own tile. */
            struct LocEditorGizmoResult result;
            LocEditorGizmo_DragResult(&app_mapeditor_state(app)->drag.gizmo.drag, &result);
            if( (result.action == LOC_EDITOR_GIZMO_DO_MOVE || result.action == LOC_EDITOR_GIZMO_DO_DUPLICATE)
                && (result.dx != 0 || result.dz != 0) )
            {
                gx = panel->sel_scene_x + result.dx;
                gz = panel->sel_scene_z + result.dz;
                if( gx >= 0 && gz >= 0 && gx < app->world->_scene_size && gz < app->world->_scene_size )
                {
                    want = 1;
                    id = panel->sel_loc_id;
                    shape = panel->sel_shape;
                    angle = panel->sel_angle;
                    level = panel->sel_level;
                }
            }
        }
    }

    {
        struct MapEditorGhostSpec const wanted = { .loc_id = id,
                                                   .scene_x = gx,
                                                   .scene_z = gz,
                                                   .level = level,
                                                   .shape = shape,
                                                   .angle = angle };

        if( !want || !MapEditorGhost_Matches(&app->map_editor->map_ghost, &wanted) )
            app_map_editor_ghost_remove(app);

        if( want && !app->map_editor->map_ghost.active )
        {
            if( app_map_editor_ghost_is_edit(app) )
            {
                if( app_map_editor_ghost_place_edit(app, &wanted) )
                    RedrawRequest_Raise(&app->redraw_request);
            }
            else
            {
                struct MapEditorGhostSpec displaced;
                bool has_displaced = false;

                /* Whoever holds this slot is about to be replaced; remember
                 * them, read BEFORE the add is queued. */
                if( app->world )
                {
                    int const occ = World_SceneryFindAt(
                        app->world, wanted.scene_x, wanted.scene_z, level, shape);
                    if( occ >= 0 )
                    {
                        struct WorldEntity_Scenery const* occupant =
                            World_EntityPoolGet(&app->world->entities.scenery, occ);
                        if( occupant )
                        {
                            has_displaced = true;
                            displaced = wanted;
                            displaced.loc_id = occupant->loc_id;
                            displaced.shape = occupant->shape;
                            displaced.angle = occupant->angle;
                        }
                    }
                }
                App_WorldLocChange(app, wanted.scene_x, wanted.scene_z, level, id, shape, angle);
                MapEditorGhost_Place(
                    &app->map_editor->map_ghost, &wanted, has_displaced ? &displaced : NULL);
                RedrawRequest_Raise(&app->redraw_request);
            }
        }
    }

    /* Translucency, once a placement has produced an element. Written onto
     * the ELEMENT's own model (ForWrite: placements of one loc share a model,
     * and fading it in place would ghost every other copy on screen). */
    if( MapEditorGhost_NeedsFade(&app->map_editor->map_ghost) && app->world && app->scene )
    {
        int const idx = World_SceneryFindAt(
            app->world,
            app->map_editor->map_ghost.spec.scene_x,
            app->map_editor->map_ghost.spec.scene_z,
            app->map_editor->map_ghost.spec.level,
            app->map_editor->map_ghost.spec.shape);
        if( idx >= 0 )
        {
            struct WorldEntity_Scenery* scenery = World_EntityPoolGet(&app->world->entities.scenery, idx);
            struct ToriDraw_Model* model =
                scenery ? ToriDraw_SceneElementModelForWrite(app->scene, scenery->element_id) : NULL;

            if( model && model->face_count > 0 )
            {
                /* RS face alpha: 0 opaque, higher more transparent. */
                if( !model->face_alphas )
                {
                    /* lib:toridraw: the model's array; ToriDraw_ModelFree frees it. */
                    model->face_alphas = TORIDRAW_MALLOC((size_t)model->face_count);
                }
                memset(model->face_alphas, 150, (size_t)model->face_count);
                MapEditorGhost_NoteFaded(&app->map_editor->map_ghost);
                RedrawRequest_Raise(&app->redraw_request);
            }
        }
    }
}

/** `v` inside [lo, hi]. */
static int
app_preview_clampi(
    int v,
    int lo,
    int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/**
 * Render the Preview panel's subject (the catalog's pick, else the selected
 * loc: Editor_Preview_Subject) into its model-view well.
 *
 * Objs ride the inventory-icon pipeline unchanged. Locs have no equivalent --
 * loc models are composed per shape by the world builder, privately -- so this
 * picks the models for the DEFAULT shape (the catalog previews "what is this",
 * not a placement) and rasterises the first through the same
 * ModelFromToriRS -> light -> raster route the icons take. Models not resident
 * yet are queued and retried: the updater latches its key only once a render
 * lands, so a miss this frame is a retry next frame, not a permanent blank.
 */
/**
 * Raster a preview model with the preview camera for a `width` x `height`
 * well, fitting the zoom on demand. The sprite is always
 * EDITOR_PREVIEW_SPRITE_W x _H (one atlas tile for the life of the window,
 * whatever the well does) with the model at its middle; the well shows it
 * centred (ToriRSChrome_ModelViewSetSprite).
 *
 * The fit reads the model's bounds cylinder and scales the raster distance so
 * the larger dimension fills most of the reference 120 x 96 well -- a candle
 * and a castle gate both arrive framed, instead of one vanishing and the other
 * cropping to a wall of pixels. The constant is calibrated against the
 * obj-icon pipeline (zoom 2000 frames a typical item in ~30px) and clamped so
 * a degenerate bounds cannot zoom to infinity.
 *
 * The Preview panel's well is any size, so this is ToriDraw_SpriteNewFromModelRaster's
 * camera with the PROJECTION scaled to the well
 * (EditorPreviewCamera_ProjectionScale): one framing, drawn bigger in a bigger
 * well. Scaling the distance instead would change the perspective. The model's
 * vertical middle is put on the view's: that raster's own placement
 * (`sin_pitch - height / 2 + model_height / 2`, a pixel count read as model
 * units) lifts a model by a quarter of a 96 px well and grows with the well's
 * pixels, which walked a tall well's model off its top.
 */
static struct ToriDraw_Sprite*
app_preview_raster(
    struct App* app,
    struct ToriDraw_ModelHandle hnd,
    int width,
    int height)
{
    struct ToriDraw_BoundsCylinder* bounds = ToriDraw_ModelGetBoundsCylinder(hnd);
    struct ToriDraw_ViewPort view_port;
    struct ToriDraw_Camera camera;
    struct ToriDraw_Position position;
    toripixel_t* pixels;
    uint32_t* argb;
    int const sprite_w = EDITOR_PREVIEW_SPRITE_W;
    int const sprite_h = EDITOR_PREVIEW_SPRITE_H;
    size_t const pixel_count = (size_t)sprite_w * (size_t)sprite_h;
    int zoom;
    int middle_y;
    int pan_x;
    int pan_y;

    assert(width > 0);
    assert(height > 0);
    /* A model with no bounds is one that has not finished loading. 128 is a
     * middling size, so the well shows something framed rather than a dot or
     * a wall while it waits. */
    (void)EditorPreviewCamera_TakeFit(
        &app->dev_overlay->preview_camera,
        bounds ? bounds->radius : 64,
        bounds ? bounds->min_y : 0,
        bounds ? bounds->max_y : 128);
    middle_y = bounds ? (bounds->min_y + bounds->max_y) / 2 : 0;
    /* After the fit: a new model's first render is at the zoom it chose. */
    zoom =
        app->dev_overlay->preview_camera.zoom > 0 ? app->dev_overlay->preview_camera.zoom : 2000;

    /* Only the part the well shows is rastered: the sprite's middle. */
    if( width > sprite_w )
        width = sprite_w;
    if( height > sprite_h )
        height = sprite_h;
    memset(&view_port, 0, sizeof(view_port));
    view_port.width = sprite_w;
    view_port.height = sprite_h;
    /* A pan slides the finished picture, not the camera: the model moves
     * across the well as it is, the perspective and the orbit untouched. The
     * raster centres the model on its clip window's middle (not on
     * x_center), so the window stays centred on the sprite and grows by the
     * pan each way: the shift below then brings a whole picture into the
     * well's middle, with no unrastered strip along the edge it left. */
    pan_x = app->dev_overlay->preview_camera.pan_x;
    pan_y = app->dev_overlay->preview_camera.pan_y;
    {
        int const half_w = width / 2 + (pan_x < 0 ? -pan_x : pan_x);
        int const half_h = height / 2 + (pan_y < 0 ? -pan_y : pan_y);
        view_port.clip_left = app_preview_clampi(sprite_w / 2 - half_w, 0, sprite_w);
        view_port.clip_right = app_preview_clampi(sprite_w / 2 + half_w, 0, sprite_w);
        view_port.clip_top = app_preview_clampi(sprite_h / 2 - half_h, 0, sprite_h);
        view_port.clip_bottom = app_preview_clampi(sprite_h / 2 + half_h, 0, sprite_h);
    }
    view_port.x_center = sprite_w / 2;
    view_port.y_center = sprite_h / 2;
    view_port.stride = sprite_w;

    memset(&camera, 0, sizeof(camera));
    camera.pitch = app->dev_overlay->preview_camera.pitch;
    camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    camera.projection_scale = EditorPreviewCamera_ProjectionScale(width, height);
    camera.near_plane_z = 1;

    memset(&position, 0, sizeof(position));
    position.yaw = app->dev_overlay->preview_camera.yaw;
    position.y = ((ToriDraw_Sin(app->dev_overlay->preview_camera.pitch) * zoom) >> 16) - middle_y;
    position.z = (ToriDraw_Cos(app->dev_overlay->preview_camera.pitch) * zoom) >> 16;

    pixels = TORIDRAW_CALLOC(pixel_count, sizeof(toripixel_t));
    assert(pixels);
    ToriDraw_RenderModelWithTable(hnd, app->scene, &position, &view_port, &camera, pixels,
        ToriDraw_KernelGetSpriteBaker());
    argb = TORIDRAW_CALLOC(pixel_count, sizeof(uint32_t));
    assert(argb);
    for( int y = 0; y < sprite_h; y++ )
    {
        int const from_y = y - pan_y;
        if( from_y < 0 || from_y >= sprite_h )
            continue;
        for( int x = 0; x < sprite_w; x++ )
        {
            int const from_x = x - pan_x;
            uint32_t rgb;
            if( from_x < 0 || from_x >= sprite_w )
                continue;
            rgb = toripixel_to_argb8888(pixels[(size_t)from_y * (size_t)sprite_w + (size_t)from_x]) & 0xFFFFFFu;
            argb[(size_t)y * (size_t)sprite_w + (size_t)x] = rgb ? (rgb | 0xFF000000u) : 0u;
        }
    }
    TORIDRAW_FREE(pixels);
    return ToriDraw_SpriteNewFromArgbOwned(argb, sprite_w, sprite_h);
}

/* ---- the Locs panel's shape strip: one thumbnail per shape the loc has ---- */

/* One scene sprite for the whole strip, the shapes side by side. 0x400001xx
 * is free in uitree_scene_bridge.h's registry (PREVIEW is 0x4000000A, the
 * scaled fonts start at 0x40001000). */
#define APP_EDITOR_SHAPE_STRIP_SPRITE_ID 0x40000100
#define APP_EDITOR_SHAPE_THUMB_H 44
#define APP_EDITOR_SHAPE_STRIP_W 224

/** Raster `count` models (one placement's parts) into the slot
 *  [slot_x, slot_x + slot_w) of an ARGB strip `stride` wide, framed by their
 *  joint bounds, from the Preview's default angle (+ `yaw`) at `pitch` (the
 *  Preview's default, or straight down for the Catalog's thumbnails). */
static void
app_shape_thumb_raster(
    struct App* app,
    struct ToriDraw_ModelHandle const* parts,
    int count,
    toripixel_t* pixels,
    int stride,
    int slot_x,
    int slot_w,
    int slot_h,
    int yaw,
    int pitch)
{
    struct ToriDraw_ViewPort view_port;
    struct ToriDraw_Camera camera;
    struct ToriDraw_Position position;
    int radius = 0;
    int min_y = 0;
    int max_y = 0;
    int size;
    int zoom;

    for( int i = 0; i < count; i++ )
    {
        struct ToriDraw_BoundsCylinder* b = ToriDraw_ModelGetBoundsCylinder(parts[i]);
        if( !b )
            continue;
        if( b->radius > radius )
            radius = b->radius;
        if( b->min_y < min_y )
            min_y = b->min_y;
        if( b->max_y > max_y )
            max_y = b->max_y;
    }
    /* EditorPreviewCamera_TakeFit's framing, at the strip's size. */
    size = 2 * radius > max_y - min_y ? 2 * radius : max_y - min_y;
    zoom = (size * 9) / 2;
    if( zoom < EDITOR_PREVIEW_FIT_ZOOM_MIN )
        zoom = EDITOR_PREVIEW_FIT_ZOOM_MIN;
    if( zoom > EDITOR_PREVIEW_FIT_ZOOM_MAX )
        zoom = EDITOR_PREVIEW_FIT_ZOOM_MAX;

    memset(&view_port, 0, sizeof(view_port));
    view_port.width = stride;
    view_port.height = slot_h;
    view_port.clip_left = slot_x;
    view_port.clip_top = 0;
    view_port.clip_right = slot_x + slot_w;
    view_port.clip_bottom = slot_h;
    view_port.x_center = slot_x + slot_w / 2;
    view_port.y_center = slot_h / 2;
    view_port.stride = stride;

    memset(&camera, 0, sizeof(camera));
    camera.pitch = pitch;
    camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    camera.projection_scale = EditorPreviewCamera_ProjectionScale(slot_w, slot_h);
    camera.near_plane_z = 1;

    memset(&position, 0, sizeof(position));
    position.yaw = (EDITOR_PREVIEW_DEFAULT_YAW + yaw) & 2047;
    position.y = ((ToriDraw_Sin(camera.pitch) * zoom) >> 16) - (min_y + max_y) / 2;
    position.z = (ToriDraw_Cos(camera.pitch) * zoom) >> 16;
    for( int i = 0; i < count; i++ )
        ToriDraw_RenderModelWithTable(
            parts[i], app->scene, &position, &view_port, &camera, pixels, ToriDraw_KernelGetSpriteBaker());
}

#if !defined(__EMSCRIPTEN__)
/* ---- the Catalog's row thumbnails (workbench 6.2) -----------------------------
 *
 * A 16 x 16 top-down picture of one loc at one shape, rastered through the
 * Preview's pipeline (app_shape_thumb_raster, looking straight down) and
 * registered as a scene sprite in a block of its own. Cached by (id, shape)
 * for the session (the map editor's state, MapEditorThumbs loc);
 * the Catalog asks for the rows on screen only, so rows past the viewport
 * never raster. A loc whose config or models are still loading is asked for
 * once and answers 0 until they land; at most APP_EDITOR_THUMB_PER_SLICE are
 * rastered per 16 ms, so a fast scroll spreads its pictures over frames. */

#define APP_EDITOR_THUMB_SPRITE_BASE 0x40002000
#define APP_EDITOR_THUMB_PX 16
#define APP_EDITOR_THUMB_PER_SLICE 4
/** Straight down: the yaw's quarter turn of pitch (2048 a turn). */
#define APP_EDITOR_THUMB_PITCH 512


static double
app_thumb_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/** The slot for (loc_id, shape): its own, a free one, or the least recently
 *  asked that is not loading. */
static struct AppLocThumb*
app_thumb_slot(
    struct App const* app,
    int loc_id,
    int shape,
    int* out_index)
{
    int found = -1;
    int oldest = -1;

    for( int i = 0; i < APP_EDITOR_THUMB_SLOTS; i++ )
    {
        struct AppLocThumb* t = &app_mapeditor_state(app)->thumbs.loc[i];
        if( t->state != APP_THUMB_FREE && t->loc_id == loc_id && t->shape == shape )
        {
            *out_index = i;
            return t;
        }
        if( t->state == APP_THUMB_FREE && found < 0 )
            found = i;
        if( t->state != APP_THUMB_LOADING && (oldest < 0 || t->used < app_mapeditor_state(app)->thumbs.loc[oldest].used) )
            oldest = i;
    }
    if( found < 0 )
        found = oldest >= 0 ? oldest : 0;
    memset(&app_mapeditor_state(app)->thumbs.loc[found], 0, sizeof(app_mapeditor_state(app)->thumbs.loc[found]));
    app_mapeditor_state(app)->thumbs.loc[found].loc_id = loc_id;
    app_mapeditor_state(app)->thumbs.loc[found].shape = shape;
    app_mapeditor_state(app)->thumbs.loc[found].state = APP_THUMB_LOADING;
    *out_index = found;
    return &app_mapeditor_state(app)->thumbs.loc[found];
}

static int
ui_service_loc_thumbnail(
    void* user_data,
    int loc_id,
    int shape)
{
    struct App* app = user_data;
    struct AppLocThumb* thumb;
    struct ToriRS_Location* cfg;
    struct ToriDraw_ModelHandle parts[10];
    struct ToriDraw_Model* models[10];
    int const model_shape = shape >= 0 && shape < EDITOR_LOC_SHAPE_COUNT ? Editor_LocShapeModelShape(shape) : 10;
    int const id_base = APP_EDITOR_THUMB_SPRITE_BASE;
    toripixel_t* pixels;
    uint32_t* argb;
    int index;
    int n = 0;
    int missing = 0;

    assert(app);
    assert(loc_id >= 0);
    if( !app->provider || !app->scene )
        return 0;
    thumb = app_thumb_slot(app, loc_id, shape, &index);
    thumb->used = ++app_mapeditor_state(app)->thumbs.loc_clock;
    if( thumb->state == APP_THUMB_READY )
        return id_base + index;
    if( thumb->state == APP_THUMB_NONE )
        return 0;

    cfg = CacheProvider_LocationGet(app->provider, loc_id);
    if( !cfg )
    {
        if( !thumb->config_asked )
        {
            struct ToriRS_Task* task = CreateTask_LocLoad(app->provider, loc_id);
            if( task )
                App_TaskDetach(app, task);
            thumb->config_asked = 1;
        }
        return 0;
    }
    for( int row = 0; row < cfg->shapes_and_model_count; row++ )
    {
        if( cfg->shapes ? cfg->shapes[row] != model_shape : row != 0 )
            continue;
        for( int k = 0; cfg->models && cfg->lengths && k < cfg->lengths[row]; k++ )
            if( cfg->models[row][k] > 0 && !CacheProvider_ModelHas(app->provider, cfg->models[row][k]) )
            {
                if( !thumb->models_asked )
                {
                    struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, cfg->models[row][k]);
                    if( task )
                        App_TaskDetach(app, task);
                }
                missing = 1;
            }
    }
    if( missing )
    {
        thumb->models_asked = 1;
        return 0;
    }
    {
        double const now = app_thumb_now_ms();
        if( now - app_mapeditor_state(app)->thumbs.loc_slice_ms > 16.0 )
        {
            app_mapeditor_state(app)->thumbs.loc_slice_ms = now;
            app_mapeditor_state(app)->thumbs.loc_slice_count = 0;
        }
        if( app_mapeditor_state(app)->thumbs.loc_slice_count >= APP_EDITOR_THUMB_PER_SLICE )
            return 0;
        app_mapeditor_state(app)->thumbs.loc_slice_count++;
    }

    /* The shape's own models, as the shape strip builds them. */
    for( int row = 0; row < cfg->shapes_and_model_count; row++ )
    {
        if( cfg->shapes ? cfg->shapes[row] != model_shape : row != 0 )
            continue;
        for( int k = 0; cfg->models && cfg->lengths && k < cfg->lengths[row] && n < 10; k++ )
        {
            struct ToriRS_Model* rs_model;
            if( cfg->models[row][k] <= 0 )
                continue;
            rs_model = CacheProvider_ModelGet(app->provider, cfg->models[row][k]);
            assert(rs_model);
            models[n] = ToriDraw_ModelFromToriRS(rs_model);
            assert(models[n]);
            for( int c = 0; c < cfg->recolor_count; c++ )
                ToriDraw_ModelRecolor(models[n], cfg->recolors_from[c], cfg->recolors_to[c]);
            ToriDraw_ModelSetBoundsCylinder(models[n]);
            ToriDraw_ModelDropNonSdTextures(app->provider, models[n]);
            memset(&parts[n], 0, sizeof(parts[n]));
            parts[n].kind = TORIDRAWMK_MODEL;
            parts[n].u.model.model = models[n];
            ToriDraw_LightModelScene(parts[n], cfg->contrast, cfg->ambient);
            n++;
        }
    }
    if( n == 0 )
    {
        thumb->state = APP_THUMB_NONE;
        return 0;
    }
    pixels = TORIDRAW_CALLOC((size_t)APP_EDITOR_THUMB_PX * APP_EDITOR_THUMB_PX, sizeof(toripixel_t));
    assert(pixels);
    app_shape_thumb_raster(app, parts, n, pixels, APP_EDITOR_THUMB_PX, 0, APP_EDITOR_THUMB_PX, APP_EDITOR_THUMB_PX,
        shape == 11 ? 256 : 0, APP_EDITOR_THUMB_PITCH);
    for( int k = 0; k < n; k++ )
        ToriDraw_ModelFree(models[k]);
    argb = TORIDRAW_MALLOC((size_t)APP_EDITOR_THUMB_PX * APP_EDITOR_THUMB_PX * sizeof(uint32_t));
    assert(argb);
    for( int i = 0; i < APP_EDITOR_THUMB_PX * APP_EDITOR_THUMB_PX; i++ )
    {
        uint32_t const rgb = toripixel_to_argb8888(pixels[i]) & 0xFFFFFFu;
        argb[i] = rgb ? (rgb | 0xFF000000u) : 0u;
    }
    TORIDRAW_FREE(pixels);
    {
        struct ToriDraw_Sprite** sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
        assert(sprites);
        sprites[0] = ToriDraw_SpriteNewFromArgbOwned(argb, APP_EDITOR_THUMB_PX, APP_EDITOR_THUMB_PX);
        assert(sprites[0]);
        if( ToriDraw_SceneSpriteHas(app->scene, id_base + index) )
            ToriDraw_SceneSpriteRemove(app->scene, id_base + index);
        ToriDraw_SceneSpriteAdd(app->scene, id_base + index, sprites, 1);
    }
    thumb->state = APP_THUMB_READY;
    RedrawRequest_Raise(&app->redraw_request);
    return id_base + index;
}
#endif /* !__EMSCRIPTEN__ */

/**
 * The strip's thumbnails: each shape's own models (wall decor 5..8 shape 4's,
 * the diagonal centrepiece shape 10's turned an eighth), rendered once per
 * loc and shape set into one sprite. Models still loading are asked for and
 * the strip waits a frame.
 */
static void
app_map_editor_shape_strip_update(struct App* app)
{
    struct MapEditorShapeStrip* const strip = &app_mapeditor_state(app)->thumbs.strip;
    int shapes[EDITOR_LOC_SHAPE_COUNT];
    int loc_id;
    int view;
    int count;
    int slot_w;
    int strip_w;
    struct ToriRS_Location* cfg;
    int missing = 0;
    toripixel_t* pixels;
    uint32_t* argb;

    /* After the world's first load: a raster at boot ran before the scene's
     * tables were ready and drew slivers. */
    if( !app->map_editor->editor_panel.ui || !app->scene || !app->provider || !app->world ||
        !app->world->load_complete || WorldLoadState_Inflight(&app->world_load) )
        return;
    count = Editor_Locs_ShapeStrip(app->map_editor->editor_panel.ui, &loc_id, shapes, &view);
    if( count <= 0 )
        return;
    if( loc_id == strip->last_loc && count == strip->last_count && memcmp(shapes, strip->last_shapes, sizeof(int) * (size_t)count) == 0 )
        return;
    cfg = CacheProvider_LocationGet(app->provider, loc_id);
    if( !cfg )
    {
        if( strip->requested_loc != loc_id )
        {
            struct ToriRS_Task* task = CreateTask_LocLoad(app->provider, loc_id);
            if( task )
                App_TaskDetach(app, task);
            strip->requested_loc = loc_id;
        }
        return;
    }
    for( int row = 0; row < cfg->shapes_and_model_count; row++ )
        for( int k = 0; cfg->models && cfg->lengths && k < cfg->lengths[row]; k++ )
            if( cfg->models[row][k] > 0 && !CacheProvider_ModelHas(app->provider, cfg->models[row][k]) )
            {
                struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, cfg->models[row][k]);
                if( task )
                    App_TaskDetach(app, task);
                missing = 1;
            }
    if( missing )
        return;

    slot_w = APP_EDITOR_SHAPE_STRIP_W / count;
    if( slot_w > APP_EDITOR_SHAPE_THUMB_H + 8 )
        slot_w = APP_EDITOR_SHAPE_THUMB_H + 8;
    strip_w = slot_w * count;
    pixels = TORIDRAW_CALLOC((size_t)strip_w * APP_EDITOR_SHAPE_THUMB_H, sizeof(toripixel_t));
    assert(pixels);
    for( int i = 0; i < count; i++ )
    {
        int const model_shape = Editor_LocShapeModelShape(shapes[i]);
        struct ToriDraw_ModelHandle parts[10];
        struct ToriDraw_Model* models[10];
        int n = 0;
        for( int row = 0; row < cfg->shapes_and_model_count; row++ )
        {
            if( cfg->shapes ? cfg->shapes[row] != model_shape : row != 0 )
                continue;
            for( int k = 0; k < cfg->lengths[row] && n < 10; k++ )
            {
                struct ToriRS_Model* rs_model;
                if( cfg->models[row][k] <= 0 )
                    continue;
                rs_model = CacheProvider_ModelGet(app->provider, cfg->models[row][k]);
                assert(rs_model);
                models[n] = ToriDraw_ModelFromToriRS(rs_model);
                assert(models[n]);
                for( int c = 0; c < cfg->recolor_count; c++ )
                    ToriDraw_ModelRecolor(models[n], cfg->recolors_from[c], cfg->recolors_to[c]);
                ToriDraw_ModelSetBoundsCylinder(models[n]);
                ToriDraw_ModelDropNonSdTextures(app->provider, models[n]);
                memset(&parts[n], 0, sizeof(parts[n]));
                parts[n].kind = TORIDRAWMK_MODEL;
                parts[n].u.model.model = models[n];
                ToriDraw_LightModelScene(parts[n], cfg->contrast, cfg->ambient);
                n++;
            }
        }
        app_shape_thumb_raster(app, parts, n, pixels, strip_w, i * slot_w, slot_w, APP_EDITOR_SHAPE_THUMB_H,
            shapes[i] == 11 ? 256 : 0, EDITOR_PREVIEW_DEFAULT_PITCH);
        for( int k = 0; k < n; k++ )
            ToriDraw_ModelFree(models[k]);
    }
    argb = TORIDRAW_MALLOC((size_t)strip_w * APP_EDITOR_SHAPE_THUMB_H * sizeof(uint32_t));
    assert(argb);
    for( int i = 0; i < strip_w * APP_EDITOR_SHAPE_THUMB_H; i++ )
    {
        uint32_t const rgb = toripixel_to_argb8888(pixels[i]) & 0xFFFFFFu;
        argb[i] = rgb ? (rgb | 0xFF000000u) : 0u;
    }
    TORIDRAW_FREE(pixels);
    {
        struct ToriDraw_Sprite** sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
        assert(sprites);
        sprites[0] = ToriDraw_SpriteNewFromArgbOwned(argb, strip_w, APP_EDITOR_SHAPE_THUMB_H);
        assert(sprites[0]);
        if( ToriDraw_SceneSpriteHas(app->scene, APP_EDITOR_SHAPE_STRIP_SPRITE_ID) )
            ToriDraw_SceneSpriteRemove(app->scene, APP_EDITOR_SHAPE_STRIP_SPRITE_ID);
        ToriDraw_SceneSpriteAdd(app->scene, APP_EDITOR_SHAPE_STRIP_SPRITE_ID, sprites, 1);
        /* The strip is a GRAPH now (workbench 6.3): the panel draws the
         * picture under a keyed slot per shape, so a thumbnail clicks. */
        (void)view;
        {
            Editor_Locs_ShapeStripSprite(
                app->map_editor->editor_panel.ui,
                APP_EDITOR_SHAPE_STRIP_SPRITE_ID,
                strip_w,
                APP_EDITOR_SHAPE_THUMB_H,
                slot_w,
                ++strip->version);
        }
    }
    strip->last_loc = loc_id;
    strip->last_count = count;
    memcpy(strip->last_shapes, shapes, sizeof(int) * (size_t)count);
    RedrawRequest_Raise(&app->redraw_request);
}

void
app_map_editor_preview_update(struct App* app)
{
    struct MapEditorPreviewWell* const well = &app_mapeditor_state(app)->preview_well;
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    struct ToriDraw_Sprite* sprite = NULL;
    int cat_kind;
    int cat_view;
    /* Not just the pick: while a multiloc VARIANT row is chosen this is that
     * rung's loc, so the well shows the variant the catalog is reading out;
     * with nothing picked, the selected loc. */
    int preview_id;
    int box_w;
    int box_h;
    int well_w;
    int well_h;

    assert(app);
    app_map_editor_shape_strip_update(app);

    if( !app->map_editor || !panel->visible || !panel->ui )
        return;
    /* The Preview module owns the well (panels/edpanel_preview.c), the
     * catalog the pick (panels/edpanel_catalog.c). A closed Preview renders
     * nothing. */
    cat_view = Editor_Preview_ModelView(panel->ui);
    if( cat_view < 0 )
        return;
    if( !ToriRSChrome_ModelViewBox(
            &app->dev_overlay->ui, cat_view, &box_w, &box_h, &well_w, &well_h) )
        return;
    if( !Editor_Preview_Subject(panel->ui, &cat_kind, &preview_id) )
    {
        ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
        well->last_kind = -1;
        well->last_id = -1;
        return;
    }
    /* A new subject is a new model: the default pose and a fresh fit, as
     * Reset view gives -- a candle picked after a castle gate is framed for
     * itself, not left at the gate's distance. */
    if( cat_kind != well->subject_kind || preview_id != well->subject_id )
    {
        well->subject_kind = cat_kind;
        well->subject_id = preview_id;
        EditorPreviewCamera_Invalidate(&app->dev_overlay->preview_camera, false);
        /* The well empties with the subject: until 2026-11-09 it kept the
         * previous record's picture until the new one's model had loaded,
         * which for a record this client's cache lacks is never ("npc
         * fenwick" over a picture of a crate). */
        ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
    }
    /* A key moved the camera: re-render the same pick. Taking the render is
     * also what resets the framing for a NEW one, so the two cannot disagree
     * about whether this is the same model. A resized well is the same model
     * at the new size, framed the same (the projection follows the well). */
    if( EditorPreviewCamera_TakeRender(&app->dev_overlay->preview_camera) || well_w != well->last_w ||
        well_h != well->last_h )
    {
        well->last_kind = -1;
        well->last_id = -1;
    }
    if( cat_kind == well->last_kind && preview_id == well->last_id )
        return;
    well->last_w = well_w;
    well->last_h = well_h;

    if( cat_kind == CACHEPROVIDER_CATALOG_OBJ )
    {
        /*
         * The obj's own model, rastered with the preview camera -- NOT the
         * inventory icon.
         *
         * The icon was the obvious thing to reach for (it is already cached,
         * one call) and it is the one thing in this well that cannot be
         * turned: an icon is baked at the objtype's authored xan2d/yan2d/zoom2d
         * and handed back from an id-keyed cache, so every camera key was a
         * no-op for the whole obj kind while loc and npc orbited fine. Building
         * the model here costs a raster per nudge and answers the keys.
         *
         * The resize/recolour order is ObjModelLoader's (resize first, 128 ==
         * 1.0), so the preview is the item the game builds.
         */
        struct ToriRS_Objtype* obj = CacheProvider_ObjtypeGet(app->provider, preview_id);
        struct ToriDraw_Model* model;
        struct ToriDraw_ModelHandle hnd;

        if( !obj || (obj->inventory_model_id > 0 &&
                     !CacheProvider_ModelHas(app->provider, obj->inventory_model_id)) )
        {
            /* Objtype or model still to come. Task_ObjModelLoad fetches the
             * objtype, its count variant, the inventory model and that model's
             * textures together, so ask it once rather than per piece. */
            if( ObjModelLoad_NeedsWork(app->provider, preview_id, 1) )
            {
                int const ids[1] = { preview_id };
                int const counts[1] = { 1 };
                struct ToriRS_Task* task = CreateTask_ObjModelLoad(app->provider, ids, counts, 1);
                if( task )
                    App_TaskDetach(app, task);
            }
            return; /* retry next frame once it lands */
        }
        if( obj->inventory_model_id <= 0 )
        {
            /* A real answer, not a pending one: a bank note or placeholder
             * has no model of its own. Cached, so this does not re-ask. */
            ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
            return;
        }

        {
            struct ToriRS_Model* rs_model =
                CacheProvider_ModelGet(app->provider, obj->inventory_model_id);

            assert(rs_model);
            model = ToriDraw_ModelFromToriRS(rs_model);
            assert(model);
            if( obj->resize_x != 128 || obj->resize_y != 128 || obj->resize_z != 128 )
                ToriDraw_ModelScale(model, obj->resize_x, obj->resize_z, obj->resize_y);
            for( int i = 0; i < obj->recolor_count; i++ )
                ToriDraw_ModelRecolor(model, obj->recolors_from[i], obj->recolors_to[i]);
            ToriDraw_ModelSetBoundsCylinder(model);
            ToriDraw_ModelDropNonSdTextures(app->provider, model);
            memset(&hnd, 0, sizeof(hnd));
            hnd.kind = TORIDRAWMK_MODEL;
            hnd.u.model.model = model;
            ToriDraw_LightModelScene(hnd, obj->contrast, obj->ambient);
            sprite = app_preview_raster(app, hnd, well_w, well_h);
            ToriDraw_ModelFree(model);
        }

        if( sprite )
        {
            struct ToriDraw_Sprite** sprites =
                TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
            assert(sprites);
            sprites[0] = sprite;
            if( ToriDraw_SceneSpriteHas(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID) )
                ToriDraw_SceneSpriteRemove(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID);
            ToriDraw_SceneSpriteAdd(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID, sprites, 1);
            ToriRSChrome_ModelViewSetSprite(
                &app->dev_overlay->ui,
                cat_view,
                UITREE_SCENE_EDITOR_PREVIEW_ID,
                EDITOR_PREVIEW_SPRITE_W,
                EDITOR_PREVIEW_SPRITE_H);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
        }
        return;
    }

    if( cat_kind == CACHEPROVIDER_CATALOG_LOC )
    {
        struct ToriRS_Location* cfg = CacheProvider_LocationGet(app->provider, preview_id);
        int model_id = -1;

        if( !cfg )
        {
            /* Not resident: a window whose world never held this loc (a
             * popped-out Preview following another window's pick). Ask once;
             * retry every frame until it lands. */
            if( well->requested_kind != cat_kind || well->requested_id != preview_id )
            {
                struct ToriRS_Task* task = CreateTask_LocLoad(app->provider, preview_id);
                if( task )
                    App_TaskDetach(app, task);
                well->requested_kind = cat_kind;
                well->requested_id = preview_id;
            }
            return;
        }
        /* The default-shape model set: no shapes array means one set; with
         * one, prefer the centrepiece (10) row, else the first row. */
        if( cfg->shapes_and_model_count > 0 && cfg->models && cfg->lengths )
        {
            int row = 0;
            if( cfg->shapes )
                for( int i = 0; i < cfg->shapes_and_model_count; i++ )
                    if( cfg->shapes[i] == RSCACHE_LOC_SHAPE_SCENERY )
                    {
                        row = i;
                        break;
                    }
            if( cfg->lengths[row] > 0 )
                model_id = cfg->models[row][0];
        }
        if( model_id <= 0 )
        {
            ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
            return;
        }

        if( !CacheProvider_ModelHas(app->provider, model_id) )
        {
            if( well->models_kind != cat_kind || well->models_id != preview_id )
            {
                struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, model_id);
                if( task )
                    App_TaskDetach(app, task);
                well->models_kind = cat_kind;
                well->models_id = preview_id;
            }
            return; /* retry next frame once it lands */
        }

        {
            struct ToriRS_Model* rs_model = CacheProvider_ModelGet(app->provider, model_id);
            struct ToriDraw_Model* model;
            struct ToriDraw_ModelHandle hnd;

            assert(rs_model);
            model = ToriDraw_ModelFromToriRS(rs_model);
            assert(model);
            for( int i = 0; i < cfg->recolor_count; i++ )
                ToriDraw_ModelRecolor(model, cfg->recolors_from[i], cfg->recolors_to[i]);
            ToriDraw_ModelSetBoundsCylinder(model);
            ToriDraw_ModelDropNonSdTextures(app->provider, model);
            memset(&hnd, 0, sizeof(hnd));
            hnd.kind = TORIDRAWMK_MODEL;
            hnd.u.model.model = model;
            ToriDraw_LightModelScene(hnd, cfg->contrast, cfg->ambient);
            sprite = app_preview_raster(app, hnd, well_w, well_h);
            ToriDraw_ModelFree(model);
        }

        if( sprite )
        {
            struct ToriDraw_Sprite** sprites =
                TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
            assert(sprites);
            sprites[0] = sprite;
            /* One well, re-rendered per pick: the old sprite goes with the
             * old registration. The scene owns what it holds. */
            if( ToriDraw_SceneSpriteHas(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID) )
                ToriDraw_SceneSpriteRemove(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID);
            ToriDraw_SceneSpriteAdd(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID, sprites, 1);
            ToriRSChrome_ModelViewSetSprite(
                &app->dev_overlay->ui,
                cat_view,
                UITREE_SCENE_EDITOR_PREVIEW_ID,
                EDITOR_PREVIEW_SPRITE_W,
                EDITOR_PREVIEW_SPRITE_H);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
        }
        return;
    }

    if( cat_kind == CACHEPROVIDER_CATALOG_NPC )
    {
        struct ToriRS_Npctype* npc = CacheProvider_NpctypeGet(app->provider, preview_id);
        int missing = 0;

        if( !npc )
        {
            /* Not resident (no such npc spawned in this window's world): ask
             * once, as for a loc above. */
            if( well->requested_kind != cat_kind || well->requested_id != preview_id )
            {
                struct ToriRS_Task* task = CreateTask_NpcLoad(app->provider, preview_id);
                if( task )
                    App_TaskDetach(app, task);
                well->requested_kind = cat_kind;
                well->requested_id = preview_id;
            }
            return;
        }
        if( npc->models_count <= 0 )
        {
            ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
            return;
        }
        for( int i = 0; i < npc->models_count; i++ )
            if( npc->models[i] > 0 && !CacheProvider_ModelHas(app->provider, npc->models[i]) )
            {
                if( well->models_kind != cat_kind || well->models_id != preview_id )
                {
                    struct ToriRS_Task* task = CreateTask_ModelLoad(app->provider, npc->models[i]);
                    if( task )
                        App_TaskDetach(app, task);
                }
                missing = 1;
            }
        if( missing )
        {
            well->models_kind = cat_kind;
            well->models_id = preview_id;
            return; /* retry once the parts land */
        }

        {
            /* An npc body is its PARTS MERGED -- QBD is two models, and a
             * first-part-only render shows a torso and reads as corruption.
             * Merge exactly as the entity path does, then raster the merge. */
            struct ToriDraw_Model* parts[16];
            struct ToriDraw_Model* merged = NULL;
            struct ToriDraw_ModelHandle hnd;
            int part_count = 0;

            for( int i = 0; i < npc->models_count && part_count < 16; i++ )
            {
                struct ToriRS_Model* rs =
                    npc->models[i] > 0 ? CacheProvider_ModelGet(app->provider, npc->models[i])
                                       : NULL;
                if( !rs )
                    continue;
                parts[part_count] = ToriDraw_ModelFromToriRS(rs);
                assert(parts[part_count]);
                part_count++;
            }
            if( part_count == 0 )
            {
                ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
                well->last_kind = cat_kind;
                well->last_id = preview_id;
                return;
            }
            merged = part_count == 1 ? parts[0] : ToriDraw_ModelNewMerge(parts, part_count);
            assert(merged);
            for( int i = 0; i < npc->recolor_count; i++ )
                ToriDraw_ModelRecolor(merged, npc->recolors_from[i], npc->recolors_to[i]);
            ToriDraw_ModelSetBoundsCylinder(merged);
            ToriDraw_ModelDropNonSdTextures(app->provider, merged);
            memset(&hnd, 0, sizeof(hnd));
            hnd.kind = TORIDRAWMK_MODEL;
            hnd.u.model.model = merged;
            ToriDraw_LightModelScene(hnd, npc->contrast, npc->ambient);
            sprite = app_preview_raster(app, hnd, well_w, well_h);
            if( part_count > 1 )
                for( int i = 0; i < part_count; i++ )
                    ToriDraw_ModelFree(parts[i]);
            ToriDraw_ModelFree(merged);
        }

        if( sprite )
        {
            struct ToriDraw_Sprite** sprites =
                TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
            assert(sprites);
            sprites[0] = sprite;
            if( ToriDraw_SceneSpriteHas(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID) )
                ToriDraw_SceneSpriteRemove(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID);
            ToriDraw_SceneSpriteAdd(app->scene, UITREE_SCENE_EDITOR_PREVIEW_ID, sprites, 1);
            ToriRSChrome_ModelViewSetSprite(
                &app->dev_overlay->ui,
                cat_view,
                UITREE_SCENE_EDITOR_PREVIEW_ID,
                EDITOR_PREVIEW_SPRITE_W,
                EDITOR_PREVIEW_SPRITE_H);
            well->last_kind = cat_kind;
            well->last_id = preview_id;
        }
        return;
    }

    ToriRSChrome_ModelViewSet(&app->dev_overlay->ui, cat_view, 0);
    well->last_kind = cat_kind;
    well->last_id = preview_id;
}

