/*
 * The Minimap view (design doc "The minimap view"; editor/editor_minimap.h):
 * the client's minimap of the loaded window at the view state's active
 * level, the World view's footprint and focus on it, and edits made on it.
 *
 *   picture   one scene sprite per 64-tile block (EditorUiAppServices
 *             minimap_blocks: the client's bake run without a player, dirty
 *             tiles redrawn after an edit, collision drawn into the pixels).
 *   tracking  the footprint outlined, the focus crossed; Follow (the view
 *             state's `follow`) scrolls to keep the footprint in view; Look's
 *             click or drag moves the World camera's focus (written through
 *             EditorViewStateLink_Set; the World moves to a focus it did not
 *             write). Follow off: a drag pans the well, a click still leads.
 *   overlays  the chunk grid (the view state's layer), square borders, a
 *             forked square's badge (stored under maps/<world>/), the "not on
 *             the world map" mark of a square edited this session, map icons
 *             from the open squares' marker locs (shape 22, mapfunction=).
 *             Halted zones and waiting changes: hooks, nothing sets them.
 *   edits     Paint floor (the Palette's picks), Place icon (a marker loc),
 *             Recolour floor (the reach, read; the write is not built), each
 *             stated with its reach before it is applied; every one refused
 *             on a labelled revision.
 *
 * The wheel zooms about the pointer; a trackpad scroll pans.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor_alloc.h"
#include "editor/editor_minimap.h"
#include "editor/editor_view_state.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    MINIMAP_WELL_H = 320,
    MINIMAP_REACH_ROWS = 4,
    /** A reach row's bytes: inside the chrome's 63. */
    MINIMAP_ROW_MAX = 60,
    MINIMAP_ICONS_MAX = 512,
    /** Pointer travel (well px) that makes a press a drag. */
    MINIMAP_DRAG_SLOP = 3,
    /** Ticks between icon rescans while a marker's record is still loading. */
    MINIMAP_ICON_RETRY_TICKS = 15,
};

#define MINIMAP_FOOTPRINT_COLOR 0xFFFFE040u
#define MINIMAP_FOCUS_COLOR 0xFFFFFFFFu
#define MINIMAP_SQUARE_COLOR 0xFF606060u
#define MINIMAP_CHUNK_COLOR 0xFF90F090u
#define MINIMAP_HOVER_COLOR 0xFF40D8E8u
#define MINIMAP_FORK_COLOR 0xFFFFB020u
#define MINIMAP_STALE_COLOR 0xFFFF6060u

struct MinimapIcon
{
    int x;
    int z;
    int level;
    int loc_id;
    int element;
};

struct MinimapPanel
{
    int panel;
    /** Shown since the editor opened (View > Minimap, a saved layout): the
     *  editor showing its panels shows this one again only then
     *  (minimap_set_visible). */
    int wanted;
    int row_status;
    int row_note;
    int check_follow;
    int radio_tool[EDITOR_MINIMAP_TOOL_COUNT];
    int row_reach[MINIMAP_REACH_ROWS];
    int button_new_floor;
    int row_new_icon;
    int graph;

    struct EditorMinimapView view;
    int view_valid;
    int tool;
    int icon_loc;

    struct EditorUiMinimapBlock blocks[EDITOR_MINIMAP_BLOCKS_MAX];
    int block_count;
    int base_x;
    int base_z;
    int size;
    /* The window the view was last centred for. */
    int window_x;
    int window_z;
    int window_size;

    struct MinimapIcon icons[MINIMAP_ICONS_MAX];
    int icon_count;
    int icons_missing;
    uint32_t icons_key;
    int icons_wait;

    /** Squares edited this session (dirty at any frame): their world map
     *  is stale. EditorMinimap_WorldMapRegenerated clears one. */
    int edited[EDITOR_DOC_MAX_SQUARES][2];
    int edited_count;

    int pressing;
    int press_x;
    int press_y;
    int last_x;
    int last_y;
    int dragged;
    int stroke;
    int paint_tile_x;
    int paint_tile_z;
    int hover_valid;
    int hover_x;
    int hover_z;

    char reach[EDITOR_MINIMAP_TEXT_MAX];
    int labelled;
    char label[64];
    int draw_us;
};

static struct EditorViewStateLink*
minimap_link(struct EditorUi* ui)
{
    if( !ui->editor || !ui->editor->view_state.initialised )
        return NULL;
    return &ui->editor->view_state;
}

/** Word-wrap `text` into the reach rows, each inside the chrome's label. */
static void
minimap_set_reach(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    const char* text)
{
    const char* at = text;

    snprintf(self->reach, sizeof(self->reach), "%s", text);
    for( int row = 0; row < MINIMAP_REACH_ROWS; row++ )
    {
        char line[MINIMAP_ROW_MAX + 1];
        size_t len = strlen(at);
        if( len > MINIMAP_ROW_MAX )
        {
            len = MINIMAP_ROW_MAX;
            while( len > 0 && at[len] != ' ' )
                len--;
            if( len == 0 )
                len = MINIMAP_ROW_MAX;
        }
        /* The last row takes what is left, cut with "..." itself rather
         * than by the chrome. */
        if( row == MINIMAP_REACH_ROWS - 1 && strlen(at) > MINIMAP_ROW_MAX )
        {
            memcpy(line, at, MINIMAP_ROW_MAX - 3);
            memcpy(line + MINIMAP_ROW_MAX - 3, "...", 4);
        }
        else
        {
            memcpy(line, at, len);
            line[len] = '\0';
        }
        ToriRSChrome_SetText(ui->chrome, self->row_reach[row], line[0] ? line : " ");
        at += len;
        while( *at == ' ' )
            at++;
    }
}

