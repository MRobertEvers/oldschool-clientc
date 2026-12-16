#ifndef SRC_EDITOR_PANELS_EDPANEL_COMMON_H
#define SRC_EDITOR_PANELS_EDPANEL_COMMON_H

/* Private to src/editor/panels/: what every module repeats. */

#include "editor/editor.h"
#include "editor/editor_cfg.h"
#include "editor/editor_ui.h"
#include "editor/panels/edpanel_ops.h"
#include "ui/uitree_debug_overlay.h"

#include <assert.h>

/* Default panel origins, in 1x chrome pixels (scaled by edp_px). Every panel
 * is draggable; these are where they open. */
#define EDP_RAIL_X 4
#define EDP_TOP_Y 28
#define EDP_COL_X 48
#define EDP_COL_W 196
#define EDP_PICKER_W 400

/* The default layout (editor_ui.c Editor_UiLayout), in 1x chrome pixels.
 *
 * EDP_GRID is the dock grid's cell: a dropped panel's origin and a resized
 * panel's size snap to it. 8 because every chrome metric is built on it at 1x
 * -- the 6 px pad plus the 1 px rule each side, the 18 px row plus its 3 px
 * gap is 21, the 32 px icon box plus its gap is 34 -- so one cell is about
 * one gap's slack: a panel never lands more than 4 px from where it was let
 * go, and two panels on grid lines are never one rule apart. 16 would visibly
 * jump a panel half a row. It scales with the chrome (16 px at 2x).
 *
 * The dock column takes EDP_DOCK_W_PERCENT of the surface's width, at least
 * EDP_DOCK_W_MIN (the 196 px the panels were authored at) and at most
 * EDP_DOCK_W_MAX (the picker's authored width). Each panel in it gets at
 * least EDP_DOCK_MIN_H (its title and about six rows; the rest scrolls). */
#define EDP_GRID 8
#define EDP_DOCK_W_PERCENT 22
#define EDP_DOCK_W_MIN 200
#define EDP_DOCK_W_MAX 400
#define EDP_DOCK_MIN_H 160
/** The least a window of the bottom strip (Output, History, Problems) is
 *  shown at under its tabs, 1x px: four rows of its list and its button. The
 *  column's floor above is for a panel of controls; held to it, the strip's
 *  least passed a quarter of a 900 px window by one pixel when the editor's
 *  theme made a row 22 px, and the strip was parked at every boot. */
#define EDP_STRIP_MIN_H 112
/* Compact panels (Editor_UiSetCompact -1): automatic below this LOGICAL
 * surface (device px / chrome scale). 1366x768 and smaller laptops, 1280x720,
 * tablets; a 1440x900 MacBook at 2x (2880x1800) is not compact. */
#define EDP_COMPACT_H 800
#define EDP_COMPACT_W 1280
/* The world keeps at least this share of the surface's area at every size:
 * the console strip is capped (then dropped) to hold it. */
#define EDP_WORLD_MIN_PERCENT 60
/* The tool rail: one column is the 32 px box plus 3 px of strip each side;
 * each further column adds a box and a 2 px gap (dbg_build_toolbar). */
#define EDP_RAIL_W 38
#define EDP_RAIL_PITCH 34

/** A 1x-authored layout constant at the chrome's current scale, rounded once
 *  to device pixels where the chrome rounds its own (Editor_UiPx). */
static inline int
edp_px(
    const struct EditorUi* ui,
    int px)
{
    assert(ui);
    return Editor_UiPx(ui, px);
}

/** The surface's width in chrome pixels (0 before the first SetSurface). */
static inline int
edp_surface_w(const struct EditorUi* ui)
{
    assert(ui);
    return ui->chrome->surface_w;
}

/**
 * Submit `count` commands as ONE undo step and report what happened.
 * `what` names the edit for the console ("raise", "paste"). Returns how many
 * the authority accepted.
 */
int
edp_apply(
    struct EditorUi* ui,
    const struct Editor_Cmd* commands,
    int count,
    const char* what);

/** 1 when a dirty document feeds the pack revconfig's generated tables (a
 *  name table, or on a world a record): asked before a Save all, so
 *  edp_note_tables_stale can say what the save left stale. */
int
edp_tables_dirty(struct EditorUi* ui);

