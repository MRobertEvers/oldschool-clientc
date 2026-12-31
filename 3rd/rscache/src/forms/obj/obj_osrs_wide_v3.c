/*
 * obj_osrs_wide_v3: obj_osrs_v5 with WIDE ids (docs/PACK_REVCONFIG.md, "Wide
 * ids on the client"): the cert (97/98), bought (139/140) and placeholder
 * (148/149) links and the count variants' obj ids (100-109) are four bytes,
 * as are 161's seq ids and the conditional ops' varp and varbit ids (201/202).
 * Not a Jagex layout: the osrs243 wide set's revision selects it
 * (src/revisions/tables/osrs243_wide.c). Every other opcode is obj_osrs_v5's,
 * byte for byte.
 */

#include "obj_forms.h"

// clang-format off
#define OBJ_OSRS_WIDE_V3_ROWS(F, ROW, PUT)                                                                                 \
    ROW(F, 1,   RSCACHE_OBJ_FIELD_MODEL,               obj_inv_model_u16_get,        NULL)                            \
    ROW(F, 44,  RSCACHE_OBJ_FIELD_MODEL,               obj_inv_model_i32_get,        obj_inv_model_wide_put)          \
    ROW(F, 2,   RSCACHE_OBJ_FIELD_NAME,                obj_name_get,                 obj_name_put)                    \
    ROW(F, 3,   RSCACHE_OBJ_FIELD_DESC,                obj_desc_get,                 obj_desc_put)                    \
    ROW(F, 4,   RSCACHE_OBJ_FIELD_ZOOM2D,              obj_zoom2d_get,               obj_zoom2d_put)                  \
    ROW(F, 5,   RSCACHE_OBJ_FIELD_XAN2D,               obj_xan2d_get,                obj_xan2d_put)                   \
    ROW(F, 6,   RSCACHE_OBJ_FIELD_YAN2D,               obj_yan2d_get,                obj_yan2d_put)                   \
    ROW(F, 7,   RSCACHE_OBJ_FIELD_XOF2D,               obj_xof2d_get,                obj_xof2d_put)                   \
    ROW(F, 8,   RSCACHE_OBJ_FIELD_YOF2D,               obj_yof2d_get,                obj_yof2d_put)                   \
    ROW(F, 9,   RSCACHE_OP_NO_FIELD,                   obj_raw_string_get,           obj_raw_put)                     \
    ROW(F, 11,  RSCACHE_OBJ_FIELD_STACKABLE,           obj_stackable_get,            obj_stackable_put)               \
    ROW(F, 12,  RSCACHE_OBJ_FIELD_COST,                obj_cost_get,                 obj_cost_put)                    \
    ROW(F, 13,  RSCACHE_OBJ_FIELD_WEARPOS,             obj_wearpos_get,              obj_wearpos_put)                 \
    ROW(F, 14,  RSCACHE_OBJ_FIELD_WEARPOS2,            obj_wearpos2_get,             obj_wearpos2_put)                \
    ROW(F, 15,  RSCACHE_OBJ_FIELD_UNTRADEABLE,         obj_untradeable_get,          obj_code_put)                    \
    ROW(F, 16,  RSCACHE_OBJ_FIELD_MEMBERS,             obj_members_get,              obj_code_put)                    \
    ROW(F, 23,  RSCACHE_OBJ_FIELD_MANWEAR,             obj_manwear_u16_offset_get,   NULL)                            \
    ROW(F, 45,  RSCACHE_OBJ_FIELD_MANWEAR,             obj_manwear_i32_offset_get,   obj_manwear_wide_offset_put)     \
    ROW(F, 24,  RSCACHE_OBJ_FIELD_MANWEAR2,            obj_manwear2_u16_get,         NULL)                            \
    ROW(F, 46,  RSCACHE_OBJ_FIELD_MANWEAR2,            obj_manwear2_i32_get,         obj_manwear2_wide_put)           \
    ROW(F, 25,  RSCACHE_OBJ_FIELD_WOMANWEAR,           obj_womanwear_u16_offset_get, NULL)                            \
    ROW(F, 48,  RSCACHE_OBJ_FIELD_WOMANWEAR,           obj_womanwear_i32_offset_get, obj_womanwear_wide_offset_put)   \
    ROW(F, 26,  RSCACHE_OBJ_FIELD_WOMANWEAR2,          obj_womanwear2_u16_get,       NULL)                            \
    ROW(F, 49,  RSCACHE_OBJ_FIELD_WOMANWEAR2,          obj_womanwear2_i32_get,       obj_womanwear2_wide_put)         \
    ROW(F, 27,  RSCACHE_OBJ_FIELD_WEARPOS3,            obj_wearpos3_get,             obj_wearpos3_put)                \
    ROW(F, 30,  RSCACHE_OBJ_FIELD_OP1,                 obj_op_hidden_get,            obj_op_put)                      \
    ROW(F, 31,  RSCACHE_OBJ_FIELD_OP2,                 obj_op_hidden_get,            obj_op_put)                      \
    ROW(F, 32,  RSCACHE_OBJ_FIELD_OP3,                 obj_op_hidden_get,            obj_op_put)                      \
    ROW(F, 33,  RSCACHE_OBJ_FIELD_OP4,                 obj_op_hidden_get,            obj_op_put)                      \
    ROW(F, 34,  RSCACHE_OBJ_FIELD_OP5,                 obj_op_hidden_get,            obj_op_put)                      \
    ROW(F, 35,  RSCACHE_OBJ_FIELD_IOP1,                obj_iop_get,                  obj_iop_put)                     \
    ROW(F, 36,  RSCACHE_OBJ_FIELD_IOP2,                obj_iop_get,                  obj_iop_put)                     \
    ROW(F, 37,  RSCACHE_OBJ_FIELD_IOP3,                obj_iop_get,                  obj_iop_put)                     \
    ROW(F, 38,  RSCACHE_OBJ_FIELD_IOP4,                obj_iop_get,                  obj_iop_put)                     \
    ROW(F, 39,  RSCACHE_OBJ_FIELD_IOP5,                obj_iop_get,                  obj_iop_put)                     \
    ROW(F, 40,  RSCACHE_OBJ_FIELD_RECOL,               obj_recol_get,                obj_recol_put)                   \
    ROW(F, 41,  RSCACHE_OBJ_FIELD_RETEX,               obj_retex_get,                obj_retex_put)                   \
    ROW(F, 42,  RSCACHE_OBJ_FIELD_SHIFT_CLICK_DROP,    obj_shift_click_drop_get,     obj_shift_click_drop_put)        \
    ROW(F, 43,  RSCACHE_OP_NO_FIELD,                   obj_subops_get,               obj_subops_put)                  \
    ROW(F, 65,  RSCACHE_OBJ_FIELD_GE_TRADEABLE,        obj_ge_tradeable_get,         obj_code_put)                    \
    ROW(F, 75,  RSCACHE_OBJ_FIELD_WEIGHT,              obj_weight_get,               obj_weight_put)                  \
    ROW(F, 78,  RSCACHE_OBJ_FIELD_MANWEAR3,            obj_manwear3_u16_get,         NULL)                            \
    ROW(F, 47,  RSCACHE_OBJ_FIELD_MANWEAR3,            obj_manwear3_i32_get,         obj_manwear3_wide_put)           \
    ROW(F, 79,  RSCACHE_OBJ_FIELD_WOMANWEAR3,          obj_womanwear3_u16_get,       NULL)                            \
    ROW(F, 50,  RSCACHE_OBJ_FIELD_WOMANWEAR3,          obj_womanwear3_i32_get,       obj_womanwear3_wide_put)         \
    ROW(F, 90,  RSCACHE_OBJ_FIELD_MANHEAD,             obj_manhead_u16_get,          NULL)                            \
    ROW(F, 51,  RSCACHE_OBJ_FIELD_MANHEAD,             obj_manhead_i32_get,          obj_manhead_wide_put)            \
    ROW(F, 91,  RSCACHE_OBJ_FIELD_WOMANHEAD,           obj_womanhead_u16_get,        NULL)                            \
    ROW(F, 53,  RSCACHE_OBJ_FIELD_WOMANHEAD,           obj_womanhead_i32_get,        obj_womanhead_wide_put)          \
    ROW(F, 92,  RSCACHE_OBJ_FIELD_MANHEAD2,            obj_manhead2_u16_get,         NULL)                            \
    ROW(F, 52,  RSCACHE_OBJ_FIELD_MANHEAD2,            obj_manhead2_i32_get,         obj_manhead2_wide_put)           \
    ROW(F, 93,  RSCACHE_OBJ_FIELD_WOMANHEAD2,          obj_womanhead2_u16_get,       NULL)                            \
    ROW(F, 54,  RSCACHE_OBJ_FIELD_WOMANHEAD2,          obj_womanhead2_i32_get,       obj_womanhead2_wide_put)         \
    ROW(F, 94,  RSCACHE_OBJ_FIELD_CATEGORY,            obj_category_get,             obj_category_put)                \
    ROW(F, 95,  RSCACHE_OBJ_FIELD_ZAN2D,               obj_zan2d_get,                obj_zan2d_put)                   \
    ROW(F, 97,  RSCACHE_OBJ_FIELD_CERTLINK,            obj_certlink_wide_get,             obj_certlink_wide_put)                \
    ROW(F, 98,  RSCACHE_OBJ_FIELD_CERTTEMPLATE,        obj_certtemplate_wide_get,         obj_certtemplate_wide_put)            \
    ROW(F, 100, RSCACHE_OBJ_FIELD_COUNTOBJ1,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 101, RSCACHE_OBJ_FIELD_COUNTOBJ2,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 102, RSCACHE_OBJ_FIELD_COUNTOBJ3,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 103, RSCACHE_OBJ_FIELD_COUNTOBJ4,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 104, RSCACHE_OBJ_FIELD_COUNTOBJ5,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 105, RSCACHE_OBJ_FIELD_COUNTOBJ6,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 106, RSCACHE_OBJ_FIELD_COUNTOBJ7,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 107, RSCACHE_OBJ_FIELD_COUNTOBJ8,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 108, RSCACHE_OBJ_FIELD_COUNTOBJ9,           obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 109, RSCACHE_OBJ_FIELD_COUNTOBJ10,          obj_countobj_wide_get,        obj_countobj_wide_put)                \
    ROW(F, 110, RSCACHE_OBJ_FIELD_RESIZEX,             obj_resize_x_get,             obj_resize_x_put)                \
    ROW(F, 111, RSCACHE_OBJ_FIELD_RESIZEY,             obj_resize_y_get,             obj_resize_y_put)                \
    ROW(F, 112, RSCACHE_OBJ_FIELD_RESIZEZ,             obj_resize_z_get,             obj_resize_z_put)                \
    ROW(F, 113, RSCACHE_OBJ_FIELD_AMBIENT,             obj_ambient_get,              obj_ambient_put)                 \
    ROW(F, 114, RSCACHE_OBJ_FIELD_CONTRAST,            obj_contrast_get,             obj_contrast_put)                \
    ROW(F, 115, RSCACHE_OBJ_FIELD_TEAM,                obj_team_get,                 obj_team_put)                    \
    ROW(F, 139, RSCACHE_OBJ_FIELD_BOUGHTLINK,          obj_boughtlink_wide_get,           obj_boughtlink_wide_put)              \
    ROW(F, 140, RSCACHE_OBJ_FIELD_BOUGHTTEMPLATE,      obj_boughttemplate_wide_get,       obj_boughttemplate_wide_put)          \
    ROW(F, 148, RSCACHE_OBJ_FIELD_PLACEHOLDERLINK,     obj_placeholderlink_wide_get,      obj_placeholderlink_wide_put)         \
    ROW(F, 149, RSCACHE_OBJ_FIELD_PLACEHOLDERTEMPLATE, obj_placeholdertemplate_wide_get,  obj_placeholdertemplate_wide_put)     \
    ROW(F, 160, RSCACHE_OBJ_FIELD_STACKABLE,           obj_stackable2_get,           obj_stackable2_put)              \
    ROW(F, 200, RSCACHE_OBJ_FIELD_ENTITY_SUB_OPS,      obj_entity_sub_op_get,        NULL)                            \
    ROW(F, 201, RSCACHE_OBJ_FIELD_ENTITY_COND_OPS,     obj_entity_cond_op_i32_get,   NULL)                            \
    ROW(F, 202, RSCACHE_OBJ_FIELD_ENTITY_COND_SUB_OPS, obj_entity_cond_sub_op_i32_get, NULL)                          \
    PUT(F, 200, RSCACHE_OP_NO_FIELD,                                                 obj_entity_ops_i32_put)          \
    ROW(F, 249, RSCACHE_OBJ_FIELD_PARAMS,              obj_params_get,               obj_params_put)                  \
    ROW(F, 161, RSCACHE_OBJ_FIELD_OP161,               obj_op161_i32_get,                obj_op161_i32_put)                   \
    ROW(F, 251, RSCACHE_OBJ_FIELD_OP251,               obj_op251_get,                obj_code_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(obj_osrs_wide_v3, OBJ_OSRS_WIDE_V3_ROWS)

const struct RSCache_OpForm obj_osrs_wide_v3 = {
    .name = "obj_osrs_wide_v3",
    RSCACHE_OP_FORM_ROWS(obj_osrs_wide_v3),
    .record_size = sizeof(struct RSCache_Dat2ConfigObj),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigObj, present),
    .record_init = obj_init,
    .unknown = NULL,
    .finish = obj_finish_consumed,
    .encode_check = obj_osrs_wide_v3_encode_check,
};
