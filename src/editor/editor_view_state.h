#ifndef SRC_EDITOR_EDITOR_VIEW_STATE_H
#define SRC_EDITOR_EDITOR_VIEW_STATE_H

/**
 * The VIEW STATE every view of a session shares (design doc "Views: shared
 * state, levels and collision"): where the World camera looks, which level
 * is active, how levels and roofs are drawn, and which layers are shown. The
 * World view, every viewer window and (next) the minimap view read it; they
 * all draw the same place, the same level and the same roofs.
 *
 * ONE KEY. It crosses processes as one shared-state field,
 * TORIRSMAPED_STATE_VIEW_STATE (torirsmaped/torirs_maped_view.h), in the
 * EDITOR_VIEW_STATE_V_* layout below. The editor server stores it
 * last-writer-wins per Client group and replays it to a window that joins
 * (STATE_SYNC), so a late window starts where the others are.
 *
 * ONE WRITER PATH. Nothing assigns a field of a link's `state` directly:
 * every change -- a menu row, a hotkey, the Vis row, the agent API, the World
 * camera moving -- builds the state it wants and hands it to
 * EditorViewStateLink_Set. Set records what changed; EditorViewStateLink_Tick
 * (once a frame) publishes it. Focus and footprint move with the camera and
 * are published at most every EDITOR_VIEW_STATE_FOCUS_MS; any other change
 * goes out on the next tick. Facts from other windows come in through
 * EditorViewStateLink_OnFact.
 *
 * GROUPS. A session's views are one group by default (`grouped`). A viewer
 * window may leave it: its link then neither publishes nor adopts, and its
 * state is its own; rejoining adopts the group's latest state.
 *
 * WHO WRITES WHAT. The World view (the main window) writes focus and
 * footprint from its camera. Any window writes the rest. `follow` is the
 * minimap's (reserved: nothing reads it yet).
 *
 * The App reads the state through app_map_editor_view_state (the painter's
 * level mask and kind filter, the collision overlay); a viewer's toolbar
 * writes it through EditorView (editor_view.c). Pure C, no App: the test
 * drives links against an embedded server.
 */

#include <stdint.h>

struct Editor;

/** Level modes: which planes are drawn, relative to the active level. */
enum EditorViewLevelMode
{
    /** Every plane, 0..3 (roof mode still applies). */
    EDITOR_VIEW_LEVEL_ALL = 0,
    /** The active plane alone. */
    EDITOR_VIEW_LEVEL_ACTIVE_ONLY,
    /** Planes 0..active: the game's own cumulative view floor, which is what
     *  makes VIS_BELOW tiles read right. */
    EDITOR_VIEW_LEVEL_ACTIVE_AND_BELOW,
    /** Every plane under the client's roof rule (app_world_paint.c
     *  app_world_roof_check) with the focus tile standing in for the player,
     *  whatever the roof mode says. */
    EDITOR_VIEW_LEVEL_AS_IN_GAME,
    EDITOR_VIEW_LEVEL_MODE_COUNT
};

/** Roof modes: what caps the drawn planes from above. */
enum EditorViewRoofMode
{
    /** Nothing: roofs are drawn. */
    EDITOR_VIEW_ROOF_SHOWN = 0,
    /** Nothing above the active plane is drawn. */
    EDITOR_VIEW_ROOF_HIDDEN_ABOVE,
    /** The client's roof rule from the focus tile (see LEVEL_AS_IN_GAME). */
    EDITOR_VIEW_ROOF_AS_IN_GAME,
    EDITOR_VIEW_ROOF_MODE_COUNT
};

/**
 * Layer bits. The first seven are editor_view.h's EditorViewLayer, bit for
 * bit, so a viewer's Layers menu row is one bit here.
 *
 * COLLISION is the master switch ("Collision" in the Layers menu, Alt+C);
 * the COLL_* bits pick which collision layers draw while it is on. Each
 * names the collision_map.h flags it draws (editor_collision_view.h).
 */
