#ifndef SRC_EDITOR_PANELS_EDPANELS_H
#define SRC_EDITOR_PANELS_EDPANELS_H

/**
 * The main window's panel modules (brief section 1, phase 3 `tools-panels`).
 * Each builds its chrome in its Register call and adds itself to the
 * registry (editor/editor_ui.h). Editor_UiRegisterToolsPanels calls them in
 * order; integrate-3 adds the other owners' modules beside them.
 *
 * App-free modules (run headless in tools-panels' tests): console, menu bar,
 * tool rail, terrain, palette, rectangle select, square picker, locs, spawns,
 * New square, save guard. App-bound (they ask the App through
 * `ui->app_services`, editor_ui.h): catalog, inspector, and the areas
 * panel's camera moves.
 */

#include "editor/editor_hotkeys.h"

#include <stddef.h>
#include <stdint.h>

struct EditorUi;
struct EditorHost_CatalogSquares;

/** Output console: the registry's log ring as a VLIST. "console" */
void
Editor_Console_Register(struct EditorUi* ui);

/** File / Edit / View across the top. "menubar" */
void
Editor_MenuBar_Register(struct EditorUi* ui);

/** The one-line strip along the bottom: hovered tile, selection, tool,
 *  level, lane and unsaved count, live link and RUN, fps
 *  (edpanel_statusbar.c). "statusbar" */
void
Editor_StatusBar_Register(struct EditorUi* ui);

/** How the last RUN ended, as the Live panel said it in the console and the
 *  status bar when its FACT_RUN_DONE landed: one sentence ("RUN stopped: the
 *  packs build failed: fenwick.rs2:7: unknown variable '%'"), and through
 *  `out_kind` an enum Editor_LiveRunOutcome (editor/live/live_client.h). ""
 *  and EDITOR_LIVE_RUN_NONE before any RUN ended, or in a window with no
 *  Live panel. The status bar keeps it showing. editor/live/live_panel.c */
const char*
Editor_Live_RunOutcome(
    struct EditorUi* ui,
    int* out_kind);

/** The vertical TOOLBAR of tool icons. "toolrail" */
void
Editor_ToolRail_Register(struct EditorUi* ui);

/** How many icon buttons the rail holds (the tools, Save, New square,
 *  Squares): what the default layout wraps into columns. */
int
Editor_ToolRail_ButtonCount(void);

/** Brush radius / falloff / step / strength SLIDERs, flags, level RADIO,
 *  vis cap. "terrain" */
void
Editor_Terrain_Register(struct EditorUi* ui);

/** Underlay and overlay swatches (the open squares' ids or every resident
 *  one, by id, hue or lightness), overlay shape thumbnails and rotation,
 *  the blend strip (the ground across a seam between the last two underlay
 *  picks, as the client blends it) and the colour picker (hue / sat /
 *  light sliders or a hex, the nearest underlays and overlays). "palette" */
void
Editor_Palette_Register(struct EditorUi* ui);

/** The well-local centre of `id`'s swatch in the palette's underlay (0) or
 *  overlay (1) well, for a test's hover or press. 0 when not listed. */
int
Editor_Palette_SwatchAt(
    struct EditorUi* ui,
    int is_overlay,
    int id,
    int* out_x,
    int* out_y);

/** The ids the picker's colour matched, nearest first: underlays or
 *  overlays. Returns the count (at most `max`). */
int
Editor_Palette_Matches(
    struct EditorUi* ui,
    int is_overlay,
    int* out_ids,
    int max);

/** The underlay the blend strip runs from (the pick before the current
 *  one), 0 when there is none yet. */
int
Editor_Palette_BlendFrom(struct EditorUi* ui);

/** The palette's eyedropper the next ground click answers: 0 none (or no
 *  palette in this window), 1 the underlay, 2 the overlay. The App asks
 *  before the armed tool sees the click. */
int
Editor_Palette_DropperArmed(struct EditorUi* ui);

/** The armed eyedropper's pick at absolute tile x, z on `level`: the
 *  tile's underlay, or its overlay with shape and rotation, into the picks,
 *  arming that paint brush as a well click does. Disarms it either way;
 *  returns 0 (and says so) when the tile's square is not open. The dropper
 *  must be armed. */
int
Editor_Palette_DropperAt(
    struct EditorUi* ui,
    int x,
    int z,
    int level);

/** The swatch wells' grid as last drawn: a cell's size in well px and the
 *  cells a row (the wells are as wide as the panel). For the tests, which
 *  turn Editor_Palette_SwatchAt's point back into a cell. */
void
Editor_Palette_SwatchGrid(
    struct EditorUi* ui,
    int* out_cell,
    int* out_cols);

/** Room for Editor_Palette_Describe's text: an id and a floor's name. */
#define EDITOR_PALETTE_DESCRIBE_MAX 48

/** Floor `id` (a file id) of a kind as a person reads it: "48 grass",
 *  "6 water", "none" for 0, the bare id for a record the window has not
 *  loaded. `out_size` at least EDITOR_PALETTE_DESCRIBE_MAX. Works in a
 *  window without the Palette. */
void
Editor_Palette_Describe(
    struct EditorUi* ui,
    int is_overlay,
    int id,
    char* out,
    size_t out_size);

/**
 * The overlay a path of `style` (enum Editor_PathStyle) lays when the user
 * has picked none: dirt the dirt track, pavement the stone floor, river the
 * water (editor_floornames.h's common set). Returns
 *   0   an overlay the user picked stands; nothing changed;
 *  >0   that id is now the picked overlay, `out_name` (at least 40 bytes)
 *       what it is called -- also when this function's own earlier pick was
 *       for another style;
 *  -1   none is picked and this window has no such floor (its record is
 *       still loading and has been asked for, or the cache has another
 *       under that id): the caller refuses.
 */
int
Editor_Palette_PathOverlay(
    struct EditorUi* ui,
    int style,
    char* out_name,
    size_t out_size);

/** The common floor a path of `style` lays (what Editor_Palette_PathOverlay
 *  picks), picking nothing: its id and name, or -1 while this window has
 *  no such floor (it has been asked for). */
int
Editor_Palette_PathFloor(
    struct EditorUi* ui,
    int style,
    char* out_name,
    size_t out_size);

/** The Path section's "Use <floor>": pick the style's floor in place of the
 *  Palette's overlay, as the path painter's own pick (a later change of
 *  style changes it too). Its id, or -1 as Editor_Palette_PathFloor. */
int
Editor_Palette_PathUseFloor(
    struct EditorUi* ui,
    int style,
    char* out_name,
    size_t out_size);

/** The rectangle select's copy / paste / fill / clear. "rect" */
void
Editor_RectSelect_Register(struct EditorUi* ui);

/** Module "building": the Building tool's panel (walls, floor, roof, storeys;
 *  the Shell / Wall line / Door / Window modes). It opens when
 *  EDITOR_TOOL_BUILDING is armed. edpanel_ops_building.h has its actions. */
void
Editor_Building_Register(struct EditorUi* ui);

/** One of the building.* actions (a mode, Build on rectangle). Returns 1
 *  when `action` was one. */
int
Editor_Building_RunAction(
    struct EditorUi* ui,
    enum Editor_HotkeyAction action);

/** The Rectangle panel's Save as stamp: what stands in the latched rectangle
 *  under the name in its Stamp name field (stamp.save_rect). Returns 1 when
 *  a stamp was saved. */
int
Editor_RectSelect_SaveStamp(struct EditorUi* ui);

/** One of the stamp.* actions (Save as stamp from the rectangle; Rename and
 *  Delete on the Stamps panel's picked row). Returns 1 when `action` was
 *  one. */
int
Editor_Stamps_RunAction(
    struct EditorUi* ui,
    enum Editor_HotkeyAction action);

/** The square picker (design #squares). "squares" */
void
Editor_SquarePicker_Register(struct EditorUi* ui);

/** NPC / obj spawns of the selected square: place, delete, suppress,
 *  restore. "spawns" */
void
Editor_Spawns_Register(struct EditorUi* ui);

struct Editor_SpawnRow;

/** The spawns panel's multi-selection size; 0 while the panel is closed
 *  (so the D key duplicates locs, or nothing, when it is closed). A Spawns
 *  tab behind another of its group's strip is open, and counts. */
int
Editor_Spawns_SelectionCount(struct EditorUi* ui);

/** Delete / suppress the spawn row selected in the list (the panel's
 *  Delete button; Edit > Delete selection with no loc selected). Returns 1
 *  when a command was applied. */
int
Editor_Spawns_DeleteSelected(struct EditorUi* ui);

/** Duplicate (Ctrl+D): the selected spawns copied one tile east, or to the
 *  latched tile, as one undo step; the copies become the selection.
 *  Returns the commands the authority accepted. */
int
Editor_Spawns_Duplicate(struct EditorUi* ui);

struct MapEditorSpawnPreviewRow;

/**
 * The spawns the world should show (edpanel_spawns.c, "View"), through the View
 * tab's filters; empty while Show spawns is off. The serial moves only when
 * the list does. May open one square's files per call. The array is the
 * panel's, good until the next call; NULL only with no Spawns panel here.
 */
const struct MapEditorSpawnPreviewRow*
Editor_Spawns_PreviewRows(
    struct EditorUi* ui,
    int* out_count,
    uint32_t* out_serial);

/** The npc / obj id a row names, or MAP_EDITOR_SPAWN_PREVIEW_ID_MISSING. Asks
 *  the server's catalog for a name it has not seen. */
int
Editor_Spawns_PreviewResolve(
    struct EditorUi* ui,
    const struct Editor_SpawnRow* row);

/** What the world made of the rows, for the View tab's line. */
void
Editor_Spawns_PreviewCounts(
    struct EditorUi* ui,
    int landed,
    int waiting,
    int missing);

/** 1 while the tile markers are drawn (Show spawns and Tile markers). */
int
Editor_Spawns_PreviewMarkers(struct EditorUi* ui);

/** 1 while the active player stands in the preview. */
int
Editor_Spawns_PreviewPlayer(struct EditorUi* ui);

/** Show spawns in the world, flipped; returns the new state. */
int
Editor_Spawns_TogglePreview(struct EditorUi* ui);

/** Copy up to `max` selected rows into `out`; returns the selection's size. */
int
Editor_Spawns_Selection(
    struct EditorUi* ui,
    struct Editor_SpawnRow* out,
    int max);

/** The New square / Copy to / Save as new modal. "new_square" */
void
Editor_NewSquare_Register(struct EditorUi* ui);

/** The instance helper (design section 13, edpanel_instance.c): source
 *  squares, what to copy, a free destination, storage, name, map area,
 *  entry trigger; Create as one undo step. A modal. "instance" */
void
Editor_Instance_Register(struct EditorUi* ui);

/** Open it (File > New instance..., action file.new_instance; the picker's
 *  Instance...): its source the picker's selection when it has one, else
 *  the open set; the loc selected in the World, if any, as the trigger. */
void
Editor_Instance_Open(struct EditorUi* ui);

/** Find free...: the lowest free box of the source's size in instance
 *  space, typed into Destination and marked in the picker. 1 when found;
 *  a refusal says why in the status bar. */
int
Editor_Instance_FindFree(struct EditorUi* ui);

/** Create, as the button does. 1 when the instance was made (one undo
 *  step); 0 refused, the reason in the dialog and the status bar. */
int
Editor_Instance_Create(struct EditorUi* ui);

/** The dialog's widgets, for a headless driver. */
enum Editor_InstanceWidget
{
    EDITOR_INSTANCE_W_PANEL = 0,
    EDITOR_INSTANCE_W_SOURCE,
    EDITOR_INSTANCE_W_SOURCE_ROW,
    EDITOR_INSTANCE_W_TERRAIN,
    EDITOR_INSTANCE_W_LOCS,
    EDITOR_INSTANCE_W_SPAWNS,
    EDITOR_INSTANCE_W_AREAS,
    EDITOR_INSTANCE_W_LEVELS,
    EDITOR_INSTANCE_W_DEST,
    EDITOR_INSTANCE_W_FIND,
    EDITOR_INSTANCE_W_FREE,
    EDITOR_INSTANCE_W_STORAGE,
    EDITOR_INSTANCE_W_WORLD,
    EDITOR_INSTANCE_W_NAME,
    EDITOR_INSTANCE_W_MAP_ADD,
    EDITOR_INSTANCE_W_MAP_NONE,
    EDITOR_INSTANCE_W_ENTRY_TELEPORT,
    EDITOR_INSTANCE_W_ENTRY_RUNTIME,
    EDITOR_INSTANCE_W_ENTRY_NONE,
    EDITOR_INSTANCE_W_LOC,
    EDITOR_INSTANCE_W_COORD,
    EDITOR_INSTANCE_W_CHECK,
    EDITOR_INSTANCE_W_CREATE,
    EDITOR_INSTANCE_W_CANCEL,
    EDITOR_INSTANCE_W_EXIT,
    EDITOR_INSTANCE_W_EXIT_COORD,
    EDITOR_INSTANCE_W_NPC,
    EDITOR_INSTANCE_W_NPC_COORD,
    EDITOR_INSTANCE_W_WHERE_TEMPLATE,
    EDITOR_INSTANCE_W_WHERE_STAMP,
    EDITOR_INSTANCE_W_NOTE,
};

int
Editor_Instance_Widget(
    struct EditorUi* ui,
    enum Editor_InstanceWidget which);

/** The unsaved-edit guard: Save / Discard / Cancel. "save_guard" */
void
Editor_SaveGuard_Register(struct EditorUi* ui);

