/*
 * The tool rail: a vertical TOOLBAR of the baked tool icons, one per
 * enum Editor_Tool. Exclusive: the armed tool's button is PRESSED, and it
 * follows TORIRSMAPED_STATE_TOOL, so a tool armed in another window of the
 * Client presses here too. A command strip (Save, RUN, the New square
 * button, the square picker) hangs under the tools: RUN sits in the rail
 * the way a debugger's run button sits in its toolbar (the owner, 2026-11-06),
 * pressed from any workspace without the Live panel open.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/live/live_panel.h"
#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_icons.h"

#include <stdio.h>
#include <string.h>

/* One disc per tool, no two alike: the world map's own where it has a word
 * for the tool, a disc drawn on its plate where it does not (spritebake
 * --disc; docs/MAPED_DESIGN.html #chrome). */
static const int k_tool_icons[EDITOR_TOOL_COUNT] = {
    [EDITOR_TOOL_SELECT] = TORIRS_CHROME_SKIN_TOOL_SELECT,
    [EDITOR_TOOL_RECT_SELECT] = TORIRS_CHROME_SKIN_TOOL_RECT,
    [EDITOR_TOOL_HEIGHT] = TORIRS_CHROME_SKIN_TOOL_HEIGHT,
    [EDITOR_TOOL_FLATTEN] = TORIRS_CHROME_SKIN_TOOL_FLATTEN,
    [EDITOR_TOOL_SMOOTH] = TORIRS_CHROME_SKIN_TOOL_SMOOTH,
    [EDITOR_TOOL_PAINT_UNDERLAY] = TORIRS_CHROME_SKIN_TOOL_PAINT_UNDERLAY,
    [EDITOR_TOOL_PAINT_OVERLAY] = TORIRS_CHROME_SKIN_TOOL_PAINT_OVERLAY,
    [EDITOR_TOOL_PAINT_FLAGS] = TORIRS_CHROME_SKIN_TOOL_FLAGS,
    [EDITOR_TOOL_LOC_PLACE] = TORIRS_CHROME_SKIN_TOOL_PLACE,
    [EDITOR_TOOL_LOC_MOVE] = TORIRS_CHROME_SKIN_TOOL_MOVE,
    [EDITOR_TOOL_LOC_ROTATE] = TORIRS_CHROME_SKIN_TOOL_ROTATE,
    [EDITOR_TOOL_LOC_DELETE] = TORIRS_CHROME_SKIN_TOOL_DELETE,
    [EDITOR_TOOL_PLACE_PLAYER] = TORIRS_CHROME_SKIN_TOOL_PLACE_PLAYER,
    [EDITOR_TOOL_PAINT_PATH] = TORIRS_CHROME_SKIN_TOOL_PAINT_PATH,
    [EDITOR_TOOL_NOISE] = TORIRS_CHROME_SKIN_TOOL_ROUGHEN,
    [EDITOR_TOOL_SCATTER] = TORIRS_CHROME_SKIN_TOOL_SCATTER,
    [EDITOR_TOOL_PLATEAU] = TORIRS_CHROME_SKIN_TOOL_PLATEAU,
    /* The Region tools lay the overlay brush's paint, shaped; Tidy smooths
     * what is laid. */
    [EDITOR_TOOL_REGION] = TORIRS_CHROME_SKIN_TOOL_REGION,
    [EDITOR_TOOL_LASSO] = TORIRS_CHROME_SKIN_TOOL_LASSO,
    [EDITOR_TOOL_TIDY] = TORIRS_CHROME_SKIN_TOOL_TIDY,
    /* The hammer the skin baked for "build": it had no tool until this. */
    [EDITOR_TOOL_BUILDING] = TORIRS_CHROME_SKIN_BUILD,
};

/* The same tools in the icon face (ui/torirs_chrome_icons.h), which is what
 * a theme with one draws instead of the disc (ToriRSChrome_IconButtonSetGlyph;
 * the editor's own theme, 2026-11-09): twenty discs told apart by a letter
 * became twenty pictures of what each tool does. The discs above stay for the
 * game's skin, which has no icon face. */
