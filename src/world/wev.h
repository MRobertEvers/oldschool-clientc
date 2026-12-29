#ifndef WEV_H
#define WEV_H

#include "world/worldview.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * OSRS world entities (sailing boats) — the entity that carries a Worldview
 * around the map. See docs/archive/2026-08/SAILING.md §5 and docs/archive/2026-08/SAILING_PLAN.md C1.
 *
 * struct WevConfig mirrors the deob's class387 (WorldEntityConfig, config
 * index archive 72); struct Wev mirrors class467 (WorldEntity): the wire id
 * (== its world-view id), the parent view it is drawn inside, the current
 * interpolated transform, and the target queue the WORLDENTITY_INFO packet
 * feeds. The interpolator is class458: each queued segment is evaluated over
 * exactly 30 client cycles (600 ms = one game tick) from its enqueue cycle —
 * linear x/z, shortest-arc angle — and height is never interpolated at all;
 * it is overwritten every frame from the terrain under the boat.
 *
 * Fine units throughout: 128 per tile (<<7), angles 0..2047 (& 0x7FF).
 */

/* -------------------------------------------------------------------- */
/* WevConfig — config archive 72 (deob class387)                        */
/* -------------------------------------------------------------------- */

/** Right-click op strings: wire opcodes 15..19 (NOT 14..19 — opcode 14 is a
 * parameterless flag; SAILING.md §5.4's table is off by one there, verified
 * against cache.osrs239's bytes, where files 5..9 carry 0x0e immediately
 * followed by the next opcode). */
#define WEV_CONFIG_OPS 5

/** Yaw buckets for the precomputed footprint boxes: 16 buckets of 128 angle
 * units (SAILING.md §5.5). */
#define WEV_ORIENTATIONS 16

/** The deob bakes the footprint box four times (fine units): once with no
 * inflation at all (class387.field4867 — the hull's true extent, and the one
 * the accessors expose) and then at the three margins 256/334/362
 * (class387.field4861[0..2]). Index 0 is the un-inflated box. */
#define WEV_FOOTPRINT_MARGINS 4

/** Default flattened-render HSL when opcode 27 is absent — which is every
 * entry of cache.osrs239 (h 38, s 2, l 84; SAILING.md §5.3). */
#define WEV_FLAT_HSL_DEFAULT 39188

struct WevConfig
{
    /** File id inside archive 72. -1 while the slot is an unpopulated hole
     * (ids are sparse: cache.osrs239 has files 1..14, no 0). */
    int id;

    int plane; /* op 2, u8 */
    /** Rotation-pivot offset, SIGNED fine units (op 4/5 as i16: 0xffc0 = -64
     * in the live cache). C3's descent recenter is
     * (-size*64 - pivot) per axis. */
    int pivot_x;
    int pivot_z;
    /**
     * Footprint bounds. Settled against the deob (class387 builds
     * `new class575(op8, op9, op6, op7)` and class556 prints that constructor
     * as "%dx%d (offset %d,%d)"): 8/9 are the box SIZE, read unsigned, and
     * 6/7 are its OFFSET, read signed. The sizes are exact tile multiples in
     * cache.osrs239 and they name the hull tiers — 128x384 is the 1x3 skiff
     * (#1), 256x640 the 2x5 sloop (#2, #10, #11), 384x1280 the 3x10 class
     * (#3, #12–#14), 384x1152 the 3x9 named ships (#5–#8). "The Zenith" (#9)
     * genuinely carries 0x0: its extent comes off the wire, not the config.
     */
    int bounds_w;     /* op 8, u16 */
    int bounds_h;     /* op 9, u16 */
    int bounds_off_x; /* op 6, i16 */
    int bounds_off_z; /* op 7, i16 (-256 on the ten-tile hulls) */

    char* name; /* op 12; heap, NULL when absent */
    /** Op 14: a parameterless flag of unknown meaning (present on the five
     * named hulls). Kept so the record re-encodes; nothing consumes it yet. */
    bool flag14;
    /** Ops 15..19: right-click op strings; heap, NULL when absent. */
    char* ops[WEV_CONFIG_OPS];

