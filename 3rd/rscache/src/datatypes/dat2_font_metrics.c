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

uint32_t
RSCache_Dat2FontMetricsEncodeForm(
    const struct RSCache_FontMetricsForm* form,
    const struct RSCache_Dat2FontMetrics* metrics,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(form);
    assert(metrics);
    assert(out);
    assert(out_capacity >= RSCACHE_DAT2_FONT_METRICS_V2_SIZE);
    return form->encode(metrics, out);
}

uint32_t
RSCache_Dat2FontMetricsEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2FontMetrics* metrics,
    uint8_t* out,
    uint32_t out_capacity)
{
    const struct RSCache_FontMetricsForm* form = RSCache_ProfileRev(cache)->gfx.font_metrics;
    assert(form);
    return RSCache_Dat2FontMetricsEncodeForm(form, metrics, out, out_capacity);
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
