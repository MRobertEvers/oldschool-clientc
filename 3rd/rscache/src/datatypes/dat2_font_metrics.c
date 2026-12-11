#include "dat2_font_metrics.h"

#include "../rscache_rev.h"

#include <assert.h>

/* Both layouts are canonical forms (src/forms/gfx/font_metrics_v*.c). */

bool
RSCache_Dat2FontMetricsDecodeForm(
    const struct RSCache_FontMetricsForm* form,
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out)
{
    assert(form);
    return form->decode(data, data_size, out);
}

bool
RSCache_Dat2FontMetricsDecodeProfile(
    const struct RSCache* cache,
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out)
{
    const struct RSCache_FontMetricsForm* form = RSCache_ProfileRev(cache)->gfx.font_metrics;
    assert(form);
    return RSCache_Dat2FontMetricsDecodeForm(form, data, data_size, out);
}
