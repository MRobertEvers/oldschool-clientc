#include "world.h"
#include "world_set.h"
#include "torirs_env.h"

#include "entity_facets.h"

#include "features/features.h"

#include <assert.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "log/torirs_log.h"

/* Rev-239 Statics.method6312: radians to the 2048-step yaw unit.  Keep the
 * gamepack's full double precision; the dated Client-TS value maps north/east
 * one yaw unit away from the same cardinals used by route movement. */
#define WORLD_YAW_FROM_RADIANS 325.94932345220167

struct World_MoverInfo
{
    struct World* world;
    struct WorldEntityFacet_Pathing* pathing;
    struct WorldEntityFacet_DrawPosition* draw_position;
    struct WorldEntityFacet_GridPosition* grid_position;
    struct WorldEntityFacet_Orientation* orientation;
    struct WorldEntityFacet_IdleAnimations* idle;
    struct WorldEntityFacet_Animation* animation;
    struct WorldEntityFacet_Facing* facing;
    struct WorldEntityFacet_ViewPlacement const* placement;
    int size_x;
    int size_z;
};

static int anim_step_active(struct WorldEntityFacet_AnimationStep const* step);
static bool World_MoverHeldByAnim(struct World_MoverInfo* info, bool bank_held_cycle);

/*
 * Is this world on rev-239's actor model?
 *
 * The mover enum is the era seam for everything an actor does on the cycle
 * clock, not only for how it travels: under FRAME_DELTA the per-cycle pass is
 * rev-239's class105.method3606 (facing, then move, then the off-scene reset,
 * then the turn), and under CYCLE_INTEGER it is Client-TS moveEntity (move,
 * then facing and turn together). The two orders pick different walk
 * sequences for the same input, so they cannot be mixed -- see
 * World_CycleActor.
 */
static bool
World_ActorModelRev239(struct World const* world)
{
    return World_MoverModel(world) == TORIRS_MOVER_FRAME_DELTA;
}

#define cycle_seq_preanim_move World_SeqPreanimMove
#define cycle_seq_postanim_move World_SeqPostanimMove

/*
 * Route-step speed, in draw units per 20ms client cycle.
 *
 * rev-239 class105.method3520 / method3611 -- both movers select the speed
 * with this identical block, which is why it is one function here.
 *
 *   4          walking
 *   2          while still turning toward the step, but only for an entity
 *              free to turn: one locked onto a face target keeps full speed
 *   6 / 8      the queue has run 3 / 4 deep -- the entity is BEHIND where the
 *              server says it stands and closes the gap
 *   8          catching up the cycles a DELAYMOVE seq held it still for
 *   x2         the step arrived as a run step
 *   /2         the step arrived as a crawl step (rev-239 only; the 2004
 *              wire cannot say crawl)
 *
 * The 6/8 rungs are not decoration and must not be capped back to walking
 * speed: 30 cycles at speed 4 covers 120 of a tile's 128 units, so an entity
 * walking without pause falls 8 units further behind every server tick. The
 * reference lets the queue depth pull it back; a cap leaves it drifting until
 * the queue overflows, which is what read as the player "stuttering" behind a
 * moving target.
 *
 * An NPC whose record carries config opcode 109 (class405.field5146 cleared)
 * takes the other branch of the same block on rev-239: no speed-2 turn, and
 * the 6/8 thresholds one tile earlier (>1 / >2 rather than >2 / >3). The 2004
 * client has no such opcode.
 */
static int
World_MoverStepSpeed(
    struct World_MoverInfo const* info,
    int route_length,
    bool consume_delay_move)
{
    int move_speed = 4;

    if( !info->facing->no_rotation_flag || !World_ActorModelRev239(info->world) )
    {
        if( info->orientation->yaw != info->orientation->dst_yaw &&
            info->facing->entity_id == WORLD_FACING_ENTITY_NONE && info->facing->turn_speed != 0 )
            move_speed = 2;
        if( route_length > 2 )
            move_speed = 6;
        if( route_length > 3 )
            move_speed = 8;
    }
    else
    {
        if( route_length > 1 )
            move_speed = 6;
        if( route_length > 2 )
            move_speed = 8;
    }
    if( info->animation->anim_delay_move > 0 && route_length > 1 )
    {
        move_speed = 8;
        /* method3520 consumes a held cycle; method3611 reads the same counter
         * without spending it, because the two run at different rates. */
        if( consume_delay_move )
            info->animation->anim_delay_move--;
    }
    if( info->pathing->route_step[route_length - 1] == WORLD_PATHSTEP_RUN )
        move_speed <<= 1;
    else if( info->pathing->route_step[route_length - 1] == WORLD_PATHSTEP_CRAWL )
        move_speed >>= 1;

    return move_speed;
}

/*
 * The yaw that faces the next queued tile from where the actor is drawn.
 *
 * rev-239 class105.method3534 and the 2004 routeMove block are the same table
 * except for one cell: an actor already standing on the tile. Client-TS writes
 * 0 there (south); rev-239 answers -1, "no opinion", and the facing pass keeps
 * whatever it had. `same_tile_yaw` is that cell.
 */
static int
World_MoverRouteYaw(
    struct World_MoverInfo const* info,
    int same_tile_yaw)
{
    int route_length = info->pathing->route_length;
    int x = (int)info->draw_position->x;
    int z = (int)info->draw_position->z;
    int dstX;
    int dstZ;

    assert(route_length > 0);
    dstX = info->pathing->route_x[route_length - 1] * 128 + info->size_x * 64;
    dstZ = info->pathing->route_z[route_length - 1] * 128 + info->size_z * 64;
    if( x < dstX )
    {
        if( z < dstZ )
            return 1280;
        if( z > dstZ )
            return 1792;
        return 1536;
    }
    if( x > dstX )
    {
        if( z < dstZ )
            return 768;
        if( z > dstZ )
            return 256;
        return 512;
    }
    if( z < dstZ )
        return 1024;
    if( z > dstZ )
        return 0;
    return same_tile_yaw;
}

/*
 * rev-239 method3520's speed remap: a walk direction becomes its run twin at
 * speed >= 8 and its crawl twin at speed <= 2. An if/else-if chain in the
 * reference, which the early returns reproduce: a direction whose twin is
 * missing falls through to the next comparison rather than stopping.
 */
static int
World_MoverRemapSeq(
    struct WorldEntityFacet_IdleAnimations const* idle,
    int seq,
    int move_speed)
{
    if( move_speed >= 8 )
    {
        if( seq == idle->walkanim && idle->runanim != -1 )
            return idle->runanim;
        if( seq == idle->walkanim_b && idle->runanim_b != -1 )
            return idle->runanim_b;
        if( seq == idle->walkanim_l && idle->runanim_l != -1 )
            return idle->runanim_l;
        if( seq == idle->walkanim_r && idle->runanim_r != -1 )
            return idle->runanim_r;
    }
    else if( move_speed <= 2 )
    {
        if( seq == idle->walkanim && idle->crawlanim != -1 )
            return idle->crawlanim;
        if( seq == idle->walkanim_b && idle->crawlanim_b != -1 )
            return idle->crawlanim_b;
        if( seq == idle->walkanim_l && idle->crawlanim_l != -1 )
            return idle->crawlanim_l;
        if( seq == idle->walkanim_r && idle->crawlanim_r != -1 )
            return idle->crawlanim_r;
    }
    return seq;
}

/*
 * The DELAYMOVE hold -- rev-239 method3520/method3611 both open with it.
 *
 * A primary seq that forbids movement freezes the route where it is and banks
 * a cycle in anim_delay_move for the speed-8 catch-up above.
 *
 * Only a seq KNOWN to be DELAYMOVE holds. rev-239 reads the rule off a SeqType
 * it always has (field5406, loaded synchronously); here a seq can still be
 * loading when the packet lands, and its rule reads -1. Guessing DELAYMOVE for
 * it froze the actor and banked catch-up cycles the reference never banks, so
 * the actor surged at speed 8 once the load landed.
 */
static bool
World_MoverHeldByAnim(struct World_MoverInfo* info, bool bank_held_cycle)
{
    int seq;

    if( !anim_step_active(&info->animation->primary) || info->animation->primary.delay != 0 )
        return false;

    seq = info->animation->primary.anim_id;
    if( info->animation->preanim_route_length > 0 &&
        cycle_seq_preanim_move(info->world, seq) == 0 )
    {
        if( bank_held_cycle )
            info->animation->anim_delay_move++;
        return true;
    }
    if( info->animation->preanim_route_length == 0 &&
        cycle_seq_postanim_move(info->world, seq) == 0 )
    {
        if( bank_held_cycle )
            info->animation->anim_delay_move++;
        return true;
    }
    return false;
}

/**
 * Per client cycle (20ms): rev-239 class105.method3520 / Client-TS routeMove.
 *
 * Chooses the walk/run sequence for the step in progress (and, on the classic
 * lane only, the facing -- rev-239 faced already, in World_EntityFaceTarget),
 * and hands back the secondary seq id (-1 = clear). It deliberately does NOT move
 * the entity -- that is World_MoversAdvance, which runs per render frame. The
 * split is the reference's, and it is the whole of "smooth": movement is
 * integrated against real elapsed time, while the decisions that only change
 * once per cycle stay on the cycle clock.
 */
