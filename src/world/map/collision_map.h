#ifndef COLLISION_MAP_H
#define COLLISION_MAP_H

#include <assert.h>
#include <stdbool.h>

/* Match clientts/src/dash3d/CollisionConstants and CollisionFlag */
#define COLLISION_SIZE 104
#define COLLISION_LEVELS 4

/*
 * Width of the BFS search window, in tiles — rsmod / LostCity
 * `PathFinder.DEFAULT_SEARCH_MAP_SIZE`. The flood is centred on the mover and
 * clamped to this box, which is what stops a route from being a function of how
 * big the loaded scene happens to be. A map narrower than the window (this
 * client's 104-tile scene) is covered whole, so the two agree until the scene
 * grows.
 *
 * A fresh map's window is 0 — "the whole map" — because that is what the 2004
 * client does: its BFS is over the resident scene and has no window of its own.
 * Whoever owns the map states the window it routes under
 * (`collision_map_set_route_window`); the mock server takes it from the era
 * table's `route_window_tiles`, which is this constant for the modern eras.
 */
#define COLLISION_ROUTE_WINDOW 128

/* CollisionFlag equivalents (CollisionFlag.ts) */
#define COLL_FLAG_OPEN 0x0
#define COLL_FLAG_WALL_NORTH_WEST 0x1
#define COLL_FLAG_WALL_NORTH 0x2
#define COLL_FLAG_WALL_NORTH_EAST 0x4
#define COLL_FLAG_WALL_EAST 0x8
#define COLL_FLAG_WALL_SOUTH_EAST 0x10
#define COLL_FLAG_WALL_SOUTH 0x20
#define COLL_FLAG_WALL_SOUTH_WEST 0x40
#define COLL_FLAG_WALL_WEST 0x80

#define COLL_FLAG_LOC 0x100
#define COLL_FLAG_WALL_NORTH_WEST_PROJ 0x200
#define COLL_FLAG_WALL_NORTH_PROJ 0x400
#define COLL_FLAG_WALL_NORTH_EAST_PROJ 0x800
#define COLL_FLAG_WALL_EAST_PROJ 0x1000
#define COLL_FLAG_WALL_SOUTH_EAST_PROJ 0x2000
#define COLL_FLAG_WALL_SOUTH_PROJ 0x4000
#define COLL_FLAG_WALL_SOUTH_WEST_PROJ 0x8000
#define COLL_FLAG_WALL_WEST_PROJ 0x10000
#define COLL_FLAG_LOC_PROJ_BLOCKER 0x20000

#define COLL_FLAG_ANTIMACRO 0x80000
#define COLL_FLAG_FLOOR 0x200000

#define COLL_FLAG_BOUNDS 0xffffff

// CollisionFlag.FLOOR | CollisionFlag.ANTIMACRO
#define COLL_FLAG_FLOOR_BLOCKED 0x280000
// CollisionFlag.LOC | CollisionFlag.FLOOR_BLOCKED
#define COLL_FLAG_WALK_BLOCKED 0x280100

/* Blocked walk flags (combination flags used by BFS) */
// CollisionFlag.WALL_NORTH | CollisionFlag.WALK_BLOCKED
#define COLL_FLAG_BLOCK_SOUTH 0x280102
// CollisionFlag.WALL_EAST | CollisionFlag.WALK_BLOCKED
#define COLL_FLAG_BLOCK_WEST 0x280108
// CollisionFlag.WALL_NORTH | CollisionFlag.WALL_NORTH_EAST | CollisionFlag.BLOCK_WEST
#define COLL_FLAG_BLOCK_SOUTH_WEST 0x28010E
// CollisionFlag.WALL_SOUTH | CollisionFlag.WALK_BLOCKED
#define COLL_FLAG_BLOCK_NORTH 0x280120
// CollisionFlag.WALL_EAST | CollisionFlag.WALL_SOUTH_EAST | CollisionFlag.BLOCK_NORTH
#define COLL_FLAG_BLOCK_NORTH_WEST 0x280138
#define COLL_FLAG_BLOCK_EAST 0x280180

// CollisionFlag.WALL_NORTH_WEST | CollisionFlag.WALL_NORTH | CollisionFlag.BLOCK_EAST
#define COLL_FLAG_BLOCK_SOUTH_EAST 0x280183
// CollisionFlag.WALL_SOUTH | CollisionFlag.WALL_SOUTH_WEST | CollisionFlag.BLOCK_EAST
#define COLL_FLAG_BLOCK_NORTH_EAST 0x2801E0

