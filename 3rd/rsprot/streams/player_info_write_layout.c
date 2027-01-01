#include "player_info_write.h"
#include "player_info_layout.h"

#include <assert.h>
#include "../src/rsprot_buf.h"

/*
 * PLAYER_INFO's extended-info tail at any revision RSProt lays out
 * (player_info_layout.c, generated from spec/streams/player_info.ini -- the
 * rows the client's reader for that revision is generated from): each block's
 * flag bit, the continuation bits, the block order and every field's byte
 * transform. Nothing here names a revision. The bit sections ahead of the tail
 * are player_info_write.c's, as for every version 6 revision.
 *
 * Blocks this server writes: EXACT_MOVE, NAME_EXTRAS, TINTING, PLAYER_RESET,
 * MOVE_SPEED, SEQUENCE, HITMARK, SPOTANIMS_LOOP, HEADBAR, APPEARANCE,
 * TRANSPARENCY, CHAT, FACING, TEMPORARY_MOVE_SPEED.
 */

static void
put_blob(RsprotBuf* buf, uint8_t order, const uint8_t* data, int len)
{
    switch( order )
    {
    case RSPROT_IP_DATA:
        rsprot_pdata(buf, data, len);
        break;
    case RSPROT_IP_DATA_REV:
        rsprot_pdata_rev(buf, data, len);
        break;
    case RSPROT_IP_DATA_ADD128:
        rsprot_pdata_add128(buf, data, len);
        break;
    case RSPROT_IP_DATA_REV_ADD128:
        rsprot_pdata_rev_add128(buf, data, len);
        break;
    default:
        assert(0);
        break;
    }
}

static void
put_flag(RsprotBuf* buf, const PlayerInfoV6Write* lay, uint32_t flag)
{
    /* ext[i] sits in byte i and announces byte i + 1; the widest is decided
     * first, because setting it widens the word the next test reads. */
    for( int i = 2; i >= 0; i-- )
    {
        if( lay->ext[i] && (flag & (0xffffffffu << (8 * (i + 1)))) )
            flag |= lay->ext[i];
    }
    rsprot_p1(buf, (int32_t)(flag & 0xff));
    for( int i = 0; i < 3 && lay->ext[i] && (flag & lay->ext[i]); i++ )
        rsprot_p1(buf, (int32_t)((flag >> (8 * (i + 1))) & 0xff));
}