static const char* const k_tool_glyphs[EDITOR_TOOL_COUNT] = {
    [EDITOR_TOOL_SELECT] = TORIRS_CHROME_ICON_TOOL_SELECT,
    [EDITOR_TOOL_RECT_SELECT] = TORIRS_CHROME_ICON_TOOL_RECT,
    [EDITOR_TOOL_HEIGHT] = TORIRS_CHROME_ICON_TOOL_HEIGHT,
    [EDITOR_TOOL_FLATTEN] = TORIRS_CHROME_ICON_TOOL_FLATTEN,
    [EDITOR_TOOL_SMOOTH] = TORIRS_CHROME_ICON_TOOL_SMOOTH,
    [EDITOR_TOOL_PAINT_UNDERLAY] = TORIRS_CHROME_ICON_TOOL_PAINT_UNDERLAY,
    [EDITOR_TOOL_PAINT_OVERLAY] = TORIRS_CHROME_ICON_TOOL_PAINT_OVERLAY,
    [EDITOR_TOOL_PAINT_FLAGS] = TORIRS_CHROME_ICON_TOOL_FLAGS,
    [EDITOR_TOOL_LOC_PLACE] = TORIRS_CHROME_ICON_TOOL_PLACE,
    [EDITOR_TOOL_LOC_MOVE] = TORIRS_CHROME_ICON_TOOL_MOVE,
    [EDITOR_TOOL_LOC_ROTATE] = TORIRS_CHROME_ICON_TOOL_ROTATE,
    [EDITOR_TOOL_LOC_DELETE] = TORIRS_CHROME_ICON_TOOL_DELETE,
    [EDITOR_TOOL_PLACE_PLAYER] = TORIRS_CHROME_ICON_TOOL_PLACE_PLAYER,
    [EDITOR_TOOL_PAINT_PATH] = TORIRS_CHROME_ICON_TOOL_PAINT_PATH,
    [EDITOR_TOOL_NOISE] = TORIRS_CHROME_ICON_TOOL_ROUGHEN,
    [EDITOR_TOOL_SCATTER] = TORIRS_CHROME_ICON_TOOL_SCATTER,
    [EDITOR_TOOL_PLATEAU] = TORIRS_CHROME_ICON_TOOL_PLATEAU,
    [EDITOR_TOOL_REGION] = TORIRS_CHROME_ICON_TOOL_REGION,
    [EDITOR_TOOL_LASSO] = TORIRS_CHROME_ICON_TOOL_LASSO,
    [EDITOR_TOOL_TIDY] = TORIRS_CHROME_ICON_TOOL_TIDY,
    [EDITOR_TOOL_BUILDING] = TORIRS_CHROME_ICON_BUILD,
};

/* What the next click does. The chord is not part of the text: the badge in
 * the icon box's corner wears the first one and the tooltip ends with every
 * one as a keycap (ToriRSChrome_SetTooltipChord). */
static const char* const k_tool_tips[EDITOR_TOOL_COUNT] = {
    [EDITOR_TOOL_SELECT] = "Select: click a loc or a tile; Shift-click adds locs",
    [EDITOR_TOOL_RECT_SELECT] = "Rectangle: copy, paste, fill, clear",
    [EDITOR_TOOL_HEIGHT] = "Height: pull to the grid; Ctrl/Cmd+wheel moves it",
    [EDITOR_TOOL_FLATTEN] = "Flatten to the first tile's height",
    [EDITOR_TOOL_SMOOTH] = "Smooth toward the neighbours",
    [EDITOR_TOOL_PAINT_UNDERLAY] = "Paint the palette's underlay",
    [EDITOR_TOOL_PAINT_OVERLAY] = "Paint the palette's overlay and shape",
    [EDITOR_TOOL_PAINT_FLAGS] = "Paint the tile flags",
    [EDITOR_TOOL_LOC_PLACE] = "Place the catalog's pick",
    [EDITOR_TOOL_LOC_MOVE] = "Move the selected locs here",
    [EDITOR_TOOL_LOC_ROTATE] = "Rotate the clicked loc",
    [EDITOR_TOOL_LOC_DELETE] = "Delete the clicked loc",
    [EDITOR_TOOL_PLACE_PLAYER] = "Place the play account on the tile",
    [EDITOR_TOOL_PAINT_PATH] = "Lay a path of the palette's overlay (Terrain: dirt or pavement)",
    [EDITOR_TOOL_NOISE] = "Roughen the terrain (seeded noise, the step its amplitude)",
    [EDITOR_TOOL_SCATTER] = "Scatter the selected locs (else the pick); Alt-drag erases",
    [EDITOR_TOOL_PLATEAU] = "Plateau: a flat top at the first tile, a smoothed skirt",
    [EDITOR_TOOL_REGION] = "Region: paint the overlay, edge cut to shapes; Alt takes off",
    [EDITOR_TOOL_LASSO] = "Lasso: draw a loop (or click corners) to fill with the overlay",
    [EDITOR_TOOL_TIDY] = "Tidy: click an overlay to smooth its stepped edge",
    [EDITOR_TOOL_BUILDING] = "Building: drag a house; click a wall for a door or window",
};

