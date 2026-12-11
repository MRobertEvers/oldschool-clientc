#include "dat2_config_npc.h"
#include "../rscache_alloc.h"

#include "dat2_entity_ops.h"

#include "../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Record that the stream stated `field` (an RSCACHE_NPC_FIELD_* suffix). */
#define NPC_SET(field) RSCache_PresenceSet(&npc->present, RSCACHE_NPC_FIELD_##field)

static void
decode_npc_type(
    struct RSCache_Dat2ConfigNpc* npc,
    int flags,
    struct RSCache_Buffer* buffer);

/**
 * The RS2 build at which npc model ids became varuint.
 *
 * From rsmv's `src/opcodes/npcs.jsonc`, which gates opcode 0x01 and 0x3C on
 * `buildnr >= 669`. Everything else that separates the two RS2 npc streams
 * moves at the same time, so one threshold selects the whole codec.
 */
#define REV_NPC_RS2_VARUINT_MODELS 669

int
RSCache_Dat2ConfigNpcCodecVersion(const struct RSCache* cache)
{
    int derived = RSCACHE_CODEC_NPC_OSRS;
    if( RSCache_IsRs2Dat2(cache) )
    {
        derived = RSCache_RevisionAtLeastRs2(
                      cache,
                      RSCACHE_TYPE_NPC,
                      REV_NPC_RS2_VARUINT_MODELS,
                      RSCACHE_GROUP_REVISION_UNKNOWN,
                      false)
                      ? RSCACHE_CODEC_NPC_RS2_BUILD669
                      : RSCACHE_CODEC_NPC_RS2;
    }
    /* An explicit pin from the revision module wins — that is the point of the pin. */
    return RSCache_CodecVersionOr(cache, RSCACHE_TYPE_NPC, derived);
}

int
RSCache_Dat2ConfigNpcFlags(const struct RSCache* cache)
{
    int flags = 0;

    /* The codec version decides the stream shape; the flag is how the shared
     * decoder body is told which one it is. Routing it through CodecVersion
     * rather than testing the revision here is what lets a revision module pin
     * it explicitly. */
    if( RSCache_Dat2ConfigNpcCodecVersion(cache) == RSCACHE_CODEC_NPC_RS2_BUILD669 )
        return RSCACHE_CONFIG_NPC_DECODE_RS2_BUILD669;

    /* The head-icon bitfield is an OldSchool-only addition. Non-OSRS (RS2 dat1,
     * RS2 dat2) takes the RS2 opcode set and never reaches the OSRS threshold —
     * comparing an RS2 revision against it would be the D16 trap. */
    if( !RSCache_IsOsrs(cache) )
        return RSCACHE_CONFIG_NPC_DECODE_RS2;

    /* Default true when the cache is unidentified. Every OSRS dat2 cache the
     * client ships is at or past this gate, and the modern shape is what the
     * previous hardcoded `true` produced. */
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 210, RSCACHE_NPC_ARCHIVE_REV_210, true) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS;

    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 231, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 233, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV233_OP111;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 234, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 235, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 236, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS;
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 237, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
    {
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS;
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS;
    }
    if( RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_NPC, 241, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        flags |= RSCACHE_CONFIG_NPC_DECODE_REV241_RECOLOR_ALL;

    return flags;
}

/** Write a model id list as `small_opcode` (u16 ids) or `int_opcode` (u32 ids). */
static void
encode_model_list(
    struct RSCache_Buffer* buffer,
    unsigned flags,
    int small_opcode,
    int int_opcode,
    const int* ids,
    int count)
{
    bool use_int_ids = (flags & RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS) != 0;

    assert(count == 0 || ids);
    if( !use_int_ids )
    {
        for( int i = 0; i < count; i++ )
        {
            if( ids[i] < 0 || ids[i] > 0xFFFF )
            {
                use_int_ids = true;
                break;
            }
        }
    }
    p1(buffer, use_int_ids ? int_opcode : small_opcode);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        if( use_int_ids )
            p4_1234(buffer, ids[i]);
        else
            p2_12(buffer, ids[i]);
    }
}

/** Opcode 17 / 115 / 117: a movement animation and its three turn variants. */
static void
encode_turn_anims(
    struct RSCache_Buffer* buffer,
    int opcode,
    int forward,
    int back,
    int left,
    int right)
{
    p1(buffer, opcode);
    p2_12(buffer, forward);
    p2_12(buffer, back);
    p2_12(buffer, left);
    p2_12(buffer, right);
}

uint32_t
RSCache_Dat2ConfigNpcEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigNpc* npc,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(cache);
    assert(npc);
    assert(out);

    const struct RSCache_Presence* has = &npc->present;
    unsigned flags = (unsigned)RSCache_Dat2ConfigNpcFlags(cache);
    bool oldschool_ops = !(flags & RSCACHE_CONFIG_NPC_DECODE_RS2);