/** The asset catalog over the server's index (kind, find, paged results,
 *  the record, Copy to new; the multiloc rungs when an App is bound -- the
 *  panel runs without one). Registers the Record and Preview panels with
 *  it. "catalog" */
void
Editor_Catalog_Register(struct EditorUi* ui);

/** The model view of the Catalog's pick, a dock panel of its own
 *  (edpanel_preview.c). Registered by Editor_Catalog_Register. "preview" */
void
Editor_Preview_Register(struct EditorUi* ui);

/**
 * What the Preview shows: the Catalog's pick (`*out_kind` a
 * CacheProvider_CatalogKind, `*out_id` the pick, or for a multiloc the rung the
 * Catalog chose), else -- while nothing is picked -- the primary selected loc.
 * 0 with -1 / -1 when there is nothing to show.
 */
int
Editor_Preview_Subject(
    struct EditorUi* ui,
    int* out_kind,
    int* out_id);

/** The Preview panel's model-view widget; -1 when the panel is absent or
 *  closed (nothing to render into). */
int
Editor_Preview_ModelView(struct EditorUi* ui);

/** How many times the Preview opened itself beside the Catalog (tests). */
int
Editor_Preview_AutoOpens(struct EditorUi* ui);

/**
 * The Gallery (edpanel_gallery.c, workbench 7.2): the Catalog's search as a
 * grid of pictures -- the same query (its Find box and type chips edit the
 * Catalog's), tiles of the game's obj icons and the record renderer's loc
 * and npc thumbs, a click the shared pick, a double-click the pick's
 * action. Registered by Editor_Catalog_Register. "gallery" */
void
Editor_Gallery_Register(struct EditorUi* ui);

/** 1 while the Gallery's panel shows (the Catalog drives the shared query
 *  for it then, whether or not its own panel shows). */
int
Editor_Gallery_Visible(struct EditorUi* ui);

/** The Gallery's tile size in px (the device pref), what the tests read. */
int
Editor_Gallery_TilePx(struct EditorUi* ui);

/* The Catalog's query, shared with the Gallery (edpanel_catalog.c). */

/** The kind the Catalog asks for (the Type strip's lit chip). */
uint32_t
Editor_Catalog_Kind(struct EditorUi* ui);

/** Choose the kind as the Type strip does: asks again, leaves a local list. */
void
Editor_Catalog_SetKind(
    struct EditorUi* ui,
    uint32_t kind);

/** The Find box's text ("" with no Catalog). */
const char*
Editor_Catalog_FindText(struct EditorUi* ui);

void
Editor_Catalog_SetFindText(
    struct EditorUi* ui,
    const char* text);

/** The rows a second view shows: wants their page and prefetches the next
 *  (Editor_CatalogModelWantWindow on the shared model). */
void
Editor_Catalog_WantWindow(
    struct EditorUi* ui,
    int first,
    int rows);

/** Pick row `row` (absolute) of the shared list as a click on it does:
 *  1 when it became the pick. */
int
Editor_Catalog_PickRow(
    struct EditorUi* ui,
    int row);

/** Tile and loc readout: authored vs generated, the loc record. App-bound.
 *  "inspector" */
void
Editor_Inspector_Register(struct EditorUi* ui);

/** The loc multi-selection: nudge, rotate, reshape, duplicate, delete, and
 *  the Place tool's shape and rotation. "locs" */
void
Editor_Locs_Register(struct EditorUi* ui);

/* ---- entry points other modules (and the app) reach ------------------------ */

/** Modes of the New square modal (design #squares). */
enum Editor_NewSquareMode
{
    /** A scratch square (EDITOR_DOC_SCRATCH_STORAGE) and its template: it
     *  opens as the working set at once, and Save places it on the Square
     *  map (Editor_SquarePicker_Place). */
    EDITOR_NEW_SQUARE_NEW = 0,
    /** Copy `source` to a cell picked on the Square map (forwards to
     *  Editor_SquarePicker_Place). */
    EDITOR_NEW_SQUARE_COPY_TO,
    /** `source` again at its own coordinates, in another storage. */
    EDITOR_NEW_SQUARE_SAVE_AS,
};

/**
 * Open the New square modal. `source_key` ("m50_50", may carry its storage)
 * is the square a COPY template or the two copy modes copy, NULL for none.
 */
void
Editor_NewSquare_Open(
    struct EditorUi* ui,
    enum Editor_NewSquareMode mode,
    const char* source_key);

/** The first scratch square this window's mirror holds with anything in it
 *  ("scratch/m90_240"): one a Save has still to place. 0 when none. */
int
Editor_NewSquare_UnplacedScratch(
    struct EditorUi* ui,
    char out[EDITOR_DOC_KEY_MAX]);

/**
 * The Square map's Place (docs/MAPED_STATUS.md "Scratch squares"): open the
 * map with `source_key` ("scratch/m90_240", or any square for Copy to) on
 * the pointer -- the hovered cell is outlined green where it may go, in the
 * accent where it may not, the line over the well says why -- with a Stored
 * in choice under the well; a click places it. Asked while the atlas is
 * still coming (the catalog index building), it starts when the atlas lands. `scratch` 1: a scratch square's Place
 * (Save's), which then saves, clears the scratch slot and opens the placed
 * square as the working set; 0: Copy to, which adds the copy to the open set.
 */
void
Editor_SquarePicker_Place(
    struct EditorUi* ui,
    const char* source_key,
    int scratch);

/**
 * File > Open squares: open the Square map in its sweep mode, where a drag
 * picks up to 3x3 squares and Open opens them together as the working set,
 * in place of what is open (through the save guard).
 */
void
Editor_SquarePicker_OpenSquares(struct EditorUi* ui);

/**
 * File > Close square (file.close_square), the Squares pane's Close square:
 * drop one square from what this window shows, through the save guard --
 * the square focused in Squares when the window shows it, else the one the
 * World's camera looks at. Refused in a sentence when it is the only square
 * shown (a window always shows one) or a scratch square (placed, not closed).
 */
void
Editor_SquarePicker_CloseSquare(struct EditorUi* ui);

/** The picker's current selection as a square key with storage (what the
 *  New dialog's "copy of selection" copies). 0 when nothing is selected. */
int
Editor_SquarePicker_SelectionKey(
    struct EditorUi* ui,
    char* out,
    int out_size);

/** The empty cell the picker last chose (a click on no square, or a search
 *  that named one): where New would create. 0 when there is none. */
int
Editor_SquarePicker_EmptyCell(
    struct EditorUi* ui,
    int* out_map_x,
    int* out_map_z);

/** What the Preview shows of the catalog's pick: the pick, or the chosen
 *  multiloc rung (-1 nothing). -1 without a catalog. */
int
Editor_Catalog_PreviewId(struct EditorUi* ui);

/** The multiloc rung the Catalog's variant dropdown (the Shell editor's
 *  readout) chose for a loc pick: its loc id, -2 for a value with nothing at
 *  it, -1 when none is chosen (or no catalog). */
int
Editor_Catalog_PreviewRung(struct EditorUi* ui);

/**
 * Pick from world (Shift+I, tool.pick_loc; design section 6): the hovered
 * placement's loc becomes the pick AT ITS EXACT POSE (`shape`, `rotation`
 * become Place's), Place is armed, Find is set to its record name (its id
 * without a catalog) with the chips off, and its row is selected and
 * scrolled into view once the page holding it lands. 0 (said in the status
 * bar) without a catalog.
 */
int
Editor_Catalog_PickFromWorld(
    struct EditorUi* ui,
    int loc_id,
    int shape,
    int rotation);

/** The pick is in editor/favourites.txt (editor_favourites.h). */
int
Editor_Catalog_IsFavourite(struct EditorUi* ui);

/** editor/favourites.txt as it is now: a number that moves whenever the file's
 *  text does (what a view of the stars redraws by) and how many it holds. */
uint32_t
Editor_Catalog_FavouritesSerial(
    struct EditorUi* ui,
    int* out_count);

/** The record `name` of `kind` (0 loc, 1 npc, 2 obj) is a favourite, as the
 *  file read at the last Editor_Catalog_FavouritesSerial. */
int
Editor_Catalog_RecordIsFavourite(
    struct EditorUi* ui,
    uint32_t kind,
    const char* name);

/** The list both the Catalog and the Gallery show is the favourites. */
int
Editor_Catalog_ShowingFavourites(struct EditorUi* ui);

/** The Catalog's "favourites" chip: the shared list becomes the favourites,
 *  or the index again when it is them already. */
void
Editor_Catalog_ShowFavourites(struct EditorUi* ui);

/** The favourite star: the pick into editor/favourites.txt (a loc with
 *  Place's pose), or out of it when it is there; one TEXT_SPLICE through the
 *  authority, one undo step. 1 a favourite now, 0 not, -1 refused (said). */
int
Editor_Catalog_ToggleFavourite(struct EditorUi* ui);

/** Find in world: every placement of the loc pick in the open squares
 *  selected (the first EDITOR_LOC_SELECTION_MAX), the camera over the first.
 *  Returns how many there are; 0 is said. */
int
Editor_Catalog_FindInWorld(struct EditorUi* ui);

/** The pick's record in the Record panel. 0 when refused (said). */
int
Editor_Catalog_EditPick(struct EditorUi* ui);

/** Copy the pick to the Catalog's New name (Editor_Catalog_CopyRecord). */
int
Editor_Catalog_CopyPick(struct EditorUi* ui);

/** Copy the pick to `new_name`, the text of the caller's OWN "New name"
 *  field (the Preview's sits over its Copy to new chip: the Catalog's field
 *  is rows away from it, usually scrolled out of sight). 1 when the copy was
 *  made; 0 with the reason in the status bar. */
int
Editor_Catalog_CopyPickAs(
    struct EditorUi* ui,
    const char* new_name);

/** The loc pick's placeable shapes: its resident config's, else the
 *  catalog's summary fields'. 0 for no loc pick. */
uint32_t
Editor_Catalog_PickShapes(struct EditorUi* ui);

struct Editor_CatalogRecents;

/** The session's recent picks (the tests read them), NULL without a
 *  catalog. */
const struct Editor_CatalogRecents*
Editor_Catalog_Recents(struct EditorUi* ui);

/**
 * Make record `name` of `kind` (TORIRSMAPED_CATALOG_LOC..OBJ) the pick, as a
 * click on its row does (published to the Client; a loc arms Place), and show
 * it in the Catalog: kind set, Find = the name, the row selected with its
 * record once the page lands. 0 when there is no catalog or no such record
 * (the console says which). TORIRS_EDITOR_PREVIEW drives it.
 */
int
Editor_Catalog_PickRecord(
    struct EditorUi* ui,
    uint32_t kind,
    const char* name);

/** The text of the Preview panel's New name field ("" when empty; NULL in a
 *  window with no Preview), and the field emptied: the Catalog's "copy the
 *  pick" reads the name from whichever of the two fields has one. */
const char*
Editor_Preview_NewName(struct EditorUi* ui);

void
Editor_Preview_NewNameClear(struct EditorUi* ui);

/**
 * A Record panel that is open on record `from` of `kind` opens `to` instead
 * (Editor_Record_Open): what a copy does, so the next field typed lands in
 * the record just made and not in the one it was copied from. 1 when it
 * turned; 0 when the panel shows another record, none, or does not exist.
 */
int
Editor_Record_Retarget(
    struct EditorUi* ui,
    uint32_t kind,
    const char* from,
    const char* to);

/**
 * The record name (the pack symbol a spawn row and a script write) of the
 * loc / npc / obj `id` of `kind` (TORIRSMAPED_CATALOG_LOC..OBJ): the server
 * catalog's, else the one this window defined itself when the record was
 * made here (Copy to new; editor/editor_lanerecs.h). 1 with `name` filled;
 * 0 when nobody knows the id.
 */
int
Editor_Catalog_RecordName(
    struct EditorUi* ui,
    uint32_t kind,
    int id,
    char* name,
    size_t name_size);

/**
 * Copy the loc / npc / obj definition `name` (`kind` a
 * TORIRSMAPED_CATALOG_LOC..OBJ) to `new_name` with a fresh id: SAVE_AS on
 * the authority, one undo step (Editor_CopyRecord). On success the copy is
 * the pick and is open in this mirror; the console says what happened.
 * Returns 1 when the copy was made. The catalog's and the shell editor's
 * "Copy to new..." both end here.
 */
int
Editor_Catalog_CopyRecord(
    struct EditorUi* ui,
    uint32_t kind,
    const char* name,
    const char* new_name);

struct Editor_CatalogModel;

/** The catalog panel's model (edpanel_catalog_model.h), NULL without the
 *  panel: what the tests read. */
const struct Editor_CatalogModel*
Editor_Catalog_Model(struct EditorUi* ui);

/** Ask the picker to refetch the atlas (after a DOC_CREATE that this window
 *  made, before the broadcast lands). */
void
Editor_SquarePicker_Refresh(struct EditorUi* ui);

/* ---- editing feedback: brush footprint, spawn placement, history ---------- */

struct Editor_Brush;

/** One tile a brush application touches: its offset from the centre and the
 *  weight the stroke gives it (Editor_BrushWeight, the same call). */
struct Editor_BrushTile
{
    int dx;
    int dz;
    double weight;
};

/** The tiles the next application of `brush` touches, centre first: what
 *  the footprint preview draws and exactly the set Editor_BrushCommands
 *  visits. Returns the count (at most `max`). edpanel_terrain.c */
int
Editor_Terrain_BrushFootprint(
    const struct Editor_Brush* brush,
    struct Editor_BrushTile* out,
    int max);

/** Whether `tool`'s effect fades with the brush weight (raise, lower,
 *  smooth); the others treat every footprint tile alike. */
