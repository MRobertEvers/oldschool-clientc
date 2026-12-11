/*
 * font_metrics_v1 — the OldSchool (and dat1-identity) fonts-table metrics
 * blob, 257 bytes: advance[0..255], ascent at 256. Glyph bitmaps are the
 * sprite pack with the same id.
 */

static bool
font_metrics_v1_decode(
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out)
{
    return font_metrics_get(data, data_size, 0, 256, RSCACHE_DAT2_FONT_METRICS_V1_SIZE, out);
}

const struct RSCache_FontMetricsForm RSCACHE_FONT_METRICS_V1 = {
    .name = "font_metrics_v1",
    .decode = font_metrics_v1_decode,
};