#define NPC_HAS(field) RSCache_PresenceHas(has, RSCACHE_NPC_FIELD_##field)

    /* The wire cannot carry these out of range. Only a field that is written
     * is held to it: an absent one keeps whatever default it has. */
    if( NPC_HAS(MOVEMENT_SOUNDS) &&
        (npc->sound_idle < -1 || npc->sound_idle > 0xFFFE || npc->sound_crawl < -1 ||
         npc->sound_crawl > 0xFFFE || npc->sound_walk < -1 || npc->sound_walk > 0xFFFE ||
         npc->sound_run < -1 || npc->sound_run > 0xFFFE || npc->sound_radius < 0 ||
         npc->sound_radius > 0xFF) )
        return 0;
    if( NPC_HAS(SOUND_VOLUME) &&
        (npc->ambient_sound_volume < 0 || npc->ambient_sound_volume > 0xFF) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Every opcode below is written exactly when its field is present: a field
     * the source stated at its default value is written back, and one it did
     * not state is not. Era gates decide only whether this profile's stream can
     * carry the opcode at all. */

    if( NPC_HAS(MODELS) )
        encode_model_list(&buffer, flags, 1, 61, npc->models, npc->models_count);
    /* An empty name is not an absent one (npc 325 in cache.osrs230 states ""). */
    if( NPC_HAS(NAME) )
    {
        assert(npc->name);
        p1(&buffer, 2);
        pjstr(&buffer, npc->name);
    }
    if( NPC_HAS(DESC) )
    {
        assert(npc->desc);
        p1(&buffer, 3);
        pjstr(&buffer, npc->desc);
    }
    if( NPC_HAS(SIZE) )
    {
        p1(&buffer, 12);
        p1(&buffer, npc->size);
    }
    if( NPC_HAS(READY_ANIM) )
    {
        p1(&buffer, 13);
        p2_12(&buffer, npc->standing_animation);
    }

    /* Opcode 17 carries the walk animation plus its three turn variants; opcode
     * 14 carries the walk animation alone. Both state WALK_ANIM, and 17 also
     * states the turns, so the turns decide the opcode: a record that stated
     * both 14 and 17 comes back as 17 alone, with the same walk value. */
    if( NPC_HAS(WALK_TURN_ANIMS) )
        encode_turn_anims(&buffer, 17, npc->walking_animation, npc->rotate180_animation,
                          npc->rotate_left_animation, npc->rotate_right_animation);
    else if( NPC_HAS(WALK_ANIM) )
    {
        p1(&buffer, 14);
        p2_12(&buffer, npc->walking_animation);
    }

    if( NPC_HAS(IDLE_LEFT_ANIM) )
    {
        p1(&buffer, 15);
        p2_12(&buffer, npc->idle_rotate_left_animation);
    }
    if( NPC_HAS(IDLE_RIGHT_ANIM) )
    {
        p1(&buffer, 16);
        p2_12(&buffer, npc->idle_rotate_right_animation);
    }
    if( NPC_HAS(CATEGORY) )
    {
        p1(&buffer, 18);
        p2_12(&buffer, npc->category);
    }

    for( int i = 0; i < 5; i++ )
    {
        if( !RSCache_PresenceHas(has, RSCACHE_NPC_FIELD_OP1 + i) )
            continue;
        /* The decoder stores a stated "hidden" as an empty slot, so a present
         * slot with no text was "hidden" on the wire, in the spelling kept in
         * `hidden_actions`. An empty string is not an absent one. */
        p1(&buffer, 30 + i);
        pjstr(&buffer,
              npc->actions[i]          ? npc->actions[i]
              : npc->hidden_actions[i] ? npc->hidden_actions[i]
                                       : "Hidden");
    }

    if( NPC_HAS(RECOLOR) )
    {
        assert(npc->recolor_count == 0 || npc->recolor_to_find);
        assert(npc->recolor_count == 0 || npc->recolor_to_replace);
        p1(&buffer, 40);
        p1(&buffer, npc->recolor_count);
        for( int i = 0; i < npc->recolor_count; i++ )
        {
            p2_12(&buffer, npc->recolor_to_find[i]);
            p2_12(&buffer, npc->recolor_to_replace[i]);
        }
    }
    if( NPC_HAS(RETEXTURE) )
    {
        assert(npc->retexture_count == 0 || npc->retexture_to_find);
        assert(npc->retexture_count == 0 || npc->retexture_to_replace);
        p1(&buffer, 41);
        p1(&buffer, npc->retexture_count);
        for( int i = 0; i < npc->retexture_count; i++ )
        {
            p2_12(&buffer, npc->retexture_to_find[i]);
            p2_12(&buffer, npc->retexture_to_replace[i]);
        }
    }
    if( NPC_HAS(RECOLOR_ALL) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV241_RECOLOR_ALL) )
    {
        p1(&buffer, 42);
        p2_12(&buffer, npc->recolor_all);
    }

    if( NPC_HAS(CHATHEADS) )
        encode_model_list(&buffer, flags, 60, 62, npc->chathead_models,
                          npc->chathead_models_count);

    for( int i = 0; i < 6; i++ )
    {
        if( !RSCache_PresenceHas(has, RSCACHE_NPC_FIELD_STAT1 + i) )
            continue;
        p1(&buffer, 74 + i);
        p2_12(&buffer, npc->stats[i]);
    }

    if( NPC_HAS(MINIMAP_HIDDEN) )
        p1(&buffer, 93);
    if( NPC_HAS(COMBAT_LEVEL) )
    {
        p1(&buffer, 95);
        p2_12(&buffer, npc->combat_level);
    }
    if( NPC_HAS(WIDTH_SCALE) )
    {
        p1(&buffer, 97);
        p2_12(&buffer, npc->width_scale);
    }
    if( NPC_HAS(HEIGHT_SCALE) )
    {
        p1(&buffer, 98);
        p2_12(&buffer, npc->height_scale);
    }
    if( NPC_HAS(RENDER_PRIORITY) )
        p1(&buffer, 99);
    if( NPC_HAS(AMBIENT) )
    {
        p1(&buffer, 100);
        p1s(&buffer, npc->ambient);
    }
    if( NPC_HAS(CONTRAST) )
    {
        p1(&buffer, 101);
        /* Stored pre-scaled by 5 (decode opcode 101); undo it for the wire.
         * Exact for every value the decoder can produce. */
        p1s(&buffer, npc->contrast / 5);
    }

    /* Opcode 102's shape is era dependent — the whole reason this encoder takes a
     * profile. Pre-210 it is a single u16 sprite index; from 210 it is a bitfield
     * plus a bigsmart/ushortsmart pair per set bit. */
    if( NPC_HAS(HEAD_ICONS) )
    {
        bool rev210 = (flags & RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS) != 0;

        assert(npc->head_icon_count == 0 || npc->head_icon_archive_ids);
        assert(npc->head_icon_count == 0 || npc->head_icon_sprite_index);
        if( !rev210 )
        {
            p1(&buffer, 102);
            p2_12(&buffer, npc->head_icon_count > 0 ? (int)(uint16_t)npc->head_icon_sprite_index[0]
                                                 : 0);
        }
        else
        {
            int bitfield = 0;
            for( int i = 0; i < npc->head_icon_count && i < 32; i++ )
            {
                if( npc->head_icon_archive_ids[i] != -1 )
                    bitfield |= (1 << i);
            }

            p1(&buffer, 102);
            p1(&buffer, bitfield);
            for( int i = 0; i < npc->head_icon_count; i++ )
            {
                if( (bitfield & (1 << i)) == 0 )
                    continue;
                psmart2or4null(&buffer, npc->head_icon_archive_ids[i]);
                psmart1or2(&buffer, (int)npc->head_icon_sprite_index[i] + 1);
            }
        }
    }

    if( NPC_HAS(ROTATION_SPEED) )
    {
        p1(&buffer, 103);
        p2_12(&buffer, npc->rotation_speed);
    }
    if( NPC_HAS(NOT_INTERACTABLE) )
        p1(&buffer, 107);
    if( NPC_HAS(NO_ROTATION_FLAG) )
        p1(&buffer, 109);
    /* Opcode 111 is overloaded: before rev 233 it sets BOTH isFollower and
     * lowPriorityFollowerOps; from 233 it sets renderPriority=2. Each meaning is
     * written only where the profile reads the opcode that way. */
    if( NPC_HAS(RENDER_PRIORITY_HIGH) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV233_OP111) )
        p1(&buffer, 111);
    if( NPC_HAS(FOLLOWER) && !(flags & RSCACHE_CONFIG_NPC_DECODE_REV233_OP111) )
        p1(&buffer, 111);

    /* 115 carries the run animation plus turn variants, 114 the run alone (and
     * 115 wins when both are stated, as 17 does above). RS2 spends both numbers
     * on shadow modifiers, so neither is written there. */
    if( oldschool_ops && NPC_HAS(RUN_TURN_ANIMS) )
        encode_turn_anims(&buffer, 115, npc->run_animation, npc->run_rotate180_animation,
                          npc->run_rotate_left_animation, npc->run_rotate_right_animation);
    else if( oldschool_ops && NPC_HAS(RUN_ANIM) )
    {
        p1(&buffer, 114);
        p2_12(&buffer, npc->run_animation);
    }

    if( NPC_HAS(CRAWL_TURN_ANIMS) )
        encode_turn_anims(&buffer, 117, npc->crawl_animation, npc->crawl_rotate180_animation,
                          npc->crawl_rotate_left_animation, npc->crawl_rotate_right_animation);
    else if( NPC_HAS(CRAWL_ANIM) )
    {
        p1(&buffer, 116);
        p2_12(&buffer, npc->crawl_animation);
    }

    /* Movement ambience is an index-4 sound dependency, not a sequence frame
     * event. Keep the four movement states and radius together exactly as
     * opcode 134 stores them; -1 is the wire's 65535 sentinel. */
    if( NPC_HAS(MOVEMENT_SOUNDS) )
    {
        p1(&buffer, 134);
        p2_12(&buffer, npc->sound_idle < 0 ? 0xFFFF : npc->sound_idle);
        p2_12(&buffer, npc->sound_crawl < 0 ? 0xFFFF : npc->sound_crawl);
        p2_12(&buffer, npc->sound_walk < 0 ? 0xFFFF : npc->sound_walk);
        p2_12(&buffer, npc->sound_run < 0 ? 0xFFFF : npc->sound_run);
        p1(&buffer, npc->sound_radius);
    }
    if( NPC_HAS(SOUND_VOLUME) )
    {
        p1(&buffer, 140);
        p1(&buffer, npc->ambient_sound_volume);
    }

    /* Opcodes 106 and 118 both carry the varbit/varp pair and the config list;
     * 118 adds a trailing value that the decoder parks in the last config slot,
     * where 106 always leaves -1. Emit 106 when that slot is -1, 118 otherwise
     * (so a 118 whose trailing value is 0xFFFF comes back as 106: the two read
     * identically). */
    if( NPC_HAS(MULTI) )
    {
        assert(npc->configs);
        assert(npc->configs_count >= 2);
        int trailing = npc->configs[npc->configs_count - 1];
        int listed = npc->configs_count - 1; /* entries the loop wrote, i.e. length+1 */

        p1(&buffer, trailing == -1 ? 106 : 118);
        p2_12(&buffer, npc->varbit_id == -1 ? 0xFFFF : npc->varbit_id);
        p2_12(&buffer, npc->varp_index == -1 ? 0xFFFF : npc->varp_index);
        if( trailing != -1 )
            p2_12(&buffer, trailing);
        p1(&buffer, listed - 1); /* the wire length is one less than entries written */
        for( int i = 0; i < listed; i++ )
            p2_12(&buffer, npc->configs[i] == -1 ? 0xFFFF : npc->configs[i]);
    }

    /* 122/123 are flags in OldSchool and u16 payloads in RS2. */
    if( oldschool_ops && NPC_HAS(LOW_PRIORITY_OPS) )
        p1(&buffer, 123);
    if( oldschool_ops && NPC_HAS(PET) )
        p1(&buffer, 122);
    if( NPC_HAS(HEIGHT) )
    {
        p1(&buffer, 124);
        p2_12(&buffer, npc->height);
    }
    /* Absent, the decoder derives the footprint from `size` after the stream
     * ends; present, it is the stated value whatever that derivation says. */
    if( NPC_HAS(FOOTPRINT_SIZE) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT) )
    {
        p1(&buffer, 126);
        p2_12(&buffer, npc->footprint_size);
    }
    if( NPC_HAS(BAS_TYPE) )
    {
        p1(&buffer, 127);
        p2_12(&buffer, npc->bas_type_id);
    }
    if( NPC_HAS(UNKNOWN129) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS) )
        p1(&buffer, 129);
    if( NPC_HAS(IDLE_ANIM_RESTART) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS) )
        p1(&buffer, 130);
    if( NPC_HAS(HIDE_FOR_OVERLAP) )
        p1(&buffer, 145);
    if( NPC_HAS(OVERLAP_TINT) )
    {
        p1(&buffer, 146);
        p2_12(&buffer, npc->overlap_tint_hsl);
    }
    if( NPC_HAS(ZBUF_OFF) && (flags & RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS) )
        p1(&buffer, 147);
    /* One opcode per entry, so a present list is never empty on the wire. */
    if( (flags & RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS) &&
        (NPC_HAS(SUB_OPS) || NPC_HAS(COND_OPS) || NPC_HAS(COND_SUB_OPS)) )
    {
        RSCache_EntityOpsEncode(&npc->entity_ops, &buffer, 30, 251, 252, 253);
    }
    if( NPC_HAS(PARAMS) )
    {
        p1(&buffer, 249);
        pparams(&buffer, &npc->params);
    }

