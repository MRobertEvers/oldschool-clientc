/*
 * The main window's App face: builds the panel registry (editor_ui.h) and
 * its modules (panels/), implements the hooks they ask of the window (open a
 * square, floor colours, bake, the view window), keeps the SELECT latch the
 * overlay and minimenu read in step with the document-address selection, and
 * turns the world actions the minimenu and the loc editor invoke into
 * commands.
 *
 * Every edit here is a command (panels/edpanel_ops.h, panels/edpanel_actions.c),
 * never a runtime scene change: the world shows the document through the
 * editor's frame (app_map_editor.c), and a runtime App_WorldLocChange on top would put
 * a second, default-lit copy in the scene.
 */

#include "editor_panel.h"

#include "app.h"
#include "app/app_internal.h"
#include "builder/builder_panels.h"
#include "editor_floorcolor.h"
#include "editor_server_child.h"
#include "editor_view.h"
#include "engine/world_builder/world_builder.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "panels/edpanel_common.h"
#include "panels/edpanel_ops.h"
#include "panels/edpanel_ops_stamps.h"
#include "panels/edpanels.h"
#include "torirsmaped/torirs_maped.h"
#include "ui/uitree_debug_overlay.h"
#include "world/world.h"
#include "engine/world_builder/scenery_element.h"

#include <assert.h>
#include <stddef.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The selection relay speaks ABSOLUTE WORLD TILES, never scene coordinates:
 * a scene coordinate is an offset from one load region's base, meaningless to
 * a viewer showing another region and to a controller with no world. These
 * two converters are the only place a scene coordinate crosses that line.
 */
static int
panel_scene_to_world(
    struct App const* app,
    int scene_x,
    int scene_z,
    int* out_world_x,
    int* out_world_z)
{
    assert(app);
    assert(out_world_x);
    assert(out_world_z);

    if( !app->world )
        return 0;
    *out_world_x = app->world->_base_tile_x + scene_x;
    *out_world_z = app->world->_base_tile_z + scene_z;
    return *out_world_x >= 0 && *out_world_z >= 0;
}

static int
panel_world_to_scene(
    struct App const* app,
    int world_x,
    int world_z,
    int* out_scene_x,
    int* out_scene_z)
{
    int scene_x;
    int scene_z;
    int span;

    assert(app);
    assert(out_scene_x);
    assert(out_scene_z);

    if( !app->world )
        return 0;
    scene_x = world_x - app->world->_base_tile_x;
    scene_z = world_z - app->world->_base_tile_z;
    span = app->world->_scene_size;
    if( scene_x < 0 || scene_z < 0 || (span > 0 && (scene_x >= span || scene_z >= span)) )
        return 0;
    *out_scene_x = scene_x;
    *out_scene_z = scene_z;
    return 1;
}

/** Announce the primary latch (TORIRSMAPED_STATE_SELECTION, absolute tiles). */
static void
panel_publish_selection(
    struct Editor_Panel* panel,
    struct App const* app)
{
    int32_t values[7];
    int world_x = 0;
    int world_z = 0;

    assert(panel);
    assert(app);

    if( !panel->editor || panel->applying_shared_state )
        return;
    if( panel->sel_kind != EDITOR_SELECTION_NONE
        && !panel_scene_to_world(app, panel->sel_scene_x, panel->sel_scene_z, &world_x, &world_z) )
        return;
    values[0] = (int32_t)panel->sel_kind;
    values[1] = world_x;
    values[2] = world_z;
    values[3] = panel->sel_level;
    values[4] = panel->sel_loc_id;
    values[5] = panel->sel_shape;
    values[6] = panel->sel_angle;
    if( Editor_StateSet(panel->editor, TORIRSMAPED_STATE_SELECTION, values, 7) )
        Editor_PanelSelectionPublished(panel, values);
}

void
Editor_PanelSelectionPublished(
    struct Editor_Panel* panel,
    const int32_t values[7])
{
    int const cap = (int)(sizeof(panel->sel_echo) / sizeof(panel->sel_echo[0]));

    assert(panel);
    assert(values);
    if( panel->sel_echo_count == cap )
    {
        /* A full queue with no echo: the oldest is not coming back. */
        memmove(panel->sel_echo[0], panel->sel_echo[1], sizeof(panel->sel_echo) - sizeof(panel->sel_echo[0]));
        panel->sel_echo_count--;
    }
    memcpy(panel->sel_echo[panel->sel_echo_count++], values, sizeof(panel->sel_echo[0]));
}

int
Editor_PanelSelectionHeard(
    struct Editor_Panel* panel,
    const int32_t* values,
    int count)
{
    assert(panel);
    assert(values);
    if( count < 7 )
        return 0;
    if( panel->sel_echo_count > 0 )
    {
        if( memcmp(values, panel->sel_echo[0], sizeof(panel->sel_echo[0])) == 0 )
        {
            panel->sel_echo_count--;
            memmove(panel->sel_echo[0], panel->sel_echo[1], sizeof(panel->sel_echo[0]) * (size_t)panel->sel_echo_count);
        }
        return 0;
    }
    return 1;
}

/** The primary latch from the multi-selection's first loc. */
static void
panel_sync_primary(
    struct Editor_Panel* panel,
    struct App* app)
{
    struct EditorUi* ui = panel->ui;

    if( ui->tools.loc_count > 0 )
    {
        const struct Editor_LocRef* ref = &ui->tools.locs[0];
        int world_x;
        int world_z;
        int scene_x = 0;
        int scene_z = 0;

        Editor_LocRefWorld(ref, &world_x, &world_z);
        if( app->world )
            (void)panel_world_to_scene(app, world_x, world_z, &scene_x, &scene_z);
        panel->sel_kind = EDITOR_SELECTION_LOC;
        panel->sel_scene_x = scene_x;
        panel->sel_scene_z = scene_z;
        panel->sel_level = ref->level;
        panel->sel_loc_id = ref->loc_id;
        panel->sel_shape = ref->shape;
        panel->sel_angle = ref->rotation;
        /* Healed by the overlay from tile and shape once the flush placed it. */
        panel->sel_element_id = -1;
    }
    else if( panel->sel_kind == EDITOR_SELECTION_LOC )
    {
        /* The loc went; its tile stays the subject. */
        panel->sel_kind = ui->tools.tile_valid ? EDITOR_SELECTION_TERRAIN : EDITOR_SELECTION_NONE;
        panel->sel_element_id = -1;
        panel->sel_loc_id = -1;
    }
    else if( panel->sel_kind == EDITOR_SELECTION_TERRAIN && !ui->tools.tile_valid )
    {
        /* The latched tile went too (Escape): nothing is the subject. */
        panel->sel_kind = EDITOR_SELECTION_NONE;
        panel->sel_element_id = -1;
        panel->sel_loc_id = -1;
    }
    RedrawRequest_Raise(&app->redraw_request);
    panel_publish_selection(panel, app);
}

/* ---- the window's hooks ----------------------------------------------------- */

static void
hook_open_square(
    void* user,
    int map_x,
    int map_z,
    const char* storage,
    int add)
{
    struct App* app = user;
    struct Editor_Panel* panel = &app->map_editor->editor_panel;

    assert(app);
    /* editor_openset.h: adds accumulate into one set (opens do not wait, so
     * several can be asked before the first has arrived); an Open that
     * replaces the window lets the pending adds lapse. A replace asked while
     * adds are pending wins; an add asked while a replace is pending joins
     * the set and the replace stands (it is opened first, then the set). */
    if( add )
    {
        if( !Editor_OpenSetAdd(&panel->sq_adds, map_x, map_z, storage ? storage : "") && panel->ui )
            Editor_UiLog(panel->ui, "editor: m%d_%d not added: %d squares are already waiting to open", map_x, map_z,
                EDITOR_OPENSET_MAX);
        if( panel->sq_open_pending && !panel->sq_open_add )
            return;
    }
    else
        Editor_OpenSetClear(&panel->sq_adds);
    panel->sq_open_pending = 1;
    panel->sq_open_x = map_x;
    panel->sq_open_z = map_z;
    panel->sq_open_add = add;
    snprintf(panel->sq_open_storage, sizeof(panel->sq_open_storage), "%s", storage ? storage : "");
    /* A tile asked for with the open (the palette): the camera lands there
     * instead of the square's centre. Consumed here, so the picker's next
     * plain Open centres as before. */
    panel->sq_open_goto_valid = 0;
    if( panel->ui && panel->ui->open_goto_valid )
    {
        panel->ui->open_goto_valid = 0;
        if( panel->ui->open_goto_x / 64 == map_x && panel->ui->open_goto_z / 64 == map_z )
        {
            panel->sq_open_goto_valid = 1;
            panel->sq_open_goto_x = panel->ui->open_goto_x;
            panel->sq_open_goto_z = panel->ui->open_goto_z;
            panel->sq_open_goto_level = panel->ui->open_goto_level;
        }
    }
}

