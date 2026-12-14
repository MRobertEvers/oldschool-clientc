/*
 * File / Edit / View across the top of the window.
 *
 * Row order is the dispatch contract: each menu's rows and its handler sit
 * next to each other below, and the handler dispatches on the row's index.
 * The View menu lists every registered panel that has a title -- other
 * owners' panels included -- so it is filled on the first tick, after every
 * Register has run. A panel in a group keeps its row and its chord: the row
 * opens it in its group's strip (or brings its tab to the front), and closes
 * it when it is the tab in front. Reset groups puts every panel back in its
 * default group.
 *
 * Between the panel rows and the layout's own, the view's (workbench 6.0b):
 * Chrome scale (Auto, then 100 % to 300 % in the design's steps) and Text size
 * (Normal, Large), radio rows -- the chosen one says "on" in its right-hand
 * column, as a closed panel says "hidden" -- each a hotkey action (unbound by
 * default), device-local (editor_prefs.ini), never the Client's.
 *
 * After the menus, the ACTIVE LEVEL row: Auto 0 1 2 3 Above. Always on screen
 * (the bar is), never over the world. The pressed button is the edit level;
 * Above (only while a level is pinned) draws the levels over the pin too. It
 * writes the shared tool state through edp_level_* (edpanel_common.h), so the
 * terrain panel's radios, the view cap and the other windows follow; and it
 * follows them back -- a level pinned by a key, the terrain panel or another
 * window (STATE_EDIT_LEVEL) presses here on the next tick, and the World
 * panel's title names it ("World - level 2").
 *
 * Last, the WORKSPACE chips (workbench 6.8, design section 3): Build,
 * Terrain, Script, Playtest, the current one pressed, each a hotkey action
 * (Ctrl+1..4) whose tooltip names its chord. They follow the row: the
 * MENUBAR lays its items out left to right, so they sit after the Level row
 * rather than against the bar's right end.
 */

#include "edpanel_common.h"
#include "edpanel_picker.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_view.h"
#include "editor/editor_view_state.h"
#include "edpanels.h"
#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_scale_q.h"
#include "ui/uitree_layout.h"

#include <stdio.h>
#include <string.h>

/* The File and Edit rows, in order: each row IS a hotkey action, so a row
 * and its chord run the same Editor_HotkeyRun (edpanel_hotkeys.c), and the
 * row's label is regenerated from the table (the chord right-aligned after a
 * tab) whenever a binding changes. */
static const enum Editor_HotkeyAction k_file_actions[] = {
    EDITOR_HK_FILE_NEW, EDITOR_HK_FILE_NEW_INSTANCE, EDITOR_HK_FILE_OPEN_SQUARES, EDITOR_HK_FILE_CLOSE_SQUARE,
    EDITOR_HK_FILE_SAVE_ALL,
    EDITOR_HK_FILE_SAVE_AS,
    EDITOR_HK_FILE_NEW_QUEST, EDITOR_HK_FILE_CHECK_SCRIPTS, EDITOR_HK_FILE_RUN, EDITOR_HK_FILE_RESTART_WORLD,
    EDITOR_HK_FILE_SAVE_SCENE, EDITOR_HK_FILE_OPEN_REVCONFIG, EDITOR_HK_FILE_NEW_REVCONFIG,
    EDITOR_HK_FILE_NEW_REVCONFIG_FROM, EDITOR_HK_FILE_CHANGES, EDITOR_HK_FILE_COPY_LAUNCH_JSON, EDITOR_HK_FILE_CLOSE,
};
#define FILE_COUNT ((int)(sizeof(k_file_actions) / sizeof(k_file_actions[0])))
/* After the action rows: "Recent squares" (a header row; a click reopens
 * the newest), then one row per remembered square, newest first
 * (editor_recent.h). */
#define FILE_RECENT_HEADER FILE_COUNT
#define FILE_ROWS_MAX (FILE_COUNT + 1 + EDITOR_RECENT_MAX)

static const enum Editor_HotkeyAction k_edit_actions[] = {
    EDITOR_HK_EDIT_UNDO,     EDITOR_HK_EDIT_REDO,   EDITOR_HK_EDIT_DESELECT, EDITOR_HK_EDIT_DELETE,
    EDITOR_HK_EDIT_DUPLICATE, EDITOR_HK_EDIT_ROTATE, EDITOR_HK_EDIT_RESHAPE, EDITOR_HK_EDIT_COPY,
    EDITOR_HK_EDIT_PASTE,    EDITOR_HK_EDIT_FILL,   EDITOR_HK_EDIT_CLEAR,    EDITOR_HK_EDIT_MARK_AREA,
};
#define EDIT_COUNT ((int)(sizeof(k_edit_actions) / sizeof(k_edit_actions[0])))
/* After the action rows, Import chunk... (edpanel_import.c): not a hotkey
 * action, so it is the one row the table does not label. */
#define EDIT_IMPORT_ROW EDIT_COUNT
#define EDIT_ROWS (EDIT_COUNT + 1)

/* After the panel rows: the layout's own. Reset groups sits before Reset
 * layout, so the last two rows stay Reset layout and Snap to grid. */
