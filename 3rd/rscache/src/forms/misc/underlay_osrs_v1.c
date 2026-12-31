/*
 * underlay_osrs_v1: an underlay is one colour (1). Any other code is skipped
 * as payload-free, as the pre-forms decoder did. OldSchool and dat1. See
 * flo_forms.h.
 */

#include "flo_forms.h"

#include <stddef.h>

// clang-format off
#define UNDERLAY_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1, RSCACHE_UNDERLAY_FIELD_COLOUR, underlay_colour_get, underlay_colour_put)
// clang-format on
RSCACHE_OP_FORM_TABLES(underlay_osrs_v1, UNDERLAY_OSRS_V1_ROWS)

const struct RSCache_OpForm underlay_osrs_v1 = {
    .name = "underlay_osrs_v1",
    RSCACHE_OP_FORM_ROWS(underlay_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigUnderlay),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigUnderlay, present),
    .record_init = underlay_init,
    .unknown = underlay_unknown_skip,
    .finish = NULL,
    .encode_check = NULL,
};