#undef NPC_HAS

    p1(&buffer, 0);
    return buffer.position;
}

void
RSCache_Dat2ConfigNpcInit(struct RSCache_Dat2ConfigNpc* npc)
{
    assert(npc);
    /* RuneLite NpcDefinition defaults. Nothing is stated yet: a decoder records
     * each field it reads in `present`, and a field left at its default here was
     * not in the stream. */
    RSCache_PresenceReset(&npc->present);
    npc->bas_type_id = -1;
    npc->footprint_size = -1;
    npc->recolor_all = -1;
    /*
     * No movement sounds unless opcode 134 says otherwise. Zero would not do:
     * 0 is a real sound-effect id, so leaving these zeroed would give every npc
     * in the game the same sound.
     */
    npc->sound_idle = -1;
    npc->sound_crawl = -1;
    npc->sound_walk = -1;
    npc->sound_run = -1;
    npc->sound_radius = 0;
    /* Opcode 140 scales these; full volume when it is absent. */
    npc->ambient_sound_volume = 255;
    npc->zbuf = true;
    npc->size = 1;
    npc->standing_animation = -1;
    npc->idle_rotate_left_animation = -1;
    npc->idle_rotate_right_animation = -1;
    npc->walking_animation = -1;
    npc->rotate180_animation = -1;
    npc->rotate_left_animation = -1;
    npc->rotate_right_animation = -1;
    npc->run_animation = -1;
    npc->run_rotate180_animation = -1;
    npc->run_rotate_left_animation = -1;
    npc->run_rotate_right_animation = -1;
    npc->crawl_animation = -1;
    npc->crawl_rotate180_animation = -1;
    npc->crawl_rotate_left_animation = -1;
    npc->crawl_rotate_right_animation = -1;
    npc->is_minimap_visible = true;
    npc->combat_level = -1;
    npc->width_scale = 128;
    npc->height_scale = 128;
    npc->rotation_speed = 32;
    npc->is_interactable = true;
    npc->rotation_flag = true;
    npc->varbit_id = -1;
    npc->varp_index = -1;
    npc->height = -1;
    npc->overlap_tint_hsl = 39188;
    for( int i = 0; i < 6; i++ )
        npc->stats[i] = 1;
    RSCache_EntityOpsInit(&npc->entity_ops);
}

void
RSCache_Dat2ConfigNpcFinish(struct RSCache_Dat2ConfigNpc* npc, unsigned flags)
{
    assert(npc);
    /* Only knowable once the stream is exhausted: opcode 126 may or may not have
     * supplied a footprint, and the fallback is derived from `size`, which an
     * earlier or later opcode 12 could have changed. */
    if( (flags & RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT) && npc->footprint_size == -1 )
        npc->footprint_size = (int)(0.4f * (float)(npc->size * 128));
}

struct RSCache_Dat2ConfigNpc*
RSCache_Dat2ConfigNpcNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    struct RSCache_Dat2ConfigNpc* npc = RSCACHE_CALLOC(1, sizeof(struct RSCache_Dat2ConfigNpc));
    assert(npc);
    RSCache_Dat2ConfigNpcInit(npc);

    int flags = RSCache_Dat2ConfigNpcFlags(cache);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)(data), (uint32_t)(data_size));

    decode_npc_type(npc, flags, &buffer);

    RSCache_Dat2ConfigNpcFinish(npc, (unsigned)flags);

    return npc;
}

void
RSCache_Dat2ConfigNpcFreeInplace(struct RSCache_Dat2ConfigNpc* npc)
{
    if( !npc )
        return;

    RSCACHE_FREE(npc->name);
    RSCACHE_FREE(npc->desc);
    RSCACHE_FREE(npc->models);
    RSCACHE_FREE(npc->recolor_to_find);
    RSCACHE_FREE(npc->recolor_to_replace);
    RSCACHE_FREE(npc->retexture_to_find);
    RSCACHE_FREE(npc->retexture_to_replace);
    RSCACHE_FREE(npc->chathead_models);
    RSCACHE_FREE(npc->head_icon_archive_ids);
    RSCACHE_FREE(npc->head_icon_sprite_index);
    RSCACHE_FREE(npc->actions[0]);
    RSCACHE_FREE(npc->actions[1]);
    RSCACHE_FREE(npc->actions[2]);
    RSCACHE_FREE(npc->actions[3]);
    RSCACHE_FREE(npc->actions[4]);
    for( int i = 0; i < 5; i++ )
        RSCACHE_FREE(npc->hidden_actions[i]);
    RSCACHE_FREE(npc->configs);
    RSCache_EntityOpsFreeInplace(&npc->entity_ops);
    for( int i = 0; i < npc->params.count; i++ )
        RSCACHE_FREE(npc->params.values[i]);
    RSCACHE_FREE(npc->params.keys);
    RSCACHE_FREE(npc->params.values);
    RSCACHE_FREE(npc->params.kinds);
}

void
RSCache_Dat2ConfigNpcFree(struct RSCache_Dat2ConfigNpc* npc)
{
    if( !npc )
        return;
    RSCache_Dat2ConfigNpcFreeInplace(npc);
    RSCACHE_FREE(npc);
}


/* ---- RS2 build 669+ (rev 727) ------------------------------------------- */

/*
 * A separate stream, not a widening of the 643 one. Sourced from rsmv's
 * `src/opcodes/npcs.jsonc` resolved at buildnr 727, and checked the only way a
 * layout can be: every config record ends with opcode 0 at exactly its file
 * length, so a wrong payload width anywhere makes a record miss its terminator.
 * 15,632 of the 15,661 npc records in `cache.rs727_preeoc` consume exactly under
 * this table (see the 29 that do not, below).
 *
 * Only the fields this struct already models are stored. The rest are consumed
 * at the right width and dropped, which is what keeps the record aligned — the
 * alternative, stopping at the first opcode with no home, is what the 643 body
 * does and is why most 727 records decoded to a name and nothing else.
 */

/** A count field: one byte below 128, otherwise two with the top bit masked. */
static int
g_count(struct RSCache_Buffer* buffer)
{
    return gsmart1or2(buffer);
}

static void
npc_b669_read_model_list(
    struct RSCache_Buffer* buffer,
    int** out_ids,
    int* out_count)
{
    int length = g_count(buffer);

    RSCACHE_FREE(*out_ids);
    *out_ids = length > 0 ? RSCACHE_MALLOC((size_t)length * sizeof(int)) : NULL;
    *out_count = *out_ids ? length : 0;

    for( int i = 0; i < length; i++ )
    {
        /* Read even when the allocation failed: the point of this loop is to
         * leave the cursor where the next opcode starts. */
        int id = gsmart2or4(buffer);
        if( *out_ids )
            (*out_ids)[i] = id;
    }
}

static void
npc_b669_read_pairs(
    struct RSCache_Buffer* buffer,
    int** out_from,
    int** out_to,
    int* out_count)
{
    int length = g_count(buffer);

    RSCACHE_FREE(*out_from);
    RSCACHE_FREE(*out_to);
    *out_from = length > 0 ? RSCACHE_MALLOC((size_t)length * sizeof(int)) : NULL;
    *out_to = length > 0 ? RSCACHE_MALLOC((size_t)length * sizeof(int)) : NULL;
    *out_count = (*out_from && *out_to) ? length : 0;

    for( int i = 0; i < length; i++ )
    {
        int from = g2_12(buffer);
        int to = g2_12(buffer);
        if( *out_count )
        {
            (*out_from)[i] = from;
            (*out_to)[i] = to;
        }
    }
}

/* An op just read into `actions[index]`: one spelled "hidden" (any case) is
 * dropped, as the reference's op reader does with equalsIgnoreCase (rev 241
 * Statics.method9673), and its spelling kept for the encoder. Most records
 * write it lowercase, so a case-sensitive test left "hidden" in the menu. */
static void
npc_hide_action(
    struct RSCache_Dat2ConfigNpc* npc,
    int index)
{
    RSCACHE_FREE(npc->hidden_actions[index]);
    npc->hidden_actions[index] = NULL;
    if( npc->actions[index] && strcasecmp(npc->actions[index], "hidden") == 0 )
    {
        npc->hidden_actions[index] = npc->actions[index];
        npc->actions[index] = NULL;
    }
}

