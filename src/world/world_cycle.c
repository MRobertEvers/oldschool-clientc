#include "world.h"
#include "torirs_env.h"

#include "entity_facets.h"

#include "features/features.h"

#include "toridraw_scene.h"

#include <assert.h>
#include <math.h>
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

static int cycle_seq_preanim_move(struct World* world, int seq_id);
static int cycle_seq_postanim_move(struct World* world, int seq_id);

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
        /* route_length is a uint8_t: decrementing it at 0 wraps to 255, and the
         * `< 0` clamp this used to carry could never fire. Guard the decrement,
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
    if( world->actor_root_frame_fn && placement )
        world->actor_root_frame_fn(
            world->actor_root_frame_userdata, placement, &self_x, &self_z, &frame_yaw);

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
        if( placement && placement->home_view != 0 && world->view_base_fn &&
            world->view_base_fn(
                world->actor_root_frame_userdata, placement->home_view, &view_base_x,
                &view_base_z) )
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

            if( world->actor_root_frame_fn && target_placement )
                world->actor_root_frame_fn(
                    world->actor_root_frame_userdata, target_placement, &target_x,
                    &target_z, &target_frame_yaw);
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
            animation->secondary.anim_id == (uint16_t)idle->readyanim &&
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

    if( animation->secondary.anim_id == (uint16_t)idle->readyanim &&
        orientation->yaw != orientation->dst_yaw )
        return idle->turnanim != -1 ? idle->turnanim : idle->walkanim;
    return -1;
}

/* Seq-source getters with defaults for a NULL source / unknown seq. */
static int
cycle_seq_frame_count(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.frame_count )
        return world->seq_source.frame_count(world->seq_source.userdata, seq_id);
    return 0;
}

static int
cycle_seq_frame_duration(
    struct World* world,
    int seq_id,
    int frame)
{
    int duration = 1;
    if( world->seq_source.frame_duration )
        duration = world->seq_source.frame_duration(world->seq_source.userdata, seq_id, frame);
    return duration > 0 ? duration : 1;
}

static int
cycle_seq_frame_step(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.frame_step )
        return world->seq_source.frame_step(world->seq_source.userdata, seq_id);
    return 0;
}

static int
cycle_seq_max_loops(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.max_loops )
        return world->seq_source.max_loops(world->seq_source.userdata, seq_id);
    return 99;
}

static int
cycle_seq_preanim_move(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.preanim_move )
        return world->seq_source.preanim_move(world->seq_source.userdata, seq_id);
    return -1;
}

static int
cycle_seq_postanim_move(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.postanim_move )
        return world->seq_source.postanim_move(world->seq_source.userdata, seq_id);
    return -1;
}

static int
cycle_seq_stretches(
    struct World* world,
    int seq_id)
{
    if( world->seq_source.stretches )
        return world->seq_source.stretches(world->seq_source.userdata, seq_id);
    return 0;
}

