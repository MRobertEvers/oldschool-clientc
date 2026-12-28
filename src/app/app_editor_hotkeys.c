/*
 * The map editor's hotkeys, the App half (docs/MAPED_HOTKEYS.md "Rules").
 *
 * The ONE place that reads an editor key. Once per frame, ahead of the
 * developer overlay and every manifest debug hotkey:
 *
 *   1. the snapshot: this frame's key edges and held keys off
 *      LibToriRS_Input, and which contexts are live (W the pointer over the
 *      World panel's body, L locs selected, R a rectangle held, S a Spawns
 *      selection with no loc, N no loc);
 *   2. the Hotkeys panel's capture, when it is waiting for a chord: the
 *      frame's keys are its, nothing else sees them;
 *   3. the gates: the editor panel open, no text field, no model view, no
 *      menu drop or minimenu open -- else nothing resolves and nothing is
 *      claimed. A focused list, slider or well is not a text field: the
 *      table resolves under it, less the keys that widget takes for itself
 *      (app_hk_chrome_focus);
 *   4. Editor_HotkeysResolve against ui->hotkeys: the chords that fire, the
 *      held actions that are active (the camera, the click accelerators), and
 *      the keys the table CLAIMS -- bound in a live context, whether or not
 *      they acted -- which the side-apps' CTRL keys then skip
 *      (Ctrl+S saves and never also flies the camera back);
 *   5. dispatch: each fired action through the function its menu row or
 *      button calls (Editor_HotkeyRun, edpanel_hotkeys.c), the App-bound ones
 *      here; a discrete action takes the frame (ToriRS_InputClaimsTakeFrame),
 *      its key is claimed in `input_claims` (claimed again after
 *      app_ui_hotkeys clears the keys), and it is logged as
 *      "editor: <action> (<chord>)".
 *
 * The camera's held flight is read by app_world_camera_keys
 * (app_editor_hotkeys_active), the click accelerators by the world click;
 * they reach the same camera movement and placement functions the debug
 * flight and the tools do.
 *
 * editor_hotkeys.ini rides the App's task queue like the dock layout
 * (task_editor_hotkeys_io.h): read at boot, written when a binding changes,
 * flushed at shutdown from app_map_editor_layout_flush.
 */

#include "app/app_internal.h"
#include "app/app_mapeditor_state.h"
#include "editor/builder/builder_panels.h"
#include "editor/editor_hotkeys.h"
#include "editor/panels/edpanel_common.h"
#include "editor/panels/edpanel_ops.h"
#include "editor/panels/edpanels.h"
#include "editor/task_editor_hotkeys_io.h"
#include "editor/task_editor_recent_io.h"

/* The hotkeys' frame resolution and their two files live in the map editor's
 * state (app_mapeditor_state.h struct MapEditorHotkeysState). */

static void
app_hk_snapshot(
    struct App* app,
    struct EditorUi* ui,
    struct LibToriRS_Input* input,
    struct Editor_HotkeyInput* out)
{
    struct EditorUiRect const world = Editor_UiWorldRect(ui);
    int const mx = input->curr.mouse_x;
    int const my = input->curr.mouse_y;
    struct Editor_HotkeyContextFacts facts;

    memset(out, 0, sizeof(*out));
    out->now_ms = input->curr.time;
    for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
    {
        out->down[k] = LibToriRS_Input_IsKeyDown(input, (enum LibToriRS_KeyCode)k) ? 1 : 0;
        out->held[k] = out->down[k] || LibToriRS_Input_IsKeyHeld(input, (enum LibToriRS_KeyCode)k);
    }
    /* The contexts from the facts, by the one rule set the status bar's hint
     * uses too (Editor_HotkeyContextsFrom); the mask is left on the EditorUi
     * so the hint shows the chords these keys resolve in. */
    memset(&facts, 0, sizeof(facts));
    facts.tool = (int)ui->tools.tool;
    facts.pointer_in_world = Editor_UiWorldShown(ui) && mx >= world.x && my >= world.y && mx < world.x + world.w
                             && my < world.y + world.h && !app_chrome_wants_pointer(app, mx, my);
    facts.loc_count = ui->tools.loc_count;
    facts.spawn_count = Editor_Spawns_SelectionCount(ui);
    facts.loc_pick = ui->tools.pick_kind == 0 && ui->tools.pick_id >= 0;
    facts.rect_valid = ui->tools.rect.valid;
    /* Q: the NPC builder's dialogue graph has the keyboard -- that well
     * only: a palette's, a chip strip's or the picker's GRAPH is not it. */
    facts.graph_focus = Builder_GraphFocused(ui);
    facts.camera_unity = ui->recent.camera_scheme == EDITOR_CAMERA_SCHEME_UNITY;
    out->contexts = Editor_HotkeyContextsFrom(&facts);
    ui->hotkey_contexts = out->contexts;
    ui->hotkey_contexts_valid = 1;
}

/**
 * What the developer chrome's focused widget means for the editor's keys.
 *
 * Returns 1 when it is typed into (a text input, a text area, a colour
 * field, the code editor) or is a plugin's own surface: nothing resolves.
 * Returns 0 otherwise, with `own` (TORIRSK_COUNT bytes) marking the keys the
 * focused widget takes for itself, which the table must not also act on:
 *
 *   a list    Up, Down, Home, End, Enter, Escape (it has no type-to-find);
 *   a slider  Left, Right, Home, End, Escape;
 *   a well    every editing key and the zoom keys (- and =): the square
 *             picker moves with them, and the chrome stops them at any
 *             GRAPH (dbg_ext_key_edit).
 *
 * The gate used to be app_text_input_focused, which counts ANY focused chrome
 * widget as a text field (app_chrome_holds_keyboard: right for the game,
 * whose chat line must not get those keys). A click on a Catalog result row
 * focuses its list, so 0 = Place and every other chord did nothing until
 * the world was clicked (2026-11-09). A list is not a text field.
 */