static int
World_UpdateMoverMovementAndAnimation(struct World_MoverInfo* info)
{
    int seqId = info->idle->readyanim;
    int route_length = info->pathing->route_length;
    if( route_length == 0 )
    {
        info->animation->anim_delay_move = 0;
        goto yaw_turn;
    }

    if( World_MoverHeldByAnim(info, /*bank_held_cycle=*/true) )
        return seqId;

    int x = (int)info->draw_position->x;
    int z = (int)info->draw_position->z;
    int dstX = info->pathing->route_x[route_length - 1] * 128 + info->size_x * 64;
    int dstZ = info->pathing->route_z[route_length - 1] * 128 + info->size_z * 64;

    /*
     * Too far to walk: put the entity there.
     *
     * The threshold is the era's. rev-239 tests `max(|dx|, |dz|) > 288` against
     * the *float* position; the 2004 client tests each axis against 256 on the
     * integer one. 256 is a quarter-tile short of covering a two-tile run step
     * taken from a fractional position, which is an ordinary state under the
     * frame-paced mover and nowhere near one under the cycle mover -- so the
     * two constants are not interchangeable and neither is a rounding of the
     * other.
     */
    if( World_MoverModel(info->world) == TORIRS_MOVER_FRAME_DELTA )
    {
        float dx = (float)dstX - info->draw_position->fx;
        float dz = (float)dstZ - info->draw_position->fz;
        float far = fabsf(dx) > fabsf(dz) ? fabsf(dx) : fabsf(dz);

        /* Both references hand the movement track the readyanim on a snap
         * (method3520's var12 / routeMove's opening secondaryAnim write);
         * clearing it instead left the actor unposed for a cycle. rev-239 also
         * retires the tile in the same pass, so the next cycle steers for the
         * tile behind it rather than re-arriving on this one. */
        if( far > 288.0f )
        {
            World_DrawPositionSet(info->draw_position, dstX, dstZ);
            info->grid_position->x = info->pathing->route_x[route_length - 1];
            info->grid_position->z = info->pathing->route_z[route_length - 1];
            info->pathing->route_length--;
            if( info->animation->preanim_route_length > 0 )
                info->animation->preanim_route_length--;
            return seqId;
        }
    }
    else if( dstX - x > 256 || dstX - x < -256 || dstZ - z > 256 || dstZ - z < -256 )
    {
        World_DrawPositionSet(info->draw_position, dstX, dstZ);
        info->grid_position->x = info->pathing->route_x[route_length - 1];
        info->grid_position->z = info->pathing->route_z[route_length - 1];
        return seqId;
    }

    /* Client-TS steers here. rev-239 does not: its facing pass already ran
     * this cycle (method6710, World_EntityFaceTarget) and chose the route
     * direction only if nothing outranked it, so the walk sequence below is
     * picked against the face target, not against the step. */
    if( !World_ActorModelRev239(info->world) )
        info->orientation->dst_yaw = (uint16_t)World_MoverRouteYaw(info, 0);

    int deltaYaw = (info->orientation->dst_yaw - info->orientation->yaw) & 0x7ff;
    if( deltaYaw > 1024 )
        deltaYaw -= 2048;

    seqId = info->idle->walkanim_b;
    if( deltaYaw >= -256 && deltaYaw <= 256 )
        seqId = info->idle->walkanim;
    else if( deltaYaw >= 256 && deltaYaw < 768 )
        seqId = info->idle->walkanim_r;
    else if( deltaYaw >= -768 && deltaYaw <= -256 )
        seqId = info->idle->walkanim_l;

    if( seqId == -1 )
        seqId = info->idle->walkanim;

    /* Speed 8 is a run whatever queued the step: an entity closing a queue
     * backlog runs, which is how both references show a walk that has fallen
     * behind (method3520's `var20 >= 8` remap, Client.ts's `moveSpeed >= 8`).
     * Client-TS only ever swaps the forward walk; rev-239 swaps every
     * direction, and crawls at speed <= 2. */
    int move_speed = World_MoverStepSpeed(info, route_length, /*consume_delay_move=*/true);
    if( World_ActorModelRev239(info->world) )
        seqId = World_MoverRemapSeq(info->idle, seqId, move_speed);
    else if( move_speed >= 8 && seqId == info->idle->walkanim && info->idle->runanim != -1 )
        seqId = info->idle->runanim;

    /*
     * Classic only: spend the speed here, on the cycle clock, because there is
     * no frame mover under that era to spend it. Under FRAME_DELTA this pass
     * decides and World_MoverAdvance travels, and doing both would move the
     * entity twice.
     */
    if( World_MoverModel(info->world) == TORIRS_MOVER_CYCLE_INTEGER )
    {
        if( x < dstX )
        {
            x += move_speed;
            if( x > dstX )
                x = dstX;
        }
        else if( x > dstX )
        {
            x -= move_speed;
            if( x < dstX )
                x = dstX;
        }
        if( z < dstZ )
        {
            z += move_speed;
            if( z > dstZ )
                z = dstZ;
        }
        else if( z > dstZ )
        {
            z -= move_speed;
            if( z < dstZ )
                z = dstZ;
        }
        World_DrawPositionSet(info->draw_position, x, z);
    }

    /* Under FRAME_DELTA the frame mover retires a step the moment it lands on
     * it, so this only covers the entity that was already standing exactly on
     * its next tile when the step arrived. Under CYCLE_INTEGER it is the one
     * and only retirement. */
    if( x == dstX && z == dstZ )
    {
        /* route_length is a uint8_t: decrementing it at 0 wraps to 255, and a
         * `< 0` clamp after the decrement can never fire. Guard the decrement,
         * the way preanim_route_length below already does. */
        if( info->pathing->route_length > 0 )
            info->pathing->route_length--;
        info->grid_position->x = info->pathing->route_x[0];
        info->grid_position->z = info->pathing->route_z[0];
        if( info->animation->preanim_route_length > 0 )
            info->animation->preanim_route_length--;
    }

yaw_turn:;
    return seqId;
}

/*
 * Per render frame: rev-239 class105.method3611, driven by client.method2324
 * with `elapsed_ns / 2.0e7` -- elapsed time expressed in 20ms client cycles,
 * fractional.
 *
 * The loop is the reference's: walk toward the next queued tile, and when the
 * frame's budget carries the entity *past* it, retire that tile and spend the
 * remainder on the one behind it. That carry is what keeps a route continuous
 * across a frame boundary instead of quantising every step to a whole cycle.
 */
static void
World_MoverAdvance(
    struct World_MoverInfo* info,
    float cycles)
{
    /* Held once, before the loop, exactly as method3611 does: the seq gates the
     * whole frame, not each tile of it. The cycle mover is what banks the held
     * cycle for the catch-up; doing it here as well would bank once per frame. */
    if( World_MoverHeldByAnim(info, /*bank_held_cycle=*/false) )
        return;

    while( info->pathing->route_length > 0 && cycles > 0.0f )
    {
        int route_length = info->pathing->route_length;
        float fx = info->draw_position->fx;
        float fz = info->draw_position->fz;
        int dstX = info->pathing->route_x[route_length - 1] * 128 + info->size_x * 64;
        int dstZ = info->pathing->route_z[route_length - 1] * 128 + info->size_z * 64;
        int move_speed = World_MoverStepSpeed(info, route_length, /*consume_delay_move=*/false);
        float step = (float)move_speed * cycles;
        float leftover = 0.0f;

        if( fx < (float)dstX )
        {
            info->draw_position->fx += step;
            if( info->draw_position->fx > (float)dstX )
            {
                leftover = (info->draw_position->fx - (float)dstX) / (float)move_speed;
                info->draw_position->fx = (float)dstX;
            }
        }
        else if( fx > (float)dstX )
        {
            info->draw_position->fx -= step;
            if( info->draw_position->fx < (float)dstX )
            {
                leftover = ((float)dstX - info->draw_position->fx) / (float)move_speed;
                info->draw_position->fx = (float)dstX;
            }
        }
        /*
         * The z overshoot is measured the WRONG way round, on purpose. rev-239
         * computes it as `(dst - z) / speed` past a northward tile and
         * `(z - dst) / speed` past a southward one -- both negative -- so its
         * `Math.max` always keeps the x carry and a pure north/south step drops
         * the rest of the frame at every tile. Read from the bytecode of
         * method3611 (fsub operand order), not the decompile. A diagonal does
         * not notice: its x overshoot is the same size and carries.
         */
        if( fz < (float)dstZ )
        {
            info->draw_position->fz += step;
            if( info->draw_position->fz > (float)dstZ )
            {
                float slack = ((float)dstZ - info->draw_position->fz) / (float)move_speed;
                leftover = leftover > slack ? leftover : slack;
                info->draw_position->fz = (float)dstZ;
            }
        }
        else if( fz > (float)dstZ )
        {
            info->draw_position->fz -= step;
            if( info->draw_position->fz < (float)dstZ )
            {
                float slack = (info->draw_position->fz - (float)dstZ) / (float)move_speed;
                leftover = leftover > slack ? leftover : slack;
                info->draw_position->fz = (float)dstZ;
            }
        }

        cycles = leftover;
        info->draw_position->x = (uint32_t)(int)info->draw_position->fx;
        info->draw_position->z = (uint32_t)(int)info->draw_position->fz;

        if( (int)info->draw_position->x == dstX && (int)info->draw_position->z == dstZ )
        {
            info->pathing->route_length--;
            info->grid_position->x = info->pathing->route_x[0];
            info->grid_position->z = info->pathing->route_z[0];
            if( info->animation->preanim_route_length > 0 )
                info->animation->preanim_route_length--;
        }
        else
        {
            /* Did not arrive, so the budget is spent. */
            break;
        }
    }
}

/*
 * Which way should the actor face: rev-239 Statics.method6710, and the
 * target half of Client-TS entityFace. Sets dst_yaw; the turn toward it is
 * World_EntityTurn.
 *
 * Source precedence is method6710's: a consumable direct angle first, then a
 * pending location, then an entity target (or, with the target gone, its
 * fallback angle). Only the first eligible source is applied in a cycle.
 *
 * Two things only rev-239 does here:
 *
 *  - The route direction is the LAST fallback (method3534), taken only when no
 *    source above produced a yaw, the movement mode is 0 (method3536), and no
 *    DELAYMOVE seq is holding the route. Client-TS instead steers inside
 *    routeMove, before any of this, and lets these sources overwrite it. In
 *    mode 1 rev-239 never steers by the route at all: an actor told to face a
 *    direction keeps facing it for the whole walk.
 *  - A source that arrived flagged instant snaps the yaw on the spot (the
 *    `var4` tail of method6710), before the mover picks a walk sequence. Only
 *    the angle and location sources carry the flag there.
 */