enum EditorViewStateLayer
{
    EDITOR_VIEW_STATE_LAYER_TERRAIN = 1u << 0,
    EDITOR_VIEW_STATE_LAYER_LOCS = 1u << 1,
    EDITOR_VIEW_STATE_LAYER_NPCS = 1u << 2,
    EDITOR_VIEW_STATE_LAYER_OBJS = 1u << 3,
    EDITOR_VIEW_STATE_LAYER_COLLISION = 1u << 4,
    EDITOR_VIEW_STATE_LAYER_TILE_GRID = 1u << 5,
    /** 8x8-tile chunks (zones). The Layers menu calls it "Zone grid". */
    EDITOR_VIEW_STATE_LAYER_CHUNK_GRID = 1u << 6,
    /** Block walk, walls: COLL_FLAG_WALL_NORTH_WEST..COLL_FLAG_WALL_WEST. */
    EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS = 1u << 7,
    /** Block walk, locs: COLL_FLAG_LOC. */
    EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS = 1u << 8,
    /** Block walk, floor: COLL_FLAG_FLOOR (and ANTIMACRO, which nothing sets). */
    EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR = 1u << 9,
    /** Block projectile, walls: COLL_FLAG_WALL_*_PROJ. */
    EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS = 1u << 10,
    /** Block projectile, locs: COLL_FLAG_LOC_PROJ_BLOCKER. */
    EDITOR_VIEW_STATE_LAYER_COLL_PROJ_LOCS = 1u << 11,
    /** Block view: the projectile bits read through COLL_FLAG_SIGHT_BLOCKED_*.
     *  Not separate data. */
    EDITOR_VIEW_STATE_LAYER_COLL_SIGHT = 1u << 12,
    /** The map file's tile settings: block, link below, remove roof,
     *  visible below. */
    EDITOR_VIEW_STATE_LAYER_COLL_TILE_FLAGS = 1u << 13,
    /** RESERVED (debugger integration): zones a debugger holds. Nothing
     *  draws it yet. */
    EDITOR_VIEW_STATE_LAYER_HALTED_ZONES = 1u << 14,
    /** RESERVED (Submit): changes waiting on a halted zone. Nothing draws
     *  it yet. */
    EDITOR_VIEW_STATE_LAYER_WAITING_CHANGES = 1u << 15,
    /** X-ray: the collision layers drawn OVER the scene, as the 2D overlay,
     *  instead of depth-tested on the ground under a depth renderer (where
     *  locs, walls and roofs cover them). A mode of the layers, not a
     *  layer: not in COLL_ALL. */
    EDITOR_VIEW_STATE_LAYER_COLL_XRAY = 1u << 16,

    EDITOR_VIEW_STATE_LAYER_COLL_ALL = EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS
                                       | EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS
                                       | EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR
                                       | EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS
                                       | EDITOR_VIEW_STATE_LAYER_COLL_PROJ_LOCS
                                       | EDITOR_VIEW_STATE_LAYER_COLL_SIGHT
                                       | EDITOR_VIEW_STATE_LAYER_COLL_TILE_FLAGS,
    /** What a new session shows: the world, collision off but with the three
     *  walk layers picked for when it is turned on. */
    EDITOR_VIEW_STATE_LAYER_DEFAULT = EDITOR_VIEW_STATE_LAYER_TERRAIN | EDITOR_VIEW_STATE_LAYER_LOCS
                                      | EDITOR_VIEW_STATE_LAYER_NPCS | EDITOR_VIEW_STATE_LAYER_OBJS
                                      | EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS
                                      | EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS
                                      | EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR,
    /** Bits a layer row may name (the reserved two included). */
    EDITOR_VIEW_STATE_LAYER_KNOWN = (1u << 17) - 1,
    EDITOR_VIEW_STATE_LAYER_COUNT = 17,
};

/** The shared view state. Absolute world tiles and chunks throughout. */
struct EditorViewState
{
    /** The tile under the World camera's centre (the orbit point). */
    int32_t focus_x;
    int32_t focus_z;
    /** The chunks (8x8 tiles, absolute chunk coordinates = tile >> 3) the
     *  World camera's view covers, inclusive. x0 > x1 = none yet. */
    int32_t footprint_x0;
    int32_t footprint_z0;
    int32_t footprint_x1;
    int32_t footprint_z1;
    /** 0..3. Edits apply to it; the level and roof modes are relative to it. */
    int32_t active_level;
    /** enum EditorViewLevelMode. */
    int32_t level_mode;
    /** enum EditorViewRoofMode. */
    int32_t roof_mode;
    /** EDITOR_VIEW_STATE_LAYER_* bits. */
    uint32_t layers;
    /** RESERVED for the minimap view: 1 = it follows the World view, 0 = it
     *  leads. Carried, read by nothing yet. */
    int32_t follow;
};

/** The wire layout: TORIRSMAPED_STATE_VIEW_STATE's values, in order. */
enum
{
    /** EDITOR_VIEW_STATE_VERSION: a field of another layout is ignored. */
    EDITOR_VIEW_STATE_V_VERSION = 0,
    EDITOR_VIEW_STATE_V_FOCUS_X,
    EDITOR_VIEW_STATE_V_FOCUS_Z,
    EDITOR_VIEW_STATE_V_FOOT_X0,
    EDITOR_VIEW_STATE_V_FOOT_Z0,
    EDITOR_VIEW_STATE_V_FOOT_X1,
    EDITOR_VIEW_STATE_V_FOOT_Z1,
    EDITOR_VIEW_STATE_V_ACTIVE_LEVEL,
    EDITOR_VIEW_STATE_V_LEVEL_MODE,
    EDITOR_VIEW_STATE_V_ROOF_MODE,
    EDITOR_VIEW_STATE_V_LAYERS,
    EDITOR_VIEW_STATE_V_FOLLOW,
    /** The publishing link's token: a window ignores its own echo. */
    EDITOR_VIEW_STATE_V_WRITER,
    EDITOR_VIEW_STATE_VALUES,

