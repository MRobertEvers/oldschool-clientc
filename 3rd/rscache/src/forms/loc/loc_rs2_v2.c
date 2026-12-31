/*
 * loc_rs2_v2: RS2 634 / 643 locs (flag word RS2 | RS2_NESTED_MODELS; once
 * codec pin 2).
 *
 * loc_rs2_v1 with nested model lists: 1 is `u8 count`, then per entry `u8
 * shape, u8 model_count, model_count x u16`; 5 carries two such blocks, the
 * regular table and the low-memory one (low_detail_model_table, opcode 5).
 * 95 is contour mode 5 with its param again. The encoder writes the tables
 * back nested, as 1 or (with the low-memory block) 5.
 *
 * Rows are in ENCODE order (src/forms/parts/README.md): the model tables
 * first (row 1's put writes both tables under whichever table opcode applies;
 * the other table rows only decode), then the order the encoder writes. Every
 * opcode the layout reads is listed. One the record does not model keeps its
 * bytes in `raw_ops` (loc_raw_*_get) and goes back out at its row
 * (loc_raw_put); an unlisted code logs and stops (loc_unknown_stop_logged); a
 * record holding what this layout cannot write is refused (loc_encode_check).
 */

#include "loc_forms.h"

// clang-format off
#define LOC_RS2_V2_ROWS(F, ROW, PUT) \
    ROW(F, 1,   RSCACHE_OP_NO_FIELD,                     loc_models_nested_u16_get,     loc_models_nested_u16_put) \
    ROW(F, 5,   RSCACHE_OP_NO_FIELD,                     loc_models_nested_two_u16_get, NULL)                      \
    ROW(F, 2,   RSCACHE_LOC_FIELD_NAME,                  loc_name_nul_get,              loc_name_nul_put)          \
    ROW(F, 3,   RSCACHE_LOC_FIELD_DESC,                  loc_desc_nul_get,              loc_desc_nul_put)          \
    ROW(F, 14,  RSCACHE_LOC_FIELD_SIZE_X,                loc_size_x_get,                loc_size_x_put)            \
    ROW(F, 15,  RSCACHE_LOC_FIELD_SIZE_Z,                loc_size_z_get,                loc_size_z_put)            \
    ROW(F, 17,  RSCACHE_LOC_FIELD_UNSOLID,               loc_unsolid_get,               loc_flag_put)              \
    ROW(F, 18,  RSCACHE_LOC_FIELD_PROJECTILES_PASS,      loc_projectiles_pass_get,      loc_flag_put)              \
    ROW(F, 19,  RSCACHE_LOC_FIELD_INTERACTIVE,           loc_interactive_get,           loc_interactive_put)       \
    ROW(F, 21,  RSCACHE_LOC_FIELD_CONTOUR_GROUND,        loc_contour_ground_get,        loc_flag_put)              \
    ROW(F, 22,  RSCACHE_LOC_FIELD_SHARELIGHT,            loc_sharelight_get,            loc_flag_put)              \
    ROW(F, 23,  RSCACHE_LOC_FIELD_OCCLUDE,               loc_occlude_get,               loc_flag_put)              \
    ROW(F, 24,  RSCACHE_LOC_FIELD_ANIM,                  loc_anim_u16_get,              loc_anim_u16_put)          \
    ROW(F, 25,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 27,  RSCACHE_LOC_FIELD_INTERACT_TYPE_1,       loc_interact_type_1_get,       loc_flag_put)              \
    ROW(F, 28,  RSCACHE_LOC_FIELD_WALL_WIDTH,            loc_wall_width_get,            loc_wall_width_put)        \
    ROW(F, 29,  RSCACHE_LOC_FIELD_AMBIENT,               loc_ambient_get,               loc_ambient_put)           \
    ROW(F, 30,  RSCACHE_LOC_FIELD_OP1,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 31,  RSCACHE_LOC_FIELD_OP2,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 32,  RSCACHE_LOC_FIELD_OP3,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 33,  RSCACHE_LOC_FIELD_OP4,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 34,  RSCACHE_LOC_FIELD_OP5,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 35,  RSCACHE_LOC_FIELD_OP6,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 36,  RSCACHE_LOC_FIELD_OP7,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 37,  RSCACHE_LOC_FIELD_OP8,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 38,  RSCACHE_LOC_FIELD_OP9,                   loc_action_nul_get,            loc_action_nul_put)        \
    ROW(F, 39,  RSCACHE_LOC_FIELD_CONTRAST,              loc_contrast_dat2_get,         loc_contrast_dat2_put)     \
    ROW(F, 40,  RSCACHE_LOC_FIELD_RECOLOURS,             loc_recolours_get,             loc_recolours_put)         \
    ROW(F, 41,  RSCACHE_LOC_FIELD_RETEXTURES,            loc_retextures_get,            loc_retextures_put)        \
    ROW(F, 42,  RSCACHE_OP_NO_FIELD,                     loc_raw_palette_get,           loc_raw_put)               \
    ROW(F, 44,  RSCACHE_OP_NO_FIELD,                     loc_raw_u16_get,               loc_raw_put)               \
    ROW(F, 45,  RSCACHE_OP_NO_FIELD,                     loc_raw_u16_get,               loc_raw_put)               \
    ROW(F, 60,  RSCACHE_LOC_FIELD_MAP_FUNCTION,          loc_map_function_get,          NULL)                      \
    ROW(F, 61,  RSCACHE_LOC_FIELD_CATEGORY,              loc_category_get,              loc_category_put)          \
    ROW(F, 62,  RSCACHE_LOC_FIELD_MIRROR,                loc_mirror_get,                loc_flag_put)              \
    ROW(F, 64,  RSCACHE_LOC_FIELD_NO_SHADOW,             loc_no_shadow_get,             loc_flag_put)              \
    ROW(F, 65,  RSCACHE_LOC_FIELD_RESIZE_X,              loc_resize_x_get,              loc_resize_x_put)          \
    ROW(F, 66,  RSCACHE_LOC_FIELD_RESIZE_HEIGHT,         loc_resize_height_get,         loc_resize_height_put)     \
    ROW(F, 67,  RSCACHE_LOC_FIELD_RESIZE_Z,              loc_resize_z_get,              loc_resize_z_put)          \
    ROW(F, 68,  RSCACHE_LOC_FIELD_MAP_SCENE,             loc_map_scene_get,             NULL)                      \
    ROW(F, 69,  RSCACHE_LOC_FIELD_FORCE_APPROACH,        loc_force_approach_get,        loc_force_approach_put)    \
    ROW(F, 70,  RSCACHE_LOC_FIELD_OFFSET_X,              loc_offset_x_get,              loc_offset_x_put)          \
    ROW(F, 71,  RSCACHE_LOC_FIELD_OFFSET_Y,              loc_offset_y_get,              loc_offset_y_put)          \
    ROW(F, 72,  RSCACHE_LOC_FIELD_OFFSET_Z,              loc_offset_z_get,              loc_offset_z_put)          \
    ROW(F, 73,  RSCACHE_LOC_FIELD_FORCE_DECOR,           loc_force_decor_get,           loc_flag_put)              \
    ROW(F, 74,  RSCACHE_LOC_FIELD_BREAK_ROUTEFINDING,    loc_break_routefinding_get,    loc_flag_put)              \
    ROW(F, 75,  RSCACHE_LOC_FIELD_RAISE_OBJECT,          loc_raise_object_get,          loc_raise_object_put)      \
    ROW(F, 77,  RSCACHE_OP_NO_FIELD,                     loc_multi_u16_get,             loc_multi_u16_put)         \
    ROW(F, 92,  RSCACHE_OP_NO_FIELD,                     loc_multi_u16_get,             NULL)                      \
    ROW(F, 97,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 98,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 78,  RSCACHE_LOC_FIELD_SOUND,                 loc_sound_bare_get,            loc_sound_bare_put)        \
    ROW(F, 79,  RSCACHE_LOC_FIELD_SOUND_RANDOM,          loc_sound_random_bare_get,     loc_sound_random_bare_put) \
    ROW(F, 81,  RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT, loc_contour_height_get,        loc_contour_height_put)    \
    ROW(F, 82,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 88,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 89,  RSCACHE_LOC_FIELD_NO_RANDOM_ANIM_START,  loc_no_random_start_get,       loc_flag_put)              \
    ROW(F, 90,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 91,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 93,  RSCACHE_LOC_FIELD_CONTOUR_TYPE_3,        loc_contour_type3_get,         loc_contour_param_put)     \
    ROW(F, 94,  RSCACHE_LOC_FIELD_CONTOUR_TYPE_4,        loc_contour_type4_get,         loc_flag_put)              \
    ROW(F, 95,  RSCACHE_LOC_FIELD_CONTOUR_TYPE_5,        loc_contour_type5_get,         loc_contour_param_put)     \
    ROW(F, 96,  RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 99,  RSCACHE_OP_NO_FIELD,                     loc_raw_u8_u16_get,            loc_raw_put)               \
    ROW(F, 100, RSCACHE_OP_NO_FIELD,                     loc_raw_u8_u16_get,            loc_raw_put)               \
    ROW(F, 101, RSCACHE_OP_NO_FIELD,                     loc_raw_u8_get,                loc_raw_put)               \
    ROW(F, 102, RSCACHE_LOC_FIELD_MAP_SCENE,             loc_map_scene_get,             loc_map_scene_put)         \
    ROW(F, 103, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 104, RSCACHE_OP_NO_FIELD,                     loc_raw_u8_get,                loc_raw_put)               \
    ROW(F, 105, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 106, RSCACHE_LOC_FIELD_RANDOM_ANIMS,          loc_random_anims_u16_get,      loc_random_anims_u16_put)  \
    ROW(F, 107, RSCACHE_LOC_FIELD_MAP_FUNCTION,          loc_map_function_get,          loc_map_function_put)      \
    ROW(F, 150, RSCACHE_LOC_FIELD_OP1,                   loc_action150_nul_get,         loc_action150_nul_put)     \
    ROW(F, 151, RSCACHE_LOC_FIELD_OP2,                   loc_action150_nul_get,         loc_action150_nul_put)     \
    ROW(F, 152, RSCACHE_LOC_FIELD_OP3,                   loc_action150_nul_get,         loc_action150_nul_put)     \
    ROW(F, 153, RSCACHE_LOC_FIELD_OP4,                   loc_action150_nul_get,         loc_action150_nul_put)     \
    ROW(F, 154, RSCACHE_LOC_FIELD_OP5,                   loc_action150_nul_get,         loc_action150_nul_put)     \
    ROW(F, 160, RSCACHE_LOC_FIELD_CAMPAIGNS,             loc_campaigns_get,             loc_campaigns_put)         \
    ROW(F, 163, RSCACHE_OP_NO_FIELD,                     loc_raw_4s8_get,               loc_raw_put)               \
    ROW(F, 167, RSCACHE_OP_NO_FIELD,                     loc_raw_u16_get,               loc_raw_put)               \
    ROW(F, 168, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 169, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 170, RSCACHE_OP_NO_FIELD,                     loc_raw_ushortsmart_get,       loc_raw_put)               \
    ROW(F, 171, RSCACHE_OP_NO_FIELD,                     loc_raw_ushortsmart_get,       loc_raw_put)               \
    ROW(F, 173, RSCACHE_OP_NO_FIELD,                     loc_raw_2u16_get,              loc_raw_put)               \
    ROW(F, 176, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 177, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 178, RSCACHE_OP_NO_FIELD,                     loc_raw_u8_get,                loc_raw_put)               \
    ROW(F, 189, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 190, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 191, RSCACHE_OP_NO_FIELD,                     loc_raw_none_get,              loc_raw_put)               \
    ROW(F, 249, RSCACHE_LOC_FIELD_PARAMS,                loc_params_get,                loc_params_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(loc_rs2_v2, LOC_RS2_V2_ROWS)

extern const struct RSCache_OpForm loc_rs2_v2;

static bool
loc_rs2_v2_check(const void* record)
{
    return loc_encode_check(&loc_rs2_v2, record);
}

const struct RSCache_OpForm loc_rs2_v2 = {
    .name = "loc_rs2_v2",
    RSCACHE_OP_FORM_ROWS(loc_rs2_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigLoc),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigLoc, present),
    .record_init = loc_init,
    .unknown = loc_unknown_stop_logged,
    .finish = loc_finish_derived,
    .encode_check = loc_rs2_v2_check,
};
