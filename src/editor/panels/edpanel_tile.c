/*
 * The Tile panel (design doc "Changing collision"): "why is this tile
 * blocked", as a dockable panel rather than the World view's readout.
 *
 * It describes the selected tile, else the tile under the World view's
 * pointer, on the active level (editor_ui.h tile_inspect, over the collision
 * inspector in app/app_mapeditor_overlay.c), and keeps showing the last tile
 * it had while the pointer is over the panel itself, so its buttons can be
 * reached. Rows: the cache, drawn and collision level; the collision word and
 * what explains it; the map's flags per cache level; any bits nothing listed
 * explains (shown, never dropped), or that the tile is on the loaded window's
 * edge; then one button per contributing loc (name, shape, rotation,
 * blockwalk, blockrange, active, the bits it puts here). A loc button picks
 * the loc the action buttons act on: Toggle block flag (a map edit, one undo
 * step), Select this loc, Open this loc's record, Open config (the Links
 * action on the selected loc).
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_hotkeys.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <string.h>

enum
{
    TILE_LOC_ROWS = 6,
};

struct TilePanel
{
    int panel;
    /** Shown since the editor opened: only then does the editor showing its
     *  panels show this one again (tile_set_visible). */
    int wanted;
    int row_head;
    int row_levels;
    int row_flags;
    int row_map;
    int row_rest;
    int button_loc[TILE_LOC_ROWS];
    int button_block;
    int button_select;
    int button_record;
    int button_config;
    int row_note;

    /** The tile shown (valid once one was), and the loc picked of it. */
    int valid;
    int x;
    int z;
    int level;
    int picked;
    struct EditorCollInspect inspect;
};

static void
tile_settings_text(
    int settings,
    char* out,
    size_t size)
{
    snprintf(out, size, "%s%s%s%s%s", settings & 1 ? "B" : "", settings & 2 ? "L" : "", settings & 4 ? "R" : "",
        settings & 8 ? "V" : "", (settings & 15) ? "" : "-");
}

/** Every row from self->inspect. */
static void
tile_show(
    struct EditorUi* ui,
    struct TilePanel* self)
{
    const struct EditorCollInspect* in = &self->inspect;
    char line[TORIRS_CHROME_LABEL_MAX];
    char s[4][8];

    snprintf(line, sizeof(line), "Tile %d,%d on level %d", self->x, self->z, self->level);
    ToriRSChrome_SetText(ui->chrome, self->row_head, line);
    snprintf(line, sizeof(line), "cache level %d, drawn %d, collision %d%s", in->cache_level, in->level, in->level,
        in->link_below ? " (bridge)" : "");
    ToriRSChrome_SetText(ui->chrome, self->row_levels, line);
    snprintf(line, sizeof(line), "collision 0x%x, explained 0x%x", in->flags < 0 ? 0 : in->flags, in->explained);
    ToriRSChrome_SetText(ui->chrome, self->row_flags, line);
    for( int c = 0; c < 4; c++ )
        tile_settings_text(in->settings[c], s[c], sizeof(s[c]));
    snprintf(line, sizeof(line), "map flags c0 %s c1 %s c2 %s c3 %s", s[0], s[1], s[2], s[3]);
    ToriRSChrome_SetText(ui->chrome, self->row_map, line);
    if( in->window_edge )
        snprintf(line, sizeof(line), "edge of the loaded window: approximate");
    else if( in->unexplained && in->records_loading )
        snprintf(line, sizeof(line), "unexplained 0x%x: %d loc records loading", in->unexplained, in->records_loading);
    else if( in->unexplained )
        snprintf(line, sizeof(line), "unexplained bits 0x%x (no listed cause)", in->unexplained);
    else if( in->flags > 0 )
        snprintf(line, sizeof(line), "every set bit is explained below");
    else
        snprintf(line, sizeof(line), "open: nothing blocks this tile");
    ToriRSChrome_SetText(ui->chrome, self->row_rest, line);
    if( self->picked >= in->contributor_count )
        self->picked = in->contributor_count > 0 ? 0 : -1;
    for( int i = 0; i < TILE_LOC_ROWS; i++ )
    {
        if( i < in->contributor_count )
        {
            const struct EditorCollContributor* c = &in->contributors[i];
            snprintf(line, sizeof(line), "%s%.16s #%d sh%d r%d w%d rg%d a%d 0x%x", i == self->picked ? "> " : "",
                c->loc.name, c->loc.resolved_id ? c->loc.resolved_id : c->loc.loc_id, c->loc.shape, c->loc.rotation,
                c->loc.blockwalk, c->loc.blockrange, c->loc.active, c->bits);
            ToriRSChrome_SetText(ui->chrome, self->button_loc[i], line);
            ToriRSChrome_SetDisabled(ui->chrome, self->button_loc[i], 0);
        }
        else
        {
            ToriRSChrome_SetText(ui->chrome, self->button_loc[i], i == 0 ? "(no loc reaches this tile)" : " ");
            ToriRSChrome_SetDisabled(ui->chrome, self->button_loc[i], 1);
        }
    }
    ToriRSChrome_SetDisabled(ui->chrome, self->button_select, self->picked < 0);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_record, self->picked < 0);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_config, self->picked < 0);
}

