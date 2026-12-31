/*
 * synth_mix_v2 — the rt4 `SynthSound.getSamples` mixer (rs2/dat1 377 and every
 * dat2 cache).
 *
 * The buffer starts at 0 and holds signed values; contributions **clamp** to
 * [-128, 127]. Once every tone is in, a finishing pass adds the 128 bias so the
 * caller sees the same u8 format as synth_mix_v1. The loop points go to the
 * mixer, so the output is always the natural length.
 */

#include "sound_slots.h"

#include <stddef.h>

static void
synth_mix_v2_add(
    uint8_t* pcm,
    const int32_t* tone_samples,
    int from,
    int to)
{
    for( int sample = from; sample < to; sample++ )
    {
        int mixed = (int8_t)pcm[sample] + (tone_samples[sample] >> 8);
        if( mixed < -128 )
            mixed = -128;
        else if( mixed > 127 )
            mixed = 127;
        pcm[sample] = (uint8_t)(int8_t)mixed;
    }
}

/* signed -> unsigned bias */
static void
synth_mix_v2_finish(
    uint8_t* pcm,
    int from,
    int to)
{
    for( int sample = from; sample < to; sample++ )
        pcm[sample] = (uint8_t)(pcm[sample] ^ 0x80);
}

static int
synth_mix_v2_reported_count(
    int sample_count,
    int loop_start,
    int loop_end,
    bool loop_valid)
{
    return sample_count;
}

const struct RSCache_SynthMixer RSCACHE_SYNTH_MIX_V2 = {
    .name = "synth_mix_v2",
    .silence = 0x00,
    .add = synth_mix_v2_add,
    .finish = synth_mix_v2_finish,
    .reported_count = synth_mix_v2_reported_count,
};