static void
World_EntityFaceTarget(struct World_MoverInfo* info)
{
    struct World* world = info->world;
    struct WorldEntityFacet_Facing* facing = info->facing;
    struct WorldEntityFacet_ViewPlacement const* placement = info->placement;
    struct WorldEntityFacet_Orientation* orientation = info->orientation;
    struct WorldEntityFacet_Pathing const* pathing = info->pathing;
    struct WorldEntityFacet_Animation const* animation = info->animation;
    bool const rev239 = World_ActorModelRev239(world);
    int dst_x;
    int dst_z;
    /* Cross-frame facing (SAILING): all direction math below runs in the
     * ROOT frame — an aboard facer's position is pushed out through the
     * hull first — and the resulting yaw has the facer's FRAME yaw (the
     * hull's angle) taken back out before it goes on the element, because a
     * homed actor's element yaw is deck-frame and the descent adds the
     * hull's yaw at draw. Root actors: identity, offset 0. */
    int self_x = (int)info->draw_position->x;
    int self_z = (int)info->draw_position->z;
    int frame_yaw = 0;
    bool applied = false;
    bool snap = false;

    /* Client-TS entityFace returns before choosing anything for an actor that
     * cannot turn. method6710 has no such test: the yaw still never moves
     * (the turn steps by 0), but dst_yaw does, and the walk sequence reads it. */
    if( !rev239 && facing->turn_speed == 0 )
        return;
    /* A world in no set has no decks: every actor is a root actor. */
    if( placement && world->set )
        WorldSet_ActorRootFrame(world->set, placement, &self_x, &self_z, &frame_yaw);

    /* class105.method3650 + method3537: a direct angle is one-shot, but mode
     * 0 defers it while walking whereas mode 1 permits it during a route. */
    if( facing->direct_angle >= 0 &&
        (facing->face_during_movement || pathing->route_length == 0 ||
         animation->anim_delay_move > 0) )
    {
        orientation->dst_yaw = (uint16_t)((facing->direct_angle - frame_yaw) & 0x7ff);
        facing->direct_angle = -1;
        applied = true;
        if( rev239 )
        {
            snap = facing->instant;
            facing->instant = false;
        }
    }

    /* FaceSquare is in absolute half-tiles; `- base - base` converts the
     * doubled coordinate straight into fine units at 64 per half-tile.
     * Applies while standing still, or during a route in movement mode 1
     * (method3565). Client-TS also lets a DELAYMOVE hold release it; rev-239
     * keeps it pending until the route is done. */
    if( !applied && (facing->square_x != 0 || facing->square_z != 0) &&
        (facing->face_during_movement || pathing->route_length == 0 ||
         (!rev239 && animation->anim_delay_move > 0)) )
    {
        int view_base_x = 0;
        int view_base_z = 0;

        /* A homed actor (a rider, a deckhand) faces a square of its own
         * deck: the wire's square is absolute STAGING, its position is
         * view-local, and the deob does this in the actor's own world -- so
         * both stay in the deck frame and no hull yaw comes back out. Pushing
         * only the actor out to the root aimed it at the staging area,
         * hundreds of squares off. */
        if( placement && placement->home_view != 0 && world->set &&
            WorldSet_ViewBase(world->set, placement->home_view, &view_base_x, &view_base_z) )
        {
            dst_x = (int)info->draw_position->x -
                    (facing->square_x - view_base_x - view_base_x) * 64;
            dst_z = (int)info->draw_position->z -
                    (facing->square_z - view_base_z - view_base_z) * 64;
            if( dst_x != 0 || dst_z != 0 )
                orientation->dst_yaw =
                    (uint16_t)(((int)(atan2((double)dst_x, (double)dst_z) *
                                      WORLD_YAW_FROM_RADIANS)) &
                               0x7ff);
        }
        else
        {
        dst_x = self_x -
                (facing->square_x - world->_base_tile_x - world->_base_tile_x) * 64;
        dst_z = self_z -
                (facing->square_z - world->_base_tile_z - world->_base_tile_z) * 64;
        if( dst_x != 0 || dst_z != 0 )
            orientation->dst_yaw =
                (uint16_t)((((int)(atan2((double)dst_x, (double)dst_z) *
                                        WORLD_YAW_FROM_RADIANS)) -
                            frame_yaw) &
                           0x7ff);
        }
        if( !facing->hold_square )
        {
            facing->square_x = 0;
            facing->square_z = 0;
        }
        applied = true;
        if( rev239 )
        {
            snap = facing->instant;
            facing->instant = false;
        }
    }

    if( !applied && facing->entity_id != WORLD_FACING_ENTITY_NONE )
    {
        struct WorldEntityFacet_DrawPosition const* target = NULL;
        struct WorldEntityFacet_ViewPlacement const* target_placement = NULL;
        if( facing->entity_id < WORLD_FACING_PLAYER_BASE )
        {
            struct WorldEntity_NPC* npc =
                World_NpcGetByServerSlot(world, facing->entity_id);
            if( npc )
            {
                target = &npc->draw_position;
                target_placement = &npc->view_placement;
            }
        }
        else
        {
            struct WorldEntity_Player* player = World_PlayerGetByServerPid(
                world, facing->entity_id - WORLD_FACING_PLAYER_BASE);
            if( player )
            {
                target = &player->draw_position;
                target_placement = &player->view_placement;
            }
        }
        if( target )
        {
            int target_x = (int)target->x;
            int target_z = (int)target->z;
            int target_frame_yaw = 0;

            if( target_placement && world->set )
                WorldSet_ActorRootFrame(
                    world->set, target_placement, &target_x, &target_z, &target_frame_yaw);
            dst_x = self_x - target_x;
            dst_z = self_z - target_z;
            if( dst_x != 0 || dst_z != 0 )
                orientation->dst_yaw =
                    (uint16_t)((((int)(atan2((double)dst_x, (double)dst_z) *
                                      WORLD_YAW_FROM_RADIANS)) -
                                frame_yaw) &
                               0x7ff);
            applied = true;
        }
        else if( facing->fallback_angle >= 0 )
        {
            orientation->dst_yaw =
                (uint16_t)((facing->fallback_angle - frame_yaw) & 0x7ff);
            applied = true;
        }
    }

    if( !rev239 )
        return;

    /* method6710's `var3 == -1` tail: method3534 behind method3536. The route
     * yaw is taken in the actor's own frame, as the mover always took it. */
    if( !applied && pathing->route_length > 0 && !facing->face_during_movement &&
        !World_MoverHeldByAnim(info, /*bank_held_cycle=*/false) )
    {
        int route_yaw = World_MoverRouteYaw(info, -1);
        if( route_yaw >= 0 )
            orientation->dst_yaw = (uint16_t)route_yaw;
    }
    if( snap )
        orientation->yaw = orientation->dst_yaw;
}

/*
 * Step the yaw toward dst_yaw, and pick the turn-on-the-spot sequence.
 * Returns the secondary seq id to apply, or -1 to leave it alone.
 *
 * Client-TS entityFace's tail: one `turnanim`, played while an idling actor
 * has not finished turning, and an instant flag that snaps the turn.
 *
 * rev-239 Statics.method1: the seq follows the turn's DIRECTION -- turnanim
 * toward a lower yaw, turnanim_r toward a higher -- and is kept on the cycle
 * the turn lands once the turn has lasted more than 25 cycles. The instant
 * snap already happened in World_EntityFaceTarget.
 */
static int
World_EntityTurn(struct World_MoverInfo* info)
{
    struct WorldEntityFacet_Facing* facing = info->facing;
    struct WorldEntityFacet_Orientation* orientation = info->orientation;
    struct WorldEntityFacet_IdleAnimations const* idle = info->idle;
    struct WorldEntityFacet_Animation const* animation = info->animation;
    int remaining_yaw = (orientation->dst_yaw - orientation->yaw) & 0x7ff;

    if( World_ActorModelRev239(info->world) )
    {
        int dir;
        bool still_turning = true;

        if( remaining_yaw == 0 )
        {
            facing->turn_cycles = 0;
            return -1;
        }
        if( facing->turn_cycles < UINT16_MAX )
            facing->turn_cycles++;
        dir = remaining_yaw > 1024 ? -1 : 1;
        orientation->yaw = (uint16_t)(orientation->yaw + facing->turn_speed * dir);
        if( remaining_yaw < facing->turn_speed || remaining_yaw > 2048 - facing->turn_speed )
        {
            orientation->yaw = orientation->dst_yaw;
            still_turning = false;
        }
        orientation->yaw &= 0x7ff;

        if( facing->turn_speed > 0 &&
            animation->secondary.anim_id == (int32_t)idle->readyanim &&
            (facing->turn_cycles > 25 || still_turning) )
        {
            if( dir == -1 && idle->turnanim != -1 )
                return idle->turnanim;
            if( dir == 1 && idle->turnanim_r != -1 )
                return idle->turnanim_r;
            return idle->walkanim;
        }
        return -1;
    }

    if( facing->turn_speed == 0 )
        return -1;
    if( remaining_yaw == 0 )
    {
        facing->instant = false;
        return -1;
    }

    if( facing->instant )
    {
        orientation->yaw = orientation->dst_yaw;
        facing->instant = false;
        return -1;
    }

    if( remaining_yaw < facing->turn_speed || remaining_yaw > 2048 - facing->turn_speed )
        orientation->yaw = orientation->dst_yaw;
    else if( remaining_yaw > 1024 )
        orientation->yaw = (uint16_t)(orientation->yaw - facing->turn_speed);
    else
        orientation->yaw = (uint16_t)(orientation->yaw + facing->turn_speed);
    orientation->yaw &= 0x7ff;

    if( animation->secondary.anim_id == (int32_t)idle->readyanim &&
        orientation->yaw != orientation->dst_yaw )
        return idle->turnanim != -1 ? idle->turnanim : idle->walkanim;
    return -1;
}

/* The seq table's readers (world_seq_table.h), under this file's old names. */
#define cycle_seq_frame_count World_SeqFrameCount
#define cycle_seq_frame_duration World_SeqFrameDuration
#define cycle_seq_frame_step World_SeqFrameStep
#define cycle_seq_max_loops World_SeqMaxLoops
#define cycle_seq_stretches World_SeqStretches

static int
anim_step_active(struct WorldEntityFacet_AnimationStep const* step)
{
    return step->anim_id != (int32_t)-1 && step->anim_id != 0;
}

/*
 * One frame crossed -> one frame sound, emitted here rather than sampled by the
 * renderer.
 *
 * The reference notifies its listener from inside this loop (deob
 * Statics.method5261, and method4366 for the frame-length branch), which is why
 * a sound survives both a slow frame -- several cycles stepped at once, every
 * frame in between still announced -- and an action animation covering the
 * looping readyanim underneath it, whose sounds keep playing.
 */
static void
World_EmitAnimFrameSound(
    struct World* world,
    struct WorldEntityFacet_DrawPosition const* draw_position,
    int seq_id,
    int frame)
{
    if( !world->frame_sound_events )
        return;
    /* Most frames are silent: only a crossing that can play a sound is
     * reported (the App picks among the frame's alternatives). */
    if( !World_SeqFrameSounds(world, seq_id, frame) )
        return;
    World_EventPush(
        world,
        (struct World_Event){
            .kind = WorldEventKind_AnimFrameSound,
            .element_id = -1,
            .seq_id = seq_id,
            .frame = frame,
            .x = (int)draw_position->x,
            .z = (int)draw_position->z,
        });
}