/* Size-2 / size-N edge composites (rsmod BLOCK_NORTH_AND_SOUTH_* family),
 * computed against this repo's 0x280000 FLOOR_BLOCKED base — not rsmod's
 * 0x240000. See docs/archive/2026-08/OSRS_PATHING_LOS.md §1.5. */
#define COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST 0x28013E
#define COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST 0x2801E3
#define COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST 0x28018F
#define COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST 0x2801F8

/*
 * Line-of-sight directional masks (rsmod Line.SIGHT_BLOCKED_*).
 * LOC_PROJ_BLOCKER | WALL_*_PROJ — identical below bit 18 in both layouts.
 */
#define COLL_FLAG_SIGHT_BLOCKED_NORTH 0x20400
#define COLL_FLAG_SIGHT_BLOCKED_EAST 0x21000
#define COLL_FLAG_SIGHT_BLOCKED_SOUTH 0x24000
#define COLL_FLAG_SIGHT_BLOCKED_WEST 0x30000

/*
 * Server-runtime occupancy flags. Bits 24+ so COLL_FLAG_BOUNDS (0xffffff)
 * never swallows them, and so they stay clear of every cache-derived bit
 * (0..23). Numbering deliberately does NOT match rsmod: rsmod's NPC_OCC is
 * 0x80000, which is this client's ANTIMACRO bit. See docs/archive/2026-08/OSRS_PATHING_LOS.md.
 */
#define COLL_FLAG_NPC_OCC 0x1000000
#define COLL_FLAG_PLAYER_OCC 0x2000000
#define COLL_FLAG_BLOCK_NPC_AND_PLAYERS 0x4000000
#define COLL_FLAG_PROJ_BLOCK_ENTITY 0x8000000

/*
 * "This tile is under a roof" — rsmod `CollisionFlag.ROOF`, and the only input
 * the INDOORS / OUTDOORS move restrictions have. Stamped from the map square's
 * own REMOVE_ROOF tile setting, which is what the reference reads too
 * (LostCity GameMap: `if (land & REMOVE_ROOFS) changeRoofCollision(...)`).
 *
 * Bit 28 rather than rsmod's 0x80000000: bit 31 is the sign bit of the `int`
 * these flags live in, and nothing else needs the top nibble.
 */
#define COLL_FLAG_ROOF 0x10000000

/*
 * The route-blocker tier (rsmod's nine `WALL_*_ROUTE_BLOCKER` / `LOC_ROUTE_BLOCKER`
 * bits at 0x400000..0x40000000) is deliberately absent, and not merely deferred:
 * the reference deleted it. LostCity's own note where those bits used to be —
 * "the route-blocker subsystem was removed (it only ever fed
 * CollisionType.LINE_OF_SIGHT, was never written — changeLocCollision hardcoded
 * false — and is reclaimed for player-occupancy collision)". LINE_OF_SIGHT is
 * implemented here the way the reference implements it, by shifting the wall/loc
 * bits into their projectile twins (COLL_TYPE_LINE_OF_SIGHT below), so there is
 * nothing left for the tier to carry.
 */

/*
 * Which move restriction a mover walks under — rsmod `CollisionType`, chosen
 * from an NPC's `moverestrict` (LostCity `PathingEntity.getCollisionStrategy`).
 * Players are always NORMAL. `nomove` is not a value here: it means "does not
 * move at all", which the caller answers by not stepping.
 */
enum CollisionType
{
    /** Blocked by everything the mask names. Every player, and most NPCs. */
    COLL_TYPE_NORMAL = 0,
    /** moverestrict=blocked: may walk ONLY on tiles the map blocks, and FLOOR
     *  stops counting as a blocker. Lava, water, the inside of walls. */
    COLL_TYPE_BLOCKED = 1,
    /** moverestrict=indoors: normal blocking, and the tile must be roofed. */
    COLL_TYPE_INDOORS = 2,
    /** moverestrict=outdoors: normal blocking, and the tile must NOT be roofed. */
    COLL_TYPE_OUTDOORS = 3,
    /** moverestrict=blocked_normal: walks wherever a projectile could fly —
     *  the wall/loc bits of the mask are read as their PROJ twins (<< 9). */
    COLL_TYPE_LINE_OF_SIGHT = 4,
};

/*
 * rsmod `CollisionStrategy.canMove`: is `tile_flag` passable for a mover of
 * `coll_type` against the blocker mask `block_flag`? Exposed because the step
 * validator, the flood and the naive walk must all ask it the same way.
 */
int
collision_can_move(
    int coll_type,
    int tile_flag,
    int block_flag);

/* LocAngle: 0=WEST, 1=NORTH, 2=EAST, 3=SOUTH (clientts LocAngle) */
enum CollisionLocAngle
{
    COLL_ANGLE_WEST = 0,
    COLL_ANGLE_NORTH = 1,
    COLL_ANGLE_EAST = 2,
    COLL_ANGLE_SOUTH = 3
};

