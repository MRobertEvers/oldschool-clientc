#ifndef WORLD_ENTITY_SCENERY_H
#define WORLD_ENTITY_SCENERY_H

#include "entity_facets.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/*
 * TORIRS_LOC_PROVENANCE: whether a scenery placement carries its provenance
 * record (WorldEntity_SceneryDebug, 80 bytes at 32-bit) and the build fills it
 * (a vertex-extent scan per placement). Debug is explicitly enabled and free
 * when off (owner, 2026-12-03): on in a debug build, off in an OPT=1 one unless
 * the make line says -DTORIRS_LOC_PROVENANCE=1. Off, the field does not exist
 * and TORIRS_LOC_DEBUG has nothing to show (WorldEntity_SceneryDebugEnabled is
 * false). The footprint the geometry was placed over is not debug -- the frame
 * and the tools read it -- and lives on the entity (draw_size_x/z).
 */
#ifndef TORIRS_LOC_PROVENANCE
#if defined(NDEBUG)
#define TORIRS_LOC_PROVENANCE 0
#else
#define TORIRS_LOC_PROVENANCE 1
#endif
#endif

/**
 * Placement provenance for one loc instance — diagnostic only.
 *
 * A loc that renders on the wrong square looks identical whether the map
 * stream decoded the wrong chunk coords, the chunk->scene mapping is off by
 * the square origin, or the element was positioned off its own slot. Nothing
 * downstream distinguishes those, because by the time anything can be
 * inspected only `grid_position` survives. These fields keep every input the
 * slot was derived from on the entity so the hover readout can show them side
 * by side (see WorldEntity_SceneryDebugEnabled).
 *
 * Filled at build time. Nothing but the debug readout reads them.
 */
struct WorldEntity_SceneryDebug
{
    /** Map square (l<x>_<z>) this instance was decoded from. -1,-1 for a
     *  runtime LOC_ADD_CHANGE spawn, which has no source square. */
    int map_square_x;
    int map_square_z;
    /** Chunk-local tile inside that square (0..63) as the loc stream stored
     *  it, so `map_square * 64 + chunk` is the absolute tile the cache asked
     *  for. On a runtime spawn these are already scene coords (the zone packet
     *  names a scene tile), flagged by `runtime`. */
    int chunk_x;
    int chunk_z;
    /** Level the loc stream stored, before any bridge push-down. */
    int chunk_level;
    /** world->_base_tile_x/z at build: absolute tile of scene tile 0, so
     *  `base + grid_position` is the absolute tile the slot resolved to. */
    int base_tile_x;
    int base_tile_z;
    /** LocType.width/length, NOT angle-swapped (entity size_x/size_z is the
     *  angle-swapped route footprint, which for ground decor is neither the
     *  render nor the draw footprint). */
    int config_size_x;
    int config_size_z;
    /** Scene element world position after placement (1/128 tile units), i.e.
     *  where the model really draws. Placement centres the model over its draw
     *  footprint, so the anchor tile is `(draw_x - 64 * draw_size_x) >> 7`, not
     *  `draw_x >> 7` (which for an even footprint lands one tile north-east).
     *  Captured at scenery_element_position_init, so the wall-decor offsets
     *  applied in the later decor pass are not reflected (they shift decor off
     *  the tile centre by design). */
    int draw_x;
    int draw_y;
    int draw_z;
    int draw_yaw;
    /** Final geometry extent in model-local units, captured after every
     *  transform (mirror/rotate/scale/offset) and before the model is attached
     *  to the element. The element position is where the model's ORIGIN goes,
     *  so this is what says whether the visible mass is centred on the tile:
     *  a bush whose x extent is [-128..0] draws a tile west of its slot no
     *  matter how right the slot is. Some locs are authored off-centre on
     *  purpose (wall torches, ladders), so an offset centre is evidence, not a
     *  verdict — compare against the same loc in another renderer. */
    int model_min_x;
    int model_max_x;
    int model_min_z;
    int model_max_z;
    /** 1 = spawned by a zone LOC change rather than the map stream. */
    int runtime;
};

