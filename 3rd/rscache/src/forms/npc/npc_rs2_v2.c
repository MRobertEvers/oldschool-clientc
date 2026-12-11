/*
 * npc_rs2_v2: RS2 npc records from build 669 (RSCACHE_CONFIG_NPC_DECODE_RS2_BUILD669;
 * rs727, which pins it).
 *
 * A separate stream, not a widening of the 643 one. Sourced from rsmv's
 * `src/opcodes/npcs.jsonc` resolved at buildnr 727, and checked the only way a
 * layout can be: every config record ends with opcode 0 at exactly its file
 * length. 15,632 of the 15,661 npc records in `cache.rs727_preeoc` consume
 * exactly under this table; the other 29 (ids 8729-9065, the "Dwarf squad"
 * dummies) use opcodes 0xCC-0xDF that no available reference documents, and
 * stop there with `_consumed` short.
 *
 * Model ids (0x01, 0x3C) are varuints with a ushortsmart count; 0x6A / 0x76
 * are `[u32, u8-counted u16 list, u32]` and `[u32, u16, u8-counted u16 list,
 * u32]`, structurally unlike the 643 opcodes 106/118 that share their numbers.
 * Only the fields the record models are stored; the rest are consumed at the
 * right width and dropped. Decode rows are spelled in hex, as rsmv numbers them.
 *
 * ENCODE: the old encoder had no build-669 shape. Handed this profile it wrote
 * the OldSchool-before-210 stream (its flags word carried no other bit): u16
 * model lists as opcode 1 / 60, the 643 opcodes 106/118, OldSchool 114/115/
 * 122/123, height as 124, and so on -- bytes this layout does not read back
 * (0x7B, the old 123 "low priority ops" flag, is this layout's height). That is
 * reproduced exactly by the PUT rows below, which are npc_osrs_v1's put list,
 * and reported rather than fixed: a build-669 encoder is new work, not a
 * migration. Every decode row is decode-only.
 */

#include "npc_forms.h"

#include "../../datatypes/dat2_config_npc.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/* A count field: one byte below 128, otherwise two with the top bit masked. */
static int
npc_b669_count(struct RSCache_Buffer* buffer)
{
    return gsmart1or2(buffer);
}

static void
npc_b669_read_model_list(
    struct RSCache_Buffer* buffer,
    int** out_ids,
    int* out_count)
{
    int length = npc_b669_count(buffer);

    RSCACHE_FREE(*out_ids);
    *out_ids = NULL;
    if( length > 0 )
    {
        *out_ids = RSCACHE_MALLOC((size_t)length * sizeof(int));
        assert(*out_ids);
    }
    *out_count = length > 0 ? length : 0;

    for( int i = 0; i < length; i++ )
        (*out_ids)[i] = gsmart2or4(buffer);
}

static void
npc_b669_read_pairs(
    struct RSCache_Buffer* buffer,
    int** out_from,
    int** out_to,
    int* out_count)
{
    int length = npc_b669_count(buffer);

    RSCACHE_FREE(*out_from);
    RSCACHE_FREE(*out_to);
    *out_from = NULL;
    *out_to = NULL;
    if( length > 0 )
    {
        *out_from = RSCACHE_MALLOC((size_t)length * sizeof(int));
        assert(*out_from);
        *out_to = RSCACHE_MALLOC((size_t)length * sizeof(int));
        assert(*out_to);
    }
    *out_count = length > 0 ? length : 0;

    for( int i = 0; i < length; i++ )
    {
        (*out_from)[i] = g2_12(buffer);
        (*out_to)[i] = g2_12(buffer);
    }
}

/* A NUL-terminated string (latching read) into `*slot`, replacing it. */
static void
npc_b669_read_string(
    struct RSCache_Buffer* buffer,
    char** slot)
{
    assert(slot);
    char* s = gjstr(buffer);
    RSCACHE_FREE(*slot);
    *slot = s;
}

