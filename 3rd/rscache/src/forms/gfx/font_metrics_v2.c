/*
 * font_metrics_v2 — the RS2 dat2 fonts-table metrics blob, 263 bytes: two
 * reserved bytes (0 in every observed group), advance[0..255] at 2, ascent at
 * 258, then four trailing vertical-metric bytes the client uses and this
 * library does not; both runs are kept as stored, so the blob writes back.
 */

static bool
font_metrics_v2_decode(
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out)
{
    if( !font_metrics_get(data, data_size, 2, 258, RSCACHE_DAT2_FONT_METRICS_V2_SIZE, out) )
        return false;
    memcpy(out->rs2_reserved, data, 2);
    memcpy(out->rs2_vertical, data + 259, 4);
    return true;
}

static uint32_t
font_metrics_v2_encode(
    const struct RSCache_Dat2FontMetrics* metrics,
    uint8_t* out)
{
    if( !font_metrics_fits(metrics) )
        return 0;
    memcpy(out, metrics->rs2_reserved, 2);
    font_metrics_put(metrics, 2, 258, out);
    memcpy(out + 259, metrics->rs2_vertical, 4);
    return RSCACHE_DAT2_FONT_METRICS_V2_SIZE;
}

const struct RSCache_FontMetricsForm RSCACHE_FONT_METRICS_V2 = {
    .name = "font_metrics_v2",
    .decode = font_metrics_v2_decode,
    .encode = font_metrics_v2_encode,
};
