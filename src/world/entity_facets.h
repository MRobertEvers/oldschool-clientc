#ifndef WORLD_ENTITY_FACETS_H
#define WORLD_ENTITY_FACETS_H

#include <stdbool.h>
#include <stdint.h>

struct WorldEntityFacet_IdleAnimations
{
    /* Seq ids, -1 none: 32 bits, since a wide set with `seq` (docs/
     * PACK_REVCONFIG.md, "Wide ids on the client") names seqs past 65,535. */
    int32_t readyanim;
    int32_t walkanim;
    /** Turn on the spot toward a LOWER yaw (rev-239 field1480, NpcType opcode
     *  15; a player's appearance turn seq). */
    int32_t turnanim;
    /** Turn on the spot toward a HIGHER yaw (rev-239 field1481, NpcType opcode
     *  16). A player's is its turnanim: class60 copies field1480 into it. */
    int32_t turnanim_r;
    int32_t runanim;
    int32_t walkanim_b;
    int32_t walkanim_r;
    int32_t walkanim_l;
    /** The rest of the run set (NpcType opcode 115), and the crawl set
     *  (116/117). rev-239 class105.method3520 swaps a walk direction for its run
     *  twin at speed >= 8 and for its crawl twin at speed <= 2 -- speed 2 being
     *  the ordinary "still turning toward the step" walk. -1 = none; a player
     *  has none of these (its appearance block carries walk/run only). */
    int32_t runanim_b;
    int32_t runanim_r;
    int32_t runanim_l;
    int32_t crawlanim;
    int32_t crawlanim_b;
    int32_t crawlanim_r;
    int32_t crawlanim_l;
    /** NpcType opcode 130. See World_StepEntityAnimation: when the action track
     *  finishes, an entity carrying this restarts its idle from frame 0 rather
     *  than revealing it wherever it drifted to underneath. Players are always
     *  0 -- the reference's predicate is a hard `false` on the player class. */
    int16_t idle_anim_restart;
};

struct WorldEntityFacet_AnimationStep
{
    int32_t anim_id; /* -1 = none (a seq id: 32 bits, see the idle set) */
    uint16_t frame;   /* dat1 seqs run up to 512 frames */
    uint16_t cycle;   /* per-frame tick accumulator (durations exceed 255) */
    uint8_t delay;    /* primary start-delay countdown (reference primaryAnimDelay) */
    uint8_t loop;     /* primary loop counter vs seq maxloops */
};

struct WorldEntityFacet_Animation
{
    struct WorldEntityFacet_AnimationStep primary;
    struct WorldEntityFacet_AnimationStep secondary;
    /* The editor's spawn preview: both tracks stay on the frame they hold.
     * Never set for an entity of a running game. */
    bool held;
    /* Route length at the moment the primary seq was applied (reference
     * preanimRouteLength; drives the PreanimMove.DELAYANIM gate). */
    uint8_t preanim_route_length;
    /* Cycles the route has been held still by a DELAYMOVE primary (reference
     * ClientEntity.animDelayMove). Catch-up afterwards forces moveSpeed 8. */
    uint8_t anim_delay_move;
    /* Set each cycle from the active primary seq's `stretches` flag (reference
     * ClientEntity.needsForwardDrawPadding). When set, the painter extends the
     * entity's tile footprint one tile forward along its yaw so a stretching
     * action does not draw in front of a wall ahead of it. */
    uint8_t needs_forward_draw_padding;
    /* An action seq that arrived while another was playing and whose priority
     * could not be read yet: the seq loads after its packet is applied, so the
     * gate waits for it (World_ResolvePendingPrimaryAnimation) rather than
     * judging an unloaded seq by a guessed priority. Entity state, not a
     * pending task: the judgement is the World's, made at a world cycle (a
     * delay counts from the packet), and the seq it waits for is wanted
     * through the assets table (app_request_entity_seq). One per entity, as
     * the entity has one action track. */
    uint8_t pending_set;
    uint8_t pending_delay;
    int32_t pending_anim_id;
    int pending_cycle; /* world cycle it arrived on */
};