/** Read a NUL-terminated string into `*slot`, replacing whatever was there. */
static void
npc_b669_read_string(
    struct RSCache_Buffer* buffer,
    char** slot)
{
    char* s = gjstr(buffer);
    /* null-sentinel: NULL slot: read the string and discard it */
    if( !slot )
    {
        RSCACHE_FREE(s);
        return;
    }
    RSCACHE_FREE(*slot);
    *slot = s;
}

/**
 * The morph blocks, opcodes 0x6A and 0x76.
 *
 * `[u32, u8-counted u16 list, u32]` and `[u32, u16, u8-counted u16 list, u32]`.
 * Structurally unlike the 643 opcodes 106/118 that share their numbers, which is
 * the clearest single reason this needed its own codec rather than a flag.
 *
 * The id list lands in `configs`; the surrounding words are consumed. They are
 * not varbit/varp ids in this shape, and parking them in `varbit_id` /
 * `varp_index` would be inventing a mapping this decoder cannot support.
 */
static void
npc_b669_read_morphs(
    struct RSCache_Buffer* buffer,
    struct RSCache_Dat2ConfigNpc* npc,
    bool has_extra_short)
{
    g4_1234(buffer);
    if( has_extra_short )
        g2_12(buffer);

    int length = g1(buffer);
    RSCACHE_FREE(npc->configs);
    npc->configs = length > 0 ? RSCACHE_MALLOC((size_t)length * sizeof(int)) : NULL;
    npc->configs_count = npc->configs ? length : 0;
    for( int i = 0; i < length; i++ )
    {
        int id = g2_12(buffer);
        if( npc->configs )
            npc->configs[i] = id == 0xFFFF ? -1 : id;
    }

    g4_1234(buffer);
}

static bool
npc_decode_op_rs2_b669(
    struct RSCache_Dat2ConfigNpc* npc,
    int opcode,
    struct RSCache_Buffer* buffer)
{
    switch( opcode )
    {
    case 0x01: /* models */
        npc_b669_read_model_list(buffer, &npc->models, &npc->models_count);
        NPC_SET(MODELS);
        return true;
    case 0x3C: /* chathead models */
        npc_b669_read_model_list(buffer, &npc->chathead_models, &npc->chathead_models_count);
        NPC_SET(CHATHEADS);
        return true;

    case 0x02: /* name */
        npc_b669_read_string(buffer, &npc->name);
        NPC_SET(NAME);
        return true;
    case 0x03: /* examine — retired in 2006, still in the opcode table */
        npc_b669_read_string(buffer, &npc->desc);
        NPC_SET(DESC);
        return true;

    case 0x1E:
    case 0x1F:
    case 0x20:
    case 0x21:
    case 0x22: /* ground/entity ops */
        npc_b669_read_string(buffer, &npc->actions[opcode - 0x1E]);
        npc_hide_action(npc, opcode - 0x1E);
        /* Stated even when it said "Hidden": the encoder writes a NULL slot
         * that is present back as "Hidden". */
        RSCache_PresenceSet(&npc->present, RSCACHE_NPC_FIELD_OP1 + (opcode - 0x1E));
        return true;

    case 0x96:
    case 0x97:
    case 0x98:
    case 0x99:
    case 0x9A: /* members-only ops: the reference reads and discards them */
        npc_b669_read_string(buffer, NULL);
        return true;

    case 0x28: /* colour replacements */
        npc_b669_read_pairs(
            buffer, &npc->recolor_to_find, &npc->recolor_to_replace, &npc->recolor_count);
        NPC_SET(RECOLOR);
        return true;
    case 0x29: /* material replacements */
        npc_b669_read_pairs(
            buffer, &npc->retexture_to_find, &npc->retexture_to_replace, &npc->retexture_count);
        NPC_SET(RETEXTURE);
        return true;
    case 0x2A: /* recolour palette */
    {
        int length = g_count(buffer);
        for( int i = 0; i < length; i++ )
            g1(buffer);
        return true;
    }

    case 0x0C: /* bound size */
        npc->size = g1(buffer);
        NPC_SET(SIZE);
        return true;
    case 0x5F: /* combat level */
        npc->combat_level = g2_12(buffer);
        NPC_SET(COMBAT_LEVEL);
        return true;
    case 0x61: /* scale XZ */
        npc->width_scale = g2_12(buffer);
        NPC_SET(WIDTH_SCALE);
        return true;
    case 0x62: /* scale Y */
        npc->height_scale = g2_12(buffer);
        NPC_SET(HEIGHT_SCALE);
        return true;
    case 0x64: /* ambience */
        npc->ambient = g1s(buffer);
        NPC_SET(AMBIENT);
        return true;
    case 0x65: /* model contrast; stored pre-scaled as everywhere else here */
        npc->contrast = g1s(buffer) * 5;
        NPC_SET(CONTRAST);
        return true;
    case 0x66: /* head icon — the pre-210 bare u16 shape */
    {
        RSCACHE_FREE(npc->head_icon_archive_ids);
        RSCACHE_FREE(npc->head_icon_sprite_index);
        npc->head_icon_archive_ids = RSCACHE_MALLOC(sizeof(int));
        npc->head_icon_sprite_index = RSCACHE_MALLOC(sizeof(short));
        if( npc->head_icon_archive_ids && npc->head_icon_sprite_index )
        {
            npc->head_icon_count = 1;
            npc->head_icon_archive_ids[0] = -1;
            npc->head_icon_sprite_index[0] = (short)g2_12(buffer);
        }
        else
        {
            npc->head_icon_count = 0;
            g2_12(buffer);
        }
        NPC_SET(HEAD_ICONS);
        return true;
    }
    case 0x67: /* rotation speed */
        npc->rotation_speed = g2_12(buffer);
        NPC_SET(ROTATION_SPEED);
        return true;
    case 0x7B: /* icon height */
        npc->height = g2_12(buffer);
        NPC_SET(HEIGHT);
        return true;
    case 0x7F: /* animation group == BasType */
        npc->bas_type_id = g2_12(buffer);
        NPC_SET(BAS_TYPE);
        return true;

    case 0x5D: /* draw map dot = false */
        npc->is_minimap_visible = false;
        NPC_SET(MINIMAP_HIDDEN);
        return true;
    case 0x63: /* render priority */
        npc->has_render_priority = true;
        npc->render_priority = 1;
        NPC_SET(RENDER_PRIORITY);
        return true;
    case 0x6B: /* not interactable */
        npc->is_interactable = false;
        NPC_SET(NOT_INTERACTABLE);
        return true;
    case 0x6D: /* slow walk */
        npc->rotation_flag = false;
        NPC_SET(NO_ROTATION_FLAG);
        return true;

    case 0x86: /* ambient sound: four effect ids and a radius */
        npc->sound_idle = g2_12(buffer);
        npc->sound_crawl = g2_12(buffer);
        npc->sound_walk = g2_12(buffer);
        npc->sound_run = g2_12(buffer);
        npc->sound_radius = g1(buffer);
        if( npc->sound_idle == 65535 )
            npc->sound_idle = -1;
        if( npc->sound_crawl == 65535 )
            npc->sound_crawl = -1;
        if( npc->sound_walk == 65535 )
            npc->sound_walk = -1;
        if( npc->sound_run == 65535 )
            npc->sound_run = -1;
        NPC_SET(MOVEMENT_SOUNDS);
        return true;

    case 0x6A: /* morphs, short form */
        npc_b669_read_morphs(buffer, npc, false);
        NPC_SET(MULTI);
        return true;
    case 0x76: /* morphs, long form */
        npc_b669_read_morphs(buffer, npc, true);
        NPC_SET(MULTI);
        return true;

    case 0xF9: /* params */
        gparams(buffer, &npc->params);
        NPC_SET(PARAMS);
        return true;

    /* --- consumed at the right width, nothing in this struct to hold them --- */

    case 0x6F: /* animate idle */
    case 0x8D:
    case 0x8F:
    case 0x9E:
    case 0x9F:
    case 0xA2:
    case 0xA9:
    case 0xB2:
    case 0xB6:
    case 0xB9:
        return true; /* payload-free flags */

    case 0x08:
    case 0x0B:
    case 0x77: /* movement capabilities */
    case 0x7D: /* respawn direction */
    case 0x80: /* movement type */
    case 0x8C:
    case 0xA3:
    case 0xA5:
    case 0xA8:
    case 0xB4:
    case 0xB7:
    case 0xB8:
    case 0xDB:
    case 0xFD:
        g1(buffer);
        return true;

    case 0x0D:
    case 0x0E:
    case 0x2C:
    case 0x2D:
    case 0x7A:
    case 0x89: /* attack cursor */
    case 0x8E: /* map function */
    case 0xAA:
    case 0xAB:
    case 0xAC:
    case 0xAD:
    case 0xAE:
    case 0xAF:
        g2_12(buffer);
        return true;

    case 0x72: /* shadow alpha intensity */
    case 0x73:
        g1(buffer);
        g1(buffer);
        return true;

    case 0x87: /* cursor op + cursor */
    case 0x88:
        g1(buffer);
        g2_12(buffer);
        return true;

    case 0x71: /* shadow src/dst colour */
    case 0xA4:
        g2_12(buffer);
        g2_12(buffer);
        return true;

    case 0x9B: /* four signed bytes */
        g1s(buffer);
        g1s(buffer);
        g1s(buffer);
        g1s(buffer);
        return true;

    case 0x11: /* four shorts */
        g2_12(buffer);
        g2_12(buffer);
        g2_12(buffer);
        g2_12(buffer);
        return true;

    case 0x78:
        g2_12(buffer);
        g2_12(buffer);
        g2_12(buffer);
        g1(buffer);
        return true;

    case 0xB5:
        g2_12(buffer);
        g1(buffer);
        return true;

    case 0x8A: /* army icon: a varshort, so one byte or two */
        gsmart1or2(buffer);
        return true;

    case 0xB3: /* six varshorts */
        for( int i = 0; i < 6; i++ )
            gsmart1or2(buffer);
        return true;

    case 0x79: /* per-model translations, four bytes each */
    {
        int length = g_count(buffer);
        for( int i = 0; i < length; i++ )
            g4_1234(buffer);
        return true;
    }

    case 0xA0: /* quest ids */
    {
        int length = g_count(buffer);
        for( int i = 0; i < length; i++ )
            g2_12(buffer);
        return true;
    }

    default:
        /*
         * Stop rather than misalign, for the same reason the 643 body does: an
         * unknown opcode has an unknown payload length.
         *
         * 29 records in `cache.rs727_preeoc` reach here, all npcs in one family
         * (ids 8729-9065, the "Dwarf squad" dummies), using opcodes 0xCC-0xDF
         * that no available reference documents. Their ids and names decode;
         * `_consumed` stays short, which is the signal a caller checks.
         */
        if( getenv("RSCACHE_NPC_DEBUG") )
            fprintf(
                stderr,
                "npc(rs2 b669): unimplemented opcode %d at offset %d\n",
                opcode,
                (int)buffer->position - 1);
        npc->_consumed = (int)buffer->position;
        return false;
    }
}