/** The status sentence for a Save that left pack/<name>'s generated tables
 *  stale until RUN or Publish regenerates them (maped-pack-revconfig). */
void
edp_note_tables_stale(struct EditorUi* ui);

/** After a Save all: on a labelled revision (Editor_AllocWorld FROZEN), say
 *  in the Console how many client documents (squares, interfaces, records'
 *  client sections) the server refused, and where such content is made. */
void
edp_note_frozen_unsaved(struct EditorUi* ui);

/**
 * Save all without stalling the window (Editor_SaveAllBegin): the Save
 * button's and the hotkey's path. The Console says "saving" at once and the
 * outcome when the server answers -- inside this call for an embedded
 * server, on a later frame (edp_save_all_tick) for one in its own process.
 * `done` (may be NULL) runs after the common outcome lines with the count
 * Editor_SaveAll would have returned. A second Save all while one runs is
 * refused with a Console line.
 */
void
edp_save_all(
    struct EditorUi* ui,
    void (*done)(struct EditorUi* ui, int saved));

/** Once per frame (Editor_UiTick): land a Save all's answer. */
void
edp_save_all_tick(struct EditorUi* ui);

/**
 * Once per frame: the pending state of this window's edits. Answers that came
 * after their call returned are said in the status line (a refused edit, an
 * Undo's count: Editor_SetEditReport); edits the server has not answered for
 * EDP_EDITS_WAIT_SAY_MS are said once ("Waiting for the editor server: N
 * edits..."), and so is the server catching up. Input stays live meanwhile:
 * later edits queue behind the pending ones and apply in order.
 */
void
edp_edits_tick(struct EditorUi* ui);

/** Open document (kind, key) in the mirror unless it already is. 0 when the
 *  session cannot (no editor, or the authority refused). */
int
edp_ensure_doc(
    struct EditorUi* ui,
    enum Editor_DocKind kind,
    const char* key);

/**
 * The panels' catalog lookups, each saying which kind of site asks
 * (editor_host.h Editor_HostMapEdCatalogRecordCached answers BUSY while the
 * answer is on its way):
 *
 *   EDP_ASK_DISPLAY  code that draws (a row's name, a label, a preview), run
 *                    every frame or on the next refresh: BUSY is "not yet",
 *                    and the next frame asks again. Never use it for what a
 *                    click does.
 *   EDP_ASK_ACTION   what a click, a hotkey or an agent verb DOES: on BUSY
 *                    the action that asked is remembered and RUNS AGAIN when
 *                    the answer is in (edp_edits_tick; an agent verb is asked
 *                    again by the agent server), and the caller returns
 *                    without acting and without a refusal. An ACTION ask with
 *                    no action running has nothing to run again: a click
 *                    would be lost, so it asserts in a debug build and is
 *                    said as an error in a release one.
 *   EDP_ASK_EITHER   a helper both kinds call (a record cache a panel fills
 *                    while drawing and while applying): ACTION inside an
 *                    action, DISPLAY outside one.
 *
 * The caller owns the copy and frees it (Editor_HostCatalogRecordFree /
 * PageFree), as with the synchronous calls.
 */
enum EdpAskKind
{
    EDP_ASK_DISPLAY = 0,
    EDP_ASK_ACTION,
    EDP_ASK_EITHER,
};

enum EditorHost_Status
edp_ask_record(
    struct EditorUi* ui,
    enum EdpAskKind site,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record);

enum EditorHost_Status
edp_ask_query(
    struct EditorUi* ui,
    enum EdpAskKind site,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page);

/** edp_ask_record(ui, EDP_ASK_EITHER, ...): the helpers' spelling. */
enum EditorHost_Status
edp_ensure_record(
    struct EditorUi* ui,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record);

/**
 * A record's LAYERS, from the server's answer (CATALOG_RECORD): the client's
 * one reading of "where is this record", shared by the Record panel, the NPC
 * editor and the encounter builder. The server's catalog sources are exactly
 * the files the open revconfig's lists name (editor_records.h), in merge order.
 *
 *   base     the file of the record's base block (a CACHE source: the
 *            revision's export today, its home or the dump once organized;
 *            on a world its own copy over the revision's), opened by the plain
 *            key "<type>:<name>"; "" when no file states it yet
 *   overlays every other source under server/scripts, a path below it, with
 *            the line of its header
 *   own      1 when the record needs the editor's own overlay
 *            (<root>/edited/<name>/configs/<name>.<type>) to write a server
 *            field to: no authored overlay states it, and its base is the
 *            export or a world's configs file (a record stated WHOLE in a home
 *            or the dump is edited in that one block: base_whole)
 */