/**
 * TORIRS_LOC_DEBUG: surface loc placement provenance in the minimenu — the
 * scene/abs slot on every loc row, and the full placement record as a row of
 * its own.
 *
 * Env only, and read once: this is the READOUT, and a hotkey-driven tool must
 * not start rewriting menu text as a side effect of being switched on.
 */
bool
WorldEntity_SceneryDebugEnabled(void);

/**
 * Whether an INACTIVE loc may be picked (LocType.active; the reference negates
 * a non-active typecode and Model.draw records no hit for it, Model.ts:1758).
 *
 * Separate from the readout above because it is what every loc-inspection tool
 * needs to see its subject at all. Walls, gravel, fences, ground decor and
 * bushes are overwhelmingly inactive — they carry no ops and therefore no menu
 * row — so with this false the footprint outline and the loc editor could only
 * ever reach the small minority of scenery that happens to be interactive, and
 * "the tool does nothing over a wall" is indistinguishable from a broken tool.
 *
 * True when the readout is on, or while WorldEntity_SceneryDebugSetTools says
 * a tool that picks locs is running.
 */
bool
WorldEntity_SceneryPickInactive(void);

/** Declare whether a loc-picking tool (loc editor, footprint outline) is
 *  active this frame. The host calls this; nothing in world/ turns it on by
 *  itself. */
void
WorldEntity_SceneryDebugSetTools(bool active);

/**
 * The name and the five menu options a loc placement shows -- shared, never
 * copied per placement.
 *
 * Every placement of a loc type carries the same 234 bytes of label, a scene
 * holds thousands of placements against a few hundred types, and the great
 * majority carry nothing at all: walls, gravel, fences and ground decor have
 * neither a name nor an op, so they all resolve to one block. Held inline this
 * was 234 of the entity's 380 bytes, on a pool that runs to eight thousand.
 *
 * Interned per world by content (World_SceneryInfoIntern), so it is never
 * NULL -- an unnamed, op-less placement points at the shared empty block. The
 * pointer is const because a placement never edits its own label: the one path
 * that overrides ops (a LOC_ADD_CHANGE dressing the door it just spawned)
 * interns the edited copy and repoints, which also means two spawns carrying
 * the same override still share.
 */
struct WorldEntity_SceneryInfo
{
    /* 64, matching ToriRS_Location.name (TORIRS_NAME_MAX) -- col-tagged names
     * don't fit in 32. */
    char name[64];
    struct WorldEntityFacet_Action actions[5];
};

/**
 * Apply a LOC_ADD_CHANGE_V2 placement menu onto a copy of a loctype's actions.
 *
 * `op_mask` is the five-bit slot mask off the wire and `replacements[i]` the
 * label the server sent for slot i, empty for "keep whatever the loctype
 * says". `info` is edited in place -- the caller hands in a COPY, because the
 * real block is interned and shared with every other placement of the type
 * (see World_SceneryInfoIntern).
 *
 * Returns the overrides mask: the slots whose label came from the PLACEMENT
 * rather than from the loctype. That is every slot the mask drops -- the
 * placement said that slot has nothing -- plus every slot the placement named.
 * The one kind that does not appear is a slot that is kept and unnamed, which
 * is the only kind that inherits.
 *
 * Order is the reference's (deob class108), and each step matters:
 *
 *   1. a slot the mask CLEARS is gone, whatever either side calls it. The
 *      reference bails before it has even read a label, so a swung door does
 *      not keep offering "Open" beside its "Close".
 *   2. a replacement wins over the loctype's label -- and wins on a slot the
 *      loctype left EMPTY too, which is the whole mechanism: it is how one
 *      cache record grows an option it never declared.
 *
 * `code` is left alone. It is the op slot a click reports, so an override
 * renames a row rather than moving it.
 *
 * Each slot is rewritten from zero rather than truncated with a NUL, because
 * interned blocks are compared byte for byte: a shortened name that left its
 * old tail behind past the terminator would intern as a second,
 * identical-looking entry.
 *
 * `out_has_action` reports whether anything is left to click. A placement the
 * server gave a menu is clickable by definition -- that is what the op strings
 * are for -- and the loctype's own `active` default can say otherwise (the
 * sailing masts ship with no name and no cache ops), which would then have the
 * pick refuse a loc whose whole point is its one op.
 */