enum
{
    VIEW_HIDE = 0,
    VIEW_COMPACT,
    VIEW_RESET_GROUPS,
    VIEW_RESET_LAYOUT,
    VIEW_SNAP,
    VIEW_LAYOUT_COUNT
};

/* The view's rows, before the layout's: Chrome scale Auto and its steps,
 * then Text size Normal and Large, then Text rendering bitmap at whole scales
 * and smooth always -- the hotkey actions in that order. */
#define VIEW_PREF_COUNT (EDITOR_HK_VIEW_TEXT_SMOOTH - EDITOR_HK_VIEW_SCALE_AUTO + 1)

/* After the panel rows (Minimap and Tile among them), the shared view
 * state's (editor_view_state.h): level mode, roof mode, each layer, each
 * collision layer and the minimap's Follow -- each a hotkey action, so a row
 * and its chord run the same Editor_HotkeyRun, and the chosen mode or a layer
 * that is on says "on". */
static const enum Editor_HotkeyAction k_view_state_actions[] = {
    EDITOR_HK_VIEW_LEVEL_ALL, EDITOR_HK_VIEW_LEVEL_ACTIVE_ONLY, EDITOR_HK_VIEW_LEVEL_ACTIVE_BELOW,
    EDITOR_HK_VIEW_LEVEL_AS_IN_GAME, EDITOR_HK_VIEW_ROOF_SHOWN, EDITOR_HK_VIEW_ROOF_HIDDEN_ABOVE,
    EDITOR_HK_VIEW_ROOF_AS_IN_GAME, EDITOR_HK_VIEW_LAYER_TERRAIN, EDITOR_HK_VIEW_LAYER_LOCS,
    EDITOR_HK_VIEW_LAYER_NPCS, EDITOR_HK_VIEW_LAYER_OBJS, EDITOR_HK_VIEW_LAYER_GRID, EDITOR_HK_VIEW_LAYER_CHUNK_GRID,
    EDITOR_HK_VIEW_LAYER_COLLISION, EDITOR_HK_VIEW_COLL_WALK_WALLS, EDITOR_HK_VIEW_COLL_WALK_LOCS,
    EDITOR_HK_VIEW_COLL_WALK_FLOOR, EDITOR_HK_VIEW_COLL_PROJ_WALLS, EDITOR_HK_VIEW_COLL_PROJ_LOCS,
    EDITOR_HK_VIEW_COLL_SIGHT, EDITOR_HK_VIEW_COLL_TILE_FLAGS, EDITOR_HK_VIEW_COLL_XRAY, EDITOR_HK_MINIMAP_FOLLOW,
};
#define VIEW_STATE_COUNT ((int)(sizeof(k_view_state_actions) / sizeof(k_view_state_actions[0])))

#define MENUBAR_VIEW_MAX (EDITOR_UI_PANELS_MAX + VIEW_STATE_COUNT + VIEW_PREF_COUNT + VIEW_LAYOUT_COUNT)

/* The Level row: Auto, then one button per plane. */
#define MENUBAR_LEVEL_BUTTONS (EDITOR_SQUARE_LEVELS + 1)
static const char* const k_level_buttons[MENUBAR_LEVEL_BUTTONS] = { "Auto", "0", "1", "2", "3" };
static const char* const k_level_tips[MENUBAR_LEVEL_BUTTONS] = {
    "Auto: edit the level under the pointer",
    "Pin level 0, hide the levels above",
    "Pin level 1, hide the levels above",
    "Pin level 2, hide the levels above",
    "Pin level 3",
};
static const enum Editor_HotkeyAction k_level_actions[MENUBAR_LEVEL_BUTTONS] = {
    EDITOR_HK_LEVEL_AUTO, EDITOR_HK_LEVEL_PIN0, EDITOR_HK_LEVEL_PIN1, EDITOR_HK_LEVEL_PIN2, EDITOR_HK_LEVEL_PIN3,
};

static const char* const k_workspace_tips[EDITOR_UI_WORKSPACES] = {
    "Build: placing locs and spawns (the default layout)",
    "Terrain: heights, colours, shapes, flags",
    "Script: records, triggers, problems",
    "Playtest: RUN, live, accounts",
};