static int
minimap_well_w(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    int const scale = ToriRSChrome_Scale(ui->chrome);
    int const w = ui->chrome->widgets[self->graph].w / (scale > 0 ? scale : 1);
    return w > 32 ? w : EDP_COL_W - 16;
}

static int
minimap_well_h(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    int const scale = ToriRSChrome_Scale(ui->chrome);
    int const h = ui->chrome->widgets[self->graph].h / (scale > 0 ? scale : 1);
    return h > 32 ? h : MINIMAP_WELL_H;
}

/* ---- the edits ---------------------------------------------------------- */

static int
minimap_refuse_labelled(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    char* message,
    size_t message_size)
{
    if( !self->labelled )
        return 0;
    EditorMinimap_LabelledText(self->label, message, message_size);
    minimap_set_reach(ui, self, message);
    Editor_UiStatus(ui, "%.200s", message);
    return 1;
}

/** Move the World camera's focus to (x, z): the minimap leading. */
static int
minimap_lead(
    struct EditorUi* ui,
    int x,
    int z)
{
    struct EditorViewStateLink* link = minimap_link(ui);
    struct EditorViewState next;

    if( !link )
        return 0;
    next = link->state;
    next.focus_x = x;
    next.focus_z = z;
    return EditorViewStateLink_Set(link, &next);
}