/*
 * ONE STEPPER, BOTH TRACKS -- an exact port of the reference's `method4366`
 * (Statics.java:11987), which is what `method5261` calls for a classic-frame
 * sequence and which the entity update runs over the movement track
 * (`field1504`) and the action track (`field1505`) alike.
 *
 *     int var9 = var1 + var7;                       // advance + carried cycle
 *     while (var9 > var5.field4651[var6]) {         // > this frame's duration
 *         var9 -= var5.field4651[var6];             // CARRY the remainder
 *         var6++;
 *         if ((var4 & 0x2) == 0 && var2 != null) var2.method9642(var5, var6, ..);
 *         if (var6 >= var5.field4649.length) {
 *             var8++; var4 |= 0x1;
 *             var6 -= var5.field4652;               // frame -= frameStep
 *             if (var8 >= var5.field4661) var4 |= 0x2;
 *             if (!(var6 >= 0 && var6 < len)) { var4 |= 0x2; var6 = 0; }
 *             if ((var4 & 0x2) == 0) var2.method9642(var5, var6, ..);
 *         }
 *     }
 *
 * Both tracks must go through this one implementation. A secondary track that
 * zeroes the accumulator on every frame advance instead of subtracting the
 * frame's duration is wrong, and the arithmetic of that is not subtle: `cycle`
 * is pre-incremented and the test is `cycle > duration`, so carrying the
 * remainder costs a 3-cycle frame three cycles in the steady state and
 * dropping it costs four. **Every idle and walk animation in the game runs a
 * third slow**, on a different clock from the action animation covering it,
 * and the error scales with the frame duration -- a 1-cycle frame runs at half
 * speed. Xarpus is where it is loudest, because his 4-tick spit cadence cuts
 * to the idle twenty times a minute and it is never where the previous cut
 * left it.
 *
 * It must also use `while`, not `if` (or a track cannot advance more than one
 * frame per call however many cycles it is handed), and wrap through
 * `frameStep`/`maxLoops`, not to frame 0.
 */
enum
{
    WORLD_ANIM_STEP_LOOPED = 0x1,
    WORLD_ANIM_STEP_FINISHED = 0x2,
    WORLD_ANIM_STEP_ADVANCED = 0x4,
};

static int
World_StepAnimationTrack(
    struct World* world,
    struct WorldEntityFacet_AnimationStep* step,
    int cycles,
    struct WorldEntityFacet_DrawPosition const* draw_position,
    int emit_sounds)
{
    int seq = step->anim_id;
    int count = cycle_seq_frame_count(world, seq);
    int frame;
    int accumulated;
    int loop;
    int flags = 0;

    assert(world);
    assert(step);

    /*
     * A seq whose frames are not resident cannot advance and cannot end, so the
     * entity holds frame 0 of it. That is what a corpse stuck in its death pose
     * is: the animation never played and never finished, and both halves are
     * silent -- `count > 0` simply skips the whole block.
     */
    if( count <= 0 )
    {
        if( torirs_env_anim_debug() )
            TORIRS_LOG("anim: seq %d has no frames; held at frame 0\n", seq);
        return 0;
    }

    frame = step->frame;
    accumulated = step->cycle;
    loop = step->loop;
    /* Reference guard: a frame index past the end of the seq resets both. It
     * happens when a track keeps its frame across a seq change. */
    if( frame >= count )
    {
        frame = 0;
        accumulated = 0;
    }

    accumulated += cycles;
    while( accumulated > cycle_seq_frame_duration(world, seq, frame) )
    {
        accumulated -= cycle_seq_frame_duration(world, seq, frame);
        frame++;
        flags |= WORLD_ANIM_STEP_ADVANCED;
        if( !(flags & WORLD_ANIM_STEP_FINISHED) && emit_sounds )
            World_EmitAnimFrameSound(world, draw_position, seq, frame);
        if( frame >= count )
        {
            int frame_step = cycle_seq_frame_step(world, seq);
            loop++;
            flags |= WORLD_ANIM_STEP_LOOPED;
            frame -= frame_step;
            if( loop >= cycle_seq_max_loops(world, seq) )
                flags |= WORLD_ANIM_STEP_FINISHED;
            if( frame < 0 || frame >= count )
            {
                flags |= WORLD_ANIM_STEP_FINISHED;
                frame = 0;
            }
            /* Looped rather than finished: the frame it looped back onto sounds,
             * exactly as the frames before it did. Xarpus' first wing flap is on
             * frame 1 of a looping readyanim, so a loop that emitted nothing on
             * its way round would drop one flap in three. */
            if( !(flags & WORLD_ANIM_STEP_FINISHED) && emit_sounds )
                World_EmitAnimFrameSound(world, draw_position, seq, frame);
        }
    }

    step->frame = (uint16_t)frame;
    step->cycle = (uint16_t)accumulated;
    step->loop = (uint8_t)(loop > 255 ? 255 : loop);
    return flags;
}

/* One client cycle of frame stepping for an entity's animation tracks +
 * attached graphic (exact port of Client.ts entityAnim, 4000-4075). */
/*
 * The freeze windows' half of the animation step (deob Statics.method7852,
 * entity_freeze.h): a window whose start was crossed since it was last looked
 * at starts the freeze -- unless already frozen, the tracks as they are now
 * become what is drawn, the primary only when it plays undelayed (field1510)
 * -- and its reset byte stops the live sequence (method3498). Returns whether
 * a window covers this cycle; the drawing goes when none does.
 */
static bool
World_StepFreeze(
    struct World* world,
    struct WorldEntityFreeze* freeze,
    struct WorldEntityFacet_Animation* anim)
{
    int const now = (int)world->cycle;
    bool started = false;
    bool frozen = false;

    for( int i = 0; i < freeze->count; i++ )
    {
        struct WorldFreezeWindow* w = &freeze->windows[i];

        if( w->start_cycle > w->seen_cycle && w->start_cycle <= now )
        {
            if( !started )
            {
                started = true;
                if( !freeze->frozen )
                {
                    freeze->drawn = *anim;
                    if( !anim_step_active(&anim->primary) || anim->primary.delay != 0 )
                        freeze->drawn.primary.anim_id = (int32_t)-1;
                }
            }
            if( w->reset_seq )
            {
                anim->primary.anim_id = (int32_t)-1;
                anim->primary.frame = 0;
                anim->primary.cycle = 0;
                anim->primary.loop = 0;
                anim->primary.delay = 0;
            }
        }
        frozen |= now >= w->start_cycle && now < w->end_cycle;
        w->seen_cycle = now;
    }
    freeze->frozen = frozen;
    return frozen;
}

static void
World_StepEntityAnimation(
    struct World* world,
    struct WorldEntityFacet_Animation* anim,
    struct WorldEntityFreeze* freeze,
    struct WorldEntityFacet_EntitySpotanim* spots,
    int spot_count,
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_DrawPosition const* draw_position,
    struct WorldEntityFacet_IdleAnimations const* idle)
{
    bool frozen;

    if( anim->held )
        return;

    /* Reference entityAnim clears this at the top every cycle; only an active,
     * un-delayed primary seq below re-asserts it from the seq's stretches flag. */
    anim->needs_forward_draw_padding = 0;

    World_ResolvePendingPrimaryAnimation(world, anim, pathing, idle ? idle->readyanim : -1);
    frozen = World_StepFreeze(world, freeze, anim);

    /*
     * Secondary (idle/walk). The reference steps it first and resets it on the
     * same terms as any other track (`Statics` ~40056):
     *
     *     int var10 = method5261(var1.field1504, 1, field6534, ..);
     *     if ((var10 & 0x2) != 0) method9990(var1.field1504, ..);
     *
     * -- so a movement animation that runs out of loops restarts rather than
     * parking, which is what makes a readyanim loop forever without the wrap
     * being special-cased here.
     */
    /* Frozen: the pose holds (method7852's `if (!var7)`). */
    if( !frozen && anim_step_active(&anim->secondary) )
    {
        int flags =
            World_StepAnimationTrack(world, &anim->secondary, 1, draw_position, 1);
        if( flags & WORLD_ANIM_STEP_FINISHED )
        {
            anim->secondary.frame = 0;
            anim->secondary.cycle = 0;
            anim->secondary.loop = 0;
        }
    }

    /* Entity-attached graphic (reference entityAnim, Client.ts 4019-4036): once
     * the start delay elapses, step the frame from the spot's own seq and clear
     * the id when the single loop completes -- or, for a rev-241 looping one,
     * start it again. The app combines the spot into the
     * entity's rendering via a companion scene element pinned to the entity
     * (app_world_sync_entity_spotanims), driven to spot->frame. One per
     * rev-239 slot, each on its own clock (class106.getSpotAnims). */
    for( int si = 0; si < spot_count; si++ )
    {
        struct WorldEntityFacet_EntitySpotanim* spot = &spots[si];

        if( spot->id == -1 || world->cycle < spot->last_cycle )
            continue;
        int seq = World_SeqSpotanim(world, spot->id);
        int count = seq >= 0 ? cycle_seq_frame_count(world, seq) : 0;

        /* Due, and nothing to play: the reference unlinks it on this cycle.
         * Waiting instead pinned the entity's graphic slot -- and the app's
         * combine entry -- until the entity despawned. */
        if( seq == WORLD_SPOTANIM_SEQ_NONE )
            spot->id = -1;
        else if( spot->frame < 0 )
            spot->frame = 0;
        /* The clock runs only while the graphic can be drawn. It used to tick
         * through the load as well, and the first cycle the seq resolved spent
         * the whole stall at once: a graphic whose assets took longer than its
         * seq to arrive expired on the cycle it landed and was never drawn --
         * the barrage that "fizzled". A late graphic now holds frame 0 and plays
         * in full, the same rule a cold primary seq follows. */
        if( count > 0 )
            spot->cycle++;
        while( count > 0 && spot->frame < count &&
               spot->cycle > cycle_seq_frame_duration(world, seq, spot->frame) )
        {
            spot->cycle -= cycle_seq_frame_duration(world, seq, spot->frame);
            spot->frame++;
        }
        /* Seq resolved and the single loop is done -> graphic ends. Guarded on
         * count > 0 so an id whose seq/model is still loading (count 0) waits
         * rather than expiring instantly (frame 0 >= count 0). */
        if( count > 0 && spot->frame >= count )
        {
            if( spot->loop )
            {
                spot->frame = 0;
                spot->cycle = 0;
            }
            else
                spot->id = -1;
        }
    }