struct MenuBarPanel
{
    int panel;
    int menu_file;
    int menu_edit;
    int menu_view;
    /** The View rows: panel titles, and which registry index each toggles. */
    char view_labels[MENUBAR_VIEW_MAX][TORIRS_CHROME_LABEL_MAX];
    const char* view_rows[MENUBAR_VIEW_MAX];
    int view_targets[MENUBAR_VIEW_MAX];
    int view_count;
    /** Rows that are panels; the view state's follow them (at
     *  view_panel_count), the view's prefs (at view_pref_first), then the
     *  layout's (at view_layout_first). */
    int view_panel_count;
    int view_pref_first;
    /** The view state's serial the rows were marked from. */
    uint32_t view_built_serial;
    int view_layout_first;
    /** What the view's rows were labelled from: the scale choice, the
     *  scale Auto resolved to, the text size. */
    int view_built_scale;
    int view_built_auto;
    int view_built_touch;
    int view_built_text;
    int view_built_render;
    int view_built_for;
    int view_built_snap;
    /** Editor_UiCompact and compact_mode the Compact row was labelled from. */
    int view_built_compact;
    /** menubar_view_state() the rows were labelled from: a panel shown,
     *  closed or popped out relabels them. */
    uint32_t view_built_state;
    /** The File and Edit rows' labels (the dropdowns borrow them). */
    char file_labels[FILE_ROWS_MAX][TORIRS_CHROME_LABEL_MAX];
    const char* file_rows[FILE_ROWS_MAX];
    int file_count;
    /** ui->recent.serial the File rows were made from. */
    uint32_t recent_serial;
    char edit_labels[EDIT_ROWS][TORIRS_CHROME_LABEL_MAX];
    const char* edit_rows[EDIT_ROWS];
    /** Editor_Import_Available the Import row was labelled from (-1 never). */
    int import_shown;
    /** ui->hotkeys.serial every label and tip was made from. */
    uint32_t hint_serial;
    /** The Level row (menubar_level_show). */
    int label_level;
    int level_buttons[MENUBAR_LEVEL_BUTTONS];
    int button_above;
    /** The workspace chips, and the workspace they last pressed (-1 never). */
    int label_workspace;
    int workspace_buttons[EDITOR_UI_WORKSPACES];
    int shown_workspace;
    /** What the row and the World title were last set from; -2 = never. */
    int shown_level;
    int shown_vis;
    /** The square under the World's camera and a digest of the open
     *  squares the title last named (menubar_world_squares). */
    int shown_cam_square;
    uint32_t shown_open;
    /** The title set, so one written behind the row's back (a popped-out
     *  World coming home resets it) is put right. */
    char shown_title[TORIRS_CHROME_LABEL_MAX];
};

/** The square the World's camera looks at, as map_x * 256 + map_z; -1 with
 *  no world or no camera. */
static int
menubar_camera_square(struct EditorUi* ui)
{
    struct EditorViewCamera pose;
    int const level = ui->tools.edit_level < 0 ? 0 : ui->tools.edit_level;

    if( !ui->app_services.world_camera || !ui->app_services.world_camera(ui->app_services.user_data, level, &pose)
        || pose.x < 0 || pose.z < 0 )
        return -1;
    return (pose.x / 128 / 64) * 256 + (pose.z / 128 / 64);
}

/** A digest of the open squares (loaded in the document), 0 with none. */
static uint32_t
menubar_open_digest(struct EditorUi* ui)
{
    uint32_t h = 0;

    if( !ui->editor )
        return 0;
    for( int i = 0; i < ui->editor->doc.square_count; i++ )
    {
        struct Editor_Square const* square = &ui->editor->doc.squares[i];
        if( !square->loaded )
            continue;
        h = (h ^ (uint32_t)(square->map_x * 256 + square->map_z + 1)) * 16777619u;
    }
    return h;
}

/**
 * The World title's squares: "m72_56, 4 open (m72_56..m73_57)" -- the square
 * the camera looks at, then how many are open and which: their box when they
 * fill it, else the first two and how many more. Empty with none open.
 */
static void
menubar_world_squares(
    struct EditorUi* ui,
    int camera_square,
    char* out,
    int out_size)
{
    int count = 0;
    int min_x = 1 << 30;
    int min_z = 1 << 30;
    int max_x = -1;
    int max_z = -1;
    int first[2][2] = { { 0, 0 }, { 0, 0 } };
    char at[24] = "";
    char which[40];

    out[0] = '\0';
    if( !ui->editor )
        return;
    for( int i = 0; i < ui->editor->doc.square_count; i++ )
    {
        struct Editor_Square const* square = &ui->editor->doc.squares[i];
        if( !square->loaded )
            continue;
        if( count < 2 )
        {
            first[count][0] = square->map_x;
            first[count][1] = square->map_z;
        }
        count++;
        min_x = square->map_x < min_x ? square->map_x : min_x;
        min_z = square->map_z < min_z ? square->map_z : min_z;
        max_x = square->map_x > max_x ? square->map_x : max_x;
        max_z = square->map_z > max_z ? square->map_z : max_z;
    }
    if( count == 0 )
        return;
    if( camera_square >= 0 )
        snprintf(at, sizeof(at), "m%d_%d, ", camera_square / 256, camera_square % 256);
    if( count == 1 )
        snprintf(which, sizeof(which), "m%d_%d", first[0][0], first[0][1]);
    else if( (max_x - min_x + 1) * (max_z - min_z + 1) == count )
        snprintf(which, sizeof(which), "m%d_%d..m%d_%d", min_x, min_z, max_x, max_z);
    else if( count == 2 )
        snprintf(which, sizeof(which), "m%d_%d m%d_%d", first[0][0], first[0][1], first[1][0], first[1][1]);
    else
        snprintf(which, sizeof(which), "m%d_%d m%d_%d +%d", first[0][0], first[0][1], first[1][0], first[1][1],
            count - 2);
    snprintf(out, (size_t)out_size, "%s%d open (%s)", at, count, which);
}

/** A digest of which View-menu panels are open, which popped out and which
 *  wait behind another tab of their group: the rows say all three. The
 *  registry, not the UI tree. */