static void
hook_open_square_set(
    void* user,
    const struct EditorUiSquareRef* squares,
    int count)
{
    struct App* app = user;
    struct Editor_Panel* panel = &app->map_editor->editor_panel;

    assert(app);
    assert(squares);
    assert(count > 0);
    assert(count <= EDITOR_UI_OPEN_SET_MAX);
    memcpy(panel->sq_set, squares, (size_t)count * sizeof(*squares));
    panel->sq_set_count = count;
    /* The set replaces whatever single open was still waiting. */
    panel->sq_open_pending = 0;
    panel->sq_open_goto_valid = 0;
}

static void
hook_close_square(
    void* user,
    int map_x,
    int map_z,
    const char* storage)
{
    struct App* app = user;
    struct Editor_Panel* panel = &app->map_editor->editor_panel;

    assert(app);
    assert(storage);
    /* A square still waiting to be added is not open yet: closing it
     * cancels the add. */
    if( Editor_OpenSetRemove(&panel->sq_adds, map_x, map_z) )
    {
        if( panel->sq_adds.count == 0 && panel->sq_open_add )
            panel->sq_open_pending = 0;
        return;
    }
    panel->sq_close_pending = 1;
    panel->sq_close_x = map_x;
    panel->sq_close_z = map_z;
    snprintf(panel->sq_close_storage, sizeof(panel->sq_close_storage), "%s", storage);
}

static void
hook_open_in_new_view(
    void* user,
    int map_x,
    int map_z)
{
    struct App* app = user;
    struct EditorViewCamera camera;

    assert(app);
    assert(app->map_editor); /* the panels tick only with a session */
    /* Looking down at the square's middle from the default orbit
     * (editor/editor_view.h: absolute fine units, yaw, pitch, distance). */
    memset(&camera, 0, sizeof(camera));
    camera.x = (map_x * 64 + 32) * 128;
    camera.z = (map_z * 64 + 32) * 128;
    camera.level = 0;
    camera.yaw = 0;
    camera.pitch = 383;
    camera.zoom = 2600;
    if( EditorView_AppSpawn(app, &camera) )
        Editor_UiLog(
            app->map_editor->editor_panel.ui,
            "editor: opening a new view of m%d_%d",
            map_x,
            map_z);
    else
        Editor_UiLog(
            app->map_editor->editor_panel.ui,
            "editor: Open in new view (m%d_%d) could not start one; see the log",
            map_x,
            map_z);
}

static int
hook_floor_rgb(
    void* user,
    int is_overlay,
    int id,
    uint32_t* out_rgb)
{
    struct App* app = user;
    struct ToriRS_Flotype* flo;

    assert(app);
    assert(out_rgb);
    if( !app->provider || id <= 0 )
        return 0;
    /* A `.jm2` id is the config id + 1 (0 is "none"). */
    flo = is_overlay ? CacheProvider_FlotypeGet(app->provider, id - 1)
                     : CacheProvider_UnderlayGet(app->provider, id - 1);
    if( !flo )
        return 0;
    /* A textured overlay's `colour` is a placeholder (often magenta); the
     * ground shows the texture, and the minimap its average, so the swatch
     * does too once the texture is resident. */
    if( is_overlay && flo->texture >= 0 )
    {
        struct ToriRS_Texture const* texture = CacheProvider_TextureGet(app->provider, flo->texture);
        if( texture && texture->average_hsl != 0 )
        {
            *out_rgb = Editor_FloorRgbOfHsl16(texture->average_hsl & 0xffff);
            return 1;
        }
    }
    *out_rgb = (uint32_t)flo->rgb_color & 0xffffff;
    return 1;
}

static void
hook_floor_define(
    void* user,
    int is_overlay,
    int id,
    uint32_t rgb,
    int texture,
    int blend_rgb,
    int hide_underlay,
    int rebake)
{
    struct App* app = user;

    assert(app);
    assert(id > 0);
    /* A `.jm2` id is the config id + 1 (0 is "none"). */
    app_map_editor_floor_define(app, is_overlay, id - 1, rgb, texture, blend_rgb, hide_underlay, rebake);
}

static void
hook_floor_request(
    void* user,
    int is_overlay,
    int id)
{
    struct App* app = user;
    struct ToriRS_Task* task;

    assert(app);
    if( !app->provider || id <= 0 )
        return;
    /* An editor-only load (the floor swatch a panel shows): not the assets
     * table's, which the game's packets, scripts and world map use. */
    task = is_overlay ? CreateTask_FlotypeLoad(app->provider, id - 1)
                      : CreateTask_UnderlayLoad(app->provider, id - 1);
    if( task )
        App_TaskDetach(app, task);
}

static void
hook_close_editor(void* user)
{
    struct App* app = user;
    assert(app);
    Editor_PanelSetVisible(&app->map_editor->editor_panel, &app->dev_overlay->ui, 0);
}

/** File > Open revconfig, after the save guard: the App ends this session
 *  and starts the editor on `name` (editor_server_child.h). */
static void
hook_open_revconfig(
    void* user,
    const char* name)
{
    (void)user;
    assert(name);
    EditorServerChild_RequestSwap(name);
}

static int
hook_view_window(
    void* user,
    int* out_map_x,
    int* out_map_z,
    int* out_w,
    int* out_h)
{
    struct App* app = user;
    struct World* world;

    assert(app);
    world = app->world;
    if( !world || !WorldLoadState_Active(&app->world_load) )
        return 0;
    if( world->_chunk_ne_x < world->_chunk_sw_x || world->_chunk_ne_z < world->_chunk_sw_z )
        return 0;
    *out_map_x = world->_chunk_sw_x;
    *out_map_z = world->_chunk_sw_z;
    *out_w = world->_chunk_ne_x - world->_chunk_sw_x + 1;
    *out_h = world->_chunk_ne_z - world->_chunk_sw_z + 1;
    return 1;
}

static void
hook_selection_changed(void* user)
{
    struct App* app = user;
    assert(app);
    panel_sync_primary(&app->map_editor->editor_panel, app);
}

/* ---- lifetime ---------------------------------------------------------------- */

/**
 * Where the panels that read, open or reveal the tree's files find them: the
 * Triggers panel (and through it Problems and the Record panel's Triggers
 * tab), the quest board, the Shop builder. `content_root` is the tree the
 * editor SERVER serves, as it said in FACT_WORLD; the manifest's
 * content_dir until it has said.
 */
/**
 * The rule for a client-side read of the content tree: allowed only when
 * this window can show it is looking at the same tree as the server -- the
 * server's content root (FACT_WORLD) is a folder on THIS machine. On the web,
 * or against a server on another machine (a path that is not here), the
 * panels get no root, and each feature that would read the tree says "not
 * available without a local content tree" instead of showing empty lists.
 */
static int
panel_content_is_local(const char* content_root)
{
#if defined(__EMSCRIPTEN__)
    (void)content_root;
    return 0;
#else
    struct stat info;
    char meta[1100];
    if( !content_root || !content_root[0] )
        return 0;
    snprintf(meta, sizeof(meta), "%s/meta.ini", content_root);
    return stat(content_root, &info) == 0 && (info.st_mode & S_IFDIR) && stat(meta, &info) == 0;
#endif
}

