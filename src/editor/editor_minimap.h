#ifndef SRC_EDITOR_EDITOR_MINIMAP_H
#define SRC_EDITOR_EDITOR_MINIMAP_H

/**
 * The Minimap view's model (design doc "The minimap view"), App-free so
 * test-editor-minimap drives it alone: where the well looks, how a well
 * point maps to a tile and back, Follow, and the sentence each edit states
 * BEFORE it writes (its kind and its reach).
 *
 * WHAT IT DRAWS. The client's own minimap of the loaded window at the view
 * state's active level (app/app_world_load.c app_minimap_bake_level, the bake
 * the game's minimap uses, run without a player), one picture per 64-tile
 * block, north up, 4 px a tile in the picture and `zoom` well px a tile on
 * screen. A picture's row r is tile z0 + 63 - r / 4: the bake puts tile z's
 * top row at (height - z) * 4, so rows grow south.
 *
 * LEVELS AND ROOFS. The client's minimap is one plane: the player's level,
 * with VisBelow holes showing the plane under them and a link-below bridge's
 * deck pulled down onto the plane it is walked on (minimap_push_down_tiles).
 * Roofs never draw on it -- a roof is a loc model, and the bake plots only
 * floors, wall lines and mapscene symbols. So the view state's level mode and
 * roof mode change nothing here: the view bakes the ACTIVE level as the
 * client bakes the player's, and says so in its status row.
 *
 * WHO OWNS FOCUS. The World view writes focus and footprint from its camera
 * every frame. The minimap writes focus only when the user leads with it (a
 * click or a drag in Look, or minimap_click): it hands the tile to
 * EditorViewStateLink_Set, and the World view moves its camera to any focus
 * it did not write itself (app_mapeditor_overlay.c app_map_editor_view_frame),
 * so a viewer window's minimap, whose state arrives through the relay, moves
 * the main window's camera too. With Follow on the well scrolls to keep the
 * footprint in view; off, it stays where it was put.
 */

#include <stddef.h>
#include <stdint.h>

enum
{
    /** Tiles a picture covers a side (a map square). */
    EDITOR_MINIMAP_BLOCK = 64,
    /** A picture's side, px: the bake's 4 px a tile. */
    EDITOR_MINIMAP_BLOCK_PX = EDITOR_MINIMAP_BLOCK * 4,
    /** Pictures at most: a 4x4-square window with a margin either side. */
    EDITOR_MINIMAP_BLOCKS_MAX = 36,
    /** Well px a tile. The bake is 4 px a tile (the client's own minimap
     *  scale), so the zooms are whole multiples of it -- 1x, 2x .. 8x -- and
     *  a picture is drawn nearest-neighbour at an integer scale: a 1-px wall
     *  line stays a crisp line. Below 1x the scaling dropped every other
     *  source pixel and the walls read as dotted lines. */
    EDITOR_MINIMAP_PX_PER_TILE = 4,
    EDITOR_MINIMAP_ZOOM_MIN = EDITOR_MINIMAP_PX_PER_TILE,
    EDITOR_MINIMAP_ZOOM_MAX = 8 * EDITOR_MINIMAP_PX_PER_TILE,
    EDITOR_MINIMAP_ZOOM_DEFAULT = EDITOR_MINIMAP_PX_PER_TILE,
    /** Tiles of margin Follow keeps between the footprint and the well's edge. */
    EDITOR_MINIMAP_FOLLOW_MARGIN = 2,
    /** Room for a reach sentence. */
    EDITOR_MINIMAP_TEXT_MAX = 240,
};

/** What a press in the well does. */
enum EditorMinimapTool
{
    /** Move the World camera's focus there (a drag keeps moving it). */
    EDITOR_MINIMAP_TOOL_LOOK = 0,
    /** Paint the Palette's floor picks onto the tiles pressed or dragged over. */
    EDITOR_MINIMAP_TOOL_PAINT,
    /** Place the chosen map icon's marker loc (shape 22) on the tile. */
    EDITOR_MINIMAP_TOOL_ICON,
    /** Read the floor under the pointer and what recolouring it reaches. */
    EDITOR_MINIMAP_TOOL_RECOLOUR,
    EDITOR_MINIMAP_TOOL_COUNT
};

/** Where the well looks. Absolute tiles, continuous (tile x covers
 *  [x, x + 1)); north up. */
struct EditorMinimapView
{
    double center_x;
    double center_z;
    int zoom;
    int well_w;
    int well_h;
};