struct EdpRecordLayers
{
    char base[EDITOR_DOC_KEY_MAX];
    /** On a world, its own record file (outside the script tree) that states
     *  it: the base, when no other revconfig's list names it. */
    char world_file[EDITOR_DOC_KEY_MAX];
    /** Another revconfig's list names the base's file too: a world's save
     *  writes a file of its own (EditorHost_CatalogSource.shared). */
    int base_shared;
    char overlays[EDITOR_CFG_RECORD_LAYERS_MAX][EDITOR_DOC_KEY_MAX];
    int overlay_lines[EDITOR_CFG_RECORD_LAYERS_MAX];
    int overlay_count;
    int own;
    /** The base states the record WHOLE (a home, the dump, a world's copy of
     *  a revision file): edits may be written there (base_writable). */
    int base_whole;
};

/** Fill `out` from `record` (status OK) for config type `type`, at most
 *  `max_overlays` overlays (the own one included when `own`). */
void
edp_record_layers(
    const struct EditorHost_CatalogRecord* record,
    const char* type,
    int max_overlays,
    struct EdpRecordLayers* out);

/** 1 when every edit, Undo, save and create this window sent is answered, so
 *  the mirror and the History read what the server holds: a builder that
 *  plans splices against the mirror, or counts what its stroke applied, asks
 *  this before its stroke. 0 while some are on their way: the action that
 *  asked is remembered and RUNS again when they are answered (an agent verb
 *  is asked again by the agent server); nothing waits. */
int
edp_ensure_settled(struct EditorUi* ui);

/** 1 when the last edp_ensure_doc of `key` found it still on its way (not a
 *  failure: the action that asked runs again when it arrives). */
int
edp_doc_on_its_way(
    struct EditorUi* ui,
    const char* key);

/** edp_ensure_doc for a caller that asks again on a later frame (a panel's
 *  tick): 1 loaded, 0 still on its way (nothing waits for it), -1 the server
 *  cannot open it (Editor_OpenDocAsync). */
int
edp_ensure_doc_async(
    struct EditorUi* ui,
    enum Editor_DocKind kind,
    const char* key);

/* ---- one field of a record (edpanel_common.c) --------------------------------
 *
 * The record-edit path the Palette's Recolour takes: the record's CFG
 * document ("<type>:<name>"; on a world, a cache record's key is the world's
 * copy of it, configs/<world>/<name>.<type>, read from the revision's block
 * until it exists), one CFG_FIELD command, one undo step. */

/** Field `key` of record `type`:`name` to `value`: 1 applied, 0 it reads so
 *  already, -1 refused (`message` says why either way). */
int
edp_record_field_set(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    const char* key,
    const char* value,
    char* message,
    size_t message_size);

/** Field `key` of the record as this mirror holds it (opened if needed): 1
 *  with `out`, 0 when the block does not state it. */
int
edp_record_field_get(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    const char* key,
    char* out,
    size_t out_size);

/** The record name of floor `jm2_id` (a .jm2 id: config id + 1) of `type`
 *  ("underlay" / "overlay"): the world's name ledger (pack:<type>.names),
 *  then the revision's index (compack:<type>), else "<type>_<id>". */
void
edp_floor_record_name(
    struct EditorUi* ui,
    const char* type,
    int jm2_id,
    char* out,
    size_t out_size);

/** Commands scratch shared by the modules: one tool action at a time. */
struct Editor_Cmd*
edp_scratch(int* out_capacity);

/* ---- shared actions (edpanel_actions.c) -------------------------------------
 *
 * What the menu bar, the locs panel, the rectangle panel and the world keys
 * all do, done once. Each builds commands with edpanel_ops.h, submits them as
 * one undo step, moves the selection to where the locs now are, and says what
 * happened in the console. Return the edits accepted.
 */
int
edp_locs_nudge(
    struct EditorUi* ui,
    int dx,
    int dz);

int
edp_locs_move_to(
    struct EditorUi* ui,
    int world_x,
    int world_z);

int
edp_locs_rotate(struct EditorUi* ui);

