/*
 * PLAYER_INFO / NPC_INFO, osrs1 (info_osrs1.h says what differs from the rs
 * streams and where it was read). Hand-written, like the rs readers: the bit
 * sections are not a per-field layout a spec can state.
 */
#include "info_osrs1.h"

#include "info_rs_internal.h"

#include <assert.h>
#include <string.h>

/* A tracked entry's movement after its info bit: 0 stays with a block,
 * 1 walks, 2 runs, 3 leaves (the caller handles 3). Queues `idx`. */
static void
os1_tracked_move(
    int move_op,
    struct RsExtendedQueue* q,
    RsprotBuf* b,
    RsprotInfoList* out,
    int idx)
{
    if( move_op == 0 )
    {
        rs_info_queue(q, idx);
        return;
    }
    if( move_op == 1 )
    {
        struct RsprotInfoOp* op = rs_info_op(out);
        op->kind = RSPROT_OP_WALKDIR;
        op->value = (uint64_t)rsprot_gbits(b, 3);
    }
    else
    {
        for( int r = 0; r < 2; r++ )
        {
            struct RsprotInfoOp* op = rs_info_op(out);
            op->kind = RSPROT_OP_RUNDIR;
            op->value = (uint64_t)rsprot_gbits(b, 3);
        }
    }
    if( rsprot_gbits(b, 1) )
        rs_info_queue(q, idx);
}

/* A 0-terminated string into the list's bytes; NULL when it ran out. */
static char const*
os1_take_jstr(
    RsprotBuf* b,
    RsprotInfoList* out)
{
    int32_t n = 0;
    char const* s = rsprot_gjstr(b, &n);

    return s ? rsprot_info_text(out, s, n) : NULL;
}

static void
os1_damage(
    RsprotInfoList* out,
    int kind,
    int damage,
    int type,
    int health,
    int total)
{
    struct RsprotInfoOp* op = rs_info_op(out);

    op->kind = kind;
    op->damage.damage = damage;
    op->damage.damage_type = type;
    op->damage.health = (uint8_t)health;
    op->damage.total_health = (uint8_t)total;
}

/* One player's extended blocks, in the client's read order. 0 when the payload
 * ran out (the caller stops). */