struct ToolRailPanel
{
    int panel;
    int buttons[EDITOR_TOOL_COUNT];
    int button_save;
    int button_run;
    int button_new;
    int button_squares;
    enum Editor_Tool shown;
    /** The history's serial the loc selection was last checked against the
     *  document at (toolrail_selection_follow). */
    uint32_t selection_serial;
    /** Editor_Live_Busy as the RUN button last showed it (disabled while a
     *  RUN or a build is in flight). */
    int run_busy_shown;
    /** ui->hotkeys.serial the badges and tips were labelled from. */
    uint32_t hint_serial;
};

/** Each tool wears its chord as a badge and says it after its tooltip; the
 *  command icons say theirs in the tooltip only (their boxes are the tools'
 *  size, and "Ctrl+S" would cover the icon). From the hotkey table, again
 *  whenever its serial moves. */
static void
toolrail_hints(
    struct EditorUi* ui,
    struct ToolRailPanel* self)
{
    for( int t = 0; t < EDITOR_TOOL_COUNT; t++ )
    {
        ToriRSChrome_SetTooltip(ui->chrome, self->buttons[t], k_tool_tips[t]);
        edp_iconbutton_chord(ui, self->buttons[t], (enum Editor_HotkeyAction)(EDITOR_HK_TOOL_SELECT + t));
    }
    ToriRSChrome_SetTooltip(ui->chrome, self->button_save, "Save every changed document");
    edp_tooltip_chord(ui, self->button_save, EDITOR_HK_FILE_SAVE_ALL);
    ToriRSChrome_SetTooltip(ui->chrome, self->button_run, "RUN: save all, build, reload the lane and the play client");
    edp_tooltip_chord(ui, self->button_run, EDITOR_HK_FILE_RUN);
    ToriRSChrome_SetTooltip(ui->chrome, self->button_new, "New square: coordinates, storage");
    edp_tooltip_chord(ui, self->button_new, EDITOR_HK_FILE_NEW);
    ToriRSChrome_SetTooltip(ui->chrome, self->button_squares, "Show / hide the square picker");
    edp_tooltip_chord(ui, self->button_squares, EDITOR_HK_VIEW_SQUARES);
    self->hint_serial = ui->hotkeys.serial;
}

static void
toolrail_press(
    struct EditorUi* ui,
    struct ToolRailPanel* self)
{
    for( int t = 0; t < EDITOR_TOOL_COUNT; t++ )
        ToriRSChrome_SetChecked(ui->chrome, self->buttons[t], t == (int)ui->tools.tool);
    self->shown = ui->tools.tool;
}

/**
 * The loc selection follows the document: whenever the history moved (an
 * edit, an Undo, a Redo, here or in another window) the selected locs that
 * are no longer there leave the selection (Editor_LocSelectionPrune). Here
 * because the rail is the one module every window of the editor has, and the
 * selection is the tools' -- nothing else ticks for it. Nothing is read on a
 * frame where the history stood still.
 */
static void
toolrail_selection_follow(
    struct EditorUi* ui,
    struct ToolRailPanel* self)
{
    const struct Editor_History* history;
    int kept;

    if( !ui->editor )
        return;
    history = Editor_GetHistory(ui->editor);
    if( !history || history->serial == self->selection_serial )
        return;
    self->selection_serial = history->serial;
    /* A stroke in progress re-points the selection itself when it ends. */
    if( ui->tools.loc_count == 0 || ui->tools.stroke_open )
        return;
    kept = Editor_LocSelectionPrune(&ui->editor->doc, ui->tools.locs, ui->tools.loc_count);
    if( kept == ui->tools.loc_count )
        return;
    ui->tools.loc_count = kept;
    if( ui->hooks.selection_changed )
        ui->hooks.selection_changed(ui->hooks_user);
}

static void
toolrail_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct ToolRailPanel* self = opaque;
    toolrail_selection_follow(ui, self);
    if( self->shown != ui->tools.tool )
        toolrail_press(ui, self);
    if( self->hint_serial != ui->hotkeys.serial )
        toolrail_hints(ui, self);
    {
        /* A window with no Live panel (no editor server) keeps the button:
         * its press says so in the console. */
        int const busy = Editor_Live_Busy(ui) > 0;
        if( busy != self->run_busy_shown )
        {
            ToriRSChrome_SetDisabled(ui->chrome, self->button_run, busy);
            self->run_busy_shown = busy;
        }
    }
}