static int
app_hk_chrome_focus(
    struct App const* app,
    unsigned char* own)
{
    static const int k_list[] = { TORIRSK_UP, TORIRSK_DOWN, TORIRSK_HOME, TORIRSK_END, TORIRSK_RETURN,
        TORIRSK_ESCAPE };
    static const int k_slider[] = { TORIRSK_LEFT, TORIRSK_RIGHT, TORIRSK_HOME, TORIRSK_END, TORIRSK_ESCAPE };
    static const int k_well[] = { TORIRSK_LEFT, TORIRSK_RIGHT, TORIRSK_UP, TORIRSK_DOWN, TORIRSK_HOME, TORIRSK_END,
        TORIRSK_RETURN, TORIRSK_BACKSPACE, TORIRSK_DELETE, TORIRSK_ESCAPE, TORIRSK_MINUS, TORIRSK_EQUALS };
    int const focus = app->dev_overlay->ui.focus;
    const int* keys;
    int count;
    int kind;

    memset(own, 0, TORIRSK_COUNT);
    if( focus < 0 || focus >= app->dev_overlay->ui.widget_count )
        return 0;
    kind = app->dev_overlay->ui.widgets[focus].kind;
    if( kind == TORIRS_CHROME_W_VLIST )
    {
        keys = k_list;
        count = (int)(sizeof(k_list) / sizeof(k_list[0]));
    }
    else if( kind == TORIRS_CHROME_W_SLIDER )
    {
        keys = k_slider;
        count = (int)(sizeof(k_slider) / sizeof(k_slider[0]));
    }
    else if( kind == TORIRS_CHROME_W_GRAPH )
    {
        keys = k_well;
        count = (int)(sizeof(k_well) / sizeof(k_well[0]));
    }
    else
        return 1;
    for( int i = 0; i < count; i++ )
        own[keys[i]] = 1;
    return 0;
}

static void
app_hk_consume_key(
    struct App* app,
    int key)
{
    int const osrs = app_keycode_osrs(key);
    if( osrs >= 0 && osrs < TORIRS_OSRSKEY_COUNT )
    {
        app_mapeditor_state(app)->hotkeys.consumed_osrs[osrs] = 1;
        ToriRS_InputClaimsClaimKey(&app->input_claims, osrs);
        app_mapeditor_state(app)->hotkeys.consumed_any = 1;
    }
}

/* ---- the App-bound actions ----------------------------------------------------- */

/** The hovered tile, absolute, on the edit level's plane when one is pinned. */
static int
app_hk_hover(
    struct App* app,
    int* out_x,
    int* out_z,
    int* out_level)
{
    int scene_x;
    int scene_z;

    /* A photograph's parked hover (TORIRS_EDITOR_HOVER) is the pointer, as
     * it is for the panels' hover service. */
    if( app_map_editor_hover_env_tile(app, out_x, out_z) )
    {
        *out_level = Editor_PanelEditLevel(&app->map_editor->editor_panel, app);
        return 1;
    }
    if( !app->world ||
        !Editor_PanelHoverTile(&app->map_editor->editor_panel, app, &scene_x, &scene_z) )
        return 0;
    *out_x = app->world->_base_tile_x + scene_x;
    *out_z = app->world->_base_tile_z + scene_z;
    *out_level = Editor_PanelEditLevel(&app->map_editor->editor_panel, app);
    return 1;
}

/** I: the hovered tile's underlay, overlay, shape and flags into the picks. */
static void
app_hk_pick_paint(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_Square* square;
    struct Editor_Tile const* tile;
    int x;
    int z;
    int level;

    if( !ui->editor || !app_hk_hover(app, &x, &z, &level) )
    {
        Editor_UiLog(ui, "editor: no tile under the pointer to pick from");
        return;
    }
    square = Editor_DocFindSquare(&ui->editor->doc, x / 64, z / 64);
    if( !square || !square->loaded )
    {
        Editor_UiLog(ui, "editor: m%d_%d is not open; nothing to pick", x / 64, z / 64);
        return;
    }
    tile = &square->tiles[Editor_TileIndex(x % 64, z % 64, level)];
    ui->tools.underlay_id = tile->underlay_id;
    ui->tools.overlay_none = !tile->has_overlay;
    ui->tools.overlay_id = tile->has_overlay ? tile->overlay_id : 0;
    ui->tools.overlay_shape = tile->has_overlay ? tile->shape : 0;
    ui->tools.overlay_rotation = tile->has_overlay ? tile->rotation & 3 : 0;
    ui->tools.flags_value = tile->settings & 0x0f;
    if( tile->has_overlay )
        Editor_UiLog(ui, "editor: picked %d,%d L%d: underlay %d, overlay %d shape %d rot %d, flags %d", x, z, level,
            tile->underlay_id, tile->overlay_id, tile->shape, tile->rotation & 3, tile->settings & 0x0f);
    else
        Editor_UiLog(ui, "editor: picked %d,%d L%d: underlay %d, no overlay, flags %d", x, z, level, tile->underlay_id,
            tile->settings & 0x0f);
}

/** Shift+I: the topmost loc on the hovered tile into the catalog's pick. */
static void
app_hk_pick_loc(
    struct App* app,
    struct EditorUi* ui)
{
    struct WorldEntity_Scenery* scenery;
    int scene_x;
    int scene_z;
    int level;
    int idx;