static int
os1_player_extended(
    RsprotBuf* b,
    RsprotInfoList* out,
    int mask)
{
    if( mask & OS1_PLAYER_MASK_CHAT )
    {
        int colour_effect = rsprot_g2_12(b);
        int type = rsprot_g1(b);
        int len = rsprot_g1(b);
        uint8_t const* payload = rs_info_take_bytes(b, out, len);
        struct RsprotInfoOp* op;

        if( !payload )
            return 0;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_CHAT;
        op->chat.colour_effect = (uint16_t)colour_effect;
        op->chat.type = (uint8_t)type;
        op->chat.length = (uint8_t)len;
        op->chat.data = payload;
    }
    if( mask & OS1_PLAYER_MASK_APPEARANCE )
    {
        /* gdata_alt1: the block arrives last byte first. The op carries it in
         * the order the client then reads it. */
        uint8_t natural[256];
        int len = rsprot_g1_sub128(b);
        uint8_t const* blob;
        struct RsprotInfoOp* op;

        if( len > rsprot_buf_readable(b) )
        {
            b->err |= RSPROT_BUF_ERR_UNDERFLOW;
            return 0;
        }
        for( int i = 0; i < len; i++ )
            natural[len - 1 - i] = b->data[b->rpos + i];
        b->rpos += len;
        blob = rsprot_info_blob(out, natural, len, RSPROT_IP_DATA);
        if( !blob )
            return 0;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_APPEARANCE;
        op->appearance.appearance = blob;
        op->appearance.len = len;
    }
    if( mask & OS1_PLAYER_MASK_EXACT_MOVE )
    {
        struct RsprotInfoOp* op = rs_info_op(out);

        op->kind = RSPROT_OP_EXACT_MOVE;
        op->exact_move.start_x = (uint8_t)rsprot_g1(b);
        op->exact_move.start_z = (uint8_t)rsprot_g1_neg(b);
        op->exact_move.end_x = (uint8_t)rsprot_g1(b);
        op->exact_move.end_z = (uint8_t)rsprot_g1_add128(b);
        op->exact_move.end_cycle_delta = (uint16_t)rsprot_g2_12_add128(b);
        op->exact_move.start_cycle_delta = (uint16_t)rsprot_g2_12(b);
        op->exact_move.facing = (uint8_t)rsprot_g1_neg(b);
    }
    if( mask & OS1_PLAYER_MASK_FACE_ENTITY )
    {
        int id = rsprot_g2_21_add128(b);
        struct RsprotInfoOp* op = rs_info_op(out);

        op->kind = RSPROT_OP_FACE_ENTITY;
        op->face_entity.entity_id = id == 65535 ? -1 : id;
    }
    if( mask & OS1_PLAYER_MASK_FACE_COORD )
    {
        int x = rsprot_g2_12_add128(b);
        int z = rsprot_g2_21(b);
        struct RsprotInfoOp* op = rs_info_op(out);

        op->kind = RSPROT_OP_FACE_COORD;
        op->face_coord.x = (int16_t)x;
        op->face_coord.z = (int16_t)z;
    }
    if( mask & OS1_PLAYER_MASK_ANIM )
    {
        int seq = rsprot_g2_12_add128(b);
        int delay = rsprot_g1_neg(b);
        struct RsprotInfoOp* op = rs_info_op(out);

        op->kind = RSPROT_OP_SEQUENCE;
        op->sequence.sequence_id = seq == 65535 ? -1 : seq;
        op->sequence.delay = (uint8_t)delay;
    }
    if( mask & OS1_PLAYER_MASK_SPOTANIM )
    {
        int id = rsprot_g2_21(b);
        int height_delay = rsprot_g4_1234(b);
        struct RsprotInfoOp* op = rs_info_op(out);

        op->kind = RSPROT_OP_SPOTANIM;
        op->spotanim.spotanim_id = id == 65535 ? -1 : id;
        op->spotanim.height_delay = height_delay;
    }
    if( mask & OS1_PLAYER_MASK_HIT2 )
    {
        int damage = rsprot_g1_add128(b);
        int type = rsprot_g1_sub128(b);
        int health = rsprot_g1(b);
        int total = rsprot_g1_neg(b);

        os1_damage(out, RSPROT_OP_DAMAGE2, damage, type, health, total);
    }
    if( mask & OS1_PLAYER_MASK_SAY )
    {
        char const* text = os1_take_jstr(b, out);
        struct RsprotInfoOp* op;

        if( !text )
            return 0;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_SAY;
        op->say.text = text;
    }
    if( mask & OS1_PLAYER_MASK_HIT )
    {
        int damage = rsprot_g1_add128(b);
        int type = rsprot_g1_sub128(b);
        int health = rsprot_g1_add128(b);
        int total = rsprot_g1(b);

        os1_damage(out, RSPROT_OP_DAMAGE, damage, type, health, total);
    }
    return !b->err;
}

