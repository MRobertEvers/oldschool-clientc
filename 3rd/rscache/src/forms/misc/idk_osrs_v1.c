/*
 * idk_osrs_v1: identkit model ids written as u16 (2 / 60+i), falling back to
 * i32 (5 / 70+i) for a value a u16 cannot hold. Every dat2 revision before
 * OldSchool 237, RS2 included. Decodes both widths. See idk_forms.h.
 */

#include "idk_forms.h"

#include <stddef.h>

// clang-format off
#define IDK_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 3,  RSCACHE_IDK_FIELD_NOT_SELECTABLE, idk_not_selectable_get, idk_flag_put) \
    ROW(F, 1,  RSCACHE_IDK_FIELD_BODY_PART,      idk_body_part_get,      idk_body_part_put) \
    ROW(F, 40, RSCACHE_IDK_FIELD_RECOLOURS,      idk_recolours_get,      idk_recolours_put) \
    ROW(F, 41, RSCACHE_IDK_FIELD_RETEXTURES,     idk_retextures_get,     idk_retextures_put) \
    ROW(F, 60, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 0, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 70, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 0, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 61, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 1, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 71, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 1, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 62, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 2, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 72, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 2, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 63, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 3, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 73, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 3, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 64, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 4, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 74, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 4, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 65, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 5, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 75, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 5, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 66, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 6, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 76, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 6, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 67, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 7, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 77, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 7, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 68, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 8, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 78, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 8, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 69, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 9, idk_if_model_u16_get, idk_if_model_u16_put) \
    ROW(F, 79, RSCACHE_IDK_FIELD_IF_MODEL_FIRST + 9, idk_if_model_i32_get, idk_if_model_wide_if_needed_put) \
    ROW(F, 2,  RSCACHE_IDK_FIELD_MODELS,         idk_models_get,         idk_models_u16_put) \
    ROW(F, 5,  RSCACHE_IDK_FIELD_MODELS,         idk_models_get,         idk_models_wide_if_needed_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(idk_osrs_v1, IDK_OSRS_V1_ROWS)

const struct RSCache_OpForm idk_osrs_v1 = {
    .name = "idk_osrs_v1",
    RSCACHE_OP_FORM_ROWS(idk_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigIdk),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigIdk, present),
    .record_init = idk_osrs_init,
    .unknown = NULL,
    .finish = idk_finish_consumed,
    .encode_check = NULL,
};
