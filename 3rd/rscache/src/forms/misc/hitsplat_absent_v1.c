/*
 * hitsplat_absent_v1: a revision whose config group 32 is not a hitsplat
 * stream -- RS2 (group 32 is BAS there) and dat1. No row: the defaults, then
 * the first non-zero code ends the record unclaimed, exactly as the
 * pre-forms decoder without RSCACHE_CONFIG_HITSPLAT_DECODE_OSRS did. See
 * hitsplat_forms.h.
 */

#include "hitsplat_forms.h"

#include <stddef.h>

static const struct RSCache_OpRow hitsplat_absent_v1__rows[1] = { { 0 } };
static const uint8_t hitsplat_absent_v1__index[256] = { 0 };

const struct RSCache_OpForm hitsplat_absent_v1 = {
    .name = "hitsplat_absent_v1",
    .rows = hitsplat_absent_v1__rows,
    .row_count = 0,
    .index = hitsplat_absent_v1__index,
    .record_size = sizeof(struct RSCache_Dat2ConfigHitsplat),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigHitsplat, present),
    .record_init = hitsplat_osrs_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = NULL,
};