int
Editor_Terrain_ToolUsesFalloff(int tool);

/** Place the catalog's npc / obj pick (tools.pick_kind 1 / 2) as a spawn row
 *  at absolute (world_x, world_z, level): the click the spawn ghost
 *  previews. The pick is resolved to its pack symbol through the server's
 *  catalog. Returns 1 when the authority took the row. edpanel_locs.c */
int
Editor_Locs_PlaceSpawn(
    struct EditorUi* ui,
    int world_x,
    int world_z,
    int level);

/** "Swap to catalog pick" as the Locs panel's button does it: edp_locs_swap
 *  with every way it can change nothing said in the status bar (a pick this
 *  editor has not loaded, a pick the selection already is, nothing left to
 *  swap) and the count when it did. Returns the edits the authority took.
 *  edpanel_locs.c */
int
Editor_Locs_Swap(struct EditorUi* ui);

/** The session's undo groups, newest first, click to undo / redo to one;
 *  filter by document key. "history" */
void
Editor_History_Register(struct EditorUi* ui);

/** Undo / redo until `target_groups` of the history's groups are applied
 *  (0 = everything this window saw undone). Returns the steps taken. */
int
Editor_History_Jump(
    struct EditorUi* ui,
    int target_groups);

/** The History panel's row `row` (0 newest): what a click asks for (applied
 *  groups) and its text; -1 / NULL past the end. For tests. */
int
Editor_History_RowTarget(
    struct EditorUi* ui,
    int row);

const char*
Editor_History_RowText(
    struct EditorUi* ui,
    int row);

/** How many times the History panel rebuilt its rows (tests). */
int
Editor_History_Rebuilds(struct EditorUi* ui);

/* The Spawns panel's edit form, move and wander preview (edpanel_spawns.c). */

struct MapEditorWanderRect;

/** A "Move: click a tile" is armed with a selection to move. */
int
Editor_Spawns_MoveArmed(struct EditorUi* ui);

/** The armed move lands: the selection re-tiled so its first row stands on
 *  (world_x, world_z, level), the rest at their offsets, as one undo step
 *  ("move spawn"). Disarms. Returns the commands the authority took. */
int
Editor_Spawns_MoveTo(
    struct EditorUi* ui,
    int world_x,
    int world_z,
    int level);

/** Fill the edit form and Apply it, as the widgets would (tests, scripts). */
int
Editor_Spawns_SetEditForm(
    struct EditorUi* ui,
    const char* name,
    int is_obj,
    int x,
    int z,
    int level,
    int count,
    int suppressed);

struct MapEditorSpawnPreviewRow;

/** Every `.spawn` row of the open squares naming npc `name` (or `#<id>`
 *  when `id` >= 0): the edited, generated and quest / skill files, a
 *  generated row the edited file hides flagged `suppressed`. The NPC
 *  editor's Spawns tab and minimap. At most `max`; returns the count. */
int
Editor_Spawns_RowsOf(
    struct EditorUi* ui,
    const char* name,
    int id,
    struct MapEditorSpawnPreviewRow* out,
    int max);

/** Delete an edited row, or suppress a generated / scripted one, wherever
 *  its square is (the NPC editor's Spawns tab): one undo step. Returns the
 *  commands the authority took. */
int
Editor_Spawns_DeleteRow(
    struct EditorUi* ui,
    const struct MapEditorSpawnPreviewRow* row);

/** Add `row` to its square's edited file ("place spawn", one undo step).
 *  Returns the commands the authority took. */
int
Editor_Spawns_PlaceRow(
    struct EditorUi* ui,
    const struct Editor_SpawnRow* row);

/** "Edit npc...": the NPC editor (BUILDER_PANEL_NPC) opened on the row's
 *  npc and shown; an obj row, or a window without the editor, opens the
 *  Record panel instead. 1 when something opened. */
int
Editor_Spawns_EditNpc(
    struct EditorUi* ui,
    const struct Editor_SpawnRow* row);

/** Replace the selection (rows as the list shows them). */
int
Editor_Spawns_Select(
    struct EditorUi* ui,
    const struct Editor_SpawnRow* rows,
    int count);

/** Drop the selection (and an armed move): Escape's Deselect / cancel, with
 *  the locs and the latched tile. The rows dropped; 0 without the panel. */
int
Editor_Spawns_ClearSelection(struct EditorUi* ui);

/**
 * The wander preview's rectangles this frame, ABSOLUTE world tiles
 * (map_editor_ghost.h): the spawn ghost's (`ghost_npc_id` >= 0, at the
 * hover), every selected npc spawn's, and a pending move's destination.
 * Empty when "Show wander range" is off. The App draws them
 * (app_overlay.c app_overlay_build_editor_ghosts).
 */
int
Editor_Spawns_WanderRects(
    struct EditorUi* ui,
    int hover_valid,
    int hover_x,
    int hover_z,
    int hover_level,
    int ghost_npc_id,
    struct MapEditorWanderRect* out,
    int max);

/* The Record panel (edpanel_catalog.c): one config record across every file
 * that states it -- configs/osrs243/all.<type> and each server overlay -- every field
 * editable with undo. "record" */

void
Editor_Record_Register(struct EditorUi* ui);

/** Open `name` of catalog kind `kind` (loc / npc / obj) in the Record panel
 *  and show it. Returns 1 when its documents opened. */
int
Editor_Record_Open(
    struct EditorUi* ui,
    uint32_t kind,
    const char* name);

struct Editor_NpcMovement;

/** The Record panel's resolved movement statements (editor_npc.h: the
 *  winning wanderrange, maxrange, defaultmode, patrol rows, moverestrict,
 *  facing...) when it holds `type`:`name`, unsaved edits included; 0
 *  otherwise. What the Spawns preview draws for the record being edited. */
int
Editor_Record_NpcMovement(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    struct Editor_NpcMovement* out);

/** Set field (`key`, `sub`) of the open record to `value` ("" removes) in
 *  layer `layer` (-1 where it is stated), as one undo step ("edit record").
 *  Returns the commands the authority took, -1 when it cannot be said. */
int
Editor_Record_SetField(
    struct EditorUi* ui,
    const char* key,
    const char* sub,
    const char* value,
    int layer);

/** Put the Record panel at (x, y), w x h, and show it (a photograph's layout). */
void
Editor_Record_Place(
    struct EditorUi* ui,
    int x,
    int y,
    int w,
    int h);

/** Select field (`key`, `sub`) of the open record in the list, scrolled to
 *  it, its value in the form. Returns the row, -1 when absent. */
int
Editor_Record_SelectField(
    struct EditorUi* ui,
    const char* key,
    const char* sub);

struct Editor_CfgRecord;

/** The open record (tests, the inspector); NULL when none. */
const struct Editor_CfgRecord*
Editor_Record_Current(struct EditorUi* ui);

/* Workbench 6.6 (design section 9): the Record panel's tabs, its typed
 * editor, the search inside the record, "changed only" and Where used. */

/** The Record panel's tabs: Cache block, one Server overlay tab per overlay
 *  file that states the record (named by its file), Triggers, Shell, Where
 *  used. Editor_Record_TabCount / _TabTitle say what this record has. */
enum Editor_RecordTab
{
    EDITOR_RECORD_TAB_CACHE = 0,
    EDITOR_RECORD_TAB_OVERLAY,
    EDITOR_RECORD_TAB_TRIGGERS,
    EDITOR_RECORD_TAB_SHELL,
    EDITOR_RECORD_TAB_USES,
};

/** How many tabs the open record has (0 when none is open). */
int
Editor_Record_TabCount(struct EditorUi* ui);

/** Tab `tab`'s title ("Cache block", "Server overlay lumbridge.npc", ...)
 *  and, through `out_role`, its enum Editor_RecordTab. */
const char*
Editor_Record_TabTitle(
    struct EditorUi* ui,
    int tab,
    int* out_role);

/** Show tab `tab` (the panel's tab strip does the same). Returns 1. */
int
Editor_Record_ShowTab(
    struct EditorUi* ui,
    int tab);

/** The rows the field list shows now, after the tab (a layer tab lists the
 *  fields that layer states, plus the register's for the top one), the
 *  search and "changed only": their indices into Editor_Record_Current's
 *  rows, into `out` (up to `max`). Returns the count. */
int
Editor_Record_VisibleRows(
    struct EditorUi* ui,
    int* out,
    int max);

/** The search inside the record and the "changed only" chip, as typed and
 *  clicked. */
void
Editor_Record_SetFind(
    struct EditorUi* ui,
    const char* text,
    int changed_only);

/** The number of fields changed since the record was opened or last clean
 *  ("dirty, 2 fields"). */
int
Editor_Record_ChangedCount(struct EditorUi* ui);

/** 1 when a changed field is one the client reads (the "needs a client
 *  pack" chip is up). */
int
Editor_Record_NeedsClientPack(struct EditorUi* ui);

/** The typed editor's kind for the selected row (enum Editor_CfgFieldKind),
 *  -1 when no row is selected. */
int
Editor_Record_EditorKind(struct EditorUi* ui);

/** The NAME picker's candidates as last answered (the catalog's records of
 *  the field's kind matching what was typed): count, and row `index`. */
int
Editor_Record_PickCount(struct EditorUi* ui);

const char*
Editor_Record_PickRow(
    struct EditorUi* ui,
    int index);

/** Where used: the rows the catalog's CATALOG_USES answered so far, and
 *  whether the search is still running. */
struct EditorHost_CatalogUse;

int
Editor_Record_UsesCount(
    struct EditorUi* ui,
    int* out_searching);

const struct EditorHost_CatalogUse*
Editor_Record_UsesRow(
    struct EditorUi* ui,
    int index);

/* ---- problems (edpanel_problems.c, workbench 6.6) ---------------------------
 *
 * The Problems panel: every finding that names a place, one list, in the
 * bottom strip's group with Console and History. Builds' diagnostic lines
 * arrive on their own (the Live model's line stream); everything else is
 * pushed through Editor_Problems_Report / _ReportRecord and taken back with
 * _Clear. "problems" */

#define EDITOR_PROBLEMS_MAX 512
/** A source's name, NUL included ("npcbuilder:<npc>", "quest:<id>"). */
#define EDITOR_PROBLEM_SOURCE_MAX 96

enum Editor_ProblemSeverity
{
    EDITOR_PROBLEM_ERROR = 0,
    EDITOR_PROBLEM_WARNING,
    EDITOR_PROBLEM_NOTE,
};

/** What a click on a pushed row runs instead of opening a record or a file
 *  (the NPC builder selects the lint row's node): called with the `user`
 *  and `index` the row was reported with. The reporter keeps `user` valid
 *  until it clears its source. */
typedef void (*Editor_ProblemOpenFn)(
    struct EditorUi* ui,
    void* user,
    int index);

struct Editor_ProblemRow
{
    /** Who said it: a build's name ("check", "packs", "client cache"), or the
     *  pushing panel's ("record", "shop", "quest:<id>",
     *  "npcbuilder:<npc>"). */
    char source[EDITOR_PROBLEM_SOURCE_MAX];
    /** Relative to server/scripts for a script ("" when it names none). */
    char file[256];
    /** 1-based, 0 when it names none. */
    int line;
    int severity;
    char text[256];
    /** A record's finding (click-to-record): "npc", the name, the field
     *  ("param:huntrange2", "category"); "" for any other. */
    char record_type[16];
    char record_name[64];
    char record_field[64];
    /** A pushed row's own click (Editor_Problems_ReportOpen), else NULL. */
    Editor_ProblemOpenFn open;
    void* open_user;
    int open_index;
};

void
Editor_Problems_Register(struct EditorUi* ui);

/** Add a row (a duplicate of a row already listed is one row). A window
 *  without the panel drops it. */
void
Editor_Problems_Report(
    struct EditorUi* ui,
    const char* source,
    const char* file,
    int line,
    int severity,
    const char* text);

/** Add a row about a record's field: a click opens the record there. */
void
Editor_Problems_ReportRecord(
    struct EditorUi* ui,
    const char* source,
    const char* type,
    const char* name,
    const char* field,
    const char* file,
    int line,
    int severity,
    const char* text);

/** Add a row whose click runs `open(ui, user, index)` (the builders' lint:
 *  click-to-node). `file` may be "" when the row names no script. */
void
Editor_Problems_ReportOpen(
    struct EditorUi* ui,
    const char* source,
    const char* file,
    int line,
    int severity,
    const char* text,
    Editor_ProblemOpenFn open,
    void* user,
    int index);

/** Take back every row `source` reported (NULL: every row). Returns how
 *  many went. */
int
Editor_Problems_Clear(
    struct EditorUi* ui,
    const char* source);

int
Editor_Problems_Count(struct EditorUi* ui);

const struct Editor_ProblemRow*
Editor_Problems_Row(
    struct EditorUi* ui,
    int index);

/** Rows of `source` of `severity` (-1: any severity). */
int
Editor_Problems_CountOf(
    struct EditorUi* ui,
    const char* source,
    int severity);

/** What a click on row `index` does: its reporter's own open (ReportOpen),
 *  else open its record at its field, else its
 *  file in the user's editor (the Triggers panel's Open in editor). 1 when
 *  it did; 0 with the reason in the status bar. */
int
Editor_Problems_Activate(
    struct EditorUi* ui,
    int index);

/** One build line read as a row: `<file>:<line>: [error: |warning: |note: ]
 *  <message>` (sscompile's, with or without its "sscompile: " prefix),
 *  `error: ...` / `warning: ...`. 0 for a line that is none of those. */