    if( !app->world ||
        !Editor_PanelHoverTile(&app->map_editor->editor_panel, app, &scene_x, &scene_z) )
    {
        Editor_UiStatus(ui, "Pick refused: no tile under the pointer to pick from");
        return;
    }
    level = Editor_PanelEditLevel(&app->map_editor->editor_panel, app);
    idx = World_SceneryFindAt(app->world, scene_x, scene_z, level, -1);
    scenery = idx >= 0 ? World_EntityPoolGet(&app->world->entities.scenery, idx) : NULL;
    if( !scenery )
    {
        Editor_UiStatus(ui, "Pick refused: no loc on the hovered tile");
        return;
    }
    if( !Editor_UiFindPanel(ui, "catalog") )
    {
        Editor_UiStatus(ui, "Pick refused: this window has no catalog to pick into");
        return;
    }
    /* Its exact pose, Find set to its name, its row in view (workbench 6.2). */
    (void)Editor_Catalog_PickFromWorld(ui, scenery->loc_id, scenery->shape, scenery->angle & 3);
}

/** Ctrl+A: every loc of the hovered tile's square on the edit level. */
static void
app_hk_select_square(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_Square* square;
    int x;
    int z;
    int level;
    int count = 0;
    int skipped = 0;

    if( !ui->editor || !app_hk_hover(app, &x, &z, &level) )
    {
        Editor_UiLog(ui, "editor: point at a square first");
        return;
    }
    square = Editor_DocFindSquare(&ui->editor->doc, x / 64, z / 64);
    if( !square || !square->loaded )
    {
        Editor_UiLog(ui, "editor: m%d_%d is not open", x / 64, z / 64);
        return;
    }
    Editor_UiSelectLoc(ui, NULL);
    for( int i = 0; i < square->loc_count; i++ )
    {
        struct Editor_Loc const* loc = &square->locs[i];
        if( loc->level != level )
            continue;
        if( ui->tools.loc_count >= EDITOR_LOC_SELECTION_MAX )
        {
            skipped++;
            continue;
        }
        Editor_LocRefAt(&ui->tools.locs[ui->tools.loc_count], square->map_x * 64 + loc->x, square->map_z * 64 + loc->z,
            loc->level, loc->shape, loc->loc_id, loc->rotation & 3);
        ui->tools.loc_count++;
        count++;
    }
    if( ui->hooks.selection_changed )
        ui->hooks.selection_changed(ui->hooks_user);
    if( skipped )
        Editor_UiLog(ui, "editor: selected %d loc(s) of m%d_%d L%d (%d past the %d-loc selection left out)", count,
            square->map_x, square->map_z, level, skipped, EDITOR_LOC_SELECTION_MAX);
    else
        Editor_UiLog(ui, "editor: selected %d loc(s) of m%d_%d L%d", count, square->map_x, square->map_z, level);
}

/** Home: the selection (first loc, else the rectangle's centre, else the
 *  latched tile), else the hovered square's centre. Ctrl+Home: the current
 *  square's centre (the latched tile's, else the hovered, else the first
 *  open). The Areas panel's Go to camera move. */
static void
app_hk_frame(
    struct App* app,
    struct EditorUi* ui,
    int square_only)
{
    int x = -1;
    int z = -1;
    int level = ui->tools.edit_level >= 0 ? ui->tools.edit_level : 0;
    int hx;
    int hz;
    int hl;
    const char* what = NULL;

    if( !square_only && ui->tools.loc_count > 0 )
    {
        Editor_LocRefWorld(&ui->tools.locs[0], &x, &z);
        level = ui->tools.locs[0].level;
        what = "the selection";
    }
    else if( !square_only && ui->tools.rect.valid )
    {
        x = (ui->tools.rect.x0 + ui->tools.rect.x1) / 2;
        z = (ui->tools.rect.z0 + ui->tools.rect.z1) / 2;
        level = ui->tools.rect.level;
        what = "the rectangle";
    }
    else if( !square_only && ui->tools.tile_valid )
    {
        x = ui->tools.tile_x;
        z = ui->tools.tile_z;
        level = ui->tools.tile_level;
        what = "the latched tile";
    }
    else
    {
        if( square_only && ui->tools.tile_valid )
        {
            x = ui->tools.tile_x;
            z = ui->tools.tile_z;
        }
        else if( app_hk_hover(app, &hx, &hz, &hl) )
        {
            x = hx;
            z = hz;
        }
        else if( ui->editor )
            for( int i = 0; i < ui->editor->doc.square_count && x < 0; i++ )
                if( ui->editor->doc.squares[i].loaded )
                {
                    x = ui->editor->doc.squares[i].map_x * 64;
                    z = ui->editor->doc.squares[i].map_z * 64;
                }
        if( x >= 0 )
        {
            x = (x / 64) * 64 + 32;
            z = (z / 64) * 64 + 32;
        }
        what = "the square's centre";
    }
    if( x < 0 )
    {
        Editor_UiLog(ui, "editor: nothing to frame");
        return;
    }
    if( Editor_Areas_CameraTo(ui, x, z, level) )
        Editor_UiLog(ui, "editor: camera on %s (%d,%d L%d)", what, x, z, level);
    else
        Editor_UiLog(ui, "editor: %d,%d is not in the loaded scene", x, z);
}

/** Escape: a drag in progress first (the stroke closes as one undo step,
 *  the rectangle drag is dropped), then the selection. */