    /* Primary (transient/action). */
    if( anim_step_active(&anim->primary) )
    {
        int seq = anim->primary.anim_id;

        /* PreanimMove.DELAYANIM: pause the action while route movement is
         * pending (Client.ts 4039-4045). */
        if( anim->primary.delay <= 1 && pathing && pathing->route_length > 0 &&
            anim->preanim_route_length > 0 && cycle_seq_preanim_move(world, seq) == 1 )
        {
            anim->primary.delay = 1;
            return;
        }
        /* Frozen: the start delay still counts down, the sequence holds. */
        if( frozen )
        {
            if( anim->primary.delay > 0 )
                anim->primary.delay--;
            return;
        }

        if( anim->primary.delay == 0 )
        {
            int flags = World_StepAnimationTrack(world, &anim->primary, 1, draw_position, 1);
            if( flags & WORLD_ANIM_STEP_FINISHED )
            {
                /*
                 * The reference clears the action track and then, in the same
                 * breath, restarts the idle underneath it (Statics ~40139):
                 *
                 *   if ((var17 & 0x2) != 0) {
                 *       var1.field1505.method9935(..);              // clear
                 *       if (var1.field1504.method9969(..) == var1.field1498)
                 *           if (var1.method2909(..))                // opcode 130
                 *               method9990(var1.field1504, ..);     // frame = 0
                 *   }
                 *
                 * `method9935` is `method9934(-1)`, i.e. seq = -1. The restart
                 * exists because the secondary keeps stepping underneath the
                 * action, so by the time the action ends it sits at an arbitrary
                 * frame and revealing it there is a jump cut.
                 *
                 * TWO of the reference's three conditions are kept. The
                 * secondary has to BE the readyanim -- restarting a walk
                 * animation would stutter the gait, and it is positional -- and
                 * it fires on the FINISH, not on a loop-back.
                 *
                 * THE OPCODE-130 CONDITION IS NOT. `method2909` gates this on
                 * an NpcType flag that 33 records in the rev-239 cache set, and
                 * the flag is the wrong instrument for the question: an action
                 * animation ENDS on the readyanim's loop point whether or not
                 * its record says so, because that is how the clip was authored.
                 * `world_restart_readyanim_under_action` (world.c) states the
                 * matching half at the other end and states the evidence; this
                 * is its mirror, and the two have to agree or a clip is seamless
                 * going in and a jump cut coming out.
                 *
                 * Xarpus is the measurement. Seq 8059 descends out of the spit
                 * at ~73 authored units per frame -- its last three frames top
                 * out at -1045, -972, -900 -- and seq 8058 frame 0 tops out at
                 * -825, which continues that descent exactly. Resuming the
                 * readyanim where the free-run left it instead put frame 26
                 * (-1095) on screen: 195 units of upward snap, against the
                 * direction he was moving. Same reading from the pose diff --
                 * 14.94 to frame 0 against 19.74 to frame 26.
                 *
                 * What it costs elsewhere is a resume point that is fixed rather
                 * than wandering, and the restart at the far end already spent
                 * that: with both in place a readyanim under a repeating attack
                 * shows its first `action length` of cycles, where before it
                 * showed an arbitrary window that moved every time. Neither is
                 * more of the loop than the other; only this one lands on the
                 * frame the clip hands over to. `idle_anim_restart` stays
                 * decoded and carried (ToriRS_Npctype, WorldEntityFacet_
                 * IdleAnimations) because the cache states it and a field that
                 * is read back is worth more than one that was dropped -- it is
                 * simply no longer what decides this.
                 */
                anim->primary.anim_id = (int32_t)-1;
                anim->primary.frame = 0;
                anim->primary.cycle = 0;
                anim->primary.loop = 0;
                if( idle && anim_step_active(&anim->secondary) &&
                    anim->secondary.anim_id == (int32_t)idle->readyanim )
                {
                    anim->secondary.frame = 0;
                    anim->secondary.cycle = 0;
                    anim->secondary.loop = 0;
                }
            }
            /* Reference entityAnim (Client.ts:4069): an active, un-delayed
             * primary seq drives the forward draw-padding from its stretches
             * flag. Read from the seq captured at block top so a seq that just
             * finished this cycle still contributes its padding, as upstream. */
            anim->needs_forward_draw_padding = cycle_seq_stretches(world, seq) ? 1 : 0;
        }
        if( anim->primary.delay > 0 )
            anim->primary.delay--;
    }
}

/* Is a server-forced exact move still placing this entity? While one is, it
 * owns the draw position and the route mover must keep off (rev-239
 * method3611's `field1471 >= cycle || field1521 >= cycle` early-out). */
static int
World_ExactMoveActive(
    struct World const* world,
    struct WorldEntityFacet_ExactMove const* exact)
{
    if( exact->move_end == 0 && exact->move_start == 0 )
        return 0;
    return exact->move_start >= world->cycle;
}

/* Reference exactMove1/exactMove2 (Client.ts 3757-3803): server-forced
 * interpolation overriding route movement while the window is active.
 * Returns 1 while active (route movement must be skipped). */
static int
World_UpdateExactMove(
    struct World* world,
    struct WorldEntityFacet_ExactMove* exact,
    struct WorldEntityFacet_DrawPosition* draw_position,
    struct WorldEntityFacet_Orientation* orientation,
    struct WorldEntityFacet_Animation* anim,
    int size)
{
    static const uint16_t k_facing_yaw[4] = { 1024, 1536, 0, 512 };

    if( !World_ExactMoveActive(world, exact) )
    {
        /* Window passed (or never armed). */
        exact->move_end = 0;
        exact->move_start = 0;
        return 0;
    }

    /* Exact move clears the DELAYMOVE hold counter (Client.ts 3765 / 3790). */
    anim->anim_delay_move = 0;

    /* The phase boundary is the era's: Client-TS glides while `end > cycle`,
     * rev-239 method3520 while `end >= cycle`, so its last glide cycle divides
     * by max(1, 0) and lands exactly on the start tile. */
    if( World_ActorModelRev239(world) ? exact->move_end >= world->cycle
                                      : exact->move_end > world->cycle )
    {
        /* rev-239 divides by Math.max(1, end - cycle). */
        int const delta_raw = exact->move_end - world->cycle;
        int const delta = delta_raw > 1 ? delta_raw : 1;
        /* Phase 1: glide toward the START tile. */
        int dst_x = exact->start_x * 128 + size * 64;
        int dst_z = exact->start_z * 128 + size * 64;
        World_DrawPositionSet(
            draw_position, (int)draw_position->x + (dst_x - (int)draw_position->x) / delta,
            (int)draw_position->z + (dst_z - (int)draw_position->z) / delta);
        orientation->dst_yaw = exact->facing_is_yaw
                                   ? (uint16_t)(exact->facing & 0x7ff)
                                   : k_facing_yaw[exact->facing & 3];
    }
    else
    {
        /* Phase 2: interpolate start -> end over the window, gated on the
         * primary anim frame boundary (Client.ts exactMove2). */
        int on_boundary = exact->move_start == world->cycle ||
                          !anim_step_active(&anim->primary) || anim->primary.delay != 0 ||
                          anim->primary.cycle + 1 >
                              cycle_seq_frame_duration(
                                  world, anim->primary.anim_id, anim->primary.frame);
        if( on_boundary )
        {
            int duration = exact->move_start - exact->move_end;
            int delta = world->cycle - exact->move_end;
            int dx0 = exact->start_x * 128 + size * 64;
            int dz0 = exact->start_z * 128 + size * 64;
            int dx1 = exact->end_x * 128 + size * 64;
            int dz1 = exact->end_z * 128 + size * 64;
            if( duration > 0 )
            {
                World_DrawPositionSet(
                    draw_position, (dx0 * (duration - delta) + dx1 * delta) / duration,
                    (dz0 * (duration - delta) + dz1 * delta) / duration);
            }
        }
        orientation->dst_yaw = exact->facing_is_yaw
                                   ? (uint16_t)(exact->facing & 0x7ff)
                                   : k_facing_yaw[exact->facing & 3];
        orientation->yaw = orientation->dst_yaw;
    }
    return 1;
}

static void
World_ApplySecondaryAnim(
    struct World* world,
    struct WorldEntityFacet_Animation* animation,
    int seqId)
{
    if( seqId == -1 )
    {
        if( animation->secondary.anim_id != (int32_t)-1 && animation->secondary.anim_id != 0 )
        {
            animation->secondary.anim_id = (int32_t)-1;
            animation->secondary.frame = 0;
            animation->secondary.cycle = 0;
        }
        return;
    }

    /* rev-239 Statics.method10289: a new movement seq zeroes the loop count
     * and keeps the frame and the time into it (a frame past the new seq's
     * end is reset by World_StepAnimationTrack's guard). A route that empties
     * for a few cycles between ticks -- a no-rotation npc running -- cuts to
     * the readyanim and back, and must not restart the walk each time. */
    if( animation->secondary.anim_id != (int32_t)seqId )
    {
        animation->secondary.anim_id = (int32_t)seqId;
        animation->secondary.loop = 0;
        /* The movement step chose a new stance or walk: its frames. */
        World_SeqWant(world, seqId);
    }
}

/* rev-239 class106.method3620 (Deobfuscator/src_osrs239/deob/class106.java
 * 1757-1781; LostCity Client.ts moveEntity 3725-3743), run by method3586
 * right after the actor's move. An actor whose draw position has left the
 * scene -- 128 .. (scene_size - 1) << 7 fine -- or the LOCAL player once it
 * leaves 1536 .. 11776 (twelve tiles in from every edge), drops its exact
 * move, primary seq, spotanim and route, and snaps to route[0].
 *
 * The case it exists for: an exact move still in flight when a far teleport
 * lands. The rebuild shift parks the move's tiles on the 255 out-of-scene
 * sentinel (world.c world_shift_mover), the teleport puts route[0] at the
 * destination, and the exact mover then sets the draw position between two
 * 255 tiles, ~32704 fine: a gray viewport and an empty minimap until the
 * window closes, and a route walk back from off the map after it (seam26
 * goto_clears_exactmove; seam27 client_exactmove_guard).
 *
 * An actor homed on a boat view (home_view != 0) carries VIEW-LOCAL
 * coordinates, so neither window applies to it here: the deob tests it
 * against its own worldview's size, and skips the local band for it
 * outright (field1483 > 0). A draw position is unsigned, so a negative
 * coordinate reads as huge and fails the upper bound. */
