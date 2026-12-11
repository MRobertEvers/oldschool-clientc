/*
 * spotanim_rs2_v1: RS2 727 spotanims -- model and anim are BigSmarts,
 * 9 and 11..16 terrain conformance. Encodes too (S2): the rs727 table names it
 * for misc.spotanim_encode; a decoded record re-encodes its model and terrain
 * in the opcodes they came in, and a record with a name (no RS2 opcode) or a
 * terrain state no opcode states is refused. See spotanim_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "spotanim_forms.h"

#include <stddef.h>

// clang-format off
#define SPOTANIM_RS2_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_bigsmart_get, spotanim_model_bigsmart_put) \
    ROW(F, 2,  RSCACHE_SPOTANIM_FIELD_ANIM,      spotanim_anim_bigsmart_get,  spotanim_anim_bigsmart_put) \
    ROW(F, 3,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_i32_get,      NULL) \
    ROW(F, 4,  RSCACHE_SPOTANIM_FIELD_RESIZEH,   spotanim_resizeh_get,        spotanim_resizeh_put) \
    ROW(F, 5,  RSCACHE_SPOTANIM_FIELD_RESIZEV,   spotanim_resizev_get,        spotanim_resizev_put) \
    ROW(F, 6,  RSCACHE_SPOTANIM_FIELD_ANGLE,     spotanim_angle_get,          spotanim_angle_put) \
    ROW(F, 7,  RSCACHE_SPOTANIM_FIELD_AMBIENT,   spotanim_ambient_get,        spotanim_ambient_put) \
    ROW(F, 8,  RSCACHE_SPOTANIM_FIELD_CONTRAST,  spotanim_contrast_get,       spotanim_contrast_put) \
    ROW(F, 9,  RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        spotanim_terrain_put) \
    ROW(F, 10, RSCACHE_SPOTANIM_FIELD_UNKNOWN10, spotanim_unknown10_get,      spotanim_unknown10_put) \
    ROW(F, 11, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 12, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 13, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 14, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 15, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 16, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 40, RSCACHE_SPOTANIM_FIELD_RECOL,     spotanim_recol_get,          spotanim_recol_put) \
    ROW(F, 41, RSCACHE_SPOTANIM_FIELD_RETEX,     spotanim_retex_get,          spotanim_retex_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(spotanim_rs2_v1, SPOTANIM_RS2_V1_ROWS)

const struct RSCache_OpForm spotanim_rs2_v1 = {
    .name = "spotanim_rs2_v1",
    RSCACHE_OP_FORM_ROWS(spotanim_rs2_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigSpotanim),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigSpotanim, present),
    .record_init = spotanim_init,
    .unknown = spotanim_unknown,
    .finish = spotanim_finish,
    .encode_check = spotanim_rs2_encode_check,
};