int
edp_locs_reshape(struct EditorUi* ui);

int
edp_locs_duplicate(struct EditorUi* ui);

int
edp_locs_delete(struct EditorUi* ui);

/** The status bar's confirmation of a delete that applied (design section
 *  7): "Deleted Oak tree at 3245,3210 L0; Ctrl+Z undoes it" for one loc (its
 *  cache name once resident, else "loc <id>"), "Deleted N locs; ..." for a
 *  set. `ref` is the first deleted loc. */
void
edp_locs_say_deleted(
    struct EditorUi* ui,
    const struct Editor_LocRef* ref,
    int applied);

/* ---- a loc's shapes (edpanel_actions.c) -------------------------------------
 *
 * What the App's cache says loc `loc_id` can be placed as
 * (Editor_LocShapeMask), through ui->app_services.loc_record. 1 with
 * *out_mask when known; 0 when the record is not resident yet (asked for --
 * it answers a frame or two later). A window with no loc service (a
 * controller, a headless harness) answers 1 with every shape: it cannot
 * judge, and the authority accepts any shape (content ships hand-written
 * ones).
 */
int
edp_loc_shapes(
    struct EditorUi* ui,
    int loc_id,
    uint32_t* out_mask);

/** 1 when loc `loc_id` has a model for `shape`; else 0 and one console line
 *  for `what` naming the shapes it does have (or that it is still loading). */
int
edp_loc_shape_check(
    struct EditorUi* ui,
    int loc_id,
    int shape,
    const char* what);

/** Keep the Place pose on a shape the catalog's loc pick has: a pick whose
 *  shapes do not include the pose (a new pick, a relayed STATE_TOOLS, the
 *  dropdown) snaps to its first shape. Returns 1 when it moved the pose.
 *  Run every frame by the Locs panel. */
int
edp_place_pose_follow(struct EditorUi* ui);

/** The Place pose's next shape among the pick's own shapes (Shift+Q with
 *  nothing selected), and its next quarter turn (Q). */
void
edp_place_reshape(struct EditorUi* ui);

void
edp_place_rotate(struct EditorUi* ui);

/** Give every selected loc `shape` (the shape strip): only those of the
 *  selected locs that have it change; the rest are named in the console. */
int
edp_locs_set_shape(
    struct EditorUi* ui,
    int shape);

/** Swap every selected loc to the catalog's loc pick (same tile, shape and
 *  rotation; a loc whose shape the pick lacks stays, named in the console). */
int
edp_locs_swap(struct EditorUi* ui);

/** Fit every selected wall to the walls of its own loc around it
 *  (Editor_LocFitWall): one step. */
int
edp_locs_fit(struct EditorUi* ui);

/** "Fit walls to neighbours" for the Place tool (default on): the place and
 *  the ghost take the fitted shape and rotation where a wall of the picked
 *  loc stands next to the hovered tile. Shared tool state
 *  (EditorUiTools::place_fit, STATE_TOOLS): every window of the Client, its
 *  Locs panel and its Catalog pane read the same bit. */
int
edp_place_fit_enabled(const struct EditorUi* ui);

void
edp_place_fit_set(
    struct EditorUi* ui,
    int on);

/** The pose a place at (world_x, world_z, level) takes: the Place pose, or
 *  with fit on the fitted wall shape and rotation. What the click places and
 *  what the ghost shows. */
void
edp_place_pose_at(
    struct EditorUi* ui,
    int world_x,
    int world_z,
    int level,
    int* out_shape,
    int* out_rotation);

/** The Locs panel's shape strip, for the App to render its thumbnails: the
 *  subject loc, its shapes in strip order, and the model view to fill (one
 *  sprite, the shapes side by side). 0 when the strip is empty. */
int
Editor_Locs_ShapeStrip(
    struct EditorUi* ui,
    int* out_loc_id,
    int out_shapes[23],
    int* out_view);

/** The App rendered the strip: scene sprite `scene_id` (`version` bumps per
 *  picture), `strip_w` x `strip_h`, `slot_w` wide per shape. The strip is a
 *  GRAPH (workbench 6.3): the panel draws the picture and keys each slot, so
 *  a click on a thumbnail reshapes (or sets the pose) as its button does. */