    int category;   /* op 20, u16; -1 when absent */
    int click_mode; /* op 23, u8; default 2 (SAILING.md §5.4 click routing) */
    int op24;       /* op 24, u8; undocumented, always 1 where present */
    /** Op 25, u16: the default animation (the bob). Values in cache.osrs239
     * (13424..13428) are < 32768 so a u16 read cannot be told apart from a
     * bigsmart; confirm against the deob if a cache ever exceeds it. */
    int anim_id;
    /** Op 26, u16: the MINIMAP SPRITE id (deob class387.field4866, drawn by
     * client.method1819 rotated by the hull's yaw). 7288/7289/7290 are the
     * raft/skiff/sloop icons, 7291 the npc ships, 7292 the Zenith. */
    int minimap_sprite_id;
    int flat_hsl; /* op 27, u16; default WEV_FLAT_HSL_DEFAULT */

    /**
     * Precomputed footprint corner tables (deob class575/class556): for each
     * inflation margin and each of the 16 yaw buckets, the 4 corners of the
     * oriented box in fine units relative to the entity position. Corner
     * order: (-x,-z), (+x,-z), (+x,+z), (-x,+z) before rotation.
     *
     * The box is centered at (bounds_off_x, bounds_off_z) with half-extents
     * (bounds_w/2 + margin, bounds_h/2 + margin), rotated by the bucket's
     * angle (bucket * 128 units of 2048). Margin 0 is 0, so index 0 is the
     * hull's true extent.
     */
    int corner_x[WEV_FOOTPRINT_MARGINS][WEV_ORIENTATIONS][4];
    int corner_z[WEV_FOOTPRINT_MARGINS][WEV_ORIENTATIONS][4];

    /** Bytes the decoder consumed; equal to the record size on a clean parse.
     * The loader warns on a mismatch instead of trusting a half-read record. */
    int _consumed;
};

/** The three baked margins, in fine units. */
extern const int WEV_FOOTPRINT_MARGIN[WEV_FOOTPRINT_MARGINS];

/** Reset `config` to the pre-decode defaults (id kept as passed). */
void
WevConfig_Init(
    struct WevConfig* config,
    int id);

/**
 * Decode one archive-72 record and bake the corner tables. Returns 1 on a
 * clean decode (every byte consumed, terminating 0 seen), 0 when an unknown
 * opcode stopped the parse early — `_consumed` says where. The record is
 * Init()ed first either way.
 */
int
WevConfig_Decode(
    struct WevConfig* config,
    int id,
    uint8_t const* data,
    int size);

/** Free the heap strings a decode allocated. The struct itself is the
 * caller's. Not a deallocator for the struct — asserts config. */
void
WevConfig_FreeContents(struct WevConfig* config);

/** The decoded table (App-owned, loaded once at boot by
 * CreateTask_Dat2WevConfigLoad). Empty — count 0 — on a cache without
 * archive 72, which is every pre-sailing cache and not an error. */
struct WevConfigTable
{
    struct WevConfig* entries; /* entries[id]; holes have id == -1 */
    int count;                 /* max id + 1 */
};

void
WevConfigTable_Init(struct WevConfigTable* table);

/** Install the decoded entries (takes ownership). The table must be empty. */
void
WevConfigTable_Set(
    struct WevConfigTable* table,
    struct WevConfig* entries,
    int count);

/** Accepts NULL (deallocator convention). */
void
WevConfigTable_Free(struct WevConfigTable* table);

/** True when `id` names a populated record. The existence test lives here,
 * with the caller — Get() asserts. */
bool
WevConfigTable_Has(
    struct WevConfigTable const* table,
    int id);

struct WevConfig const*
WevConfigTable_Get(
    struct WevConfigTable const* table,
    int id);

/* -------------------------------------------------------------------- */
/* Wev — one live world entity (deob class467)                          */
/* -------------------------------------------------------------------- */

/** Target queue slots; at most WEV_TARGET_PENDING_MAX may be pending
 * (deob class462[10], slot 0 = newest). */
#define WEV_TARGET_QUEUE_SLOTS 10
#define WEV_TARGET_PENDING_MAX 9

/* The enqueue rotate writes slot `queue_count`, and queue_count saturates at
 * WEV_TARGET_PENDING_MAX — so the spare slot is what keeps that write in
 * bounds. Checked here, at build time, because the bound cannot be an
 * assert(): the release lane defines NDEBUG (src/makefile). */
_Static_assert(
    WEV_TARGET_PENDING_MAX < WEV_TARGET_QUEUE_SLOTS,
    "the target ring needs a spare slot above the pending cap");

/** One queued movement segment is evaluated over exactly this many client
 * cycles (600 ms = one game tick) from its enqueue cycle. */