int
Editor_ProblemsParseLine(
    const char* line,
    struct Editor_ProblemRow* out);

/** A BUILD job a panel sent (Check): what it was, and once
 *  Editor_BuildJobPoll answers 1, how it ended. */
struct Editor_BuildJob
{
    uint32_t what;
    int active;
    int build_serial;
    int log_serial;
    /** enum EditorHost_Status, once ended. */
    uint32_t status;
    /** Lines of its own the poll handed over. */
    int lines;
    int64_t started_ms;
    double seconds;
};

/**
 * Send BUILD `what` (with `arg` for a kind that takes one,
 * ToriRSMapEd_BuildWhatTakesArg) to the editor server: the job runs on the
 * server's pump, its lines arrive as FACT_BUILD_LINE and this window never
 * waits. 1 sent; 0 refused, with the reason (one clause) in `why`: no server,
 * no runner, an older server, no Live panel, a build or RUN in flight.
 */
int
Editor_BuildJobSend(
    struct EditorUi* ui,
    struct Editor_BuildJob* job,
    uint32_t what,
    const char* arg,
    char* why,
    size_t why_size);

/** One clause for how a job ended (its EditorHost_Status). */
const char*
Editor_BuildJobWhy(uint32_t status);

/** Once a frame: hands each new line of the job to `line` (may be NULL),
 *  oldest first, and answers 1 on the frame it ended (`job->status`,
 *  `job->seconds` set), else 0. */
int
Editor_BuildJobPoll(
    struct EditorUi* ui,
    struct Editor_BuildJob* job,
    void (*line)(void* user, const char* text),
    void* user);

/* ---- named areas and square collections (edpanel_areas.c) -----------------
 *
 * The Areas panel over the AREAS document (editor/editor_areas.h) every
 * window mirrors: named areas of the world (rectangles on a level) and named
 * collections of squares. "areas" */

struct Editor_AreasFile;

void
Editor_Areas_Register(struct EditorUi* ui);

/** The parse of this mirror's AREAS document, current with its text (parsed
 *  again only when the text's revision moves); NULL without the document or
 *  when it does not parse. `out_serial` (may be NULL) bumps on every
 *  re-parse: what a reader that derives from it (the picker's collection
 *  dropdown) rebuilds on. */
const struct Editor_AreasFile*
Editor_Areas_File(
    struct EditorUi* ui,
    uint32_t* out_serial);

/** New from rect: the Rect tool's rectangle becomes an area named `name`
 *  ("" or NULL: "Area <n>") on the rectangle's level, one undo step ("Mark
 *  area <name>"), and the selection. 0 (and the panel says so) when the
 *  Rect tool has no rectangle, the name is taken or not a name. */
int
Editor_Areas_NewFromRect(
    struct EditorUi* ui,
    const char* name);

/** The selected area: add the Rect tool's rectangle to it, rename it, set
 *  its level (-1 all), move the camera to its centre (opening its square
 *  when it is not loaded). Each edit is one undo step. */
int
Editor_Areas_AddRect(struct EditorUi* ui);

int
Editor_Areas_Rename(
    struct EditorUi* ui,
    const char* new_name);

int
Editor_Areas_SetLevel(
    struct EditorUi* ui,
    int level);

int
Editor_Areas_GoTo(struct EditorUi* ui);

/** The free camera to absolute tile (x, z) on `level`, the way Go to moves
 *  it (keeps yaw and pitch, eye 2600 units out). 0 when the tile is not in
 *  the loaded scene or the window has no world (no
 *  `ui->app_services.camera_to_tile`). */
int
Editor_Areas_CameraTo(
    struct EditorUi* ui,
    int tile_x,
    int tile_z,
    int level);

/** Select an area / a collection by name (0 when there is none). */
int
Editor_Areas_Select(
    struct EditorUi* ui,
    const char* name);

const char*
Editor_Areas_Selected(struct EditorUi* ui);

int
Editor_Areas_SelectCollection(
    struct EditorUi* ui,
    const char* name);

const char*
Editor_Areas_SelectedCollection(struct EditorUi* ui);

/** A new collection of the squares open in this mirror / selected in the
 *  picker (shift-click), named `name` (NULL: the Name field, else
 *  "Collection <n>"). One undo step; it becomes the selection. */
int
Editor_Areas_CollectionFromOpen(
    struct EditorUi* ui,
    const char* name);

int
Editor_Areas_CollectionFromPicker(
    struct EditorUi* ui,
    const char* name);

/** Add (`add` 1) or remove the current square -- the picker's focus, else
 *  the latched tile's square -- to / from the selected collection. */
int
Editor_Areas_CollectionAddCurrent(
    struct EditorUi* ui,
    int add);

/** Open every square of the selected collection: as documents now, into the
 *  world one load at a time. Past 16 squares it asks first (returns -1 and
 *  shows the confirm) unless `confirmed`. Returns the documents opened. */
int
Editor_Areas_OpenAll(
    struct EditorUi* ui,
    int confirmed);

/** Show the Areas panel. */
void
Editor_Areas_Show(struct EditorUi* ui);

/** One rectangle the world overlay draws: ABSOLUTE tiles, inclusive. */
struct Editor_AreaOverlay
{
    int x0;
    int z0;
    int x1;
    int z1;
    /** 0..3, -1 every level. */
    int level;
    uint32_t rgb;
    /** The selected area: drawn brighter. */
    int selected;
    /** The area's first rectangle: carries the label at its top-left. */
    int first;
    char label[64];
};

/** What the world overlay draws this frame: every area's rectangles (only
 *  the selected area's under Hide others), none while Show outlines is off.
 *  Returns the count (at most `max`). app_overlay.c draws them. */
int
Editor_Areas_Overlay(
    struct EditorUi* ui,
    struct Editor_AreaOverlay* out,
    int max);

/** The picker shows only the squares of collection `name` ("" or NULL:
 *  every square, the Area dropdown's page). Returns 1 when the filter is
 *  on. edpanel_squares.c */
int
Editor_SquarePicker_SetCollection(
    struct EditorUi* ui,
    const char* name);

/** The collection the picker is filtered to ("" when none). */
const char*
Editor_SquarePicker_Collection(struct EditorUi* ui);

/* ---- the picker's navigation and panes (workbench 6.4, edpanel_squares.c) ---- */

/** The focused square's outline: white (design section 5, "Navigation"). */
#define EDITOR_SQUARES_FOCUS_RGB 0xffffffu

/**
 * Run a Picker action (EDITOR_HK_PICKER_*: the focus N / S / W / E, open,
 * add, back, clear Find) as the well's key does. The Squares well resolves
 * its own keys against the K rows (Editor_HotkeysMatch); Editor_HotkeyRun
 * ends here for a dispatcher that fires one. Returns 1 when the window has a
 * picker (a refusal says why in the status bar), 0 when it has none.
 */
int
Editor_SquarePicker_Key(
    struct EditorUi* ui,
    int action);

/** Hand the picker an atlas, as CATALOG_SQUARES would (a headless window, a
 *  test's synthetic one). */
void
Editor_SquarePicker_TakeAtlas(
    struct EditorUi* ui,
    const struct EditorHost_CatalogSquares* atlas);

/** Run Find on `text` as Enter in the Find box does. Returns 1 when it
 *  matched. */
int
Editor_SquarePicker_Find(
    struct EditorUi* ui,
    const char* text);

/** World-map area `index` of the picker's pages (0 ..): its internal name
 *  (what Find takes), its display name and how many squares its page holds.
 *  0 past the last area. The command palette's Squares group lists them by
 *  name. A window whose picker has never fetched its atlas (the panel never
 *  shown) asks CATALOG_SQUARES once, here. */
int
Editor_SquarePicker_Area(
    struct EditorUi* ui,
    int index,
    const char** out_name,
    const char** out_display,
    int* out_squares);

/** Rows of the detail pane (the heading first, then Square, Area, Tiles,
 *  Contents, State, Collections). */
#define EDITOR_SQUARES_PANE_ROWS 7

/**
 * Detail pane row `row` as shown: its chrome widget, its full text (what the
 * tooltip says when it was cut), and the track the shown text was measured
 * against (device px, the font the row draws in). 0 past the last row.
 */
int
Editor_SquarePicker_PaneRow(
    struct EditorUi* ui,
    int row,
    int* out_widget,
    const char** out_full,
    int* out_track);

/** The open-set strip: its GRAPH, how many chips it holds, how many show
 *  (the rest are its "+N"). 0 without a picker. */
int
Editor_SquarePicker_Strip(
    struct EditorUi* ui,
    int* out_graph,
    int* out_count,
    int* out_shown);

/** The Recent list, newest first: `count` keys. */
int
Editor_SquarePicker_Recent(
    struct EditorUi* ui,
    const char** out_keys,
    int max);

/* ---- what the instance helper reads and marks (workbench 6.5) ---------------- */

enum Editor_SquarePickerSources
{
    /** The shift-clicked squares, else the focused one. */
    EDITOR_SQUARE_PICKER_SELECTION = 0,
    /** The open-set strip, in its order. */
    EDITOR_SQUARE_PICKER_OPEN_SET,
};

/** Up to `max` full square keys of `which` into `out`; returns how many. 0
 *  without a picker or an atlas. */
int
Editor_SquarePicker_Sources(
    struct EditorUi* ui,
    enum Editor_SquarePickerSources which,
    char (*out)[EDITOR_DOC_KEY_MAX],
    int max);

/** Mark squares [x, x + w) x [z, z + h) in the picker (outlined at every
 *  zoom) and centre the view on them; w 0 clears the mark. */
void
Editor_SquarePicker_Mark(
    struct EditorUi* ui,
    int map_x,
    int map_z,
    int w,
    int h);

/* ---- the Triggers panel (edpanel_triggers.c) --------------------------------- */

struct Builder_SscResult;

/** The script hooks of a loc / npc / obj (or of one file): the catalog's
 *  TRIGGER rows, Add trigger, Open in editor, Refresh, Check, Run. Scripts
 *  are edited in the user's own editor, not here. Hidden until asked for
 *  (View > Triggers, Ctrl+E, the Record panel's Triggers...). "triggers" */
void
Editor_Triggers_Register(struct EditorUi* ui);

/* ---- links: jump to definition (the Triggers panel; torirs_maped_links.h) ----
 *
 * From the selection (or a named entity, or a tile) to its handler, config
 * entry or spawn row in the user's editor, What is here at a tile, Add
 * trigger where the world's rules put it, and Make this world's copy of an
 * official script. The hotkeys (Ctrl+Alt+E, Ctrl+Shift+E, Alt+D, Alt+S,
 * Ctrl+Alt+T, Ctrl+Shift+Q), the panel's buttons and the agent API's link
 * verbs all come through Editor_Links_Start.
 *
 * The lookups read the content tree, so the EDITOR SERVER runs them
 * (REQ_LINKS, torirs_maped_links.h "over the wire"): Start sends the
 * question and returns; the Triggers panel's tick takes the answer when it
 * comes (its Links list says "asking the server..." meanwhile) and does the
 * rest -- the opening, the writing. A request made from the selection is
 * dropped when the selection changed before its answer came.
 */
#include "torirsmaped/torirs_maped_links.h"

enum Editor_LinksAction
{
    /** The handler rows, nothing opened (the agent's `links`). */
    EDITOR_LINKS_LIST = 0,
    EDITOR_LINKS_OPEN_TRIGGER,
    EDITOR_LINKS_ADD_TRIGGER,
    EDITOR_LINKS_OPEN_CONFIG,
    EDITOR_LINKS_OPEN_SPAWN,
    EDITOR_LINKS_WHAT_IS_HERE,
    EDITOR_LINKS_OPEN_QUEST,
    EDITOR_LINKS_MAKE_COPY,
};

struct Editor_LinksRequest
{
    enum Editor_LinksAction action;
    /** "npc", "loc", "obj", "com"; the record name; its category ("" none). */
    char type[8];
    char name[TORIRSMAPED_LINKS_NAME_MAX];
    char category[TORIRSMAPED_LINKS_NAME_MAX];
    /** A tile (What is here; the spawn row on it first). */
    int x;
    int z;
    int level;
    int has_tile;
    /** Add trigger's trigger ("" the type's first op), feature and quest;
     *  Make copy's official file ("" the effective official handler's). */
    const char* trigger;
    const char* feature;
    const char* quest;
    const char* file;
    /** Report what would happen and the command line; start and write
     *  nothing. */
    int dry_run;
    /** Make copy: also restate the arrow in the world that lists this
     *  world's folder. */
    int restate;
    /** Open this row of several (-1: one opens, several are a picker). */
    int row;
};

struct Editor_LinksResult
{
    int ok;
    char status[768];
    char world[64];
    /** The rows found: the panel's, valid until the next run. */
    int count;
    const struct ToriRSMapEdLink* rows;
    /** The command line that was (or with dry_run would be) started. */
    char command[2048];
    char target[TORIRSMAPED_LINKS_PATH_MAX];
    int target_line;
    int rule;
    struct ToriRSMapEdAddPlan plan;
    struct ToriRSMapEdCopyPlan copy;
    /** Editor_Links_Start: 1 while the server is still to answer (take the
     *  result with Editor_Links_Take and `serial`). */
    int pending;
    uint32_t serial;
};

/** The selection as a request: the Record panel's record, else the selected
 *  loc, else the Spawns panel's npc / obj, else the catalog's pick; its tile
 *  (a loc's, the selected tile, else the hovered one). 0 with `why` when
 *  nothing is selected. */
int
Editor_Links_FromSelection(
    struct EditorUi* ui,
    struct Editor_LinksRequest* req,
    char* why,
    size_t why_size);