static uint32_t
menubar_view_state(const struct EditorUi* ui)
{
    uint32_t h = 2166136261u;
    for( int i = 0; i < ui->panel_count; i++ )
    {
        int const panel = ui->panels[i].chrome_panel;
        int const open = panel >= 0 && ui->chrome->panels[panel].visible;
        int const tabbed = ui->group_plus1[i] && Editor_UiPanelInStrip(ui, ui->panels[i].name);
        h = (h ^ (uint32_t)(open | (ui->popped[i] << 1) | (tabbed << 2))) * 16777619u;
    }
    return h;
}

/**
 * A panel row's right-hand column: what is not open says so before the
 * chord ("Name\thidden  F3", "Name\tpopped out"), so the row still starts
 * with the panel's name and a closed panel is told from an open one.
 */
static void
menubar_mark_row(
    char* label,
    int size,
    const char* state)
{
    char const* tab = strchr(label, '\t');
    char row[TORIRS_CHROME_LABEL_MAX];

    if( tab )
        snprintf(row, sizeof(row), "%.*s\t%s  %s", (int)(tab - label), label, state, tab + 1);
    else
        snprintf(row, sizeof(row), "%s\t%s", label, state);
    snprintf(label, (size_t)size, "%s", row);
}

static void
menubar_build_view(
    struct EditorUi* ui,
    struct MenuBarPanel* self)
{
    self->view_count = 0;
    for( int i = 0; i < ui->panel_count
                    && self->view_count < MENUBAR_VIEW_MAX - VIEW_STATE_COUNT - VIEW_PREF_COUNT - VIEW_LAYOUT_COUNT;
         i++ )
    {
        const struct EditorUiPanel* panel = &ui->panels[i];
        int action;
        if( !panel->title || panel->chrome_panel < 0 )
            continue;
        action = panel->name ? Editor_HotkeyForPanel(panel->name) : -1;
        if( action >= 0 )
            edp_hotkey_row(ui, action, panel->title, self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX);
        else
            snprintf(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "%s", panel->title);
        /* A member behind another tab of its group is open, not hidden: its
         * row brings its tab to the front. */
        if( ui->popped[i] )
            menubar_mark_row(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "popped out");
        else if( !ui->chrome->panels[panel->chrome_panel].visible && !Editor_UiPanelInStrip(ui, panel->name) )
            menubar_mark_row(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "hidden");
        self->view_rows[self->view_count] = self->view_labels[self->view_count];
        self->view_targets[self->view_count] = i;
        self->view_count++;
    }
    self->view_panel_count = self->view_count;
    /* The view state's rows: the chosen level and roof mode and every layer
     * that is on marked "on" (a window with no session marks none). */
    for( int i = 0; i < VIEW_STATE_COUNT; i++ )
    {
        int const action = k_view_state_actions[i];
        const struct EditorViewState* st =
            ui->editor && ui->editor->view_state.initialised ? &ui->editor->view_state.state : NULL;
        int on = 0;
        if( st && action >= EDITOR_HK_VIEW_LEVEL_ALL && action <= EDITOR_HK_VIEW_LEVEL_AS_IN_GAME )
            on = st->level_mode == action - EDITOR_HK_VIEW_LEVEL_ALL;
        else if( st && action >= EDITOR_HK_VIEW_ROOF_SHOWN && action <= EDITOR_HK_VIEW_ROOF_AS_IN_GAME )
            on = st->roof_mode == action - EDITOR_HK_VIEW_ROOF_SHOWN;
        else if( st && action >= EDITOR_HK_VIEW_COLL_WALK_WALLS && action <= EDITOR_HK_VIEW_COLL_TILE_FLAGS )
            on = (st->layers & EditorColl_LayerBit((enum EditorCollLayer)(action - EDITOR_HK_VIEW_COLL_WALK_WALLS)))
                 != 0;
        else if( st && action == EDITOR_HK_MINIMAP_FOLLOW )
            on = st->follow != 0;
        else if( st && action == EDITOR_HK_VIEW_COLL_XRAY )
            on = (st->layers & EDITOR_VIEW_STATE_LAYER_COLL_XRAY) != 0;
        else if( st && action == EDITOR_HK_VIEW_LAYER_GRID )
            on = (st->layers & EDITOR_VIEW_STATE_LAYER_TILE_GRID) != 0;
        else if( st )
        {
            uint32_t const bit = action == EDITOR_HK_VIEW_LAYER_TERRAIN      ? EDITOR_VIEW_STATE_LAYER_TERRAIN
                                 : action == EDITOR_HK_VIEW_LAYER_LOCS       ? EDITOR_VIEW_STATE_LAYER_LOCS
                                 : action == EDITOR_HK_VIEW_LAYER_NPCS       ? EDITOR_VIEW_STATE_LAYER_NPCS
                                 : action == EDITOR_HK_VIEW_LAYER_OBJS       ? EDITOR_VIEW_STATE_LAYER_OBJS
                                 : action == EDITOR_HK_VIEW_LAYER_CHUNK_GRID ? EDITOR_VIEW_STATE_LAYER_CHUNK_GRID
                                                                             : EDITOR_VIEW_STATE_LAYER_COLLISION;
            on = (st->layers & bit) != 0;
        }
        edp_hotkey_row(ui, action, Editor_HotkeyInfo(action)->name, self->view_labels[self->view_count],
            TORIRS_CHROME_LABEL_MAX);
        if( on )
            menubar_mark_row(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "on");
        self->view_rows[self->view_count] = self->view_labels[self->view_count];
        self->view_targets[self->view_count++] = -1;
    }
    self->view_pref_first = self->view_count;
    self->view_built_serial = ui->editor && ui->editor->view_state.initialised ? ui->editor->view_state.serial : 0;
    /* The view's rows: radio rows, the chosen one marked. */
    for( int action = EDITOR_HK_VIEW_SCALE_AUTO; action <= EDITOR_HK_VIEW_TEXT_SMOOTH; action++ )
    {
        char label[TORIRS_CHROME_LABEL_MAX];
        int on;
        if( action == EDITOR_HK_VIEW_SCALE_AUTO )
        {
            snprintf(label, sizeof(label), "Chrome scale: Auto (%d %%)", ToriRSChromeScaleQ_Percent(ui->scale_auto_q));
            on = ui->prefs.chrome_scale_q == EDITOR_PREFS_SCALE_AUTO;
        }
        else if( action <= EDITOR_HK_VIEW_SCALE_300 )
        {
            int const q = ToriRSChromeScaleQ_Step(action - EDITOR_HK_VIEW_SCALE_100);
            snprintf(label, sizeof(label), "Chrome scale: %d %%", ToriRSChromeScaleQ_Percent(q));
            on = ui->prefs.chrome_scale_q == q;
            /* Held at 2x on a touch device (Editor_UiChromeScaleFor): the
             * row says what it draws there. */
            if( ui->scale_touch && q < TORIRS_CHROME_SCALEQ_TOUCH_MIN )
                snprintf(label, sizeof(label), "Chrome scale: %d %% (touch: %d %%)", ToriRSChromeScaleQ_Percent(q),
                    ToriRSChromeScaleQ_Percent(TORIRS_CHROME_SCALEQ_TOUCH_MIN));
        }
        else if( action <= EDITOR_HK_VIEW_TEXT_LARGE )
        {
            int const large = action == EDITOR_HK_VIEW_TEXT_LARGE;
            snprintf(label, sizeof(label), "Text size: %s", large ? "Large" : "Normal");
            on = ui->prefs.text_large == large;
        }
        else
        {
            /* Both draw paths honour it: the native scene bridge registers
             * the vector face at a whole q under "smooth always"
             * (App_SetChromeTextSmooth), and a DOM swaps to the vector web
             * fonts. Fractional scales draw the vector face either way. */
            int const smooth = action == EDITOR_HK_VIEW_TEXT_SMOOTH;
            snprintf(label, sizeof(label), "Text rendering: %s",
                smooth ? "smooth always" : "bitmap at whole scales");
            on = ui->prefs.text_smooth == smooth;
        }
        edp_hotkey_row(ui, action, label, self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX);
        if( on )
            menubar_mark_row(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "on");
        self->view_rows[self->view_count] = self->view_labels[self->view_count];
        self->view_targets[self->view_count++] = -1;
    }
    self->view_layout_first = self->view_count;
    edp_hotkey_row(ui, EDITOR_HK_VIEW_HIDE_PANELS, "Hide / show panels", self->view_labels[self->view_count],
        TORIRS_CHROME_LABEL_MAX);
    self->view_rows[self->view_count] = self->view_labels[self->view_count];
    self->view_targets[self->view_count++] = -1;
    {
        char compact[48];
        snprintf(compact, sizeof(compact), "Compact panels: %s%s", Editor_UiCompact(ui) ? "on" : "off",
            ui->compact_mode < 0 ? " (auto)" : "");
        edp_hotkey_row(ui, EDITOR_HK_VIEW_COMPACT, compact, self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX);
    }
    self->view_rows[self->view_count] = self->view_labels[self->view_count];
    self->view_targets[self->view_count++] = -1;
    /* No chord: the hotkey table has no action for it. */
    snprintf(self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX, "Reset groups");
    self->view_rows[self->view_count] = self->view_labels[self->view_count];
    self->view_targets[self->view_count++] = -1;
    edp_hotkey_row(
        ui, EDITOR_HK_VIEW_RESET_LAYOUT, "Reset layout", self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX);
    self->view_rows[self->view_count] = self->view_labels[self->view_count];
    self->view_targets[self->view_count++] = -1;
    {
        char snap[32];
        snprintf(snap, sizeof(snap), "Snap to grid: %s", ui->snap ? "on" : "off");
        edp_hotkey_row(ui, EDITOR_HK_VIEW_SNAP, snap, self->view_labels[self->view_count], TORIRS_CHROME_LABEL_MAX);
    }
    self->view_rows[self->view_count] = self->view_labels[self->view_count];
    self->view_targets[self->view_count++] = -1;
    ToriRSChrome_DropdownSetOptions(ui->chrome, self->menu_view, self->view_rows, self->view_count, -1);
    self->view_built_for = ui->panel_count;
    self->view_built_snap = ui->snap;
    self->view_built_compact = Editor_UiCompact(ui) * 4 + ui->compact_mode + 1;
    self->view_built_state = menubar_view_state(ui);
    self->view_built_scale = ui->prefs.chrome_scale_q;
    self->view_built_auto = ui->scale_auto_q;
    self->view_built_touch = ui->scale_touch;
    self->view_built_text = ui->prefs.text_large;
    self->view_built_render = ui->prefs.text_smooth;
}