static void
app_hk_deselect(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;

    if( panel->stroke_active )
    {
        ui->tools.stroke_open = 0;
        Editor_StrokeEnd(app->map_editor->session);
        panel->stroke_active = 0;
        return;
    }
    /* A Region stroke or an open lasso lays nothing until release (or its
     * close): Escape drops it. */
    if( Editor_PanelRegionCancel(panel, "Region dropped; nothing laid") )
        return;
    /* A Path drag lays nothing until release: Escape drops it. */
    if( panel->path.active )
    {
        panel->path.active = 0;
        Editor_UiStatus(ui, "Path dropped");
        return;
    }
    if( panel->rect_dragging )
    {
        /* A marquee too: it is the rectangle, and selects nothing now. */
        panel->rect_dragging = 0;
        panel->marquee_active = 0;
        ui->tools.rect.valid = 0;
        return;
    }
    /* A Place run in progress placed nothing yet: dropped whole. */
    if( panel->run.active || panel->marquee_pending )
    {
        edp_run_cancel(&panel->run);
        panel->marquee_pending = 0;
        Editor_UiLog(ui, "editor: drag cancelled; nothing placed");
        return;
    }
    app_map_editor_player_preview_deselect(app);
    (void)Editor_HotkeyRun(ui, EDITOR_HK_EDIT_DESELECT);
}

/** Alt+A, select same: the hovered loc's id, else (no loc under the
 *  pointer) the primary selected loc's, which the menu row also takes. */
static void
app_hk_select_same(
    struct App* app,
    struct EditorUi* ui)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    int hx;
    int hz;

    if( Editor_PanelHoverTile(panel, app, &hx, &hz)
        && Editor_PanelSelectSameAt(panel, app, hx, hz, Editor_PanelEditLevel(panel, app), EDITOR_LOC_SELECT_REPLACE) )
        return;
    (void)Editor_HotkeyRun(ui, EDITOR_HK_EDIT_SELECT_SAME);
}

static void
app_hk_run(
    struct App* app,
    struct EditorUi* ui,
    enum Editor_HotkeyAction action)
{
    struct Editor_Panel* panel = &app->map_editor->editor_panel;
    int x;
    int z;
    int level;

    switch( action )
    {
    case EDITOR_HK_EDIT_DESELECT:
        app_hk_deselect(app, ui);
        break;
    case EDITOR_HK_EDIT_APPLY:
        Editor_PanelApplyToSelection(panel, app);
        break;
    case EDITOR_HK_PLACE_HERE:
    {
        int hx;
        int hz;
        if( Editor_PanelHoverTile(panel, app, &hx, &hz) )
            (void)Editor_PanelPlaceLocAt(panel, app, hx, hz, Editor_PanelEditLevel(panel, app));
        else
            Editor_UiLog(ui, "editor: point at the tile to place on");
        RedrawRequest_Raise(&app->redraw_request);
        break;
    }
    case EDITOR_HK_EDIT_SELECT_SQUARE:
        app_hk_select_square(app, ui);
        break;
    case EDITOR_HK_EDIT_SELECT_SAME:
        app_hk_select_same(app, ui);
        break;
    case EDITOR_HK_EDIT_PASTE:
        if( app_hk_hover(app, &x, &z, &level) )
            (void)edp_rect_paste_at(ui, x, z, level);
        else
            Editor_UiLog(ui, "editor: point at the tile to paste at");
        break;
    case EDITOR_HK_TOOL_PICK_PAINT:
        app_hk_pick_paint(app, ui);
        break;
    case EDITOR_HK_TOOL_PICK_LOC:
        app_hk_pick_loc(app, ui);
        break;
    case EDITOR_HK_LEVEL_DOWN:
    case EDITOR_HK_LEVEL_UP:
    {
        int const before = ui->tools.edit_level;
        level = edp_level_step(ui, action == EDITOR_HK_LEVEL_UP ? 1 : -1, Editor_PanelEditLevel(panel, app));
        if( level != before && level >= 0 && level <= EDITOR_HK_LEVEL_PIN3 - EDITOR_HK_LEVEL_PIN0 )
        {
            char again[32];
            Editor_HotkeyDisplay(
                &ui->hotkeys, (enum Editor_HotkeyAction)(EDITOR_HK_LEVEL_PIN0 + level), again, (int)sizeof(again));
            Editor_UiLog(ui, "editor: level %d pinned (%s again: Auto)", level, again[0] ? again : "its pin");
        }
        break;
    }
    case EDITOR_HK_CAM_FRAME:
    case EDITOR_HK_CAM_FRAME_KEY:
        app_hk_frame(app, ui, 0);
        break;
    case EDITOR_HK_CAM_FRAME_SQUARE:
        app_hk_frame(app, ui, 1);
        break;
    case EDITOR_HK_VIEW_GOTO:
    {
        /* The palette prefilled with the tile under the pointer, else what
         * the panel side knows (the latched tile, the selection). */
        char prefill[32];
        if( app_hk_hover(app, &x, &z, &level) )
        {
            snprintf(prefill, sizeof(prefill), "%d,%d", x, z);
            (void)Editor_CmdPalette_OpenWith(ui, prefill);
        }
        else
            (void)Editor_HotkeyRun(ui, action);
        break;
    }
    case EDITOR_HK_VIEW_POPOUT:
    {
        /* The panel under the pointer, else the World: a pop-out pressed
         * over the 3D view or over nothing pops the view out. */
        const char* module = Editor_UiPanelAt(ui, app_mapeditor_state(app)->hotkeys.mouse_x, app_mapeditor_state(app)->hotkeys.mouse_y);
        (void)Editor_UiPanelPopOut(ui, module ? module : "world");
        break;
    }
    case EDITOR_HK_PALETTE_SLOT_1:
    case EDITOR_HK_PALETTE_SLOT_2:
    case EDITOR_HK_PALETTE_SLOT_3:
    case EDITOR_HK_PALETTE_SLOT_4:
    case EDITOR_HK_PALETTE_SLOT_5:
    case EDITOR_HK_PALETTE_SLOT_6:
    case EDITOR_HK_PALETTE_SLOT_7:
    case EDITOR_HK_PALETTE_SLOT_8:
    case EDITOR_HK_PALETTE_SLOT_9:
    case EDITOR_HK_PALETTE_SLOT_10:
        (void)Editor_CatalogPalette_UseSlot(ui, (int)(action - EDITOR_HK_PALETTE_SLOT_1) + 1);
        break;
    case EDITOR_HK_PALETTE_ADD_PICK:
        (void)Editor_CatalogPalette_AddPick(ui, 0);
        break;
    case EDITOR_HK_PALETTE_NEXT:
        (void)Editor_CatalogPalette_Step(ui, 1);
        break;
    case EDITOR_HK_PALETTE_PREVIOUS:
        (void)Editor_CatalogPalette_Step(ui, -1);
        break;
    case EDITOR_HK_COLLISION_TOGGLE_BLOCK:
    case EDITOR_HK_COLLISION_SELECT_LOC:
    case EDITOR_HK_COLLISION_OPEN_RECORD:
    {
        /* The tile the collision readout describes (collision on, a tile
         * under the pointer or selected). */
        struct AppCollOverlayStats const* stats = app_map_editor_collision_stats();
        char message[160];
        if( stats->inspect_x < 0 )
            Editor_UiStatus(ui, "Collision: turn the Collision layer on (Alt+C) and point at a tile");
        else
        {
            (void)app_map_editor_collision_action(app, (int)(action - EDITOR_HK_COLLISION_TOGGLE_BLOCK),
                stats->inspect_x, stats->inspect_z, stats->inspect_level, 0, message, sizeof(message));
            Editor_UiStatus(ui, "Collision: %s", message);
        }
        break;
    }
    case EDITOR_HK_VIEW_CLOSE_PANEL:
    {
        /* A panel under the pointer is open by definition, so the View
         * toggle hides it; over no panel the key does nothing. */
        const char* module = Editor_UiPanelAt(ui, app_mapeditor_state(app)->hotkeys.mouse_x, app_mapeditor_state(app)->hotkeys.mouse_y);
        if( module )
            (void)Editor_UiTogglePanel(ui, module);
        break;
    }
    default:
        (void)Editor_HotkeyRun(ui, action);
        if( action >= EDITOR_HK_LEVEL_PIN0 && action <= EDITOR_HK_LEVEL_AUTO )
        {
            if( ui->tools.edit_level < 0 )
                Editor_UiLog(ui, "editor: level Auto (the plane under the pointer)");
            else
                Editor_UiLog(ui, "editor: level %d pinned", ui->tools.edit_level);
        }
        break;
    }
}