int
Editor_Minimap_Paint(
    struct EditorUi* ui,
    const int* tiles_xz,
    int count,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    struct EditorViewStateLink* link = minimap_link(ui);
    int capacity;
    struct Editor_Cmd* commands;
    int made = 0;
    int applied;

    assert(ui);
    assert(tiles_xz);
    assert(message);
    if( !self || !link || !ui->editor )
    {
        snprintf(message, message_size, "Paint floor refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    EditorMinimap_PaintText(ui->tools.underlay_id, ui->tools.overlay_id, ui->tools.overlay_none, count, self->reach,
        sizeof(self->reach));
    minimap_set_reach(ui, self, self->reach);
    if( dry_run )
    {
        snprintf(message, message_size, "%s", self->reach);
        return 0;
    }
    if( ui->tools.underlay_id == 0 && ui->tools.overlay_id == 0 && !ui->tools.overlay_none )
    {
        snprintf(message, message_size, "Paint floor refused: pick an underlay or an overlay in the Palette first");
        return -1;
    }
    commands = edp_scratch(&capacity);
    for( int i = 0; i < count && made < capacity; i++ )
    {
        struct Editor_TileRect rect;
        rect.valid = 1;
        rect.x0 = rect.x1 = tiles_xz[i * 2];
        rect.z0 = rect.z1 = tiles_xz[i * 2 + 1];
        rect.level = link->state.active_level;
        made += Editor_TileRectFill(&ui->editor->doc, &rect, &ui->tools, &commands[made], capacity - made);
    }
    applied = edp_apply(ui, commands, made, "minimap paint");
    snprintf(message, message_size, "Paint floor: %d of %d tile%s changed on level %d (one undo step)", applied, count,
        count == 1 ? "" : "s", link->state.active_level);
    Editor_UiStatus(ui, "%s", message);
    return applied;
}

/** The marker loc to place: the chosen one, else the Catalog's pick when it
 *  is a loc with a mapfunction. Its mapelement into *out_element. */
static int
minimap_icon_loc(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    int* out_element)
{
    const struct EditorUiAppServices* services = &ui->app_services;
    int const candidates[2] = { self->icon_loc, ui->tools.pick_kind == 0 ? ui->tools.pick_id : -1 };

    *out_element = -1;
    for( int i = 0; i < 2; i++ )
    {
        struct ToriRS_Location* cfg;
        if( candidates[i] < 0 || !services->loc_record )
            continue;
        cfg = services->loc_record(services->user_data, candidates[i]);
        if( !cfg )
        {
            if( services->loc_request )
                services->loc_request(services->user_data, candidates[i]);
            continue;
        }
        if( cfg->map_function_id < 0 )
            continue;
        *out_element = cfg->map_function_id;
        return candidates[i];
    }
    return -1;
}

int
Editor_Minimap_PlaceIcon(
    struct EditorUi* ui,
    int loc_id,
    int x,
    int z,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    struct EditorViewStateLink* link = minimap_link(ui);
    int element = -1;
    int loc;
    int applied;

    assert(ui);
    assert(message);
    if( !self || !link || !ui->editor )
    {
        snprintf(message, message_size, "Place icon refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    if( loc_id >= 0 )
        self->icon_loc = loc_id;
    loc = minimap_icon_loc(ui, self, &element);
    EditorMinimap_IconText(loc, element, x, z, link->state.active_level, self->reach, sizeof(self->reach));
    minimap_set_reach(ui, self, self->reach);
    if( loc < 0 )
    {
        snprintf(message, message_size,
            "Place icon refused: loc %d is not a marker (no mapfunction=), or its record is still loading",
            self->icon_loc);
        return -1;
    }
    if( dry_run )
    {
        snprintf(message, message_size, "%s", self->reach);
        return 0;
    }
    /* A marker is a ground decoration: shape 22, rotation 0. */
    applied = edp_locs_place(ui, loc, 22, 0, x, z, link->state.active_level);
    snprintf(message, message_size, "Place icon: loc %d (mapelement %d) at %d,%d L%d %s", loc, element, x, z,
        link->state.active_level, applied > 0 ? "placed; Delete removes it" : "refused (see the status line)");
    return applied;
}

/** The floor at (x, z) on `level` in the open squares: 1 and kind (1
 *  overlay) and its .jm2 id. */
static int
minimap_floor_at(
    struct EditorUi* ui,
    int x,
    int z,
    int level,
    int* out_kind,
    int* out_id)
{
    struct Editor_Square* square = Editor_DocFindSquare(&ui->editor->doc, x / 64, z / 64);
    const struct Editor_Tile* tile;

    if( !square || !square->loaded )
        return 0;
    tile = &square->tiles[Editor_TileIndex(x % 64, z % 64, level)];
    if( tile->has_overlay && tile->overlay_id > 0 )
    {
        *out_kind = 1;
        *out_id = tile->overlay_id;
        return 1;
    }
    if( tile->underlay_id > 0 )
    {
        *out_kind = 0;
        *out_id = tile->underlay_id;
        return 1;
    }
    return 0;
}

int
Editor_Minimap_Recolour(
    struct EditorUi* ui,
    int x,
    int z,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    struct EditorViewStateLink* link = minimap_link(ui);
    int kind = 0;
    int id = 0;
    int here = 0;

    assert(ui);
    assert(message);
    if( !self || !link || !ui->editor )
    {
        snprintf(message, message_size, "Recolour refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    if( !minimap_floor_at(ui, x, z, link->state.active_level, &kind, &id) )
    {
        snprintf(message, message_size, "Recolour: %d,%d L%d has no floor in an open square", x, z,
            link->state.active_level);
        minimap_set_reach(ui, self, message);
        return -1;
    }
    /* The tiles of the loaded window that draw this floor, every level. */
    for( int s = 0; s < ui->editor->doc.square_count; s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        if( !square->loaded )
            continue;
        for( int t = 0; t < EDITOR_SQUARE_TILES; t++ )
        {
            const struct Editor_Tile* tile = &square->tiles[t];
            if( kind ? (tile->has_overlay && tile->overlay_id == id) : (tile->underlay_id == id) )
                here++;
        }
    }
    EditorMinimap_RecolourText(kind, id, self->label, here, -1, self->reach, sizeof(self->reach));
    minimap_set_reach(ui, self, self->reach);
    snprintf(message, message_size, "%s", self->reach);
    if( dry_run )
        return here;
    /* The record write (colour= / blendcolour= in the world's copy) is the
     * Palette's Recolour today, for floors the tree made; the minimap's own
     * write is not built. Say so rather than pretend. */
    snprintf(message, message_size,
        "Recolour from the minimap is not built yet: the Palette's Recolour sets colour= of a floor the tree made");
    Editor_UiStatus(ui, "%s", message);
    return -1;
}

int
Editor_Minimap_ClickTile(
    struct EditorUi* ui,
    int x,
    int z,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    int const xz[2] = { x, z };

    assert(ui);
    assert(message);
    if( !self )
    {
        snprintf(message, message_size, "this window has no Minimap view");
        return -1;
    }
    switch( self->tool )
    {
    case EDITOR_MINIMAP_TOOL_PAINT:
        return Editor_Minimap_Paint(ui, xz, 1, dry_run, message, message_size);
    case EDITOR_MINIMAP_TOOL_ICON:
        return Editor_Minimap_PlaceIcon(ui, -1, x, z, dry_run, message, message_size);
    case EDITOR_MINIMAP_TOOL_RECOLOUR:
        return Editor_Minimap_Recolour(ui, x, z, 1, message, message_size);
    default:
        break;
    }
    if( dry_run )
    {
        snprintf(message, message_size, "Look: moves the World camera's focus to %d,%d", x, z);
        return 0;
    }
    if( !minimap_lead(ui, x, z) )
    {
        snprintf(message, message_size, "Look: the focus is %d,%d already (or there is no session)", x, z);
        return 0;
    }
    snprintf(message, message_size, "Look: the World camera's focus moves to %d,%d", x, z);
    return 1;
}

/* ---- the picture -------------------------------------------------------- */

/** The open squares' marker locs: rescanned when the document moved. */
static void
minimap_icons_refresh(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    const struct EditorUiAppServices* services = &ui->app_services;
    const struct Editor_History* history = Editor_GetHistory(ui->editor);
    uint32_t key = history ? history->serial * 2654435761u : 0;

    for( int s = 0; s < ui->editor->doc.square_count; s++ )
        key += (uint32_t)ui->editor->doc.squares[s].loc_count * 40503u + (uint32_t)s;
    if( key == self->icons_key && !(self->icons_missing && --self->icons_wait <= 0) )
        return;
    self->icons_key = key;
    self->icons_wait = MINIMAP_ICON_RETRY_TICKS;
    self->icon_count = 0;
    self->icons_missing = 0;
    if( !services->loc_record )
        return;
    for( int s = 0; s < ui->editor->doc.square_count; s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        if( !square->loaded )
            continue;
        for( int i = 0; i < square->loc_count; i++ )
        {
            const struct Editor_Loc* loc = &square->locs[i];
            struct ToriRS_Location* cfg;
            if( loc->shape != 22 )
                continue;
            cfg = services->loc_record(services->user_data, loc->loc_id);
            if( !cfg )
            {
                if( services->loc_request )
                    services->loc_request(services->user_data, loc->loc_id);
                self->icons_missing++;
                continue;
            }
            if( cfg->map_function_id < 0 || self->icon_count >= MINIMAP_ICONS_MAX )
                continue;
            self->icons[self->icon_count].x = square->map_x * 64 + loc->x;
            self->icons[self->icon_count].z = square->map_z * 64 + loc->z;
            self->icons[self->icon_count].level = loc->level;
            self->icons[self->icon_count].loc_id = loc->loc_id;
            self->icons[self->icon_count].element = cfg->map_function_id;
            self->icon_count++;
        }
    }
}

/** The squares edited this session: dirty now, or dirty at some frame. */
static void
minimap_edited_follow(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    for( int s = 0; s < ui->editor->doc.square_count; s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        int known = 0;
        if( !square->loaded || !(square->dirty_map || square->dirty_loc) )
            continue;
        for( int i = 0; i < self->edited_count && !known; i++ )
            known = self->edited[i][0] == square->map_x && self->edited[i][1] == square->map_z;
        if( !known && self->edited_count < EDITOR_DOC_MAX_SQUARES )
        {
            self->edited[self->edited_count][0] = square->map_x;
            self->edited[self->edited_count][1] = square->map_z;
            self->edited_count++;
        }
    }
}

static int
minimap_square_edited(
    const struct MinimapPanel* self,
    int map_x,
    int map_z)
{
    for( int i = 0; i < self->edited_count; i++ )
        if( self->edited[i][0] == map_x && self->edited[i][1] == map_z )
            return 1;
    return 0;
}

void
Editor_Minimap_WorldMapRegenerated(
    struct EditorUi* ui,
    int map_x,
    int map_z)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");

    /* HOOK: world map regeneration (a later package) calls this for each
     * square it rebuilt; nothing does yet. */
    if( !self )
        return;
    for( int i = 0; i < self->edited_count; i++ )
        if( self->edited[i][0] == map_x && self->edited[i][1] == map_z )
        {
            self->edited[i][0] = self->edited[self->edited_count - 1][0];
            self->edited[i][1] = self->edited[self->edited_count - 1][1];
            self->edited_count--;
            return;
        }
}

static void
minimap_draw(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    const struct EditorViewState* st)
{
    const struct EditorUiAppServices* services = &ui->app_services;
    struct ToriRSChrome* chrome = ui->chrome;
    int const g = self->graph;
    int const zoom = self->view.zoom;
    int const w = self->view.well_w;
    int const h = self->view.well_h;
    int tx0;
    int tz1;
    int tx1;
    int tz0;
    int x;
    int y;
    int x2;
    int y2;

    ToriRSChrome_GraphBegin(chrome, g);
    ToriRSChrome_GraphRect(chrome, g, 0, 0, w, h, 0xFF000000u, 1, 0);
    for( int i = 0; i < self->block_count; i++ )
    {
        const struct EditorUiMinimapBlock* b = &self->blocks[i];
        EditorMinimap_TileToWell(&self->view, b->tile_x0, b->tile_z0 + EDITOR_MINIMAP_BLOCK - 1, &x, &y);
        if( x >= w || y >= h || x + EDITOR_MINIMAP_BLOCK * zoom <= 0 || y + EDITOR_MINIMAP_BLOCK * zoom <= 0 )
            continue;
        ToriRSChrome_GraphImage(chrome, g, x, y, EDITOR_MINIMAP_BLOCK * zoom, EDITOR_MINIMAP_BLOCK * zoom,
            b->scene_id, 0, b->version);
    }
    /* The visible tiles. */
    EditorMinimap_WellToTile(&self->view, 0, 0, &tx0, &tz1);
    EditorMinimap_WellToTile(&self->view, w - 1, h - 1, &tx1, &tz0);
    /* Chunk grid (the view state's layer), then square borders over it. */
    if( (st->layers & EDITOR_VIEW_STATE_LAYER_CHUNK_GRID) && zoom >= 2 )
    {
        for( int cx = (tx0 + 7) & ~7; cx <= tx1; cx += 8 )
        {
            EditorMinimap_TileToWell(&self->view, cx, tz0, &x, &y);
            ToriRSChrome_GraphLine(chrome, g, x, 0, x, h, MINIMAP_CHUNK_COLOR);
        }
        for( int cz = (tz0 + 7) & ~7; cz <= tz1; cz += 8 )
        {
            EditorMinimap_TileToWell(&self->view, tx0, cz - 1, &x, &y);
            ToriRSChrome_GraphLine(chrome, g, 0, y, w, y, MINIMAP_CHUNK_COLOR);
        }
    }
    for( int sx = (tx0 + 63) & ~63; sx <= tx1; sx += 64 )
    {
        EditorMinimap_TileToWell(&self->view, sx, tz0, &x, &y);
        ToriRSChrome_GraphLine(chrome, g, x, 0, x, h, MINIMAP_SQUARE_COLOR);
    }
    for( int sz = (tz0 + 63) & ~63; sz <= tz1; sz += 64 )
    {
        EditorMinimap_TileToWell(&self->view, tx0, sz - 1, &x, &y);
        ToriRSChrome_GraphLine(chrome, g, 0, y, w, y, MINIMAP_SQUARE_COLOR);
    }
    /* Map icons: the marker locs on the active level, centred on their tile
     * (the client nudges each up to 3 tiles off it at scene build; the
     * editor shows the tile the marker stands on). */
    for( int i = 0; i < self->icon_count; i++ )
    {
        const struct MinimapIcon* icon = &self->icons[i];
        int iw = 0;
        int ih = 0;
        int scene_id;
        if( icon->level != st->active_level || icon->x < tx0 || icon->x > tx1 || icon->z < tz0 || icon->z > tz1 )
            continue;
        EditorMinimap_TileToWell(&self->view, icon->x, icon->z, &x, &y);
        x += zoom / 2;
        y += zoom / 2;
        scene_id = services->mapelement_icon ? services->mapelement_icon(services->user_data, icon->element, &iw, &ih)
                                             : -1;
        if( scene_id > 0 )
            ToriRSChrome_GraphImage(chrome, g, x - iw / 2, y - ih / 2, iw, ih, scene_id, 0, 0);
        else
            ToriRSChrome_GraphRect(chrome, g, x - 2, y - 2, 5, 5, 0xFFFFFF00u, 1, 0);
    }
    /* Badges: a forked square, a square whose world map is stale. */
    for( int s = 0; s < ui->editor->doc.square_count; s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        int row = 0;
        if( !square->loaded )
            continue;
        EditorMinimap_TileToWell(&self->view, square->map_x * 64, square->map_z * 64 + 63, &x, &y);
        if( x >= w || y >= h || x + 64 * zoom < 0 || y + 64 * zoom < 0 )
            continue;
        if( strncmp(ui->editor->doc.square_storage[s], "maps/", 5) == 0 )
            ToriRSChrome_GraphText(chrome, g, x + 3, y + 12 + 12 * row++, MINIMAP_FORK_COLOR, "forked");
        if( minimap_square_edited(self, square->map_x, square->map_z) )
            ToriRSChrome_GraphText(chrome, g, x + 3, y + 12 + 12 * row++, MINIMAP_STALE_COLOR, "not on world map");
    }
    /* The World view's footprint and focus. */
    if( st->footprint_x0 <= st->footprint_x1 )
    {
        EditorMinimap_TileToWell(&self->view, st->footprint_x0 * 8, st->footprint_z1 * 8 + 7, &x, &y);
        EditorMinimap_TileToWell(&self->view, st->footprint_x1 * 8 + 8, st->footprint_z0 * 8 - 1, &x2, &y2);
        ToriRSChrome_GraphRect(chrome, g, x, y, x2 - x, y2 - y, MINIMAP_FOOTPRINT_COLOR, 0, 0);
    }
    EditorMinimap_TileToWell(&self->view, st->focus_x, st->focus_z, &x, &y);
    x += zoom / 2;
    y += zoom / 2;
    ToriRSChrome_GraphLine(chrome, g, x - 5, y, x + 6, y, MINIMAP_FOCUS_COLOR);
    ToriRSChrome_GraphLine(chrome, g, x, y - 5, x, y + 6, MINIMAP_FOCUS_COLOR);
    if( self->hover_valid && self->tool != EDITOR_MINIMAP_TOOL_LOOK )
    {
        EditorMinimap_TileToWell(&self->view, self->hover_x, self->hover_z, &x, &y);
        ToriRSChrome_GraphRect(chrome, g, x, y, zoom > 2 ? zoom : 3, zoom > 2 ? zoom : 3, MINIMAP_HOVER_COLOR, 0, 0);
    }
    if( self->block_count == 0 )
        ToriRSChrome_GraphText(chrome, g, 8, 20, 0xFFC0C0C0u, "no squares open");
    ToriRSChrome_GraphEnd(chrome, g);
}

static void
minimap_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct MinimapPanel* self = opaque;
    const struct EditorUiAppServices* services = &ui->app_services;
    struct EditorViewStateLink* link = minimap_link(ui);
    const struct EditorViewState* st;
    char line[TORIRS_CHROME_LABEL_MAX];
    uint64_t t0 = services->now_us ? services->now_us(services->user_data) : 0;

    if( !ui->chrome->panels[self->panel].visible )
        return;
    self->wanted = 1;
    if( !link )
        return;
    st = &link->state;
    if( ToriRSChrome_Checked(ui->chrome, self->check_follow) != (st->follow != 0) )
        ToriRSChrome_SetChecked(ui->chrome, self->check_follow, st->follow != 0);
    self->block_count = services->minimap_blocks
                            ? services->minimap_blocks(services->user_data, st->active_level, st->layers, self->blocks,
                                  EDITOR_MINIMAP_BLOCKS_MAX, &self->base_x, &self->base_z, &self->size)
                            : 0;
    self->view.well_w = minimap_well_w(ui, self);
    self->view.well_h = minimap_well_h(ui, self);
    if( !self->view_valid )
        self->view.zoom = EDITOR_MINIMAP_ZOOM_DEFAULT;
    /* A new window (squares opened or closed) or the first look: on the
     * focus, whatever Follow says. */
    if( !self->view_valid || (self->block_count > 0 && (self->base_x != self->window_x || self->base_z != self->window_z
                                                           || self->size != self->window_size)) )
    {
        self->view.center_x = st->focus_x + 0.5;
        self->view.center_z = st->focus_z + 0.5;
        self->view_valid = 1;
        self->window_x = self->base_x;
        self->window_z = self->base_z;
        self->window_size = self->size;
    }
    if( st->follow && !(self->pressing && self->tool == EDITOR_MINIMAP_TOOL_LOOK) )
        (void)EditorMinimap_Follow(&self->view, st->focus_x, st->focus_z, st->footprint_x0, st->footprint_z0,
            st->footprint_x1, st->footprint_z1);
    if( self->block_count > 0 )
        EditorMinimap_Clamp(&self->view, self->base_x, self->base_z, self->size);
    if( ui->editor )
    {
        minimap_icons_refresh(ui, self);
        minimap_edited_follow(ui, self);
    }
    {
        int px;
        int py;
        self->hover_valid = ToriRSChrome_GraphPointer(ui->chrome, self->graph, &px, &py);
        if( self->hover_valid )
            EditorMinimap_WellToTile(&self->view, px, py, &self->hover_x, &self->hover_z);
    }
    if( self->hover_valid )
        snprintf(line, sizeof(line), "Level %d  zoom %d  %d,%d  icons %d", st->active_level, self->view.zoom,
            self->hover_x, self->hover_z, self->icon_count);
    else
        snprintf(line, sizeof(line), "Level %d  zoom %d  focus %d,%d  icons %d", st->active_level, self->view.zoom,
            st->focus_x, st->focus_z, self->icon_count);
    ToriRSChrome_SetText(ui->chrome, self->row_status, line);
    minimap_draw(ui, self, st);
    if( t0 )
        self->draw_us = (int)(services->now_us(services->user_data) - t0);
}

static void
minimap_set_tool(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    int tool)
{
    struct EditorViewStateLink* link = minimap_link(ui);
    char text[EDITOR_MINIMAP_TEXT_MAX];
    int element = -1;

    self->tool = tool;
    ToriRSChrome_RadioSelect(ui->chrome, self->radio_tool[tool]);
    if( self->labelled && tool != EDITOR_MINIMAP_TOOL_LOOK )
    {
        EditorMinimap_LabelledText(self->label, text, sizeof(text));
        minimap_set_reach(ui, self, text);
        return;
    }
    switch( tool )
    {
    case EDITOR_MINIMAP_TOOL_PAINT:
        EditorMinimap_PaintText(ui->tools.underlay_id, ui->tools.overlay_id, ui->tools.overlay_none, 0, text,
            sizeof(text));
        break;
    case EDITOR_MINIMAP_TOOL_ICON:
    {
        int const loc = minimap_icon_loc(ui, self, &element);
        EditorMinimap_IconText(loc, element, -1, -1, link ? link->state.active_level : 0, text, sizeof(text));
        if( loc >= 0 )
            snprintf(text, sizeof(text),
                "Place icon (loc %d, mapelement %d): a click adds a shape-22 marker loc to the .jl2; reach: that "
                "tile; reloads live on RUN; Delete removes it",
                loc, element);
        break;
    }
    case EDITOR_MINIMAP_TOOL_RECOLOUR:
        snprintf(text, sizeof(text),
            "Recolour floor: a click reads the floor under it and what recolouring it reaches (the record and every "
            "tile using it); needs a server restart");
        break;
    default:
        snprintf(text, sizeof(text),
            "Look: a click or drag moves the World camera's focus here; the wheel zooms; with Follow off a drag pans");
        break;
    }
    minimap_set_reach(ui, self, text);
}

int
Editor_Minimap_SetTool(
    struct EditorUi* ui,
    int tool)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    assert(ui);
    if( !self || tool < 0 || tool >= EDITOR_MINIMAP_TOOL_COUNT )
        return 0;
    minimap_set_tool(ui, self, tool);
    return 1;
}

int
Editor_Minimap_SetFollow(
    struct EditorUi* ui,
    int follow)
{
    struct EditorViewStateLink* link = minimap_link(ui);
    struct EditorViewState next;

    assert(ui);
    if( !link )
        return 0;
    next = link->state;
    next.follow = follow < 0 ? !next.follow : follow != 0;
    (void)EditorViewStateLink_Set(link, &next);
    return 1;
}

int
Editor_Minimap_SetView(
    struct EditorUi* ui,
    int zoom,
    int has_center,
    int center_x,
    int center_z)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    assert(ui);
    if( !self )
        return 0;
    if( zoom > 0 )
        EditorMinimap_ZoomAbout(&self->view, self->view.well_w / 2, self->view.well_h / 2, zoom);
    if( has_center )
    {
        self->view.center_x = center_x + 0.5;
        self->view.center_z = center_z + 0.5;
        self->view_valid = 1;
    }
    return 1;
}

int
Editor_Minimap_Describe(
    struct EditorUi* ui,
    struct Editor_MinimapInfo* out)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");

    assert(ui);
    assert(out);
    memset(out, 0, sizeof(*out));
    if( !self )
        return 0;
    out->open = ui->chrome->panels[self->panel].visible;
    out->tool = self->tool;
    out->zoom = self->view.zoom;
    out->center_x = self->view.center_x;
    out->center_z = self->view.center_z;
    out->well_w = self->view.well_w;
    out->well_h = self->view.well_h;
    EditorMinimap_WellToTile(&self->view, 0, 0, &out->visible_x0, &out->visible_z1);
    EditorMinimap_WellToTile(&self->view, self->view.well_w - 1, self->view.well_h - 1, &out->visible_x1,
        &out->visible_z0);
    out->base_x = self->base_x;
    out->base_z = self->base_z;
    out->size = self->size;
    out->block_count = self->block_count;
    out->icon_count = self->icon_count;
    out->icons_missing = self->icons_missing;
    for( int i = 0; i < self->icon_count && i < EDITOR_MINIMAP_INFO_ICONS; i++ )
    {
        out->icons[i][0] = self->icons[i].x;
        out->icons[i][1] = self->icons[i].z;
        out->icons[i][2] = self->icons[i].level;
        out->icons[i][3] = self->icons[i].loc_id;
        out->icons[i][4] = self->icons[i].element;
    }
    out->icon_loc = self->icon_loc;
    out->edited_count = self->edited_count;
    for( int i = 0; i < self->edited_count && i < EDITOR_MINIMAP_INFO_SQUARES; i++ )
    {
        out->edited[i][0] = self->edited[i][0];
        out->edited[i][1] = self->edited[i][1];
    }
    out->labelled = self->labelled;
    out->draw_us = self->draw_us;
    snprintf(out->reach, sizeof(out->reach), "%s", self->reach);
    return 1;
}

