/*
 * loc_osrs_wide_param_v2: loc_osrs_wide_v2 with 4-byte param keys (opcode 249; docs/PACK_REVCONFIG.md,
 * "Wide ids on the client"). Not a Jagex layout: the forms of a derived
 * revision whose wide set has `param` (src/revisions/tables/osrs243_wide.c),
 * which the server's bodies also use for every record. Every other opcode is
 * loc_osrs_wide_v2's, byte for byte: its rows, with 249's get and put replaced
 * (RSCACHE_OP_ROWS_REPLACE).
 */

#include "loc_forms.h"

#define LOC_OSRS_WIDE_PARAM_V2_ROWS(F, ROW, PUT)                                                                  \
    RSCACHE_OP_ROWS_REPLACE(LOC_OSRS_WIDE_V2_ROWS, F, ROW, PUT, 249, loc_params_u32_get, loc_params_u32_put)

RSCACHE_OP_FORM_TABLES(loc_osrs_wide_param_v2, LOC_OSRS_WIDE_PARAM_V2_ROWS)

extern const struct RSCache_OpForm loc_osrs_wide_param_v2;

static bool
loc_osrs_wide_param_v2_check(const void* record)
{
    return loc_encode_check(&loc_osrs_wide_param_v2, record);
}

const struct RSCache_OpForm loc_osrs_wide_param_v2 = {
    .name = "loc_osrs_wide_param_v2",
    RSCACHE_OP_FORM_ROWS(loc_osrs_wide_param_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigLoc),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigLoc, present),
    .record_init = loc_init,
    .unknown = loc_unknown_stop_logged,
    .finish = loc_finish_derived,
    .encode_check = loc_osrs_wide_param_v2_check,
};
