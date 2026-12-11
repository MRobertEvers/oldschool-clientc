/*
 * underlay_rs2_v1: RS2 dat2 underlays (void's UnderlayDecoder.kt): 1 colour,
 * 2 a u16 texture (65535 = none), 3 a u16 scale (stored << 2), 4 and 5
 * payload-free flags. An unlisted code stops. Every code is written back, in
 * this order. See flo_forms.h.
 */

#include "flo_forms.h"

#include <stddef.h>

// clang-format off
#define UNDERLAY_RS2_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1, RSCACHE_UNDERLAY_FIELD_COLOUR,      underlay_colour_get,      underlay_colour_put)      \
    ROW(F, 2, RSCACHE_UNDERLAY_FIELD_RS2_TEXTURE, underlay_rs2_texture_get, underlay_rs2_texture_put) \
    ROW(F, 3, RSCACHE_UNDERLAY_FIELD_RS2_SCALE,   underlay_rs2_scale_get,   underlay_rs2_scale_put)   \
    ROW(F, 4, RSCACHE_UNDERLAY_FIELD_RS2_FLAG_4,  flo_flag_get,             flo_flag_put)             \
    ROW(F, 5, RSCACHE_UNDERLAY_FIELD_RS2_FLAG_5,  flo_flag_get,             flo_flag_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(underlay_rs2_v1, UNDERLAY_RS2_V1_ROWS)

const struct RSCache_OpForm underlay_rs2_v1 = {
    .name = "underlay_rs2_v1",
    RSCACHE_OP_FORM_ROWS(underlay_rs2_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigUnderlay),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigUnderlay, present),
    .record_init = underlay_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = underlay_rs2_encode_check,
};