static int
anim_step_active(struct WorldEntityFacet_AnimationStep const* step)
{
    return step->anim_id != (uint16_t)-1 && step->anim_id != 0;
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
    if( !world->anim_sound_sink.frame )
        return;
    world->anim_sound_sink.frame(
        world->anim_sound_sink.userdata,
        seq_id,
        frame,
        (int)draw_position->x,
        (int)draw_position->z);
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
 * The two tracks used to have two implementations here and only the action one
 * was faithful. The secondary zeroed the accumulator on every frame advance
 * instead of subtracting the frame's duration, and the arithmetic of that is
 * not subtle: `cycle` is pre-incremented and the test is `cycle > duration`, so
 * carrying the remainder costs a 3-cycle frame three cycles in the steady state
 * and dropping it costs four. **Every idle and walk animation in the game ran a
 * third slow**, on a different clock from the action animation covering it, and
 * the error scaled with the frame duration -- a 1-cycle frame ran at half speed.
 * Xarpus is where it is loudest, because his 4-tick spit cadence cuts to the
 * idle twenty times a minute and it is never where the previous cut left it.
 *
 * It also used `if` rather than `while`, so a track could not advance more than
 * one frame per call however many cycles it was handed, and wrapped to frame 0
 * unconditionally rather than through `frameStep`/`maxLoops`.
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
                        freeze->drawn.primary.anim_id = (uint16_t)-1;
                }
            }
            if( w->reset_seq )
            {
                anim->primary.anim_id = (uint16_t)-1;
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
        int seq = world->seq_source.spotanim_seq
                      ? world->seq_source.spotanim_seq(world->seq_source.userdata, spot->id)
                      : -1;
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
                anim->primary.anim_id = (uint16_t)-1;
                anim->primary.frame = 0;
                anim->primary.cycle = 0;
                anim->primary.loop = 0;
                if( idle && anim_step_active(&anim->secondary) &&
                    anim->secondary.anim_id == (uint16_t)idle->readyanim )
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
        if( animation->secondary.anim_id != (uint16_t)-1 && animation->secondary.anim_id != 0 )
        {
            animation->secondary.anim_id = (uint16_t)-1;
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
    if( animation->secondary.anim_id != (uint16_t)seqId )
    {
        animation->secondary.anim_id = (uint16_t)seqId;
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
    /* Parked off the old scene in a background rebuild's window: not drawn,
     * and what the wire gave it there -- a seq, a spotanim -- is kept for
     * the swap, which places it (World_PlaceParked), as the blocking flow
     * would have kept it in the new scene. */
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

    animation->primary.anim_id = (uint16_t)-1;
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
                player->chat.message[0] = '\0';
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
                npc->chat.message[0] = '\0';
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
 * A target drawn by a world-entity view stands at a projected root position,
 * and a HOMED rider's draw position is deck-local outright -- both answered by
 * the same root-frame hook the facing math uses. The projectile lives in the
 * ROOT world (deob: one world per projectile), so its ends must too; without
 * this an arrow chasing a rider re-aims at deck-local numbers and flies at the
 * map corner. `*on_deck` says the actor rides a view, whose ground this world
 * cannot sample.
 */
static bool
World_ProjectileActorAt(
    struct World* world,
    int wire_id,
    int* out_x,
    int* out_z,
    bool* on_deck)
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

    *out_x = (int)dst->x;
    *out_z = (int)dst->z;
    *on_deck = placement && placement->view_id != 0;
    if( *on_deck && world->actor_root_frame_fn )
    {
        int frame_yaw = 0;

        world->actor_root_frame_fn(
            world->actor_root_frame_userdata, placement, out_x, out_z, &frame_yaw);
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
 * cast tile. */
static void
World_ProjectileTrackTarget(
    struct World* world,
    struct WorldEntity_Projectile* proj)
{
    int fx;
    int fz;
    bool on_deck;

    if( proj->target == WORLD_PROJECTILE_TARGET_NONE )
        return;

    if( !World_ProjectileActorAt(world, proj->target, &fx, &fz, &on_deck) )
    {
        if( World_ProjectileModel(world) == TORIRS_PROJECTILE_MODEL_REV239 )
        {
            proj->dst_x = proj->wire_dst_x;
            proj->dst_z = proj->wire_dst_z;
        }
        return;
    }

    /* dst_level stays the projectile's destination level: the reference
     * samples the target's height on the packet's level, not the entity's. */
    proj->dst_x = fx;
    proj->dst_z = fz;
}

/*
 * rev-239 class50.method940, the `!field371` branch: on the first cycle a
 * projectile is live, its start is read off the SOURCE actor where it stands
 * then -- not where the packet found it -- so a shot from a caster that walked
 * during the start delay leaves from the caster. Only MapProjAnimV2 names a
 * source; a classic packet leaves `source` NONE and the spawn tile stands.
 *
 * The start height is re-sampled from the ground under the new position. A
 * source riding a boat keeps its spawn height: the spawn composed it from the
 * deck (app_world_ground_composed), which this world's height hook cannot.
 */
static void
World_ProjectileTrackSource(
    struct World* world,
    struct WorldEntity_Projectile* proj)
{
    int fx;
    int fz;
    bool on_deck;

    assert(!proj->launched);
    assert(proj->source != WORLD_PROJECTILE_TARGET_NONE);
    if( !World_ProjectileActorAt(world, proj->source, &fx, &fz, &on_deck) )
        return;
    proj->src_x = fx;
    proj->src_z = fz;
    if( !on_deck && world->height_fn )
        proj->h1 = world->height_fn(world->height_userdata, fx, fz, proj->level) -
                   proj->start_height;
}

/* One curve clientscript's answer as a fraction (class56.method1470). */
static float
World_ProjectileCurve(
    struct World* world,
    int script_id,
    int progress)
{
    return (float)world->curve_fn(world->curve_userdata, script_id, progress) / 65536.0f;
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
    proj->retarget_pending = false;
}

static void
World_ProjectileScriptedStep(
    struct World* world,
    struct WorldEntity_Projectile* proj)
{
    static float const up[3] = { 0.0f, 1.0f, 0.0f };
    static float const x_axis[3] = { 1.0f, 0.0f, 0.0f };
    float dir[3];
    float side[3];
    float arc[3];
    float len;
    float frac;
    float h;
    float a;
    float t;
    int progress;
    int target_y;
    float prev[3];

    assert(world);
    assert(proj);
    assert(proj->scripted);
    assert(world->curve_fn);

    if( !proj->launched )
    {
        if( proj->source != WORLD_PROJECTILE_TARGET_NONE )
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
    target_y = world->height_fn
                   ? world->height_fn(
                         world->height_userdata, proj->dst_x, proj->dst_z, proj->dst_level) -
                         proj->end_height
                   : proj->h1 - proj->end_height;
    dir[0] = (float)(proj->dst_x + proj->dst_offset_x) - proj->origin_x;
    dir[1] = (float)target_y - proj->origin_y;
    dir[2] = (float)(proj->dst_z + proj->dst_offset_z) - proj->origin_z;

    frac = proj->t2 > proj->t1
               ? (float)(proj->cycle - proj->t1) / (float)(proj->t2 - proj->t1)
               : 1.0f;
    {
        /* class56.method1440: after a retarget the curves run over what was
         * left of the flight. */
        float curve_frac = frac;

        if( proj->rebased )
        {
            float const left = 1.0f - proj->rebase_progress;

            curve_frac = left > 1.0e-6f ? (frac - proj->rebase_progress) / left : 1.0f;
            curve_frac = curve_frac < 0.0f ? 0.0f : curve_frac > 1.0f ? 1.0f : curve_frac;
        }
        progress = (int)floorf(curve_frac * 65536.0f + 0.5f);
    }
    /* Before its curve scripts are here it stays at its start: it draws
     * nothing until then (its body lands with them), and the curves are pure
     * functions of the progress, so the first step after they land is where
     * the deob's would be. */
    h = proj->curves_ready ? World_ProjectileCurve(world, proj->curve[0], progress) : 0.0f;
    a = proj->curves_ready ? World_ProjectileCurve(world, proj->curve[1], progress) : 0.0f;
    t = proj->curves_ready ? World_ProjectileCurve(world, proj->curve[2], progress) : 0.0f;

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

        if( cycles_elapsed > 0 )
            p->cycle += cycles_elapsed;

        /* class56.method1439's freeze: the flight's clock is held, and the
         * end of the freeze can end the projectile. */
        if( p->scripted && p->freeze_until >= 0 )
        {
            if( p->freeze_until > p->cycle )
            {
                p->t1 += cycles_elapsed;
                p->t2 += cycles_elapsed;
                i = next;
                continue;
            }
            p->freeze_until = -1;
            if( p->delete_on_freeze_end )
                p->t2 = 0;
        }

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

        if( cycles_elapsed > 0 && p->scripted )
            World_ProjectileScriptedStep(world, p);
        else if( cycles_elapsed > 0 )
        {
            if( !p->launched && p->source != WORLD_PROJECTILE_TARGET_NONE )
                World_ProjectileTrackSource(world, p);
            World_ProjectileTrackTarget(world, p);
            World_ProjectileSetTarget(world, p, p->cycle);
            World_ProjectileMove(p, cycles_elapsed);
        }

        int grid_x = (int)p->x >> 7;
        int grid_z = (int)p->z >> 7;
        if( world->_scene_size > 0 &&
            (grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
             grid_z >= world->_scene_size) )
        {
            World_ProjectileDespawn(world, i);
            i = next;
            continue;
        }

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

#define WORLD_PROJECTILE_PAINTER_PADDING 60
/* WORLD_MOVER_PAINTER_PADDING is in world.h: a foreign-actor registrar outside
 * this file has to pad an actor the same way its native pass would. */

/* A mover draws between tiles, so it registers over the tile span its
 * padded fine position covers rather than a single grid cell (Client-TS
 * World.addDynamic: (x±padding)>>7; padding 60 for size-1 movers,
 * 60+(size-1)*64 for larger NPCs).
 *
 * The reference World.setSprite rejects the whole sprite when any tile of the
 * padded span is out of [0,scene_size): a large entity straddling the scene
 * edge simply is not drawn. We do the same (return false) instead of clamping
 * the span — clamping can leave sx == scene_size (a size-2 NPC on the last
 * in-scene tile centres its draw position past the edge, so x0 rounds up to
 * scene_size while x1 clamps below it), and that out-of-bounds sx later trips
 * the painter's tile lookup assert on reset/paint. */
bool
World_EntityPainterFootprint(
    int pos_x,
    int pos_z,
    int draw_padding,
    int yaw,
    int forward_padding,
    int scene_size,
    struct World_PainterFootprint* out)
{
    int x0 = pos_x - draw_padding;
    int z0 = pos_z - draw_padding;
    int x1 = pos_x + draw_padding;
    int z1 = pos_z + draw_padding;

    /* Extend the fine-position span one tile forward along yaw before the
     * >>7 to tiles (reference World.addDynamic forwardPadding). Each axis edge
     * moves out when yaw points into that half-turn, so a diagonal facing
     * grows both a +x/-x and a +z/-z edge. */
    if( forward_padding )
    {
        if( yaw > 640 && yaw < 1408 )
            z1 += 128;
        if( yaw > 1152 && yaw < 1920 )
            x1 += 128;
        if( yaw > 1664 || yaw < 384 )
            z0 -= 128;
        if( yaw > 128 && yaw < 896 )
            x0 -= 128;
    }

    x0 /= 128;
    z0 /= 128;
    x1 /= 128;
    z1 /= 128;

    if( x0 < 0 || z0 < 0 || x1 >= scene_size || z1 >= scene_size )
        return false;

    out->sx = x0;
    out->sz = z0;
    out->size_x = x1 - x0 + 1;
    out->size_z = z1 - z0 + 1;
    return true;
}

/* One-entity-per-tile dedup (reference Client.tileLastOccupiedCycle).
 *
 * A stationary size-1 entity sits exactly tile-centred: fine draw coord ==
 * tile*128 + 64, i.e. (draw & 0x7f) == 64 on both axes. The reference records
 * the first such entity to claim a tile in a frame and skips every later one,
 * so a pile of players/NPCs on one square renders as a single model instead of
 * z-fighting. Movers (between tiles) and larger NPCs are never deduped — they
 * always draw. `force` is set for the local player, which the reference never
 * skips (its `i != -1` guard); it still claims the tile so others stacked on it
 * are hidden. Returns true when the caller should skip registering the entity. */
static bool
world_dyn_tile_claim(
    struct World* world, int grid_x, int grid_z, int draw_x, int draw_z, int size, bool force)
{
    if( size != 1 || (draw_x & 0x7f) != 64 || (draw_z & 0x7f) != 64 )
        return false; /* mover / multi-tile: exempt from the dedup entirely */

    int idx = grid_x + grid_z * world->_scene_size;
    if( !force && world->tile_last_occupied_cycle[idx] == world->scene_cycle )
        return true;

    world->tile_last_occupied_cycle[idx] = world->scene_cycle;
    return false;
}

/* Local player's map plane (reference Client.minusedlevel). Movers have no
 * independent plane on the wire — gameDrawMain always addDynamic(minusedlevel). */
static int
world_local_level(struct World* world)
{
    /* The hook answers the MAP plane when a rider's own grid level is a deck
     * plane — reference minusedlevel is the plane of the map the client
     * holds, and aboard that is the hull's root plane. Without it a level-0
     * projectile is unlinked against the rider's plane-1 and never draws. */
    if( world->local_plane_fn )
        return world->local_plane_fn(world->local_plane_userdata);
    if( world->local_pid < 0 )
        return 0;
    struct World_EntityPool* pool = &world->entities.player;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
        if( player && player->server_pid == world->local_pid )
            return player->grid_position.level;
    }
    return 0;
}

/* Register one player/NPC element with the painter over its padded footprint
 * (mover span, reference World.addDynamic). */
static void
world_dyn_register_mover(
    struct World* world,
    int element_id,
    int grid_level,
    int draw_x,
    int draw_z,
    int padding,
    int yaw,
    int forward_padding)
{
    struct World_PainterFootprint footprint;
    /* TORIRS_MOVER_FOOTPRINT_DEBUG=1: the span the entity's SIZE claims beside
     * the reach its MODEL actually has. A span short of its model is invisible
     * except as an intermittent floor-over-npc seam, and a screenshot cannot
     * say which of the two numbers is the wrong one -- so the first question a
     * report of one gets asked is answered here rather than guessed at.
     * `radius` is the cylinder's CORNER diagonal and over-states a square model
     * by 41%; `reach` is the axis-aligned pair. Read once. */
    static int footprint_debug = -1;

    if( footprint_debug < 0 )
        footprint_debug = getenv("TORIRS_MOVER_FOOTPRINT_DEBUG") != NULL;

    if( !World_EntityPainterFootprint(
            draw_x, draw_z, padding, yaw, forward_padding, world->_scene_size, &footprint) )
        return; /* padded span pokes off the scene edge: reference draws nothing */
    if( footprint_debug )
    {
        int reach_x = 0;
        int reach_z = 0;

        if( world->scene )
            ToriDraw_SceneElementModelReachXZ(world->scene, element_id, &reach_x, &reach_z);
        fprintf(
            stderr,
            "mover footprint: el=%d at %d,%d pad=%d radius=%d reach=%d,%d span=%d,%d+%dx%d\n",
            element_id,
            draw_x,
            draw_z,
            padding,
            world->scene ? ToriDraw_SceneElementModelRadius(world->scene, element_id) : 0,
            reach_x,
            reach_z,
            footprint.sx,
            footprint.sz,
            footprint.size_x,
            footprint.size_z);
    }
    painter_add_normal_scenery(
        world->painter,
        footprint.sx,
        footprint.sz,
        grid_level,
        element_id,
        footprint.size_x,
        footprint.size_z,
        (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, element_id) : 0));
}

/* Register every player in the pool except the local one (registered first by
 * the caller). `only_local` flips the sense: register just the local player.
 * `local_level` is reference minusedlevel — all movers stamp onto that plane. */
static void
world_dyn_register_players(struct World* world, bool only_local, int local_level)
{
    struct World_EntityPool* pool = &world->entities.player;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
        if( !player || player->element_id < 0 )
            continue;
        /* The appearance's hidden flag (deob class60.field551): the player is
         * not put in the scene at all, the local player included
         * (Statics.method10053 returns before its tile claim), so it claims
         * no tile either. */
        if( player->hidden )
            continue;
        bool is_local = world->local_pid >= 0 && player->server_pid == world->local_pid;
        if( is_local != only_local )
            continue;
        /* Aboard a boat (SAILING_PLAN C5.1): this world owns the record, but
         * the view under their feet draws them. That view's own registration
         * pass picks them up through World_ForeignActorRegisterFn, at
         * deck-local coordinates the descent transform carries back here. */
        if( player->view_placement.view_id != 0 )
            continue;
        int grid_x = player->grid_position.x;
        int grid_z = player->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        if( world_dyn_tile_claim(
                world,
                grid_x,
                grid_z,
                (int)player->draw_position.x,
                (int)player->draw_position.z,
                1,
                is_local) )
            continue;
        /* deob field1463 = the cycle, between the tile claim and the scene
         * add: what an overhead name asks ("was it put in the scene"). */
        player->drawn_scene_cycle = world->scene_cycle;
        world_dyn_register_mover(
            world,
            player->element_id,
            local_level,
            (int)player->draw_position.x,
            (int)player->draw_position.z,
            WORLD_MOVER_PAINTER_PADDING,
            player->orientation.yaw,
            player->animation.needs_forward_draw_padding);
    }
}

/* Register NPCs of one draw tier: `alwaysontop` NPCs first (added ahead of
 * other players in the reference), then the rest. */
static void
world_dyn_register_npcs(struct World* world, bool alwaysontop, int local_level)
{
    struct World_EntityPool* pool = &world->entities.npc;
    for( int ni = World_EntityPoolHead(pool); ni != WORLD_ENTITY_NIL;
         ni = World_EntityPoolNext(pool, ni) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, ni);
        if( !npc || npc->multinpc_hidden || npc->element_id < 0 )
            continue;
        if( npc->alwaysontop != alwaysontop )
            continue;
        /* @see the same skip in world_dyn_register_players. */
        if( npc->view_placement.view_id != 0 )
            continue;
        int size = npc->size > 0 ? npc->size : 1;
        int grid_x = npc->grid_position.x;
        int grid_z = npc->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        if( world_dyn_tile_claim(
                world,
                grid_x,
                grid_z,
                (int)npc->draw_position.x,
                (int)npc->draw_position.z,
                size,
                false) )
            continue;
        world_dyn_register_mover(
            world,
            npc->element_id,
            local_level,
            (int)npc->draw_position.x,
            (int)npc->draw_position.z,
            WORLD_MOVER_PAINTER_PADDING + (size - 1) * 64,
            npc->orientation.yaw,
            npc->animation.needs_forward_draw_padding);
    }
}

/* Dynamic entities re-register with the painter every cycle on top of the
 * static terrain/scenery set; without this pass they never produce
 * PNTR_CMD_ELEMENT commands and never draw (v1 world_cycle).
 *
 * Registration order = reference gameDrawMain (Client.ts:4409): ground objects
 * (part of the static tile in the reference, so behind everything dynamic),
 * then self, alwaysontop NPCs, other players, normal NPCs, projectiles,
 * spotanims. Same-tile ties draw in insertion order (painter walks
 * scenery_head->next), so earlier tiers sit behind later ones; combined with
 * the tile-claim dedup this reproduces which single entity wins a stacked
 * tile. */
static void
World_CycleRegisterPainterDynamics(struct World* world)
{
    struct World_EntityPool* pool;
    int local_level = world_local_level(world);

    /* The registrations below are journaled: painter_dynamics_commit at the
     * end tears down and rebuilds only when this cycle's list differs from the
     * last one (TORIRS_PAINTER_DYN_SKIP), else the tiles keep what they hold. */
    painter_dynamics_begin(world->painter);
    world->scene_cycle++;

    /* Runtime-spawned locs (zone LOC_ADD_CHANGE, e.g. an open door). The painter
     * static set is baked at build time, so these live in the scenery pool but
     * must be re-registered every cycle. Registered before the dynamics below so
     * they draw with the scenery (behind players/NPCs), matching a normal loc. */
    pool = &world->entities.scenery;
    /* The pool holds every static loc of the scene as well; walking it to
     * find the runtime spawns is paid only while there are any. @see
     * World::runtime_spawn_count. */
    for( int si = world->runtime_spawn_count > 0 ? World_EntityPoolHead(pool) : WORLD_ENTITY_NIL;
         si != WORLD_ENTITY_NIL;
         si = World_EntityPoolNext(pool, si) )
    {
        struct WorldEntity_Scenery* sc = World_EntityPoolGet(pool, si);
        if( !sc || !sc->runtime_spawn || sc->element_id < 0 )
            continue;
        int grid_x = sc->grid_position.x;
        int grid_z = sc->grid_position.z;
        int paint_level;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        /* The scenery pool holds cache levels; the painter wants the level the
         * build's bridge push-down parked that tile on, which is the one the
         * static locs beside this one ended up in. */
        paint_level = World_LocPaintLevel(world, grid_x, grid_z, sc->grid_position.level);
        /* Wall locs re-register with their recorded wallside so the painter
         * orders them like a built wall (drawn on the correct side of the
         * tile); the removal path released the tile slot and reset_to_static
         * frees dynamic wall slots each frame, so the exclusive-slot claim is
         * safe. Everything else draws as normal scenery. */
        if( sc->painter_wall_ab >= 0 )
            painter_add_wall(
                world->painter, grid_x, grid_z, paint_level, sc->element_id,
                sc->painter_wall_ab, sc->painter_wall_side);
        /* Ground decor (shape 22) belongs in the tile's exclusive decor slot,
         * not in its scenery chain. The slot is emitted in the tile's BASE
         * step, ahead of every scenery element whose footprint covers the
         * tile — which is the whole difference for a puddle spawned under a
         * 5x5 boss: as scenery it sorted against him and won on any tile
         * nearer the camera than his anchor. */
        else if( sc->painter_ground_decor )
            painter_add_ground_decor_dynamic(
                world->painter, grid_x, grid_z, paint_level, sc->element_id);
        else
            painter_add_normal_scenery(
                world->painter,
                grid_x,
                grid_z,
                paint_level,
                sc->element_id,
                sc->size_x > 0 ? sc->size_x : 1,
                sc->size_z > 0 ? sc->size_z : 1,
                (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, sc->element_id) : 0));
    }

    if( world->suppress_dynamic_population )
    {
        painter_dynamics_commit(world->painter);
        return;
    }

    /* World entities (boats) go in with the runtime-spawn locs: the reference
     * inserts each one as a temporary radius-60 GameObject in the parent scene,
     * so it is a loc for ordering purposes and must land in the loc tier, ahead
     * of ground items and actors. */
    if( world->world_entity_register_fn )
        world->world_entity_register_fn(world->world_entity_register_userdata, world);

    /* Ground items render below entities (reference tile.groundObject draws in
     * the tile's base step, before any dynamic sprite). Only the local plane —
     * reference keeps objStacks[minusedlevel] only. Registered first so
     * insertion-order ties keep them behind stacked players/NPCs. */
    pool = &world->entities.obj_stack;
    for( int oi = World_EntityPoolHead(pool); oi != WORLD_ENTITY_NIL;
         oi = World_EntityPoolNext(pool, oi) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, oi);
        if( !stack || stack->element_id < 0 )
            continue;
        /* A DECK world (its actors are borrowed from the carrier: the only
         * worlds with a foreign-actor hook) has no minusedlevel of its own —
         * world_local_level answers 0 there, while a drop lands on the plane
         * the rider walks, the deck's config plane (1 on the Pandemonium).
         * The deck painter draws every plane (level mask 0xF, like its locs
         * and its borrowed actors, each at their own plane), so its ground
         * items register at their own plane too. Filtering them against 0
         * made every deck drop invisible and so unpickable (seam18 C). */
        int obj_level = world->foreign_actor_register_fn ? stack->grid_position.level
                                                          : local_level;
        if( stack->grid_position.level != obj_level )
            continue;
        int grid_x = stack->grid_position.x;
        int grid_z = stack->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        painter_add_normal_scenery_ex(
            world->painter,
            grid_x,
            grid_z,
            obj_level,
            stack->element_id,
            1,
            1,
            (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, stack->element_id) : 0),
            World_ObjRaiseGet(world, grid_x, grid_z, obj_level) > 0 ? (uint8_t)PNTR_SCENERY_RAISED
                                                                   : 0);
    }

    world_dyn_register_players(world, /*only_local=*/true, local_level);
    world_dyn_register_npcs(world, /*alwaysontop=*/true, local_level);
    world_dyn_register_players(world, /*only_local=*/false, local_level);
    world_dyn_register_npcs(world, /*alwaysontop=*/false, local_level);

    /* Actors standing on THIS world that another world owns the records for —
     * i.e. this world is a boat deck and someone has boarded it. Last of the
     * actor tier and ahead of projectiles, so a deck player sorts against deck
     * locs and deck graphics exactly as a mainland player sorts on land. */
    if( world->foreign_actor_register_fn )
        world->foreign_actor_register_fn(world->foreign_actor_register_userdata, world);

    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, i);
        /* TORIRS_PROJ_DEBUG=1: narrate the paint gate — the difference between
         * "no projectile exists" and "one exists and is being culled" is
         * invisible on screen and has burned a session each way. */
        {
            static int proj_debug = -1;

            if( proj_debug < 0 )
                proj_debug = getenv("TORIRS_PROJ_DEBUG") != NULL;
            if( proj_debug && p && p->element_id >= 0 )
                fprintf(stderr,
                        "proj paint: el=%d cycle=%d t1=%d t2=%d level=%d local=%d at %d,%d "
                        "y=%d\n",
                        p->element_id, p->cycle, p->t1, p->t2, p->level, local_level,
                        (int)p->x >> 7, (int)p->z >> 7, (int)p->y);
        }
        /* Reference addProjectiles: unlink when level !== minusedlevel. */
        if( !p || p->element_id < 0 || p->cycle < p->t1 || p->level != local_level )
            continue;
        struct World_PainterFootprint footprint;
        if( !World_EntityPainterFootprint(
                (int)p->x,
                (int)p->z,
                WORLD_PROJECTILE_PAINTER_PADDING,
                /*yaw=*/0,
                /*forward_padding=*/0, /* reference addDynamic passes false for projectiles */
                world->_scene_size,
                &footprint) )
            continue; /* off-edge padded span: reference draws nothing */
        painter_add_normal_scenery(
            world->painter,
            footprint.sx,
            footprint.sz,
            local_level,
            p->element_id,
            footprint.size_x,
            footprint.size_z,
            (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, p->element_id) : 0));
    }

    pool = &world->entities.spotanim;
    for( int si = World_EntityPoolHead(pool); si != WORLD_ENTITY_NIL;
         si = World_EntityPoolNext(pool, si) )
    {
        struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, si);
        /* Reference addMapAnim: unlink when level !== minusedlevel. */
        if( !s || s->element_id < 0 || !s->active || s->level != local_level )
            continue;
        int grid_x = (int)(s->draw_position.x >> 7);
        int grid_z = (int)(s->draw_position.z >> 7);
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        {
            /*
             * The graphic's SPAN is its model's reach, not one tile.
             *
             * The reference adds a map anim with addDynamic's 60-unit pad,
             * which is one tile for a tile-centred graphic -- right for a
             * splash, and wrong for anything wider: the Great Olm's crystal
             * bomb explodes over a 7x7, and registered on its own tile it was
             * drawn before every nearer tile, whose ground and scenery then
             * painted over the half of the explosion that reached across
             * them. A graphic whose posed model reaches past the pad gets a
             * footprint over the tiles it actually covers, so the painter
             * draws it after them. The cylinder test first: the vertex walk
             * is only paid for a graphic that is wide at all.
             */
            int sx = grid_x;
            int sz = grid_z;
            int size_x = 1;
            int size_z = 1;
            int const radius =
                world->scene ? ToriDraw_SceneElementModelRadius(world->scene, s->element_id) : 0;

            if( radius > WORLD_PROJECTILE_PAINTER_PADDING )
            {
                struct World_PainterFootprint footprint;
                int reach_x = 0;
                int reach_z = 0;
                int pad;

                ToriDraw_SceneElementModelReachXZ(world->scene, s->element_id, &reach_x, &reach_z);
                pad = reach_x > reach_z ? reach_x : reach_z;
                if( pad < WORLD_PROJECTILE_PAINTER_PADDING )
                    pad = WORLD_PROJECTILE_PAINTER_PADDING;
                if( World_EntityPainterFootprint(
                        (int)s->draw_position.x,
                        (int)s->draw_position.z,
                        pad,
                        /*yaw=*/0,
                        /*forward_padding=*/0,
                        world->_scene_size,
                        &footprint) )
                {
                    sx = footprint.sx;
                    sz = footprint.sz;
                    size_x = footprint.size_x;
                    size_z = footprint.size_z;
                }
            }
            painter_add_normal_scenery(
                world->painter,
                sx,
                sz,
                local_level,
                s->element_id,
                size_x,
                size_z,
                (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, s->element_id)
                              : 0));
        }
    }

    /* Plugin-owned objects, last, so a plugin's marker sits in front of a
     * graphic sharing its tile rather than behind one -- the same reason
     * spotanims are registered after projectiles. They are ordinary scenery to
     * the painter, which is the whole point of putting them here instead of on
     * the overlay: they sort against the world and are hidden by what stands
     * in front of them.
     *
     * Level-gated like every other dynamic: the reference draws nothing from a
     * plane the camera is not on. */
    pool = &world->entities.plugin_object;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_PluginObject* obj = World_EntityPoolGet(pool, pi);
        if( !obj || obj->element_id < 0 || !obj->active || obj->level != local_level )
            continue;
        int grid_x = (int)(obj->draw_position.x >> 7);
        int grid_z = (int)(obj->draw_position.z >> 7);
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        painter_add_normal_scenery(
            world->painter,
            grid_x,
            grid_z,
            local_level,
            obj->element_id,
            obj->size_x > 0 ? obj->size_x : 1,
            obj->size_z > 0 ? obj->size_z : 1,
            (world->scene ? ToriDraw_SceneElementOcclusionHeight(world->scene, obj->element_id)
                          : 0));
    }

    painter_dynamics_commit(world->painter);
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
World_CycleRegisterDynamics(struct World* world)
{
    assert(world);
    /* Same gate World_Cycle uses: a world whose scene has not landed has no
     * painter grid to register against. */
    if( !world->load_complete )
        return;
    World_CycleRegisterPainterDynamics(world);
}

void
World_RegisterForeignActor(
    struct World* world,
    int element_id,
    int level,
    int deck_x,
    int deck_z,
    int padding,
    int yaw,
    int forward_padding)
{
    assert(world);
    assert(element_id >= 0);
    world_dyn_register_mover(
        world, element_id, level, deck_x, deck_z, padding, yaw, forward_padding);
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

    if( world->painter )
        World_CycleRegisterPainterDynamics(world);
}