static void
panel_set_content_paths(
    struct Editor_Panel* panel,
    struct App* app,
    const char* content_root)
{
    if( !panel_content_is_local(content_root) )
    {
        Editor_UiStatus(panel->ui, "Not available without a local content tree: the Triggers panel's folder lists and "
                                   "file reads, the quest board and the variables index (the shop's wiki stock is read through the "
                                   "server)");
        Editor_UiLog(panel->ui, "editor: the editor server's tree %s is not on this machine: panels that read the "
                                "tree directly are off; documents still come from the server",
            content_root ? content_root : "(none)");
        /* No root: the Triggers panel then reads scripts through the server
         * (edpanel_triggers.c triggers_read_disk), and what cannot go
         * through it says so. */
        (void)Editor_Triggers_SetPaths(panel->ui, "", NULL, NULL);
        Editor_Shop_SetPaths(panel->ui, "");
        return;
    }
    /* The builders' Check is the editor server's CHECK job (builder_ssc.h),
     * so they take no compile paths here. */
    if( app->cfg.map_editor.repo_root && app->cfg.map_editor.repo_root[0] )
    {
        char ssc[1024];
        char work[1024];
        snprintf(ssc, sizeof(ssc), "%s/src/build_opt/sscompile", app->cfg.map_editor.repo_root);
        /* The Triggers panel's paths (its Check is the CHECK job too). */
        snprintf(work, sizeof(work), "%s/src/build_opt/tmp/triggers_check", app->cfg.map_editor.repo_root);
        (void)Editor_Triggers_SetPaths(panel->ui, content_root, ssc, work);
        /* The quest board reads test/quests and build/quest_gate beside it. */
        Editor_Quest_SetPaths(panel->ui, content_root, app->cfg.map_editor.repo_root);
    }
    else
        (void)Editor_Triggers_SetPaths(panel->ui, content_root, NULL, NULL);
    Editor_Shop_SetPaths(panel->ui, content_root);
}

void
Editor_PanelInit(
    struct Editor_Panel* panel,
    struct ToriRSChrome* ui,
    struct App* app)
{
    assert(panel);
    assert(ui);
    assert(app);

    memset(panel, 0, sizeof(*panel));
    panel->sel_element_id = -1;
    panel->sel_loc_id = -1;
    panel->pin_hover_level = -1;

    panel->ui = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*panel->ui));
    assert(panel->ui);
    Editor_UiInit(panel->ui, ui, app->map_editor->session);
    panel->ui->app = app;
    panel->ui->hooks_user = app;
    panel->ui->hooks.open_square = hook_open_square;
    panel->ui->hooks.open_square_set = hook_open_square_set;
    panel->ui->hooks.close_square = hook_close_square;
    panel->ui->hooks.open_in_new_view = hook_open_in_new_view;
    panel->ui->hooks.floor_rgb = hook_floor_rgb;
    panel->ui->hooks.floor_request = hook_floor_request;
    panel->ui->hooks.floor_define = hook_floor_define;
    panel->ui->hooks.close_editor = hook_close_editor;
    panel->ui->hooks.open_revconfig = hook_open_revconfig;
    panel->ui->hooks.view_window = hook_view_window;
    panel->ui->hooks.selection_changed = hook_selection_changed;
    /* What the App-bound modules ask of the App, before they register. */
    app_map_editor_ui_services(app, &panel->ui->app_services);
    Editor_UiRegisterToolsPanels(panel->ui);
    /* The manifest's tree until the server says which tree it serves
     * (Editor_PanelTick). */
    if( app->cfg.map_editor.content_dir && app->cfg.map_editor.content_dir[0] )
        panel_set_content_paths(panel, app, app->cfg.map_editor.content_dir);
    panel->built = 1;
}

void
Editor_PanelFree(struct Editor_Panel* panel)
{
    if( !panel || !panel->ui )
        return;
    Editor_UiFree(panel->ui);
    ToriMem_Free(ToriMem_Editor(), panel->ui);
    panel->ui = NULL;
    panel->built = 0;
}

void
Editor_PanelSetVisible(
    struct Editor_Panel* panel,
    struct ToriRSChrome* ui,
    int visible)
{
    assert(panel);
    assert(ui);
    (void)ui;

    if( !panel->built )
        return;
    panel->visible = visible ? 1 : 0;
    Editor_UiSetVisible(panel->ui, panel->visible);
}

void
Editor_PanelTick(
    struct Editor_Panel* panel,
    struct App* app)
{
    assert(panel);
    assert(app);

    if( !panel->built || !app->map_editor )
        return;
    /* The session can arrive after Init (app.c sets it); so can the editor. */
    panel->ui->editor = app->map_editor->session;
    if( !panel->visible )
    {
        /* A viewer (or this window with its panels closed) still frames its
         * window in every picker. */
        Editor_UiPublishView(panel->ui);
        return;
    }
    /* The split's physical keys only while a split is attached: they are fed
     * by the split alone (app_render.c), and read without one they said
     * Shift was up and overwrote the hotkey frame's own answer
     * (app_editor_hotkeys.c) before this tick's events drained -- a
     * Shift+middle-drag over the Preview orbited instead of panning. */
    if( app->world_views.split.attached )
        panel->ui->shift_held = app->world_views.split.physical_input.key_held[TORIRSK_SHIFT] != 0;
    /* A viewer that pressed "Open panels" shares the frame's one activation
     * between its thin toolbar and the panels: the toolbar is offered it
     * first, and what it does not claim goes back for the registry. */
    {
        int const activated = ToriRSChrome_TakeActivated(panel->ui->chrome);
        if( activated >= 0 && !EditorView_AppActivate(app, activated) )
            panel->ui->chrome->activated = activated;
    }
    Editor_UiTick(panel->ui);
    /* The server said which tree it serves (FACT_WORLD, a frame or two
     * after the session opens): the panels' file paths are that tree's from
     * here on. */
    if( panel->ui->revconfig.known && panel->ui->revconfig.content[0]
        && (!panel->content_paths_set || panel->content_paths_serial != panel->ui->revconfig.serial) )
    {
        panel->content_paths_set = 1;
        panel->content_paths_serial = panel->ui->revconfig.serial;
        if( strcmp(panel->content_paths_root, panel->ui->revconfig.content) != 0 )
        {
            snprintf(panel->content_paths_root, sizeof(panel->content_paths_root), "%s",
                panel->ui->revconfig.content);
            panel_set_content_paths(panel, app, panel->content_paths_root);
            Editor_UiLog(panel->ui, "editor: script paths are revconfig %s's: %s", panel->ui->revconfig.name,
                panel->content_paths_root);
        }
    }
}

enum Editor_Tool
Editor_PanelTool(const struct Editor_Panel* panel)
{
    assert(panel);
    if( !panel->ui )
        return EDITOR_TOOL_SELECT;
    return panel->ui->tools.tool;
}

/* ---- the latch -------------------------------------------------------------- */

