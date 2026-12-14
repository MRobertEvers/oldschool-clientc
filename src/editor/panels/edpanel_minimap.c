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
 *   edits     Paint floor (the Palette's picks), Place icon (a marker loc
 *             chosen in the icon chooser), Recolour floor (a click reads the
 *             floor and states the reach; "Recolour this floor" writes the
 *             minimap colour: an underlay's colour=, an overlay's
 *             blendcolour=, in the world's copy of the record), Scenery
 *             symbol (mapscene= on the selected loc's type) and New icon type
 *             (Copy to new of the chosen marker loc, its mapfunction= an
 *             existing mapelement), each stated with its reach before it is
 *             applied; every one refused on a labelled revision.
 *   chooser   the loc types with mapfunction= (the catalog's), each with its
 *             mapelement's sprite and name, filtered as typed; a click picks
 *             the marker Place icon places and arms it.
 *
 * The wheel zooms about the pointer; a trackpad scroll pans.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_catalog.h"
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
    /** The reach sentence's rows under the map: one, cut with "..." (the
     *  whole sentence is the agent's `reach` and each edit's status line). */
    MINIMAP_REACH_ROWS = 1,
    /** The toolbar well over the map: two strips of drawn buttons (the
     *  chrome lays a window's widgets one per row; a strip of buttons is
     *  drawn, keyed, in a bare GRAPH). */
    MINIMAP_TB_ROW_H = 20,
    MINIMAP_TB_H = 2 * MINIMAP_TB_ROW_H,
    /** The map well never shrinks below this when the panel is small. */
    MINIMAP_WELL_MIN_H = 120,
    /** A reach row's bytes: inside the chrome's 63. */
    MINIMAP_ROW_MAX = 60,
    MINIMAP_ICONS_MAX = 512,
    /** Pointer travel (well px) that makes a press a drag. */
    MINIMAP_DRAG_SLOP = 3,
    /** Ticks between icon rescans while a marker's record is still loading. */
    MINIMAP_ICON_RETRY_TICKS = 15,
    /** The icon chooser: marker loc types held, rows on screen, row px. */
    MINIMAP_CHOOSER_MAX = 1024,
    MINIMAP_CHOOSER_ROWS = 8,
    MINIMAP_CHOOSER_ROW_H = 18,
    /** One catalog query per leading digit of mapfunction= (a value of
     *  "default" names no element and starts with none of them). */
    MINIMAP_CHOOSER_QUERIES = 10,
};

struct MinimapMarker
{
    int loc_id;
    int element;
    char name[48];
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

/* What the panel draws over the client's bake, each its own toggle, OFF by
 * default but the footprint: the default picture is the game's minimap and
 * nothing else. The World view's collision layers do not paint it unless
 * "Collision" is ticked here (then the view state's chosen layers). */
enum
{
    MINIMAP_SHOW_FOOTPRINT = 0,
    MINIMAP_SHOW_COLLISION,
    MINIMAP_SHOW_CHUNKS,
    MINIMAP_SHOW_SQUARES,
    MINIMAP_SHOW_BADGES,
    MINIMAP_SHOW_COUNT
};

struct MinimapPanel
{
    int panel;
    int check_show[MINIMAP_SHOW_COUNT];
    /** The drawn toolbar (minimap_toolbar_draw) and whether its Overlays
     *  dropdown is open (the five "Show" rows under it). */
    int toolbar;
    int overlays_open;
    int row_legend;
    struct EditorMinimapScroll scroll;
    /** Panning turned Follow off: the status row says so until it is on. */
    int follow_off_by_pan;
    /** Shown since the editor opened (View > Minimap, a saved layout): the
     *  editor showing its panels shows this one again only then
     *  (minimap_set_visible). */
    int wanted;
    int row_status;
    int row_reach[MINIMAP_REACH_ROWS];
    int button_new_floor;
    int row_new_icon;
    int graph;
    /* Recolour: the colour, the floor a click read, and the write. */
    int input_colour;
    int button_recolour;
    int pend_valid;
    int pend_x;
    int pend_z;
    /* Scenery symbol: mapscene= of the selected loc's type. */
    int input_mapscene;
    int button_mapscene;
    /* The icon chooser and New icon type. */
    int input_find;
    int chooser;
    int input_icon_name;
    int button_new_icon;
    struct MinimapMarker markers[MINIMAP_CHOOSER_MAX];
    int marker_count;
    uint32_t tickets[MINIMAP_CHOOSER_QUERIES];
    int queries_pending;
    int chooser_asked;
    int chooser_scroll;
    int shown[MINIMAP_CHOOSER_ROWS];
    int shown_count;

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

/** The reach sentence on its one row under the map, cut with "..." to what
 *  the panel's width holds (the whole sentence stays in self->reach: the
 *  agent's `reach`, and each edit says it on the status line). */
static void
minimap_set_reach(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    const char* text)
{
    int const scale = ToriRSChrome_Scale(ui->chrome);
    int const panel_w = ui->chrome->panels[self->panel].w / (scale > 0 ? scale : 1);
    /* The label face is about 7 px a character; a closed panel has no
     * width yet: the chrome's limit then. */
    size_t room = panel_w > 40 ? (size_t)(panel_w - 16) / 7 : MINIMAP_ROW_MAX;
    char line[MINIMAP_ROW_MAX + 1];

    if( room > MINIMAP_ROW_MAX )
        room = MINIMAP_ROW_MAX;
    snprintf(self->reach, sizeof(self->reach), "%s", text);
    if( strlen(text) <= room )
        snprintf(line, sizeof(line), "%s", text[0] ? text : " ");
    else
        snprintf(line, sizeof(line), "%.*s...", (int)(room - 3), text);
    ToriRSChrome_SetText(ui->chrome, self->row_reach[0], line);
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

/** "#rrggbb", "rrggbb" or "0xrrggbb" into *out; 0 for anything else. */
static int
minimap_parse_rgb(
    const char* text,
    int* out)
{
    char* end = NULL;
    unsigned long rgb;

    while( *text == ' ' )
        text++;
    if( text[0] == '#' )
        text++;
    else if( text[0] == '0' && (text[1] == 'x' || text[1] == 'X') )
        text += 2;
    if( strlen(text) != 6 )
        return 0;
    rgb = strtoul(text, &end, 16);
    if( end != text + 6 )
        return 0;
    *out = (int)(rgb & 0xffffff);
    return 1;
}

/* 1 when the square under (x, z) is still on its way (a session's first
 * frames, before the World view has its squares): asked for now if it was
 * not, and the recolour waits for it. A square the server cannot open is not
 * waited for: the recolour then says there is no floor there. */
static int
minimap_square_on_its_way(
    struct EditorUi* ui,
    int x,
    int z)
{
    struct Editor_Square* square = Editor_DocFindSquare(&ui->editor->doc, x / 64, z / 64);
    char key[EDITOR_DOC_KEY_MAX];

    if( square && square->loaded )
        return 0;
    Editor_SquareKey(key, x / 64, z / 64);
    return !edp_ensure_doc(ui, EDITOR_DOC_SQUARE, key) && edp_doc_on_its_way(ui, key);
}

/* 1 when a name table the floor's record name is read from is still on its
 * way (asked for now if it was not): the recolour waits for it. A table that
 * cannot be opened is not waited for: the name falls back to <type>_<id>. */
static int
minimap_names_on_their_way(
    struct EditorUi* ui,
    const char* type)
{
    char key[EDITOR_DOC_KEY_MAX];
    int waiting = 0;

    assert(ui);
    assert(type);
    snprintf(key, sizeof(key), "pack:%s.names", type);
    if( !edp_ensure_doc(ui, EDITOR_DOC_TEXT, key) && edp_doc_on_its_way(ui, key) )
        waiting = 1;
    snprintf(key, sizeof(key), "compack:%s", type);
    if( !edp_ensure_doc(ui, EDITOR_DOC_TEXT, key) && edp_doc_on_its_way(ui, key) )
        waiting = 1;
    return waiting;
}

int
Editor_Minimap_Recolour(
    struct EditorUi* ui,
    int x,
    int z,
    int rgb,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    struct EditorViewStateLink* link = minimap_link(ui);
    int kind = 0;
    int id = 0;
    int here = 0;
    const char* type;
    char name[EDITOR_CMD_NAME_MAX];
    char value[16];
    char said[EDITOR_MINIMAP_TEXT_MAX];
    int done;

    assert(ui);
    assert(message);
    if( !self || !link || !ui->editor )
    {
        snprintf(message, message_size, "Recolour refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    if( minimap_square_on_its_way(ui, x, z) )
    {
        snprintf(message, message_size, "Recolour: waiting for m%d_%d to open; it runs when it arrives", x / 64, z / 64);
        Editor_UiStatus(ui, "%s", message);
        return 0;
    }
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
    /* What "Recolour this floor" writes next: the floor this read. */
    self->pend_valid = 1;
    self->pend_x = x;
    self->pend_z = z;
    if( dry_run )
        return here;
    if( rgb < 0 && !minimap_parse_rgb(ToriRSChrome_Text(ui->chrome, self->input_colour), &rgb) )
    {
        snprintf(message, message_size, "Recolour refused: the minimap colour is #rrggbb, not \"%.20s\"",
            ToriRSChrome_Text(ui->chrome, self->input_colour));
        Editor_UiStatus(ui, "%s", message);
        return -1;
    }
    /* The client reads an underlay of #000000 as no underlay at all. */
    if( !kind && rgb == 0 )
    {
        snprintf(message, message_size, "Recolour refused: the client draws #000000 as no underlay; #010101 is black");
        Editor_UiStatus(ui, "%s", message);
        return -1;
    }
    /* The minimap draws an underlay's colour= and an overlay's blendcolour=
     * (design "What each minimap edit writes"): the world's copy of the
     * record, the Palette's record-edit path, one undo step. */
    type = kind ? "overlay" : "underlay";
    /* Right after a session opens, the name tables and the record are still
     * on their way (documents open asynchronously). The recolour then waits
     * for them and runs when they arrive -- edp_ensure_doc remembers the
     * action, and an agent verb is asked again -- rather than writing under
     * the fallback name or answering "could not be opened". */
    if( minimap_names_on_their_way(ui, type) )
    {
        snprintf(message, message_size, "Recolour: waiting for the %s names to open; it runs when they arrive", type);
        Editor_UiStatus(ui, "%s", message);
        return 0;
    }
    edp_floor_record_name(ui, type, id, name, sizeof(name));
    snprintf(value, sizeof(value), "0x%06X", (unsigned)rgb);
    done = edp_record_field_set(ui, type, name, kind ? "blendcolour" : "colour", value, said, sizeof(said));
    if( done < 0 && ui->edits_wait.opening[0] )
    {
        snprintf(message, message_size, "Recolour %s: waiting for its record to open; it runs when it arrives", name);
        Editor_UiStatus(ui, "%s", message);
        return 0;
    }
    snprintf(message, message_size, "Recolour %s: %s; reach %d tile%s here and the rest of this world; reloads live on Submit",
        name, said, here, here == 1 ? "" : "s");
    Editor_UiStatus(ui, "%s", message);
    return done < 0 ? -1 : here;
}

int
Editor_Minimap_SetMapscene(
    struct EditorUi* ui,
    int loc_id,
    int mapscene,
    int dry_run,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    char name[EDITOR_CMD_NAME_MAX];
    char value[16];
    char said[EDITOR_MINIMAP_TEXT_MAX];
    int here = 0;
    int done;

    assert(ui);
    assert(message);
    if( !self || !ui->editor )
    {
        snprintf(message, message_size, "Scenery symbol refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    if( loc_id < 0 && ui->tools.loc_count > 0 )
        loc_id = ui->tools.locs[0].loc_id;
    if( loc_id < 0 )
    {
        snprintf(message, message_size, "Scenery symbol refused: select a loc in the World view first");
        return -1;
    }
    if( mapscene < -1 )
    {
        snprintf(message, message_size, "Scenery symbol refused: mapscene is a number, or -1 for none");
        return -1;
    }
    if( !Editor_Catalog_RecordName(ui, TORIRSMAPED_CATALOG_LOC, loc_id, name, sizeof(name)) )
    {
        snprintf(message, message_size, "Scenery symbol refused: loc %d has no record name the catalog knows", loc_id);
        return -1;
    }
    /* Every placement of this loc type in the loaded window. */
    for( int s = 0; s < ui->editor->doc.square_count; s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        if( !square->loaded )
            continue;
        for( int i = 0; i < square->loc_count; i++ )
            here += square->locs[i].loc_id == loc_id;
    }
    snprintf(self->reach, sizeof(self->reach),
        "Scenery symbol of %s: writes mapscene=%d in configs/%s/ (the world's copy of the loc record); reach: %d "
        "placement%s in the loaded window and every other placement of it in this world; reloads live on Submit",
        name, mapscene, self->label[0] ? self->label : "<tree>", here, here == 1 ? "" : "s");
    minimap_set_reach(ui, self, self->reach);
    if( dry_run )
    {
        snprintf(message, message_size, "%s", self->reach);
        return here;
    }
    if( mapscene < 0 )
        snprintf(value, sizeof(value), "default");
    else
        snprintf(value, sizeof(value), "%d", mapscene);
    done = edp_record_field_set(ui, "loc", name, "mapscene", value, said, sizeof(said));
    snprintf(message, message_size, "Scenery symbol: %s; %d placement%s here", said, here, here == 1 ? "" : "s");
    Editor_UiStatus(ui, "%s", message);
    return done < 0 ? -1 : here;
}

/** 1 when mapelement `element` is a record the catalog holds (a window
 *  with no catalog cannot tell, and says yes: the server judges). -1 while
 *  the record is on its way: the action that asked runs again when it is in
 *  (edp_ensure_record). */
static int
minimap_mapelement_exists(
    struct EditorUi* ui,
    int element)
{
    struct EditorHost_CatalogRecord record;
    enum EditorHost_Status status;

    if( !ui->editor->host_open || !(ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return 1;
    status = edp_ensure_record(ui, TORIRSMAPED_CATALOG_MAPELEMENT, element, "", &record);
    Editor_HostCatalogRecordFree(&record);
    return status == EDITOR_HOST_BUSY ? -1 : status == EDITOR_HOST_OK;
}


/** A New icon type's copy on its way: its mapfunction= once it is made. */
struct minimap_new_icon
{
    int element;
    char new_name[EDITOR_CMD_NAME_MAX];
    char from[EDITOR_CMD_NAME_MAX];
};

static void
minimap_new_icon_made(
    struct EditorUi* ui,
    void* ctx,
    int made)
{
    struct minimap_new_icon* icon = ctx;
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    char value[16];
    char said[256];
    int done;

    if( !made )
        return; /* the copy's refusal is on the status line */
    snprintf(value, sizeof(value), "%d", icon->element);
    done = edp_record_field_set(ui, "loc", icon->new_name, "mapfunction", value, said, sizeof(said));
    Editor_UiStatus(ui, "New icon type %s (a copy of %s): %s%s; reach: the world (configs/%s/)", icon->new_name,
        icon->from, said, done < 0 ? " (refused)" : "", self && self->label[0] ? self->label : "<tree>");
}

int
Editor_Minimap_NewIconType(
    struct EditorUi* ui,
    int from_loc,
    const char* new_name,
    int element,
    char* message,
    size_t message_size)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    struct ToriRS_Location* cfg;
    char name[EDITOR_CMD_NAME_MAX];
    char value[16];
    char said[EDITOR_MINIMAP_TEXT_MAX];
    int done;
    int exists;

    assert(ui);
    assert(new_name);
    assert(message);
    if( !self || !ui->editor )
    {
        snprintf(message, message_size, "New icon type refused: this window has no Minimap view or no editor session");
        return -1;
    }
    if( minimap_refuse_labelled(ui, self, message, message_size) )
        return -1;
    if( from_loc < 0 )
        from_loc = self->icon_loc;
    cfg = from_loc >= 0 && ui->app_services.loc_record ? ui->app_services.loc_record(ui->app_services.user_data, from_loc)
                                                       : NULL;
    if( from_loc < 0 || (ui->app_services.loc_record && (!cfg || cfg->map_function_id < 0)) )
    {
        snprintf(message, message_size, "New icon type refused: choose a marker loc (one with mapfunction=) first");
        return -1;
    }
    if( element < 0 )
        element = cfg ? cfg->map_function_id : -1;
    /* A new mapelement cannot be made: the record copy refuses the type.
     * So the element must be one the catalog holds. */
    exists = element < 0 ? 0 : minimap_mapelement_exists(ui, element);
    if( exists < 0 )
    {
        /* Not a refusal: the action runs again when the record is in. */
        snprintf(message, message_size, "New icon type: mapelement %d is still on its way from the editor server",
            element);
        return -1;
    }
    if( !exists )
    {
        snprintf(message, message_size,
            "New icon type refused: mapelement %d does not exist, and a new mapelement cannot be made (the server "
            "refuses SAVE_AS of a mapelement)",
            element);
        return -1;
    }
    /* The loc's name, asked as the action's own record (edp_ensure_record):
     * on its way it is not a refusal -- the action runs again when it is in.
     * (Editor_Catalog_RecordName answers "no name" while the first answer is
     * on its way, which refused every first New icon type, 2026-12-13.) */
    {
        struct EditorHost_CatalogRecord record;
        enum EditorHost_Status const status =
            ui->editor->host_open && (ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG)
                ? edp_ensure_record(ui, TORIRSMAPED_CATALOG_LOC, from_loc, "", &record)
                : EDITOR_HOST_UNSUPPORTED;
        name[0] = '\0';
        if( status == EDITOR_HOST_OK && record.name && record.name[0] && strlen(record.name) < sizeof(name) )
            snprintf(name, sizeof(name), "%s", record.name);
        if( status != EDITOR_HOST_UNSUPPORTED )
            Editor_HostCatalogRecordFree(&record);
        if( status == EDITOR_HOST_BUSY )
        {
            snprintf(message, message_size, "New icon type: loc %d's record is still on its way from the editor server",
                from_loc);
            return -1;
        }
        if( !name[0] && !Editor_Catalog_RecordName(ui, TORIRSMAPED_CATALOG_LOC, from_loc, name, sizeof(name)) )
        {
            snprintf(message, message_size, "New icon type refused: loc %d has no record name the catalog knows",
                from_loc);
            return -1;
        }
    }
    /* The copy is not waited for: its mapfunction= is set when it is made
     * (minimap_new_icon_made), an undo step of its own after the copy's. */
    {
        struct minimap_new_icon then;
        memset(&then, 0, sizeof(then));
        then.element = element;
        snprintf(then.new_name, sizeof(then.new_name), "%s", new_name);
        snprintf(then.from, sizeof(then.from), "%s", name);
        if( !Editor_Catalog_CopyRecordThen(
                ui, TORIRSMAPED_CATALOG_LOC, name, new_name, minimap_new_icon_made, &then, (int)sizeof(then)) )
        {
            snprintf(message, message_size, "New icon type refused: Copy to new of %s (see the status line)", name);
            return -1;
        }
    }
    (void)value;
    (void)said;
    (void)done;
    snprintf(message, message_size, "New icon type %s (a copy of %s): copying; its mapfunction= is set when the copy "
                                    "is made", new_name, name);
    return 1;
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
        return Editor_Minimap_Recolour(ui, x, z, -1, 1, message, message_size);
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
    /* Chunk grid, then square borders over it: the panel's own toggles. */
    if( ToriRSChrome_Checked(chrome, self->check_show[MINIMAP_SHOW_CHUNKS]) )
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
    for( int sx = (tx0 + 63) & ~63; sx <= tx1 && ToriRSChrome_Checked(chrome, self->check_show[MINIMAP_SHOW_SQUARES]);
         sx += 64 )
    {
        EditorMinimap_TileToWell(&self->view, sx, tz0, &x, &y);
        ToriRSChrome_GraphLine(chrome, g, x, 0, x, h, MINIMAP_SQUARE_COLOR);
    }
    for( int sz = (tz0 + 63) & ~63; sz <= tz1 && ToriRSChrome_Checked(chrome, self->check_show[MINIMAP_SHOW_SQUARES]);
         sz += 64 )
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
        /* The game draws a map function at its sprite's size on a 4 px a
         * tile minimap: here at that size times the whole scale, so it
         * keeps its size relative to the map (never shrunk below native). */
        if( scene_id > 0 )
        {
            /* At most twice native: past 2x the map is for reading tiles,
             * and icons that grew with it would cover what is read. */
            int const k = zoom >= 2 * EDITOR_MINIMAP_PX_PER_TILE ? 2 : 1;
            ToriRSChrome_GraphImage(chrome, g, x - iw * k / 2, y - ih * k / 2, iw * k, ih * k, scene_id, 0, 0);
        }
        else
            ToriRSChrome_GraphRect(chrome, g, x - 1, y - 1, 3, 3, 0xFFFFFF00u, 1, 0);
    }
    /* Badges (a toggle, off by default): a chip of a few pixels in the
     * square's NW corner per state -- orange forked, red not on the world
     * map -- with the legend row under the well. */
    for( int s = 0; s < ui->editor->doc.square_count && ToriRSChrome_Checked(chrome, self->check_show[MINIMAP_SHOW_BADGES]);
         s++ )
    {
        const struct Editor_Square* square = &ui->editor->doc.squares[s];
        int chip = 0;
        if( !square->loaded )
            continue;
        EditorMinimap_TileToWell(&self->view, square->map_x * 64, square->map_z * 64 + 63, &x, &y);
        if( x >= w || y >= h || x + 64 * zoom < 0 || y + 64 * zoom < 0 )
            continue;
        if( strncmp(ui->editor->doc.square_storage[s], "maps/", 5) == 0 )
            ToriRSChrome_GraphRect(chrome, g, x + 2 + 7 * chip++, y + 2, 5, 5, MINIMAP_FORK_COLOR, 1, 0);
        if( minimap_square_edited(self, square->map_x, square->map_z) )
            ToriRSChrome_GraphRect(chrome, g, x + 2 + 7 * chip++, y + 2, 5, 5, MINIMAP_STALE_COLOR, 1, 0);
    }
    /* The World view's footprint: a thin outline (a toggle, on). */
    if( st->footprint_x0 <= st->footprint_x1 && ToriRSChrome_Checked(chrome, self->check_show[MINIMAP_SHOW_FOOTPRINT]) )
    {
        EditorMinimap_TileToWell(&self->view, st->footprint_x0 * 8, st->footprint_z1 * 8 + 7, &x, &y);
        EditorMinimap_TileToWell(&self->view, st->footprint_x1 * 8 + 8, st->footprint_z0 * 8 - 1, &x2, &y2);
        ToriRSChrome_GraphRect(chrome, g, x, y, x2 - x, y2 - y, MINIMAP_FOOTPRINT_COLOR, 0, 0);
    }
    /* The focus: a small cross, 9 px. */
    EditorMinimap_TileToWell(&self->view, st->focus_x, st->focus_z, &x, &y);
    x += zoom / 2;
    y += zoom / 2;
    ToriRSChrome_GraphLine(chrome, g, x - 4, y, x + 5, y, MINIMAP_FOCUS_COLOR);
    ToriRSChrome_GraphLine(chrome, g, x, y - 4, x, y + 5, MINIMAP_FOCUS_COLOR);
    if( self->hover_valid && self->tool != EDITOR_MINIMAP_TOOL_LOOK )
    {
        EditorMinimap_TileToWell(&self->view, self->hover_x, self->hover_z, &x, &y);
        ToriRSChrome_GraphRect(chrome, g, x, y, zoom > 2 ? zoom : 3, zoom > 2 ? zoom : 3, MINIMAP_HOVER_COLOR, 0, 0);
    }
    if( self->block_count == 0 )
        ToriRSChrome_GraphText(chrome, g, 8, 20, 0xFFC0C0C0u, "no squares open");
    ToriRSChrome_GraphEnd(chrome, g);
}

/* ---- the icon chooser ------------------------------------------------------ */

static void
minimap_set_tool(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    int tool);

/** Ask the catalog for every loc type with a mapfunction= (once). */
static void
minimap_chooser_ask(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    if( self->chooser_asked || !ui->editor || !ui->editor->host_open
        || !(ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return;
    self->chooser_asked = 1;
    self->marker_count = 0;
    self->queries_pending = 0;
    for( int d = 0; d < MINIMAP_CHOOSER_QUERIES; d++ )
    {
        char filter[32];
        snprintf(filter, sizeof(filter), "mapfunction=%d*", d);
        self->tickets[d] = Editor_HostMapEdCatalogQueryBegin(&ui->editor->host, TORIRSMAPED_CATALOG_LOC, filter, 0, 0,
            TORIRSMAPED_CATALOG_PAGE_MAX);
        self->queries_pending += self->tickets[d] != 0;
    }
}

/** Take the answers that came. */
static void
minimap_chooser_take(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    for( int d = 0; d < MINIMAP_CHOOSER_QUERIES && self->queries_pending > 0; d++ )
    {
        struct EditorHost_CatalogPage page;
        enum EditorHost_Status status = EDITOR_HOST_OK;
        if( !self->tickets[d] )
            continue;
        memset(&page, 0, sizeof(page));
        if( !Editor_HostMapEdCatalogQueryTake(&ui->editor->host, self->tickets[d], &status, &page) )
            continue;
        self->tickets[d] = 0;
        self->queries_pending--;
        for( int r = 0; status == EDITOR_HOST_OK && r < page.row_count && self->marker_count < MINIMAP_CHOOSER_MAX; r++ )
        {
            const struct EditorHost_CatalogRow* row = &page.rows[r];
            struct MinimapMarker* m;
            int element = -1;
            for( int f = 0; f < row->field_count; f++ )
                if( strcmp(row->fields[f].key, "mapfunction") == 0 && row->fields[f].value[0] >= '0'
                    && row->fields[f].value[0] <= '9' )
                    element = atoi(row->fields[f].value);
            if( element < 0 || row->id < 0 )
                continue;
            m = &self->markers[self->marker_count++];
            m->loc_id = row->id;
            m->element = element;
            snprintf(m->name, sizeof(m->name), "%s", row->display && row->display[0] ? row->display : row->name);
        }
        Editor_HostCatalogPageFree(&page);
    }
}

/** 1 when marker `m` matches the chooser's find text (name, loc id or
 *  element, as a case-insensitive substring). */
static int
minimap_marker_matches(
    const struct MinimapMarker* m,
    const char* find)
{
    char hay[96];
    char low[64];
    size_t n = 0;

    if( !find[0] )
        return 1;
    snprintf(hay, sizeof(hay), "%s #%d e%d", m->name, m->loc_id, m->element);
    for( char* c = hay; *c; c++ )
        if( *c >= 'A' && *c <= 'Z' )
            *c = (char)(*c - 'A' + 'a');
    for( const char* c = find; *c && n + 1 < sizeof(low); c++ )
        low[n++] = (char)(*c >= 'A' && *c <= 'Z' ? *c - 'A' + 'a' : *c);
    low[n] = '\0';
    return strstr(hay, low) != NULL;
}

/** The chooser's rows: icon, name, loc id, mapelement. */
static void
minimap_chooser_draw(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    const struct EditorUiAppServices* services = &ui->app_services;
    struct ToriRSChrome* chrome = ui->chrome;
    const char* find = ToriRSChrome_Text(chrome, self->input_find);
    int const g = self->chooser;
    int const scale = ToriRSChrome_Scale(chrome);
    int const gw = chrome->widgets[g].w / (scale > 0 ? scale : 1) > 0 ? chrome->widgets[g].w / (scale > 0 ? scale : 1)
                                                                     : EDP_COL_W;
    int matched = 0;

    self->shown_count = 0;
    ToriRSChrome_GraphBegin(chrome, g);
    ToriRSChrome_GraphRect(chrome, g, 0, 0, gw, MINIMAP_CHOOSER_ROWS * MINIMAP_CHOOSER_ROW_H, 0xFF181818u, 1, 0);
    for( int i = 0; i < self->marker_count; i++ )
    {
        const struct MinimapMarker* m = &self->markers[i];
        int row;
        int y;
        int iw = 0;
        int ih = 0;
        int scene_id;
        char line[TORIRS_CHROME_LABEL_MAX];
        if( !minimap_marker_matches(m, find) )
            continue;
        row = matched++ - self->chooser_scroll;
        if( row < 0 || row >= MINIMAP_CHOOSER_ROWS )
            continue;
        y = row * MINIMAP_CHOOSER_ROW_H;
        self->shown[row] = i;
        self->shown_count = row + 1;
        if( m->loc_id == self->icon_loc )
            ToriRSChrome_GraphRect(chrome, g, 0, y, gw, MINIMAP_CHOOSER_ROW_H, 0xFF30506Au, 1, 0);
        scene_id = services->mapelement_icon ? services->mapelement_icon(services->user_data, m->element, &iw, &ih) : -1;
        if( scene_id > 0 )
            ToriRSChrome_GraphImage(chrome, g, 2, y + 1, 16, 16, scene_id, 0, 0);
        else
            ToriRSChrome_GraphRect(chrome, g, 6, y + 5, 7, 7, 0xFFFFFF00u, 1, 0);
        /* The name cut to what the well holds (6 px a character). */
        snprintf(line, sizeof(line), "%.*s  #%d  e%d", (gw - 90) / 6 > 8 ? (gw - 90) / 6 : 8, m->name, m->loc_id,
            m->element);
        ToriRSChrome_GraphText(chrome, g, 22, y + 13, 0xFFE0E0E0u, line);
    }
    if( self->marker_count == 0 )
        ToriRSChrome_GraphText(chrome, g, 6, 14, 0xFFC0C0C0u,
            self->queries_pending ? "asking the catalog..." : "no marker loc types (no catalog?)");
    ToriRSChrome_GraphEnd(chrome, g);
}

int
Editor_Minimap_ChooseIcon(
    struct EditorUi* ui,
    const char* find,
    int index,
    struct Editor_MinimapChoice* out)
{
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");
    int matched = 0;

    assert(ui);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->picked = -1;
    if( !self )
        return 0;
    minimap_chooser_ask(ui, self);
    if( ui->editor )
        minimap_chooser_take(ui, self);
    if( find )
        ToriRSChrome_SetText(ui->chrome, self->input_find, find);
    out->total = self->marker_count;
    out->pending = self->queries_pending;
    for( int i = 0; i < self->marker_count; i++ )
    {
        const struct MinimapMarker* m = &self->markers[i];
        if( !minimap_marker_matches(m, ToriRSChrome_Text(ui->chrome, self->input_find)) )
            continue;
        if( matched < EDITOR_MINIMAP_CHOICE_ROWS )
        {
            out->rows[matched].loc_id = m->loc_id;
            out->rows[matched].element = m->element;
            snprintf(out->rows[matched].name, sizeof(out->rows[matched].name), "%s", m->name);
        }
        if( matched == index )
        {
            self->icon_loc = m->loc_id;
            out->picked = m->loc_id;
            minimap_set_tool(ui, self, EDITOR_MINIMAP_TOOL_ICON);
        }
        matched++;
    }
    out->matched = matched;
    out->row_count = matched < EDITOR_MINIMAP_CHOICE_ROWS ? matched : EDITOR_MINIMAP_CHOICE_ROWS;
    return 1;
}

/* ---- the panel's layout ---------------------------------------------------- */

/** The map well takes what the panel's other rows leave (a docked or
 *  resized panel has a height of its own); a panel sized by its content
 *  gets MINIMAP_WELL_H. The Square map's rule (edpanel_squares.c). */
static void
minimap_size_well(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    struct ToriRSChromePanel const* panel = &ui->chrome->panels[self->panel];
    struct ToriRSChromeWidget const* well = &ui->chrome->widgets[self->graph];
    int want = edp_px(ui, MINIMAP_WELL_H);

    if( panel->fixed_h > 0 && panel->view_h > 0 && panel->content_h > 0 )
    {
        want = panel->view_h - (panel->content_h - well->view_h);
        if( want < edp_px(ui, MINIMAP_WELL_MIN_H) )
            want = edp_px(ui, MINIMAP_WELL_MIN_H);
    }
    if( want != well->view_h )
        ToriRSChrome_SetCustomHeight(ui->chrome, self->graph, want);
}

/** Show only the rows the armed tool uses, and the overlay rows while the
 *  Overlays dropdown is open. */
static void
minimap_tool_fields(
    struct EditorUi* ui,
    struct MinimapPanel* self)
{
    struct ToriRSChrome* chrome = ui->chrome;
    int const recolour = self->tool == EDITOR_MINIMAP_TOOL_RECOLOUR;
    int const icon = self->tool == EDITOR_MINIMAP_TOOL_ICON;

    for( int i = 0; i < MINIMAP_SHOW_COUNT; i++ )
        ToriRSChrome_SetHidden(chrome, self->check_show[i], !self->overlays_open);
    ToriRSChrome_SetHidden(chrome, self->input_colour, !recolour);
    ToriRSChrome_SetHidden(chrome, self->button_recolour, !recolour);
    ToriRSChrome_SetHidden(chrome, self->button_new_floor, !recolour);
    ToriRSChrome_SetHidden(chrome, self->input_find, !icon);
    ToriRSChrome_SetHidden(chrome, self->chooser, !icon);
    ToriRSChrome_SetHidden(chrome, self->input_icon_name, !icon);
    ToriRSChrome_SetHidden(chrome, self->button_new_icon, !icon);
    ToriRSChrome_SetHidden(chrome, self->row_new_icon, !icon);
    ToriRSChrome_SetHidden(chrome, self->input_mapscene, !icon);
    ToriRSChrome_SetHidden(chrome, self->button_mapscene, !icon);
}

enum
{
    MINIMAP_TB_FOLLOW = 1,
    MINIMAP_TB_FIT,
    MINIMAP_TB_CENTRE,
    MINIMAP_TB_ZOOM_OUT,
    MINIMAP_TB_ZOOM_IN,
    MINIMAP_TB_OVERLAYS,
    /** + EditorMinimapTool. */
    MINIMAP_TB_TOOL = 10,
};

/** One drawn button: its plate (keyed), its caption; returns the x after it. */
static int
minimap_tb_button(
    struct ToriRSChrome* chrome,
    int g,
    int x,
    int y,
    const char* text,
    int key,
    int on)
{
    /* The graph's text face is about 6 px a character at 1x. */
    int const w = (int)strlen(text) * 6 + 10;
    ToriRSChrome_GraphRect(chrome, g, x, y + 1, w, MINIMAP_TB_ROW_H - 2, on ? 0xFF2F5878u : 0xFF3A3A3Au, 1, key);
    ToriRSChrome_GraphText(chrome, g, x + 5, y + 14, on ? 0xFFFFFFFFu : 0xFFD8D8D8u, text);
    return x + w + 3;
}

/** The toolbar: Follow, Fit, Centre, zoom - scale +, Overlays; then the
 *  tool as one segmented row. */
static void
minimap_toolbar_draw(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    const struct EditorViewState* st)
{
    static const char* const k_tools[EDITOR_MINIMAP_TOOL_COUNT] = { "Look", "Paint", "Icon", "Recolour" };
    struct ToriRSChrome* chrome = ui->chrome;
    int const g = self->toolbar;
    int const w = ui->chrome->widgets[g].w / (ToriRSChrome_Scale(chrome) > 0 ? ToriRSChrome_Scale(chrome) : 1);
    char scale[8];
    int x = 0;

    ToriRSChrome_GraphBegin(chrome, g);
    ToriRSChrome_GraphRect(chrome, g, 0, 0, w > 0 ? w : EDP_COL_W, MINIMAP_TB_H, 0xFF202020u, 1, 0);
    x = minimap_tb_button(chrome, g, x, 0, "Follow", MINIMAP_TB_FOLLOW, st->follow != 0);
    x = minimap_tb_button(chrome, g, x, 0, "Fit", MINIMAP_TB_FIT, 0);
    x = minimap_tb_button(chrome, g, x, 0, "Centre", MINIMAP_TB_CENTRE, 0);
    x = minimap_tb_button(chrome, g, x, 0, "-", MINIMAP_TB_ZOOM_OUT, 0);
    snprintf(scale, sizeof(scale), "%dx", self->view.zoom / EDITOR_MINIMAP_PX_PER_TILE);
    ToriRSChrome_GraphText(chrome, g, x + 2, 14, 0xFFFFFFFFu, scale);
    x += (int)strlen(scale) * 6 + 6;
    x = minimap_tb_button(chrome, g, x, 0, "+", MINIMAP_TB_ZOOM_IN, 0);
    (void)minimap_tb_button(chrome, g, x + 4, 0, self->overlays_open ? "Overlays ^" : "Overlays v", MINIMAP_TB_OVERLAYS,
        self->overlays_open);
    x = 0;
    for( int t = 0; t < EDITOR_MINIMAP_TOOL_COUNT; t++ )
        x = minimap_tb_button(chrome, g, x, MINIMAP_TB_ROW_H, k_tools[t], MINIMAP_TB_TOOL + t, self->tool == t);
    ToriRSChrome_GraphEnd(chrome, g);
}

static void
minimap_toolbar_press(
    struct EditorUi* ui,
    struct MinimapPanel* self,
    int key)
{
    struct EditorViewStateLink* link = minimap_link(ui);

    if( key >= MINIMAP_TB_TOOL && key < MINIMAP_TB_TOOL + EDITOR_MINIMAP_TOOL_COUNT )
    {
        minimap_set_tool(ui, self, key - MINIMAP_TB_TOOL);
        return;
    }
    switch( key )
    {
    case MINIMAP_TB_FOLLOW:
        (void)Editor_Minimap_SetFollow(ui, -1);
        break;
    case MINIMAP_TB_FIT:
        if( link && self->size > 0 )
            EditorMinimap_Fit(&self->view, self->base_x, self->base_z, self->size, link->state.focus_x,
                link->state.focus_z);
        break;
    case MINIMAP_TB_CENTRE:
        if( link )
        {
            self->view.center_x = link->state.focus_x + 0.5;
            self->view.center_z = link->state.focus_z + 0.5;
            (void)Editor_Minimap_SetFollow(ui, 1);
        }
        break;
    case MINIMAP_TB_ZOOM_OUT:
    case MINIMAP_TB_ZOOM_IN:
        EditorMinimap_ZoomStep(&self->view, self->view.well_w / 2, self->view.well_h / 2,
            key == MINIMAP_TB_ZOOM_IN ? 1 : -1);
        break;
    case MINIMAP_TB_OVERLAYS:
        self->overlays_open = !self->overlays_open;
        minimap_tool_fields(ui, self);
        break;
    default:
        break;
    }
}

int
Editor_Minimap_Toolbar(
    struct EditorUi* ui,
    const char* button)
{
    static const struct
    {
        const char* name;
        int key;
    } k_buttons[] = { { "follow", MINIMAP_TB_FOLLOW }, { "fit", MINIMAP_TB_FIT }, { "centre", MINIMAP_TB_CENTRE },
        { "zoom_out", MINIMAP_TB_ZOOM_OUT }, { "zoom_in", MINIMAP_TB_ZOOM_IN }, { "overlays", MINIMAP_TB_OVERLAYS } };
    struct MinimapPanel* self = Editor_UiPanelSelf(ui, "minimap");

    assert(ui);
    assert(button);
    if( !self )
        return 0;
    for( size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++ )
        if( strcmp(button, k_buttons[i].name) == 0 )
        {
            minimap_toolbar_press(ui, self, k_buttons[i].key);
            return 1;
        }
    return 0;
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

    /* The icon chooser's answers are taken whether the panel shows or not
     * (an agent's minimap_icons asks with it closed): an answer left untaken
     * kept `wait until=settled` waiting for ever. */
    if( ui->editor && self->queries_pending > 0 )
        minimap_chooser_take(ui, self);
    if( !ui->chrome->panels[self->panel].visible )
        return;
    self->wanted = 1;
    if( !link )
        return;
    st = &link->state;
    minimap_size_well(ui, self);
    self->block_count =
        services->minimap_blocks
            ? services->minimap_blocks(services->user_data, st->active_level,
                  ToriRSChrome_Checked(ui->chrome, self->check_show[MINIMAP_SHOW_COLLISION]) ? st->layers : 0,
                  self->blocks, EDITOR_MINIMAP_BLOCKS_MAX, &self->base_x, &self->base_z, &self->size)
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
        /* Fit: the largest whole scale that holds the window. */
        if( self->block_count > 0 )
            EditorMinimap_Fit(&self->view, self->base_x, self->base_z, self->size, st->focus_x, st->focus_z);
        else
        {
            self->view.center_x = st->focus_x + 0.5;
            self->view.center_z = st->focus_z + 0.5;
        }
        self->view_valid = 1;
        self->window_x = self->base_x;
        self->window_z = self->base_z;
        self->window_size = self->size;
    }
    if( st->follow )
        self->follow_off_by_pan = 0;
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
        snprintf(line, sizeof(line), "L%d  %d,%d  %d icons%s", st->active_level, self->hover_x, self->hover_z,
            self->icon_count, self->follow_off_by_pan ? "  panned: Follow off" : "");
    else
        snprintf(line, sizeof(line), "L%d  focus %d,%d  %d icons%s", st->active_level, st->focus_x, st->focus_z,
            self->icon_count, self->follow_off_by_pan ? "  panned: Follow off" : "");
    ToriRSChrome_SetText(ui->chrome, self->row_status, line);
    minimap_toolbar_draw(ui, self, st);
    minimap_draw(ui, self, st);
    if( ui->editor )
    {
        minimap_chooser_ask(ui, self);
        minimap_chooser_take(ui, self);
    }
    minimap_chooser_draw(ui, self);
    /* Every edit is refused on a labelled revision: the buttons say so. */
    ToriRSChrome_SetDisabled(ui->chrome, self->button_recolour, self->labelled || !self->pend_valid);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_mapscene, self->labelled);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_new_icon, self->labelled);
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
    minimap_tool_fields(ui, self);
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
                "tile; reloads live on Submit; Delete removes it",
                loc, element);
        break;
    }
    case EDITOR_MINIMAP_TOOL_RECOLOUR:
        snprintf(text, sizeof(text),
            "Recolour floor: a click reads the floor under it and what recolouring it reaches; Recolour this floor "
            "writes the minimap colour above; reloads live on Submit");
        break;
    default:
        snprintf(text, sizeof(text),
            "Look: click or drag moves the World view there");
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
    {
        /* Whole scales only (editor_minimap.h EDITOR_MINIMAP_PX_PER_TILE). */
        EditorMinimap_ZoomAbout(&self->view, self->view.well_w / 2, self->view.well_h / 2, zoom);
        EditorMinimap_ZoomStep(&self->view, self->view.well_w / 2, self->view.well_h / 2, 0);
    }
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
    /* A view never laid out (the panel not shown yet: an agent's
     * minimap_paint in a headless window) has no zoom and shows no tiles. */
    if( self->view.zoom > 0 )
    {
        EditorMinimap_WellToTile(&self->view, 0, 0, &out->visible_x0, &out->visible_z1);
        EditorMinimap_WellToTile(&self->view, self->view.well_w - 1, self->view.well_h - 1, &out->visible_x1,
            &out->visible_z0);
    }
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

    for( int i = 0; i < MINIMAP_SHOW_COUNT; i++ )
        if( widget == self->check_show[i] )
            return 1;
    if( widget == self->button_recolour )
    {
        char message[EDITOR_MINIMAP_TEXT_MAX];
        if( self->pend_valid )
            (void)Editor_Minimap_Recolour(ui, self->pend_x, self->pend_z, -1, 0, message, sizeof(message));
        return 1;
    }
    if( widget == self->button_mapscene )
    {
        char message[EDITOR_MINIMAP_TEXT_MAX];
        const char* text = ToriRSChrome_Text(ui->chrome, self->input_mapscene);
        char* end = NULL;
        long value = strtol(text, &end, 10);
        if( end == text || *end != '\0' )
            Editor_UiStatus(ui, "Scenery symbol refused: type the mapscene number (-1 for none)");
        else
            (void)Editor_Minimap_SetMapscene(ui, -1, (int)value, 0, message, sizeof(message));
        return 1;
    }
    if( widget == self->button_new_icon )
    {
        char message[EDITOR_MINIMAP_TEXT_MAX];
        (void)Editor_Minimap_NewIconType(ui, -1, ToriRSChrome_Text(ui->chrome, self->input_icon_name), -1, message,
            sizeof(message));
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
        (void)Editor_Minimap_Recolour(ui, tx, tz, -1, 1, message, sizeof(message));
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

    if( event->widget == self->toolbar )
    {
        if( event->kind == TORIRS_CHROME_EVENT_GRAPH_PRESS && event->key > 0 )
            minimap_toolbar_press(ui, self, event->key);
        return 1;
    }
    if( event->widget == self->chooser )
    {
        if( event->kind == TORIRS_CHROME_EVENT_GRAPH_PRESS )
        {
            int const row = event->y / MINIMAP_CHOOSER_ROW_H;
            if( row >= 0 && row < self->shown_count )
            {
                const struct MinimapMarker* m = &self->markers[self->shown[row]];
                self->icon_loc = m->loc_id;
                minimap_set_tool(ui, self, EDITOR_MINIMAP_TOOL_ICON);
            }
        }
        else if( event->kind == TORIRS_CHROME_EVENT_GRAPH_WHEEL )
        {
            /* A notch up (positive) shows earlier rows, as a list does. */
            self->chooser_scroll += event->value > 0 ? -MINIMAP_CHOOSER_ROWS / 2 : MINIMAP_CHOOSER_ROWS / 2;
            if( self->chooser_scroll < 0 )
                self->chooser_scroll = 0;
        }
        return 1;
    }
    if( event->widget != self->graph || !self->view_valid )
        return 0;
    /* The pointer controls (docs/MAPED_HOTKEYS.md "Minimap pointer"): the
     * wheel zooms about the pointer by whole scales; ctrl+wheel and a
     * touchpad's pinch (the chrome's GRAPH_PINCH) zoom the same way; a
     * touchpad's two-finger scroll and a middle-button drag (the App hands
     * it to the chrome as a pan) pan, and a pan turns Follow off. */
    if( event->kind == TORIRS_CHROME_EVENT_GRAPH_PINCH )
    {
        int const steps = EditorMinimap_PinchSteps(&self->scroll, event->value / 65536.0);
        if( steps )
            EditorMinimap_ZoomStep(&self->view, event->x, event->y, steps);
        return 1;
    }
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
        /* A notch up (positive) zooms in, as the World camera does. */
        EditorMinimap_ZoomStep(&self->view, event->x, event->y, event->value > 0 ? 1 : -1);
        return 1;
    case TORIRS_CHROME_EVENT_GRAPH_SCROLL:
        if( EditorMinimap_ScrollPan(&self->view, &self->scroll, event->dx, event->dy) && follow )
        {
            /* Panning means "look elsewhere": Follow goes off and says so;
             * the checkbox (or Centre on World view) brings it back. */
            (void)Editor_Minimap_SetFollow(ui, 0);
            self->follow_off_by_pan = 1;
        }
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
    /* The map is the panel: a one-line status row, the toolbar (two drawn
     * strips: Follow, Fit, Centre, zoom, Overlays; the tool), the Overlays
     * rows only while that dropdown is open, then the map taking every pixel
     * the rest leave (minimap_size_well), one reach line, and the armed
     * tool's own fields (minimap_tool_fields). */
    self->row_status = ToriRSChrome_Label(chrome, self->panel, "");
    ToriRSChrome_SetTooltip(chrome, self->row_status, "The active level as the client bakes it; no roofs");
    self->toolbar = ToriRSChrome_Graph(chrome, self->panel, "", edp_px(ui, MINIMAP_TB_H));
    ToriRSChrome_GraphSetBare(chrome, self->toolbar, 1, edp_px(ui, MINIMAP_TB_H));
    {
        static const char* const k_show[MINIMAP_SHOW_COUNT] = { "Footprint of the World view",
            "Collision (the View layers chosen)", "Chunk grid", "Square borders", "Square badges (chips)" };
        static const char* const k_tips[MINIMAP_SHOW_COUNT] = { "A thin outline of what the World view draws",
            "The World view's collision layers, drawn thin over the map", "8x8-tile zone lines",
            "64-tile map square lines", "Orange: forked here; red: not on the world map" };
        for( int i = 0; i < MINIMAP_SHOW_COUNT; i++ )
        {
            self->check_show[i] = ToriRSChrome_Checkbox(chrome, self->panel, k_show[i], i == MINIMAP_SHOW_FOOTPRINT);
            ToriRSChrome_SetTooltip(chrome, self->check_show[i], k_tips[i]);
        }
    }
    self->graph = ToriRSChrome_Graph(chrome, self->panel, "", edp_px(ui, MINIMAP_WELL_H));
    ToriRSChrome_GraphSetWheel(chrome, self->graph, 1);
    for( int r = 0; r < MINIMAP_REACH_ROWS; r++ )
        self->row_reach[r] = ToriRSChrome_Label(chrome, self->panel, " ");
    self->input_colour = ToriRSChrome_TextInput(chrome, self->panel, "minimap colour", "#808080");
    ToriRSChrome_SetTooltip(chrome, self->input_colour, "#rrggbb: an underlay's colour=, an overlay's blendcolour=");
    self->button_recolour = ToriRSChrome_Button(chrome, self->panel, "Recolour this floor");
    ToriRSChrome_SetTooltip(chrome, self->button_recolour, "The floor Recolour last read; reloads live on Submit");
    self->input_mapscene = ToriRSChrome_TextInput(chrome, self->panel, "mapscene", "");
    ToriRSChrome_SetTooltip(chrome, self->input_mapscene, "The scenery symbol number; -1 for none");
    self->button_mapscene = ToriRSChrome_Button(chrome, self->panel, "Scenery symbol of the selected loc");
    ToriRSChrome_SetTooltip(chrome, self->button_mapscene, "mapscene= on its type: every placement of it");
    self->input_find = ToriRSChrome_TextInput(chrome, self->panel, "find icon", "");
    ToriRSChrome_SetTooltip(chrome, self->input_find, "Marker loc types with mapfunction=: name, #id or eN");
    self->chooser = ToriRSChrome_Graph(chrome, self->panel, "", edp_px(ui, MINIMAP_CHOOSER_ROWS * MINIMAP_CHOOSER_ROW_H));
    ToriRSChrome_GraphSetWheel(chrome, self->chooser, 1);
    self->input_icon_name = ToriRSChrome_TextInput(chrome, self->panel, "new icon name", "");
    self->button_new_icon = ToriRSChrome_Button(chrome, self->panel, "New icon type (copy chosen marker)");
    ToriRSChrome_SetTooltip(chrome, self->button_new_icon, "Copy to new of the chosen marker, same mapelement");
    self->button_new_floor = ToriRSChrome_Button(chrome, self->panel, "New floor of this colour...");
    ToriRSChrome_SetTooltip(chrome, self->button_new_floor, "Opens the Palette, which makes floor records");
    self->row_new_icon = ToriRSChrome_Label(chrome, self->panel, "New mapelement: refused by the server (SAVE_AS)");
    ToriRSChrome_SetTooltip(chrome, self->row_new_icon, "Copy to new of a marker loc reuses an element");
    ToriRSChrome_ButtonSetFill(chrome, self->button_recolour, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_mapscene, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_new_icon, 1);
    ToriRSChrome_ButtonSetFill(chrome, self->button_new_floor, 1);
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
