#ifndef RSCACHE_DATATYPES_DAT2_FONT_METRICS_H
#define RSCACHE_DATATYPES_DAT2_FONT_METRICS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Dat2 fonts-table metrics blob. Glyph bitmaps live in the sprites table at
 * the same archive id; this is only the per-codepoint advance table and ascent.
 *
 * Layouts are canonical forms (src/forms/gfx/gfx_forms.h); a cache's revision
 * table names its form (`rev->gfx.font_metrics`):
 *
 *   font_metrics_v1 — OldSchool: 257 bytes. advance[0..255], ascent at 256.
 *   font_metrics_v2 — RS2 dat2 (634, 643): 263 bytes. 2 reserved bytes (0 in
 *        every observed group), advance at 2..257, ascent at 258, then 4
 *        trailing vertical-metric bytes the client uses and we do not (kept
 *        so the blob can be written back).
 *
 * Bytes past the layout's size are not read.
 */
#define RSCACHE_DAT2_FONT_METRICS_V1_SIZE 257
#define RSCACHE_DAT2_FONT_METRICS_V2_SIZE 263

struct RSCache_Dat2FontMetrics
{
    int advance[256];
    int ascent;
    /** font_metrics_v2 only (zero from v1): the two reserved lead-in bytes
     *  and the four trailing vertical-metric bytes, as stored. */
    uint8_t rs2_reserved[2];
    uint8_t rs2_vertical[4];
};

struct RSCache;
struct RSCache_FontMetricsForm;

/**
 * Decode with a named form (&RSCACHE_FONT_METRICS_V1 / _V2).
 * Returns false when the blob is too short for that form (expected miss).
 */
bool
RSCache_Dat2FontMetricsDecodeForm(
    const struct RSCache_FontMetricsForm* form,
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out);

/** Decode with the form the profile's revision table names. */
bool
RSCache_Dat2FontMetricsDecodeProfile(
    const struct RSCache* cache,
    const uint8_t* data,
    int data_size,
    struct RSCache_Dat2FontMetrics* out);

/**
 * Write `metrics` in the named form's layout (the exact inverse of its
 * decode). Returns the layout's size, or 0 for an advance or the ascent
 * outside 0..255 (a byte cannot carry it). `out_capacity` is at least
 * RSCACHE_DAT2_FONT_METRICS_V2_SIZE.
 */
uint32_t
RSCache_Dat2FontMetricsEncodeForm(
    const struct RSCache_FontMetricsForm* form,
    const struct RSCache_Dat2FontMetrics* metrics,
    uint8_t* out,
    uint32_t out_capacity);

/** Encode with the form the profile's revision table names. */
uint32_t
RSCache_Dat2FontMetricsEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2FontMetrics* metrics,
    uint8_t* out,
    uint32_t out_capacity);

#endif