/** The File and Edit rows and the Level tips, from the hotkey table. */
static void
menubar_hints(
    struct EditorUi* ui,
    struct MenuBarPanel* self)
{
    for( int i = 0; i < FILE_COUNT; i++ )
    {
        edp_hotkey_row(ui, k_file_actions[i], Editor_HotkeyInfo(k_file_actions[i])->name, self->file_labels[i],
            TORIRS_CHROME_LABEL_MAX);
        self->file_rows[i] = self->file_labels[i];
    }
    self->file_count = FILE_COUNT;
    if( ui->recent.count > 0 )
    {
        snprintf(self->file_labels[self->file_count], TORIRS_CHROME_LABEL_MAX, "Recent squares");
        self->file_rows[self->file_count] = self->file_labels[self->file_count];
        self->file_count++;
        for( int i = 0; i < ui->recent.count && self->file_count < FILE_ROWS_MAX; i++ )
        {
            snprintf(self->file_labels[self->file_count], TORIRS_CHROME_LABEL_MAX, "  %s", ui->recent.keys[i]);
            self->file_rows[self->file_count] = self->file_labels[self->file_count];
            self->file_count++;
        }
    }
    self->recent_serial = ui->recent.serial;
    for( int i = 0; i < EDIT_COUNT; i++ )
    {
        edp_hotkey_row(ui, k_edit_actions[i], Editor_HotkeyInfo(k_edit_actions[i])->name, self->edit_labels[i],
            TORIRS_CHROME_LABEL_MAX);
        self->edit_rows[i] = self->edit_labels[i];
    }
    /* The row says when the server cannot import (an older one), and a
     * click then says why rather than opening a panel that cannot plan. */
    self->import_shown = Editor_Import_Available(ui, NULL, 0);
    snprintf(self->edit_labels[EDIT_IMPORT_ROW], TORIRS_CHROME_LABEL_MAX, "%s",
        self->import_shown ? "Import chunk..." : "Import chunk... (server cannot)");
    self->edit_rows[EDIT_IMPORT_ROW] = self->edit_labels[EDIT_IMPORT_ROW];
    ToriRSChrome_DropdownSetOptions(ui->chrome, self->menu_file, self->file_rows, self->file_count, -1);
    ToriRSChrome_DropdownSetOptions(ui->chrome, self->menu_edit, self->edit_rows, EDIT_ROWS, -1);
    for( int i = 0; i < MENUBAR_LEVEL_BUTTONS; i++ )
    {
        char tip[TORIRS_CHROME_LABEL_MAX];
        edp_hotkey_tip(ui, k_level_actions[i], k_level_tips[i], tip, (int)sizeof(tip));
        ToriRSChrome_SetTooltip(ui->chrome, self->level_buttons[i], tip);
    }
    {
        char tip[TORIRS_CHROME_LABEL_MAX];
        edp_hotkey_tip(ui, EDITOR_HK_LEVEL_ABOVE, "Pinned: also draw the levels above", tip, (int)sizeof(tip));
        ToriRSChrome_SetTooltip(ui->chrome, self->button_above, tip);
    }
    for( int w = 0; w < EDITOR_UI_WORKSPACES; w++ )
    {
        char tip[TORIRS_CHROME_LABEL_MAX];
        edp_hotkey_tip(ui, EDITOR_HK_VIEW_WORKSPACE_BUILD + w, k_workspace_tips[w], tip, (int)sizeof(tip));
        ToriRSChrome_SetTooltip(ui->chrome, self->workspace_buttons[w], tip);
    }
    self->hint_serial = ui->hotkeys.serial;
}