/* Server-forced interpolated move (reference exactMove1/exactMove2).
 * Tiles are scene-local; cycle stamps are absolute world cycles.
 * move_end == 0 && move_start == 0 => inactive. */
struct WorldEntityFacet_ExactMove
{
    uint8_t start_x;
    uint8_t start_z;
    uint8_t end_x;
    uint8_t end_z;
    int move_start;
    int move_end;
    uint16_t facing;
    bool facing_is_yaw;
};

/* Entity-attached graphic (reference spotanimId/Frame/Cycle/LastCycle). */
struct WorldEntityFacet_EntitySpotanim
{
    int slot;       /* the wire's graphic slot, 0..255 */
    int id;         /* -1 = none */
    int height;
    int last_cycle; /* absolute world cycle the graphic starts at */
    int frame;      /* -1 while delayed */
    int cycle;
    bool loop;      /* rev 241: replay from frame 0 when the seq ends */
    /* The scene element this graphic is drawn as, or -1: it is not drawn, or it
     * is merged onto the actor's own model ([features] actor_spotanims). The
     * App makes and drops it; the actor's despawn queues its removal, and a
     * rebuild claims it, as any entity's. */
    int element_id;
    int element_spotanim_id; /* the graphic `element_id` was made for */
    bool element_pickable;   /* a click on `element_id` is one on the actor */
};

/* The wire's graphic slot is a byte. */
#define WORLD_SPOTANIM_SLOT_MAX 256

/*
 * An actor's attached graphics, one per graphic slot the wire has named for
 * it: the rev-239 actor keeps them in a table keyed by the slot byte
 * (class105.field1512, a class622 of class453, written by method3677: the
 * slot's graphic is replaced, or removed by -1 / 65535), any of the 256, as
 * many as are sent. Here a list sorted by slot, grown on ToriMem_Scene as
 * slots are named (at most WORLD_SPOTANIM_SLOT_MAX entries); a graphic that
 * ended or was cleared keeps its slot's entry with id -1. The row owns it:
 * freed at its despawn and World_Free.
 */
struct WorldEntityFacet_EntitySpotanims
{
    struct WorldEntityFacet_EntitySpotanim* items;
    int count;
    int cap;
};

/**
 * Tile route queue for player/NPC movement.
 *
 * route[0] holds the entity's authoritative tile; new steps are prepended at 0
 * and older waypoints shift toward higher indices. route_length is the number
 * of queued tiles (0 = idle). Each tick the draw position moves toward
 * route[route_length - 1]; when it arrives, route_length is decremented.
 *
 * route_step[i] is the step's WORLD_PATHSTEP_* (walk, run or crawl) -- rev-239
 * class174, which the mover reads to double or halve the step's speed. Queue
 * depth is capped at 9.
 * Coordinates are world tiles; draw position uses 128 sub-tile units per tile.
 */
struct WorldEntityFacet_Pathing
{
    uint8_t route_length;
    uint8_t route_x[10];
    uint8_t route_z[10];
    uint8_t route_step[10];
    /*
     * Set by spawn, cleared by the first positional op. While it is set the
     * entity has no position the server has confirmed, and its first
     * placement is a teleport whatever the wire's jump bit says.
     *
     * The reference gets this by accident: it constructs a fresh entity with a
     * zeroed route, so the "walk if within 8 tiles" test in its teleport()
     * measures from tile 0,0 and always fails. This port spawns the entity on
     * the local player's tile (the only origin it has), which put the 8-tile
     * test right next to the destination -- every npc or player added within
     * 8 tiles with jump=0 (the LostCity servers' normal add) appeared at the
     * local player's feet and walked out to its tile.
     */
    uint8_t unplaced;
};

/* Bit-packed tile coords: 9 bits x, 9 bits z, 4 bits level. */
struct WorldEntityFacet_GridPosition
{
    int x : 9;
    int z : 9;
    int level : 4;
};