static bool
npc_b669_models_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc_b669_read_model_list(buffer, &npc->models, &npc->models_count);
    return true;
}

static bool
npc_b669_chatheads_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc_b669_read_model_list(buffer, &npc->chathead_models, &npc->chathead_models_count);
    return true;
}

static bool
npc_b669_name_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_b669_read_string(buffer, &NPCF_DEF(record)->name);
    return true;
}

/* 0x03: examine -- retired in 2006, still in the opcode table. */
static bool
npc_b669_desc_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_b669_read_string(buffer, &NPCF_DEF(record)->desc);
    return true;
}

/* 0x1E..0x22: ground/entity ops; "hidden" handled as in the OldSchool forms. */
static bool
npc_b669_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    int idx = state->code - 0x1E;
    assert(idx >= 0);
    assert(idx < 5);
    npc_b669_read_string(buffer, &npc->actions[idx]);
    npc_hide_action(npc, idx);
    return true;
}

/* 0x96..0x9A: members-only ops; the reference reads and discards them. */
static bool
npc_b669_members_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    char* discarded = gjstr(buffer);
    RSCACHE_FREE(discarded);
    return true;
}

static bool
npc_b669_recolor_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc_b669_read_pairs(buffer, &npc->recolor_to_find, &npc->recolor_to_replace, &npc->recolor_count);
    return true;
}

static bool
npc_b669_retexture_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc_b669_read_pairs(
        buffer, &npc->retexture_to_find, &npc->retexture_to_replace, &npc->retexture_count);
    return true;
}

/* 0x2A: recolour palette, a counted byte list; consumed. */
static bool
npc_b669_palette_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int length = npc_b669_count(buffer);
    for( int i = 0; i < length; i++ )
        g1(buffer);
    return true;
}

/* 0x66: head icon, the pre-210 bare u16 shape; unlike the OldSchool reader it
 * frees a previous opcode's arrays. */
static bool
npc_b669_head_icon_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    RSCACHE_FREE(npc->head_icon_archive_ids);
    RSCACHE_FREE(npc->head_icon_sprite_index);
    npc->head_icon_archive_ids = RSCACHE_MALLOC(sizeof(int));
    assert(npc->head_icon_archive_ids);
    npc->head_icon_sprite_index = RSCACHE_MALLOC(sizeof(short));
    assert(npc->head_icon_sprite_index);
    npc->head_icon_count = 1;
    npc->head_icon_archive_ids[0] = -1;
    npc->head_icon_sprite_index[0] = (short)g2_12(buffer);
    return true;
}

/*
 * The morph blocks. The id list lands in `configs`; the surrounding words are
 * consumed. They are not varbit/varp ids in this shape, and parking them in
 * `varbit_id` / `varp_index` would be inventing a mapping this decoder cannot
 * support.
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
    npc->configs = NULL;
    if( length > 0 )
    {
        npc->configs = RSCACHE_MALLOC((size_t)length * sizeof(int));
        assert(npc->configs);
    }
    npc->configs_count = length;
    for( int i = 0; i < length; i++ )
    {
        int id = g2_12(buffer);
        npc->configs[i] = id == 0xFFFF ? -1 : id;
    }

    g4_1234(buffer);
}

static bool
npc_b669_morphs_short_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_b669_read_morphs(buffer, NPCF_DEF(record), false);
    return true;
}

static bool
npc_b669_morphs_long_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_b669_read_morphs(buffer, NPCF_DEF(record), true);
    return true;
}

/* ---- consumed at the right width, nothing in the record to hold them ------ */

/* 0x11: four shorts. */
static bool
npc_b669_consume_4g2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer);
    g2_12(buffer);
    g2_12(buffer);
    g2_12(buffer);
    return true;
}

/* 0x78 */
static bool
npc_b669_consume_3g2_g1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer);
    g2_12(buffer);
    g2_12(buffer);
    g1(buffer);
    return true;
}

