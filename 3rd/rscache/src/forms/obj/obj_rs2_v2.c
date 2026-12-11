/*
 * obj_rs2_v2: RS2 rev 634 / 643 items, RSCACHE_CODEC_OBJ_RS2_634.
 *
 * Transcribed from the rev-634 client's own item decoder (Class213.method1566):
 * obj_rs2_v1's table plus 18 (multi stack size, u16, dropped), 132 (quest ids:
 * u8 count of u16s, dropped) and 134 (pick-size shift, unsigned byte); and 96
 * read unsigned where 530 reads it signed. Not the build-670 body with narrow
 * ids: that reads 42 and 132 at different widths.
 *
 * Encoded as obj_rs2_v1 is (18 and 132 kept as payload bytes); 96 and 134
 * must fit an unsigned byte.
 */

#include "obj_forms.h"

// clang-format off
#define OBJ_RS2_V2_ROWS(F, ROW, PUT)                                                      \
    ROW(F, 1,   RSCACHE_OBJ_FIELD_MODEL,              obj_inv_model_u16_get,          obj_inv_model_narrow_put)        \
    ROW(F, 2,   RSCACHE_OBJ_FIELD_NAME,               obj_name_get,                   obj_name_put)                    \
    ROW(F, 3,   RSCACHE_OBJ_FIELD_DESC,               obj_desc_get,                   obj_desc_put)                    \
    ROW(F, 4,   RSCACHE_OBJ_FIELD_ZOOM2D,             obj_zoom2d_get,                 obj_zoom2d_put)                  \
    ROW(F, 5,   RSCACHE_OBJ_FIELD_XAN2D,              obj_xan2d_get,                  obj_xan2d_put)                   \
    ROW(F, 6,   RSCACHE_OBJ_FIELD_YAN2D,              obj_yan2d_get,                  obj_yan2d_put)                   \
    ROW(F, 7,   RSCACHE_OBJ_FIELD_XOF2D,              obj_xof2d_get,                  obj_xof2d_put)                   \
    ROW(F, 8,   RSCACHE_OBJ_FIELD_YOF2D,              obj_yof2d_get,                  obj_yof2d_put)                   \
    ROW(F, 10,  RSCACHE_OP_NO_FIELD,                  obj_raw_none_get,               obj_raw_put)                     \
    ROW(F, 11,  RSCACHE_OBJ_FIELD_STACKABLE,          obj_stackable_get,              obj_stackable_put)               \
    ROW(F, 12,  RSCACHE_OBJ_FIELD_COST,               obj_cost_get,                   obj_cost_put)                    \
    ROW(F, 16,  RSCACHE_OBJ_FIELD_MEMBERS,            obj_members_get,                obj_code_put)                    \
    ROW(F, 18,  RSCACHE_OP_NO_FIELD,                  obj_raw_u16_get,                obj_raw_put)                    \
    ROW(F, 23,  RSCACHE_OBJ_FIELD_MANWEAR,            obj_manwear_u16_get,            obj_manwear_narrow_put)          \
    ROW(F, 24,  RSCACHE_OBJ_FIELD_MANWEAR2,           obj_manwear2_u16_get,           obj_manwear2_narrow_put)         \
    ROW(F, 25,  RSCACHE_OBJ_FIELD_WOMANWEAR,          obj_womanwear_u16_get,          obj_womanwear_narrow_put)        \
    ROW(F, 26,  RSCACHE_OBJ_FIELD_WOMANWEAR2,         obj_womanwear2_u16_get,         obj_womanwear2_narrow_put)       \
    ROW(F, 30,  RSCACHE_OBJ_FIELD_OP1,                obj_op_plain_get,               obj_op_put)                      \
    ROW(F, 31,  RSCACHE_OBJ_FIELD_OP2,                obj_op_plain_get,               obj_op_put)                      \
    ROW(F, 32,  RSCACHE_OBJ_FIELD_OP3,                obj_op_plain_get,               obj_op_put)                      \
    ROW(F, 33,  RSCACHE_OBJ_FIELD_OP4,                obj_op_plain_get,               obj_op_put)                      \
    ROW(F, 34,  RSCACHE_OBJ_FIELD_OP5,                obj_op_plain_get,               obj_op_put)                      \
    ROW(F, 35,  RSCACHE_OBJ_FIELD_IOP1,               obj_iop_get,                    obj_iop_put)                     \
    ROW(F, 36,  RSCACHE_OBJ_FIELD_IOP2,               obj_iop_get,                    obj_iop_put)                     \
    ROW(F, 37,  RSCACHE_OBJ_FIELD_IOP3,               obj_iop_get,                    obj_iop_put)                     \
    ROW(F, 38,  RSCACHE_OBJ_FIELD_IOP4,               obj_iop_get,                    obj_iop_put)                     \
    ROW(F, 39,  RSCACHE_OBJ_FIELD_IOP5,               obj_iop_get,                    obj_iop_put)                     \
    ROW(F, 40,  RSCACHE_OBJ_FIELD_RECOL,              obj_recol_rs2_get,              obj_recol_put)                   \
    ROW(F, 41,  RSCACHE_OBJ_FIELD_RETEX,              obj_retex_rs2_get,              obj_retex_put)                   \
    ROW(F, 42,  RSCACHE_OP_NO_FIELD,                  obj_raw_u8_bytes_get,           obj_raw_put)                     \
    ROW(F, 65,  RSCACHE_OBJ_FIELD_GE_TRADEABLE,       obj_ge_tradeable_get,           obj_code_put)                    \
    ROW(F, 78,  RSCACHE_OBJ_FIELD_MANWEAR3,           obj_manwear3_u16_get,           obj_manwear3_narrow_put)         \
    ROW(F, 79,  RSCACHE_OBJ_FIELD_WOMANWEAR3,         obj_womanwear3_u16_get,         obj_womanwear3_narrow_put)       \
    ROW(F, 90,  RSCACHE_OBJ_FIELD_MANHEAD,            obj_manhead_u16_get,            obj_manhead_narrow_put)          \
    ROW(F, 91,  RSCACHE_OBJ_FIELD_WOMANHEAD,          obj_womanhead_u16_get,          obj_womanhead_narrow_put)        \
    ROW(F, 92,  RSCACHE_OBJ_FIELD_MANHEAD2,           obj_manhead2_u16_get,           obj_manhead2_narrow_put)         \
    ROW(F, 93,  RSCACHE_OBJ_FIELD_WOMANHEAD2,         obj_womanhead2_u16_get,         obj_womanhead2_narrow_put)       \
    ROW(F, 95,  RSCACHE_OBJ_FIELD_ZAN2D,              obj_zan2d_get,                  obj_zan2d_put)                   \
    ROW(F, 96,  RSCACHE_OBJ_FIELD_RS2_ITEM_TYPE,      obj_item_type_u8_get,           obj_item_type_u8_put)            \
    ROW(F, 97,  RSCACHE_OBJ_FIELD_CERTLINK,           obj_certlink_get,               obj_certlink_put)                \
    ROW(F, 98,  RSCACHE_OBJ_FIELD_CERTTEMPLATE,       obj_certtemplate_get,           obj_certtemplate_put)            \
    ROW(F, 100, RSCACHE_OBJ_FIELD_COUNTOBJ1,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 101, RSCACHE_OBJ_FIELD_COUNTOBJ2,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 102, RSCACHE_OBJ_FIELD_COUNTOBJ3,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 103, RSCACHE_OBJ_FIELD_COUNTOBJ4,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 104, RSCACHE_OBJ_FIELD_COUNTOBJ5,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 105, RSCACHE_OBJ_FIELD_COUNTOBJ6,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 106, RSCACHE_OBJ_FIELD_COUNTOBJ7,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 107, RSCACHE_OBJ_FIELD_COUNTOBJ8,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 108, RSCACHE_OBJ_FIELD_COUNTOBJ9,          obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 109, RSCACHE_OBJ_FIELD_COUNTOBJ10,         obj_countobj_get,               obj_countobj_put)                \
    ROW(F, 110, RSCACHE_OBJ_FIELD_RESIZEX,            obj_resize_x_get,               obj_resize_x_put)                \
    ROW(F, 111, RSCACHE_OBJ_FIELD_RESIZEY,            obj_resize_y_get,               obj_resize_y_put)                \
    ROW(F, 112, RSCACHE_OBJ_FIELD_RESIZEZ,            obj_resize_z_get,               obj_resize_z_put)                \
    ROW(F, 113, RSCACHE_OBJ_FIELD_AMBIENT,            obj_ambient_get,                obj_ambient_put)                 \
    ROW(F, 114, RSCACHE_OBJ_FIELD_CONTRAST,           obj_contrast_get,               obj_contrast_put)                \
    ROW(F, 115, RSCACHE_OBJ_FIELD_TEAM,               obj_team_get,                   obj_team_put)                    \
    ROW(F, 121, RSCACHE_OBJ_FIELD_RS2_LEND,           obj_lend_get,                   obj_lend_put)                    \
    ROW(F, 122, RSCACHE_OBJ_FIELD_RS2_LEND_TEMPLATE,  obj_lend_template_get,          obj_lend_template_put)           \
    ROW(F, 125, RSCACHE_OP_NO_FIELD,                  obj_raw_3u8_get,                obj_raw_put)                     \
    ROW(F, 126, RSCACHE_OP_NO_FIELD,                  obj_raw_3u8_get,                obj_raw_put)                     \
    ROW(F, 127, RSCACHE_OP_NO_FIELD,                  obj_raw_u8_u16_get,             obj_raw_put)                     \
    ROW(F, 128, RSCACHE_OP_NO_FIELD,                  obj_raw_u8_u16_get,             obj_raw_put)                     \
    ROW(F, 129, RSCACHE_OP_NO_FIELD,                  obj_raw_u8_u16_get,             obj_raw_put)                     \
    ROW(F, 130, RSCACHE_OP_NO_FIELD,                  obj_raw_u8_u16_get,             obj_raw_put)                     \
    ROW(F, 132, RSCACHE_OP_NO_FIELD,                  obj_raw_u8_u16s_get,            obj_raw_put)                     \
    ROW(F, 134, RSCACHE_OBJ_FIELD_SHIFT_CLICK_DROP,   obj_shift_click_drop_u8_get,    obj_shift_click_drop_u8_put)     \
    ROW(F, 249, RSCACHE_OBJ_FIELD_PARAMS,             obj_params_get,                 obj_params_put)                  \
// clang-format on

RSCACHE_OP_FORM_TABLES(obj_rs2_v2, OBJ_RS2_V2_ROWS)

const struct RSCache_OpForm obj_rs2_v2 = {
    .name = "obj_rs2_v2",
    RSCACHE_OP_FORM_ROWS(obj_rs2_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigObj),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigObj, present),
    .record_init = obj_init,
    .unknown = NULL,
    .finish = obj_finish_consumed,
    .encode_check = obj_rs2_v2_encode_check,
};