static int
toolrail_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct ToolRailPanel* self = opaque;

    for( int t = 0; t < EDITOR_TOOL_COUNT; t++ )
    {
        if( widget != self->buttons[t] )
            continue;
        Editor_UiSetTool(ui, (enum Editor_Tool)t);
        toolrail_press(ui, self);
        return 1;
    }
    if( widget == self->button_save )
    {
        int const stale = edp_tables_dirty(ui);
        int const saved = ui->editor ? Editor_SaveAll(ui->editor) : -1;
        if( saved < 0 )
            Editor_UiLog(ui, "editor: read-only session, nothing saved");
        else
        {
            Editor_UiLog(ui, "editor: saved %d document(s) as text", saved);
            edp_note_frozen_unsaved(ui);
            if( stale && saved > 0 )
                edp_note_tables_stale(ui);
        }
        return 1;
    }
    if( widget == self->button_run )
    {
        (void)Editor_Live_Run(ui);
        return 1;
    }
    if( widget == self->button_new )
    {
        char key[EDITOR_DOC_KEY_MAX];
        Editor_NewSquare_Open(
            ui, EDITOR_NEW_SQUARE_NEW, Editor_SquarePicker_SelectionKey(ui, key, (int)sizeof(key)) ? key : NULL);
        return 1;
    }
    if( widget == self->button_squares )
    {
        /* The picker and its map window open and close together. */
        struct EditorUiPanel* picker = Editor_UiFindPanel(ui, "squares");
        struct EditorUiPanel* map = Editor_UiFindPanel(ui, "squaremap");
        if( picker && picker->chrome_panel >= 0 )
        {
            int const show = !ui->chrome->panels[picker->chrome_panel].visible;
            ToriRSChrome_PanelSetVisible(ui->chrome, picker->chrome_panel, show);
            if( map && map->chrome_panel >= 0 )
                ToriRSChrome_PanelSetVisible(ui->chrome, map->chrome_panel, show);
        }
        return 1;
    }
    return 0;
}

static void
toolrail_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct ToolRailPanel* self = opaque;
    if( visible )
        toolrail_press(ui, self);
}

static void
toolrail_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
}

int
Editor_ToolRail_ButtonCount(void)
{
    return EDITOR_TOOL_COUNT + 4;
}

void
Editor_ToolRail_Register(struct EditorUi* ui)
{
    struct ToolRailPanel* self;
    struct EditorUiPanel desc;
    int icon_w = 0;
    int icon_h = 0;

    assert(ui);

    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->shown = EDITOR_TOOL_COUNT;
    ToriRSChrome_SkinSlotSize(TORIRS_CHROME_SKIN_TOOL_SELECT, &icon_w, &icon_h);
    (void)icon_h;

    /* Fixed width of one button: the strip wraps into a column. One column
     * is the 32 px icon box plus the strip's padding (2 px gap + 1 px rule)
     * on each side; at exactly 32 the box is clipped to half an icon. */
    self->panel = ToriRSChrome_PanelAdd(
        ui->chrome, TORIRS_CHROME_PANEL_TOOLBAR, edp_px(ui, EDP_RAIL_X), edp_px(ui, EDP_TOP_Y),
        edp_px(ui, 38), "Tools");
    assert(self->panel >= 0);
    for( int t = 0; t < EDITOR_TOOL_COUNT; t++ )
    {
        self->buttons[t] =
            ToriRSChrome_IconButton(ui->chrome, self->panel, k_tool_icons[t], Editor_ToolName(t));
        assert(k_tool_glyphs[t]);
        ToriRSChrome_IconButtonSetGlyph(ui->chrome, self->buttons[t], k_tool_glyphs[t]);
    }
    self->button_save = ToriRSChrome_IconButton(ui->chrome, self->panel, TORIRS_CHROME_SKIN_SAVE, "Save");
    ToriRSChrome_IconButtonSetGlyph(ui->chrome, self->button_save, TORIRS_CHROME_ICON_SAVE);
    self->button_run = ToriRSChrome_IconButton(ui->chrome, self->panel, TORIRS_CHROME_SKIN_RUN, "Run");
    ToriRSChrome_IconButtonSetGlyph(ui->chrome, self->button_run, TORIRS_CHROME_ICON_RUN);
    /* The design's New button lives in the picker; it is here too because a
     * new square is the first thing an empty session wants. Its glyph is a
     * plus (a new one); the skin's is the hammer it always wore. */
    self->button_new = ToriRSChrome_IconButton(ui->chrome, self->panel, TORIRS_CHROME_SKIN_BUILD, "New square");
    ToriRSChrome_IconButtonSetGlyph(ui->chrome, self->button_new, TORIRS_CHROME_ICON_PLUS);
    /* The square picker is a map of the squares: the map glyph, where the
     * skin has the search glass. */
    self->button_squares =
        ToriRSChrome_IconButton(ui->chrome, self->panel, TORIRS_CHROME_SKIN_SEARCH, "Squares");
    ToriRSChrome_IconButtonSetGlyph(ui->chrome, self->button_squares, TORIRS_CHROME_ICON_MAP);
    toolrail_hints(ui, self);
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "toolrail";
    desc.title = "Tools";
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = toolrail_tick;
    desc.activate = toolrail_activate;
    desc.set_visible = toolrail_set_visible;
    desc.destroy = toolrail_destroy;
    Editor_UiAddPanel(ui, &desc);
}