int
player_info_osrs1(
    uint8_t const* data,
    int length,
    RsprotInfoList* out)
{
    struct RsExtendedQueue queue;
    struct RsExtendedQueue* q = &queue;
    RsprotBuf b;
    int new_idx = 0;
    int count;

    assert(data);
    assert(out);
    rsprot_info_list_begin(out);
    q->count = 0;
    rsprot_buf_wrap_read(&b, data, length);
    rsprot_buf_bit_begin(&b);

    /* The local player (getPlayerPosLocal). */
    {
        struct RsprotInfoOp* op = rs_info_op(out);
        op->kind = RSPROT_OP_SET_LOCAL_PLAYER;
    }
    if( rsprot_gbits(&b, 1) == 0 )
    {
        struct RsprotInfoOp* op = rs_info_op(out);
        op->kind = RSPROT_OP_INFO;
        op->value = 0;
    }
    else
    {
        int move_op = rsprot_gbits(&b, 2);

        if( move_op == 3 )
        {
            int level = rsprot_gbits(&b, 2);
            int x = rsprot_gbits(&b, 7);
            int extended = rsprot_gbits(&b, 1);
            int z = rsprot_gbits(&b, 7);
            int jump = rsprot_gbits(&b, 1);
            struct RsprotInfoOp* op = rs_info_op(out);

            op->kind = RSPROT_OP_LOCAL_XZLEVEL;
            op->xz_level.x = (int16_t)x;
            op->xz_level.z = (int16_t)z;
            op->xz_level.level = (uint8_t)level;
            op->xz_level.jump = jump != 0;
            if( extended )
                rs_info_queue(q, RS_PLAYER_INFO_LOCAL_PLAYER_IDX);
        }
        else
            os1_tracked_move(move_op, q, &b, out, RS_PLAYER_INFO_LOCAL_PLAYER_IDX);
    }

    /* Tracked players (getPlayerPosOldVis). Op 3 removes, and a removed entry
     * is not part of the rebuilt list (see player_info_rs_v1.c). */
    count = rsprot_gbits(&b, 8);
    {
        struct RsprotInfoOp* op = rs_info_op(out);
        op->kind = RSPROT_OP_COUNT_RESET;
        op->value = (uint64_t)count;
    }
    for( int old_idx = 0; old_idx < count; old_idx++ )
    {
        int info = rsprot_gbits(&b, 1);
        int move_op = info ? rsprot_gbits(&b, 2) : -1;
        struct RsprotInfoOp* op;

        if( move_op == 3 )
        {
            op = rs_info_op(out);
            op->kind = RSPROT_OP_CLEAR_OLD;
            op->value = (uint64_t)old_idx;
            continue;
        }
        op = rs_info_op(out);
        op->kind = RSPROT_OP_ADD_OLD;
        op->value = (uint64_t)old_idx;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_INFO;
        op->value = (uint64_t)info;
        if( info )
            os1_tracked_move(move_op, q, &b, out, new_idx);
        new_idx++;
    }

    /* Newcomers (getPlayerPosNewVis): while 11 bits remain. */
    while( b.bit_rpos + 11 <= length * 8 )
    {
        int pid = rsprot_gbits(&b, 11);
        int dz;
        int dx;
        int jump;
        struct RsprotInfoOp* op;

        if( pid == OS1_PLAYER_NEW_TERMINATOR )
            break;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_ADD_NEW;
        op->value = (uint64_t)pid;
        dz = rsprot_gbits(&b, 5);
        if( dz > 15 )
            dz -= 32;
        (void)rsprot_gbits(&b, 3); /* the facing a newcomer starts with */
        dx = rsprot_gbits(&b, 5);
        if( dx > 15 )
            dx -= 32;
        jump = rsprot_gbits(&b, 1);
        op = rs_info_op(out);
        op->kind = RSPROT_OP_DELTA_XZ;
        op->delta_xz.dx = (int16_t)dx;
        op->delta_xz.dz = (int16_t)dz;
        op->delta_xz.jump = jump != 0;
        if( rsprot_gbits(&b, 1) )
            rs_info_queue(q, new_idx);
        new_idx++;
    }

    rsprot_buf_bit_end(&b);
    for( int i = 0; i < q->count && !b.err; i++ )
    {
        int idx = q->idx[i];
        int mask;
        struct RsprotInfoOp* op;

        if( out->overflow )
            break;
        op = rs_info_op(out);
        op->kind = idx == RS_PLAYER_INFO_LOCAL_PLAYER_IDX ? RSPROT_OP_SET_LOCAL_PLAYER : RSPROT_OP_SET_EXT;
        op->value = (uint64_t)idx;
        mask = rsprot_g1(&b);
        if( mask & OS1_PLAYER_MASK_BIG )
            mask += rsprot_g1(&b) << 8;
        if( !os1_player_extended(&b, out, mask) )
            break;
    }
    rs_info_end(&b, out);
    return out->count;
}

