/*
 * synth_mix_v1 — the Client-TS `Wave.generate` / Client3 `wave.c` mixer
 * (rs2/dat1 up to 289).
 *
 * The buffer starts at 128 (silence, u8 biased) and tone contributions are
 * added in **wrapping** 8-bit arithmetic, as Client-TS's Uint8Array += does. A
 * sum loud enough to overflow wraps, which is audible, and reproducing it is
 * what makes these effects sound like the 2004 client. The buffer is already
 * the output format: no finishing pass.
 */

#include "sound_slots.h"

static void
synth_mix_v1_add(
    uint8_t* pcm,
    const int32_t* tone_samples,
    int from,
    int to)
{
    for( int sample = from; sample < to; sample++ )
        pcm[sample] = (uint8_t)(pcm[sample] + (uint8_t)(tone_samples[sample] >> 8));
}

/*
 * The output is not always the natural length.
 *
 * Its length is `sampleCount + span * (loopCount - 1)`, and an unusable loop
 * range forces loopCount to 0 — which leaves `sampleCount - span`. So an
 * effect whose loop end runs past its own duration comes out *shorter* than
 * its tones (id 221 in cache254.lostcity loses 200ms of tail), and one whose
 * loop bounds are reversed comes out *longer*, padded with silence (id 383
 * gains 1.2s). Both are what the client plays, so both are reproduced: nine
 * of the 696 effects in that cache depend on it.
 */
static int
synth_mix_v1_reported_count(
    int sample_count,
    int loop_start,
    int loop_end,
    bool loop_valid)
{
    if( loop_valid )
        return sample_count;
    return sample_count - (loop_end - loop_start);
}

const struct RSCache_SynthMixer RSCACHE_SYNTH_MIX_V1 = {
    .name = "synth_mix_v1",
    .silence = 0x80,
    .add = synth_mix_v1_add,
    .finish = NULL,
    .reported_count = synth_mix_v1_reported_count,
};