static int
minimap_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct MinimapPanel* self = opaque;

    if( widget == self->check_follow )
    {
        (void)Editor_Minimap_SetFollow(ui, ToriRSChrome_Checked(ui->chrome, self->check_follow));
        return 1;
    }
    for( int t = 0; t < EDITOR_MINIMAP_TOOL_COUNT; t++ )
        if( widget == self->radio_tool[t] )
        {
            minimap_set_tool(ui, self, t);
            return 1;
        }
    if( widget == self->button_new_floor )
    {
        /* New floor of this colour is the Palette's: open it beside us. */
        Editor_UiPanelOpenBeside(ui, "palette", "minimap");
        Editor_UiStatus(ui, "New floor of this colour: set the colour and a name in the Palette, then New underlay "
                            "or New overlay of this colour");
        return 1;
    }
    return 0;
}

static void
minimap_press_tile(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    int x,
    int y,
    int first)
{
    char message[EDITOR_MINIMAP_TEXT_MAX];
    int tx;
    int tz;

    EditorMinimap_WellToTile(&self->view, x, y, &tx, &tz);
    if( self->tool == EDITOR_MINIMAP_TOOL_LOOK )
    {
        (void)minimap_lead(ui, tx, tz);
        return;
    }
    if( self->tool == EDITOR_MINIMAP_TOOL_PAINT )
    {
        int const xz[2] = { tx, tz };
        if( !first && tx == self->paint_tile_x && tz == self->paint_tile_z )
            return;
        self->paint_tile_x = tx;
        self->paint_tile_z = tz;
        (void)Editor_Minimap_Paint(ui, xz, 1, 0, message, sizeof(message));
        return;
    }
    if( !first )
        return;
    if( self->tool == EDITOR_MINIMAP_TOOL_ICON )
        (void)Editor_Minimap_PlaceIcon(ui, -1, tx, tz, 0, message, sizeof(message));
    else
        (void)Editor_Minimap_Recolour(ui, tx, tz, 1, message, sizeof(message));
}