#define WEV_INTERP_CYCLES 30

/** Every right-click op enabled — what the deob's class467 constructor seeds
 * field5694 with. Mirrors PKT_WEV_OP_MASK_ALL on the wire side. */
#define WEV_OP_MASK_ALL 31

struct ToriDraw_Model;

struct WevTarget
{
    int x; /* fine units */
    int z;
    int angle; /* 0..2047 */
    /** Client cycle the segment was enqueued at; the segment ends at
     * enqueue_cycle + WEV_INTERP_CYCLES. Double, not float: the clock counts
     * 50 cycles a second for the length of a session, and a float's mantissa
     * runs out of tenths-of-a-cycle resolution inside a day's uptime. */
    double enqueue_cycle;
};

struct Wev
{
    bool live;
    /** Wire id — also the entity's own world-view id in the registry. */
    int id;
    int view_id;
    /** View this entity is drawn inside (deob field5700). */
    int parent_view_id;
    /**
     * The level this hull floats on inside `parent_view_id`'s world — off
     * SET_ACTIVE_WORLD, mirroring `Worldview.parent_level`.
     *
     * The terrain the per-frame height sample reads must come from this level,
     * NOT from `config->plane`: the config's plane is where the deck is
     * authored inside the entity's OWN world (the off-map staging region), and
     * sampling the root's terrain there lifts a hull floating on open water to
     * the height of whatever happens to sit one storey up at those coordinates
     * — beside Lumbridge castle that is a 600-unit hop into the air.
     *
     * 0 until the first REBUILD_WORLDENTITY lands, which is both the common
     * case (a hull floats on the surface plane) and the only safe guess.
     */
    int parent_level;

    struct WevConfig const* config;
    int config_id;

    /* Current interpolated transform, fine units / 0..2047. y is overwritten
     * every frame from the terrain under the boat (never interpolated). */
    int x;
    int y;
    int z;
    int angle;

    /**
     * Targets, slot 0 = newest (packet-arrival order reversed).
     *
     * Slot 0 is ALWAYS meaningful, `queue_count` included: it is the
     * entity's current target — where a delta chains off, and where the hull
     * rests once nothing is pending. `queue_count` is only the number of
     * segments still owed, which is why an over-long backlog can be dropped
     * (deob class467.method10446) without losing the destination.
     */
    struct WevTarget queue[WEV_TARGET_QUEUE_SLOTS];
    int queue_count;
    /** Receipt generation for a spawn or explicit op-3 snap. Never rewound
     *  with interpolation; consumers can await actual protocol delivery. */
    uint32_t teleport_serial;

    /*
     * Interpolator state (deob class458 through class467.method10477).
     *
     * The client does not walk the queue oldest-first. It arms one segment at
     * a time from wherever the hull currently is toward queue[0] — the NEWEST
     * target — over the window [arm - 1, queue[0].enqueue_cycle + 30], and on
     * completion merely drops the pending count by one and re-arms. A backlog
     * therefore drains toward the newest target rather than replaying the
     * stale ones, which is what keeps a lagged boat from sailing the whole
     * missed path at 30 cycles a segment.
     */
    bool interp_armed;
    int interp_from_x;
    int interp_from_z;
    int interp_from_angle;
    int interp_to_x;
    int interp_to_z;
    int interp_to_angle;
    double interp_start_cycle;
    double interp_end_cycle;

    /** ownerTypeIndex off the wire — the class276 draw-priority group
     * (draw order 2, 0, 1; SAILING.md §5.3). */
    int priority_group;
    /**
     * Five-bit right-click op-enabled mask (deob class467.field5694), seeded
     * to WEV_OP_MASK_ALL at spawn and replaced only by an updateFlags bit-0x2
     * payload. It is NOT the updateFlags byte.
     */
    unsigned op_mask;

