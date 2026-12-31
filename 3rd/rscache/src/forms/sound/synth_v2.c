/*
 * synth_v2 — the tone record with a trailing resonant filter and its sweep
 * envelope.
 *
 * rs2/dat1 289 (LostCity 289's sounds.dat: all 975 records consume exactly
 * with it, none without), rs2/dat1 377, and every dat2 cache measured (osrs
 * 184/230/239, rs2 634/643). A tone is the shared body (synth_parts.c), then
 * the filter.
 */

#include "synth_parts.h"

static bool
synth_v2_tone_get(
    struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    synth_tone_body_get(tone, buffer);
    synth_filter_get(&tone->filter, buffer);
    tone->has_filter = true;
    return !RSCache_BufferShortRead(buffer);
}

static void
synth_v2_tone_put(
    const struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    synth_tone_body_put(tone, buffer);
    synth_filter_put(&tone->filter, buffer);
}

const struct RSCache_SynthForm RSCACHE_SYNTH_V2 = {
    .name = "synth_v2",
    .tone_get = synth_v2_tone_get,
    .tone_put = synth_v2_tone_put,
};