/** The window app_editor_hotkeys_frame last ran in: an App-bound action
 *  that waited for its document or record runs again through it. */
static struct App* g_hk_app;

static void
app_hk_run_action(
    struct App* app,
    struct EditorUi* ui,
    enum Editor_HotkeyAction action);

static int
app_hk_rerun(
    struct EditorUi* ui,
    int action)
{
    if( !g_hk_app )
        return 0;
    app_hk_run_action(g_hk_app, ui, (enum Editor_HotkeyAction)action);
    return 1;
}

/** app_hk_run as a running action (edpanel_common.h): what it asks of the
 *  editor server that is still on its way makes it run again when that is
 *  in, as Editor_HotkeyRun's actions do (an App-bound one asked outside any
 *  action: the Catalog palette's Add pick lost its press). */
static void
app_hk_run_action(
    struct App* app,
    struct EditorUi* ui,
    enum Editor_HotkeyAction action)
{
    int const outer = ui->edits_wait.running_action_plus1;
    int (*const outer_runner)(struct EditorUi*, int) = ui->edits_wait.action_runner;

    g_hk_app = app;
    ui->edits_wait.running_action_plus1 = (int)action + 1;
    ui->edits_wait.action_runner = app_hk_rerun;
    app_hk_run(app, ui, action);
    ui->edits_wait.running_action_plus1 = outer;
    ui->edits_wait.action_runner = outer_runner;
}

/* ---- editor_hotkeys.ini ------------------------------------------------------------ */

static void
app_hk_io_tick(
    struct App* app,
    struct EditorUi* ui)
{
    if( app_mapeditor_state(app)->hotkeys.io_state == 3 )
        return;
    if( app_mapeditor_state(app)->hotkeys.io_state == 0 )
    {
        app_mapeditor_state(app)->hotkeys.path = Editor_HotkeysPath();
        if( !app_mapeditor_state(app)->hotkeys.path || !app->frame_runner.queue )
        {
            app_mapeditor_state(app)->hotkeys.io_state = 3;
            return;
        }
        App_TaskDetach(app, CreateTask_EditorHotkeysLoad(&app_mapeditor_state(app)->hotkeys.load, app_mapeditor_state(app)->hotkeys.path));
        app_mapeditor_state(app)->hotkeys.io_state = 1;
        return;
    }
    if( app_mapeditor_state(app)->hotkeys.io_state == 1 )
    {
        if( !app_mapeditor_state(app)->hotkeys.load.done )
            return;
        if( app_mapeditor_state(app)->hotkeys.load.found )
        {
            memcpy(ui->hotkeys.bind, app_mapeditor_state(app)->hotkeys.load.hotkeys.bind, sizeof(ui->hotkeys.bind));
            if( app_mapeditor_state(app)->hotkeys.load.hotkeys.stamp_next > ui->hotkeys.stamp_next )
                ui->hotkeys.stamp_next = app_mapeditor_state(app)->hotkeys.load.hotkeys.stamp_next;
            memset(ui->hotkeys.repeat_held, 0, sizeof(ui->hotkeys.repeat_held));
            ui->hotkeys.serial++;
            Editor_UiLog(ui, "editor: hotkeys from %s (%d rebound, %d line(s) ignored)", app_mapeditor_state(app)->hotkeys.path,
                app_mapeditor_state(app)->hotkeys.load.report.applied, app_mapeditor_state(app)->hotkeys.load.report.ignored);
            for( int i = 0; i < app_mapeditor_state(app)->hotkeys.load.report.line_count; i++ )
                Editor_UiLog(ui, "editor: %s: %s", app_mapeditor_state(app)->hotkeys.path, app_mapeditor_state(app)->hotkeys.load.report.lines[i]);
        }
        app_mapeditor_state(app)->hotkeys.saved_serial = ui->hotkeys.serial;
        app_mapeditor_state(app)->hotkeys.loaded_serial = ui->hotkeys.serial;
        app_mapeditor_state(app)->hotkeys.io_state = 2;
        return;
    }
    if( ui->hotkeys.serial != app_mapeditor_state(app)->hotkeys.saved_serial )
    {
        App_TaskDetachSave(app, CreateTask_EditorHotkeysSave(&ui->hotkeys, app_mapeditor_state(app)->hotkeys.path));
        app_mapeditor_state(app)->hotkeys.saved_serial = ui->hotkeys.serial;
    }
}