    /* Seq state (updateFlags bit 0x1 payload). -1 = none/cleared (65535 on
     * the wire clears). The wire seq is a ONE-SHOT override of the config's
     * looping idle anim (deob client.java:9218-9241: on completion it clears
     * and the config anim restarts at frame 0); seq_delay holds the seq
     * frozen for that many 20 ms client ticks first. */
    int seq_id;
    int seq_delay;
    /**
     * The bob (deob class467.method10419 / class112.method4034): the active
     * animaya seq's ROOT-BONE pose matrix is multiplied into the whole
     * sub-scene transform every frame. The seqs the cache authors here
     * (13424..13428, sailing_worldentity_boat_*_idle/sink) are pure animaya;
     * this engine's minimum-honest rendering extracts the bone-0 Y
     * translation (negated — the deob flips its Y-up pose into the engine's
     * Y-down) and adds it to the descent transform's Y, which bobs the deck,
     * its locs and everyone standing aboard together. Pitch/roll, which the
     * full 4x4 permits, would need a wider descent transform — deferred.
     *
     * bob_y is this frame's offset in model fine units, written by
     * app_wev_advance_bobs (app-side: seq resolution needs the provider) and
     * read by app_wev_bind_frame_xforms. The two cycle stamps are the
     * cursors: cycles count 20 ms client ticks (the Wevs clock), one animaya
     * frame per cycle.
     */
    int bob_y;
    double anim_start_cycle; /* config idle loop's frame-0 cycle */
    double seq_start_cycle;  /* wire one-shot's frame-0 cycle (delay applied) */

    /** Native per-frame overlap silhouette and per-group draw-limit selection. */
    bool flattened;
    bool render_visible;
};

/**
 * All live world entities plus each view's server-ordered entity list.
 * WORLDENTITY_INFO is per view: its count/ops walk the ACTIVE view's list in
 * list order, so the order is state, not presentation.
 */
struct Wevs
{
    /** Indexed by wire id (== view id). Slot 0 (the root) is never a Wev. */
    struct Wev wevs[WORLDVIEW_MAX];
    /** Per parent view: its entities in server list order. */
    struct
    {
        int ids[WORLDVIEW_MAX];
        int count;
    } lists[WORLDVIEW_MAX];
    /** Client cycle clock the interpolator runs on; advanced by
     * Wevs_Frame(frame_cycles), stamped onto targets at enqueue. */
    double clock;
    /**
     * The view the LOCAL player is standing in, recomputed every tick from
     * geometry (SAILING_PLAN C5.1: "local player aboard iff inside a non-zero
     * view"); WORLDVIEW_ROOT when ashore, which is also its value in every
     * build with no world entities. Not the packet cursor
     * (WorldviewRegistry_Active), which the server drives: this is a fact
     * about where the avatar is. The caller computes it; this only keeps it,
     * and puts it back on the root when the view it names goes away.
     */
    int aboard_view;
};

/** Native radius60 carrier insertion, independent of the hull overlap box. */
void Wev_PainterFootprint(struct Wev const* wev, int* x, int* z, int* width, int* height);
/** Fine-unit AABB of exactly rotated bounds (native method8755). */
void Wev_RenderBounds(struct Wev const* wev, int bounds[4]);
/** Actor rectangle against nearest16-oriented bounds (native method5535). */
bool Wev_OverlapsActor(struct Wev const* wev, int x, int z, int size);
/** An actor a hull may not be drawn flat over: a drawn player, or a drawn npc
 *  with an option. Absolute root fine units; `size` in tiles. */
struct WevActorFootprint
{
    int x;
    int z;
    int size;
};

/** Whether Wevs_SelectRenderStates would test any hull against the actors:
 *  a root-floating group-1 entity that is not the one aboard. When it is
 *  not, the caller can pass no actors without changing the answer. */
bool Wevs_ActorOverlapWanted(struct Wevs const* wevs, int aboard_view);

/** Aboard first, groups2/0/1; each group has its own nonnegative draw limit.
 *  A group-1 hull that overlaps no earlier hull is flattened when it covers
 *  one of `actors` (Wev_OverlapsActor). */
void Wevs_SelectRenderStates(struct Wevs* wevs, int aboard_view, int limit,
                            struct WevActorFootprint const* actors, int actor_count);
/** Native follow focus: snap both axes past500, otherwise ease 1/16 of the gap
 *  for each 20 ms client cycle the frame lasted. `cycles` is the frame's
 *  length in cycles, a fraction and all: what the movers were given. */
void Wev_SmoothCameraFocus(float* x, float* z, int target_x, int target_z, float cycles);

void
Wevs_Init(struct Wevs* wevs);

bool
Wevs_IsLive(
    struct Wevs const* wevs,
    int id);

/** Asserts `id` names a live entity (packet routing: the deob throws on an
 * unknown world-entity id). */
struct Wev*
Wevs_Get(
    struct Wevs* wevs,
    int id);

