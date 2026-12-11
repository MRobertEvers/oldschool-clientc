/*
 * font_metrics_v2 — the RS2 dat2 fonts-table metrics blob, 263 bytes: two
 * reserved bytes (0 in every observed group), advance[0..255] at 2, ascent at
 * 258, then four trailing vertical-metric bytes the client uses and this
 * library does not.
 */

static bool
font_metrics_v2_decode(
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out)
{
    return font_metrics_get(data, data_size, 2, 258, RSCACHE_DAT2_FONT_METRICS_V2_SIZE, out);
}

const struct RSCache_FontMetricsForm RSCACHE_FONT_METRICS_V2 = {
    .name = "font_metrics_v2",
    .decode = font_metrics_v2_decode,
};
