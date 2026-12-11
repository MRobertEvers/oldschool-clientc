/*
 * spotanim_rs2_v1: RS2 727 spotanims -- model and anim are BigSmarts,
 * 9 and 11..16 terrain conformance. Decode only: nothing writes RS2 spotanims
 * (an RS2 revision table names spotanim_osrs_v2 to encode, as before). See spotanim_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "spotanim_forms.h"

#include <stddef.h>

// clang-format off
#define SPOTANIM_RS2_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_bigsmart_get, NULL) \
    ROW(F, 2,  RSCACHE_SPOTANIM_FIELD_ANIM,      spotanim_anim_bigsmart_get,  NULL) \
    ROW(F, 3,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_i32_get,      NULL) \
    ROW(F, 4,  RSCACHE_SPOTANIM_FIELD_RESIZEH,   spotanim_resizeh_get,        NULL) \
    ROW(F, 5,  RSCACHE_SPOTANIM_FIELD_RESIZEV,   spotanim_resizev_get,        NULL) \
    ROW(F, 6,  RSCACHE_SPOTANIM_FIELD_ANGLE,     spotanim_angle_get,          NULL) \
    ROW(F, 7,  RSCACHE_SPOTANIM_FIELD_AMBIENT,   spotanim_ambient_get,        NULL) \
    ROW(F, 8,  RSCACHE_SPOTANIM_FIELD_CONTRAST,  spotanim_contrast_get,       NULL) \
    ROW(F, 9,  RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 10, RSCACHE_SPOTANIM_FIELD_UNKNOWN10, spotanim_unknown10_get,      NULL) \
    ROW(F, 11, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 12, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 13, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 14, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 15, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 16, RSCACHE_SPOTANIM_FIELD_TERRAIN,   spotanim_terrain_get,        NULL) \
    ROW(F, 40, RSCACHE_SPOTANIM_FIELD_RECOL,     spotanim_recol_get,          NULL) \
    ROW(F, 41, RSCACHE_SPOTANIM_FIELD_RETEX,     spotanim_retex_get,          NULL)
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
    .encode_check = NULL,
};