struct ToriMem_Group;

struct CollisionMap
{
    struct ToriMem_Group* mem; /* where this map and its flags live */
    int* flags;
    int size_x;
    int size_z;
    /** BFS window width in tiles, centred on the mover. 0 (the constructor's
     *  value) = the whole map; set with collision_map_set_route_window. */
    int route_window;
};

/** A map whose flags, and the struct, live in `group` (the scene's for the
 *  client's world, the server world's for the server's, ...); the map
 *  remembers it, so collision_map_free needs no group. */
struct CollisionMap*
collision_map_new(
    struct ToriMem_Group* group,
    int size_x,
    int size_z);

void
collision_map_free(struct CollisionMap* cm);

void
collision_map_reset(struct CollisionMap* cm);

/*
 * Resize the BFS window (tiles, centred on the mover; 0 = the whole map).
 *
 * The window is a property of the *router*, not of the loaded scene, which is
 * the whole reason it is stated separately: rsmod floods 128x128 around the
 * mover whatever its map holds, and reading the scene's own size instead makes
 * the route silently depend on how much terrain happens to be resident.
 */
void
collision_map_set_route_window(
    struct CollisionMap* cm,
    int window);

/** Roof presence for the INDOORS / OUTDOORS restrictions (COLL_FLAG_ROOF). */
void
collision_map_change_roof(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int add);

void
collision_map_add_floor(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z);

/*
 * Flood one tile: erase the map-derived collision on it and leave open water.
 *
 * Deliberately not `collision_map_add_floor`, which ORs COLL_FLAG_FLOOR in and
 * leaves whatever is already there. FLOOR present *and* LOC present is blocked
 * for every mover, so a "water" tile stamped over a fence still refuses a hull
 * — the difference between "there is water here" and "there is only water
 * here". Only COLL_FLAG_BOUNDS (bits 0..23, everything the scene build put
 * down) is cleared; the runtime occupancy bits above it are the server's own
 * add/remove bookkeeping and clobbering them would strand an npc's square.
 */
void
collision_map_set_water(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z);

void
collision_map_add_loc(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size_x,
    int size_z,
    enum CollisionLocAngle angle,
    int blockrange);

void
collision_map_add_wall(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int shape,
    enum CollisionLocAngle angle,
    int blockrange);

/* Del inverses of the add_* functions (Client-TS CollisionMap.delFloor/delLoc/
 * delWall): clear exactly the flags the matching add would set (&= ~flags). Used
 * when a zone LOC packet removes/replaces a loc at runtime. Like the reference,
 * these are unconditional clears — a shared tile can lose collision it still
 * needs, which authentic clients accept. */
void
collision_map_del_floor(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z);

void
collision_map_del_loc(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size_x,
    int size_z,
    enum CollisionLocAngle angle,
    int blockrange);

void
collision_map_del_wall(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int shape,
    enum CollisionLocAngle angle,
    int blockrange);

/* BFS pathfinding: fill path_x, path_z with up to max_path steps from (src_x,src_z) to
 * (dst_x,dst_z). Returns number of steps (excluding start); -1 if no path. path[0] = first step
 * toward dest. */
int
collision_map_bfs_path(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int* path_x,
    int* path_z,
    int max_path);

/*
 * "Could not reach it — walk as close as possible." The mechanism, in terms of
 * which the named models of enum ToriRS_NearestModel are expressed.
 *
 * Every model floods first and ranks only tiles the flood already reached, so
 * one is a box radius plus a ranking rule. `range = 0` disables the fallback
 * entirely. Do not hand-roll these three numbers at a call site: name a model
 * and call collision_nearest_opts_from_model, so "which reference is this" has
 * one answer per call rather than one per literal.
 */
struct CollisionNearestOpts
{
    /** Box radius around the destination. 0 = no fallback. */
    int range;
    /** Upper bound on the flooded step count of a candidate. Every reference
     *  uses 100; 0 is read as 100. */
    int max_dist;
    /** 0 = lowest step count wins (Client-TS's 3x3 ring). 1 = lowest squared
     *  distance to the loc_width x loc_length rect at the destination, ties
     *  broken by step count (the official / rsmod 21x21 search). */
    int rank_by_rect_distance;
    /**
     * Last resort when the box above holds no flooded tile at all: rank the
     * WHOLE flood by squared distance to the destination and walk to the
     * closest tile it reached. Deliberately NOT a reference behaviour — every
     * reference bounds the search by `range` and drops a click further out
     * than that (the void ringing the Inferno arena, the far bank of a wide
     * river). Set from ToriRS_Features.ground_click_nearest_unbounded, which
     * is where the reasoning lives. Ranking is always by distance here: step
     * count over an unbounded set would just pick a neighbouring tile.
     */
    int unbounded;
};