/**
 * @brief
 *
 * Runelite//Users/matthewevers/Documents/git_repos/runelite/cache/src/main/java/net/runelite/cache/definitions/loaders/NpcLoader.java
 *
 * @param npc
 * @param buffer
 */
/*
 * One opcode of an npc record.
 *
 * Lifted verbatim out of `decode_npc_type`'s loop: every case body is unchanged,
 * because `break` in a switch case already means "leave the switch", and falling
 * out of the switch here means the opcode was handled. Only two things differ —
 * a bail-out inside a case returns false instead of returning from the whole
 * decode, and the gated debug line lost its `(previous %d)` field, which was loop
 * state a per-opcode handler has no access to.
 *
 * `flags` is not optional. Opcode 102 *changes shape* at rev 210 and six further
 * gates ride on the same word (see RSCache_Dat2ConfigNpcFlags), so a caller that
 * passes 0 decodes a modern cache wrongly and silently.
 */
bool
RSCache_Dat2ConfigNpcDecodeOp(
    struct RSCache_Dat2ConfigNpc* npc,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    bool rev210_head_icons = (flags & RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS) != 0;
    bool rs2 = (flags & RSCACHE_CONFIG_NPC_DECODE_RS2) != 0;

    (void)rev210_head_icons;
    (void)rs2;

    /* A different stream, not a wider field: dispatch whole rather than
     * threading build-669 exceptions through every case below. */
    if( flags & RSCACHE_CONFIG_NPC_DECODE_RS2_BUILD669 )
        return npc_decode_op_rs2_b669(npc, opcode, buffer);

        switch( opcode )
        {
        case 1:
        {
            if( buffer->position >= buffer->size )
            {
                printf("decode_npc_type: Buffer overflow in case 1\n");
                return false;
            }
            int length = g1(buffer);
            npc->models = RSCACHE_MALLOC(length * sizeof(int));
            if( !npc->models )
            {
                printf("decode_npc_type: Failed to allocate models array of size %d\n", length);
                return false;
            }
            npc->models_count = length;

            for( int idx = 0; idx < length; ++idx )
            {
                if( buffer->position + 1 >= buffer->size )
                {
                    printf(
                        "decode_npc_type: Buffer overflow while reading models at index %d\n", idx);
                    RSCACHE_FREE(npc->models);
                    npc->models = NULL;
                    npc->models_count = 0;
                    return false;
                }
                npc->models[idx] = g2_12(buffer);
            }
            NPC_SET(MODELS);
            break;
        }
        case 2:
        {
            // Read string length first
            int str_len = 0;
            while( buffer->position + str_len < buffer->size &&
                   buffer->data[buffer->position + str_len] != '\0' )
            {
                str_len++;
            }
            if( buffer->position + str_len >= buffer->size )
            {
                printf("decode_npc_type: Buffer overflow while reading name string\n");
                return false;
            }
            /* A record may state the name twice; the later one wins. */
            RSCACHE_FREE(npc->name);
            npc->name = RSCACHE_MALLOC(str_len + 1);
            assert(npc->name);
            memset(npc->name, 0, str_len + 1);
            gdata(buffer, npc->name, str_len + 1, str_len + 1);
            NPC_SET(NAME);
            break;
        }
        /*
         * The examine string, same shape as the name above.
         *
         * Jagex retired this opcode from npc records in 2006 and the reference
         * client at this revision ignores it *without consuming a payload*, so
         * no pristine dat2 record can carry one — verified: all 16,292 npc
         * records in cache.osrs239 decode to their terminator with the opcode
         * unused. What does carry one is a record this tree's content pack
         * authored, which is the whole point: the loc archive already stores
         * examine text under the same opcode (dat2_config_loc.c case 3) and the
         * npc archive had no slot for it at all, so an npc's examine could not
         * be stated anywhere the client could read it.
         */
        case 3:
        {
            int str_len = 0;
            while( buffer->position + str_len < buffer->size &&
                   buffer->data[buffer->position + str_len] != '\0' )
            {
                str_len++;
            }
            if( buffer->position + str_len >= buffer->size )
            {
                printf("decode_npc_type: Buffer overflow while reading desc string\n");
                return false;
            }
            RSCACHE_FREE(npc->desc);
            npc->desc = RSCACHE_MALLOC(str_len + 1);
            assert(npc->desc);
            memset(npc->desc, 0, str_len + 1);
            gdata(buffer, npc->desc, str_len + 1, str_len + 1);
            NPC_SET(DESC);
            break;
        }
        case 12:
        {
            npc->size = g1(buffer);
            NPC_SET(SIZE);
            break;
        }
        case 13:
        {
            npc->standing_animation = g2_12(buffer);
            NPC_SET(READY_ANIM);
            break;
        }
        case 14:
        {
            npc->walking_animation = g2_12(buffer);
            NPC_SET(WALK_ANIM);
            break;
        }
        case 15:
        {
            npc->idle_rotate_left_animation = g2_12(buffer);
            NPC_SET(IDLE_LEFT_ANIM);
            break;
        }
        case 16:
        {
            npc->idle_rotate_right_animation = g2_12(buffer);
            NPC_SET(IDLE_RIGHT_ANIM);
            break;
        }
        case 17:
        {
            npc->walking_animation = g2_12(buffer);
            npc->rotate180_animation = g2_12(buffer);
            npc->rotate_left_animation = g2_12(buffer);
            npc->rotate_right_animation = g2_12(buffer);
            NPC_SET(WALK_ANIM);
            NPC_SET(WALK_TURN_ANIMS);
            break;
        }
        case 18:
        {
            npc->category = g2_12(buffer);
            NPC_SET(CATEGORY);
            break;
        }
        case 30:
        case 31:
        case 32:
        case 33:
        case 34:
        {
            int idx = opcode - 30;
            // Read string length first
            int str_len = 0;
            while( buffer->position + str_len < buffer->size &&
                   buffer->data[buffer->position + str_len] != '\0' )
            {
                str_len++;
            }
            if( buffer->position + str_len >= buffer->size )
            {
                return false;
            }
            /* A record may state an op twice; the first one used to leak. */
            RSCACHE_FREE(npc->actions[idx]);
            npc->actions[idx] = RSCACHE_MALLOC(str_len + 1);
            assert(npc->actions[idx]);
            gdata(buffer, npc->actions[idx], str_len + 1, str_len + 1);

            npc_hide_action(npc, idx);
            /* Stated even when it said "Hidden": the encoder writes a NULL slot
             * that is present back as "Hidden". */
            RSCache_PresenceSet(&npc->present, RSCACHE_NPC_FIELD_OP1 + idx);
            break;
        }
        case 40:
        {
            int length = g1(buffer);
            npc->recolor_to_find = RSCACHE_MALLOC(length * sizeof(int));
            npc->recolor_to_replace = RSCACHE_MALLOC(length * sizeof(int));
            npc->recolor_count = length;

            for( int idx = 0; idx < length; ++idx )
            {
                npc->recolor_to_find[idx] = g2_12(buffer);
                npc->recolor_to_replace[idx] = g2_12(buffer);
            }
            NPC_SET(RECOLOR);
            break;
        }
        case 41:
        {
            int length = g1(buffer);
            npc->retexture_to_find = RSCACHE_MALLOC(length * sizeof(int));
            npc->retexture_to_replace = RSCACHE_MALLOC(length * sizeof(int));
            npc->retexture_count = length;

            for( int idx = 0; idx < length; ++idx )
            {
                npc->retexture_to_find[idx] = g2_12(buffer);
                npc->retexture_to_replace[idx] = g2_12(buffer);
            }
            NPC_SET(RETEXTURE);
            break;
        }
        case 42:
        {
            /* The type's recolour-all (rev-241 class431, rev-242 class454:
             * `var27 = (short) g2`). Before rev 241 the opcode has no payload
             * a decoder could know, so it stops here as any unknown one. */
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV241_RECOLOR_ALL) )
                goto unknown_opcode;
            npc->recolor_all = g2_12(buffer);
            NPC_SET(RECOLOR_ALL);
            break;
        }
        case 60:
        {
            int length = g1(buffer);
            npc->chathead_models = RSCACHE_MALLOC(length * sizeof(int));
            npc->chathead_models_count = length;

            for( int idx = 0; idx < length; ++idx )
            {
                npc->chathead_models[idx] = g2_12(buffer);
            }
            NPC_SET(CHATHEADS);
            break;
        }
        case 61:
        {
            /* Rev 237+: int model ids (replaces / supplements opcode 1's u16). */
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS) )
                goto unknown_opcode;
            {
                int length = g1(buffer);
                RSCACHE_FREE(npc->models);
                npc->models = RSCACHE_MALLOC((size_t)length * sizeof(int));
                assert(npc->models);
                npc->models_count = length;
                for( int idx = 0; idx < length; ++idx )
                    npc->models[idx] = g4_1234(buffer);
            }
            NPC_SET(MODELS);
            break;
        }
        case 62:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV237_INT_MODEL_IDS) )
                goto unknown_opcode;
            {
                int length = g1(buffer);
                RSCACHE_FREE(npc->chathead_models);
                npc->chathead_models = RSCACHE_MALLOC((size_t)length * sizeof(int));
                assert(npc->chathead_models);
                npc->chathead_models_count = length;
                for( int idx = 0; idx < length; ++idx )
                    npc->chathead_models[idx] = g4_1234(buffer);
            }
            NPC_SET(CHATHEADS);
            break;
        }
        case 74:
        {
            npc->stats[0] = g2_12(buffer);
            NPC_SET(STAT1);
            break;
        }
        case 75:
        {
            npc->stats[1] = g2_12(buffer);
            NPC_SET(STAT2);
            break;
        }
        case 76:
        {
            npc->stats[2] = g2_12(buffer);
            NPC_SET(STAT3);
            break;
        }
        case 77:
        {
            npc->stats[3] = g2_12(buffer);
            NPC_SET(STAT4);
            break;
        }
        case 78:
        {
            npc->stats[4] = g2_12(buffer);
            NPC_SET(STAT5);
            break;
        }
        case 79:
        {
            npc->stats[5] = g2_12(buffer);
            NPC_SET(STAT6);
            break;
        }
        case 93:
        {
            npc->is_minimap_visible = false;
            NPC_SET(MINIMAP_HIDDEN);
            break;
        }
        case 95:
        {
            npc->combat_level = g2_12(buffer);
            NPC_SET(COMBAT_LEVEL);
            break;
        }
        case 97:
        {
            npc->width_scale = g2_12(buffer);
            NPC_SET(WIDTH_SCALE);
            break;
        }
        case 98:
        {
            npc->height_scale = g2_12(buffer);
            NPC_SET(HEIGHT_SCALE);
            break;
        }
        case 99:
        {
            npc->has_render_priority = true;
            npc->render_priority = 1;
            NPC_SET(RENDER_PRIORITY);
            break;
        }
        case 100:
        {
            /* Signed. Reference NpcType opcode 100 is `g1b` (Client-TS
             * config/NpcType.ts) — a darkening ambient is a *negative* byte and
             * reading it unsigned turned -25 into 231, which saturates
             * calculateNormals' `ambient + 64` and renders the model white. */
            npc->ambient = g1s(buffer);
            NPC_SET(AMBIENT);
            break;
        }
        case 101:
        {
            /* Signed, and pre-scaled by 5 the way the reference stores it
             * (`g1s * 5`), matching obj opcode 114. loc opcode 39 uses 25. */
            npc->contrast = g1s(buffer) * 5;
            NPC_SET(CONTRAST);
            break;
        }
        case 102:
        {
            /* rev210_head_icons comes from the enclosing scope — see
             * RSCACHE_CONFIG_NPC_DECODE_REV210_HEAD_ICONS. It used to be
             * shadowed here by a hardcoded `true`. */
            int default_head_icon_archive = -1;

            if( !rev210_head_icons )
            {
                npc->head_icon_archive_ids = RSCACHE_MALLOC(sizeof(int));
                npc->head_icon_sprite_index = RSCACHE_MALLOC(sizeof(short));
                npc->head_icon_count = 1;
                npc->head_icon_archive_ids[0] = default_head_icon_archive;
                npc->head_icon_sprite_index[0] = (short)(g2_12(buffer));
            }
            else
            {
                int bitfield = g1(buffer);
                int len = 0;
                for( int var5 = bitfield; var5 != 0; var5 >>= 1 )
                {
                    ++len;
                }

                npc->head_icon_archive_ids = RSCACHE_MALLOC(len * sizeof(int));
                npc->head_icon_sprite_index = RSCACHE_MALLOC(len * sizeof(short));
                npc->head_icon_count = len;

                for( int i = 0; i < len; i++ )
                {
                    if( (bitfield & (1 << i)) == 0 )
                    {
                        npc->head_icon_archive_ids[i] = -1;
                        npc->head_icon_sprite_index[i] = -1;
                    }
                    else
                    {
                        npc->head_icon_archive_ids[i] = gsmart2or4null(buffer);
                        npc->head_icon_sprite_index[i] = gsmart1or2(buffer) - 1;
                    }
                }
            }
            NPC_SET(HEAD_ICONS);
            break;
        }
        case 103:
        {
            npc->rotation_speed = g2_12(buffer);
            NPC_SET(ROTATION_SPEED);
            break;
        }
        case 106:
        {
            npc->varbit_id = g2_12(buffer);
            if( npc->varbit_id == 0xFFFF )
            {
                npc->varbit_id = -1;
            }

            npc->varp_index = g2_12(buffer);
            if( npc->varp_index == 0xFFFF )
            {
                npc->varp_index = -1;
            }

            int length = g1(buffer);
            npc->configs = RSCACHE_MALLOC((length + 2) * sizeof(int));
            npc->configs_count = length + 2;

            for( int idx = 0; idx <= length; ++idx )
            {
                npc->configs[idx] = g2_12(buffer);
                if( npc->configs[idx] == 0xFFFF )
                {
                    npc->configs[idx] = -1;
                }
            }

            npc->configs[length + 1] = -1;
            NPC_SET(MULTI);
            break;
        }
        case 107:
        {
            npc->is_interactable = false;
            NPC_SET(NOT_INTERACTABLE);
            break;
        }
        case 109:
        {
            npc->rotation_flag = false;
            NPC_SET(NO_ROTATION_FLAG);
            break;
        }
        case 111:
        {
            /* Pre-233: isFollower + lowPriorityFollowerOps. From 233: renderPriority=2. */
            if( flags & RSCACHE_CONFIG_NPC_DECODE_REV233_OP111 )
            {
                npc->render_priority = 2;
                npc->has_render_priority = true;
                NPC_SET(RENDER_PRIORITY_HIGH);
            }
            else
            {
                npc->is_pet = true;
                npc->low_priority_follower_ops = true;
                NPC_SET(FOLLOWER);
            }
            break;
        }
        case 114:
        {
            /* RS2 spends the same two bytes on a pair of shadow-colour modifiers. Nothing
             * reads them, but the width matches so the stream stays aligned either way. */
            if( rs2 )
            {
                g1(buffer);
                g1(buffer);
            }
            else
            {
                npc->run_animation = g2_12(buffer);
                NPC_SET(RUN_ANIM);
            }
            break;
        }
        case 115:
        {
            /* Two bytes in RS2 against four sequence ids in OldSchool — the six-byte
             * difference that loses most of a 643 npc record. */
            if( rs2 )
            {
                g1(buffer);
                g1(buffer);
            }
            else
            {
                npc->run_animation = g2_12(buffer);
                npc->run_rotate180_animation = g2_12(buffer);
                npc->run_rotate_left_animation = g2_12(buffer);
                npc->run_rotate_right_animation = g2_12(buffer);
                NPC_SET(RUN_ANIM);
                NPC_SET(RUN_TURN_ANIMS);
            }
            break;
        }
        case 116:
        {
            npc->crawl_animation = g2_12(buffer);
            NPC_SET(CRAWL_ANIM);
            break;
        }
        case 117:
        {
            npc->crawl_animation = g2_12(buffer);
            npc->crawl_rotate180_animation = g2_12(buffer);
            npc->crawl_rotate_left_animation = g2_12(buffer);
            npc->crawl_rotate_right_animation = g2_12(buffer);
            NPC_SET(CRAWL_ANIM);
            NPC_SET(CRAWL_TURN_ANIMS);
            break;
        }
        case 118:
        {
            npc->varbit_id = g2_12(buffer);
            if( npc->varbit_id == 0xFFFF )
            {
                npc->varbit_id = -1;
            }

            npc->varp_index = g2_12(buffer);
            if( npc->varp_index == 0xFFFF )
            {
                npc->varp_index = -1;
            }

            int var = g2_12(buffer);
            if( var == 0xFFFF )
            {
                var = -1;
            }

            int length = g1(buffer);
            npc->configs = RSCACHE_MALLOC((length + 2) * sizeof(int));
            npc->configs_count = length + 2;

            for( int idx = 0; idx <= length; ++idx )
            {
                npc->configs[idx] = g2_12(buffer);
                if( npc->configs[idx] == 0xFFFF )
                {
                    npc->configs[idx] = -1;
                }
            }

            npc->configs[length + 1] = var;
            NPC_SET(MULTI);
            break;
        }
        case 122:
        {
            /* A flag in OldSchool, a hit-bar sprite id in RS2. */
            if( rs2 )
                g2_12(buffer);
            else
            {
                npc->is_pet = true;
                NPC_SET(PET);
            }
            break;
        }
        case 123:
        {
            /* A flag in OldSchool, an icon height in RS2. */
            if( rs2 )
                g2_12(buffer);
            else
            {
                npc->low_priority_follower_ops = true;
                NPC_SET(LOW_PRIORITY_OPS);
            }
            break;
        }
        case 124:
        {
            npc->height = g2_12(buffer);
            NPC_SET(HEIGHT);
            break;
        }
        case 126:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV231_FOOTPRINT) )
                goto unknown_opcode;
            npc->footprint_size = g2_12(buffer);
            NPC_SET(FOOTPRINT_SIZE);
            break;
        }
        case 129:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV234_FLAGS) )
                goto unknown_opcode;
            npc->unknown1 = true;
            NPC_SET(UNKNOWN129);
            break;
        }
        case 130:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS) )
                goto unknown_opcode;
            npc->idle_anim_restart = true;
            NPC_SET(IDLE_ANIM_RESTART);
            break;
        }

        /*
         * Opcodes this decoder consumes but does not store.
         *
         * Every 643 npc record uses at least one of them — before they were added, 13,636 of
         * 13,636 stopped short — so they are not optional padding, they are the reason the
         * type would not decode at all. Widths are NpcType.decodeOpcode's; the fields
         * themselves (shadow colours, cursors, sound ids, login-screen props) have no
         * consumer in this client, and inventing struct members for them would make the
         * encoder lossy in a way the round-trip suite would then have to be taught to
         * ignore. Consuming them keeps the stream aligned, which is what the rest of the
         * record depends on.
         *
         * Opcode 127 (`basTypeId`) is stored: a 643 npc's idle/walk come from the
         * BasType (config group 32) rather than opcodes 13/14. See dat2_config_bas.h.
         */
        case 127:
            npc->bas_type_id = g2_12(buffer);
            NPC_SET(BAS_TYPE);
            break;

        case 44:
        case 45:
        case 137:  /* attack cursor */
        case 138:  /* icon (u16 below the large-model-id era) */
        case 139:  /* icon */
        case 142:  /* map function id */
        case 144:
        case 164:  /* two shorts */
        case 170:  /* 170..175 are all a single short */
        case 171:
        case 172:
        case 173:
        case 174:
        case 175:
            g2_12(buffer);
            if( opcode == 164 )
                g2_12(buffer);
            break;

        case 146:
        {
            if( flags & RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP )
            {
                npc->overlap_tint_hsl = g2_12(buffer);
                NPC_SET(OVERLAP_TINT);
            }
            else
                g2_12(buffer);
            break;
        }

        case 113: /* two shadow colours */
            g2_12(buffer);
            g2_12(buffer);
            break;

        case 140:
            npc->ambient_sound_volume = g1(buffer);
            NPC_SET(SOUND_VOLUME);
            break;

        case 119: /* loginScreenProps */
        case 125: /* spawnDirection */
        case 128:
        case 163:
        case 165:
        case 168:
            g1(buffer);
            break;

        /* Payload-free flags. */
        case 112:
        case 141:
        case 143:
        case 158:
        case 159:
        case 161:
        case 162:
            break;

        case 145:
        {
            if( flags & RSCACHE_CONFIG_NPC_DECODE_REV235_OVERLAP )
            {
                npc->can_hide_for_overlap = true;
                NPC_SET(HIDE_FOR_OVERLAP);
            }
            break;
        }
        case 147:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV236_FLAGS) )
                goto unknown_opcode;
            npc->zbuf = false;
            NPC_SET(ZBUF_OFF);
            break;
        }

        case 121:
        {
            /* Per-model translation: a count, then for each, the model index it applies to
             * and a signed xyz offset. */
            int count = g1(buffer);
            for( int idx = 0; idx < count; idx++ )
            {
                g1(buffer);
                g1s(buffer);
                g1s(buffer);
                g1s(buffer);
            }
            break;
        }

        case 134:
        {
            /*
             * Movement sounds: idle, crawl, walk, run, then an audible radius.
             *
             * The order is the movement speed order the rest of the npc record
             * uses (the walk/run animation opcodes are laid out the same way),
             * and 65535 is this format's "absent" for a u2 id.
             */
            npc->sound_idle = g2_12(buffer);
            npc->sound_crawl = g2_12(buffer);
            npc->sound_walk = g2_12(buffer);
            npc->sound_run = g2_12(buffer);
            npc->sound_radius = g1(buffer);
            if( npc->sound_idle == 65535 )
                npc->sound_idle = -1;
            if( npc->sound_crawl == 65535 )
                npc->sound_crawl = -1;
            if( npc->sound_walk == 65535 )
                npc->sound_walk = -1;
            if( npc->sound_run == 65535 )
                npc->sound_run = -1;
            NPC_SET(MOVEMENT_SOUNDS);
            break;
        }

        case 135: /* cursor op + cursor */
        case 136:
            g1(buffer);
            g2_12(buffer);
            break;

        case 150:
        case 151:
        case 152:
        case 153:
        case 154:
        {
            /* Members-only actions. The reference reads the string and then discards it
             * unless the account is a member, which this decoder has no notion of, so the
             * action is dropped and only the bytes are consumed — a NUL-terminated string,
             * scanned the same way the 30..34 actions above are. */
            while( buffer->position < buffer->size && buffer->data[buffer->position] != '\0' )
                buffer->position++;
            if( buffer->position >= buffer->size )
            {
                npc->_consumed = (int)buffer->position;
                return false;
            }
            buffer->position++; /* the terminator */
            break;
        }

        case 155: /* four signed bytes */
            g1s(buffer);
            g1s(buffer);
            g1s(buffer);
            g1s(buffer);
            break;

        case 160:
        {
            int count = g1(buffer);
            for( int idx = 0; idx < count; idx++ )
                g2_12(buffer);
            break;
        }

        case 249:
        {
            gparams(buffer, &npc->params);
            NPC_SET(PARAMS);
            break;
        }
        case 251:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS) )
                goto unknown_opcode;
            RSCache_EntityOpsDecodeSubOp(&npc->entity_ops, buffer);
            NPC_SET(SUB_OPS);
            break;
        }
        case 252:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS) )
                goto unknown_opcode;
            RSCache_EntityOpsDecodeCondOp(&npc->entity_ops, buffer);
            NPC_SET(COND_OPS);
            break;
        }
        case 253:
        {
            if( !(flags & RSCACHE_CONFIG_NPC_DECODE_REV237_ENTITY_OPS) )
                goto unknown_opcode;
            RSCache_EntityOpsDecodeCondSubOp(&npc->entity_ops, buffer);
            NPC_SET(COND_SUB_OPS);
            break;
        }
        default:
        unknown_opcode:
        {
            /*
             * Stop, do not continue. An unknown opcode has an unknown payload length, so
             * every read after it comes from the middle of that payload — the decoder keeps
             * going, "recognises" opcodes that are really payload bytes, and writes garbage
             * into real fields before finally running off the end. Falling through here is
             * what made 643's npc failures indistinguishable from each other: 12,762 of
             * 13,636 records reported the same buffer-overrun, with the actual unknown
             * opcode thousands of bytes and several bogus fields earlier.
             *
             * Leaving `_consumed` short is the signal the caller needs; the loc decoder has
             * taken this position since it was written.
             */
            /* Named only on request. The always-on signal is the short `_consumed`, which
             * every caller already checks; `cache.osrs239` alone hits this 13,784 times per
             * corpus scan (its own recorded gap), and printing that unconditionally buries
             * the rest of a test run. */
            if( getenv("RSCACHE_NPC_DEBUG") )
                fprintf(
                    stderr,
                    "npc: unimplemented opcode %d at offset %d\n",
                    opcode,
                    (int)buffer->position - 1);
            npc->_consumed = (int)buffer->position;
            return false;
        }
        }

    /* Fell out of the switch: a case handled this opcode. */
    return true;
}