/** Press the row's button for the edit level, light Above, and name the
 *  squares and the level in the World panel's title: "World - m72_56, 4 open
 *  (m72_56..m73_57) - level 1". Which square the view is on was not said
 *  anywhere on screen; the title is where the eye goes for it. */
static void
menubar_level_show(
    struct EditorUi* ui,
    struct MenuBarPanel* self)
{
    struct EditorUiPanel* world = Editor_UiFindPanel(ui, "world");
    int const level = ui->tools.edit_level;
    int const camera_square = menubar_camera_square(ui);

    for( int i = 0; i < MENUBAR_LEVEL_BUTTONS; i++ )
        ToriRSChrome_SetChecked(ui->chrome, self->level_buttons[i], i == level + 1);
    ToriRSChrome_SetChecked(ui->chrome, self->button_above, edp_level_showing_above(ui));
    ToriRSChrome_SetDisabled(ui->chrome, self->button_above, level < 0);
    if( world && world->chrome_panel >= 0 )
    {
        char title[TORIRS_CHROME_LABEL_MAX];
        char squares[TORIRS_CHROME_LABEL_MAX];
        char levels[24] = "";
        menubar_world_squares(ui, camera_square, squares, (int)sizeof(squares));
        if( level >= 0 && edp_level_showing_above(ui) )
            snprintf(levels, sizeof(levels), "level %d + above", level);
        else if( level >= 0 )
            snprintf(levels, sizeof(levels), "level %d", level);
        if( squares[0] && levels[0] )
            snprintf(title, sizeof(title), "World - %s - %s", squares, levels);
        else if( squares[0] || levels[0] )
            snprintf(title, sizeof(title), "World - %s", squares[0] ? squares : levels);
        else
            snprintf(title, sizeof(title), "World");
        ToriRSChrome_PanelSetTitle(ui->chrome, world->chrome_panel, title);
        snprintf(self->shown_title, sizeof(self->shown_title), "%s", title);
    }
    self->shown_level = level;
    self->shown_vis = ui->tools.vis_level;
    self->shown_cam_square = camera_square;
    self->shown_open = menubar_open_digest(ui);
}