static void
write_extended(
    RsprotBuf* buf,
    const PlayerInfoV6Write* lay,
    const uint8_t* appearance,
    int appearance_len,
    const struct RsprotPlayerExt* ext)
{
    int want[RSPROT_PLAYER_INFO_B_COUNT] = { 0 };
    uint32_t flag = 0;

    want[RSPROT_PLAYER_INFO_B_APPEARANCE] = appearance && appearance_len > 0;
    if( ext )
    {
        want[RSPROT_PLAYER_INFO_B_HITMARK] = ext->has_hit;
        want[RSPROT_PLAYER_INFO_B_HEADBAR] = ext->has_headbar;
        want[RSPROT_PLAYER_INFO_B_FACING] = ext->has_face;
        want[RSPROT_PLAYER_INFO_B_SEQUENCE] = ext->has_seq;
        want[RSPROT_PLAYER_INFO_B_CHAT] = ext->has_chat;
        want[RSPROT_PLAYER_INFO_B_SPOTANIMS_LOOP] = ext->has_spotanim;
        want[RSPROT_PLAYER_INFO_B_TEMPORARY_MOVE_SPEED] = ext->has_temp_move_speed;
        want[RSPROT_PLAYER_INFO_B_MOVE_SPEED] = ext->has_move_speed;
        want[RSPROT_PLAYER_INFO_B_EXACT_MOVE] = ext->has_exact_move;
        want[RSPROT_PLAYER_INFO_B_TINTING] = ext->has_tint;
        want[RSPROT_PLAYER_INFO_B_TRANSPARENCY] = ext->has_transparency;
        want[RSPROT_PLAYER_INFO_B_NAME_EXTRAS] = ext->has_name_extras;
        want[RSPROT_PLAYER_INFO_B_PLAYER_RESET] = ext->has_player_reset;
    }
    for( int b = 0; b < RSPROT_PLAYER_INFO_B_COUNT; b++ )
    {
        if( !want[b] )
            continue;
        /* Every revision with a layout has every block above. */
        assert(lay->bit[b]);
        flag |= lay->bit[b];
    }
    if( flag == 0 )
        return;
    put_flag(buf, lay, flag);

    for( int o = 0; o < lay->order_count; o++ )
    {
        int const b = lay->order[o];

        if( !want[b] )
            continue;
        switch( b )
        {
        case RSPROT_PLAYER_INFO_B_EXACT_MOVE:
            lay->exact_move.dx1(buf, ext->exact_start_x);
            lay->exact_move.dz1(buf, ext->exact_start_z);
            lay->exact_move.dx2(buf, ext->exact_end_x);
            lay->exact_move.dz2(buf, ext->exact_end_z);
            lay->exact_move.delay1(buf, ext->exact_start_cycle);
            lay->exact_move.delay2(buf, ext->exact_end_cycle);
            lay->exact_move.direction(buf, ext->exact_facing);
            break;
        case RSPROT_PLAYER_INFO_B_NAME_EXTRAS:
            /* Before the name, after it, after the combat level. */
            assert(ext->name_before);
            assert(ext->name_after);
            assert(ext->name_after_level);
            rsprot_pjstr(buf, ext->name_before);
            rsprot_pjstr(buf, ext->name_after);
            rsprot_pjstr(buf, ext->name_after_level);
            break;
        case RSPROT_PLAYER_INFO_B_TINTING:
            lay->tinting.start(buf, ext->tint_start_cycle & 0xffff);
            lay->tinting.end(buf, ext->tint_end_cycle & 0xffff);
            lay->tinting.hue(buf, ext->tint_hue & 0xff);
            lay->tinting.saturation(buf, ext->tint_saturation & 0xff);
            lay->tinting.lightness(buf, ext->tint_lightness & 0xff);
            lay->tinting.weight(buf, ext->tint_weight & 0xff);
            break;
        case RSPROT_PLAYER_INFO_B_PLAYER_RESET:
            lay->player_reset.value(buf, ext->player_reset);
            break;
        case RSPROT_PLAYER_INFO_B_MOVE_SPEED:
            lay->move_speed.value(buf, ext->move_speed);
            break;
        case RSPROT_PLAYER_INFO_B_SEQUENCE:
            /* -1 none: a two-byte writer puts 0xFFFF, a four-byte one all ones. */
            lay->sequence.id(buf, ext->seq_id < 0 ? -1 : ext->seq_id);
            lay->sequence.delay(buf, ext->seq_delay);
            break;
        case RSPROT_PLAYER_INFO_B_HITMARK:
        {
            int const slots = ext->hit_slots > 0 ? ext->hit_slots : 4;
            int extra = ext->hit_extra_count;

            if( extra < 0 )
                extra = 0;
            if( extra > (int)(sizeof(ext->hit_extra) / sizeof(ext->hit_extra[0])) )
                extra = (int)(sizeof(ext->hit_extra) / sizeof(ext->hit_extra[0]));
            lay->hitmark.count(buf, 1 + extra);
            lay->hitmark.type(buf, ext->hit_type);
            lay->hitmark.value(buf, ext->hit_value);
            lay->hitmark.delay(buf, ext->hit_delay);
            lay->hitmark.limit(buf, slots);
            for( int i = 0; i < extra; i++ )
            {
                lay->hitmark.type(buf, ext->hit_extra[i].type);
                lay->hitmark.value(buf, ext->hit_extra[i].value);
                lay->hitmark.delay(buf, ext->hit_extra[i].delay);
                lay->hitmark.limit(buf, slots);
            }
            break;
        }
        case RSPROT_PLAYER_INFO_B_SPOTANIMS_LOOP:
            assert(ext->spotanim_count > 0);
            assert(ext->spotanim_count <= RSPROT_PLAYER_SPOTANIM_MAX);
            lay->spotanims_loop.count(buf, ext->spotanim_count);
            for( int i = 0; i < ext->spotanim_count; i++ )
            {
                struct RsprotPlayerSpotanim const* spot = &ext->spotanims[i];

                lay->spotanims_loop.slot(buf, spot->slot);
                lay->spotanims_loop.id(buf, spot->id < 0 ? 65535 : spot->id);
                lay->spotanims_loop.height_delay(buf, spot->height_delay);
                lay->spotanims_loop.loop(buf, 0); /* this server's spot anims play once */
            }
            break;
        case RSPROT_PLAYER_INFO_B_HEADBAR:
            /* The bar, and its extras; a bar with no duration has no end fill,
             * a removed one nothing after its duration. */
            lay->headbar.count(buf, 1 + ext->headbar_extra_count);
            lay->headbar.type(buf, ext->headbar_type);
            lay->headbar.end_time(buf, ext->headbar_duration);
            if( ext->headbar_duration != RSPROT_HEADBAR_REMOVE )
            {
                lay->headbar.start_time(buf, ext->headbar_start_delay);
                lay->headbar.start_fill(buf, ext->headbar_start_fill);
                if( ext->headbar_duration > 0 )
                    lay->headbar.end_fill(buf, ext->headbar_end_fill);
            }
            for( int i = 0; i < ext->headbar_extra_count; i++ )
            {
                lay->headbar.type(buf, ext->headbar_extra[i].type);
                lay->headbar.end_time(buf, 0);
                lay->headbar.start_time(buf, ext->headbar_extra[i].start_delay);
                lay->headbar.start_fill(buf, ext->headbar_extra[i].start_fill);
            }
            break;
        case RSPROT_PLAYER_INFO_B_APPEARANCE:
            lay->appearance.data_len(buf, appearance_len & 0xff);
            put_blob(buf, lay->appearance.data_order, appearance, appearance_len);
            break;
        case RSPROT_PLAYER_INFO_B_TRANSPARENCY:
            lay->transparency.start(buf, ext->transparency_start_cycle & 0xffff);
            lay->transparency.end(buf, ext->transparency_end_cycle & 0xffff);
            lay->transparency.alpha_start(buf, ext->transparency_from & 0xff);
            lay->transparency.alpha_end(buf, ext->transparency_to & 0xff);
            lay->transparency.use_start(buf, ext->transparency_use_start ? 1 : 0);
            break;
        case RSPROT_PLAYER_INFO_B_CHAT:
            /* Never auto-typed; the text in the revision's byte order. */
            lay->chat.colour_effects(buf, ext->chat_colour_effect);
            lay->chat.mod_icon(buf, ext->chat_type);
            lay->chat.autotyper(buf, 0);
            lay->chat.data_len(buf, ext->chat_len);
            put_blob(buf, lay->chat.data_order, ext->chat_data, ext->chat_len);
            for( int i = 0; i < rsprot_player_chat_patterns(ext); i++ )
                lay->chat.pattern(buf, ext->chat_pattern[i]);
            break;
        case RSPROT_PLAYER_INFO_B_FACING:
        {
            struct RsprotFace const* face = &ext->face;
            int header = face->walk_mode | ((int)face->kind << 3) | (face->instant ? 0x40 : 0);

            lay->facing.flag(buf, header);
            switch( face->kind )
            {
            case RSPROT_FACE_KIND_ENTITY:
                lay->facing.entity_type(buf, face->entity_type);
                lay->facing.index(buf, face->entity_index < 0 ? -1 : face->entity_index);
                lay->facing.fallback_angle(buf, face->entity_fallback_angle);
                break;
            case RSPROT_FACE_KIND_LOC:
                lay->facing.x(buf, face->x);
                lay->facing.z(buf, face->z);
                lay->facing.size(buf, (face->size_z << 4) | face->size_x);
                break;
            case RSPROT_FACE_KIND_ANGLE:
                lay->facing.angle(buf, face->angle);
                break;
            case RSPROT_FACE_KIND_RESET:
            default:
                break;
            }
            break;
        }
        case RSPROT_PLAYER_INFO_B_TEMPORARY_MOVE_SPEED:
            lay->temporary_move_speed.value(buf, ext->temp_move_speed);
            break;
        default:
            assert(0);
            break;
        }
    }
}

void
player_info_layout_write(
    struct RsprotBuf* buf,
    struct RsprotPlayerInfoWriter* state,
    const struct RsprotPlayerUpdate* updates,
    int count,
    const struct PlayerInfoV6Write* layout)
{
    const struct RsprotPlayerUpdate* extended[RSPROT_INFO_PLAYER_SLOTS];
    int n;

    assert(layout);
    n = rsprot_player_info_write_sections(buf, state, updates, count, extended);
    for( int i = 0; i < n; ++i )
        write_extended(
            buf, layout, extended[i]->appearance, extended[i]->appearance_len, extended[i]->ext);
}