/**
 * Fill `out` from an enum ToriRS_NearestModel value (int, so this header stays
 * free of features.h). THE place the numeric encoding of each model lives.
 *
 * An unrecognised model is the classic ring, not a crash — the field reaches
 * here from a manifest key and an era table, and a boot that mistypes one
 * should path like 2004 rather than not path at all.
 */
void
collision_nearest_opts_from_model(int nearest_model, struct CollisionNearestOpts* out);

/* Reference Client.tryMove route (ground/minimap clicks): BFS from src to
 * dst, then backtrace recording only direction changes. route[0] = the
 * destination, ascending toward the source (the source tile is never
 * stored) — the layout the MOVE_* packets are built from.
 *
 * `nearest` is the unreachable fallback, built with
 * collision_nearest_opts_from_model from the era's ground_click_nearest_model.
 * NULL (or range 0) means an unreachable destination is simply no route;
 * otherwise the route ends on the chosen fallback tile and *out_used_nearest
 * reports that it did.
 *
 * Returns the number of route entries (>= 1; src == dst yields 1), or -1
 * when no route exists / the route overflows max_route. */
int
collision_map_try_route(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionNearestOpts const* nearest,
    int* route_x,
    int* route_z,
    int max_route,
    int* out_used_nearest);

/*
 * rsmod / LostCity ReachStrategy.exitStrategy — which arrival geometry a
 * placed loc shape uses. The modern era fills CollisionApproach from this;
 * the legacy era keeps Client-TS's shape+1 packing under LEGACY_SHAPE.
 *
 * See docs/archive/2026-08/OSRS_PATHING_LOS.md §2.4.
 */
enum CollisionExitStrategy
{
    COLL_EXIT_NONE = 0,
    COLL_EXIT_WALL,
    COLL_EXIT_WALL_DECOR,
    COLL_EXIT_RECTANGLE,
    COLL_EXIT_RECTANGLE_EXCLUSIVE,
};

/**
 * Map a placed loc shape (or the entity sentinels -1 / -2) to an exit strategy.
 * Matches rsmod ReachStrategy.exitStrategy / LostCity ReachStrategy.exitStrategy
 * byte for byte.
 */
int
collision_exit_strategy(int loc_shape);

/*
 * Which arrival rule the flood applies. Selected per boot by the era feature
 * table (src/features/features.h) — LEGACY_SHAPE for lostcity, the
 * shape-keyed WALL / WALL_DECOR / RECT_* family for osrs.
 */
enum CollisionApproachKind
{
    /** The destination tile and nothing else (a ground click, or the
     *  reference's exact-tile obj attempt). Also what a NULL approach means. */
    COLL_APPROACH_EXACT = 0,
    /** Client-TS CollisionMap.testWall / testWDecor / testLoc, keyed off the
     *  loc's placed shape+angle, with forceapproach vetoing sides. Uses the
     *  Client-TS `shape + 1` packing in loc_shape. */
    COLL_APPROACH_LEGACY_SHAPE,
    /** rsmod reachWall — actual RSCACHE shape 0–3 / 9 + angle. */
    COLL_APPROACH_WALL,
    /** rsmod reachWallDeco — actual RSCACHE shape 4–8 + angle. */
    COLL_APPROACH_WALL_DECOR,
    /** rsmod reachRectangle adjacency half: flush cardinal side with axis
     *  overlap (never a diagonal), source-tile wall bit, blocked_sides
     *  veto. Overlap is accepted only when allow_overlap is set — for
     *  exitStrategy RECTANGLE the filler sets allow_overlap so
     *  intersects-OR-adjacent matches reachRectangle. */
    COLL_APPROACH_RECT_ADJACENT,
    /** Stand anywhere on the rect (non-clipping floor decor helper). */
    COLL_APPROACH_RECT_INSIDE,
    /** Never on the rect, else Chebyshev distance from the rect <= range. */
    COLL_APPROACH_RECT_WITHIN_RANGE,
    /** rsmod reachExclusiveRectangle (shape -2, NPCs/players): adjacent and
     *  must NOT overlap. */
    COLL_APPROACH_RECT_EXCLUSIVE,
};