void
Editor_Locs_ShapeStripSprite(
    struct EditorUi* ui,
    int scene_id,
    int strip_w,
    int strip_h,
    int slot_w,
    uint32_t version);

/** Place `loc_id` at a world tile; the placed loc becomes the selection. A
 *  shape the loc has no model for is refused with a console line. */
int
edp_locs_place(
    struct EditorUi* ui,
    int loc_id,
    int shape,
    int rotation,
    int world_x,
    int world_z,
    int level);

/* ---- the Place drag and the Select tool's sets (workbench 6.3) -------------
 *
 * World-free halves of the World's direct manipulation: the App turns the
 * pointer into absolute tiles (editor_panel.c) and these do the rest, so a
 * headless test drives exactly what a drag does. */

/** Open a Place drag at (world_x, world_z) on `level` with the catalog's loc
 *  pick. 0 (and the run left closed) when there is no loc pick: the release
 *  is then the plain click it always was. */
int
edp_run_begin(
    struct EditorUi* ui,
    struct Editor_PlaceRun* run,
    int world_x,
    int world_z,
    int level);

/** Carry the drag to (world_x, world_z) (`constrain`: one axis) and re-plan
 *  when the run changed. The first refused tile of the run is said in the
 *  status bar, once a run. Returns 1 when the plan changed. */
int
edp_run_to(
    struct EditorUi* ui,
    struct Editor_PlaceRun* run,
    int world_x,
    int world_z,
    int constrain);

/** Release: a run of two or more tiles is planned afresh against the
 *  document and placed, one undo step; the placed pieces become the
 *  selection. Returns the edits applied; -1 when the run was one tile (a
 *  click: the caller places it the way a click does). The run is closed. */
int
edp_run_end(
    struct EditorUi* ui,
    struct Editor_PlaceRun* run);

/** Drop a drag without placing anything (Escape, the editor closing). */
void
edp_run_cancel(struct Editor_PlaceRun* run);

/** Join `refs` to the loc selection by `mode` and say what changed; `what`
 *  names the gesture in the console ("marquee", "select same"). Returns the
 *  selection's new count. */
int
edp_select_refs(
    struct EditorUi* ui,
    const struct Editor_LocRef* refs,
    int n,
    enum Editor_LocSelectMode mode,
    const char* what);

/** The marquee: every loc on `rect->level` whose footprint (its record's
 *  size, turned) touches the rectangle, joined by `mode`. */
int
edp_select_rect(
    struct EditorUi* ui,
    const struct Editor_TileRect* rect,
    enum Editor_LocSelectMode mode);

/** Select same: every loc `loc_id` on `level` in the open squares. */
int
edp_select_same(
    struct EditorUi* ui,
    int loc_id,
    int level,
    enum Editor_LocSelectMode mode);

/** The rectangle tool's clipboard ops. Copy takes the rectangle's tiles, its
 *  locs and -- "with spawns" -- the npc and ground-item spawns standing in
 *  it, whichever file makes them; Paste lands them as one undo step (a
 *  pasted spawn is an edited row of the square it lands in) at the
 *  rectangle's SW corner when one is latched, else at (world_x, world_z).
 *  Both say what they carried in the status bar. */
int
edp_rect_copy(struct EditorUi* ui);

/** The Rectangle panel's "with spawns" box (on by default): whether Copy
 *  takes the rectangle's spawns and Paste stands the copied ones. */
int
edp_rect_with_spawns(void);

void
edp_rect_set_with_spawns(int on);

int
edp_rect_paste(
    struct EditorUi* ui,
    int world_x,
    int world_z,
    int level);

/** Paste at exactly (world_x, world_z, level), whatever the rectangle (the
 *  Paste hotkey: the hovered tile). */
int
edp_rect_paste_at(
    struct EditorUi* ui,
    int world_x,
    int world_z,
    int level);

int
edp_rect_fill(struct EditorUi* ui);

int
edp_rect_clear(struct EditorUi* ui);

/** The rectangle flattened to the latched tile's height (else its first
 *  corner's) with the Plateau skirt (Editor_TileRectPlateau). */
int
edp_rect_plateau(struct EditorUi* ui);

/** Whether the clipboard holds tiles, and its size. */
int
edp_rect_clip_size(
    int* out_w,
    int* out_h);

/** Clear the whole square (every tile absent, every loc gone): the picker's
 *  Delete. One undo step. The square must be open. */
