/*
 * synth_v1 — the tone record without a filter.
 *
 * rs2/dat1 up to 254 (cache254, cache254.lostcity, rs254_zuk, rs254_steeltitan:
 * every sounds.dat consumes exactly with this layout; parsing a filter instead
 * desyncs on the second record). A tone is the shared body (synth_parts.c) and
 * nothing after it.
 */

#include "synth_parts.h"

static bool
synth_v1_tone_get(
    struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    synth_tone_body_get(tone, buffer);
    return !RSCache_BufferShortRead(buffer);
}

static void
synth_v1_tone_put(
    const struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    synth_tone_body_put(tone, buffer);
}

const struct RSCache_SynthForm RSCACHE_SYNTH_V1 = {
    .name = "synth_v1",
    .tone_get = synth_v1_tone_get,
    .tone_put = synth_v1_tone_put,
};
