/*
 * overlay_rs2_v1: RS2 dat2 overlays (void's OverlayDecoder.kt). 1, 2, 5 and 7
 * as on OldSchool; 3 is a u16 texture (65535 = none) where OldSchool has a
 * bare flag -- the conflict that makes this a layout of its own; 6 is not a
 * code here. 8, 10, 12 payload-free flags; 9 scale (u16 << 2), 11 u8, 13
 * water colour, 14 water scale (u8 << 2), 15 secondary texture, 16 water
 * intensity. An unlisted code stops. Every code is written back, in this
 * order; the texture under the code (2 or 3) it came in. See flo_forms.h.
 */

#include "flo_forms.h"

#include <stddef.h>

// clang-format off
#define OVERLAY_RS2_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1,  RSCACHE_OVERLAY_FIELD_COLOUR,                overlay_colour_get,                overlay_colour_put)                \
    ROW(F, 2,  RSCACHE_OVERLAY_FIELD_TEXTURE,               overlay_rs2_texture_u8_get,        overlay_rs2_texture_u8_put)        \
    ROW(F, 3,  RSCACHE_OVERLAY_FIELD_TEXTURE,               overlay_rs2_texture_u16_get,       overlay_rs2_texture_u16_put)       \
    ROW(F, 5,  RSCACHE_OVERLAY_FIELD_SHOW_UNDERLAY,         overlay_show_underlay_get,         flo_flag_put)                      \
    ROW(F, 7,  RSCACHE_OVERLAY_FIELD_BLEND_COLOUR,          overlay_blend_colour_get,          overlay_blend_colour_put)          \
    ROW(F, 8,  RSCACHE_OVERLAY_FIELD_RS2_FLAG_8,            flo_flag_get,                      flo_flag_put)                      \
    ROW(F, 9,  RSCACHE_OVERLAY_FIELD_RS2_SCALE,             overlay_rs2_scale_get,             overlay_rs2_scale_put)             \
    ROW(F, 10, RSCACHE_OVERLAY_FIELD_RS2_FLAG_10,           flo_flag_get,                      flo_flag_put)                      \
    ROW(F, 11, RSCACHE_OVERLAY_FIELD_RS2_OPCODE_11,         overlay_rs2_opcode_11_get,         overlay_rs2_opcode_11_put)         \
    ROW(F, 12, RSCACHE_OVERLAY_FIELD_RS2_FLAG_12,           flo_flag_get,                      flo_flag_put)                      \
    ROW(F, 13, RSCACHE_OVERLAY_FIELD_RS2_WATER_COLOUR,      overlay_rs2_water_colour_get,      overlay_rs2_water_colour_put)      \
    ROW(F, 14, RSCACHE_OVERLAY_FIELD_RS2_WATER_SCALE,       overlay_rs2_water_scale_get,       overlay_rs2_water_scale_put)       \
    ROW(F, 15, RSCACHE_OVERLAY_FIELD_RS2_SECONDARY_TEXTURE, overlay_rs2_secondary_texture_get, overlay_rs2_secondary_texture_put) \
    ROW(F, 16, RSCACHE_OVERLAY_FIELD_RS2_WATER_INTENSITY,   overlay_rs2_water_intensity_get,   overlay_rs2_water_intensity_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(overlay_rs2_v1, OVERLAY_RS2_V1_ROWS)

const struct RSCache_OpForm overlay_rs2_v1 = {
    .name = "overlay_rs2_v1",
    RSCACHE_OP_FORM_ROWS(overlay_rs2_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigOverlay),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigOverlay, present),
    .record_init = overlay_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = overlay_rs2_encode_check,
};
