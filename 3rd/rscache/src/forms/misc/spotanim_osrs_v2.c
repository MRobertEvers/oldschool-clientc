/*
 * spotanim_osrs_v2: the OldSchool spotanim opcode set as v1; from
 * OldSchool 237 a record built by hand writes its model with opcode 3. See spotanim_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "spotanim_forms.h"

#include <stddef.h>

// clang-format off
#define SPOTANIM_OSRS_V2_ROWS(F, ROW, PUT) \
    ROW(F, 1,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_u16_get, spotanim_model_i32_put) \
    ROW(F, 2,  RSCACHE_SPOTANIM_FIELD_ANIM,      spotanim_anim_u16_get,  spotanim_anim_put) \
    ROW(F, 3,  RSCACHE_SPOTANIM_FIELD_MODEL,     spotanim_model_i32_get, NULL) \
    ROW(F, 4,  RSCACHE_SPOTANIM_FIELD_RESIZEH,   spotanim_resizeh_get,   spotanim_resizeh_put) \
    ROW(F, 5,  RSCACHE_SPOTANIM_FIELD_RESIZEV,   spotanim_resizev_get,   spotanim_resizev_put) \
    ROW(F, 6,  RSCACHE_SPOTANIM_FIELD_ANGLE,     spotanim_angle_get,     spotanim_angle_put) \
    ROW(F, 7,  RSCACHE_SPOTANIM_FIELD_AMBIENT,   spotanim_ambient_get,   spotanim_ambient_put) \
    ROW(F, 8,  RSCACHE_SPOTANIM_FIELD_CONTRAST,  spotanim_contrast_get,  spotanim_contrast_put) \
    ROW(F, 9,  RSCACHE_SPOTANIM_FIELD_NAME,      spotanim_name_get,      spotanim_name_put) \
    ROW(F, 10, RSCACHE_SPOTANIM_FIELD_UNKNOWN10, spotanim_unknown10_get, spotanim_unknown10_put) \
    ROW(F, 40, RSCACHE_SPOTANIM_FIELD_RECOL,     spotanim_recol_get,     spotanim_recol_put) \
    ROW(F, 41, RSCACHE_SPOTANIM_FIELD_RETEX,     spotanim_retex_get,     spotanim_retex_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(spotanim_osrs_v2, SPOTANIM_OSRS_V2_ROWS)

const struct RSCache_OpForm spotanim_osrs_v2 = {
    .name = "spotanim_osrs_v2",
    RSCACHE_OP_FORM_ROWS(spotanim_osrs_v2),
    .record_size = sizeof(struct RSCache_Dat2ConfigSpotanim),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigSpotanim, present),
    .record_init = spotanim_init,
    .unknown = spotanim_unknown,
    .finish = spotanim_finish,
    .encode_check = NULL,
};