/** The record's category (the catalog's merged record), "" when none. */
void
Editor_Links_Category(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    char* out,
    size_t out_size);

/** Do `req`: ask the editor server, and finish when it answers. 1 when it is
 *  done already (a refusal, Open quest) with `out` filled -- `out->ok` says
 *  whether it did (or with dry_run would) do what was asked, `out->status`
 *  what in one sentence; 0 when it is asked (`out->pending`, `out->serial`,
 *  the status "asking the server..."). `from_selection`: the request was
 *  made from the selection, and its answer is dropped when the selection
 *  changed meanwhile. One request at a time: a new one drops the last. */
int
Editor_Links_Start(
    struct EditorUi* ui,
    const struct Editor_LinksRequest* req,
    int from_selection,
    struct Editor_LinksResult* out);

/** The result of Start's request `serial`: 0 while it is asked; 1 with `out`
 *  filled when it finished; -1 when it was dropped (the selection changed,
 *  a newer request took its place), with the reason in `out->status`. */
int
Editor_Links_Take(
    struct EditorUi* ui,
    uint32_t serial,
    struct Editor_LinksResult* out);

/** A link hotkey on the selection; the status bar says what it did. */
int
Editor_Links_Hotkey(
    struct EditorUi* ui,
    enum Editor_LinksAction action);

/** Choose the external editor: preset `preset` (Editor_OpenPresets' id;
 *  "custom" or NULL with `command`), saved in editor_prefs.ini. 0 for an
 *  unknown preset or a command that does not fit. */
int
Editor_Links_SetEditor(
    struct EditorUi* ui,
    const char* preset,
    const char* command);

/** Test: the content tree's README.md at line 1 in the external editor;
 *  the command line in `out_command`. */
int
Editor_Links_TestEditor(
    struct EditorUi* ui,
    int dry_run,
    char* out_command,
    size_t out_size);

/** Where the files are: the content root (Open in editor's absolute paths,
 *  Refresh's disk reads) and, for Check, sscompile and a work dir outside
 *  the tree (NULL: whatever TORIRS_BUILDER_* set up at registration stays).
 *  Returns 1 when Check can run. */
int
Editor_Triggers_SetPaths(
    struct EditorUi* ui,
    const char* content_root,
    const char* sscompile,
    const char* work_dir);

/** The panel's modes ("Show"). */
enum Editor_TriggersMode
{
    /** The Record panel's record, else the selected loc / spawn, else the
     *  catalog's pick. */
    EDITOR_TRIGGERS_FOLLOW = 0,
    /** A record name typed in Subject. */
    EDITOR_TRIGGERS_NAME,
    /** Every trigger in one file (File, under server/scripts). */
    EDITOR_TRIGGERS_FILE,
};

/** Show the triggers of record `name` (type found through the catalog when
 *  `type` is NULL or ""). Shows the panel. Returns the row count. */
int
Editor_Triggers_ShowSubject(
    struct EditorUi* ui,
    const char* type,
    const char* name);

/** Show every trigger declared in `rel_path` (under server/scripts). */
int
Editor_Triggers_ShowFile(
    struct EditorUi* ui,
    const char* rel_path);

/** Follow the Record panel / the selection again, and show the panel. */
void
Editor_Triggers_Follow(struct EditorUi* ui);

/** One trigger: where it is declared. */
struct Editor_ScriptRef
{
    char kind[24];
    char subject[128];
    /** Under server/scripts. */
    char rel[124];
    /** 1-based. */
    int line;
    /** Read from this window's unsaved document, not the disk. */
    int unsaved;
};

/** The rows the panel shows now. */
int
Editor_Triggers_Rows(
    struct EditorUi* ui,
    struct Editor_ScriptRef* out,
    int max);

/** The subject shown ("" in file mode or none), and its type. */
const char*
Editor_Triggers_Subject(
    struct EditorUi* ui,
    const char** out_type);

/**
 * Every trigger whose subject is `subject`: the catalog's TRIGGER rows (as
 * the tree was last indexed: it re-stats changed files at most every 2 s),
 * with the subject's edited script read from this window's document instead
 * when it is open (so a trigger added and not saved shows).
 */
int
Editor_Triggers_ForSubject(
    struct EditorUi* ui,
    const char* subject,
    struct Editor_ScriptRef* out,
    int max);

/**
 * Add trigger `kind` to the subject shown: when the kind answers a menu
 * entry the record lacks, the field (op<N> / ifop<N> = `op_label`, through
 * the Record panel, written where it would write it) and the template
 * appended to server/scripts/<world>/edited/<s>/scripts/<s>.rs2 (opened empty when
 * it has no file), ONE undo step, one History row "Add [kind,s] (op3=X)".
 * A trigger the tree already declares is refused (Open in editor shows it).
 * Returns 1 when added.
 */
int
Editor_Triggers_AddTrigger(
    struct EditorUi* ui,
    const char* kind,
    const char* op_label);

/**
 * New quest (File > New quest..., action file.new_quest; the panel's New
 * quest button): a quest named `typed` -- NULL: what the panel's Quest name
 * field holds -- started as server/scripts/<world>/quests/quest_<name> (the
 * folder of the world being edited, Editor_HostServerRoot) with its
 * variable (configs/quest_<name>.varp), its stages (configs/quest_<name>
 * .constant) and a script that builds (scripts/quest_<name>.rs2:
 * editor_snippets.h Editor_QuestFileText). Written through the documents as
 * one History row and saved at once, so on a lane the folder and its files
 * are the lane's own; then the folder is shown as the panel's rows (Show:
 * File) and opened in the user's editor with the script in view. Says the
 * folder in the status bar and its full path in the Console.
 *
 * With no name (or one that cannot name a quest) it shows the panel, puts
 * the caret in Quest name and says what to type. A quest that is already
 * there is shown, never written over. Returns 1 when the quest was made.
 */
int
Editor_Triggers_NewQuest(
    struct EditorUi* ui,
    const char* typed);

/** Hand server/scripts/`rel_path` at `line` to the user's editor
 *  (Editor_HostLocalOpenInEditor). A document of that file with unsaved
 *  edits here is saved first, so the editor opens what the session holds.
 *  Returns 1 when handed over; 0 when it could not be (the panel shows the
 *  path to copy). */
int
Editor_Triggers_OpenInEditor(
    struct EditorUi* ui,
    const char* rel_path,
    int line);

/* The reveal button's caption on this OS, and what its sentences call the
 * file manager. Decided at compile time, as the command line is
 * (editor_open_cmd.h Editor_RevealCommandDefault): a panel that shows a
 * file's button uses these, so every panel's button reads the same. */
#if defined(_WIN32)
#define EDITOR_REVEAL_CAPTION "Show in Explorer"
#define EDITOR_REVEAL_APP "Explorer"
#elif defined(__APPLE__)
#define EDITOR_REVEAL_CAPTION "Show in Finder"
#define EDITOR_REVEAL_APP "Finder"
#else
#define EDITOR_REVEAL_CAPTION "Open folder"
#define EDITOR_REVEAL_APP "the file manager"
#endif

/**
 * Show `content_path` -- relative to the content root: "configs/osrs243/all.npc",
 * "server/scripts/torirs/edited/x/scripts/x.rs2", a folder -- in the desktop's file
 * manager (Editor_HostLocalRevealInFileManager): a file selected in its
 * folder, a folder opened, and for a path that is not on disk yet its
 * nearest folder that is. Says which in the status bar and logs the command
 * line to the Console, as Open in editor does. The Triggers panel holds the
 * content root (Editor_Triggers_SetPaths), so the window must have one.
 * Returns 1 when the file manager was started; 0 with the reason said.
 */
int
Editor_Triggers_Reveal(
    struct EditorUi* ui,
    const char* content_path);

/** Re-read the shown files from disk and ask the catalog again; a document
 *  of one of them open here whose text differs from the disk is marked
 *  "edited outside". Returns how many are. */
int
Editor_Triggers_Refresh(struct EditorUi* ui);

/** Make every "edited outside" document hold the disk's text again (one
 *  undo step per file). Returns the files reloaded. */
int
Editor_Triggers_ReloadFromDisk(struct EditorUi* ui);

/** Check (workbench 6.6): the editor server's BUILD check job -- sscompile
 *  over the scripts on disk with the server's unsaved script documents over
 *  them, on the server's pump. Returns at once: 1 sent (the rows and the
 *  status come as its lines do), 0 refused (the status bar says why), -1
 *  when this window has no Triggers panel. */
int
Editor_Triggers_Check(struct EditorUi* ui);

/** 1 while Check's job is in flight. */
int
Editor_Triggers_CheckRunning(struct EditorUi* ui);

/** Show a compile result as Check does (the Problems rows, the status). */
void
Editor_Triggers_ShowResult(
    struct EditorUi* ui,
    const struct Builder_SscResult* result);

/* ---- hotkeys (edpanel_hotkeys.c, docs/MAPED_HOTKEYS.md) -------------------- */

/** The Hotkeys panel (workbench 6.8, design section 15 figure 5): every
 *  action's group, name, context, two chords and gesture in one sortable
 *  list, a search box, Group / Context filters, changed / conflicts chips,
 *  two capture cells per row, clashes in the alert ink, Reset all. Hidden
 *  until View > Hotkeys panel (F1). "hotkeys" */
void
Editor_Hotkeys_Register(struct EditorUi* ui);

/** The Hotkeys panel's columns, in the figure's order (its Sort chips). */
enum Editor_HotkeysColumn
{
    EDITOR_HOTKEYS_COL_GROUP = 0,
    EDITOR_HOTKEYS_COL_ACTION,
    EDITOR_HOTKEYS_COL_CONTEXT,
    EDITOR_HOTKEYS_COL_CHORD1,
    EDITOR_HOTKEYS_COL_CHORD2,
    EDITOR_HOTKEYS_COL_GESTURE,
    EDITOR_HOTKEYS_COLUMNS
};

/** Sort the list by `column` (a Sort chip; `reverse` the second press). By
 *  group is the table's order; any other column by its text, case-blind,
 *  the empty ones (unbound, no gesture) last either way, ties in table
 *  order. */
void
Editor_Hotkeys_SetSort(
    struct EditorUi* ui,
    int column,
    int reverse);

/** The filters: `group` a table group ("Edit"; NULL any), `context` one
 *  EDITOR_HK_CTX_* bit (0 any), only the rebound, only the clashing. */
void
Editor_Hotkeys_SetFilter(
    struct EditorUi* ui,
    const char* group,
    unsigned context,
    int changed,
    int conflicts);

/** The listed actions in their order (up to `max` into `out`); returns how
 *  many are listed. */
int
Editor_Hotkeys_Rows(
    struct EditorUi* ui,
    int* out,
    int max);

/** The panel's list (a wide cells VLIST), -1 without the panel. */
int
Editor_Hotkeys_ListWidget(struct EditorUi* ui);

/** "Reset all": every action back to its default chords. */
void
Editor_Hotkeys_ResetAll(struct EditorUi* ui);

/**
 * Run `action` the way its menu row or button does: the ONE entry point the
 * menu bar and the App's hotkey dispatcher share. The App-bound actions (the
 * camera, the eyedroppers, Select the square's locs, Apply to selection, the
 * click accelerators) answer 0: the App runs those itself. Returns 1 when
 * the action was run here.
 */
int
Editor_HotkeyRun(
    struct EditorUi* ui,
    enum Editor_HotkeyAction action);

/** Force the dock's grid snap while the hold key (view.snap_hold) is down;
 *  the View toggle is untouched. Called once per frame by the dispatcher. */
void
Editor_HotkeySnapHold(
    struct EditorUi* ui,
    int held);

/** The picker's storage at `storage_index` as a document storage ("" for the
 *  content tree's maps/): what a relayed open resolves its index through.
 *  Returns 0, with `out` empty, when this window has no Squares panel or the
 *  index is outside its atlas. */
int
Editor_Squares_StorageName(
    struct EditorUi* ui,
    int storage_index,
    char out[EDITOR_DOC_STORAGE_MAX]);

/** The action the Hotkeys panel is capturing a chord for, or -1. */
int
Editor_Hotkeys_Capturing(struct EditorUi* ui);

/** Start capturing a chord for `action`'s first slot. */
void
Editor_Hotkeys_BeginCapture(
    struct EditorUi* ui,
    enum Editor_HotkeyAction action);

/** Start capturing a chord for slot `slot` (0 or 1) of `action` alone (a
 *  click on that chord cell of its row); the other slot is kept. */
void
Editor_Hotkeys_BeginCaptureSlot(
    struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    int slot);

/** The slot being captured, -1 when not capturing. */
int
Editor_Hotkeys_CaptureSlot(struct EditorUi* ui);

/**
 * While capturing: this frame's keys go to the capture, not the table. Esc
 * cancels, Backspace unbinds the captured slot, any other chord (a modifier
 * alone only for a qualifier) binds that slot (Editor_HotkeysSetSlot) and the
 * capture ends. Returns 1 while capturing (the frame's keys are the
 * panel's), 0 when not capturing.
 */
int
Editor_Hotkeys_Feed(
    struct EditorUi* ui,
    const struct Editor_HotkeyInput* input);