    EDITOR_VIEW_STATE_VERSION = 1,
    /** Focus/footprint publish at most this often while the camera moves. */
    EDITOR_VIEW_STATE_FOCUS_MS = 250,
};

/** The state a new session starts with: focus 0,0, no footprint, level 0,
 *  every level, roofs shown, EDITOR_VIEW_STATE_LAYER_DEFAULT, follow on. */
void
EditorViewState_Default(struct EditorViewState* out);

/** Into EDITOR_VIEW_STATE_VALUES values, `writer` the publishing link's
 *  token. */
void
EditorViewState_Encode(
    const struct EditorViewState* state,
    int32_t writer,
    int32_t* out_values);

/** 1 and `out` (and `*out_writer` when not NULL) when `values` are a state of
 *  this version with every field in range; 0 otherwise -- a field from a
 *  remote peer is an answer, not an assert. */
int
EditorViewState_Decode(
    const int32_t* values,
    int count,
    struct EditorViewState* out,
    int32_t* out_writer);

/** 1 when every field is equal. */
int
EditorViewState_Equal(
    const struct EditorViewState* a,
    const struct EditorViewState* b);

/**
 * The painter level mask (bit n = plane n) the state draws.
 *
 * `game_top` is the client's roof rule evaluated at the focus tile on the
 * active level (0..3; 3 = no roof over it), which the App computes
 * (app_map_editor_view_roof_top); it is read only by LEVEL_AS_IN_GAME and
 * ROOF_AS_IN_GAME. The level mode picks planes; the roof mode then removes
 * every plane above its cap. Never 0: the active plane is always drawn.
 */
uint8_t
EditorViewState_LevelMask(
    const struct EditorViewState* state,
    int game_top);

/** The top plane the roof mode allows (3 = none removed), the same rule
 *  LevelMask applies. */
int
EditorViewState_RoofTop(
    const struct EditorViewState* state,
    int game_top);

/** Short names, for the status line, the agent API and the menus. */
const char*
EditorViewState_LevelModeName(int mode);
const char*
EditorViewState_RoofModeName(int mode);
/** Bit `index` (0..EDITOR_VIEW_STATE_LAYER_COUNT-1)'s name, "" past the end. */
const char*
EditorViewState_LayerName(int index);
/** The bit a name names ("locs", "coll_walk_walls", ...), 0 when none. */
uint32_t
EditorViewState_LayerByName(const char* name);
/** The mode a name names, -1 when none. */
int
EditorViewState_LevelModeByName(const char* name);
int
EditorViewState_RoofModeByName(const char* name);

/* ---- the link: one per session (struct Editor::view_state) -------------- */

struct EditorViewStateLink
{
    int initialised;
    /** What this window draws. Written ONLY by EditorViewStateLink_Set and
     *  by a fact from the group. */
    struct EditorViewState state;
    /** In the session's group (default 1). */
    int grouped;
    /** The group's latest state, heard while out of it, for rejoining. */
    struct EditorViewState group_state;
    int group_state_valid;
    /** Random per link, so a window ignores its own echo. */
    int32_t token;
    /** Changed since the last publish: a field other than focus/footprint,
     *  or only focus/footprint. */
    int dirty_now;
    int dirty_focus;
    int64_t published_ms;
    /** Bumps on every change to `state`, local or from the group: readers
     *  that cache something derived (a toolbar's checks) compare it. */
    uint32_t serial;
    /** Publishes made, facts adopted: for the agent API and the tests. */
    uint32_t publishes;
    uint32_t adopted;
};

/** Defaults, grouped, a token drawn from `seed` (any number that differs
 *  between windows: a pid, a clock). */
void
EditorViewStateLink_Init(
    struct EditorViewStateLink* link,
    uint32_t seed);

/** THE writer: make `next` the state. Returns 1 when anything changed. */
int
EditorViewStateLink_Set(
    struct EditorViewStateLink* link,
    const struct EditorViewState* next);

/** Per frame: publish what Set recorded through `editor`'s Client, when
 *  grouped and the throttle allows. Returns 1 when it published. */
int
EditorViewStateLink_Tick(
    struct EditorViewStateLink* link,
    struct Editor* editor,
    int64_t now_ms);

/** A STATE fact. Returns 1 when `key` was the view state (consumed), 0 for
 *  any other key. Adopts it when grouped and it is not this link's echo. */
int
EditorViewStateLink_OnFact(
    struct EditorViewStateLink* link,
    uint32_t key,
    const int32_t* values,
    int count);

/** Leave (0) or rejoin (1) the group. Rejoining adopts the group's latest
 *  state when one was heard, else publishes this window's. */
void
EditorViewStateLink_SetGrouped(
    struct EditorViewStateLink* link,
    int grouped);

#endif