static void
tile_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct TilePanel* self = opaque;
    const struct EditorUiAppServices* services = &ui->app_services;
    struct EditorCollInspect fresh;
    int x;
    int z;
    int level;

    if( !ui->chrome->panels[self->panel].visible )
        return;
    self->wanted = 1;
    if( !services->tile_inspect )
    {
        ToriRSChrome_SetText(ui->chrome, self->row_head, "No world in this window");
        return;
    }
    /* A tile under the pointer or selected: that one. None (the pointer is
     * on a panel, this one included): the last one, read again so an edit
     * shows. */
    if( services->tile_inspect(services->user_data, &x, &z, &level, &fresh) )
    {
        if( !self->valid || x != self->x || z != self->z || level != self->level )
            self->picked = 0;
        self->valid = 1;
        self->x = x;
        self->z = z;
        self->level = level;
        self->inspect = fresh;
    }
    else if( !self->valid
             || !services->tile_inspect_at(services->user_data, self->x, self->z, self->level, &self->inspect) )
    {
        self->valid = 0;
        ToriRSChrome_SetText(ui->chrome, self->row_head, "Point at a tile in the World view, or select one");
        return;
    }
    tile_show(ui, self);
}

int
Editor_Tile_Act(
    struct EditorUi* ui,
    int action,
    char* message,
    size_t message_size)
{
    struct TilePanel* self = Editor_UiPanelSelf(ui, "tile");
    const struct EditorUiAppServices* services = &ui->app_services;
    int done;

    assert(ui);
    assert(message);
    if( !self || !self->valid || !services->tile_action )
    {
        snprintf(message, message_size, "the Tile panel has no tile");
        return 0;
    }
    if( action == EDITOR_TILE_ACT_OPEN_CONFIG )
    {
        /* Open config is the Links action on the selection: select the loc,
         * then run the action the hotkey and the Triggers panel run. */
        if( !services->tile_action(services->user_data, 1, self->x, self->z, self->level, self->picked, message,
                message_size) )
            return 0;
        (void)Editor_HotkeyRun(ui, EDITOR_HK_LINK_OPEN_CONFIG);
        snprintf(message, message_size, "Open config of %s: see the status line",
            self->inspect.contributors[self->picked].loc.name);
        return 1;
    }
    done = services->tile_action(services->user_data, action, self->x, self->z, self->level,
        action == EDITOR_TILE_ACT_TOGGLE_BLOCK ? 0 : self->picked, message, message_size);
    Editor_UiStatus(ui, "Tile: %s", message);
    return done;
}

int
Editor_Tile_Pick(
    struct EditorUi* ui,
    int index)
{
    struct TilePanel* self = Editor_UiPanelSelf(ui, "tile");
    assert(ui);
    if( !self || !self->valid || index < 0 || index >= self->inspect.contributor_count )
        return 0;
    self->picked = index;
    tile_show(ui, self);
    return 1;
}