/*
 * Sub-tile position (128 units per tile).
 *
 * `x`/`z` are the integer position every consumer reads -- rev-239
 * class105.field1474 / field1475. `fx`/`fz` are the same position carried at
 * full precision (field1517 / field1465), and they are what the per-FRAME
 * mover integrates: a render frame is not a whole 20ms client cycle, so the
 * distance walked in one is fractional. Rounding that away per frame is what
 * an integer-only mover does, and it is why the old cycle-quantised port
 * lurched -- see World_MoversAdvance.
 *
 * Invariant: x == (uint32_t)fx and z == (uint32_t)fz. Anything that moves an
 * entity outright (spawn, teleport, scene rebase) must write both, which is
 * what World_DrawPositionSet is for.
 */
struct WorldEntityFacet_DrawPosition
{
    uint32_t x;
    uint32_t z;
    uint32_t y;
    float fx;
    float fz;
};

/** Set both halves of a draw position at once (see the invariant above). */
static inline void
World_DrawPositionSet(
    struct WorldEntityFacet_DrawPosition* draw_position,
    int x,
    int z)
{
    draw_position->x = (uint32_t)x;
    draw_position->z = (uint32_t)z;
    draw_position->fx = (float)x;
    draw_position->fz = (float)z;
}

/**
 * Which world view actually DRAWS this actor, and where it stands in that
 * view's own scene-local fine coordinates (SAILING_PLAN C5.1).
 *
 * The actor record itself never leaves the world that owns it — the server
 * reports every player in root coordinates, projected onto the hull if they
 * are aboard — so `grid_position`/`draw_position` stay authoritative and this
 * facet is purely the rendering answer to "whose deck is under their feet".
 *
 * `view_id` 0 is the root, and then `x`/`z` are simply `draw_position`, which
 * is why an all-zero facet is the correct default for an actor spawned before
 * any boat exists. A non-zero id means the actor's scene element is tagged
 * TORIDRAW_SCENE_POOL_DYNAMIC_VIEW(view_id) and is registered with THAT view's
 * painter at (x >> 7, z >> 7); the descent transform carries it back into root
 * space at emit time.
 */
/* World_PlayerParkWalking's tile offset (WorldEntityFacet_ViewPlacement). */
#define WORLD_PARK_WALK_PAD 64

struct WorldEntityFacet_ViewPlacement
{
    int16_t view_id;
    int x;
    int z;
    /**
     * The view whose STAGING rectangle the wire says this actor's absolute
     * coordinates are inside, or 0 (root) — set by the entity-info executor
     * when it rebases an absolute position, read by the per-tick routing pass.
     *
     * When non-zero, `grid_position`/`draw_position` and the route queue are
     * VIEW-LOCAL (relative to that view's base) rather than root-scene-local:
     * a rider's deck tiles live hundreds of squares off the map, and the
     * uint8_t route arrays physically cannot carry them root-relative. The
     * deob stores aboard actors view-locally for the same reason
     * (docs/archive/2026-08/SAILING.md §5.1: actors carry view-local fine coordinates).
     */
    int16_t home_view;
    /**
     * The wire's absolute tile for this actor (deob class286 field3805 /
     * field3807), kept through every coordinate op the entity-info stream
     * applies: a placement sets it, a delta or a step moves it. `has_abs` is
     * 0 until the first placement.
     *
     * Membership is recomputed from it EVERY tick (deob class109.method3807 →
     * method3823: each view's rectangle tested against each player), not only
     * when a coordinate arrives: a recorder logs in standing on a deck whose
     * view spawns later in the same tick (RSProx 4281), and stands still from
     * then on. The route queue cannot answer the question -- its uint8_t
     * tiles truncate a deck coordinate taken root-relative.
     */
    int16_t abs_x;
    int16_t abs_z;
    uint8_t has_abs;
    /**
     * Placed, inside a rebuild's window, on a tile outside the
     * scene that is drawn (game/rs_scene_frame.h, `translate`): the route
     * head is 255, nothing is drawn, and abs_x/abs_z (kept, has_abs) are
     * where it is. The swap places it from them (App_WorldRebuildShift).
     * Its seq and spot anims run on; an exact move it has is kept with its
     * tiles absolute (`exact_abs_*`, `has_exact_abs`), not run while parked,
     * and given back to it in the new scene's tiles at the swap.
     */
    uint8_t parked;
    /* Parked by a step that walked it off the drawn scene, not by a
     * placement (rs_entity_apply.c player_step): for the local player the
     * window ends there (App_WorldJobPoll). */
    uint8_t parked_by_step;
    /* Parked WALKING (World_PlayerParkWalking): its route queue and draw
     * position as they were, in tiles WORLD_PARK_WALK_PAD past the drawn
     * scene's south-west corner (so a uint8 tile holds -PAD..255-PAD), and
     * the steps it took since -- the swap puts it back mid-walk instead of
     * down on its tile. */
    uint8_t has_park_walk;
    struct WorldEntityFacet_Pathing park_walk_pathing;
    int16_t park_walk_base_x;
    int16_t park_walk_base_z;
    int park_walk_draw_x;
    int park_walk_draw_z;
    int16_t park_walk_grid_x;
    int16_t park_walk_grid_z;
    uint8_t has_exact_abs;
    int16_t exact_abs_start_x;
    int16_t exact_abs_start_z;
    int16_t exact_abs_end_x;
    int16_t exact_abs_end_z;
};