/**
 * Spawn from the WORLDENTITY_INFO new-entity trailer. Appends to
 * `parent_view_id`'s list. The transform is the trailer's absolute one; the
 * queue starts empty (the entity holds position until a move op arrives).
 */
struct Wev*
Wevs_Spawn(
    struct Wevs* wevs,
    int id,
    int parent_view_id,
    struct WevConfig const* config,
    int config_id,
    int x,
    int z,
    int angle,
    int priority_group,
    unsigned op_mask);

/** Remove `id` from its parent's list and clear the slot. The caller releases
 * the entity's Worldview — this layer does not own views. */
void
Wevs_Despawn(
    struct Wevs* wevs,
    int id);

/** The view the local player stands in; WORLDVIEW_ROOT ashore. */
int
Wevs_AboardView(struct Wevs const* wevs);

/** The local player was found standing in `view_id` (WORLDVIEW_ROOT: ashore). */
void
Wevs_SetAboardView(
    struct Wevs* wevs,
    int view_id);

/** View `view_id` is going away: a player aboard it is ashore again. */
void
Wevs_AboardViewGone(
    struct Wevs* wevs,
    int view_id);

/** Server-ordered entity list of one view (for the packet's count/op walk). */
int
Wevs_ViewListCount(
    struct Wevs const* wevs,
    int view_id);

struct Wev*
Wevs_ViewListAt(
    struct Wevs* wevs,
    int view_id,
    int index);

/**
 * Apply one movement op's deltas. The reference point is the newest queued
 * target when one is pending, else the last landed target — the server's
 * deltas chain off where the entity will be, not where the lerp currently
 * shows it. `snap` (wire op 3) clears the queue and teleports; otherwise
 * (op 2) the target is enqueued to play out over WEV_INTERP_CYCLES from
 * `cycle`. dy is accepted for wire symmetry and ignored: height comes from
 * the terrain every frame.
 */
void
Wev_ApplyMove(
    struct Wev* wev,
    int dx,
    int dy,
    int dz,
    int dangle,
    bool snap,
    double cycle);

/**
 * Evaluate the interpolator at `now_cycle`: completed segments land and pop
 * (their target becomes the next segment's "from"), the oldest still-running
 * segment lerps x/z linearly and the angle along the shortest arc
 * (d = (to-from) & 0x7FF; d > 1024 → d -= 2048), and an empty queue holds
 * the last target. y is untouched.
 */
void
Wev_Interpolate(
    struct Wev* wev,
    double now_cycle);

/**
 * The entity's footprint this frame, in ABSOLUTE root-world tiles: the
 * axis-aligned bound of its baked corner box for the current heading.
 *
 * Must be re-evaluated every frame — the box is the hull ROTATED by `angle`,
 * so its tile extent grows and shrinks as the boat turns (widest near 45
 * degrees off-axis, by up to the diagonal). The painter's pseudo-loc takes its
 * size from this; a fixed extent under-covers at some headings, which reads
 * downstream as scenery sorting in front of a hull it is behind.
 *
 * `wev->config` must be present — "does this entity have a config?" is the
 * caller's question. `margin_index` selects an inflation variant; index 0 is
 * the un-inflated box and is what the painter wants.
 *
 * Evaluated at the entity's EXACT angle, not at one of the 16 baked buckets.
 * The buckets exist because the deob queries the box's four corners
 * (class570.method12440 rounds to `((angle + 64) & 0x7ff) / 128`), and an
 * inflated box swallows the up-to-11.25-degree residual. The painter's
 * footprint has no such slack once margin 0 is the true box: a hull halfway
 * between two buckets — which is every frame of a turn, since the
 * interpolator sweeps the angle continuously — would be under-covered by a
 * tile, and an under-covered footprint is exactly how the parent's water gets
 * to sort in front of the hull. The rotated AABB is closed-form, so this
 * takes the exact answer rather than the nearest bucket's.
 *
 * `out_min_tile_*` is the MIN corner, not the centre, matching what
 * painter_add_world_entity expects.
 */
void
Wev_FootprintTiles(
    struct Wev const* wev,
    int margin_index,
    int* out_min_tile_x,
    int* out_min_tile_z,
    int* out_size_x,
    int* out_size_z);