/* ---- the command palette (edpanel_palette_cmd.c, workbench 6.8) ------------
 *
 * Design section 3 "Command palette": Ctrl+K opens one search over what the
 * editor can name, a MODAL over a search box and one cells VLIST grouped
 * under headers -- Actions (the hotkey table; the right column is the chord,
 * or the panel the action opens), Panels (the View menu's), Squares (the
 * catalog's squares, and a tile typed as "x z"), Records (CATALOG_QUERY over
 * locs, npcs and objs; "loc:" "npc:" "obj:" narrow it to one kind) and
 * Scenes (the SCENES document: Enter enters the scene through the save
 * guard), Lanes (the Lanes panel's list: Enter stages the switch for the
 * next launch) and Accounts (the Accounts panel's list). Recent, ahead of
 * them all, is the squares opened most recently (ui->recent), every one
 * when the box is empty. An absolute tile ("3222,3218", "3222 3218 1") is a
 * Squares row that brings the camera to it, opening its square first when
 * the scene does not hold it (ui->open_goto_*). The arrows move (skipping headers), Tab goes to the
 * next group, Enter runs the row, Escape closes. A group shows at most
 * EDITOR_CMDPAL_GROUP_MAX rows and ends with a footer row "and N more".
 *
 * The list is a pure model (Editor_CmdPalList), so the grouping and the
 * footer are tested over any table; the module fills it from the sources.
 */
#define EDITOR_CMDPAL_GROUP_MAX 100
#define EDITOR_CMDPAL_LABEL_MAX 64
#define EDITOR_CMDPAL_TEXT_MAX 40

enum Editor_CmdPalGroup
{
    EDITOR_CMDPAL_RECENT = 0,
    EDITOR_CMDPAL_ACTIONS,
    EDITOR_CMDPAL_PANELS,
    EDITOR_CMDPAL_SQUARES,
    EDITOR_CMDPAL_RECORDS,
    EDITOR_CMDPAL_SCENES,
    EDITOR_CMDPAL_LANES,
    EDITOR_CMDPAL_ACCOUNTS,
    EDITOR_CMDPAL_GROUPS
};

/** What running an item does. */
enum Editor_CmdPalKind
{
    /** `target` an enum Editor_HotkeyAction. */
    EDITOR_CMDPAL_KIND_ACTION = 0,
    /** `target` a registry index: show the panel (its tab to the front). */
    EDITOR_CMDPAL_KIND_PANEL,
    /** `label` a square or a tile for the picker's Find. */
    EDITOR_CMDPAL_KIND_SQUARE,
    /** `target` a TORIRSMAPED_CATALOG_* kind, `name` the record: the pick. */
    EDITOR_CMDPAL_KIND_RECORD,
    /** `name` an account: the Accounts panel shows it. */
    EDITOR_CMDPAL_KIND_ACCOUNT,
    /** `name` a scene: Editor_Scenes_Enter. */
    EDITOR_CMDPAL_KIND_SCENE,
    /** `name` a lane: Editor_Lanes_Switch (staged for the next launch). */
    EDITOR_CMDPAL_KIND_LANE,
    /** `x` `z` `level` an absolute tile: the camera over it, its square
     *  opened first when the scene does not hold it. */
    EDITOR_CMDPAL_KIND_TILE,
    /** `x` `z` a square and `storage` its storage ("" maps/): opened through
     *  the save guard. */
    EDITOR_CMDPAL_KIND_RECENT,
};

struct Editor_CmdPalItem
{
    int group;
    int kind;
    int target;
    /** What the row says ("Fit walls to neighbours", "loc:oaktree"). */
    char label[EDITOR_CMDPAL_LABEL_MAX];
    /** The record's or account's own name (the label without its prefix). */
    char name[EDITOR_CMDPAL_LABEL_MAX];
    /** Dimmed after the label ("Place", "square"). */
    char dim[EDITOR_CMDPAL_TEXT_MAX];
    /** The chord, drawn as a keycap ("" none). */
    char chord[EDITOR_CMDPAL_TEXT_MAX];
    /** The right column: the owning panel, an id ("" none). */
    char right[EDITOR_CMDPAL_TEXT_MAX];
    /** A TILE's tile and level, a RECENT square's map square. */
    int x;
    int z;
    int level;
    /** A RECENT square's storage ("" maps/). */
    char storage[EDITOR_CMDPAL_LABEL_MAX];
};

/** A flattened row: a group's header, an item, or a group's footer. */
enum Editor_CmdPalRowKind
{
    EDITOR_CMDPAL_ROW_HEADER = 0,
    EDITOR_CMDPAL_ROW_ITEM,
    EDITOR_CMDPAL_ROW_FOOTER,
};

struct Editor_CmdPalList
{
    struct Editor_CmdPalItem* items;
    int item_count;
    int item_cap;
    /** Per group: the matches in all (a server's total included) and the
     *  items kept (at most EDITOR_CMDPAL_GROUP_MAX). */
    int total[EDITOR_CMDPAL_GROUPS];
    int kept[EDITOR_CMDPAL_GROUPS];
    /** The rows, after Finish: kind and, for an item, its index; the group. */
    unsigned char* row_kind;
    int* row_item;
    unsigned char* row_group;
    int row_count;
    int row_cap;
};

void
Editor_CmdPalListInit(struct Editor_CmdPalList* list);

/** NULL-tolerant. */
void
Editor_CmdPalListFree(struct Editor_CmdPalList* list);

/** Empty it (the allocations kept). */
void
Editor_CmdPalListClear(struct Editor_CmdPalList* list);

/** Count one match of `item->group`; keep it while the group holds fewer
 *  than EDITOR_CMDPAL_GROUP_MAX. Returns 1 when kept. */
int
Editor_CmdPalListAdd(
    struct Editor_CmdPalList* list,
    const struct Editor_CmdPalItem* item);

/** Matches of `group` the list did not see one by one (a catalog page's
 *  total beyond its rows): counted, never kept. */
void
Editor_CmdPalListAddUnseen(
    struct Editor_CmdPalList* list,
    int group,
    int count);

/** Lay the rows out: each group with matches, in the enum's order, as its
 *  header, its kept items in the order added, and -- when it had more than it
 *  kept -- a footer. Returns the row count. */
int
Editor_CmdPalListFinish(struct Editor_CmdPalList* list);

/** Row `row` as a cells row (no picture well; a header's label is its
 *  group's name and its right the count, a footer reads "and N more"). */
void
Editor_CmdPalRowText(
    const struct Editor_CmdPalList* list,
    int row,
    char* out,
    int out_size);

/** The group's name, "Actions" ... "Accounts". */
const char*
Editor_CmdPalGroupName(int group);

/** The item row after (`delta` 1) or before (-1) `row`, headers and footers
 *  skipped, clamped to the first and last items; -1 when there is none. */
int
Editor_CmdPalStep(
    const struct Editor_CmdPalList* list,
    int row,
    int delta);

/** Tab: the first item row of the group after `row`'s, wrapping to the first
 *  group; -1 when there is no item. */
int
Editor_CmdPalNextGroup(
    const struct Editor_CmdPalList* list,
    int row);

/** Does `text` hold every space-separated word of `query`, case-blind? An
 *  empty query matches everything. */
int
Editor_CmdPalMatches(
    const char* text,
    const char* query);

/** Register the palette ("cmdpalette", a modal, off the View menu). */
void
Editor_CmdPalette_Register(struct EditorUi* ui);

/** Ctrl+K: show the palette, the search emptied and focused. 0 without the
 *  module. */
int
Editor_CmdPalette_Open(struct EditorUi* ui);

/** Go to tile... (Ctrl+Shift+G): the palette opened with `prefill` in its
 *  search ("3222,3218", the hovered tile). 0 without the module. */
int
Editor_CmdPalette_OpenWith(
    struct EditorUi* ui,
    const char* prefill);

/** An action a row ran that only the App can perform (the camera, the
 *  eyedroppers, Paste at the hovered tile): taken once, -1 for none. */
int
Editor_CmdPalette_TakePendingAction(struct EditorUi* ui);

int
Editor_CmdPalette_IsOpen(struct EditorUi* ui);

/** Close it (Escape; after a row ran). */
void
Editor_CmdPalette_Close(struct EditorUi* ui);

/** Put `query` in the search box and rebuild the list now (a test, a host
 *  that types for the user). */
void
Editor_CmdPalette_SetQuery(
    struct EditorUi* ui,
    const char* query);

/** The list as last built (NULL without the module). */
const struct Editor_CmdPalList*
Editor_CmdPalette_List(struct EditorUi* ui);

/** The selected row, -1 none. */
int
Editor_CmdPalette_Selected(struct EditorUi* ui);

/** Run row `row`'s item (Enter, a click) and close; 0 for a header, a
 *  footer, or an item that could not run (the status bar says why). */
int
Editor_CmdPalette_RunRow(
    struct EditorUi* ui,
    int row);

/**
 * While the palette is open, the frame's navigation keys are its: Up / Down
 * move the selection (headers skipped), PageUp / PageDown by the window, Tab
 * the next group, Enter runs the selected row, Escape closes. Returns 1
 * while open (the dispatcher resolves no chord), 0 when closed.
 */
int
Editor_CmdPalette_Feed(
    struct EditorUi* ui,
    const struct Editor_HotkeyInput* input);

/* ---- the Catalog palette (edpanel_catalog_palette.c) ----------------------
 *
 * Named strips of up to ten loc / npc / obj records over the PALETTES
 * document (editor/editor_palette.h) every window mirrors: click a slot to
 * make it the catalog pick and arm Place. App-bound (it picks through the
 * Catalog). "catalog_palette" */

/** Thumbnail cache entries; the App draws entry `slot` as scene sprite
 *  EDITOR_CATALOG_PALETTE_SCENE_BASE + slot, EDITOR_CATALOG_PALETTE_THUMB_PX
 *  square (one size, so an atlas renderer reuses its place). */
#define EDITOR_CATALOG_PALETTE_THUMBS 32
#define EDITOR_CATALOG_PALETTE_THUMB_PX 64
/** Free in engine/uitree_scene_bridge.h's registry: past the picker map's
 *  80 slots at 0x4C000000. */
#define EDITOR_CATALOG_PALETTE_SCENE_BASE 0x4C001000

void
Editor_CatalogPalette_Register(struct EditorUi* ui);

/** Slot `slot` (1..10) of the shown palette, as a click on it: the catalog
 *  pick (published) and the Place tool armed, a loc with the slot's pose.
 *  0 (said in the console) when the slot is empty or the catalog has no
 *  such record. */
int
Editor_CatalogPalette_UseSlot(
    struct EditorUi* ui,
    int slot);

/** The catalog's pick into slot `slot` (1..10, replacing what it held) of the
 *  shown palette, or `slot` 0: the first free one; a loc with the Place
 *  tool's pose. No palette yet: a new one, "Palette 1". Returns the slot it
 *  went to, 0 when it did not (said in the console). */
int
Editor_CatalogPalette_AddPick(
    struct EditorUi* ui,
    int slot);

/** Show palette `name`. 0 when there is no such palette. */
int
Editor_CatalogPalette_Show(
    struct EditorUi* ui,
    const char* name);

/** Show the next (`step` 1) or previous (-1) palette, wrapping. 0 when there
 *  is no other palette. */
int
Editor_CatalogPalette_Step(
    struct EditorUi* ui,
    int step);

/** The shown palette's name, "" when none. */
const char*
Editor_CatalogPalette_Current(struct EditorUi* ui);

/** For the App: a thumbnail the strip wants drawn (record `kind` / `id` into
 *  cache entry `slot`). 0 when none is wanted or the panel is closed. */
int
Editor_CatalogPalette_ThumbWanted(
    struct EditorUi* ui,
    int* out_kind,
    int* out_id,
    int* out_slot);

/** The App drew cache entry `slot` as scene sprite `scene_id` (0: the record
 *  has no model; the cell keeps its name). */
void
Editor_CatalogPalette_ThumbDone(
    struct EditorUi* ui,
    int slot,
    int scene_id);

/* ---- Lanes (edpanel_publish.c): the editor lane and where its changes go ---- */

/** Register the Lanes panel (module "publish", titled "Lanes" since workbench
 *  6.5; two pages since 2026-11-11. Changes: this lane's changed files with
 *  Find change and the Show boxes, the picked file's Open in editor / Show
 *  in Explorer / Diff against base / Discard this change..., Copy list,
 *  Promote to new lane..., Publish into lane... and Discard all... Lanes:
 *  every lane with its change count, a boot line saying which lane every
 *  launch opens, Switch at relaunch, Copy manifest line, Delete lane...,
 *  Lane from main, Scratch lane and Refresh); needs ui->editor. It also
 *  keeps ui->lane, which the status bar's chip reads. */
void
Editor_Publish_Register(struct EditorUi* ui);

/** File > Publish... (Ctrl+Shift+U): toggle the panel. Returns what
 *  Editor_UiTogglePanel does; 0 with a log line when there is none. */
int
Editor_Publish_Open(struct EditorUi* ui);

/** Show the Lanes panel (the status bar's lane chip): opened when hidden,
 *  left open when shown. 0 with a status sentence when there is none. */
int
Editor_Lanes_Show(struct EditorUi* ui);

/** Ctrl+Shift+N, the panel's Scratch lane: a lane named
 *  "scratch-<yymmdd><letter>" (ToriRSMapEdLanes_ScratchName, today's date,
 *  the first free letter) made from main through LANE_CREATE, then the
 *  session switched to it -- staged for the next launch, since a running
 *  server cannot re-point its lane; the status bar says which and what to
 *  do ("quit and launch the editor again"). 1 asked, 0 refused with a
 *  status sentence. */
int
Editor_Lanes_Scratch(struct EditorUi* ui);

/** Switch the session to lane `name` (LANE_SWITCH): what every launch opens
 *  from then on (build/lanes/lane.ini); the status bar says so and how to
 *  get there. 1 asked, 0 refused with a status sentence (no such server
 *  frame, the lane it serves already). */