/*
 * Loc/obj/npc approach descriptor for op-clicks. The flood arrives on any tile
 * satisfying this test, not just the exact destination.
 *
 * `kind` picks the rule; the fields below are read per kind:
 *   EXACT             — nothing.
 *   LEGACY_SHAPE      — loc_width/loc_length + forceapproach for a sized loc
 *                       (testLoc); loc_shape (= RSCACHE shape + 1) + loc_angle
 *                       for a wall / wall-decor. A loc_shape of 0 means "no
 *                       wall test".
 *   WALL / WALL_DECOR — loc_shape (actual RSCACHE shape) + loc_angle.
 *   RECT_ADJACENT     — loc_width/loc_length, allow_overlap, blocked_sides.
 *   RECT_INSIDE       — loc_width/loc_length.
 *   RECT_WITHIN_RANGE — loc_width/loc_length, range.
 *   RECT_EXCLUSIVE    — loc_width/loc_length, blocked_sides (allow_overlap
 *                       ignored; overlap always refuses).
 *
 * `mover_size` is the footprint of the thing being routed (1 for the local
 * player) and is honoured by the RECT_* kinds; WALL / WALL_DECOR / LEGACY
 * ignore it the way the size-1 references do.
 */
struct CollisionApproach
{
    int kind; /* enum CollisionApproachKind */
    int loc_width;
    int loc_length;
    int loc_angle;
    int loc_shape;
    int forceapproach;
    int mover_size;
    int allow_overlap;
    int blocked_sides; /* DirectionFlag / BlockAccessFlag bits (1 N, 2 E, 4 S, 8 W) */
    int range;
};

/**
 * Fill `out` from a placed loc's shape / angle / size / forceapproach under
 * the modern (shape-keyed) model. `forceapproach` must already be rotated
 * into the placed frame. Entity targets use shape -2.
 */
void
collision_approach_from_shape(
    int loc_shape,
    int loc_angle,
    int width,
    int length,
    int forceapproach_rotated,
    int mover_size,
    struct CollisionApproach* out);

/* Same backtrace/route layout as collision_map_try_route, but arrival is decided
 * by `approach`. route[0] is the arrival tile (which may be adjacent to the loc,
 * not the loc tile), ascending toward the source; the source tile is never
 * stored. Returns route length (>= 1; already-adjacent yields 1 so the caller
 * still emits a zero-delta MOVE_OPCLICK), or -1 when unreachable / the route
 * overflows.
 *
 * `nearest` is the unreachable fallback. Pass NULL (or range 0) for the
 * Client-TS behaviour, which has none for interaction clicks; pass the XRSPS
 * alternative-route settings under the modern era. *out_used_nearest, when
 * non-NULL, reports whether the route ends on a fallback tile. */
int
collision_map_try_route_op(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int* route_x,
    int* route_z,
    int max_route,
    int* out_used_nearest);

/*
 * Same flood and arrival as collision_map_try_route_op, but emits every tile in
 * walk order (path[0] = first step from the source toward the arrival), not only
 * direction-change waypoints. Truncation keeps the source end — a long path
 * still starts adjacent to the mover. Returns the number of steps (excluding
 * the source), 0 when already arrived, or -1 when unreachable.
 *
 * *out_used_nearest, when non-NULL, reports whether arrival used the nearest
 * fallback. *out_arrive_x / *out_arrive_z, when non-NULL, receive the arrival
 * tile (which may differ from dst when the fallback fired).
 */
int
collision_map_route_tiles(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_used_nearest,
    int* out_arrive_x,
    int* out_arrive_z);

/*
 * collision_map_route_tiles that also refuses to enter, or cut a diagonal
 * past, any tile carrying a bit of `enter_block` -- the occupancy the mover's
 * own step refuses (a player's: COLL_FLAG_BLOCK_NPC_AND_PLAYERS). 0 is
 * collision_map_route_tiles exactly.
 */
int
collision_map_route_tiles_blocked(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int enter_block,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_used_nearest,
    int* out_arrive_x,
    int* out_arrive_z);

/*
 * collision_map_route_tiles for a mover `mover_size` tiles square: the flood's
 * steps are rsmod StepValidator.canTravel over the whole footprint
 * (collision_map_can_travel_typed with the mover's own `extra_flag` and
 * `coll_type` -- the same test its steps make, occupancy included), so the
 * route goes AROUND what a big npc does not fit past, and every tile is the
 * footprint's south-west corner. A mover of size 1 floods the 2004 client's
 * per-direction test exactly as collision_map_route_tiles does; `extra_flag`
 * and `coll_type` apply to sizes above 1. Arrival is `approach`, whose own
 * mover_size must agree. No nearest fallback: -1 when nothing reaches. Walk
 * order, 0 when already arrived.
 */
int
collision_map_route_tiles_sized(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    int mover_size,
    int extra_flag,
    int coll_type,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_arrive_x,
    int* out_arrive_z);