static int
minimap_event(
    struct EditorUi* ui,
    void* opaque,
    const struct ToriRSChromeEvent* event)
{
    struct MinimapPanel* self = opaque;
    struct EditorViewStateLink* link = minimap_link(ui);
    int const follow = link && link->state.follow;

    if( event->widget != self->graph || !self->view_valid )
        return 0;
    switch( event->kind )
    {
    case TORIRS_CHROME_EVENT_GRAPH_PRESS:
        self->pressing = 1;
        self->dragged = 0;
        self->press_x = self->last_x = event->x;
        self->press_y = self->last_y = event->y;
        if( self->tool == EDITOR_MINIMAP_TOOL_PAINT && ui->editor && !self->labelled )
        {
            /* A drag of paint is one undo step. */
            Editor_StrokeBegin(ui->editor);
            self->stroke = 1;
        }
        /* Follow off, Look waits for the release: a drag pans instead. */
        if( !(self->tool == EDITOR_MINIMAP_TOOL_LOOK && !follow) )
            minimap_press_tile(ui, self, event->x, event->y, 1);
        return 1;
    case TORIRS_CHROME_EVENT_GRAPH_DRAG:
        if( !self->pressing )
            return 1;
        if( abs(event->x - self->press_x) > MINIMAP_DRAG_SLOP || abs(event->y - self->press_y) > MINIMAP_DRAG_SLOP )
            self->dragged = 1;
        if( self->tool == EDITOR_MINIMAP_TOOL_LOOK && !follow )
            EditorMinimap_Pan(&self->view, event->x - self->last_x, event->y - self->last_y);
        else
            minimap_press_tile(ui, self, event->x, event->y, 0);
        self->last_x = event->x;
        self->last_y = event->y;
        return 1;
    case TORIRS_CHROME_EVENT_GRAPH_RELEASE:
        if( self->pressing && self->tool == EDITOR_MINIMAP_TOOL_LOOK && !follow && !self->dragged )
            minimap_press_tile(ui, self, self->press_x, self->press_y, 1);
        if( self->stroke && ui->editor )
            Editor_StrokeEnd(ui->editor);
        self->stroke = 0;
        self->pressing = 0;
        return 1;
    case TORIRS_CHROME_EVENT_GRAPH_WHEEL:
        EditorMinimap_ZoomAbout(&self->view, event->x, event->y,
            event->value < 0 ? self->view.zoom * 2 : self->view.zoom / 2);
        return 1;
    case TORIRS_CHROME_EVENT_GRAPH_SCROLL:
        EditorMinimap_Pan(&self->view, event->dx / 256, event->dy / 256);
        return 1;
    default:
        return 1;
    }
}