/* editor_recent.ini: read once, written when the ring or the scheme moves. */
static void
app_hk_recent_tick(
    struct App* app,
    struct EditorUi* ui)
{
    if( app_mapeditor_state(app)->hotkeys.recent_state == 3 )
        return;
    if( app_mapeditor_state(app)->hotkeys.recent_state == 0 )
    {
        app_mapeditor_state(app)->hotkeys.recent_path = Editor_RecentPath();
        if( !app_mapeditor_state(app)->hotkeys.recent_path || !app->frame_runner.queue )
        {
            app_mapeditor_state(app)->hotkeys.recent_state = 3;
            return;
        }
        App_TaskDetach(app, CreateTask_EditorRecentLoad(&app_mapeditor_state(app)->hotkeys.recent_load, app_mapeditor_state(app)->hotkeys.recent_path));
        app_mapeditor_state(app)->hotkeys.recent_state = 1;
        return;
    }
    if( app_mapeditor_state(app)->hotkeys.recent_state == 1 )
    {
        int revconfig_new;
        if( !app_mapeditor_state(app)->hotkeys.recent_load.done )
            return;
        /* The revconfig this window opened, when the file does not say it
         * yet: written, as a change is. */
        revconfig_new = ui->recent.revconfig[0]
                        && (!app_mapeditor_state(app)->hotkeys.recent_load.found
                            || strcmp(app_mapeditor_state(app)->hotkeys.recent_load.recent.revconfig,
                                   ui->recent.revconfig) != 0);
        if( app_mapeditor_state(app)->hotkeys.recent_load.found )
        {
            /* Squares opened before the file landed (the boot's) stay in
             * front of the file's. */
            struct Editor_Recent merged = app_mapeditor_state(app)->hotkeys.recent_load.recent;
            for( int i = ui->recent.count - 1; i >= 0; i-- )
            {
                int mx;
                int mz;
                char storage[EDITOR_DOC_STORAGE_MAX];
                if( Editor_RecentEntry(&ui->recent, i, &mx, &mz, storage, (int)sizeof(storage)) )
                    Editor_RecentNote(&merged, mx, mz, storage);
            }
            /* The revconfig this window opened is newer than the file's. */
            if( ui->recent.revconfig[0] )
                snprintf(merged.revconfig, sizeof(merged.revconfig), "%s", ui->recent.revconfig);
            merged.serial = ui->recent.serial + 1;
            ui->recent = merged;
            Editor_UiLog(ui, "editor: %d recent square(s) and the %s camera scheme from %s", ui->recent.count,
                Editor_CameraSchemeName(ui->recent.camera_scheme), app_mapeditor_state(app)->hotkeys.recent_path);
        }
        app_mapeditor_state(app)->hotkeys.recent_saved_serial = ui->recent.serial - (revconfig_new ? 1u : 0u);
        app_mapeditor_state(app)->hotkeys.recent_loaded_serial = ui->recent.serial - (revconfig_new ? 1u : 0u);
        app_mapeditor_state(app)->hotkeys.recent_state = 2;
        return;
    }
    if( ui->recent.serial != app_mapeditor_state(app)->hotkeys.recent_saved_serial )
    {
        App_TaskDetachSave(app, CreateTask_EditorRecentSave(&ui->recent, app_mapeditor_state(app)->hotkeys.recent_path));
        app_mapeditor_state(app)->hotkeys.recent_saved_serial = ui->recent.serial;
    }
}

/** Run `task` to completion on a batch of its own (the shutdown flush: the
 *  queue is freed, not stepped). */
static void
app_hk_run_task_now(
    struct App* app,
    struct ToriRS_Task* task)
{
    struct ToriRS_IOBatch* io = ToriRS_IOBatch_New();
    int guard = 0;

    io->task = task;
    while( task_step(task, io) != TORIRS_STEP_DONE && guard++ < 8 )
        Platform_IO_Process(app->frame_runner.px, io);
    task_free(task);
    ToriRS_IOBatch_Free(io);
}

