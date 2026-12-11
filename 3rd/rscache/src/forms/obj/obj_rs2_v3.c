/*
 * obj_rs2_v3: RS2 build 670+ items (rev 727), RSCACHE_CODEC_OBJ_RS2_BUILD670.
 * Decode-only.
 *
 * From rsmv's items.jsonc at buildnr 727; all 24,803 obj records of
 * cache.rs727_preeoc consume exactly. Every model field is a varuint; 23/25
 * lost the offset byte; 40/41 counts and 42/132 lengths are short smarts;
 * wear positions are unsigned; 0xA5 states "never stackable" (0); about thirty
 * opcodes are consumed at their width and dropped. Ops are kept as spelled.
 *
 * No puts (see obj_rs2_v1).
 */

#include "obj_forms.h"

// clang-format off
#define OBJ_RS2_V3_ROWS(F, ROW, PUT)                                                       \
    ROW(F, 1,   RSCACHE_OBJ_FIELD_MODEL,            obj_inv_model_varuint_get,     NULL)   \
    ROW(F, 2,   RSCACHE_OBJ_FIELD_NAME,             obj_name_get,                  NULL)   \
    ROW(F, 3,   RSCACHE_OBJ_FIELD_DESC,             obj_desc_get,                  NULL)   \
    ROW(F, 4,   RSCACHE_OBJ_FIELD_ZOOM2D,           obj_zoom2d_get,                NULL)   \
    ROW(F, 5,   RSCACHE_OBJ_FIELD_XAN2D,            obj_xan2d_get,                 NULL)   \
    ROW(F, 6,   RSCACHE_OBJ_FIELD_YAN2D,            obj_yan2d_get,                 NULL)   \
    ROW(F, 7,   RSCACHE_OBJ_FIELD_XOF2D,            obj_xof2d_get,                 NULL)   \
    ROW(F, 8,   RSCACHE_OBJ_FIELD_YOF2D,            obj_yof2d_get,                 NULL)   \
    ROW(F, 10,  RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 11,  RSCACHE_OBJ_FIELD_STACKABLE,        obj_stackable_get,             NULL)   \
    ROW(F, 12,  RSCACHE_OBJ_FIELD_COST,             obj_cost_get,                  NULL)   \
    ROW(F, 13,  RSCACHE_OBJ_FIELD_WEARPOS,          obj_wearpos_u8_get,            NULL)   \
    ROW(F, 14,  RSCACHE_OBJ_FIELD_WEARPOS2,         obj_wearpos2_u8_get,           NULL)   \
    ROW(F, 15,  RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 16,  RSCACHE_OBJ_FIELD_MEMBERS,          obj_members_get,               NULL)   \
    ROW(F, 18,  RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 23,  RSCACHE_OBJ_FIELD_MANWEAR,          obj_manwear_varuint_get,       NULL)   \
    ROW(F, 24,  RSCACHE_OBJ_FIELD_MANWEAR2,         obj_manwear2_varuint_get,      NULL)   \
    ROW(F, 25,  RSCACHE_OBJ_FIELD_WOMANWEAR,        obj_womanwear_varuint_get,     NULL)   \
    ROW(F, 26,  RSCACHE_OBJ_FIELD_WOMANWEAR2,       obj_womanwear2_varuint_get,    NULL)   \
    ROW(F, 27,  RSCACHE_OBJ_FIELD_WEARPOS3,         obj_wearpos3_get,              NULL)   \
    ROW(F, 30,  RSCACHE_OBJ_FIELD_OP1,              obj_op_plain_get,              NULL)   \
    ROW(F, 31,  RSCACHE_OBJ_FIELD_OP2,              obj_op_plain_get,              NULL)   \
    ROW(F, 32,  RSCACHE_OBJ_FIELD_OP3,              obj_op_plain_get,              NULL)   \
    ROW(F, 33,  RSCACHE_OBJ_FIELD_OP4,              obj_op_plain_get,              NULL)   \
    ROW(F, 34,  RSCACHE_OBJ_FIELD_OP5,              obj_op_plain_get,              NULL)   \
    ROW(F, 35,  RSCACHE_OBJ_FIELD_IOP1,             obj_iop_get,                   NULL)   \
    ROW(F, 36,  RSCACHE_OBJ_FIELD_IOP2,             obj_iop_get,                   NULL)   \
    ROW(F, 37,  RSCACHE_OBJ_FIELD_IOP3,             obj_iop_get,                   NULL)   \
    ROW(F, 38,  RSCACHE_OBJ_FIELD_IOP4,             obj_iop_get,                   NULL)   \
    ROW(F, 39,  RSCACHE_OBJ_FIELD_IOP5,             obj_iop_get,                   NULL)   \
    ROW(F, 40,  RSCACHE_OBJ_FIELD_RECOL,            obj_recol_smart_get,           NULL)   \
    ROW(F, 41,  RSCACHE_OBJ_FIELD_RETEX,            obj_retex_smart_get,           NULL)   \
    ROW(F, 42,  RSCACHE_OP_NO_FIELD,                obj_skip_smart_byte_pairs_get, NULL)   \
    ROW(F, 43,  RSCACHE_OP_NO_FIELD,                obj_skip_i32_get,              NULL)   \
    ROW(F, 44,  RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 45,  RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 65,  RSCACHE_OBJ_FIELD_GE_TRADEABLE,     obj_ge_tradeable_get,          NULL)   \
    ROW(F, 69,  RSCACHE_OP_NO_FIELD,                obj_skip_i32_get,              NULL)   \
    ROW(F, 78,  RSCACHE_OBJ_FIELD_MANWEAR3,         obj_manwear3_varuint_get,      NULL)   \
    ROW(F, 79,  RSCACHE_OBJ_FIELD_WOMANWEAR3,       obj_womanwear3_varuint_get,    NULL)   \
    ROW(F, 90,  RSCACHE_OBJ_FIELD_MANHEAD,          obj_manhead_varuint_get,       NULL)   \
    ROW(F, 91,  RSCACHE_OBJ_FIELD_WOMANHEAD,        obj_womanhead_varuint_get,     NULL)   \
    ROW(F, 92,  RSCACHE_OBJ_FIELD_MANHEAD2,         obj_manhead2_varuint_get,      NULL)   \
    ROW(F, 93,  RSCACHE_OBJ_FIELD_WOMANHEAD2,       obj_womanhead2_varuint_get,    NULL)   \
    ROW(F, 94,  RSCACHE_OBJ_FIELD_CATEGORY,         obj_category_get,              NULL)   \
    ROW(F, 95,  RSCACHE_OBJ_FIELD_ZAN2D,            obj_zan2d_get,                 NULL)   \
    ROW(F, 96,  RSCACHE_OP_NO_FIELD,                obj_skip_u8_get,               NULL)   \
    ROW(F, 97,  RSCACHE_OBJ_FIELD_CERTLINK,         obj_certlink_get,              NULL)   \
    ROW(F, 98,  RSCACHE_OBJ_FIELD_CERTTEMPLATE,     obj_certtemplate_get,          NULL)   \
    ROW(F, 100, RSCACHE_OBJ_FIELD_COUNTOBJ1,        obj_countobj_get,              NULL)   \
    ROW(F, 101, RSCACHE_OBJ_FIELD_COUNTOBJ2,        obj_countobj_get,              NULL)   \
    ROW(F, 102, RSCACHE_OBJ_FIELD_COUNTOBJ3,        obj_countobj_get,              NULL)   \
    ROW(F, 103, RSCACHE_OBJ_FIELD_COUNTOBJ4,        obj_countobj_get,              NULL)   \
    ROW(F, 104, RSCACHE_OBJ_FIELD_COUNTOBJ5,        obj_countobj_get,              NULL)   \
    ROW(F, 105, RSCACHE_OBJ_FIELD_COUNTOBJ6,        obj_countobj_get,              NULL)   \
    ROW(F, 106, RSCACHE_OBJ_FIELD_COUNTOBJ7,        obj_countobj_get,              NULL)   \
    ROW(F, 107, RSCACHE_OBJ_FIELD_COUNTOBJ8,        obj_countobj_get,              NULL)   \
    ROW(F, 108, RSCACHE_OBJ_FIELD_COUNTOBJ9,        obj_countobj_get,              NULL)   \
    ROW(F, 109, RSCACHE_OBJ_FIELD_COUNTOBJ10,       obj_countobj_get,              NULL)   \
    ROW(F, 110, RSCACHE_OBJ_FIELD_RESIZEX,          obj_resize_x_get,              NULL)   \
    ROW(F, 111, RSCACHE_OBJ_FIELD_RESIZEY,          obj_resize_y_get,              NULL)   \
    ROW(F, 112, RSCACHE_OBJ_FIELD_RESIZEZ,          obj_resize_z_get,              NULL)   \
    ROW(F, 113, RSCACHE_OBJ_FIELD_AMBIENT,          obj_ambient_get,               NULL)   \
    ROW(F, 114, RSCACHE_OBJ_FIELD_CONTRAST,         obj_contrast_get,              NULL)   \
    ROW(F, 115, RSCACHE_OBJ_FIELD_TEAM,             obj_team_get,                  NULL)   \
    ROW(F, 121, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 122, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 125, RSCACHE_OP_NO_FIELD,                obj_skip_3u8_get,              NULL)   \
    ROW(F, 126, RSCACHE_OP_NO_FIELD,                obj_skip_3u8_get,              NULL)   \
    ROW(F, 127, RSCACHE_OP_NO_FIELD,                obj_skip_u8_u16_get,           NULL)   \
    ROW(F, 128, RSCACHE_OP_NO_FIELD,                obj_skip_u8_u16_get,           NULL)   \
    ROW(F, 129, RSCACHE_OP_NO_FIELD,                obj_skip_u8_u16_get,           NULL)   \
    ROW(F, 130, RSCACHE_OP_NO_FIELD,                obj_skip_u8_u16_get,           NULL)   \
    ROW(F, 132, RSCACHE_OP_NO_FIELD,                obj_skip_smart_u16s_get,       NULL)   \
    ROW(F, 134, RSCACHE_OBJ_FIELD_SHIFT_CLICK_DROP, obj_shift_click_drop_get,      NULL)   \
    ROW(F, 139, RSCACHE_OBJ_FIELD_BOUGHTLINK,       obj_boughtlink_get,            NULL)   \
    ROW(F, 140, RSCACHE_OBJ_FIELD_BOUGHTTEMPLATE,   obj_boughttemplate_get,        NULL)   \
    ROW(F, 142, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 143, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 144, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 145, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 146, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 150, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 151, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 152, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 153, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 154, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 156, RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 157, RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 161, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 162, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 163, RSCACHE_OP_NO_FIELD,                obj_skip_u16_get,              NULL)   \
    ROW(F, 164, RSCACHE_OP_NO_FIELD,                obj_skip_string_get,           NULL)   \
    ROW(F, 165, RSCACHE_OBJ_FIELD_STACKABLE,        obj_never_stackable_get,       NULL)   \
    ROW(F, 167, RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 168, RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 178, RSCACHE_OP_NO_FIELD,                obj_skip_none_get,             NULL)   \
    ROW(F, 181, RSCACHE_OP_NO_FIELD,                obj_skip_2i32_get,             NULL)   \
    ROW(F, 249, RSCACHE_OBJ_FIELD_PARAMS,           obj_params_get,                NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(obj_rs2_v3, OBJ_RS2_V3_ROWS)

const struct RSCache_OpForm obj_rs2_v3 = {
    .name = "obj_rs2_v3",
    RSCACHE_OP_FORM_ROWS(obj_rs2_v3),
    .record_size = sizeof(struct RSCache_Dat2ConfigObj),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigObj, present),
    .record_init = obj_init,
    .unknown = NULL,
    .finish = obj_finish_consumed,
    .encode_check = NULL,
};