/*
 * A ranged interaction's walk, cut where the server stops it. The route a
 * ranged attack walks is the ordinary route to the target's reach
 * (collision_map_route_tiles with its approach); the server tries the
 * interaction at the start and after each tick's movement, and fires it --
 * the walk ends -- the first time the player is within `range` (Chebyshev, to
 * the target's footprint) and approached (collision_map_approached: line of
 * sight, never overlapping). torirs_server_world.c interaction_try is the
 * server's side of the same rule.
 *
 * `path_x/path_z` are the route's steps in walk order (scene-local, the
 * player's own tile not one of them), `steps_per_tick` 2 running and 1
 * walking. Returns how many steps are kept: 0 when the start already
 * qualifies, `steps` when no tick's end does (the walk goes all the way).
 */
int
collision_route_cut_in_range(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int const* path_x,
    int const* path_z,
    int steps,
    int steps_per_tick,
    int dest_x,
    int dest_z,
    int dest_size,
    int range);

/*
 * Is (x, z) an arrival for `approach` at destination (dst_x, dst_z)?
 *
 * The same predicate the flood uses. A NULL approach means exact-tile. Used by
 * the server to decide whether an interaction has closed the distance, so the
 * reach test and the router cannot disagree.
 */
int
collision_map_reached(
    struct CollisionMap* cm,
    int x,
    int z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach);

static inline int
collision_map_index_at(
    struct CollisionMap* cm,
    int x,
    int z)
{
    return x * cm->size_z + z;
}

static inline int
collision_map_tile(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z)
{
    assert(tile_x >= 0 && tile_x < cm->size_x && tile_z >= 0 && tile_z < cm->size_z);
    return cm->flags[collision_map_index_at(cm, tile_x, tile_z)];
}

