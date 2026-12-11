/*
 * obj_osrs_wide_param_v3: obj_osrs_wide_v3 with 4-byte param keys (opcode 249; docs/PACK_REVCONFIG.md,
 * "Wide ids on the client"). Not a Jagex layout: the forms of a derived
 * revision whose wide set has `param` (src/revisions/tables/osrs243_wide.c),
 * which the server's bodies also use for every record. Every other opcode is
 * obj_osrs_wide_v3's, byte for byte: its rows, with 249's get and put replaced
 * (RSCACHE_OP_ROWS_REPLACE).
 */

#include "obj_forms.h"

#define OBJ_OSRS_WIDE_PARAM_V3_ROWS(F, ROW, PUT)                                                                  \
    RSCACHE_OP_ROWS_REPLACE(OBJ_OSRS_WIDE_V3_ROWS, F, ROW, PUT, 249, obj_params_u32_get, obj_params_u32_put)

RSCACHE_OP_FORM_TABLES(obj_osrs_wide_param_v3, OBJ_OSRS_WIDE_PARAM_V3_ROWS)

const struct RSCache_OpForm obj_osrs_wide_param_v3 = {
    .name = "obj_osrs_wide_param_v3",
    RSCACHE_OP_FORM_ROWS(obj_osrs_wide_param_v3),
    .record_size = sizeof(struct RSCache_Dat2ConfigObj),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigObj, present),
    .record_init = obj_init,
    .unknown = NULL,
    .finish = obj_finish_consumed,
    .encode_check = obj_osrs_wide_param_v3_encode_check,
};