static void
World_ActorLeftSceneReset(
    struct World const* world,
    bool is_local_player,
    struct WorldEntityFacet_ViewPlacement const* view_placement,
    struct WorldEntityFacet_Pathing* pathing,
    struct WorldEntityFacet_DrawPosition* draw_position,
    struct WorldEntityFacet_ExactMove* exact,
    struct WorldEntityFacet_Animation* animation,
    struct WorldEntityFacet_EntitySpotanim* spotanims,
    int spot_count,
    int size)
{
    if( view_placement->home_view != 0 )
        return;
    /* Parked off the old scene in a rebuild's window: not drawn,
     * and what the wire gave it there -- a seq, a spotanim -- is kept for
     * the swap, which places it (World_PlaceParked). */
    if( view_placement->parked )
        return;

    /* A loaded world has a scene (load_complete is set only by the swap of a
     * finished build, World_SwapScene, or scriptrun's rebuild). Without one
     * the limit is (0 - 1) << 7, a shift of a negative value. */
    assert(world->_scene_size > 0);
    uint32_t const x = draw_position->x;
    uint32_t const z = draw_position->z;
    uint32_t const scene_limit = (uint32_t)((world->_scene_size - 1) << 7);
    bool const off_scene = x < 128u || x >= scene_limit || z < 128u || z >= scene_limit;
    /* The band in the scene the server addresses (World::window_dx). */
    int const bx = (int)x - world->window_dx * 128;
    int const bz = (int)z - world->window_dz * 128;
    bool const local_off_band = is_local_player && (bx < 1536 || bx >= 11776 || bz < 1536 || bz >= 11776);
    if( !off_scene && !local_off_band )
        return;

    animation->primary.anim_id = (int32_t)-1;
    animation->primary.frame = 0;
    animation->primary.cycle = 0;
    animation->primary.delay = 0;
    animation->primary.loop = 0;
    animation->pending_set = 0;
    for( int i = 0; i < spot_count; i++ )
        spotanims[i].id = -1;
    exact->move_end = 0;
    exact->move_start = 0;
    World_DrawPositionSet(
        draw_position,
        pathing->route_x[0] * 128 + size * 64,
        pathing->route_z[0] * 128 + size * 64);
    pathing->route_length = 0;
}

/*
 * One actor, one cycle.
 *
 * rev-239 class105.method3606 + Statics.method1: facing (method6710), then the
 * move (method3520, exact or routed), then the off-scene reset (method3545),
 * then the turn. Client-TS moveEntity: the move, then entityFace (which both
 * chooses and turns). The difference is not cosmetic -- the mover picks the
 * walk sequence against dst_yaw, so under rev-239 an actor walking away from
 * the entity it faces plays its forward walk, and under Client-TS its
 * backward one. An exact move writes its direction after the facing pass on
 * rev-239, so it wins there; under Client-TS a face target overrides it.
 */
static void
World_CycleActor(
    struct World_MoverInfo* info,
    struct WorldEntityFreeze* freeze,
    struct WorldEntityFacet_ExactMove* exact,
    struct WorldEntityFacet_EntitySpotanim* spotanims,
    int spot_count,
    bool is_local_player,
    int size)
{
    struct World* world = info->world;
    bool const rev239 = World_ActorModelRev239(world);
    int face_seq;

    if( rev239 )
        World_EntityFaceTarget(info);
    /* A mover parked off the drawn scene keeps its exact move for the swap
     * (World_PlayerPark) and does not run it meanwhile. */
    if( info->placement->parked ||
        !World_UpdateExactMove(world, exact, info->draw_position, info->orientation, info->animation, size) )
    {
        int seqId = World_UpdateMoverMovementAndAnimation(info);
        World_ApplySecondaryAnim(world, info->animation, seqId);
    }
    /* else: exact move overrides route movement; the secondary anim keeps
     * whatever it was (reference skips routeMove). */
    World_ActorLeftSceneReset(
        world,
        is_local_player,
        info->placement,
        info->pathing,
        info->draw_position,
        exact,
        info->animation,
        spotanims,
        spot_count,
        size);
    if( !rev239 )
        World_EntityFaceTarget(info);
    /* A frozen actor does not turn (Statics.method1's `if (!field1479)`,
     * the flag the last animation step left). */
    face_seq = freeze->frozen ? -1 : World_EntityTurn(info);
    if( face_seq != -1 )
        World_ApplySecondaryAnim(world, info->animation, face_seq);
    World_StepEntityAnimation(
        world, info->animation, freeze, spotanims, spot_count, info->pathing, info->draw_position,
        info->idle);
}

static void
World_CycleUpdatePlayers(
    struct World* world,
    int cycles_elapsed)
{
    struct World_EntityPool* pool = &world->entities.player;
    for( int cycle = 0; cycle < cycles_elapsed; cycle++ )
    {
        for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
             pi = World_EntityPoolNext(pool, pi) )
        {
            struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
            if( !player || player->element_id < 0 )
                continue;

            {
                struct World_MoverInfo info = {
                    .world = world,
                    .pathing = &player->pathing,
                    .draw_position = &player->draw_position,
                    .grid_position = &player->grid_position,
                    .orientation = &player->orientation,
                    .idle = &player->idle_animations,
                    .animation = &player->animation,
                    .facing = &player->facing,
                    .placement = &player->view_placement,
                    /* field1478 for a player too: a transmog's footprint. */
                    .size_x = player->transmog_size,
                    .size_z = player->transmog_size,
                };
                World_CycleActor(
                    &info,
                    &player->freeze,
                    &player->exact_move,
                    player->spotanims.items,
                    player->spotanims.count,
                    world->local_pid >= 0 && player->server_pid == world->local_pid,
                    player->transmog_size);
            }
            /* Overhead chat expiry (reference Client.ts:3161). */
            if( player->chat.timer > 0 && --player->chat.timer == 0 )
                World_ChatClear(world, &player->chat);
        }
    }
}

static void
World_CycleUpdateNpcs(
    struct World* world,
    int cycles_elapsed)
{
    struct World_EntityPool* pool = &world->entities.npc;
    for( int cycle = 0; cycle < cycles_elapsed; cycle++ )
    {
        for( int ni = World_EntityPoolHead(pool); ni != WORLD_ENTITY_NIL;
             ni = World_EntityPoolNext(pool, ni) )
        {
            struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, ni);
            if( !npc || npc->element_id < 0 )
                continue;

            int size = npc->size > 0 ? npc->size : 1;
            {
                struct World_MoverInfo info = {
                    .world = world,
                    .pathing = &npc->pathing,
                    .draw_position = &npc->draw_position,
                    .grid_position = &npc->grid_position,
                    .orientation = &npc->orientation,
                    .idle = &npc->idle_animations,
                    .animation = &npc->animation,
                    .facing = &npc->facing,
                    .placement = &npc->view_placement,
                    .size_x = size,
                    .size_z = size,
                };
                World_CycleActor(
                    &info, &npc->freeze, &npc->exact_move, npc->spotanims.items, npc->spotanims.count, false,
                    size);
            }
            /* Overhead chat expiry (reference Client.ts:3174). */
            if( npc->chat.timer > 0 && --npc->chat.timer == 0 )
                World_ChatClear(world, &npc->chat);
        }
    }
}

/*
 * Where a projectile end's actor stands right now, in ROOT fine units.
 *
 * `wire_id` is the MAP_PROJANIM encoding: `slot + 1` for an NPC, `-(slot) - 1`
 * for a player (the local one included, under its own server pid) -- the same
 * for target and, on rev-239, source (Statics.method8271: method6326 tests
 * `> 0`, method6893 is `-id - 1`). Returns false when the actor is not
 * currently synced.
 *
 * An actor drawn by a world-entity view stands at a projected root position,
 * and a HOMED rider's draw position is deck-local outright -- both answered by
 * the same root-frame hook the facing math uses. The projectile lives in the
 * ROOT world (deob: one list for the client, stepped in the root scene), so its
 * ends must too; without this an arrow chasing a rider re-aims at deck-local
 * numbers and flies at the map corner. A homed rider's height is measured at the
 * hull, as any deck end's is (World_ProjectileTargetY); one whose view is gone
 * is not there.
 */
static bool
World_ProjectileActorAt(
    struct World* world,
    int wire_id,
    struct World_ProjectileEnd* out)
{
    struct WorldEntityFacet_DrawPosition const* dst = NULL;
    struct WorldEntityFacet_ViewPlacement const* placement = NULL;

    assert(wire_id != WORLD_PROJECTILE_TARGET_NONE);
    if( wire_id > 0 )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByServerSlot(world, wire_id - 1);
        if( npc )
        {
            dst = &npc->draw_position;
            placement = &npc->view_placement;
        }
    }
    else
    {
        struct WorldEntity_Player* player = World_PlayerGetByServerPid(world, -wire_id - 1);
        if( player )
        {
            dst = &player->draw_position;
            placement = &player->view_placement;
        }
    }
    if( !dst )
        return false;

    *out = (struct World_ProjectileEnd){ .x = (int)dst->x, .z = (int)dst->z };
    if( placement->view_id != 0 && world->set )
    {
        int frame_yaw = 0;
        int const in_root =
            WorldSet_ActorRootFrame(world->set, placement, &out->x, &out->z, &frame_yaw);

        if( placement->home_view != 0 )
        {
            if( !in_root )
                return false;
            out->over_hull = WorldSet_HullPlace(world->set, placement->view_id, &out->hull_x,
                                 &out->hull_z, &out->hull_level) != 0;
        }
    }
    return true;
}