static inline bool
collision_map_can_step_west(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x > 0 )
    {
        if( (cm->flags[collision_map_index_at(cm, x - 1, z)] & COLL_FLAG_BLOCK_WEST) ==
            COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_east(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x < cm->size_x - 1 )
    {
        if( (cm->flags[collision_map_index_at(cm, x + 1, z)] & COLL_FLAG_BLOCK_EAST) ==
            COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_south(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( z > 0 )
    {
        if( (cm->flags[collision_map_index_at(cm, x, z - 1)] & COLL_FLAG_BLOCK_SOUTH) ==
            COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_north(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( z < cm->size_z - 1 )
    {
        if( (cm->flags[collision_map_index_at(cm, x, z + 1)] & COLL_FLAG_BLOCK_NORTH) ==
            COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_diagonal_south_west(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x > 0 && z > 0 )
    {
        if( (cm->flags[collision_map_index_at(cm, x - 1, z - 1)] & COLL_FLAG_BLOCK_SOUTH_WEST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x - 1, z)] & COLL_FLAG_BLOCK_WEST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x, z - 1)] & COLL_FLAG_BLOCK_SOUTH) ==
                COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_diagonal_south_east(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x < cm->size_x - 1 && z > 0 )
    {
        if( (cm->flags[collision_map_index_at(cm, x + 1, z - 1)] & COLL_FLAG_BLOCK_SOUTH_EAST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x + 1, z)] & COLL_FLAG_BLOCK_EAST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x, z - 1)] & COLL_FLAG_BLOCK_SOUTH) ==
                COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_diagonal_north_west(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x > 0 && z < cm->size_z - 1 )
    {
        if( (cm->flags[collision_map_index_at(cm, x - 1, z + 1)] & COLL_FLAG_BLOCK_NORTH_WEST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x - 1, z)] & COLL_FLAG_BLOCK_WEST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x, z + 1)] & COLL_FLAG_BLOCK_NORTH) ==
                COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

static inline bool
collision_map_can_step_diagonal_north_east(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x < cm->size_x - 1 && z < cm->size_z - 1 )
    {
        if( (cm->flags[collision_map_index_at(cm, x + 1, z + 1)] & COLL_FLAG_BLOCK_NORTH_EAST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x + 1, z)] & COLL_FLAG_BLOCK_EAST) ==
                COLL_FLAG_OPEN &&
            (cm->flags[collision_map_index_at(cm, x, z + 1)] & COLL_FLAG_BLOCK_NORTH) ==
                COLL_FLAG_OPEN )
        {
            return true;
        }
    }
    return false;
}

/*
 * Line of sight / line of walk — rsmod LineValidator.rayCastLine.
 *
 * Walk masks equal the existing BLOCK_* constants (WALK_BLOCKED_NORTH ==
 * BLOCK_SOUTH, etc.); sight masks are COLL_FLAG_SIGHT_BLOCKED_*.
 * extra_flag is OR'd into every directional / loc / proj check.
 */
int
collision_line_coordinate(
    int a,
    int b,
    int size);

int
collision_map_line_of_sight(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag);

int
collision_map_line_of_walk(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag);

/*
 * AP-range predicate: Chebyshev distance is the caller's job; this is the
 * LoS half — hasLineOfSight with extra_flag | BLOCK_NPC_AND_PLAYERS, plus the
 * "overlapping footprints are never in AP range" rule. Returns 1 when clear.
 */
int
collision_map_approached(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height);

/*
 * The 2019 symmetric form: approached(a->b) && approached(b->a).
 *
 * Live OSRS applies this to **player versus player only** (the 29 Aug 2019 LMS
 * update); PvM keeps the asymmetric single cast above, so this is not a drop-in
 * replacement for it. Stated as its own function because the symmetry, not the
 * ray, is what the era flag selects — see docs/archive/2026-08/OSRS_PATHING_LOS.md §2.2.
 */
int
collision_map_approached_symmetric(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height);

/*
 * Entity occupancy — rsmod CollisionEngine.changeSquare. Unconditional clear
 * (does not check whether another entity still occupies the tile) — that is
 * exactly why NPC stacking works.
 */
void
collision_map_change_square(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size,
    int mask,
    int add);

/*
 * Single-step travel check — rsmod StepValidator.canTravel for size 1 (the
 * only mover size NPCs/players use through the naive pathfinder today).
 * extra_flag is OR'd into every BLOCK_* test (occupancy). Returns 1 when the
 * step is legal.
 *
 * The plain form is COLL_TYPE_NORMAL, which is every player and most NPCs; the
 * typed form takes an `enum CollisionType` for the moverestrict cases.
 */
int
collision_map_can_travel(
    struct CollisionMap* cm,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag);

int
collision_map_can_travel_typed(
    struct CollisionMap* cm,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag,
    int coll_type);

/*
 * Naive / "dumb" pathfinder — rsmod NaivePathFinder.findNaivePath.
 *
 * Writes at most one destination tile into out_x/out_z. Returns 1 when a
 * tile was produced, 0 when the source sits exactly on a corner of the target
 * (authentic empty path / dead tick). When footprints already intersect,
 * picks a random cardinal step using *rng (advanced); pass a fixed seed for
 * determinism.
 */
int
collision_map_naive_path(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag,
    unsigned* rng,
    int* out_x,
    int* out_z);

/*
 * A raider's movement plan: a beam search over (tile, tick) for a short
 * horizon, stay or one or two steps a tick on this collision map, scored
 * against a declarative list of tiered constraints and carrying each chasing
 * npc's position per beam entry. Shared by the client's drive API and the
 * scriptrun server (plugin/torirs_drive_plan_lua.h binds it for both), so a
 * bot plans on the lane it runs on with the same arithmetic.
 *
 * Ticks: `now` is the tick the source tile is the end of; step k of the path
 * is the tile at the end of tick now + k. A constraint's window [t0, t1] is
 * in those absolute ticks.
 *
 * Tiers: COLLISION_PLAN_SOFT adds its cost to the soft total,
 * COLLISION_PLAN_DAMAGE to the damage total, COLLISION_PLAN_LETHAL adds
 * (h - k + 1) to the lethal total (a miss earlier in the horizon counts
 * more). Plans compare tier by tier.
 *
 * Chasers walk the content's tornado rule: on tick T a chaser standing on
 * the raider's end-of-T-1 tile touches; else it steps sign(dx), sign(dz)
 * toward that tile. The cost is charged where the path's tile at the end of
 * tick now + k is the chaser's tile then (the touch lands on now + k + 1).
 *
 * Watchers price being SEEN: a watcher is an npc footprint over a tick
 * window, and a path tile at the end of a tick in that window is charged when
 * the watcher sees it by the ToB near-edge rule (tob_bloat.rs2
 * ~tob_bloat_sees): a tile under the footprint is seen; a tile outside its
 * x span is seen when any tile of the footprint's near column has line of
 * sight to it (collision_map_line_of_sight, rsmod rayCastLine), and the same
 * with the near row for a tile outside its z span.
 *
 * The two-step move's middle tile follows the flood's own parent order (W,
 * E, S, N before the diagonals): the straight step along the dominant axis
 * first, the diagonal second. Forbidden tiles are charged on the middle tile
 * too (a web sticks on the step that leaves it); zones, pulls and the goal
 * read the tick's end tile only.
 */
enum
{
    COLLISION_PLAN_SOFT = 0,
    COLLISION_PLAN_DAMAGE = 1,
    COLLISION_PLAN_LETHAL = 2,
    COLLISION_PLAN_H_MAX = 16,
    COLLISION_PLAN_BEAM_MAX = 64,
    COLLISION_PLAN_CHASERS_MAX = 4,
    COLLISION_PLAN_FORBID_MAX = 256,
    COLLISION_PLAN_ZONES_MAX = 48,
    COLLISION_PLAN_PULLS_MAX = 8,
    COLLISION_PLAN_WATCHERS_MAX = 128,
};

struct CollisionPlanForbid
{
    int x, z;          /* scene-local tile */
    int t0, t1;        /* absolute ticks, inclusive */
    double cost;
    int tier;
};

/* A footprint rect [x0..x1] x [z0..z1] and a Chebyshev gap band [lo, hi]
 * (0 = on the footprint, 1 = beside it). `require` 0: the cost applies when
 * the gap is inside the band; 1: when it is outside. */
struct CollisionPlanZone
{
    int x0, z0, x1, z1;
    int lo, hi;
    int t0, t1;
    double cost;
    int tier;
    int require;
    /* inside only with line of sight to the zone's rect as well (a ranged
     * weapon's reach: in range AND seen, the server's own rule) */
    int sight;
};

/* weight x gap to the footprint at (x, z) of `size`, every tick of the window */
struct CollisionPlanPull
{
    int x, z, size;
    int t0, t1;
    double weight;
};

struct CollisionPlanChaser
{
    int x, z;
    double cost;
    int tier;
};

/* An npc footprint (SW tile, size) that sees by the near-edge rule above,
 * over the absolute tick window [t0, t1]. */
struct CollisionPlanWatcher
{
    int x, z, size;
    int t0, t1;
    double cost;
    int tier;
};

/* The attack goal: a footprint at (x, z) of `size`. Beside it (gap 1, not
 * on a diagonal: where melee reaches) costs 0 on the preferred `side` (0 W,
 * 1 N, 2 E, 3 S; -1 any) and `off_side` elsewhere; under it `under` when
 * `under_ok`; anywhere else `pull` x gap. */
struct CollisionPlanGoal
{
    int present;
    int x, z, size;
    int side;
    int under_ok;
    double off_side, under, pull;
};

/* weight x (margin - e) for a tile within `margin` of the box's edge */
struct CollisionPlanEdge
{
    int present;
    int x0, z0, x1, z1;
    int margin;
    double weight;
};

struct CollisionPlanSpec
{
    int src_x, src_z;   /* scene-local */
    int now;
    int h;              /* 1..COLLISION_PLAN_H_MAX */
    int beam;           /* 1..COLLISION_PLAN_BEAM_MAX */
    int steps_per_tick; /* 2 running, 1 walking */
    double move_cost;   /* soft, per step taken */
    int n_forbid, n_zones, n_pulls, n_chasers, n_watchers;
    struct CollisionPlanForbid forbid[COLLISION_PLAN_FORBID_MAX];
    struct CollisionPlanZone zones[COLLISION_PLAN_ZONES_MAX];
    struct CollisionPlanPull pulls[COLLISION_PLAN_PULLS_MAX];
    struct CollisionPlanChaser chasers[COLLISION_PLAN_CHASERS_MAX];
    struct CollisionPlanWatcher watchers[COLLISION_PLAN_WATCHERS_MAX];
    struct CollisionPlanGoal goal;
    struct CollisionPlanEdge edge;
};

struct CollisionPlanResult
{
    int n;                              /* = spec->h */
    int path_x[COLLISION_PLAN_H_MAX];   /* scene-local, end of tick now + k (k = 1..n at index k - 1) */
    int path_z[COLLISION_PLAN_H_MAX];
    int mid_x, mid_z;                   /* the first move's middle tile, or -1 */
    double lethal, damage, soft;
    /* the earliest lethal charge on the chosen path: kind 0 none, 1 forbid,
     * 2 zone, 3 chaser, 4 watcher; `why_index` its index in the spec;
     * `why_k` its step */
    int why_kind, why_index, why_k;
    int expanded;                       /* nodes expanded, for the budget trace */
};

/* The watcher's near-edge rule above (plan_seen), for a footprint at
 * (wx, wz) of `size` (inside the map, asserted): does it see (x, z)? Shared
 * with action_plan's watchers so the two planners cannot disagree. */
int
collision_plan_watcher_sees(struct CollisionMap* cm, int wx, int wz, int size, int x, int z);

/* Returns 0 and fills `out`; the source tile is inside the map (asserted). */
int
collision_plan(
    struct CollisionMap* cm,
    const struct CollisionPlanSpec* spec,
    struct CollisionPlanResult* out);

#endif