int
Editor_Lanes_Switch(
    struct EditorUi* ui,
    const char* name);

/** The status bar's lane chip: "working | 3 changed", "working | clean",
 *  "main", with " | next: <lane>" when a switch waits for the next boot; ""
 *  before the lane is known. */
void
Editor_Lanes_ChipText(
    const struct EditorUi* ui,
    char* out,
    int out_size);

/** The scratch lane's name rule (design #lanes): "scratch-<yymmdd><letter>",
 *  the first letter a..z that no lane in `taken` (`count` names) holds; 0
 *  when the day's 26 are taken. `yymmdd` is the day as six digits
 *  ("261105"). Pure: the web window, which links no lane module, names one
 *  too. */
int
Editor_LanesScratchName(
    const char* yymmdd,
    const char* const* taken,
    int count,
    char* out,
    int out_size);

/** Editor_LanesScratchName for the local day of `when` (seconds) among the
 *  lanes the panel last heard of. */
int
Editor_Lanes_ScratchNameFor(
    struct EditorUi* ui,
    long long when,
    char* out,
    int out_size);

/* A lane's life-cycle (2026-11-11; torirsmaped/torirs_maped_lanes.h): each is
 * a control of the Lanes panel and an action, and each opens the panel on
 * the page it works on. 1 asked or done, 0 refused with a status sentence. */

/** File > Promote to new lane... (`file.promote_lane`, the Changes page's
 *  button): a new lane mirrored from main and holding this lane's changes,
 *  which this lane keeps. `name` NULL takes the New lane name box's; with no
 *  valid name there the box takes the caret and the status bar says what to
 *  type. The answer says what exists where and how to open the new lane. */
int
Editor_Lanes_Promote(
    struct EditorUi* ui,
    const char* name);

/** `file.delete_lane`, the Lanes page's Delete lane...: the lane picked in
 *  the Lanes list, deleted (LANE_DELETE). The first call arms it and says
 *  what goes; a second within 8 s deletes. Refused for main, this session's
 *  lane, and with no pick. */
int
Editor_Lanes_Delete(struct EditorUi* ui);

/** What to do with the change picked in the Changes list. */
enum Editor_LaneChangeCommand
{
    /** The lane's file in the user's editor. */
    EDITOR_LANE_CHANGE_OPEN = 0,
    /** ...in its folder (Explorer, Finder). */
    EDITOR_LANE_CHANGE_REVEAL,
    /** ...against a copy of the base's, in the user's diff tool. */
    EDITOR_LANE_CHANGE_DIFF,
    /** That one file back to the base (asks twice). */
    EDITOR_LANE_CHANGE_DISCARD,
    /** Not the pick: every listed change's path, to the clipboard. */
    EDITOR_LANE_CHANGE_COPY_LIST,
};

/** `file.lane_open`, `file.lane_reveal`, `file.lane_diff`,
 *  `file.lane_discard`, `file.lane_copy`: the Changes page's row buttons. */
int
Editor_Lanes_ChangeCommand(
    struct EditorUi* ui,
    enum Editor_LaneChangeCommand command);

/** A change row's size: "512 bytes", "85.6 KB", "1.2 MB". Pure. */
void
Editor_LanesSizeText(
    uint32_t bytes,
    char* out,
    int out_size);

/** The square a changed path is the terrain file of ("maps/m67_50.jm2", any
 *  storage's): 1 with its coordinates, 0 for any other file. Pure: what a
 *  discard is about to remove is told from the paths. */
int
Editor_LanesPathSquare(
    const char* path,
    int* out_x,
    int* out_z);

/** The square a changed path is ANY file of (.jm2, .jl2 or .filepack): 1
 *  with its coordinates, 0 for any other file. Pure. */
int
Editor_LanesPathSquareFile(
    const char* path,
    int* out_x,
    int* out_z);

/** A lane name made from what was typed ("My Quest!" -> "my-quest"):
 *  lower case, runs of other characters one '-' between words, cut to
 *  TORIRSMAPED_LANE_NAME_MAX. 1 when that is a name a lane may have. Pure. */
int
Editor_LanesNameSuggest(
    const char* typed,
    char* out,
    int out_size);

/** One lane for the command palette (workbench 6.8's Lanes group). */
#define EDITOR_LANES_LIST_MAX 64
struct Editor_LaneListRow
{
    char name[64];
    /** 1 the lane this server serves. */
    int is_this;
    /** The Lanes panel's row text: "work (this) | 3 changed". */
    char summary[160];
};

struct Editor_LaneList
{
    int count;
    struct Editor_LaneListRow rows[EDITOR_LANES_LIST_MAX];
};

/** The command palette's lane group: every lane the Lanes panel last heard
 *  of (LANE_LIST), in its order (Enter runs Editor_Lanes_Switch with the
 *  row's name). Returns the count; 0 without a Lanes panel or before the
 *  list is known. */
int
Editor_LanesList(
    struct EditorUi* ui,
    struct Editor_LaneList* out);

/* ---- Scenes (edpanel_scenes.c, workbench 6.5) -------------------------------- */

/** Register the Scenes panel (module "scenes"): the SCENES document
 *  (editor_scenes.h) in a VLIST with Find, the Holds chips, Save scene
 *  (Ctrl+Shift+K), Enter, Update, Rename, Delete. Needs ui->editor. */
void
Editor_Scenes_Register(struct EditorUi* ui);

/** Ctrl+Shift+K, Save scene: the window's state as a new scene named `name`
 *  (NULL: the panel's Name box, else "scene-<n>"), the parts the Holds chips
 *  keep: the open squares, the World's camera, the pinned level and Above,
 *  the lane, the var preview, the live account and where it stands. One
 *  undo step, saved at once; the status bar confirms. 1 saved, 0 refused
 *  with a status sentence. */
int
Editor_Scenes_Save(
    struct EditorUi* ui,
    const char* name);

/** Update: scene `name` rewritten from the window's state (the parts the
 *  Holds chips keep; the others stay as they are). */
int
Editor_Scenes_Update(
    struct EditorUi* ui,
    const char* name);

int
Editor_Scenes_Rename(
    struct EditorUi* ui,
    const char* name,
    const char* new_name);

int
Editor_Scenes_Delete(
    struct EditorUi* ui,
    const char* name);

/** Enter scene `name` through the save guard (its squares replace the open
 *  set). 1 entered or the guard asked, 0 refused with a status sentence. */
int
Editor_Scenes_Enter(
    struct EditorUi* ui,
    const char* name);

/** Enter without the guard (the guard's answer): open the squares, pin the
 *  level and Above, publish STATE_VAR_PREVIEW, switch the lane (staged),
 *  teleport the account when the live lane is up, and put the camera once
 *  the squares have loaded. */
int
Editor_Scenes_EnterNow(
    struct EditorUi* ui,
    const char* name);

struct Editor_Scene;

/** A new scene `scene` (its name not yet taken) added inside the stroke the
 *  caller holds open (Editor_StrokeBegin), so it undoes with the rest of the
 *  caller's step -- the instance helper's Create records "instance:<name>".
 *  Unlike Save scene, the document is NOT written at once: Save all writes it
 *  with the caller's other documents. Needs no Scenes panel. 1 added; 0 when
 *  the window has no scenes document, the name is taken, or the scene does
 *  not fit a line (nothing is applied then). */
int
Editor_Scenes_AddInStroke(
    struct EditorUi* ui,
    const struct Editor_Scene* scene);

/** One scene for the command palette (workbench 6.8's scene group). */
#define EDITOR_SCENES_LIST_MAX 128
struct Editor_SceneListRow
{
    char name[64];
    /** Editor_SceneSummary's line. */
    char summary[160];
};

struct Editor_SceneList
{
    int count;
    /** Scenes past EDITOR_SCENES_LIST_MAX that were not listed. */
    int more;
    struct Editor_SceneListRow rows[EDITOR_SCENES_LIST_MAX];
};

/** The command palette's scene group hook: every scene of the document, in
 *  file order (Enter runs Editor_Scenes_Enter with the row's name). Returns
 *  the count; 0 without a scenes document. */
int
Editor_ScenesList(
    struct EditorUi* ui,
    struct Editor_SceneList* out);
/* ---- the encounter builder (edpanel_encounter.c; workbench 6.7) ------------ */

/** Named sets of spawns, their npcs' combat fields, stats, ai template,
 *  drops and a test loop on RUN (design #encounter). "encounter" */
void
Editor_Encounter_Register(struct EditorUi* ui);

/** The Spawns panel's Group...: show the panel beside Spawns and put the
 *  Spawns selection into the shown set (a new group_<n> when none is shown),
 *  one undo step. Returns the spawns that joined; 0 with a status sentence
 *  when none did. */
int
Editor_Encounter_GroupSelection(struct EditorUi* ui);

/** Show set `name` (the panel opens when closed). 0 when there is none. */
int
Editor_Encounter_Show(
    struct EditorUi* ui,
    const char* name);

/** One ring the world overlay draws: a square of ABSOLUTE tiles (inclusive)
 *  about a spawn -- its wanderrange, or its huntrange. */
struct Editor_EncounterRing
{
    int x0;
    int z0;
    int x1;
    int z1;
    int level;
    /** 1 the hunt ring, 0 the wander ring. */
    int hunt;
    /** The set's colour. */
    uint32_t rgb;
    /** The shown set's: drawn brighter. */
    int current;
};

#define EDITOR_ENCOUNTER_RINGS_MAX 256

/** Every set's rings, for the npcs whose records the panel holds (the shown
 *  set's; no catalog request is made from a draw); none while the panel is
 *  closed or Show rings is off. Returns the count (at most `max`). */
int
Editor_Encounter_Rings(
    struct EditorUi* ui,
    struct Editor_EncounterRing* out,
    int max);

struct Editor_LiveModel;

/**
 * The Test tab's fight log: indexes into `model`'s log (newest first) of the
 * lines that name a hit (the server's "HIT " line) or a hunt, matching
 * `find`; `*out_fight` 1. When the link carries none of those, the lines that
 * name one of `names` instead, `*out_fight` 0 -- what the row then says.
 * Returns the count (at most `max`).
 */
int
Editor_Encounter_FightLog(
    const struct Editor_LiveModel* model,
    const char (*names)[64],
    int name_count,
    const char* find,
    int* out_rows,
    int max,
    int* out_fight);

/** The panel's widgets, for the tests. */
struct Editor_EncounterWidgets
{
    int panel;
    int tabs;
    int row_title;
    int dropdown_set;
    int input_name;
    int button_new;
    int button_save;
    int input_spawn;
    int button_add_name;
    int button_add_selection;
    int dropdown_colour;
    int list_spawns;
    int row_selected;
    /** respawnrate, wanderrange, maxrange, huntrange, attackrate, damagetype,
     *  vislevel. */
    int input_fields[7];
    int dropdown_huntmode;
    int button_apply_fields;
    int row_rings;
    /** Whom it hunts: huntmode, huntrange and vislevel in one sentence. */
    int row_hunts;
    int row_ledger;
    int input_levels[6];
    int input_bonuses[13];
    int button_apply_stats;
    int row_melee;
    int row_ranged;
    int row_magic;
    int row_level;
    int dropdown_template;
    int row_combat;
    /** The file row_combat's sentence is about. */
    int row_combat_file;
    int button_open_builder;
    int row_drops;
    int list_drops;
    int button_run;
    int button_place;
    int row_log;
    int list_log;
    int row_status;
};

/** 0 when the panel is not registered. */
int
Editor_Encounter_Widgets(
    struct EditorUi* ui,
    struct Editor_EncounterWidgets* out);
/* ---- the Shop builder (edpanel_shop.c, workbench 6.7) -------------------------
 *
 * One coin shop as the tree writes it: the .rs2 and the .inv
 * tools/gen_shop_scripts.py would write (editor/editor_shop.h), under
 * server/scripts/<world>/shop/edited/<key>/. Hidden until View > Shop builder. */

struct Editor_Shop;

/** Register the Shop builder (module "shop"); needs ui->editor. */
void
Editor_Shop_Register(struct EditorUi* ui);

/** The content root "From wiki catalogue..." reads wiki/shop_stock.csv
 *  under (and says whether it can). */
void
Editor_Shop_SetPaths(
    struct EditorUi* ui,
    const char* content_root);

/** Open shop `key`: the builder's own pair, else the generator's
 *  (read-only), else a new shop. Shows the panel. 1 when a shop is open;
 *  0 with the reason in the status bar. */
int
Editor_Shop_Open(
    struct EditorUi* ui,
    const char* key);

/** Check: the model's refusals and the catalog's (the owner, the objs, the
 *  inv, another op trigger). Returns the problem count, -1 with no shop. */
int
Editor_Shop_Check(struct EditorUi* ui);

/** Save both files through the authority as one undo step. 1 when saved
 *  (or already on disk); 0 refused, the reason in the status bar. */
int
Editor_Shop_Save(struct EditorUi* ui);

/** Test: Save, the Live panel's RUN, then the play account to the owner's
 *  spawn once RUN lands. 1 when RUN was sent. */
int
Editor_Shop_Test(struct EditorUi* ui);

/** The shop shown, NULL when none (tests). */
const struct Editor_Shop*
Editor_Shop_Model(struct EditorUi* ui);

/** The problems the last Check or Save listed. */
int
Editor_Shop_ProblemCount(struct EditorUi* ui);

const char*
Editor_Shop_Problem(
    struct EditorUi* ui,
    int index);

/* ---- the Quest board (edpanel_quest.c, workbench 6.7) ---------------------------
 *
 * One quest's parts, where each lives and its state (editor/editor_quest.h);
 * Scaffold test and Run gate are BUILD jobs on the editor server. Hidden
 * until View > Quest board. */

