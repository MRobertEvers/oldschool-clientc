/*
 * spotanim_osrs_wide_v1: spotanim_osrs_v2 with the anim (opcode 2) a four-byte
 * seq id, -1 none (docs/PACK_REVCONFIG.md, "Wide ids on the client"). Not a
 * Jagex layout: the forms of a wide set with `seq`, for decoding and encoding
 * alike (spotanim_osrs_v2's rows decode exactly as spotanim_osrs_v1's).
 */

#include "spotanim_forms.h"

#define SPOTANIM_OSRS_WIDE_V1_ROWS(F, ROW, PUT)                                                     \
    RSCACHE_OP_ROWS_REPLACE(SPOTANIM_OSRS_V2_ROWS, F, ROW, PUT, 2, spotanim_anim_i32_get,          \
                            spotanim_anim_i32_put)

RSCACHE_OP_FORM_TABLES(spotanim_osrs_wide_v1, SPOTANIM_OSRS_WIDE_V1_ROWS)

const struct RSCache_OpForm spotanim_osrs_wide_v1 = {
    .name = "spotanim_osrs_wide_v1",
    RSCACHE_OP_FORM_ROWS(spotanim_osrs_wide_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigSpotanim),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigSpotanim, present),
    .record_init = spotanim_init,
    .unknown = spotanim_unknown,
    .finish = spotanim_finish,
    .encode_check = NULL,
};