void
app_editor_hotkeys_flush(struct App* app)
{
    struct EditorUi* ui;

    assert(app);
    ui = app->map_editor->editor_panel.ui;
    if( !ui )
        return;
    /* A save the tick queued last frame may still sit in the queue, which
     * is freed, not stepped: write by hand when anything changed since the
     * file was read. */
    if( app_mapeditor_state(app)->hotkeys.io_state == 2 && ui->hotkeys.serial != app_mapeditor_state(app)->hotkeys.loaded_serial )
    {
        app_hk_run_task_now(app, CreateTask_EditorHotkeysSave(&ui->hotkeys, app_mapeditor_state(app)->hotkeys.path));
        app_mapeditor_state(app)->hotkeys.saved_serial = ui->hotkeys.serial;
    }
    if( app_mapeditor_state(app)->hotkeys.recent_state == 2 && ui->recent.serial != app_mapeditor_state(app)->hotkeys.recent_loaded_serial )
    {
        app_hk_run_task_now(app, CreateTask_EditorRecentSave(&ui->recent, app_mapeditor_state(app)->hotkeys.recent_path));
        app_mapeditor_state(app)->hotkeys.recent_saved_serial = ui->recent.serial;
    }
}

/* ---- the frame ------------------------------------------------------------------ */

void
app_editor_hotkeys_frame(
    struct App* app,
    struct LibToriRS_Input* input)
{
    struct EditorUi* ui;
    struct Editor_HotkeyInput snapshot;
    /** The keys the chrome's focused list, slider or well takes for itself. */
    unsigned char chrome_own[TORIRSK_COUNT];

    assert(app);
    assert(input);
    app_mapeditor_state(app)->hotkeys.valid = 0;
    memset(app_mapeditor_state(app)->hotkeys.consumed_osrs, 0, sizeof(app_mapeditor_state(app)->hotkeys.consumed_osrs));
    app_mapeditor_state(app)->hotkeys.consumed_any = 0;
    if( !app->map_editor || !app->map_editor->editor_panel.built ||
        !app->map_editor->editor_panel.ui )
        return;
    ui = app->map_editor->editor_panel.ui;
    app_hk_io_tick(app, ui);
    app_hk_recent_tick(app, ui);
    if( !app->map_editor->editor_panel.visible )
        return;

    app_hk_snapshot(app, ui, input, &snapshot);
    /* Shift is the multi-select modifier of a click (the picker's add-click,
     * the loc shift-click), whatever the gates say. */
    ui->shift_held = snapshot.held[TORIRSK_SHIFT] ? 1 : 0;

    /* An App-bound action the command palette ran last frame (the camera,
     * an eyedropper, Paste at the hovered tile): before any gate, the box
     * that ran it may still be focused. */
    {
        int const pending = Editor_CmdPalette_TakePendingAction(ui);
        if( pending >= 0 )
        {
            app_hk_run_action(app, ui, (enum Editor_HotkeyAction)pending);
            RedrawRequest_Raise(&app->redraw_request);
        }
    }
    /* The Unity camera scheme's presses, ahead of the editor's world click. */
    app_camera_unity_gate(app, input);