/* Re-aim a projectile at its target entity's *live* draw position (reference
 * addProjectiles / method8271, which look the entity up fresh every cycle, so
 * the arc bends to follow a target that walked after the cast).
 *
 * A target that is not currently synced is where the eras part. Client-TS
 * re-aims only `if (npc)` / `if (player)`, so the last aim point stands --
 * which matters here because entity slots go briefly unresolved across a
 * rebuild. rev-239's method8271 falls back to the packet's own destination
 * coordinate, so a target that vanishes mid-flight pulls the arc back to the
 * cast tile.
 *
 * A destination on a deck is looked up every cycle too, so the shot follows a
 * boat that sails or turns. When the boat has left, the reference takes the
 * staging tile for one of the root (class61.method1423 answers the root view) and
 * the shot veers off the map; here it goes on to where the deck last was. */
static void
World_ProjectileTrackTarget(
    struct World* world,
    struct WorldEntity_Projectile* proj)
{
    struct World_ProjectileEnd end = { 0 };
    bool const homes = proj->target != WORLD_PROJECTILE_TARGET_NONE;

    /* dst_level stays the projectile's destination level: the reference
     * samples the target's height on the packet's level, not the entity's. */
    if( homes && World_ProjectileActorAt(world, proj->target, &end) )
        World_ProjectileTakeTarget(proj, &end);
    else if( proj->dst_deck.aboard )
    {
        if( World_ProjectileDeckEnd(world, &proj->dst_deck, &end) )
            World_ProjectileTakeTarget(proj, &end);
    }
    else if( homes && World_ProjectileModel(world) == TORIRS_PROJECTILE_MODEL_REV239 )
    {
        end = (struct World_ProjectileEnd){ .x = proj->wire_dst_x, .z = proj->wire_dst_z };
        World_ProjectileTakeTarget(proj, &end);
    }
}

/*
 * rev-239 class50.method940, the `!field371` branch: on the first cycle a
 * projectile is live, its start is read off the SOURCE actor where it stands
 * then -- not where the packet found it -- so a shot from a caster that walked
 * during the start delay leaves from the caster. Only MapProjAnimV2 names a
 * source; a classic packet leaves `source` NONE and the spawn tile stands. A
 * source tile on a deck is where the deck has carried it by then.
 *
 * The start height is re-sampled from the ground under the new position.
 */
static void
World_ProjectileTrackSource(
    struct World* world,
    struct WorldEntity_Projectile* proj)
{
    struct World_ProjectileEnd end = { 0 };

    assert(!proj->launched);
    if( (proj->source != WORLD_PROJECTILE_TARGET_NONE &&
            World_ProjectileActorAt(world, proj->source, &end)) ||
        (proj->src_deck.aboard && World_ProjectileDeckEnd(world, &proj->src_deck, &end)) )
        World_ProjectileTakeSource(world, proj, &end);
}

static void
World_Vec3Normalize(float v[3])
{
    float inv = 1.0f / sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    v[0] *= inv;
    v[1] *= inv;
    v[2] *= inv;
}

static void
World_Vec3Cross(
    float const a[3],
    float const b[3],
    float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

/*
 * A rev-241 scripted projectile's cycle: deob class56.method1439, in its own
 * float arithmetic.
 *
 * The start is fixed (read off the source actor on the first launched cycle,
 * where the deob reads it in the constructor -- the shooter is standing still
 * in both); the target is looked up live every cycle, falling back to the
 * packet's coord. Then, with p the flight's fraction:
 *
 *   dir  = target - start,  L = |dir|, dir normalised
 *   side = normalise(UP x dir)          (X x dir when dir is vertical)
 *   arc  = normalise(dir x side)
 *   pos  = start + side * H(p) * 128 + arc * A(p) * 128 + dir * T(p) * L
 *
 * H/A/T are the curve scripts' answers on round(p * 65536), as fractions. UP
 * is (0, 1, 0) in this negative-up frame, exactly the deob's class555.field6391,
 * so a sideways curve swings the same way it does there. Yaw and pitch follow
 * the step just taken, and only when it moved horizontally.
 */
#define WORLD_SCRIPTEDPROJ_ANGLE_TO_RPI2048 325.9493f

/* class56.method1441: the retarget lands after the step, from where the
 * projectile has got to. */
static void
World_ProjectileApplyRetarget(
    struct WorldEntity_Projectile* proj,
    float frac)
{
    if( !proj->retarget_pending )
        return;
    proj->origin_x = (float)proj->x;
    proj->origin_y = (float)proj->y;
    proj->origin_z = (float)proj->z;
    proj->rebase_progress = frac;
    proj->rebased = true;
    proj->dst_x = proj->retarget_dst_x;
    proj->dst_z = proj->retarget_dst_z;
    proj->dst_level = proj->retarget_dst_level;
    proj->dst_offset_x = proj->retarget_offset_x;
    proj->dst_offset_z = proj->retarget_offset_z;
    proj->end_height = proj->retarget_height;
    proj->target = proj->retarget_target;
    proj->wire_dst_x = proj->retarget_dst_x;
    proj->wire_dst_z = proj->retarget_dst_z;
    proj->dst_deck = proj->retarget_deck;
    proj->dst_over_hull = false;
    proj->retarget_pending = false;
}

/* A scripted projectile's clock after `cycles` more cycles, and what the update
 * does with it then. */
struct World_ProjectileClock
{
    int cycle;
    int t1;
    int t2;
    int freeze_until;
    enum
    {
        /* Held by a freeze, or not launched yet. */
        PROJECTILE_WAITS,
        PROJECTILE_STEPS,
        PROJECTILE_ENDS,
    } next;
};

static struct World_ProjectileClock
World_ProjectileScriptedClock(
    struct WorldEntity_Projectile const* p,
    int cycles)
{
    struct World_ProjectileClock clock = {
        .cycle = p->cycle + cycles,
        .t1 = p->t1,
        .t2 = p->t2,
        .freeze_until = p->freeze_until,
        .next = PROJECTILE_WAITS,
    };

    /* class56.method1439's freeze: the flight's clock is held, and the end of
     * the freeze can end the projectile. */
    if( clock.freeze_until >= 0 )
    {
        if( clock.freeze_until > clock.cycle )
        {
            clock.t1 += cycles;
            clock.t2 += cycles;
            return clock;
        }
        clock.freeze_until = -1;
        if( p->delete_on_freeze_end )
            clock.t2 = 0;
    }
    if( clock.cycle > clock.t2 )
        clock.next = PROJECTILE_ENDS;
    else if( clock.cycle >= clock.t1 && cycles > 0 )
        clock.next = PROJECTILE_STEPS;
    return clock;
}

/* The fraction of the flight that is over. */
static float
World_ProjectileFlown(struct World_ProjectileClock const* clock)
{
    return clock->t2 > clock->t1 ? (float)(clock->cycle - clock->t1) / (float)(clock->t2 - clock->t1)
                                 : 1.0f;
}

/* What its curves are asked at, 0..65536: class56.method1440, after a retarget
 * they run over what was left of the flight. */
static int
World_ProjectileCurveProgress(
    struct WorldEntity_Projectile const* proj,
    float flown)
{
    float along = flown;

    if( proj->rebased )
    {
        float const left = 1.0f - proj->rebase_progress;

        along = left > 1.0e-6f ? (flown - proj->rebase_progress) / left : 1.0f;
        along = along < 0.0f ? 0.0f : along > 1.0f ? 1.0f : along;
    }
    return (int)floorf(along * 65536.0f + 0.5f);
}

/* It flies its curves from the cycle it has a body on: its scripts are here
 * then. Before, it stays at its start and draws nothing. */
static bool
World_ProjectileFliesCurves(struct WorldEntity_Projectile const* proj)
{
    return proj->scripted && proj->element_id >= 0;
}

int
World_ProjectileCurvesNext(
    struct World* world,
    int cycles,
    int after,
    struct World_ProjectileCurves* out)
{
    struct World_EntityPool* pool;
    int i;

    assert(world);
    assert(out);
    pool = &world->entities.projectile;
    if( !world->load_complete )
        return WORLD_ENTITY_NIL;
    for( i = after == WORLD_ENTITY_NIL ? World_EntityPoolHead(pool) : World_EntityPoolNext(pool, after);
         i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile const* const p = World_EntityPoolGet(pool, i);
        struct World_ProjectileClock clock;

        if( !World_ProjectileFliesCurves(p) )
            continue;
        clock = World_ProjectileScriptedClock(p, cycles);
        if( clock.next != PROJECTILE_STEPS )
            continue;
        out->progress = World_ProjectileCurveProgress(p, World_ProjectileFlown(&clock));
        memcpy(out->script, p->curve, sizeof(out->script));
        return i;
    }
    return WORLD_ENTITY_NIL;
}

void
World_ProjectileCurvesGive(
    struct World* world,
    int idx,
    struct World_ProjectileCurves const* curves)
{
    struct WorldEntity_Projectile* p;

    assert(world);
    assert(curves);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(p->scripted);
    p->curve_progress = curves->progress;
    memcpy(p->curve_value, curves->value, sizeof(p->curve_value));
}

static void
World_ProjectileScriptedStep(
    struct World* world,
    struct WorldEntity_Projectile* proj,
    struct World_ProjectileClock const* clock)
{
    static float const up[3] = { 0.0f, 1.0f, 0.0f };
    static float const x_axis[3] = { 1.0f, 0.0f, 0.0f };
    float dir[3];
    float side[3];
    float arc[3];
    float len;
    float frac;
    float h = 0.0f;
    float a = 0.0f;
    float t = 0.0f;
    int target_y;
    float prev[3];

    assert(world);
    assert(proj);
    assert(proj->scripted);
    assert(clock);

    if( !proj->launched )
    {
        World_ProjectileTrackSource(world, proj);
        proj->origin_x = (float)(proj->src_x + proj->src_offset_x);
        proj->origin_y = (float)proj->h1;
        proj->origin_z = (float)(proj->src_z + proj->src_offset_z);
        proj->x = proj->origin_x;
        proj->y = proj->origin_y;
        proj->z = proj->origin_z;
        proj->launched = true;
    }

    World_ProjectileTrackTarget(world, proj);
    target_y = World_ProjectileTargetY(world, proj);
    dir[0] = (float)(proj->dst_x + proj->dst_offset_x) - proj->origin_x;
    dir[1] = (float)target_y - proj->origin_y;
    dir[2] = (float)(proj->dst_z + proj->dst_offset_z) - proj->origin_z;

    frac = World_ProjectileFlown(clock);
    /* The curves are pure functions of the progress, so the first step it has a
     * body on is where the deob's would be. */
    if( World_ProjectileFliesCurves(proj) )
    {
        /* The caller ran them for this very cycle (World_ProjectileCurvesNext). */
        assert(proj->curve_progress == World_ProjectileCurveProgress(proj, frac));
        proj->curve_progress = -1;
        h = (float)proj->curve_value[0] / 65536.0f;
        a = (float)proj->curve_value[1] / 65536.0f;
        t = (float)proj->curve_value[2] / 65536.0f;
    }

    len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    prev[0] = (float)proj->x;
    prev[1] = (float)proj->y;
    prev[2] = (float)proj->z;
    if( len < 1.0e-6f )
    {
        /* Start and target coincide: nothing to orient the curves by. */
        proj->x = proj->origin_x;
        proj->y = proj->origin_y;
        proj->z = proj->origin_z;
        World_ProjectileApplyRetarget(proj, frac);
        return;
    }
    World_Vec3Normalize(dir);
    World_Vec3Cross(up, dir, side);
    if( sqrtf(side[0] * side[0] + side[1] * side[1] + side[2] * side[2]) < 1.0e-6f )
        World_Vec3Cross(x_axis, dir, side);
    World_Vec3Normalize(side);
    World_Vec3Cross(dir, side, arc);
    World_Vec3Normalize(arc);

    proj->x = proj->origin_x + side[0] * (h * 128.0f) + arc[0] * (a * 128.0f) + dir[0] * (t * len);
    proj->y = proj->origin_y + side[1] * (h * 128.0f) + arc[1] * (a * 128.0f) + dir[1] * (t * len);
    proj->z = proj->origin_z + side[2] * (h * 128.0f) + arc[2] * (a * 128.0f) + dir[2] * (t * len);

    {
        float dx = (float)proj->x - prev[0];
        float dy = (float)proj->y - prev[1];
        float dz = (float)proj->z - prev[2];
        float horiz = sqrtf(dx * dx + dz * dz);

        if( horiz > 0.0f )
        {
            proj->orientation.yaw =
                ((int)(atan2f(dx, dz) * WORLD_SCRIPTEDPROJ_ANGLE_TO_RPI2048) + 1024) & 0x7ff;
            proj->orientation.pitch =
                ((int)(atan2f(dy, horiz) * WORLD_SCRIPTEDPROJ_ANGLE_TO_RPI2048)) & 0x7ff;
        }
    }
    World_ProjectileApplyRetarget(proj, frac);
}

/* One that has left the scene ends. */
static void
World_ProjectileKeepInScene(
    struct World* world,
    int idx)
{
    struct WorldEntity_Projectile const* const p = World_EntityPoolGet(&world->entities.projectile, idx);
    int const grid_x = (int)p->x >> 7;
    int const grid_z = (int)p->z >> 7;

    if( world->_scene_size > 0 && (grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
                                   grid_z >= world->_scene_size) )
        World_ProjectileDespawn(world, idx);
}

static void
World_CycleUpdateProjectiles(
    struct World* world,
    int cycles_elapsed)
{
    struct World_EntityPool* pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; )
    {
        int next = World_EntityPoolNext(pool, i);
        struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, i);

        if( p->scripted )
        {
            struct World_ProjectileClock const clock = World_ProjectileScriptedClock(p, cycles_elapsed);

            p->cycle = clock.cycle;
            p->t1 = clock.t1;
            p->t2 = clock.t2;
            p->freeze_until = clock.freeze_until;
            if( clock.next == PROJECTILE_ENDS )
                World_ProjectileDespawn(world, i);
            else if( clock.next == PROJECTILE_STEPS )
            {
                World_ProjectileScriptedStep(world, p, &clock);
                World_ProjectileKeepInScene(world, i);
            }
            i = next;
            continue;
        }

        if( cycles_elapsed > 0 )
            p->cycle += cycles_elapsed;

        if( p->cycle > p->t2 )
        {
            World_ProjectileDespawn(world, i);
            i = next;
            continue;
        }

        if( p->cycle < p->t1 )
        {
            i = next;
            continue;
        }

        if( cycles_elapsed > 0 )
        {
            if( !p->launched )
                World_ProjectileTrackSource(world, p);
            World_ProjectileTrackTarget(world, p);
            World_ProjectileSetTarget(world, p, p->cycle);
            World_ProjectileMove(p, cycles_elapsed);
        }

        World_ProjectileKeepInScene(world, i);
        i = next;
    }
}