/** Well px of the NW corner of tile (x, z). */
void
EditorMinimap_TileToWell(
    const struct EditorMinimapView* view,
    int tile_x,
    int tile_z,
    int* out_x,
    int* out_y);

/** The tile under well px (x, y). */
void
EditorMinimap_WellToTile(
    const struct EditorMinimapView* view,
    int x,
    int y,
    int* out_tile_x,
    int* out_tile_z);

/** Zoom to `zoom` (clamped) keeping the tile under well px (x, y) there. */
void
EditorMinimap_ZoomAbout(
    struct EditorMinimapView* view,
    int x,
    int y,
    int zoom);

/** Pan by well px (the content follows the pointer). */
void
EditorMinimap_Pan(
    struct EditorMinimapView* view,
    int dx,
    int dy);

/** Keep the picture of the loaded window [base, base + size) filling the
 *  well: along an axis where it is wider than the well the view stays inside
 *  it (no black past its edge); where it is narrower it is centred. */
void
EditorMinimap_Clamp(
    struct EditorMinimapView* view,
    int base_x,
    int base_z,
    int size);

/** The zoom `steps` whole scales (1x = EDITOR_MINIMAP_PX_PER_TILE px a
 *  tile) from the current one, about well px (x, y), clamped. */
void
EditorMinimap_ZoomStep(
    struct EditorMinimapView* view,
    int x,
    int y,
    int steps);

/** Fit: the largest whole scale at which the loaded window fits the well,
 *  centred on it; when even 1x does not fit, 1x centred on the focus. */
void
EditorMinimap_Fit(
    struct EditorMinimapView* view,
    int base_x,
    int base_z,
    int size,
    int focus_x,
    int focus_z);

/** A trackpad scroll's exact deltas (1/256 well px, the content following
 *  the fingers) carried between events, so slow fingers still pan. */
struct EditorMinimapScroll
{
    int rem_x;
    int rem_y;
    /** A pinch's ratio since the last whole step. */
    double pinch;
};

/** Pan by a scroll's exact deltas (the chrome's GRAPH_SCROLL convention: +dx
 *  scroll right = content left, +dy scroll up = content down); the part
 *  pixel is kept for the next.
 *  1 when the view moved. */
int
EditorMinimap_ScrollPan(
    struct EditorMinimapView* view,
    struct EditorMinimapScroll* scroll,
    int dx_256,
    int dy_256);

/** A pinch of `ratio` (> 1 apart): the whole zoom steps it makes now (a
 *  step per 1.25x, the chrome's ctrl+wheel notch), the rest carried. */
int
EditorMinimap_PinchSteps(
    struct EditorMinimapScroll* scroll,
    double ratio);

/**
 * Follow: when the footprint (absolute CHUNKS, inclusive; x0 > x1 = none)
 * is not inside the well with EDITOR_MINIMAP_FOLLOW_MARGIN tiles to spare,
 * centre on the focus tile. Returns 1 when the view moved.
 */
int
EditorMinimap_Follow(
    struct EditorMinimapView* view,
    int focus_x,
    int focus_z,
    int foot_x0,
    int foot_z0,
    int foot_x1,
    int foot_z1);

/** The tool's name ("look", "paint", "icon", "recolour"), "" past the end. */
const char*
EditorMinimap_ToolName(int tool);
/** The tool a name names, -1 when none. */
int
EditorMinimap_ToolByName(const char* name);

/** Why every edit is refused on a labelled revision `label`, with the
 *  "New from..." hint the other refusals give. */
void
EditorMinimap_LabelledText(
    const char* label,
    char* out,
    size_t out_size);

/** Paint floor: kind and reach, before it writes. */
void
EditorMinimap_PaintText(
    int underlay_id,
    int overlay_id,
    int overlay_none,
    int tiles,
    char* out,
    size_t out_size);

/** Place icon: kind and reach. */
void
EditorMinimap_IconText(
    int loc_id,
    int element,
    int tile_x,
    int tile_z,
    int level,
    char* out,
    size_t out_size);

/** Recolour floor: kind, the file it writes and its reach (`tiles_here`
 *  tiles of the loaded window use it; `tiles_world` of the whole world, -1
 *  when that was not counted). */
void
EditorMinimap_RecolourText(
    int is_overlay,
    int id,
    const char* world,
    int tiles_here,
    int tiles_world,
    char* out,
    size_t out_size);

#endif