struct WorldEntityFacet_OrientationPYR
{
    uint16_t pitch;
    uint16_t yaw;
    uint16_t roll;
};

struct WorldEntityFacet_Orientation
{
    uint16_t yaw;
    uint16_t dst_yaw;
};

struct WorldEntityFacet_Action
{
    uint16_t code;
    char name[32];
};

/* Server-driven facing (reference ClientEntity.faceEntity / faceSquareX/Z).
 * The two are independent, not alternatives: an entity can be locked onto a
 * target *and* carry a pending square, and the reference applies both in that
 * order every tick (Client.ts entityFace, 3932). */
#define WORLD_FACING_ENTITY_NONE (-1)
/* faceEntity values >= this are player slots (value - 32768); below it, npc
 * slots (reference Client.ts:3937/3949). */
#define WORLD_FACING_PLAYER_BASE 32768

struct WorldEntityFacet_Facing
{
    /** Server slot of the locked-on entity, WORLD_FACING_ENTITY_NONE if any. */
    int entity_id;
    /** Pending face-coord, as the wire sends it: absolute half-tiles
     *  ((tile << 1) + 1). 0,0 = none — the reference's sentinel, and the
     *  reason this is stored raw rather than converted to a scene tile
     *  (scene tile 0 is a legitimate target). Cleared once consumed, unless
     *  `hold_square`. */
    int square_x;
    int square_z;
    /** The face-coord is a held target, aimed at every eligible cycle until
     *  the next facing block replaces it, not a one-shot turn: rev-239
     *  method6710 only clears the face's instant flag after aiming
     *  (class105.method3531(false)), and the coord (class44.field293) stays
     *  until a new block (class44.method875) or a world reset
     *  (class105.method3668). Set for an npc's rev-241 facing block; an
     *  exact move that wrote its own yaw over the turn on its last cycle no
     *  longer loses it (Ezekiel's finale, RSProx 4301 [204] -> [206]).
     *  Players keep the one-shot turn until the server sends the reset
     *  Jagex sends as a walk starts (RSProx 4286: 17 of them). */
    bool hold_square;
    /** Angle used while an entity target is temporarily absent, or the direct
     * Face.Angle target. -1 means no fallback/direct angle is pending. */
    int16_t fallback_angle;
    /** One-shot revision-239 Face.Angle request. It waits for route idle in
     * movement mode 0 and is consumed immediately in mode 1. */
    int16_t direct_angle;
    /** Face immediately instead of stepping by turn_speed. */
    bool instant;
    /** Revision-239 Face header low bits. Mode 1 allows a loc/direct facing
     * request to take effect while a route is active; mode 0 waits for idle. */
    bool face_during_movement;
    /** NpcType.turnspeed (players: 32). 0 = the entity never turns and
     *  entityFace returns immediately. */
    int16_t turn_speed;
    /** Consecutive cycles spent mid-turn (rev-239 field1513, Statics.method1).
     *  A turn that has lasted more than 25 cycles keeps its turn-on-the-spot
     *  seq on the cycle it lands. */
    uint16_t turn_cycles;
    /** NpcType opcode 109 (rev-239 class405.field5146 cleared): no speed-2
     *  slowdown while turning, and the queue catch-up rungs one tile earlier
     *  (6 at depth > 1, 8 at > 2). false for players and for every npc that
     *  does not state it. */
    bool no_rotation_flag;
};