/* 0xB5 */
static bool
npc_b669_consume_g2_g1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer);
    g1(buffer);
    return true;
}

/* 0x8A: army icon, a varshort (one byte or two). */
static bool
npc_b669_consume_varshort_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    gsmart1or2(buffer);
    return true;
}

/* 0xB3: six varshorts. */
static bool
npc_b669_consume_6varshort_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    for( int i = 0; i < 6; i++ )
        gsmart1or2(buffer);
    return true;
}

/* 0x79: per-model translations, four bytes each. */
static bool
npc_b669_consume_g4_list_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int length = npc_b669_count(buffer);
    for( int i = 0; i < length; i++ )
        g4_1234(buffer);
    return true;
}

/* 0xA0: quest ids. */
static bool
npc_b669_consume_g2_list_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int length = npc_b669_count(buffer);
    for( int i = 0; i < length; i++ )
        g2_12(buffer);
    return true;
}

/* Stop rather than misalign: an unknown opcode has an unknown payload length. */
static bool
npc_b669_unknown_stop_debug(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    if( getenv("RSCACHE_NPC_DEBUG") )
        fprintf(
            stderr,
            "npc(rs2 b669): unimplemented opcode %d at offset %d\n",
            state->code,
            (int)buffer->position - 1);
    NPCF_DEF(record)->_consumed = (int)buffer->position;
    return false;
}