void
Editor_PanelSelectTerrain(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    int world_x;
    int world_z;

    assert(panel);
    assert(app);

    /* An armed spawn move takes this window's own click (not a relayed
     * selection): the Spawns panel re-tiles its selection there. */
    if( !panel->applying_shared_state && panel->ui && Editor_Spawns_MoveArmed(panel->ui)
        && panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
    {
        (void)Editor_Spawns_MoveTo(panel->ui, world_x, world_z, level);
        return;
    }

    panel->sel_kind = EDITOR_SELECTION_TERRAIN;
    panel->sel_scene_x = scene_x;
    panel->sel_scene_z = scene_z;
    panel->sel_level = level;
    panel->sel_element_id = -1;
    panel->sel_loc_id = -1;
    if( panel->ui )
    {
        panel->ui->tools.loc_count = 0;
        if( panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        {
            panel->ui->tools.tile_valid = 1;
            panel->ui->tools.tile_x = world_x;
            panel->ui->tools.tile_z = world_z;
            panel->ui->tools.tile_level = level;
        }
        else if( !app->world )
        {
            /* A controller with no world stores the absolute tile it was
             * told (Editor_PanelApplySharedState passes it through). */
            panel->ui->tools.tile_valid = 1;
            panel->ui->tools.tile_x = scene_x;
            panel->ui->tools.tile_z = scene_z;
            panel->ui->tools.tile_level = level;
        }
    }
    panel_publish_selection(panel, app);
}

/** The loc under a scene tile as a document ref; `shape` -1 is any layer. */
static int
panel_loc_ref_at(
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    int shape,
    struct Editor_LocRef* out)
{
    struct WorldEntity_Scenery* scenery;
    int world_x;
    int world_z;
    int idx;

    if( !app->world || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    idx = World_SceneryFindAt(app->world, scene_x, scene_z, level, shape);
    if( idx < 0 )
        return 0;
    scenery = World_EntityPoolGet(&app->world->entities.scenery, idx);
    if( !scenery )
        return 0;
    Editor_LocRefAt(out, world_x, world_z, level, scenery->shape, scenery->loc_id, scenery->angle & 3);
    return 1;
}

/**
 * The loc the pointer is ON: the front-most scenery model the last rendered
 * frame hittested under the pointer, on `level` -- what the user sees and
 * clicks. A Delete or Rotate click on a tree's canopy names the tree, not
 * whatever loc is filed first on the terrain tile behind it (a flower patch
 * under the tree's corner, which was being deleted while the tree stayed).
 *
 * Ground decor (shape 22) is flat on the floor and its hit box reaches out
 * from under anything standing over it, so it is taken only when no other
 * model is under the pointer. With no model at all, the first loc on the
 * hovered tile.
 */
static int
panel_loc_ref_pointed(
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    struct Editor_LocRef* out)
{
    struct World_PickSet const* picks;
    struct WorldEntity_Scenery* best = NULL;

    if( !app->world )
        return 0;
    picks = &app->world_views.frame->world_pickset;
    if( picks->mouse_valid && picks->mouse_x == app->world_views.frame->world_mouse_x
        && picks->mouse_y == app->world_views.frame->world_mouse_y )
    {
        /* Hits arrive back to front: the last is nearest. */
        for( int i = picks->count - 1; i >= 0; i-- )
        {
            struct World_Picked const* hit = &picks->items[i];
            struct WorldEntity_Scenery* scenery;
            if( hit->type != WORLD_PICK_SCENERY || hit->view_id != 0 )
                continue;
            scenery = SceneryElement_Get(app->world, hit->element_id);
            if( !scenery || scenery->grid_position.level != level )
                continue;
            if( scenery->shape != RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
            {
                best = scenery;
                break;
            }
            if( !best )
                best = scenery;
        }
    }
    if( best )
    {
        int world_x;
        int world_z;
        if( panel_scene_to_world(app, best->grid_position.x, best->grid_position.z, &world_x, &world_z) )
        {
            Editor_LocRefAt(out, world_x, world_z, level, best->shape, best->loc_id, best->angle & 3);
            return 1;
        }
    }
    return panel_loc_ref_at(app, scene_x, scene_z, level, -1, out);
}

int
Editor_PanelPointedLoc(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    struct Editor_LocRef* out)
{
    assert(panel);
    assert(app);
    assert(out);
    (void)panel;
    return panel_loc_ref_pointed(app, scene_x, scene_z, level, out);
}

void
Editor_PanelSelectLoc(
    struct Editor_Panel* panel,
    struct App* app,
    int element_id)
{
    struct WorldEntity_Scenery* scenery;
    struct Editor_LocRef ref;
    int world_x;
    int world_z;

    assert(panel);
    assert(app);

    if( !app->world || !panel->ui )
        return;
    scenery = SceneryElement_Get(app->world, element_id);
    if( !scenery )
        return;
    if( !panel_scene_to_world(app, scenery->grid_position.x, scenery->grid_position.z, &world_x, &world_z) )
        return;
    Editor_LocRefAt(
        &ref, world_x, world_z, scenery->grid_position.level, scenery->shape, scenery->loc_id,
        scenery->angle & 3);
    if( panel->ui->shift_held )
        (void)Editor_UiToggleLoc(panel->ui, &ref);
    else
        Editor_UiSelectLoc(panel->ui, &ref);
    panel_sync_primary(panel, app);
    if( panel->ui->tools.loc_count > 0 && panel->sel_loc_id == scenery->loc_id )
        panel->sel_element_id = element_id;
    /* The Catalog is left alone: its Find text and its pick are the user's
     * (2026-11-09: selecting a crate used to type "366" into Find and make the
     * crate the pick, so the next Place put down the wrong thing). The
     * Preview names the selection by its own rule (Editor_Preview_Subject);
     * "Pick from world" (Editor_Catalog_PickFromWorld) is the explicit way to
     * make a placed loc the pick. */
}

void
Editor_PanelClearSelection(
    struct Editor_Panel* panel,
    struct App* app)
{
    assert(panel);
    assert(app);

    panel->sel_kind = EDITOR_SELECTION_NONE;
    panel->sel_element_id = -1;
    panel->sel_loc_id = -1;
    if( panel->ui )
    {
        panel->ui->tools.loc_count = 0;
        panel->ui->tools.tile_valid = 0;
    }
    panel_publish_selection(panel, app);
}

int
Editor_PanelEditLevel(
    struct Editor_Panel const* panel,
    struct App const* app)
{
    int hover_level;

    assert(panel);
    assert(app);
    hover_level = app->world ? app->world_views.frame->world_hover_tile_level : 0;
    if( !panel->ui )
        return hover_level;
    return edp_level_click(panel->ui, hover_level);
}

int
Editor_PanelHoverTile(
    struct Editor_Panel const* panel,
    struct App const* app,
    int* out_scene_x,
    int* out_scene_z)
{
    assert(panel);
    assert(app);
    assert(out_scene_x);
    assert(out_scene_z);
    if( !app->world )
        return 0;
    if( panel->ui && panel->ui->tools.edit_level >= 0 )
    {
        if( !panel->pin_hover_valid || panel->pin_hover_level != panel->ui->tools.edit_level )
            return 0;
        *out_scene_x = panel->pin_hover_x;
        *out_scene_z = panel->pin_hover_z;
        return 1;
    }
    if( app->world_views.frame->world_hover_tile_x < 0 || app->world_views.frame->world_hover_tile_z < 0 )
        return 0;
    *out_scene_x = app->world_views.frame->world_hover_tile_x;
    *out_scene_z = app->world_views.frame->world_hover_tile_z;
    return 1;
}

uint8_t
Editor_PanelVisLevelMask(struct Editor_Panel const* panel)
{
    int level;

    assert(panel);
    if( !panel->ui || panel->ui->tools.vis_level < 0 )
        return 0;
    level = panel->ui->tools.vis_level;
    if( panel->ui->tools.vis_solo )
        return (uint8_t)(1u << level);
    /* Cumulative, as the game's view floor builds it: VIS_BELOW tiles read
     * right only against levels 0..cap. */
    return (uint8_t)((1u << (level + 1)) - 1);
}

void
Editor_PanelGhostSpec(
    struct Editor_Panel* panel,
    struct App* app,
    int* out_shape,
    int* out_angle)
{
    assert(panel);
    assert(app);
    assert(out_shape);
    assert(out_angle);
    *out_shape = panel->ui ? panel->ui->tools.place_shape : 10;
    *out_angle = panel->ui ? panel->ui->tools.place_rotation & 3 : 0;
    if( panel->ui )
    {
        /* What the click would place there: with Fit walls to neighbours on,
         * the wall shape and rotation that joins the line. */
        int scene_x;
        int scene_z;
        int world_x;
        int world_z;
        if( Editor_PanelHoverTile(panel, app, &scene_x, &scene_z)
            && panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
            edp_place_pose_at(
                panel->ui, world_x, world_z, Editor_PanelEditLevel(panel, app), out_shape, out_angle);
    }
}

/* ---- world actions ---------------------------------------------------------- */

int
Editor_PanelPlaceLocAt(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct EditorUi* ui;
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    ui = panel->ui;
    if( !ui || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    /* A stamp armed from the Stamps list drops whole, whatever the pick
     * (edpanel_ops_stamps.h): the click and Space both land here. */
    if( edp_stamp_armed(ui) )
        return edp_stamp_drop(ui, world_x, world_z, level);
    if( ui->tools.pick_kind == 1 || ui->tools.pick_kind == 2 )
        return Editor_Locs_PlaceSpawn(ui, world_x, world_z, level);
    if( ui->tools.pick_kind != 0 )
    {
        Editor_UiStatus(ui, "Place refused: pick a loc in the catalog first");
        return 0;
    }
    {
        int shape;
        int rotation;
        edp_place_pose_at(ui, world_x, world_z, level, &shape, &rotation);
        return edp_locs_place(ui, ui->tools.pick_id, shape, rotation, world_x, world_z, level);
    }
}

int
Editor_PanelDeleteLocAt(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct Editor_LocRef ref;
    struct Editor_Cmd command;
    struct Editor_LocOpResult result;

    assert(panel);
    assert(app);
    if( !panel->ui || !app->map_editor || !panel_loc_ref_pointed(app, scene_x, scene_z, level, &ref) )
        return 0;
    if( !Editor_LocOpsDelete(&app->map_editor->session->doc, &ref, 1, &command, 1, &result) )
        return 0;
    if( !edp_apply(panel->ui, &command, 1, "delete loc") )
        return 0;
    edp_locs_say_deleted(panel->ui, &ref, 1);
    return 1;
}

int
Editor_PanelClearLocsAt(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct Editor_LocRef ref;
    struct Editor_Square* square;
    struct Editor_Cmd commands[16];
    int count = 0;

    assert(panel);
    assert(app);
    if( !panel->ui || !app->map_editor )
        return 0;
    if( !panel_scene_to_world(app, scene_x, scene_z, &ref.x, &ref.z) )
        return 0;
    Editor_LocRefAt(&ref, ref.x, ref.z, level, 0, -1, 0);
    square = Editor_DocFindSquare(&app->map_editor->session->doc, ref.map_x, ref.map_z);
    if( !square || !square->loaded )
        return 0;
    /* Every layer on the tile, from the document: one undo step. */
    for( int i = 0; i < square->loc_count && count < 16; i++ )
    {
        const struct Editor_Loc* loc = &square->locs[i];
        if( loc->level != level || loc->x != ref.x || loc->z != ref.z )
            continue;
        Editor_CmdInitSquare(&commands[count], EDITOR_CMD_LOC, ref.map_x, ref.map_z);
        commands[count].has_before = 1;
        commands[count].u.loc.before = *loc;
        count++;
    }
    return edp_apply(panel->ui, commands, count, "clear tile locs");
}

int
Editor_PanelDeleteSelection(
    struct Editor_Panel* panel,
    struct App* app)
{
    assert(panel);
    assert(app);
    (void)app;
    if( !panel->ui )
        return 0;
    return edp_locs_delete(panel->ui) > 0;
}

int
Editor_PanelDeleteLocByElement(
    struct Editor_Panel* panel,
    struct App* app,
    int element_id)
{
    struct WorldEntity_Scenery* scenery;
    struct Editor_LocRef ref;
    struct Editor_Cmd command;
    struct Editor_LocOpResult result;
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    if( !panel->ui || !app->world || !app->map_editor )
        return 0;
    scenery = SceneryElement_Get(app->world, element_id);
    if( !scenery )
        return 0;
    if( !panel_scene_to_world(app, scenery->grid_position.x, scenery->grid_position.z, &world_x, &world_z) )
        return 0;
    Editor_LocRefAt(&ref, world_x, world_z, scenery->grid_position.level, scenery->shape, scenery->loc_id,
        scenery->angle & 3);
    if( !Editor_LocOpsDelete(&app->map_editor->session->doc, &ref, 1, &command, 1, &result) )
    {
        Editor_UiStatus(panel->ui, "Delete refused: that loc is not in an open square");
        return 0;
    }
    if( !edp_apply(panel->ui, &command, 1, "delete loc") )
        return 0;
    if( Editor_UiFindLoc(panel->ui, &ref) >= 0 )
    {
        (void)Editor_UiToggleLoc(panel->ui, &ref);
        panel_sync_primary(panel, app);
    }
    return 1;
}

int
Editor_PanelRecordLocEdit(
    struct Editor_Panel* panel,
    struct App* app,
    int from_scene_x,
    int from_scene_z,
    int level,
    int loc_id,
    int shape,
    int from_angle,
    int to_scene_x,
    int to_scene_z,
    int to_angle)
{
    struct Editor_LocRef ref;
    struct Editor_Cmd commands[2];
    struct Editor_LocOpResult result;
    int from_x;
    int from_z;
    int to_x;
    int to_z;
    int count;

    assert(panel);
    assert(app);
    if( !panel->ui || !app->map_editor )
        return 0;
    if( !panel_scene_to_world(app, from_scene_x, from_scene_z, &from_x, &from_z)
        || !panel_scene_to_world(app, to_scene_x, to_scene_z, &to_x, &to_z) )
        return 0;
    Editor_LocRefAt(&ref, from_x, from_z, level, shape, loc_id, from_angle & 3);
    if( to_x != from_x || to_z != from_z )
        count = Editor_LocOpsNudge(&app->map_editor->session->doc, &ref, 1, to_x - from_x, to_z - from_z, commands, 2, &result);
    else
        count = Editor_LocOpsRotate(
            &app->map_editor->session->doc, &ref, 1, (to_angle - from_angle) & 3, commands, 2, &result);
    return edp_apply(panel->ui, commands, count, "loc edit") > 0;
}

/** The Scatter set: the distinct ids of two or more selected locs, else the
 *  catalog's loc pick, else the one selected loc; each with its record's
 *  size and first shape (one tile and a centrepiece until the record is
 *  resident). */
static void
panel_scatter_set(
    struct EditorUi* ui,
    struct Editor_ScatterSet* set)
{
    /* A set is a selection made on purpose: two locs or more. One selected
     * loc is most often the last thing placed, and with it first a tree
     * picked for the yard scattered the chair placed before it (2026-11-11):
     * the catalog's pick comes before a selection of one. */
    int const from_selection = ui->tools.loc_count >= 2 || ui->tools.pick_kind != 0 || ui->tools.pick_id < 0;

    set->count = 0;
    for( int i = 0; from_selection && i < ui->tools.loc_count && set->count < EDITOR_SCATTER_SET_MAX; i++ )
    {
        int const id = ui->tools.locs[i].loc_id;
        int seen = 0;
        if( id < 0 )
            continue;
        for( int k = 0; k < set->count; k++ )
            if( set->loc_id[k] == id )
                seen = 1;
        if( !seen )
            set->loc_id[set->count++] = id;
    }
    if( set->count == 0 && ui->tools.pick_kind == 0 && ui->tools.pick_id >= 0 )
        set->loc_id[set->count++] = ui->tools.pick_id;
    for( int k = 0; k < set->count; k++ )
    {
        struct ToriRS_Location* cfg = NULL;
        set->shape[k] = 10;
        set->size_x[k] = 1;
        set->size_z[k] = 1;
        if( ui->app_services.loc_record )
            cfg = ui->app_services.loc_record(ui->app_services.user_data, set->loc_id[k]);
        if( !cfg )
        {
            if( ui->app_services.loc_request )
                ui->app_services.loc_request(ui->app_services.user_data, set->loc_id[k]);
            continue;
        }
        set->shape[k] = Editor_LocShapeFirst(Editor_LocShapeMask(cfg));
        set->size_x[k] = cfg->size_x > 0 ? cfg->size_x : 1;
        set->size_z[k] = cfg->size_z > 0 ? cfg->size_z : 1;
    }
}

/** The Roughen stroke in hand: what it has pushed each tile, so the stroke
 *  lays its relief once however many times the brush crosses a tile. One
 *  pointer, one stroke at a time. */
static struct Editor_RoughenStroke* g_roughen_stroke;

/* Made zeroed (count 0: the next dab begins a stroke) on the first Roughen
 * dab and kept: ~96 KB no process pays for until it roughens. */
static struct Editor_RoughenStroke*
roughen_stroke(void)
{
    if( !g_roughen_stroke )
    {
        g_roughen_stroke = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*g_roughen_stroke));
        assert(g_roughen_stroke);
    }
    return g_roughen_stroke;
}

int
Editor_PanelApplyToolAt(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct EditorUi* ui;
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    ui = panel->ui;
    if( !ui || !app->map_editor || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;

    if( ui->tools.tool == EDITOR_TOOL_SCATTER )
    {
        int capacity;
        struct Editor_Cmd* commands = edp_scratch(&capacity);
        struct Editor_ScatterOp op;
        int count;

        memset(&op, 0, sizeof(op));
        op.world_x = world_x;
        op.world_z = world_z;
        op.level = level < 0 ? 0 : level > 3 ? 3 : level;
        op.brush = ui->tools.brush;
        op.density = ui->tools.scatter_density < 1 ? 1 : ui->tools.scatter_density > 100 ? 100 : ui->tools.scatter_density;
        op.rotate = ui->tools.scatter_rotate;
        op.bare = ui->tools.scatter_bare;
        op.seed = ui->tools.scatter_seed;
        op.erase = panel->scatter_erase;
        panel_scatter_set(ui, &op.set);
        if( op.set.count == 0 )
        {
            Editor_UiStatus(ui, "Scatter refused: select locs to scatter, or pick one in the catalog");
            return 0;
        }
        count = Editor_ScatterCommands(&app->map_editor->session->doc, &op, commands, capacity);
        if( count == 0 && !Editor_DocFindSquare(&app->map_editor->session->doc, world_x / 64, world_z / 64) )
            Editor_UiLog(ui, "editor: m%d_%d is not open in the editor", world_x / 64, world_z / 64);
        return edp_apply(ui, commands, count, op.erase ? "scatter erase" : "scatter");
    }
    if( ui->tools.tool == EDITOR_TOOL_PLATEAU )
    {
        int capacity;
        struct Editor_Cmd* commands = edp_scratch(&capacity);
        int const l = level < 0 ? 0 : level > 3 ? 3 : level;
        int count;

        /* The top is the height of the tile the stroke began on, held over
         * the drag as Flatten holds its target. */
        if( !ui->tools.flatten_valid
            && Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, l, &ui->tools.flatten_height) )
            ui->tools.flatten_valid = 1;
        if( !ui->tools.flatten_valid )
        {
            Editor_UiLog(ui, "editor: m%d_%d is not open in the editor", world_x / 64, world_z / 64);
            return 0;
        }
        count = Editor_PlateauBrushCommands(&app->map_editor->session->doc, l, ui->tools.flatten_height, ui->tools.plateau_skirt,
            &ui->tools.brush, world_x, world_z, commands, capacity);
        return edp_apply(ui, commands, count, "plateau");
    }
    if( Editor_ToolIsBrush(ui->tools.tool) )
    {
        int capacity;
        struct Editor_Cmd* commands = edp_scratch(&capacity);
        struct Editor_BrushOp op;
        int count;

        memset(&op, 0, sizeof(op));
        op.noise_seed = ui->tools.noise_seed;
        op.noise_scale = ui->tools.noise_scale;
        op.noise_detail = ui->tools.noise_detail;
        if( ui->tools.tool == EDITOR_TOOL_NOISE )
        {
            /* One stroke lays the relief once: the stroke remembers what it
             * pushed each tile (edpanel_ops.h Editor_RoughenStroke). Every
             * stroke draws from a seed of its own (the press moves it on),
             * so a new seed is a new stroke. */
            if( roughen_stroke()->seed != op.noise_seed || roughen_stroke()->count == 0 )
                Editor_RoughenStrokeBegin(roughen_stroke(), op.noise_seed);
            op.noise_stroke = roughen_stroke();
        }
        op.paint_mix = ui->tools.paint_mix;
        op.tool = ui->tools.tool;
        op.world_x = world_x;
        op.world_z = world_z;
        op.level = level < 0 ? 0 : level > 3 ? 3 : level;
        op.brush = ui->tools.brush;
        if( ui->tools.tool == EDITOR_TOOL_FLATTEN )
        {
            if( !ui->tools.flatten_valid
                && Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, op.level, &ui->tools.flatten_height) )
                ui->tools.flatten_valid = 1;
            if( !ui->tools.flatten_valid )
                return 0;
            op.flatten_height = ui->tools.flatten_height;
        }
        /* Height pulls toward its grid. A press with no grid set yet sets it
         * one Step above the ground the press landed on (below it, in "lower
         * only"), so the first drag of a first-time user makes a mound and
         * the bar says what the grid is. It used to set the grid AT that
         * ground: the drag then pulled flat ground to its own height, moved
         * nothing, and the brush looked broken until Ctrl+wheel was found
         * (T9, 2026-11-09; again on 2026-11-11). */
        if( ui->tools.tool == EDITOR_TOOL_HEIGHT )
        {
            if( !ui->tools.height_valid )
            {
                int const step = ui->tools.brush.step * EDITOR_HEIGHT_UNIT;
                int const lower = ui->tools.height_mode == EDITOR_HEIGHT_MODE_LOWER;
                int ground = 0;

                if( !Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, op.level, &ground) )
                    return 0;
                /* Heights grow downward: up is less. */
                Editor_UiSetHeightTarget(ui, lower ? ground + step : ground - step);
                if( lower && ground >= 0 )
                    Editor_UiStatus(ui, "Height: this ground is at 0, the lowest it goes; raise the land around it");
                else
                    Editor_UiStatus(ui, "Height: grid set one Step (%d) %s this ground; Ctrl+wheel moves it", step,
                        lower ? "below" : "above");
            }
            op.height_target = ui->tools.height_target;
            op.height_mode = ui->tools.height_mode;
        }
        op.underlay_id = ui->tools.underlay_id;
        op.overlay_id = ui->tools.overlay_id;
        op.overlay_none = ui->tools.overlay_none;
        op.overlay_shape = ui->tools.overlay_shape;
        op.overlay_rotation = ui->tools.overlay_rotation;
        op.flags_value = ui->tools.flags_value;
        count = Editor_BrushCommands(&app->map_editor->session->doc, &op, commands, capacity);
        if( count == 0 && !Editor_DocFindSquare(&app->map_editor->session->doc, world_x / 64, world_z / 64) )
            Editor_UiLog(ui, "editor: m%d_%d is not open in the editor", world_x / 64, world_z / 64);
        {
            int const applied = edp_apply(ui, commands, count, Editor_ToolName(ui->tools.tool));
            /* What the stroke has now pushed: only when the authority took
             * the edit (a refused one moved nothing). */
            if( op.tool == EDITOR_TOOL_NOISE && applied > 0 )
                Editor_RoughenStrokeNote(roughen_stroke(), &op, commands, count);
            return applied;
        }
    }

    /* An armed spawn move takes the click whatever tool is up. */
    if( Editor_Spawns_MoveArmed(ui) )
        return Editor_Spawns_MoveTo(ui, world_x, world_z, level);

    switch( ui->tools.tool )
    {
    case EDITOR_TOOL_LOC_PLACE:
        return Editor_PanelPlaceLocAt(panel, app, scene_x, scene_z, level);
    case EDITOR_TOOL_LOC_MOVE:
        return edp_locs_move_to(ui, world_x, world_z);
    case EDITOR_TOOL_LOC_ROTATE:
    case EDITOR_TOOL_LOC_DELETE:
    {
        struct Editor_LocRef ref;
        if( !panel_loc_ref_pointed(app, scene_x, scene_z, level, &ref) )
        {
            Editor_UiStatus(
                ui, "%s refused: no loc on that tile", ui->tools.tool == EDITOR_TOOL_LOC_ROTATE ? "Rotate" : "Delete");
            return 0;
        }
        Editor_UiSelectLoc(ui, &ref);
        panel_sync_primary(panel, app);
        return ui->tools.tool == EDITOR_TOOL_LOC_ROTATE ? edp_locs_rotate(ui) : edp_locs_delete(ui);
    }
    default:
        return 0;
    }
}

int
Editor_PanelHeightWheel(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    int notches,
    int move_ground)
{
    struct EditorUi* ui;
    int world_x;
    int world_z;
    int const l = level < 0 ? 0 : level > 3 ? 3 : level;

    assert(panel);
    assert(app);
    assert(notches != 0);
    ui = panel->ui;
    if( !ui || !app->map_editor || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    /* The first notch starts the grid on the ground under the pointer. */
    if( !ui->tools.height_valid )
    {
        if( !Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, l, &ui->tools.height_target) )
        {
            Editor_UiStatus(ui, "Height refused: m%d_%d is not open", world_x / 64, world_z / 64);
            return 0;
        }
        ui->tools.height_valid = 1;
    }
    Editor_UiSetHeightTarget(ui, ui->tools.height_target - notches * ui->tools.brush.step * EDITOR_HEIGHT_UNIT);
    if( !move_ground )
        return 1;
    {
        int capacity;
        struct Editor_Cmd* commands = edp_scratch(&capacity);
        struct Editor_BrushOp op;

        /* The ground follows the grid all the way at the centre, the
         * falloff's share of it toward the rim: a notch is a mound. */
        memset(&op, 0, sizeof(op));
        op.tool = EDITOR_TOOL_HEIGHT;
        op.world_x = world_x;
        op.world_z = world_z;
        op.level = l;
        op.brush = ui->tools.brush;
        op.brush.strength = 100;
        op.height_target = ui->tools.height_target;
        op.height_mode = ui->tools.height_mode;
        (void)edp_apply(ui, commands, Editor_BrushCommands(&app->map_editor->session->doc, &op, commands, capacity), "Height");
        return 1;
    }
}

int
Editor_PanelHeightPick(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    struct EditorUi* ui;
    int world_x;
    int world_z;
    int height;

    assert(panel);
    assert(app);
    ui = panel->ui;
    if( !ui || !app->map_editor || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    if( !Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, level < 0 ? 0 : level > 3 ? 3 : level, &height) )
    {
        Editor_UiStatus(ui, "Height pick refused: m%d_%d is not open", world_x / 64, world_z / 64);
        return 0;
    }
    ui->tools.height_valid = 1;
    Editor_UiSetHeightTarget(ui, height);
    return 1;
}

int
Editor_PanelApplyToSelection(
    struct Editor_Panel* panel,
    struct App* app)
{
    int scene_x;
    int scene_z;

    assert(panel);
    assert(app);
    if( !panel->ui )
        return 0;
    if( !Editor_ToolIsBrush(panel->ui->tools.tool) || !panel->ui->tools.tile_valid )
    {
        Editor_UiLog(panel->ui, "editor: latch a tile and arm a brush; E applies it there");
        return 0;
    }
    if( !panel_world_to_scene(app, panel->ui->tools.tile_x, panel->ui->tools.tile_z, &scene_x, &scene_z) )
        return 0;
    panel->ui->tools.flatten_valid = 0;
    return Editor_PanelApplyToolAt(panel, app, scene_x, scene_z, panel->ui->tools.tile_level);
}

/* ---- the Path tool ------------------------------------------------------------- */

void
Editor_PanelPathParams(
    const struct EditorUi* ui,
    struct Editor_PathParams* out)
{
    assert(ui);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->style = ui->tools.path_style >= 0 && ui->tools.path_style < EDITOR_PATH_STYLE_COUNT
                     ? (enum Editor_PathStyle)ui->tools.path_style
                     : EDITOR_PATH_DIRT;
    out->width = ui->tools.path_width_halves / 2.0;
    if( out->width < 0.5 )
        out->width = 0.5;
    if( out->width > EDITOR_PATH_WIDTH_MAX )
        out->width = EDITOR_PATH_WIDTH_MAX;
    out->roughness = ui->tools.path_roughness / 100.0;
    out->seed = ui->tools.path_seed;
}

int
Editor_PanelPathHeightPick(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    int world_x;
    int world_z;
    int here;

    assert(panel);
    assert(app);
    if( !panel->ui || !app->map_editor || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    level = level < 0 ? 0 : level > 3 ? 3 : level;
    if( !Editor_OpsDerivedHeight(&app->map_editor->session->doc, world_x, world_z, level, &here) )
    {
        Editor_UiStatus(panel->ui, "Path: that square is not open here; no height to pick");
        return 0;
    }
    /* Derived heights grow down; the panel counts units up from zero. */
    panel->ui->tools.path_height_units = here > 0 ? 0 : (-here + EDITOR_HEIGHT_UNIT / 2) / EDITOR_HEIGHT_UNIT;
    panel->ui->tools.path_height_mode = EDITOR_PATH_HEIGHT_SET;
    Editor_UiStatus(panel->ui, "Path: the next path sets the ground to %d (the clicked tile's)",
        panel->ui->tools.path_height_units);
    return 1;
}

/* One tile onto the drag; the tiles between it and the last one too, so a
 * pointer that skipped tiles between frames leaves no gap (a Bresenham line). */
static int
panel_path_add(
    struct Editor_Panel* panel,
    int world_x,
    int world_z)
{
    int x;
    int z;
    int dx;
    int dz;
    int sx;
    int sz;
    int err;
    int added = 0;

    if( panel->path.count == 0 )
    {
        panel->path.xs[0] = world_x;
        panel->path.zs[0] = world_z;
        panel->path.count = 1;
        return 1;
    }
    x = panel->path.xs[panel->path.count - 1];
    z = panel->path.zs[panel->path.count - 1];
    dx = abs(world_x - x);
    dz = -abs(world_z - z);
    sx = x < world_x ? 1 : -1;
    sz = z < world_z ? 1 : -1;
    err = dx + dz;
    while( (x != world_x || z != world_z) && panel->path.count < EDITOR_PATH_POINTS_MAX )
    {
        int const e2 = 2 * err;
        if( e2 >= dz )
        {
            err += dz;
            x += sx;
        }
        if( e2 <= dx )
        {
            err += dx;
            z += sz;
        }
        panel->path.xs[panel->path.count] = x;
        panel->path.zs[panel->path.count] = z;
        panel->path.count++;
        added = 1;
    }
    return added;
}

int
Editor_PanelPathBegin(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    if( !panel->ui || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    panel->path.active = 1;
    panel->path.level = level < 0 ? 0 : level > 3 ? 3 : level;
    panel->path.count = 0;
    (void)panel_path_add(panel, world_x, world_z);
    return 1;
}

int
Editor_PanelPathTo(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z)
{
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    if( !panel->path.active || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    if( panel->path.count == EDITOR_PATH_POINTS_MAX )
    {
        Editor_UiStatus(panel->ui, "Path: %d tiles is as long as one drag lays; release, then drag on",
            EDITOR_PATH_POINTS_MAX);
        return 0;
    }
    return panel_path_add(panel, world_x, world_z);
}

int
Editor_PanelPathPreview(
    const struct Editor_Panel* panel,
    struct Editor_PathTile* out,
    int max)
{
    struct Editor_PathParams params;

    assert(panel);
    assert(out);
    if( !panel->path.active || !panel->ui || panel->path.count == 0 )
        return 0;
    Editor_PanelPathParams(panel->ui, &params);
    return Editor_PathPlan(&params, panel->path.xs, panel->path.zs, panel->path.count, NULL, NULL, out, max);
}

int
Editor_PanelPathEnd(
    struct Editor_Panel* panel,
    struct App* app)
{
    struct EditorUi* ui;
    struct Editor_PathParams params;
    struct Editor_Cmd* commands;
    char auto_name[EDITOR_PALETTE_DESCRIBE_MAX];
    int auto_id;
    int capacity;
    int closed = 0;
    int count;
    int applied;

    assert(panel);
    assert(app);
    ui = panel->ui;
    if( !panel->path.active )
        return 0;
    panel->path.active = 0;
    if( !ui || !app->map_editor )
        return 0;
    /* No overlay picked: the common floor of the path's style, said below.
     * Only a cache with no such floor (or one still loading it) refuses. */
    auto_id = Editor_Palette_PathOverlay(ui, ui->tools.path_style >= 0 && ui->tools.path_style < EDITOR_PATH_STYLE_COUNT
                                                 ? ui->tools.path_style
                                                 : EDITOR_PATH_DIRT,
        auto_name, sizeof(auto_name));
    if( auto_id < 0 )
    {
        Editor_UiStatus(ui, "Path refused: no overlay is picked and this cache's usual floor for the style is not "
                            "loaded; pick the path's overlay in the Palette");
        return 0;
    }
    Editor_PanelPathParams(ui, &params);
    commands = edp_scratch(&capacity);
    count = Editor_PathCommands(&app->map_editor->session->doc, panel->path.level, &params, ui->tools.overlay_id, panel->path.xs,
        panel->path.zs, panel->path.count, commands, capacity, &closed);
    /* The ground under it, in the same undo step: a tile both painted and
     * lifted is one command. */
    if( ui->tools.path_height_mode > EDITOR_PATH_HEIGHT_OFF
        && ui->tools.path_height_mode < EDITOR_PATH_HEIGHT_MODE_COUNT )
        count = Editor_PathHeightCommands(&app->map_editor->session->doc, panel->path.level, &params,
            (enum Editor_PathHeightMode)ui->tools.path_height_mode, ui->tools.path_height_units, panel->path.xs,
            panel->path.zs, panel->path.count, commands, count, capacity, &closed);
    applied = edp_apply(ui, commands, count, Editor_ToolName(EDITOR_TOOL_PAINT_PATH));
    if( closed > 0 )
        Editor_UiStatus(ui, "Path: %d tile%s in squares not open here were left out", closed, closed == 1 ? "" : "s");
    else if( count == 0 )
        Editor_UiStatus(ui, "Path: nothing to change (the tiles already carry it)");
    else
    {
        char laid[EDITOR_PALETTE_DESCRIBE_MAX];

        /* What it laid, by name: the pick is in another tab. */
        Editor_Palette_Describe(ui, 1, ui->tools.overlay_id, laid, sizeof(laid));
        Editor_UiStatus(ui, "Path: %d tile%s laid, %s %d.%d wide, overlay %s%s%s", applied, applied == 1 ? "" : "s",
            params.style == EDITOR_PATH_PAVED   ? "pavement"
            : params.style == EDITOR_PATH_RIVER ? "river"
                                                : "dirt",
            ui->tools.path_width_halves / 2, ui->tools.path_width_halves % 2 ? 5 : 0, laid,
            auto_id > 0 ? " (none was picked)" : "",
            ui->tools.path_height_mode == EDITOR_PATH_HEIGHT_SET     ? ", the ground set level"
            : ui->tools.path_height_mode == EDITOR_PATH_HEIGHT_LOWER ? ", the ground dug"
            : ui->tools.path_height_mode == EDITOR_PATH_HEIGHT_RAISE ? ", the ground raised"
                                                                     : "");
    }
    /* The next path wanders its own way (the preview drew this seed's). */
    ui->tools.path_seed = ui->tools.path_seed * 1664525u + 1013904223u;
    return applied;
}

/* ---- direct manipulation ------------------------------------------------------ */

int
Editor_PanelRunBegin(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level)
{
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    panel->run.active = 0;
    if( !panel->ui || !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    /* An armed spawn move takes the click (Editor_PanelApplyToolAt). */
    if( Editor_Spawns_MoveArmed(panel->ui) )
        return 0;
    /* So does an armed stamp: its drop is one piece on one tile
     * (Editor_PanelPlaceLocAt), never a run of the pick. */
    if( edp_stamp_armed(panel->ui) )
        return 0;
    return edp_run_begin(panel->ui, &panel->run, world_x, world_z, level);
}

int
Editor_PanelRunTo(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int constrain)
{
    int world_x;
    int world_z;

    assert(panel);
    assert(app);
    assert(panel->ui);
    if( !panel_scene_to_world(app, scene_x, scene_z, &world_x, &world_z) )
        return 0;
    return edp_run_to(panel->ui, &panel->run, world_x, world_z, constrain);
}

int
Editor_PanelRunEnd(
    struct Editor_Panel* panel,
    struct App* app)
{
    assert(panel);
    assert(app);
    assert(panel->ui);
    (void)app;
    return edp_run_end(panel->ui, &panel->run);
}

int
Editor_PanelMarqueeSelect(
    struct Editor_Panel* panel,
    struct App* app,
    enum Editor_LocSelectMode mode)
{
    assert(panel);
    assert(app);
    (void)app;
    if( !panel->ui )
        return 0;
    return edp_select_rect(panel->ui, &panel->ui->tools.rect, mode);
}

int
Editor_PanelSelectPointed(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    enum Editor_LocSelectMode mode)
{
    struct Editor_LocRef ref;

    assert(panel);
    assert(app);
    if( !panel->ui || !panel_loc_ref_pointed(app, scene_x, scene_z, level, &ref) )
        return 0;
    (void)edp_select_refs(panel->ui, &ref, 1, mode, "select");
    return 1;
}

int
Editor_PanelSelectSameAt(
    struct Editor_Panel* panel,
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    enum Editor_LocSelectMode mode)
{
    struct Editor_LocRef ref;

    assert(panel);
    assert(app);
    if( !panel->ui || !panel_loc_ref_pointed(app, scene_x, scene_z, level, &ref) )
        return 0;
    (void)edp_select_same(panel->ui, ref.loc_id, level, mode);
    return 1;
}

/* ---- the selection relay ---------------------------------------------------- */

void
Editor_PanelApplySharedState(
    struct Editor_Panel* panel,
    struct App* app,
    uint32_t key,
    const int32_t* values,
    int count)
{
    assert(panel);
    assert(app);
    assert(values || count == 0);

    if( panel->ui )
        Editor_UiApplyState(panel->ui, key, values, count);
    if( key != TORIRSMAPED_STATE_SELECTION || count < 7 || !panel->ui )
        return;
    if( !Editor_PanelSelectionHeard(panel, values, count) )
        return;

    panel->applying_shared_state = 1;
    if( values[0] == EDITOR_SELECTION_NONE )
    {
        Editor_PanelClearSelection(panel, app);
        panel->applying_shared_state = 0;
        return;
    }

    /* A viewer showing another region keeps its own selection; a controller
     * with no world stores the absolute tile. */
    {
        int scene_x = values[1];
        int scene_z = values[2];

        if( app->world && !panel_world_to_scene(app, values[1], values[2], &scene_x, &scene_z) )
        {
            panel->applying_shared_state = 0;
            return;
        }
        if( values[0] == EDITOR_SELECTION_TERRAIN )
            Editor_PanelSelectTerrain(panel, app, scene_x, scene_z, values[3]);
        else if( values[0] == EDITOR_SELECTION_LOC )
        {
            struct Editor_LocRef ref;
            if( values[1] >= 0 && values[2] >= 0 )
            {
                Editor_LocRefAt(&ref, values[1], values[2], values[3], values[5], values[4], values[6] & 3);
                Editor_UiSelectLoc(panel->ui, &ref);
                panel_sync_primary(panel, app);
            }
        }
        else if( values[0] == EDITOR_SELECTION_NPC || values[0] == EDITOR_SELECTION_OBJ )
        {
            panel->sel_kind = (enum Editor_SelectionKind)values[0];
            panel->sel_scene_x = scene_x;
            panel->sel_scene_z = scene_z;
            panel->sel_level = values[3];
            panel->sel_element_id = -1;
        }
    }
    panel->applying_shared_state = 0;
}