static void
decode_npc_type(
    struct RSCache_Dat2ConfigNpc* npc,
    int flags,
    struct RSCache_Buffer* buffer)
{
    assert(npc);
    assert(buffer);
    assert(buffer->data);

    while( 1 )
    {
        if( buffer->position >= buffer->size )
        {
            printf(
                "decode_npc_type: Buffer position %d exceeded data size %d\n",
                buffer->position,
                buffer->size);
            return;
        }

        int opcode = g1(buffer);
        if( opcode == 0 )
        {
            npc->_consumed = (int)buffer->position;
            return;
        }

        if( !RSCache_Dat2ConfigNpcDecodeOp(npc, opcode, buffer, (unsigned)flags) )
            return;
    }
}

void
RSCache_Dat2ConfigNpcPrint(const struct RSCache_Dat2ConfigNpc* npc)
{
    printf("NPC Type Information:\n");
    printf("====================\n");

    // Print name
    printf("Name: %s\n", npc->name ? npc->name : "NULL");

    // Print models
    printf("Models (%d): ", npc->models_count);
    if( npc->models )
    {
        for( int i = 0; i < npc->models_count; i++ )
        {
            printf("%d ", npc->models[i]);
        }
    }
    printf("\n");

    // Print chathead_models
    printf("Chathead Models (%d): ", npc->chathead_models_count);
    if( npc->chathead_models )
    {
        for( int i = 0; i < npc->chathead_models_count; i++ )
        {
            printf("%d ", npc->chathead_models[i]);
        }
    }
    printf("\n");

    // Print animations
    printf("Animations:\n");
    printf("  Standing: %d\n", npc->standing_animation);
    printf("  Walking: %d\n", npc->walking_animation);
    printf("  Idle Rotate Left: %d\n", npc->idle_rotate_left_animation);
    printf("  Idle Rotate Right: %d\n", npc->idle_rotate_right_animation);
    printf("  Rotate 180: %d\n", npc->rotate180_animation);
    printf("  Rotate Left: %d\n", npc->rotate_left_animation);
    printf("  Rotate Right: %d\n", npc->rotate_right_animation);
    printf("  Run: %d\n", npc->run_animation);
    printf("  Run Rotate 180: %d\n", npc->run_rotate180_animation);
    printf("  Run Rotate Left: %d\n", npc->run_rotate_left_animation);
    printf("  Run Rotate Right: %d\n", npc->run_rotate_right_animation);
    printf("  Crawl: %d\n", npc->crawl_animation);
    printf("  Crawl Rotate 180: %d\n", npc->crawl_rotate180_animation);
    printf("  Crawl Rotate Left: %d\n", npc->crawl_rotate_left_animation);
    printf("  Crawl Rotate Right: %d\n", npc->crawl_rotate_right_animation);

    // Print actions
    printf("Actions:\n");
    for( int i = 0; i < 5; i++ )
    {
        printf("  Action %d: %s\n", i + 30, npc->actions[i] ? npc->actions[i] : "NULL");
    }

    // Print recoloring info
    printf("Recoloring (%d pairs):\n", npc->recolor_count);
    if( npc->recolor_to_find && npc->recolor_to_replace )
    {
        for( int i = 0; i < npc->recolor_count; i++ )
        {
            printf("  %d -> %d\n", npc->recolor_to_find[i], npc->recolor_to_replace[i]);
        }
    }

    // Print retexturing info
    printf("Retexturing (%d pairs):\n", npc->retexture_count);
    if( npc->retexture_to_find && npc->retexture_to_replace )
    {
        for( int i = 0; i < npc->retexture_count; i++ )
        {
            printf("  %d -> %d\n", npc->retexture_to_find[i], npc->retexture_to_replace[i]);
        }
    }

    // Print other properties
    printf("Properties:\n");
    printf("  Size: %d\n", npc->size);
    printf("  Combat Level: %d\n", npc->combat_level);
    printf("  Width Scale: %d\n", npc->width_scale);
    printf("  Height Scale: %d\n", npc->height_scale);
    printf("  Ambient: %d\n", npc->ambient);
    printf("  Contrast: %d\n", npc->contrast);

    // Print flags
    printf("Flags:\n");
    printf("  Is Minimap Visible: %s\n", npc->is_minimap_visible ? "true" : "false");
    printf("  Has Render Priority: %s\n", npc->has_render_priority ? "true" : "false");
    printf("  Is Interactable: %s\n", npc->is_interactable ? "true" : "false");
    printf("  Rotation Flag: %s\n", npc->rotation_flag ? "true" : "false");
    printf("  Is Pet: %s\n", npc->is_pet ? "true" : "false");
    printf("  Low Priority Follower Ops: %s\n", npc->low_priority_follower_ops ? "true" : "false");

    // Print special integers
    printf("Special Integers:\n");
    printf("  Rotation Speed: %d\n", npc->rotation_speed);
    printf("  Height: %d\n", npc->height);
    printf("  Category: %d\n", npc->category);
    printf("  Stats:\n");
    printf("    Stat 0: %d\n", npc->stats[0]);
    printf("    Stat 1: %d\n", npc->stats[1]);
    printf("    Stat 2: %d\n", npc->stats[2]);
    printf("    Stat 3: %d\n", npc->stats[3]);
    printf("    Stat 4: %d\n", npc->stats[4]);
    printf("    Stat 5: %d\n", npc->stats[5]);

    // Print configs
    printf("Configs (%d elements): ", npc->configs_count);
    if( npc->configs )
    {
        for( int i = 0; i < npc->configs_count; i++ )
        {
            printf("%d ", npc->configs[i]);
        }
    }
    printf("\n");

    // Print params
    printf("Params (%d entries):\n", npc->params.count);
    for( int i = 0; i < npc->params.count; i++ )
    {
        printf("  Key: %d, Value: ", npc->params.keys[i]);
        if( npc->params.kinds[i] == RSCACHE_PARAM_STRING )
        {
            printf("\"%s\" (string)\n", (char*)npc->params.values[i]);
        }
        else if( npc->params.kinds[i] == RSCACHE_PARAM_LONG )
        {
            printf("%lld (long)\n", (long long)*(int64_t*)npc->params.values[i]);
        }
        else
        {
            printf("%d (integer)\n", *(int*)npc->params.values[i]);
        }
    }
    printf("\n");
}
uint32_t
RSCache_Dat2ConfigNpcEncodeBound(const struct RSCache_Dat2ConfigNpc* npc)
{
    /*
     * A ceiling, not an exact size, and deliberately so: this type has 98 opcodes
     * and several are era-gated, so an exact figure would have to reproduce the
     * encoder's whole branch structure and would go stale the next time an opcode
     * is added. Instead the scalar opcodes get one flat allowance large enough for
     * all of them, and every *variable-length* part is measured from the record.
     *
     * The flat part: 98 opcodes at worst 1 byte of code plus 8 of payload is under
     * 900, so 2048 is roughly a 2x margin and still trivial next to a record.
     *
     * Adequacy is not taken on trust — `test_opcode_codec` writes a canary past
     * the bound and checks it on every npc in the cache, so a record that outgrew
     * this would fail the suite rather than corrupt the heap.
     */
    uint32_t need = 2048u;
    int i;

    assert(npc);

    /* Model id arrays: worst case g4 per entry, plus a count byte and opcode. */
    need += (uint32_t)npc->models_count * 4u + 2u;
    need += (uint32_t)npc->chathead_models_count * 4u + 2u;
    /* Recolour and retexture pairs: two u16 each. */
    need += (uint32_t)npc->recolor_count * 4u + 2u;
    need += (uint32_t)npc->retexture_count * 4u + 2u;
    /* Head icons: a u16 pair per entry in the widest shape. */
    need += (uint32_t)npc->head_icon_count * 6u + 2u;
    /* The varp/varbit config list: a u16 per entry, plus its header. */
    need += (uint32_t)npc->configs_count * 2u + 8u;

    if( npc->name )
        need += (uint32_t)strlen(npc->name) + 2u;
    if( npc->desc )
        need += (uint32_t)strlen(npc->desc) + 2u;
    for( i = 0; i < 5; i++ )
    {
        if( npc->actions[i] )
            need += (uint32_t)strlen(npc->actions[i]) + 2u;
        if( npc->hidden_actions[i] )
            need += (uint32_t)strlen(npc->hidden_actions[i]) + 2u;
    }

    need += RSCache_EntityOpsBound(&npc->entity_ops);
    need += 1u + RSCache_BufferParamsBound(&npc->params);
    return need;
}
