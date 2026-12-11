/*
 * hitsplat_osrs_v1: the OldSchool hitsplat opcode set (config group 32).
 *
 * Widths were pinned by exact consumption plus plausibility over the corpus
 * (README, "The variable and inventory config kinds"); opcode 8 is a marker
 * byte and a string, 17/18 the multi-variant selector. An unlisted code stops
 * the record. Encode is one PUT row, first, replaying the record's own order (see
 * hitsplat_parts.c). See hitsplat_forms.h.
 */

#include "hitsplat_forms.h"

#include <stddef.h>

// clang-format off
#define HITSPLAT_OSRS_V1_ROWS(F, ROW, PUT) \
    PUT(F, 1,  RSCACHE_OP_NO_FIELD,                                              hitsplat_record_put) \
    ROW(F, 1,  RSCACHE_HITSPLAT_FIELD_FONT,          hitsplat_font_get,          NULL) \
    ROW(F, 2,  RSCACHE_HITSPLAT_FIELD_TEXT_COLOUR,   hitsplat_text_colour_get,   NULL) \
    ROW(F, 3,  RSCACHE_HITSPLAT_FIELD_ICON_SPRITE,   hitsplat_icon_sprite_get,   NULL) \
    ROW(F, 4,  RSCACHE_HITSPLAT_FIELD_LEFT_SPRITE,   hitsplat_left_sprite_get,   NULL) \
    ROW(F, 5,  RSCACHE_HITSPLAT_FIELD_SPRITE,        hitsplat_sprite_get,        NULL) \
    ROW(F, 6,  RSCACHE_HITSPLAT_FIELD_RIGHT_SPRITE,  hitsplat_right_sprite_get,  NULL) \
    ROW(F, 7,  RSCACHE_HITSPLAT_FIELD_DRIFT_X,       hitsplat_drift_x_get,       NULL) \
    ROW(F, 8,  RSCACHE_HITSPLAT_FIELD_TEXT,          hitsplat_text_get,          NULL) \
    ROW(F, 9,  RSCACHE_HITSPLAT_FIELD_DURATION,      hitsplat_duration_get,      NULL) \
    ROW(F, 10, RSCACHE_HITSPLAT_FIELD_DRIFT_UP,      hitsplat_drift_up_get,      NULL) \
    ROW(F, 11, RSCACHE_HITSPLAT_FIELD_FADE_FLAG,     hitsplat_fade_flag_get,     NULL) \
    ROW(F, 12, RSCACHE_HITSPLAT_FIELD_SLOT_POLICY,   hitsplat_slot_policy_get,   NULL) \
    ROW(F, 13, RSCACHE_HITSPLAT_FIELD_TEXT_OFFSET_Y, hitsplat_text_offset_y_get, NULL) \
    ROW(F, 14, RSCACHE_HITSPLAT_FIELD_FADE_AFTER,    hitsplat_fade_after_get,    NULL) \
    ROW(F, 17, RSCACHE_OP_NO_FIELD,                  hitsplat_variants_get,      NULL) \
    ROW(F, 18, RSCACHE_OP_NO_FIELD,                  hitsplat_variants_get,      NULL)
// clang-format on
RSCACHE_OP_FORM_TABLES(hitsplat_osrs_v1, HITSPLAT_OSRS_V1_ROWS)

const struct RSCache_OpForm hitsplat_osrs_v1 = {
    .name = "hitsplat_osrs_v1",
    RSCACHE_OP_FORM_ROWS(hitsplat_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigHitsplat),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigHitsplat, present),
    .record_init = hitsplat_osrs_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = hitsplat_encode_check,
};