int
edp_square_clear(
    struct EditorUi* ui,
    int map_x,
    int map_z);

/** What edp_square_create_begin runs when its create is answered (the square
 *  in the mirror when `status` is OK): `spawns` the spawns it brought,
 *  `ctx` the caller's bytes. Runs outside the fact drain: it may act. */
typedef void (*Edp_SquareCreatedFn)(
    struct EditorUi* ui,
    const struct EditorHost_DocCreate* request,
    enum EditorHost_Status status,
    int spawns,
    void* ctx);

#define EDP_SQUARE_CTX_MAX 512

/**
 * A square create, and a copy that brings its spawns (New square's "Copy of
 * ...", Copy to..., a scratch square's Place), WITHOUT WAITING: DOC_CREATE
 * with `request` joins the edit queue and this returns; when it is answered
 * -- `with_spawns`, the copy template, another square's coordinates -- every
 * spawn standing in the source is added to the created square's edited
 * spawn file on the same local tiles (edp_square_spawn_commands), then
 * `done` runs. One undo step where the server lets a create join a stroke
 * (TORIRSMAPED_CAP_DOC_CREATE_STROKE): the stroke stays open across the
 * frames until the answer (Undo takes the square and its spawns together);
 * else the create's step and the spawns' after it. OK when queued; another
 * status at once (and `done` does not run) when it was not. `ctx`
 * (ctx_size <= EDP_SQUARE_CTX_MAX bytes) is copied. Needs ui->editor.
 */
enum EditorHost_Status
edp_square_create_begin(
    struct EditorUi* ui,
    const struct EditorHost_DocCreate* request,
    int with_spawns,
    Edp_SquareCreatedFn done,
    const void* ctx,
    int ctx_size);

/** Creates begun with edp_square_create_begin not answered yet. */
int
edp_square_creates_pending(void);

/** A placed scratch square's slot emptied: edp_square_clear, and every row
 *  of the slot's edited spawn file with it (its spawns went to the placed
 *  square). One undo step. Returns the edits applied. */
int
edp_scratch_clear(
    struct EditorUi* ui,
    int map_x,
    int map_z);

/** The SPAWN adds among `commands` (just applied) are spawns this window
 *  stood in the world: counted into EditorUi::spawns_added_*, which the
 *  Spawns panel answers by turning "Show spawns in the world" on and saying
 *  so. edp_apply calls it for a "place spawn"; a paste, a stamp drop and a
 *  square copy call it for the spawns they bring. */
void
edp_spawns_note_added(
    struct EditorUi* ui,
    const struct Editor_Cmd* commands,
    int count);

/* ---- the tile grid (edpanel_common.c) ---------------------------------------
 *
 * A ground grid over the tiles round the pointer (the camera's tile when the
 * pointer is off the world) and a border round each open square, a chevron
 * on its north edge: what tells a blank square's edges and north apart
 * (N1, 2026-11-09). EditorUi::tile_grid holds the mode; the World's overlay
 * draws it (app_overlay.c).
 */
enum Editor_TileGridMode
{
    /** On a square that holds no loc yet; off once it does. */
    EDITOR_TILE_GRID_AUTO = 0,
    EDITOR_TILE_GRID_ON,
    EDITOR_TILE_GRID_OFF,
    EDITOR_TILE_GRID_MODE_COUNT
};

/** Set the mode and say it in the status bar. */
void
edp_tile_grid_set(
    struct EditorUi* ui,
    enum Editor_TileGridMode mode);

/** Auto -> On -> Off -> Auto: what a View row or a hotkey calls. Returns
 *  the new mode. */
enum Editor_TileGridMode
edp_tile_grid_cycle(struct EditorUi* ui);

/** Whether the grid is drawn over a square holding `loc_count` locs. */
int
edp_tile_grid_shows(
    const struct EditorUi* ui,
    int loc_count);

struct Editor_Picker;

/** The square picker's model (fetching the atlas if it has not yet), for the
 *  New dialog's checks. NULL when there is no picker or no atlas. */
const struct Editor_Picker*
edp_squares_picker(struct EditorUi* ui);

