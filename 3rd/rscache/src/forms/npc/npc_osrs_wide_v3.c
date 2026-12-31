/*
 * npc_osrs_wide_v3: npc_osrs_v9 with WIDE ids (docs/PACK_REVCONFIG.md, "Wide
 * ids on the client"): the multinpc at 106 / 118 carries four-byte varbit,
 * varp and npc ids (-1 none); the conditional ops at 252 / 253 four-byte varp
 * and varbit ids; the anims four-byte seq ids. Not a Jagex layout: the
 * osrs243 wide set's revision selects it (src/revisions/tables/osrs243_wide.c). Every other opcode is
 * npc_osrs_v9's, byte for byte.
 */

#include "npc_forms.h"

// clang-format off
#define NPC_OSRS_WIDE_V3_ROWS(F, ROW, PUT) \
    ROW(F, 1  , RSCACHE_NPC_FIELD_MODELS,                npc_models_u16_get,              NULL) \
    ROW(F, 61 , RSCACHE_NPC_FIELD_MODELS,                npc_models_i32_get,              npc_models_i32_put) \
    ROW(F, 2  , RSCACHE_NPC_FIELD_NAME,                  npc_name_nul_get,                npc_name_nul_put) \
    ROW(F, 3  , RSCACHE_NPC_FIELD_DESC,                  npc_desc_nul_get,                npc_desc_nul_put) \
    ROW(F, 12 , RSCACHE_NPC_FIELD_SIZE,                  npc_size_get,                    npc_size_put) \
    ROW(F, 13 , RSCACHE_NPC_FIELD_READY_ANIM,            npc_ready_anim_i32_get,              npc_ready_anim_i32_put) \
    ROW(F, 17 , RSCACHE_NPC_FIELD_WALK_TURN_ANIMS,       npc_walk_turns_i32_get,              npc_walk_turns_i32_put) \
    ROW(F, 14 , RSCACHE_NPC_FIELD_WALK_ANIM,             npc_walk_i32_get,                    npc_walk_i32_put) \
    ROW(F, 15 , RSCACHE_NPC_FIELD_IDLE_LEFT_ANIM,        npc_idle_left_anim_i32_get,          npc_idle_left_anim_i32_put) \
    ROW(F, 16 , RSCACHE_NPC_FIELD_IDLE_RIGHT_ANIM,       npc_idle_right_anim_i32_get,         npc_idle_right_anim_i32_put) \
    ROW(F, 18 , RSCACHE_NPC_FIELD_CATEGORY,              npc_category_get,                npc_category_put) \
    ROW(F, 30 , RSCACHE_NPC_FIELD_OP1,                   npc_op_nul_get,                  npc_op_nul_put) \
    ROW(F, 31 , RSCACHE_NPC_FIELD_OP2,                   npc_op_nul_get,                  npc_op_nul_put) \
    ROW(F, 32 , RSCACHE_NPC_FIELD_OP3,                   npc_op_nul_get,                  npc_op_nul_put) \
    ROW(F, 33 , RSCACHE_NPC_FIELD_OP4,                   npc_op_nul_get,                  npc_op_nul_put) \
    ROW(F, 34 , RSCACHE_NPC_FIELD_OP5,                   npc_op_nul_get,                  npc_op_nul_put) \
    ROW(F, 40 , RSCACHE_NPC_FIELD_RECOLOR,               npc_recolor_get,                 npc_recolor_put) \
    ROW(F, 41 , RSCACHE_NPC_FIELD_RETEXTURE,             npc_retexture_get,               npc_retexture_put) \
    ROW(F, 42 , RSCACHE_NPC_FIELD_RECOLOR_ALL,           npc_recolor_all_get,             npc_recolor_all_put) \
    ROW(F, 60 , RSCACHE_NPC_FIELD_CHATHEADS,             npc_chatheads_u16_get,           NULL) \
    ROW(F, 62 , RSCACHE_NPC_FIELD_CHATHEADS,             npc_chatheads_i32_get,           npc_chatheads_i32_put) \
    ROW(F, 74 , RSCACHE_NPC_FIELD_STAT1,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 75 , RSCACHE_NPC_FIELD_STAT2,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 76 , RSCACHE_NPC_FIELD_STAT3,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 77 , RSCACHE_NPC_FIELD_STAT4,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 78 , RSCACHE_NPC_FIELD_STAT5,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 79 , RSCACHE_NPC_FIELD_STAT6,                 npc_stat_get,                    npc_stat_put) \
    ROW(F, 93 , RSCACHE_NPC_FIELD_MINIMAP_HIDDEN,        npc_minimap_hidden_get,          npc_minimap_hidden_put) \
    ROW(F, 95 , RSCACHE_NPC_FIELD_COMBAT_LEVEL,          npc_combat_level_get,            npc_combat_level_put) \
    ROW(F, 97 , RSCACHE_NPC_FIELD_WIDTH_SCALE,           npc_width_scale_get,             npc_width_scale_put) \
    ROW(F, 98 , RSCACHE_NPC_FIELD_HEIGHT_SCALE,          npc_height_scale_get,            npc_height_scale_put) \
    ROW(F, 99 , RSCACHE_NPC_FIELD_RENDER_PRIORITY,       npc_render_priority_get,         npc_render_priority_pair_put) \
    ROW(F, 100, RSCACHE_NPC_FIELD_AMBIENT,               npc_ambient_get,                 npc_ambient_put) \
    ROW(F, 101, RSCACHE_NPC_FIELD_CONTRAST,              npc_contrast_get,                npc_contrast_put) \
    ROW(F, 102, RSCACHE_NPC_FIELD_HEAD_ICONS,            npc_head_icon_bitfield_get,      npc_head_icon_bitfield_put) \
    ROW(F, 103, RSCACHE_NPC_FIELD_ROTATION_SPEED,        npc_rotation_speed_get,          npc_rotation_speed_put) \
    ROW(F, 107, RSCACHE_NPC_FIELD_NOT_INTERACTABLE,      npc_not_interactable_get,        npc_not_interactable_put) \
    ROW(F, 109, RSCACHE_NPC_FIELD_NO_ROTATION_FLAG,      npc_no_rotation_get,             npc_no_rotation_put) \
    ROW(F, 111, RSCACHE_NPC_FIELD_RENDER_PRIORITY_HIGH,  npc_render_priority_high_get,    npc_render_priority_high_put) \
    ROW(F, 115, RSCACHE_NPC_FIELD_RUN_TURN_ANIMS,        npc_run_turns_i32_get,               npc_run_turns_i32_put) \
    ROW(F, 114, RSCACHE_NPC_FIELD_RUN_ANIM,              npc_run_i32_get,                     npc_run_i32_put) \
    ROW(F, 117, RSCACHE_NPC_FIELD_CRAWL_TURN_ANIMS,      npc_crawl_turns_i32_get,             npc_crawl_turns_i32_put) \
    ROW(F, 116, RSCACHE_NPC_FIELD_CRAWL_ANIM,            npc_crawl_i32_get,                   npc_crawl_i32_put) \
    ROW(F, 134, RSCACHE_NPC_FIELD_MOVEMENT_SOUNDS,       npc_movement_sounds_get,         npc_movement_sounds_put) \
    ROW(F, 140, RSCACHE_NPC_FIELD_SOUND_VOLUME,          npc_sound_volume_get,            npc_sound_volume_put) \
    ROW(F, 106, RSCACHE_NPC_FIELD_MULTI,                 npc_multi106_wide_get,           npc_multi_wide_put) \
    ROW(F, 118, RSCACHE_NPC_FIELD_MULTI,                 npc_multi118_wide_get,           NULL) \
    ROW(F, 123, RSCACHE_NPC_FIELD_LOW_PRIORITY_OPS,      npc_low_priority_ops_get,        npc_low_priority_ops_put) \
    ROW(F, 122, RSCACHE_NPC_FIELD_PET,                   npc_pet_get,                     npc_pet_put) \
    ROW(F, 124, RSCACHE_NPC_FIELD_HEIGHT,                npc_height_get,                  npc_height_put) \
    ROW(F, 126, RSCACHE_NPC_FIELD_FOOTPRINT_SIZE,        npc_footprint_size_get,          npc_footprint_size_put) \
    ROW(F, 127, RSCACHE_NPC_FIELD_BAS_TYPE,              npc_bas_type_get,                npc_bas_type_put) \
    ROW(F, 129, RSCACHE_NPC_FIELD_UNKNOWN129,            npc_unknown129_get,              npc_unknown129_put) \
    ROW(F, 130, RSCACHE_NPC_FIELD_IDLE_ANIM_RESTART,     npc_idle_anim_restart_get,       npc_idle_anim_restart_put) \
    ROW(F, 145, RSCACHE_NPC_FIELD_HIDE_FOR_OVERLAP,      npc_hide_for_overlap_get,        npc_hide_for_overlap_put) \
    ROW(F, 146, RSCACHE_NPC_FIELD_OVERLAP_TINT,          npc_overlap_tint_get,            npc_overlap_tint_put) \
    ROW(F, 147, RSCACHE_NPC_FIELD_ZBUF_OFF,              npc_zbuf_off_get,                npc_zbuf_off_put) \
    PUT(F, 251, RSCACHE_OP_NO_FIELD,                                                      npc_entity_ops_i32_put) \
    ROW(F, 251, RSCACHE_NPC_FIELD_SUB_OPS,               npc_sub_op_get,                  NULL) \
    ROW(F, 252, RSCACHE_NPC_FIELD_COND_OPS,              npc_cond_op_i32_get,             NULL) \
    ROW(F, 253, RSCACHE_NPC_FIELD_COND_SUB_OPS,          npc_cond_sub_op_i32_get,         NULL) \
    ROW(F, 249, RSCACHE_NPC_FIELD_PARAMS,                npc_params_get,                  npc_params_put) \
    ROW(F, 44 , RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 45 , RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 137, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 138, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 139, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 142, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 144, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 170, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 171, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 172, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 173, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 174, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 175, RSCACHE_OP_NO_FIELD,                     npc_raw_u16_get,                 npc_raw_put) \
    ROW(F, 113, RSCACHE_OP_NO_FIELD,                     npc_raw_2u16_get,                npc_raw_put) \
    ROW(F, 164, RSCACHE_OP_NO_FIELD,                     npc_raw_2u16_get,                npc_raw_put) \
    ROW(F, 119, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 125, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 128, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 163, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 165, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 168, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_get,                  npc_raw_put) \
    ROW(F, 112, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 141, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 143, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 158, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 159, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 161, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 162, RSCACHE_OP_NO_FIELD,                     npc_raw_none_get,                npc_raw_put) \
    ROW(F, 121, RSCACHE_OP_NO_FIELD,                     npc_raw_translations_get,        npc_raw_put) \
    ROW(F, 135, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_u16_get,              npc_raw_put) \
    ROW(F, 136, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_u16_get,              npc_raw_put) \
    ROW(F, 150, RSCACHE_OP_NO_FIELD,                     npc_raw_members_op_get,          npc_raw_put) \
    ROW(F, 151, RSCACHE_OP_NO_FIELD,                     npc_raw_members_op_get,          npc_raw_put) \
    ROW(F, 152, RSCACHE_OP_NO_FIELD,                     npc_raw_members_op_get,          npc_raw_put) \
    ROW(F, 153, RSCACHE_OP_NO_FIELD,                     npc_raw_members_op_get,          npc_raw_put) \
    ROW(F, 154, RSCACHE_OP_NO_FIELD,                     npc_raw_members_op_get,          npc_raw_put) \
    ROW(F, 155, RSCACHE_OP_NO_FIELD,                     npc_raw_4u8_get,                 npc_raw_put) \
    ROW(F, 160, RSCACHE_OP_NO_FIELD,                     npc_raw_u8_u16s_get,             npc_raw_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(npc_osrs_wide_v3, NPC_OSRS_WIDE_V3_ROWS)

const struct RSCache_OpForm npc_osrs_wide_v3 = {
    .name = "npc_osrs_wide_v3",
    RSCACHE_OP_FORM_ROWS(npc_osrs_wide_v3),
    .record_size = sizeof(struct RSCache_Dat2ConfigNpc),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigNpc, present),
    .record_init = npc_dat2_init,
    .unknown = npc_unknown_stop_debug,
    .finish = npc_finish_consumed_footprint,
    .encode_check = npc_osrs_wide_v3_encode_check,
};