/** The editor opening shows every registry panel; this one, "hidden until
 *  View > Minimap", only when it was open (or asked for) before, as
 *  Triggers and Record do. Shown at every boot it stood over the docked
 *  column and the bottom strip (test-editor-groups at 1280x800 and 2x) and
 *  moved every registry golden of test-editor-workbench. */
static void
minimap_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct MinimapPanel* self = opaque;
    if( visible && !self->wanted )
        ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
}

static void
minimap_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
}

void
Editor_Minimap_Register(struct EditorUi* ui)
{
    struct MinimapPanel* self;
    struct EditorUiPanel desc;
    struct ToriRSChrome* chrome;
    static const char* const k_tool_labels[EDITOR_MINIMAP_TOOL_COUNT] = { "Look", "Paint floor", "Place icon",
        "Recolour floor" };
    const char* label;

    assert(ui);
    chrome = ui->chrome;
    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->icon_loc = -1;
    self->hover_x = self->hover_z = -1;
    label = Editor_AllocPackRevconfigLabel();
    snprintf(self->label, sizeof(self->label), "%s", label ? label : "");
    self->labelled = label && label[0] && Editor_AllocIsLabelledRevision(label);

    self->panel = ToriRSChrome_PanelAdd(chrome, TORIRS_CHROME_PANEL_WINDOW,
        edp_px(ui, EDP_COL_X + EDP_COL_W + 8), edp_px(ui, EDP_TOP_Y + 40), edp_px(ui, EDP_COL_W + 120), "Minimap");
    assert(self->panel >= 0);
    self->row_status = ToriRSChrome_Label(chrome, self->panel, "");
    /* The honest note on levels and roofs (editor_minimap.h). */
    self->row_note = ToriRSChrome_Label(chrome, self->panel, "Active level as the client bakes it; no roofs");
    ToriRSChrome_SetTooltip(chrome, self->row_note, "Level and roof modes do not change a minimap");
    self->check_follow = ToriRSChrome_Checkbox(chrome, self->panel, "Follow the World view", 1);
    ToriRSChrome_SetTooltip(chrome, self->check_follow, "Off: the minimap looks elsewhere on its own");
    for( int t = 0; t < EDITOR_MINIMAP_TOOL_COUNT; t++ )
        self->radio_tool[t] = ToriRSChrome_Radio(chrome, self->panel, k_tool_labels[t], 0x4D4D, t == 0);
    self->graph = ToriRSChrome_Graph(chrome, self->panel, "", edp_px(ui, MINIMAP_WELL_H));
    ToriRSChrome_GraphSetWheel(chrome, self->graph, 1);
    for( int r = 0; r < MINIMAP_REACH_ROWS; r++ )
        self->row_reach[r] = ToriRSChrome_Label(chrome, self->panel, " ");
    self->button_new_floor = ToriRSChrome_Button(chrome, self->panel, "New floor of this colour...");
    ToriRSChrome_SetTooltip(chrome, self->button_new_floor, "Opens the Palette, which makes floor records");
    self->row_new_icon = ToriRSChrome_Label(chrome, self->panel, "New mapelement: refused by the server (SAVE_AS)");
    ToriRSChrome_SetTooltip(chrome, self->row_new_icon, "Copy to new of a marker loc reuses an element");
    ToriRSChrome_PanelSetResizable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "minimap";
    desc.title = "Minimap";
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = minimap_tick;
    desc.activate = minimap_activate;
    desc.event = minimap_event;
    desc.destroy = minimap_destroy;
    desc.set_visible = minimap_set_visible;
    Editor_UiAddPanel(ui, &desc);
    minimap_set_tool(ui, self, EDITOR_MINIMAP_TOOL_LOOK);
}