// clang-format off
#define NPC_RS2_V2_ROWS(F, ROW, PUT) \
    PUT(F, 1   , RSCACHE_NPC_FIELD_MODELS,                                                   npc_models_narrow_put) \
    PUT(F, 61  , RSCACHE_NPC_FIELD_MODELS,                                                   npc_models_wide_put) \
    PUT(F, 2   , RSCACHE_NPC_FIELD_NAME,                                                     npc_name_nul_put) \
    PUT(F, 3   , RSCACHE_NPC_FIELD_DESC,                                                     npc_desc_nul_put) \
    PUT(F, 12  , RSCACHE_NPC_FIELD_SIZE,                                                     npc_size_put) \
    PUT(F, 13  , RSCACHE_NPC_FIELD_READY_ANIM,                                               npc_ready_anim_put) \
    PUT(F, 17  , RSCACHE_NPC_FIELD_WALK_TURN_ANIMS,                                          npc_walk_turns_put) \
    PUT(F, 14  , RSCACHE_NPC_FIELD_WALK_ANIM,                                                npc_walk_put) \
    PUT(F, 15  , RSCACHE_NPC_FIELD_IDLE_LEFT_ANIM,                                           npc_idle_left_anim_put) \
    PUT(F, 16  , RSCACHE_NPC_FIELD_IDLE_RIGHT_ANIM,                                          npc_idle_right_anim_put) \
    PUT(F, 18  , RSCACHE_NPC_FIELD_CATEGORY,                                                 npc_category_put) \
    PUT(F, 30  , RSCACHE_NPC_FIELD_OP1,                                                      npc_op_nul_put) \
    PUT(F, 31  , RSCACHE_NPC_FIELD_OP2,                                                      npc_op_nul_put) \
    PUT(F, 32  , RSCACHE_NPC_FIELD_OP3,                                                      npc_op_nul_put) \
    PUT(F, 33  , RSCACHE_NPC_FIELD_OP4,                                                      npc_op_nul_put) \
    PUT(F, 34  , RSCACHE_NPC_FIELD_OP5,                                                      npc_op_nul_put) \
    PUT(F, 40  , RSCACHE_NPC_FIELD_RECOLOR,                                                  npc_recolor_put) \
    PUT(F, 41  , RSCACHE_NPC_FIELD_RETEXTURE,                                                npc_retexture_put) \
    PUT(F, 60  , RSCACHE_NPC_FIELD_CHATHEADS,                                                npc_chatheads_narrow_put) \
    PUT(F, 62  , RSCACHE_NPC_FIELD_CHATHEADS,                                                npc_chatheads_wide_put) \
    PUT(F, 74  , RSCACHE_NPC_FIELD_STAT1,                                                    npc_stat_put) \
    PUT(F, 75  , RSCACHE_NPC_FIELD_STAT2,                                                    npc_stat_put) \
    PUT(F, 76  , RSCACHE_NPC_FIELD_STAT3,                                                    npc_stat_put) \
    PUT(F, 77  , RSCACHE_NPC_FIELD_STAT4,                                                    npc_stat_put) \
    PUT(F, 78  , RSCACHE_NPC_FIELD_STAT5,                                                    npc_stat_put) \
    PUT(F, 79  , RSCACHE_NPC_FIELD_STAT6,                                                    npc_stat_put) \
    PUT(F, 93  , RSCACHE_NPC_FIELD_MINIMAP_HIDDEN,                                           npc_minimap_hidden_put) \
    PUT(F, 95  , RSCACHE_NPC_FIELD_COMBAT_LEVEL,                                             npc_combat_level_put) \
    PUT(F, 97  , RSCACHE_NPC_FIELD_WIDTH_SCALE,                                              npc_width_scale_put) \
    PUT(F, 98  , RSCACHE_NPC_FIELD_HEIGHT_SCALE,                                             npc_height_scale_put) \
    PUT(F, 99  , RSCACHE_NPC_FIELD_RENDER_PRIORITY,                                          npc_render_priority_put) \
    PUT(F, 100 , RSCACHE_NPC_FIELD_AMBIENT,                                                  npc_ambient_put) \
    PUT(F, 101 , RSCACHE_NPC_FIELD_CONTRAST,                                                 npc_contrast_put) \
    PUT(F, 102 , RSCACHE_NPC_FIELD_HEAD_ICONS,                                               npc_head_icon_simple_put) \
    PUT(F, 103 , RSCACHE_NPC_FIELD_ROTATION_SPEED,                                           npc_rotation_speed_put) \
    PUT(F, 107 , RSCACHE_NPC_FIELD_NOT_INTERACTABLE,                                         npc_not_interactable_put) \
    PUT(F, 109 , RSCACHE_NPC_FIELD_NO_ROTATION_FLAG,                                         npc_no_rotation_put) \
    PUT(F, 111 , RSCACHE_NPC_FIELD_FOLLOWER,                                                 npc_follower_put) \
    PUT(F, 115 , RSCACHE_NPC_FIELD_RUN_TURN_ANIMS,                                           npc_run_turns_put) \
    PUT(F, 114 , RSCACHE_NPC_FIELD_RUN_ANIM,                                                 npc_run_put) \
    PUT(F, 117 , RSCACHE_NPC_FIELD_CRAWL_TURN_ANIMS,                                         npc_crawl_turns_put) \
    PUT(F, 116 , RSCACHE_NPC_FIELD_CRAWL_ANIM,                                               npc_crawl_put) \
    PUT(F, 134 , RSCACHE_NPC_FIELD_MOVEMENT_SOUNDS,                                          npc_movement_sounds_put) \
    PUT(F, 140 , RSCACHE_NPC_FIELD_SOUND_VOLUME,                                             npc_sound_volume_put) \
    PUT(F, 106 , RSCACHE_NPC_FIELD_MULTI,                                                    npc_multi_put) \
    PUT(F, 123 , RSCACHE_NPC_FIELD_LOW_PRIORITY_OPS,                                         npc_low_priority_ops_put) \
    PUT(F, 122 , RSCACHE_NPC_FIELD_PET,                                                      npc_pet_put) \
    PUT(F, 124 , RSCACHE_NPC_FIELD_HEIGHT,                                                   npc_height_put) \
    PUT(F, 127 , RSCACHE_NPC_FIELD_BAS_TYPE,                                                 npc_bas_type_put) \
    PUT(F, 145 , RSCACHE_NPC_FIELD_HIDE_FOR_OVERLAP,                                         npc_hide_for_overlap_put) \
    PUT(F, 146 , RSCACHE_NPC_FIELD_OVERLAP_TINT,                                             npc_overlap_tint_put) \
    PUT(F, 249 , RSCACHE_NPC_FIELD_PARAMS,                                                   npc_params_put) \
    ROW(F, 0x01, RSCACHE_NPC_FIELD_MODELS,                npc_b669_models_get,               NULL) \
    ROW(F, 0x3C, RSCACHE_NPC_FIELD_CHATHEADS,             npc_b669_chatheads_get,            NULL) \
    ROW(F, 0x02, RSCACHE_NPC_FIELD_NAME,                  npc_b669_name_get,                 NULL) \
    ROW(F, 0x03, RSCACHE_NPC_FIELD_DESC,                  npc_b669_desc_get,                 NULL) \
    ROW(F, 0x1E, RSCACHE_NPC_FIELD_OP1,                   npc_b669_op_get,                   NULL) \
    ROW(F, 0x1F, RSCACHE_NPC_FIELD_OP2,                   npc_b669_op_get,                   NULL) \
    ROW(F, 0x20, RSCACHE_NPC_FIELD_OP3,                   npc_b669_op_get,                   NULL) \
    ROW(F, 0x21, RSCACHE_NPC_FIELD_OP4,                   npc_b669_op_get,                   NULL) \
    ROW(F, 0x22, RSCACHE_NPC_FIELD_OP5,                   npc_b669_op_get,                   NULL) \
    ROW(F, 0x96, RSCACHE_OP_NO_FIELD,                     npc_b669_members_op_get,           NULL) \
    ROW(F, 0x97, RSCACHE_OP_NO_FIELD,                     npc_b669_members_op_get,           NULL) \
    ROW(F, 0x98, RSCACHE_OP_NO_FIELD,                     npc_b669_members_op_get,           NULL) \
    ROW(F, 0x99, RSCACHE_OP_NO_FIELD,                     npc_b669_members_op_get,           NULL) \
    ROW(F, 0x9A, RSCACHE_OP_NO_FIELD,                     npc_b669_members_op_get,           NULL) \
    ROW(F, 0x28, RSCACHE_NPC_FIELD_RECOLOR,               npc_b669_recolor_get,              NULL) \
    ROW(F, 0x29, RSCACHE_NPC_FIELD_RETEXTURE,             npc_b669_retexture_get,            NULL) \
    ROW(F, 0x2A, RSCACHE_OP_NO_FIELD,                     npc_b669_palette_get,              NULL) \
    ROW(F, 0x0C, RSCACHE_NPC_FIELD_SIZE,                  npc_size_get,                      NULL) \
    ROW(F, 0x5F, RSCACHE_NPC_FIELD_COMBAT_LEVEL,          npc_combat_level_get,              NULL) \
    ROW(F, 0x61, RSCACHE_NPC_FIELD_WIDTH_SCALE,           npc_width_scale_get,               NULL) \
    ROW(F, 0x62, RSCACHE_NPC_FIELD_HEIGHT_SCALE,          npc_height_scale_get,              NULL) \
    ROW(F, 0x64, RSCACHE_NPC_FIELD_AMBIENT,               npc_ambient_get,                   NULL) \
    ROW(F, 0x65, RSCACHE_NPC_FIELD_CONTRAST,              npc_contrast_get,                  NULL) \
    ROW(F, 0x66, RSCACHE_NPC_FIELD_HEAD_ICONS,            npc_b669_head_icon_get,            NULL) \
    ROW(F, 0x67, RSCACHE_NPC_FIELD_ROTATION_SPEED,        npc_rotation_speed_get,            NULL) \
    ROW(F, 0x7B, RSCACHE_NPC_FIELD_HEIGHT,                npc_height_get,                    NULL) \
    ROW(F, 0x7F, RSCACHE_NPC_FIELD_BAS_TYPE,              npc_bas_type_get,                  NULL) \
    ROW(F, 0x5D, RSCACHE_NPC_FIELD_MINIMAP_HIDDEN,        npc_minimap_hidden_get,            NULL) \
    ROW(F, 0x63, RSCACHE_NPC_FIELD_RENDER_PRIORITY,       npc_render_priority_get,           NULL) \
    ROW(F, 0x6B, RSCACHE_NPC_FIELD_NOT_INTERACTABLE,      npc_not_interactable_get,          NULL) \
    ROW(F, 0x6D, RSCACHE_NPC_FIELD_NO_ROTATION_FLAG,      npc_no_rotation_get,               NULL) \
    ROW(F, 0x86, RSCACHE_NPC_FIELD_MOVEMENT_SOUNDS,       npc_movement_sounds_get,           NULL) \
    ROW(F, 0x6A, RSCACHE_NPC_FIELD_MULTI,                 npc_b669_morphs_short_get,         NULL) \
    ROW(F, 0x76, RSCACHE_NPC_FIELD_MULTI,                 npc_b669_morphs_long_get,          NULL) \
    ROW(F, 0xF9, RSCACHE_NPC_FIELD_PARAMS,                npc_params_get,                    NULL) \
    ROW(F, 0x6F, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0x8D, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0x8F, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0x9E, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0x9F, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0xA2, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0xA9, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0xB2, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0xB6, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0xB9, RSCACHE_OP_NO_FIELD,                     npc_consume_none_get,              NULL) \
    ROW(F, 0x08, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x0B, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x77, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x7D, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x80, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x8C, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xA3, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xA5, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xA8, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xB4, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xB7, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xB8, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xDB, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0xFD, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_get,                NULL) \
    ROW(F, 0x0D, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x0E, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x2C, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x2D, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x7A, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x89, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x8E, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAA, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAB, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAC, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAD, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAE, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0xAF, RSCACHE_OP_NO_FIELD,                     npc_consume_g2_get,                NULL) \
    ROW(F, 0x72, RSCACHE_OP_NO_FIELD,                     npc_consume_2g1_get,               NULL) \
    ROW(F, 0x73, RSCACHE_OP_NO_FIELD,                     npc_consume_2g1_get,               NULL) \
    ROW(F, 0x87, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_g2_get,             NULL) \
    ROW(F, 0x88, RSCACHE_OP_NO_FIELD,                     npc_consume_g1_g2_get,             NULL) \
    ROW(F, 0x71, RSCACHE_OP_NO_FIELD,                     npc_consume_2g2_get,               NULL) \
    ROW(F, 0xA4, RSCACHE_OP_NO_FIELD,                     npc_consume_2g2_get,               NULL) \
    ROW(F, 0x9B, RSCACHE_OP_NO_FIELD,                     npc_consume_4g1b_get,              NULL) \
    ROW(F, 0x11, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_4g2_get,          NULL) \
    ROW(F, 0x78, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_3g2_g1_get,       NULL) \
    ROW(F, 0xB5, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_g2_g1_get,        NULL) \
    ROW(F, 0x8A, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_varshort_get,     NULL) \
    ROW(F, 0xB3, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_6varshort_get,    NULL) \
    ROW(F, 0x79, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_g4_list_get,      NULL) \
    ROW(F, 0xA0, RSCACHE_OP_NO_FIELD,                     npc_b669_consume_g2_list_get,      NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(npc_rs2_v2, NPC_RS2_V2_ROWS)

const struct RSCache_OpForm npc_rs2_v2 = {
    .name = "npc_rs2_v2",
    RSCACHE_OP_FORM_ROWS(npc_rs2_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigNpc),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigNpc, present),
    .record_init = npc_dat2_init,
    .unknown = npc_b669_unknown_stop_debug,
    .finish = npc_finish_consumed,
    .encode_check = npc_encode_check_ranges,
};