#define WORLD_ENTITY_DAMAGE_SLOTS 4

struct WorldEntityFacet_Combat
{
    /** The splat's number and hitsplat type, as wide as the wire's smarts
     *  (up to 32767): a byte drew Ezekiel's heal of 300 as 44 (300 & 0xFF),
     *  and every splat past 255 the same. */
    int damage_values[WORLD_ENTITY_DAMAGE_SLOTS];
    int16_t damage_types[WORLD_ENTITY_DAMAGE_SLOTS];
    int damage_start_cycles[WORLD_ENTITY_DAMAGE_SLOTS];
    int damage_cycles[WORLD_ENTITY_DAMAGE_SLOTS];
    int combat_cycle;
    int16_t health;
    int16_t total_health;
    /*
     * The overhead health bar, when the server sent one (reference
     * HealthBarUpdate). Distinct from health/total_health above, which are the
     * gameplay hitpoints a legacy dat1 hitsplat block carries: a HEADBAR block
     * carries no hitpoints at all, only a fill fraction of the healthbar
     * type's own `width`, and how that becomes a pixel span is the type's
     * business. See src/game/rs_healthbar.h.
     *
     * The reference keeps up to four bars per entity, each with up to four
     * queued updates, sorted by the type's draw order. One is kept here
     * because one is what the protocol sends: both encoders write a single
     * bar, and the extras only ever appear in the block's count.
     *
     * `healthbar_type < 0` means no bar, and is the state a dat1 session never
     * leaves -- there the legacy fields above drive the old 30-wide rectangle.
     */
    int16_t healthbar_type;
    /** loopCycle + startDelay: when the fill starts moving. */
    int healthbar_start_cycle;
    /** Cycles the fill takes to travel; 0 = it is already at end_fill. */
    int healthbar_duration;
    int16_t healthbar_start_fill;
    int16_t healthbar_end_fill;
    /** start_cycle + duration + the type's persist window. */
    int healthbar_end_cycle;
    /**
     * The fill on screen when a bar that starts LATER arrived, or -1 for none.
     * A hit riding a projectile sends its bar with the rest of the flight as
     * the start delay; until then the reference keeps drawing the update it
     * already had (HealthBar.get takes the newest update whose cycle has come),
     * so the bar does not drop while the arrow is in the air. Only meaningful
     * while `cycle < healthbar_start_cycle`.
     */
    int16_t healthbar_held_fill;
};

struct WorldEntityFacet_Appearance
{
    /* Effective equipment/kit layer used for rendering. */
    int slots[12];
    /* Revision-239's body-underneath layer. IF_SETPLAYERMODEL_SELF(false)
     * copies this over slots, exactly as PlayerComposition does. Classic
     * appearances populate it with the same values as slots. */
    int identkit[12];
    int colors[5];
};

/* Overhead chat (reference ClientEntity.chatMessage/chatColour/chatEffect/
 * chatTimer). timer counts down from 150 each cycle; at 0 the message is gone
 * and nothing is drawn. colour/effect select the render style (see
 * drawEntities, Client.ts:4958). The message is UTF-8, at most
 * WORLD_ENTITY_CHAT_MAXLEN - 1 bytes, and lives in the World's mover text
 * (World_ChatText) while it shows: `text` is its handle, MOVER_TEXT_NONE when
 * there is none. */
#define WORLD_ENTITY_CHAT_MAXLEN 100
/** The colours of a line in a pattern of the speaker's own ("pattern04a:"). */
#define WORLD_ENTITY_CHAT_PATTERN_MAX 8

struct WorldEntityFacet_Chat
{
    uint16_t text;
    int16_t timer;
    uint8_t colour;
    uint8_t effect;
    /** Numbers into the client's table of pattern colours
     *  (game/rs_overhead_speech.h); 0 of them: `colour` says it all. */
    uint8_t pattern_length;
    uint8_t pattern[WORLD_ENTITY_CHAT_PATTERN_MAX];
};

#endif