uint8_t
WorldEntity_SceneryApplyPlacementOps(
    struct WorldEntity_SceneryInfo* info,
    unsigned op_mask,
    char const* const* replacements,
    bool* out_has_action);

struct WorldEntity_Scenery
{
    int element_id;
    int loc_id;
    /** The loc this placement SHOWS: `loc_id`'s transform chain resolved with
     *  the varps of the moment it was placed (the builder's
     *  world_builder_resolve_loc), which is `loc_id` itself for a loc with no
     *  multiloc. -1 when nobody recorded it. A varp change compares this with
     *  what the chain resolves to now and re-places only a placement whose
     *  child moved (app_varp_refresh_view_loc_transforms). */
    int shown_loc_id;
    /** Placement overrides survive a varp-driven model change. Names already
     * live in the interned info; these masks distinguish them from cache ops. */
    uint8_t placement_op_mask;
    uint8_t placement_op_overrides;
    struct WorldEntityFacet_GridPosition grid_position;
    /** ROUTE footprint: the loc's config size, angle-swapped, which is what the
     *  click-time approach test measures against. Not the render footprint —
     *  ground decor routes as its full config size but draws on one tile. */
    int size_x;
    int size_z;
    /** Loc shape (RSCACHE_LOC_SHAPE_*, the shape the MAP placed) and rotation
     *  (0..3 = W/N/E/S). Kept for the op-click approach test (reference
     *  interactWithLoc passes shape+angle for walls, size for centrepieces) —
     *  geometry already consumed them, but routing needs them at click time. */
    int shape;
    int angle;
    /** LocType.forceapproach (config opcode 69) already rotated into the placed
     *  frame: DirectionFlag bits naming sides the approach test must refuse.
     *  0 = any side. See ToriRS_Location.force_approach. */
    int force_approach;
    struct WorldEntityFacet_Orientation orientation;
    struct WorldEntityFacet_AnimationStep animation;
    /** Name and menu options, shared with every placement that shows the same
     *  ones. Never NULL once the placement is registered. */
    struct WorldEntity_SceneryInfo const* info;
    /** LocType.active. The reference negates a non-active loc's scene
     *  typecode so Model.draw never records it as a pick hit; torirs filters
     *  in torirs_pick.c instead (walls/gravel/floor decor stay unclickable). */
    int interactive;
    /** Set for locs spawned at runtime by a zone LOC_ADD_CHANGE (e.g. an open
     *  door). The painter's static set is baked at build time and
     *  painter_reset_to_static truncates anything added later, so these must be
     *  re-registered with the painter every frame like dynamics
     *  (world_cycle World_CycleRegisterPainterDynamics). Build-time scenery
     *  leaves this 0 and lives in the baked static set. */
    int runtime_spawn;
    /** Painter wall registration for a runtime-spawned WALL loc: WALL_A/WALL_B
     *  (-1 = not a wall — re-registered as normal scenery) plus the wallside
     *  the build path passes to painter_add_wall. Recorded at spawn time
     *  (scenery_add_wall_*) so the per-frame painter re-registration draws the
     *  wall on the correct side of its tile instead of as centre scenery. */
    int painter_wall_ab;
    int painter_wall_side;
    /** Painter registration for a runtime-spawned GROUND DECOR (shape 22) loc:
     *  1 = re-register through painter_add_ground_decor_dynamic rather than as
     *  normal scenery. Recorded at spawn time (scenery_add_floor_decoration)
     *  for the same reason painter_wall_ab is — the build path's single-slot
     *  registration is suppressed for a runtime spawn, so the per-frame pass
     *  has to be told which slot the loc belongs in. Without it a spawned
     *  puddle draws as scenery and can sort in front of a large NPC standing
     *  over it. */
    int painter_ground_decor;
    /** Footprint the geometry was actually positioned and painter-registered
     *  over -- 1x1 for every shape except centrepieces. The frame's anchor tile
     *  and the tools read it, so it is placement data, not debug. */
    uint8_t draw_size_x;
    uint8_t draw_size_z;
#if TORIRS_LOC_PROVENANCE
    /** Placement provenance for the TORIRS_LOC_DEBUG hover readout. */
    struct WorldEntity_SceneryDebug debug;
#endif
};

#endif