static void
menubar_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct MenuBarPanel* self = opaque;

    int const width = ui->chrome->surface_w > 0 ? ui->chrome->surface_w : UITREE_LAYOUT_ROOT_W;

    if( self->hint_serial != ui->hotkeys.serial )
    {
        menubar_hints(ui, self);
        menubar_build_view(ui, self);
    }
    else if( self->recent_serial != ui->recent.serial || self->import_shown != Editor_Import_Available(ui, NULL, 0) )
        menubar_hints(ui, self);
    if( self->view_built_for != ui->panel_count || self->view_built_snap != ui->snap
        || self->view_built_compact != Editor_UiCompact(ui) * 4 + ui->compact_mode + 1
        || self->view_built_state != menubar_view_state(ui) || self->view_built_scale != ui->prefs.chrome_scale_q
        || self->view_built_auto != ui->scale_auto_q || self->view_built_touch != ui->scale_touch
        || self->view_built_text != ui->prefs.text_large || self->view_built_render != ui->prefs.text_smooth
        || self->view_built_serial
               != (ui->editor && ui->editor->view_state.initialised ? ui->editor->view_state.serial : 0) )
        menubar_build_view(ui, self);
    /* A level changed behind the row's back -- another window
     * (STATE_EDIT_LEVEL lands in edit_level alone) or a key: the cap follows
     * it as it does a press here. Idempotent after edp_level_set, which has
     * already moved the cap. */
    if( self->shown_level != ui->tools.edit_level && self->shown_level >= -1 )
        ui->tools.vis_level =
            edp_level_follow_vis(self->shown_level, ui->tools.vis_level, ui->tools.edit_level);
    {
        struct EditorUiPanel* world = Editor_UiFindPanel(ui, "world");
        int const retitled = world && world->chrome_panel >= 0 && world->chrome_panel != ui->solo_panel
                             && strcmp(ui->chrome->panels[world->chrome_panel].title, self->shown_title) != 0;
        if( self->shown_level != ui->tools.edit_level || self->shown_vis != ui->tools.vis_level
            || self->shown_cam_square != menubar_camera_square(ui) || self->shown_open != menubar_open_digest(ui)
            || retitled )
            menubar_level_show(ui, self);
    }
    if( self->shown_workspace != ui->workspace )
    {
        for( int w = 0; w < EDITOR_UI_WORKSPACES; w++ )
            ToriRSChrome_SetChecked(ui->chrome, self->workspace_buttons[w], w == ui->workspace);
        self->shown_workspace = ui->workspace;
    }
    /* The bar spans whatever the screen is now. */
    if( ui->chrome->panels[self->panel].fixed_w != width )
        ToriRSChrome_PanelSetFixedWidth(ui->chrome, self->panel, width);
}

/** File > Recent squares > row `index` (0 newest): open it as the picker's
 *  Open does (the save guard first), in its storage. */
static void
menubar_open_recent(
    struct EditorUi* ui,
    int index)
{
    struct EditorUiGuard guard;
    const struct Editor_Picker* picker;

    memset(&guard, 0, sizeof(guard));
    if( !Editor_RecentEntry(&ui->recent, index, &guard.map_x, &guard.map_z, guard.storage, (int)sizeof(guard.storage)) )
        return;
    guard.action = EDITOR_UI_GUARD_OPEN_SQUARE;
    picker = edp_squares_picker(ui);
    guard.storage_index = picker ? Editor_PickerStorageIndex(picker, guard.storage[0] ? guard.storage : "maps") : -1;
    (void)Editor_UiGuarded(ui, &guard);
}

