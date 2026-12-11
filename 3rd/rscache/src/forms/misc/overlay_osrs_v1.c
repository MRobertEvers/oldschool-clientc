/*
 * overlay_osrs_v1: OldSchool / dat1 overlays. 1 colour, 2 u8 texture, 3 a
 * bare flag, 5 clears hide_underlay, 6 a newline-terminated name, 7 the blend
 * colour. An unlisted code stops. Written in this order. See flo_forms.h.
 */

#include "flo_forms.h"

#include <stddef.h>

// clang-format off
#define OVERLAY_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1, RSCACHE_OVERLAY_FIELD_COLOUR,        overlay_colour_get,          overlay_colour_put)          \
    ROW(F, 2, RSCACHE_OVERLAY_FIELD_TEXTURE,       overlay_texture_u8_get,      overlay_texture_u8_put)      \
    ROW(F, 3, RSCACHE_OVERLAY_FIELD_FLOTYPE,       overlay_flotype_get,         flo_flag_put)                \
    ROW(F, 5, RSCACHE_OVERLAY_FIELD_SHOW_UNDERLAY, overlay_show_underlay_get,   flo_flag_put)                \
    ROW(F, 6, RSCACHE_OVERLAY_FIELD_FLOTYPE_NAME,  overlay_flotype_name_nl_get, overlay_flotype_name_nl_put) \
    ROW(F, 7, RSCACHE_OVERLAY_FIELD_BLEND_COLOUR,  overlay_blend_colour_get,    overlay_blend_colour_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(overlay_osrs_v1, OVERLAY_OSRS_V1_ROWS)

const struct RSCache_OpForm overlay_osrs_v1 = {
    .name = "overlay_osrs_v1",
    RSCACHE_OP_FORM_ROWS(overlay_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigOverlay),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigOverlay, present),
    .record_init = overlay_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = overlay_osrs_encode_check,
};