struct Editor_QuestBoard;

/** Register the Quest board (module "quest"); needs ui->editor. */
void
Editor_Quest_Register(struct EditorUi* ui);

/** The content tree (server/scripts) and the repository (test/quests,
 *  tools/quest_gate, build/) the board reads. */
void
Editor_Quest_SetPaths(
    struct EditorUi* ui,
    const char* content_root,
    const char* repo_root);

/** Read quest `id` (a QUEUE.tsv test_id) into the board and show it. 1 when
 *  read; 0 with the reason in the status bar. */
int
Editor_Quest_Open(
    struct EditorUi* ui,
    const char* id);

/** The board shown, NULL when none (tests). */
const struct Editor_QuestBoard*
Editor_Quest_Board(struct EditorUi* ui);

/** Open part: the panel that edits board row `row` (a CODE view below the
 *  board for what no panel here edits). 1 when something opened. */
int
Editor_Quest_OpenPart(
    struct EditorUi* ui,
    int row);

/** Scaffold test / Run gate: the BUILD job, or 0 with the reason. */
int
Editor_Quest_Scaffold(struct EditorUi* ui);

int
Editor_Quest_RunGate(struct EditorUi* ui);

/* ---- the Camera path panel (edpanel_campath.c) ------------------------------ */

/** A cutscene's scripted camera, authored by flying the World camera: the
 *  CAMPATHS document's paths and keyframes, Preview, Copy script
 *  (editor/editor_campath.h). "campath" */
void
Editor_CamPath_Register(struct EditorUi* ui);

/** Run one of the panel's verbs, EDITOR_HK_CAMPATH_ADD ..
 *  EDITOR_HK_CAMPATH_SEND (Add keyframe, Update keyframe, Go to, Preview /
 *  Stop, Copy script, Delete keyframe, Move up, Move down, Send to play
 *  client), as its button does. Returns 1: it was handled. */
int
Editor_CamPath_Hotkey(
    struct EditorUi* ui,
    int action);

/** One keyframe of the shown path, for the World's overlay: where its eye
 *  stands and the point it looks at (x, z ABSOLUTE fine units; y the
 *  scene's, down), and the ground's y under the eye. */
struct Editor_CamPathMark
{
    int eye_x;
    int eye_y;
    int eye_z;
    int look_x;
    int look_y;
    int look_z;
    int ground_y;
    /** Its place in the path, 0-based; whether it is the selected one; and
     *  whether the eye glides to it (else it cuts). */
    int index;
    int selected;
    int glide;
};

/** The shown path's keyframes that stand in the loaded scene, in order, up
 *  to `max` (EDITOR_CAMPATH_KEYS_MAX holds them all). 0 while the panel is
 *  closed, "Show the path in the World" is off, or a Preview is flying. */
int
Editor_CamPath_Marks(
    struct EditorUi* ui,
    struct Editor_CamPathMark* out,
    int max);

/** The proc Copy script would copy for the shown path now ("" with no
 *  keyframe): what the panel's script view shows. */
const char*
Editor_CamPath_Script(struct EditorUi* ui);

/** The panel's widgets, for a test that drives it as a person would. */
struct Editor_CamPathWidgets
{
    int panel;
    int row_title;
    int dropdown_path;
    int tabs;
    int input_name;
    int button_new;
    int button_rename;
    int button_delete;
    int dropdown_coords;
    int input_template;
    int check_frame;
    int list_keys;
    int button_add;
    int button_update;
    int button_goto;
    int button_delete_key;
    int button_up;
    int button_down;
    int row_key;
    int dropdown_move;
    int dropdown_speed;
    int input_eye_rate;
    int input_look_rate;
    int input_hold;
    int check_show;
    int button_preview;
    int button_stop;
    int button_send;
    int code_script;
    int button_copy;
};

/** 0 when this window has no Camera path panel. */
int
Editor_CamPath_Widgets(
    struct EditorUi* ui,
    struct Editor_CamPathWidgets* out);

/* ---- the Minimap view (edpanel_minimap.c, editor/editor_minimap.h) ------- */

/** The client's minimap of the loaded window, following the World view,
 *  with its edits. App-bound (minimap_blocks). "minimap" */
void
Editor_Minimap_Register(struct EditorUi* ui);

#define EDITOR_MINIMAP_INFO_ICONS 64
#define EDITOR_MINIMAP_INFO_SQUARES 16

/** The panel as data, for the agent's `minimap`. */
struct Editor_MinimapInfo
{
    int open;
    int tool;
    int zoom;
    double center_x;
    double center_z;
    int well_w;
    int well_h;
    /** The tiles the well shows, inclusive. */
    int visible_x0;
    int visible_z0;
    int visible_x1;
    int visible_z1;
    int base_x;
    int base_z;
    int size;
    int block_count;
    int icon_count;
    int icons_missing;
    /** x, z, level, loc, mapelement of the first icons. */
    int icons[EDITOR_MINIMAP_INFO_ICONS][5];
    int icon_loc;
    int edited_count;
    int edited[EDITOR_MINIMAP_INFO_SQUARES][2];
    int labelled;
    int draw_us;
    char reach[240];
};

/** 0 when this window has no Minimap view. */
int
Editor_Minimap_Describe(
    struct EditorUi* ui,
    struct Editor_MinimapInfo* out);

/** What a press at absolute (x, z) does with the armed tool (Look leads the
 *  World camera there). `dry_run` states the edit without applying it. The
 *  return is the edit's count, 0 for nothing done, -1 refused; `message`
 *  says which. */
int
Editor_Minimap_ClickTile(
    struct EditorUi* ui,
    int x,
    int z,
    int dry_run,
    char* message,
    size_t message_size);

/** Paint the Palette's floor picks on `count` absolute tiles (x, z pairs) at
 *  the active level, one undo step. */
int
Editor_Minimap_Paint(
    struct EditorUi* ui,
    const int* tiles_xz,
    int count,
    int dry_run,
    char* message,
    size_t message_size);

/** Place marker loc `loc_id` (-1: the chosen one) as a map icon at (x, z). */
int
Editor_Minimap_PlaceIcon(
    struct EditorUi* ui,
    int loc_id,
    int x,
    int z,
    int dry_run,
    char* message,
    size_t message_size);

/** The floor at (x, z) and what recolouring it reaches (the count of tiles
 *  in the loaded window); not `dry_run`: write the minimap colour `rgb`
 *  (0xRRGGBB; -1 the panel's "minimap colour" field) as the underlay's
 *  colour= or the overlay's blendcolour= in the world's copy of the record,
 *  one undo step. The tile count, or -1 refused. */
int
Editor_Minimap_Recolour(
    struct EditorUi* ui,
    int x,
    int z,
    int rgb,
    int dry_run,
    char* message,
    size_t message_size);

/** Scenery symbol: mapscene= of loc type `loc_id` (-1: the selected loc's)
 *  to `mapscene` (-1: none, "default"), the world's copy of the loc record,
 *  one undo step. The placements in the loaded window, or -1 refused. */
int
Editor_Minimap_SetMapscene(
    struct EditorUi* ui,
    int loc_id,
    int mapscene,
    int dry_run,
    char* message,
    size_t message_size);

/** New icon type: Copy to new of marker loc `from_loc` (-1: the chosen one)
 *  as `new_name`, its mapfunction= `element` (-1: the marker's own), which
 *  must be an existing mapelement (a new one cannot be made). 1 made, -1
 *  refused. */
int
Editor_Minimap_NewIconType(
    struct EditorUi* ui,
    int from_loc,
    const char* new_name,
    int element,
    char* message,
    size_t message_size);

#define EDITOR_MINIMAP_CHOICE_ROWS 32

/** The icon chooser as data (the agent's `minimap_icons`). */
struct Editor_MinimapChoice
{
    /** Marker loc types the catalog answered; queries still out. */
    int total;
    int pending;
    /** Those matching the find text, and the first rows of them. */
    int matched;
    int row_count;
    struct
    {
        int loc_id;
        int element;
        char name[48];
    } rows[EDITOR_MINIMAP_CHOICE_ROWS];
    /** The loc picked (and armed for Place icon), -1 none. */
    int picked;
};

/** The icon chooser: `find` (NULL keeps it) filters it; `index` >= 0 picks
 *  that matching row as the marker Place icon places and arms the tool. */
int
Editor_Minimap_ChooseIcon(
    struct EditorUi* ui,
    const char* find,
    int index,
    struct Editor_MinimapChoice* out);

/** Arm a tool (enum EditorMinimapTool); 0 without the panel. */
/** Press a toolbar button by name: follow, fit, centre, zoom_out, zoom_in,
 *  overlays (the drawn strip's own buttons, for the agent). 0 for no such
 *  button or no panel. */
int
Editor_Minimap_Toolbar(
    struct EditorUi* ui,
    const char* button);

int
Editor_Minimap_SetTool(
    struct EditorUi* ui,
    int tool);

/** Follow on (1), off (0) or toggled (-1), through the view state. */
int
Editor_Minimap_SetFollow(
    struct EditorUi* ui,
    int follow);

/** Zoom (> 0) and/or centre on an absolute tile. */
int
Editor_Minimap_SetView(
    struct EditorUi* ui,
    int zoom,
    int has_center,
    int center_x,
    int center_z);

/** HOOK for world map regeneration (a later package): square (map_x,
 *  map_z)'s world map was rebuilt, so its "not on world map" mark clears. */
void
Editor_Minimap_WorldMapRegenerated(
    struct EditorUi* ui,
    int map_x,
    int map_z);

/* ---- the Tile panel (edpanel_tile.c) -------------------------------------- */

/** "Why is this tile blocked" for the selected tile, else the one under the
 *  World view's pointer: levels, flags, contributing locs and the actions on
 *  them. App-bound (tile_inspect, tile_action). "tile" */
void
Editor_Tile_Register(struct EditorUi* ui);

/** The Tile panel's buttons, in Editor_Tile_Act's numbering (the first three
 *  are the App's inspector actions). */
enum
{
    EDITOR_TILE_ACT_TOGGLE_BLOCK = 0,
    EDITOR_TILE_ACT_SELECT_LOC = 1,
    EDITOR_TILE_ACT_OPEN_RECORD = 2,
    EDITOR_TILE_ACT_OPEN_CONFIG = 3,
};

/** Run one button on the tile the panel shows (the loc picked by
 *  Editor_Tile_Pick for the loc buttons). 1 done; `message` says what
 *  happened either way. */
int
Editor_Tile_Act(
    struct EditorUi* ui,
    int action,
    char* message,
    size_t message_size);

/** Pick contributor `index` of the shown tile for the loc buttons. */
int
Editor_Tile_Pick(
    struct EditorUi* ui,
    int index);


/* ---- Import chunk (edpanel_import.c; torirsmaped/torirs_maped_import.h) ------
 *
 * A rectangle of another world's map, feature by feature, into the open
 * world (design "Importing a chunk from another revconfig"). The editor
 * server plans it (REQ_IMPORT, OP_PLAN: counts and problems, nothing
 * changed) and applies a confirmed plan as one undo step (OP_APPLY). The
 * panel (Edit > Import chunk...), and the agent API's import_plan and
 * import_apply, all come through Editor_Import_Start; the answer arrives on
 * a ticket, never by waiting. "import" */

#include "torirsmaped/torirs_maped_import.h"

void
Editor_Import_Register(struct EditorUi* ui);

/** 1 when this window's editor server answers REQ_IMPORT
 *  (TORIRSMAPED_CAP_IMPORT); 0 with why not in `why` (may be NULL). */
int
Editor_Import_Available(
    struct EditorUi* ui,
    char* why,
    size_t why_size);

/** Bring the panel up (Edit > Import chunk...); 0 with the status line
 *  saying why when the server cannot import or there is no panel. */
int
Editor_Import_Show(struct EditorUi* ui);

/** Fill the panel's fields from `request` (source, rectangle, levels,
 *  offset, features, rules) and show it: what the agent's import_open does. */
int
Editor_Import_Fill(
    struct EditorUi* ui,
    const struct ToriRSMapEdImportRequest* request);

struct Editor_ImportResult
{
    /** Editor_Import_Start: 1 while the server is still to answer. */
    int pending;
    uint32_t serial;
    /** 1 when the answer's status is OK. */
    int ok;
    struct ToriRSMapEdImportAnswer answer;
};

/** Ask the server. 1 when answered at once (refused before asking: no
 *  server, an older server, nothing to ask); 0 when pending -- take it with
 *  Editor_Import_Take and `out->serial`. A newer Start drops an older one.
 *  `request->plan_hash` 0 on an APPLY takes the last plan's hash. */
int
Editor_Import_Start(
    struct EditorUi* ui,
    const struct ToriRSMapEdImportRequest* request,
    struct Editor_ImportResult* out);

/** 0 pending, 1 done (`out` filled), -1 dropped (a newer Start, the link
 *  failed: `out->answer.sentence` says). */
int
Editor_Import_Take(
    struct EditorUi* ui,
    uint32_t serial,
    struct Editor_ImportResult* out);

/** The Import chunk panel's rectangles for the world overlay while it is
 *  open (Editor_Areas_Overlay appends them): the destination, named, and the
 *  source when the offset moves it. Returns the count (0 or at most 2). */
int
Editor_Import_Overlay(
    struct EditorUi* ui,
    struct Editor_AreaOverlay* out,
    int max);

/** The hash of the last plan the panel holds (0 none). */
uint32_t
Editor_Import_LastPlanHash(struct EditorUi* ui);

#endif