int
npc_info_osrs1(
    uint8_t const* data,
    int length,
    RsprotInfoList* out)
{
    struct RsExtendedQueue queue;
    struct RsExtendedQueue* q = &queue;
    RsprotBuf b;
    int new_idx;

    assert(data);
    assert(out);
    rsprot_info_list_begin(out);
    q->count = 0;
    rsprot_buf_wrap_read(&b, data, length);
    rsprot_buf_bit_begin(&b);
    /* The tracked section is the rs one bit for bit (getNpcPosOldVis). */
    new_idx = rs_npc_info_old_vis(&b, q, out);

    /* Newcomers (getNpcPosNewVis): while 27 bits remain. */
    while( b.bit_rpos + 27 <= length * 8 )
    {
        int slot = rsprot_gbits(&b, 15);
        int dz;
        int dx;
        int extended;
        int jump;
        int type;
        struct RsprotInfoOp* op;

        if( slot == OS1_NPC_NEW_TERMINATOR )
            break;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_ADD_NEW;
        op->value = (uint64_t)slot;
        (void)rsprot_gbits(&b, 3); /* the facing a newcomer starts with */
        dz = rsprot_gbits(&b, 5);
        if( dz > 15 )
            dz -= 32;
        extended = rsprot_gbits(&b, 1);
        jump = rsprot_gbits(&b, 1);
        type = rsprot_gbits(&b, 14);
        dx = rsprot_gbits(&b, 5);
        if( dx > 15 )
            dx -= 32;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_NPCTYPE;
        op->value = (uint64_t)type;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_DELTA_XZ;
        op->delta_xz.dx = (int16_t)dx;
        op->delta_xz.dz = (int16_t)dz;
        op->delta_xz.jump = jump != 0;
        if( extended )
            rs_info_queue(q, new_idx);
        new_idx++;
    }

    rsprot_buf_bit_end(&b);
    for( int i = 0; i < q->count && !b.err; i++ )
    {
        int mask;
        struct RsprotInfoOp* op;

        if( out->overflow )
            break;
        op = rs_info_op(out);
        op->kind = RSPROT_OP_SET_EXT;
        op->value = (uint64_t)q->idx[i];
        mask = rsprot_g1(&b);
        if( mask & OS1_NPC_MASK_HIT )
        {
            int damage = rsprot_g1(&b);
            int type = rsprot_g1_neg(&b);
            int health = rsprot_g1_add128(&b);
            int total = rsprot_g1_add128(&b);

            os1_damage(out, RSPROT_OP_DAMAGE, damage, type, health, total);
        }
        if( mask & OS1_NPC_MASK_FACE_ENTITY )
        {
            int id = rsprot_g2_21(&b);

            op = rs_info_op(out);
            op->kind = RSPROT_OP_FACE_ENTITY;
            op->face_entity.entity_id = id == 65535 ? -1 : id;
        }
        if( mask & OS1_NPC_MASK_FACE_COORD )
        {
            int x = rsprot_g2_21_add128(&b);
            int z = rsprot_g2_21_add128(&b);

            op = rs_info_op(out);
            op->kind = RSPROT_OP_FACE_COORD;
            op->face_coord.x = (int16_t)x;
            op->face_coord.z = (int16_t)z;
        }
        if( mask & OS1_NPC_MASK_SPOTANIM )
        {
            int id = rsprot_g2_21(&b);
            int height_delay = rsprot_g4_1234(&b);

            op = rs_info_op(out);
            op->kind = RSPROT_OP_SPOTANIM;
            op->spotanim.spotanim_id = id == 65535 ? -1 : id;
            op->spotanim.height_delay = height_delay;
        }
        if( mask & OS1_NPC_MASK_ANIM )
        {
            int seq = rsprot_g2_21_add128(&b);
            int delay = rsprot_g1_add128(&b);

            op = rs_info_op(out);
            op->kind = RSPROT_OP_SEQUENCE;
            op->sequence.sequence_id = seq == 65535 ? -1 : seq;
            op->sequence.delay = (uint8_t)delay;
        }
        if( mask & OS1_NPC_MASK_CHANGE_TYPE )
        {
            int type = rsprot_g2_12(&b);

            op = rs_info_op(out);
            op->kind = RSPROT_OP_CHANGE_TYPE;
            op->change_type.npc_type = type;
        }
        if( mask & OS1_NPC_MASK_SAY )
        {
            char const* text = os1_take_jstr(&b, out);

            if( !text )
                break;
            op = rs_info_op(out);
            op->kind = RSPROT_OP_SAY;
            op->say.text = text;
        }
        if( mask & OS1_NPC_MASK_HIT2 )
        {
            int damage = rsprot_g1_sub128(&b);
            int type = rsprot_g1_sub128(&b);
            int health = rsprot_g1_sub128(&b);
            int total = rsprot_g1_add128(&b);

            os1_damage(out, RSPROT_OP_DAMAGE2, damage, type, health, total);
        }
    }
    rs_info_end(&b, out);
    return out->count;
}