/* ---- the active level (edpanel_common.c) -----------------------------------
 *
 * The plane every world tool edits. `tools.edit_level` -1 (Auto) follows the
 * plane under the pointer, as the editor always has; 0..3 PINS a plane: the
 * click, the hover, the brush footprint, the ghosts, the rectangle and the
 * inspector all take that plane, and the view's level cap (`tools.vis_level`)
 * follows it, so the planes above are not drawn (roofs off) and the pinned
 * one is what the pointer meets. "Above" keeps the pin but draws every level
 * (vis cap -1) for context. The control is the menu bar's Level row
 * (edpanel_menubar.c); the keys are hotkey actions (PageUp / PageDown step,
 * Ctrl+0..3 pin, Ctrl+4 Auto, Ctrl+5 Above; edpanel_hotkeys.c). The level is shared Client state
 * (STATE_EDIT_LEVEL): another window's change lands in `edit_level` through
 * Editor_UiApplyState, and the menu bar's tick makes the cap follow it.
 */
#define EDP_LEVEL_AUTO (-1)

/** The view cap a change of the edit level from `old_edit` (with cap
 *  `old_vis`) to `new_edit` leaves: Auto draws every level (-1); a pin caps
 *  the view at itself, unless the old pin was already showing everything
 *  ("Above"), which a step keeps. */
int
edp_level_follow_vis(
    int old_edit,
    int old_vis,
    int new_edit);

/** Pin `level` (0..3) or EDP_LEVEL_AUTO: the edit level, the cap that
 *  follows it, and STATE_EDIT_LEVEL published to the Client's other windows. */
void
edp_level_set(
    struct EditorUi* ui,
    int level);

/** Step the pinned level by `delta`, clamped to 0..3. From Auto the step
 *  starts at `auto_level`, the plane under the pointer. Returns the level. */
int
edp_level_step(
    struct EditorUi* ui,
    int delta,
    int auto_level);

/** Pinned: 1 draws every level above the pin too (cap -1), 0 caps the view at
 *  the pin again. Under Auto it does nothing and returns 0. */
int
edp_level_show_above(
    struct EditorUi* ui,
    int on);

/** 1 while a level is pinned and every level is drawn. */
int
edp_level_showing_above(const struct EditorUi* ui);

/** The plane a world click or the hover edits: the pinned level, else the
 *  plane under the pointer (`hover_level`), clamped to 0..3. */
int
edp_level_click(
    const struct EditorUi* ui,
    int hover_level);

/* ---- the brush steppers and the hints (edpanel_common.c) ------------------- */

enum Edp_BrushField
{
    EDP_BRUSH_RADIUS = 0,
    EDP_BRUSH_STEP,
    EDP_BRUSH_STRENGTH,
};

/** Step one brush control by `delta` notches (radius and step by 1, strength
 *  by 5), clamped to its slider's range; the Terrain sliders follow on their
 *  next tick. Returns the new value. */
int
edp_brush_step(
    struct EditorUi* ui,
    enum Edp_BrushField field,
    int delta);

/** A menu row: `text`, a tab, and the action's chords ("Undo\tCtrl+Z"); the
 *  chrome draws the part after the tab right-aligned. `text` alone when
 *  the action is unbound. */
void
edp_hotkey_row(
    const struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    const char* text,
    char* out,
    int out_size);

/** A tooltip: `text` then "  [<chords>]"; `text` alone when unbound. */
void
edp_hotkey_tip(
    const struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    const char* text,
    char* out,
    int out_size);

/**
 * The chord a control wears (workbench 6.0, design section 15 surfaces 2 and
 * 3), from the live table's display spelling: `widget` (a BUTTON) wears
 * `action`'s first chord as a keycap after its caption, and its tooltip ends
 * with every chord ("Delete, Backspace") when there are more than the one it
 * wears. "" when the action is unbound. A module calls it at register and
 * again whenever ui->hotkeys.serial moves, so a rebind relabels it on the
 * next frame.
 */
void
edp_button_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action);

/** The same for an ICONBUTTON: the first chord as the badge in its icon
 *  box's corner, every chord after its tooltip. */
void
edp_iconbutton_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action);

/** Only the tooltip's chord, for a control that wears none (a slider, a
 *  command icon): every chord of `action`, "" when unbound. */
void
edp_tooltip_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action);

/** Release the scratch and the clipboard (Editor_UiFree). */
void
edp_scratch_free(void);

void
edp_actions_free(void);

#endif