static int
tile_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct TilePanel* self = opaque;
    char message[192];

    for( int i = 0; i < TILE_LOC_ROWS; i++ )
        if( widget == self->button_loc[i] )
        {
            (void)Editor_Tile_Pick(ui, i);
            return 1;
        }
    if( widget == self->button_block )
        (void)Editor_Tile_Act(ui, EDITOR_TILE_ACT_TOGGLE_BLOCK, message, sizeof(message));
    else if( widget == self->button_select )
        (void)Editor_Tile_Act(ui, EDITOR_TILE_ACT_SELECT_LOC, message, sizeof(message));
    else if( widget == self->button_record )
        (void)Editor_Tile_Act(ui, EDITOR_TILE_ACT_OPEN_RECORD, message, sizeof(message));
    else if( widget == self->button_config )
        (void)Editor_Tile_Act(ui, EDITOR_TILE_ACT_OPEN_CONFIG, message, sizeof(message));
    else
        return 0;
    return 1;
}

/** The editor opening shows every registry panel; this one only when it was
 *  open (or asked for) before, as Triggers, Record and Minimap do. Shown at
 *  every boot it stood beside the column where the Preview goes
 *  (test-editor-panels) and moved test-editor-workbench's registry goldens. */
static void
tile_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct TilePanel* self = opaque;
    if( visible && !self->wanted )
        ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
}

static void
tile_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
}

void
Editor_Tile_Register(struct EditorUi* ui)
{
    struct TilePanel* self;
    struct EditorUiPanel desc;
    struct ToriRSChrome* chrome;

    assert(ui);
    chrome = ui->chrome;
    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->picked = -1;
    self->panel = ToriRSChrome_PanelAdd(chrome, TORIRS_CHROME_PANEL_WINDOW, edp_px(ui, EDP_COL_X + EDP_COL_W + 8),
        edp_px(ui, EDP_TOP_Y + 60), edp_px(ui, EDP_COL_W + 120), "Tile");
    assert(self->panel >= 0);
    self->row_head = ToriRSChrome_Label(chrome, self->panel, "Point at a tile in the World view, or select one");
    self->row_levels = ToriRSChrome_Label(chrome, self->panel, " ");
    ToriRSChrome_SetTooltip(chrome, self->row_levels, "Under a bridge, cache level 1 is drawn and collides on 0");
    self->row_flags = ToriRSChrome_Label(chrome, self->panel, " ");
    self->row_map = ToriRSChrome_Label(chrome, self->panel, " ");
    ToriRSChrome_SetTooltip(chrome, self->row_map, "B block, L link below, R remove roof, V visible below");
    self->row_rest = ToriRSChrome_Label(chrome, self->panel, " ");
    ToriRSChrome_SetTooltip(chrome, self->row_rest, "Window edge tiles hold a sentinel, not the map");
    for( int i = 0; i < TILE_LOC_ROWS; i++ )
    {
        self->button_loc[i] = ToriRSChrome_Button(chrome, self->panel, " ");
        ToriRSChrome_SetTooltip(chrome, self->button_loc[i], "Pick this loc for the buttons below");
    }
    self->button_block = ToriRSChrome_Button(chrome, self->panel, "Toggle block flag");
    ToriRSChrome_SetTooltip(chrome, self->button_block, "The tile's Block setting: a map edit, one undo step");
    self->button_select = ToriRSChrome_Button(chrome, self->panel, "Select this loc");
    self->button_record = ToriRSChrome_Button(chrome, self->panel, "Open this loc's record");
    ToriRSChrome_SetTooltip(chrome, self->button_record, "blockwalk / blockrange there reach every placement");
    self->button_config = ToriRSChrome_Button(chrome, self->panel, "Open config");
    ToriRSChrome_SetTooltip(chrome, self->button_config, "Selects the loc, then Links: Open config");
    self->row_note = ToriRSChrome_Label(chrome, self->panel, "The view never writes flags; edit the map or the loc");
    /* Full-width plates: a loc row's text is the point of the button. */
    for( int i = 0; i < TILE_LOC_ROWS; i++ )
        ToriRSChrome_ButtonSetFill(chrome, self->button_loc[i], 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_block, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_select, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_record, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_config, 1);
    ToriRSChrome_PanelSetResizable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "tile";
    desc.title = "Tile inspector";
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = tile_tick;
    desc.activate = tile_activate;
    desc.destroy = tile_destroy;
    desc.set_visible = tile_set_visible;
    Editor_UiAddPanel(ui, &desc);
}