static void
World_CycleUpdateSpotanims(
    struct World* world,
    int cycles_elapsed)
{
    struct World_EntityPool* pool = &world->entities.spotanim;
    for( int si = World_EntityPoolHead(pool); si != WORLD_ENTITY_NIL; )
    {
        int next = World_EntityPoolNext(pool, si);
        struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, si);

        if( !s->active )
        {
            if( cycles_elapsed > 0 )
            {
                s->idle_cycles -= cycles_elapsed;
                if( s->idle_cycles <= 0 )
                {
                    s->active = true;
                    s->idle_cycles = 0;
                }
            }
            if( !s->active )
            {
                si = next;
                continue;
            }
            /* First cycle of visibility: the animation starts NOW. Held at
             * frame 0 until here, because a delayed spotanim that stepped
             * through its own delay would surface part-played and then freeze
             * on a dead final frame — the delay is almost always a projectile's
             * flight, so it is routinely longer than the sequence itself.
             *
             * The WHOLE step is credited, cycles before the delay boundary
             * included, because that is what the client advances it by: a
             * started graphic steps its sequence by every cycle the frame
             * covered (deob Statics ~44000: `cycle >= startCycle` ->
             * class444.method10283(obj, client.field1179)), and is removed
             * the moment that step finishes it, before it is drawn. The
             * element's own sequence is stepped the same way here
             * (SpotanimStarted rewinds it to frame 0, then
             * app_world_tick_animations runs every cycle of the frame), so
             * this lifetime clock has to count the same cycles. Counting only
             * the ones past the boundary let a frame that ran several cycles
             * leave the element finished -- reset to its bind pose by
             * ToriDraw_SceneElementSetAnimation(NULL) -- for a frame before
             * this despawned it: the Ocellus floor cracks drew their unposed
             * wisps, opaque, as green bars across the floor. */
            World_EmitEvent(world, WorldEventKind_SpotanimStarted, s->element_id);
            s->active_cycle += cycles_elapsed;
        }
        else if( cycles_elapsed > 0 )
            s->active_cycle += cycles_elapsed;

        if( s->active_cycle >= s->lifetime )
        {
            World_SpotanimDespawn(world, si);
            si = next;
            continue;
        }

        int grid_x = (int)(s->draw_position.x >> 7);
        int grid_z = (int)(s->draw_position.z >> 7);
        if( world->_scene_size > 0 &&
            (grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
             grid_z >= world->_scene_size) )
        {
            World_SpotanimDespawn(world, si);
            si = next;
            continue;
        }

        si = next;
    }
}



/*
 * Move every actor by `cycles` worth of route -- rev-239 client.method1894,
 * called from method2324 once per rendered frame with the wall-clock delta
 * expressed in 20ms client cycles.
 *
 * Separate from World_Cycle on purpose. The cycle clock is a 20ms grid and a
 * frame almost never lands on it; integrating movement on the grid throws away
 * the remainder every frame, which the frame pacer's own comment in app.c
 * already describes as "a visible hitch even though no frame was late". Here
 * the remainder is the whole point.
 *
 * An entity inside an exact-move window is skipped: the server is placing it
 * explicitly and World_UpdateExactMove owns its position (method3611's
 * `field1471 >= cycle || field1521 >= cycle` early-out).
 */
void
World_MoversAdvance(
    struct World* world,
    float cycles)
{
    assert(world);
    if( !world->load_complete || cycles <= 0.0f )
        return;
    /* Classic spends the speed inside World_Cycle instead; see the enum. */
    if( World_MoverModel(world) != TORIRS_MOVER_FRAME_DELTA )
        return;

    {
        struct World_EntityPool* pool = &world->entities.player;
        for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
             pi = World_EntityPoolNext(pool, pi) )
        {
            struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
            if( !player || player->element_id < 0 )
                continue;
            if( World_ExactMoveActive(world, &player->exact_move) )
                continue;
            {
                struct World_MoverInfo info = {
                    .world = world,
                    .pathing = &player->pathing,
                    .draw_position = &player->draw_position,
                    .grid_position = &player->grid_position,
                    .orientation = &player->orientation,
                    .idle = &player->idle_animations,
                    .animation = &player->animation,
                    .facing = &player->facing,
                    .size_x = player->transmog_size,
                    .size_z = player->transmog_size,
                };
                World_MoverAdvance(&info, cycles);
            }
        }
    }

    {
        struct World_EntityPool* pool = &world->entities.npc;
        for( int ni = World_EntityPoolHead(pool); ni != WORLD_ENTITY_NIL;
             ni = World_EntityPoolNext(pool, ni) )
        {
            struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, ni);
            int size;
            if( !npc || npc->element_id < 0 )
                continue;
            if( World_ExactMoveActive(world, &npc->exact_move) )
                continue;
            size = npc->size > 0 ? npc->size : 1;
            {
                struct World_MoverInfo info = {
                    .world = world,
                    .pathing = &npc->pathing,
                    .draw_position = &npc->draw_position,
                    .grid_position = &npc->grid_position,
                    .orientation = &npc->orientation,
                    .idle = &npc->idle_animations,
                    .animation = &npc->animation,
                    .facing = &npc->facing,
                    .size_x = size,
                    .size_z = size,
                };
                World_MoverAdvance(&info, cycles);
            }
        }
    }
}

void
World_Cycle(
    struct World* world,
    int cycles_elapsed)
{
    assert(world);
    if( !world->load_complete )
        return;

    world->cycle += cycles_elapsed;

    World_CycleUpdatePlayers(world, cycles_elapsed);
    World_CycleUpdateNpcs(world, cycles_elapsed);
    World_CycleUpdateProjectiles(world, cycles_elapsed);
    World_CycleUpdateSpotanims(world, cycles_elapsed);

}

void
World_CycleDeckGraphics(
    struct World* world,
    int plane,
    int cycles_elapsed)
{
    struct World_EntityPool* pool;

    assert(world);
    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; )
    {
        int const next = World_EntityPoolNext(pool, i);
        struct WorldEntity_Spotanim const* const s = World_EntityPoolGet(pool, i);

        if( s->level != plane )
            World_SpotanimDespawn(world, i);
        i = next;
    }
    World_CycleUpdateSpotanims(world, cycles_elapsed);
}