    /* The Hotkeys panel waiting for a chord owns the keyboard. */
    if( Editor_Hotkeys_Capturing(ui) >= 0 )
    {
        int any = 0;
        (void)Editor_Hotkeys_Feed(ui, &snapshot);
        memset(&app_mapeditor_state(app)->hotkeys.frame, 0, sizeof(app_mapeditor_state(app)->hotkeys.frame));
        for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
        {
            if( !snapshot.held[k] )
                continue;
            app_mapeditor_state(app)->hotkeys.frame.claimed[k] = 1;
            app_hk_consume_key(app, k);
            any |= snapshot.down[k];
        }
        app_mapeditor_state(app)->hotkeys.valid = 1;
        if( any )
        {
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        return;
    }

    /* The command palette (Ctrl+K) holds the keyboard while open: its search
     * box takes the characters through the chrome, its list the navigation
     * keys here, and no chord resolves under it. */
    if( Editor_CmdPalette_IsOpen(ui) )
    {
        static const int k_nav[] = { TORIRSK_UP, TORIRSK_DOWN, TORIRSK_TAB, TORIRSK_PAGE_UP, TORIRSK_PAGE_DOWN,
            TORIRSK_RETURN, TORIRSK_ESCAPE };
        int any = 0;
        (void)Editor_CmdPalette_Feed(ui, &snapshot);
        memset(&app_mapeditor_state(app)->hotkeys.frame, 0, sizeof(app_mapeditor_state(app)->hotkeys.frame));
        memset(ui->hotkeys.repeat_held, 0, sizeof(ui->hotkeys.repeat_held));
        for( size_t i = 0; i < sizeof(k_nav) / sizeof(k_nav[0]); i++ )
        {
            if( !snapshot.held[k_nav[i]] )
                continue;
            app_mapeditor_state(app)->hotkeys.frame.claimed[k_nav[i]] = 1;
            app_hk_consume_key(app, k_nav[i]);
            any |= snapshot.down[k_nav[i]];
        }
        app_mapeditor_state(app)->hotkeys.valid = 1;
        if( any )
        {
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        Editor_HotkeySnapHold(ui, 0);
        return;
    }

    /* The dialogue graph's well holds the keyboard. That is a chrome focus,
     * so the text-field gate below would shut everything; the graph's own
     * rows (context Q: N, Ctrl+L) resolve against it instead, and nothing
     * else does. */
    if( Builder_GraphFocused(ui) && (!app->plugin_win || app->plugin_win->ui.focus < 0) &&
        !app_text_input_focused_outside_chrome(app)
        && !app_modelview_focused(app) && ui->chrome->dropdown_open < 0 && !app->world_views.frame->minimenu->visible )
    {
        memset(ui->hotkeys.repeat_held, 0, sizeof(ui->hotkeys.repeat_held));
        (void)Builder_GraphKeys(ui, &snapshot, &app_mapeditor_state(app)->hotkeys.frame);
        app_mapeditor_state(app)->hotkeys.valid = 1;
        app_mapeditor_state(app)->hotkeys.mouse_x = input->curr.mouse_x;
        app_mapeditor_state(app)->hotkeys.mouse_y = input->curr.mouse_y;
        for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
            if( app_mapeditor_state(app)->hotkeys.frame.consumed[k] )
                app_hk_consume_key(app, k);
        for( int i = 0; i < app_mapeditor_state(app)->hotkeys.frame.count; i++ )
        {
            char text[32];
            Editor_ChordDisplay(app_mapeditor_state(app)->hotkeys.frame.fired_chord[i], text, (int)sizeof(text));
            Editor_UiLog(ui, "editor: %s (%s)", Editor_HotkeyInfo(app_mapeditor_state(app)->hotkeys.frame.fired[i])->name, text);
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        Editor_HotkeySnapHold(ui, 0);
        return;
    }

    /* A field being typed into shuts the table: the game's own (the chat
     * line, a dialog, an IF3 field), anything focused in the plugin window,
     * and of the developer chrome only what app_hk_chrome_focus calls typing.
     * A focused list, slider or well does not. */
    if( app_hk_chrome_focus(app, chrome_own) || app_text_input_focused_outside_chrome(app)
        || (app->plugin_win && app->plugin_win->ui.focus >= 0) || app_modelview_focused(app)
        || ui->chrome->dropdown_open >= 0
        || app->world_views.frame->minimenu->visible )
    {
        /* Nothing resolves, but a repeater must not fire the moment the
         * gate lifts on a key that is still held from before it. */
        memset(ui->hotkeys.repeat_held, 0, sizeof(ui->hotkeys.repeat_held));
        Editor_HotkeySnapHold(ui, 0);
        return;
    }
    /* The focused widget's own keys go to it alone (the chrome routes them
     * after this): the arrows move the list's row, they do not also nudge
     * the selected locs; its Escape lets go of the list, not the selection. */
    for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
        if( chrome_own[k] )
        {
            snapshot.down[k] = 0;
            snapshot.held[k] = 0;
        }

    Editor_HotkeysResolve(&ui->hotkeys, &snapshot, &app_mapeditor_state(app)->hotkeys.frame);
    app_mapeditor_state(app)->hotkeys.valid = 1;
    app_mapeditor_state(app)->hotkeys.mouse_x = input->curr.mouse_x;
    app_mapeditor_state(app)->hotkeys.mouse_y = input->curr.mouse_y;
    for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
        if( app_mapeditor_state(app)->hotkeys.frame.consumed[k] )
            app_hk_consume_key(app, k);
    /* Space held (camera.pan): a left press over the world is the grab pan,
     * ahead of the editor's world click. */
    app_camera_grab_gate(app, input);

    for( int i = 0; i < app_mapeditor_state(app)->hotkeys.frame.count; i++ )
    {
        enum Editor_HotkeyAction const action = app_mapeditor_state(app)->hotkeys.frame.fired[i];
        struct Editor_Chord const chord = app_mapeditor_state(app)->hotkeys.frame.fired_chord[i];

        /* A repeat is not logged: twenty lines a second bury the console. */
        if( snapshot.down[chord.key] )
        {
            char text[32];
            char note[EDITOR_UI_CONSOLE_LINE_MAX];
            Editor_ChordDisplay(chord, text, (int)sizeof(text));
            Editor_UiLog(ui, "editor: %s (%s)", Editor_HotkeyInfo(action)->name, text);
            /* A chord the 6.8 moves retired, kept one release: say so. */
            if( Editor_HotkeyRetiredNote(&ui->hotkeys, action, chord, note, (int)sizeof(note)) )
                Editor_UiLog(ui, "%s", note);
        }
        app_hk_run_action(app, ui, action);
        ToriRS_InputClaimsTakeFrame(&app->input_claims);
        RedrawRequest_Raise(&app->redraw_request);
    }
    for( int a = 0; a < EDITOR_HK_COUNT; a++ )
        if( app_mapeditor_state(app)->hotkeys.frame.active[a] )
            RedrawRequest_Raise(&app->redraw_request);
    Editor_HotkeySnapHold(ui, app_mapeditor_state(app)->hotkeys.frame.active[EDITOR_HK_VIEW_SNAP_HOLD]);
}

int
app_editor_hotkeys_claimed(
    struct App const* app,
    enum LibToriRS_KeyCode key)
{
    assert(app);
    if( !app->map_editor )
        return 0;
    if( !app_mapeditor_state(app)->hotkeys.valid || (int)key <= TORIRSK_UNKNOWN || key >= TORIRSK_COUNT )
        return 0;
    return app_mapeditor_state(app)->hotkeys.frame.claimed[key];
}

int
app_editor_hotkeys_active(
    struct App const* app,
    enum Editor_HotkeyAction action)
{
    assert((int)action >= 0);
    assert(action < EDITOR_HK_COUNT);
    assert(app);
    if( !app->map_editor )
        return 0;
    return app_mapeditor_state(app)->hotkeys.valid && app_mapeditor_state(app)->hotkeys.frame.active[action];
}

int
app_editor_hotkeys_owns_camera(struct App const* app)
{
    assert(app);
    return app->map_editor && app->map_editor->editor_panel.built &&
           app->map_editor->editor_panel.visible && app->map_editor->editor_panel.ui;
}

void
app_editor_hotkeys_mark_consumed(struct App* app)
{
    struct MapEditorHotkeysState const* hk;

    assert(app);
    /* Every boot's key path asks; only an editor boot has chords. */
    if( !app->map_editor )
        return;
    hk = &app_mapeditor_state(app)->hotkeys;
    if( !hk->consumed_any )
        return;
    for( int k = 0; k < TORIRS_OSRSKEY_COUNT; k++ )
        if( hk->consumed_osrs[k] )
            ToriRS_InputClaimsClaimKey(&app->input_claims, k);
}