/**
 * Per-frame driver: advance the clock by `frame_cycles`, then interpolate
 * every live view's entities — root first, then each entity's own view as it
 * is reached (iterative worklist, capped at WORLDVIEW_MAX; nesting comes
 * free). After interpolation each entity's height is overwritten from the
 * terrain of its PARENT view's World in `views` (World_HeightAt): height is
 * never interpolated, it is re-sampled from the terrain the hull sits on
 * every frame. Every view an entity floats in is live and has its World.
 */
void
Wevs_Frame(
    struct Wevs* wevs,
    double frame_cycles,
    struct WorldviewRegistry const* views);

/* -------------------------------------------------------------------- */
/* Deck box — the view's base rectangle and the transform into it        */
/* -------------------------------------------------------------------- */

/**
 * One entity's placement inside its PARENT view, plus the size of the deck it
 * carries — everything needed to move a point between the two spaces and to
 * answer "is this point aboard?".
 *
 * The forward transform (SAILING.md §5.2, and what C3's `frame_view_push`
 * composes) is
 *
 *     parent = R(angle) * (deck + recenter) + pos
 *
 * with `recenter = (-size_x_tiles*64 - pivot_x, -size_z_tiles*64 - pivot_z)`,
 * so the inverse is `deck = R(-angle) * (parent - pos) - recenter`.
 *
 * Every coordinate here is FINE units (128 per tile). `pos` is scene-local to
 * the parent view — that is, absolute root fine units minus the parent world's
 * `_base_tile_* << 7` — because that is the space scene elements and the
 * painter grid live in. `recenter` is stored rather than derived so the caller
 * that already has the config does not pass the pivot down twice.
 */
struct WevDeckBox
{
    int pos_x;
    int pos_z;
    int angle; /* 0..2047 */
    int recenter_x;
    int recenter_z;
    /** The deck's base rectangle, in tiles; membership is [0, size*128). */
    int size_x_tiles;
    int size_z_tiles;
};

/**
 * The deck box of one live world entity, in its PARENT view's scene-local fine
 * units. This is the constructor for every WevDeckBox in the client.
 *
 * It is one function because it used to be three. The app built the box here,
 * open-coded the same recenter and base-tile subtraction again where it aims
 * the deck's own camera, and a third time where it publishes the descent
 * transform to the frame emitter -- each with a comment asking the reader to
 * keep them identical. They answer the same question and a disagreement
 * between them is invisible until it is a deck the camera is not looking at,
 * or actors standing beside the hull that carries them.
 *
 * The deck's size in tiles comes from the VIEW the entity owns, not from its
 * config: the config names a pivot inside a rectangle that REBUILD_WORLDENTITY
 * reserved, and the reservation is what the view registry holds. Passing it in
 * rather than reading it keeps this a function of its arguments -- the deck
 * transform is geometry, and nothing here should need a registry to do it.
 */
void
Wev_DeckBoxInParent(
    struct Wev const* wev,
    int deck_size_x_tiles,
    int deck_size_z_tiles,
    int parent_base_tile_x,
    int parent_base_tile_z,
    struct WevDeckBox* out_box);

/** Parent-view fine (x,z) -> deck-local fine. Both outputs are required. */
void
Wev_DeckFromParent(
    struct WevDeckBox const* box,
    int parent_x,
    int parent_z,
    int* out_deck_x,
    int* out_deck_z);

/** Project an authoritative root-wire position against the hull's queued
 * wire target, independent of the hull's current 20 ms interpolation pose. */
void
Wev_DeckFromWireTarget(
    struct Wev const* wev,
    struct WevDeckBox const* current_box,
    int root_x, int root_z,
    int* out_deck_x, int* out_deck_z);

/** Deck-local fine (x,z) -> parent-view fine. Both outputs are required. */
void
Wev_ParentFromDeck(
    struct WevDeckBox const* box,
    int deck_x,
    int deck_z,
    int* out_parent_x,
    int* out_parent_z);

/**
 * Membership, the deob's geometric rule (SAILING_PLAN C5.1): a parent-view
 * point is aboard when its deck-local image falls inside the base rectangle.
 * Half-open on both axes, so a hull's tiles partition cleanly and a point on
 * the far edge belongs to whatever is out there instead.
 */
bool
Wev_DeckContainsParentPoint(
    struct WevDeckBox const* box,
    int parent_x,
    int parent_z);

/** The same test on an already-transformed deck-local point. */
bool
Wev_DeckContainsDeckPoint(
    struct WevDeckBox const* box,
    int deck_x,
    int deck_z);

#endif