static int
menubar_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct MenuBarPanel* self = opaque;
    int row;

    for( int i = 0; i < MENUBAR_LEVEL_BUTTONS; i++ )
        if( widget == self->level_buttons[i] )
        {
            edp_level_set(ui, i - 1);
            menubar_level_show(ui, self);
            return 1;
        }
    if( widget == self->button_above )
    {
        (void)edp_level_show_above(ui, !edp_level_showing_above(ui));
        menubar_level_show(ui, self);
        return 1;
    }
    for( int w = 0; w < EDITOR_UI_WORKSPACES; w++ )
        if( widget == self->workspace_buttons[w] )
        {
            (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_WORKSPACE_BUILD + w);
            return 1;
        }
    if( widget != self->menu_file && widget != self->menu_edit && widget != self->menu_view )
        return 0;
    row = ToriRSChrome_DropdownSelected(ui->chrome, widget);
    if( row < 0 )
        return 1;
    if( widget == self->menu_file && row < FILE_COUNT )
        (void)Editor_HotkeyRun(ui, k_file_actions[row]);
    else if( widget == self->menu_file && row < self->file_count )
        menubar_open_recent(ui, row == FILE_RECENT_HEADER ? 0 : row - FILE_RECENT_HEADER - 1);
    else if( widget == self->menu_edit && row < EDIT_COUNT )
        (void)Editor_HotkeyRun(ui, k_edit_actions[row]);
    else if( widget == self->menu_edit && row == EDIT_IMPORT_ROW )
        (void)Editor_Import_Show(ui);
    else if( widget == self->menu_view && row >= self->view_panel_count && row < self->view_pref_first )
    {
        (void)Editor_HotkeyRun(ui, k_view_state_actions[row - self->view_panel_count]);
        menubar_build_view(ui, self);
    }
    else if( widget == self->menu_view && row >= self->view_pref_first && row < self->view_layout_first )
    {
        (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_SCALE_AUTO + (row - self->view_pref_first));
        menubar_build_view(ui, self);
    }
    else if( widget == self->menu_view && row == self->view_layout_first + VIEW_HIDE )
        (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_HIDE_PANELS);
    else if( widget == self->menu_view && row == self->view_layout_first + VIEW_COMPACT )
    {
        (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_COMPACT);
        menubar_build_view(ui, self);
    }
    else if( widget == self->menu_view && row == self->view_layout_first + VIEW_RESET_GROUPS )
    {
        Editor_UiResetGroups(ui);
        Editor_UiLog(ui, "editor: every panel back in its default group");
    }
    else if( widget == self->menu_view && row == self->view_layout_first + VIEW_RESET_LAYOUT )
        (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_RESET_LAYOUT);
    else if( widget == self->menu_view && row == self->view_layout_first + VIEW_SNAP )
    {
        (void)Editor_HotkeyRun(ui, EDITOR_HK_VIEW_SNAP);
        menubar_build_view(ui, self);
    }
    else if( widget == self->menu_view && row < self->view_panel_count )
    {
        struct EditorUiPanel* target = &ui->panels[self->view_targets[row]];
        int const panel = target->chrome_panel;
        ToriRSChrome_PanelSetVisible(ui->chrome, panel, !ui->chrome->panels[panel].visible);
    }
    return 1;
}

static void
menubar_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct MenuBarPanel* self = opaque;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, visible);
}

static void
menubar_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
}

void
Editor_MenuBar_Register(struct EditorUi* ui)
{
    struct MenuBarPanel* self;
    struct EditorUiPanel desc;

    assert(ui);

    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->view_built_for = -1;
    self->panel =
        ToriRSChrome_PanelAdd(ui->chrome, TORIRS_CHROME_PANEL_MENUBAR, 0, 0, UITREE_LAYOUT_ROOT_W, "");
    assert(self->panel >= 0);
    self->menu_file = ToriRSChrome_MenuDrop(ui->chrome, self->panel, "File", NULL, 0);
    self->menu_edit = ToriRSChrome_MenuDrop(ui->chrome, self->panel, "Edit", NULL, 0);
    self->menu_view = ToriRSChrome_MenuDrop(ui->chrome, self->panel, "View", NULL, 0);
    /* The two words that name a group are CAPTIONS, not items: under the
     * editor's theme the chrome draws each small and dim after a rule, so the
     * bar reads as three groups -- the menus, the level, the workspace --
     * instead of one row of fifteen words (2026-11-09). The spaces a caption
     * starts with are the room that rule stands in. */
    self->label_level = ToriRSChrome_Label(ui->chrome, self->panel, "   Level");
    ToriRSChrome_LabelSetCaption(ui->chrome, self->label_level, 1);
    for( int i = 0; i < MENUBAR_LEVEL_BUTTONS; i++ )
        self->level_buttons[i] = ToriRSChrome_MenuItem(ui->chrome, self->panel, k_level_buttons[i]);
    self->button_above = ToriRSChrome_MenuItem(ui->chrome, self->panel, "Above");
    self->label_workspace = ToriRSChrome_Label(ui->chrome, self->panel, "   Workspace");
    ToriRSChrome_LabelSetCaption(ui->chrome, self->label_workspace, 1);
    for( int w = 0; w < EDITOR_UI_WORKSPACES; w++ )
        self->workspace_buttons[w] = ToriRSChrome_MenuItem(ui->chrome, self->panel, Editor_UiWorkspaceTitle(w));
    self->shown_workspace = -1;
    menubar_hints(ui, self);
    self->shown_level = -2;
    self->shown_vis = -2;
    self->shown_cam_square = -2;
    self->shown_open = 0;
    self->shown_title[0] = '\0';
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "menubar";
    /* Shown and hidden with the editor, but not a View-menu row: hiding the
     * menu from the menu would leave no way back. */
    desc.title = NULL;
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = menubar_tick;
    desc.activate = menubar_activate;
    desc.destroy = menubar_destroy;
    desc.set_visible = menubar_set_visible;
    Editor_UiAddPanel(ui, &desc);
}
