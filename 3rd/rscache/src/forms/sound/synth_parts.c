/*
 * Shared parts of the synth record forms (synth_parts.h).
 */

#include "synth_parts.h"

#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

/* --- get ----------------------------------------------------------------- */

static void
synth_envelope_stages_get(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    /* A u8 count: at most 255 stages, so a garbage count cannot ask for more
     * than ~2 KB before the caller sees the latch. */
    envelope->stage_count = g1(buffer);
    if( envelope->stage_count <= 0 )
        return;
    envelope->times = RSCACHE_MALLOC((size_t)envelope->stage_count * sizeof(int));
    assert(envelope->times);
    envelope->levels = RSCACHE_MALLOC((size_t)envelope->stage_count * sizeof(int));
    assert(envelope->levels);
    for( int i = 0; i < envelope->stage_count; i++ )
    {
        envelope->times[i] = g2_12(buffer);
        envelope->levels[i] = g2_12(buffer);
    }
}

static void
synth_envelope_get(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    memset(envelope, 0, sizeof(*envelope));
    envelope->form = g1(buffer);
    envelope->start = g4_1234(buffer);
    envelope->end = g4_1234(buffer);
    synth_envelope_stages_get(envelope, buffer);
}

/*
 * The wire marks absence with a single zero byte (a present envelope starts
 * with a non-zero form), which the reference consumes; a present one is
 * rewound over and decoded. A short read of the marker reads 0 and latches,
 * so a truncated pair reads as absent and the record fails at its end.
 */
static void
synth_optional_pair_get(
    struct RSCache_SoundEnvelope* first,
    struct RSCache_SoundEnvelope* second,
    bool* out_present,
    struct RSCache_Buffer* buffer)
{
    *out_present = false;
    if( g1(buffer) == 0 )
        return;
    buffer->position--;
    synth_envelope_get(first, buffer);
    synth_envelope_get(second, buffer);
    *out_present = true;
}

static void
synth_tone_body_get(
    struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    memset(tone, 0, sizeof(*tone));
    tone->reverb_volume = 100;
    tone->length = 500;

    synth_envelope_get(&tone->frequency_base, buffer);
    synth_envelope_get(&tone->amplitude_base, buffer);
    synth_optional_pair_get(
        &tone->frequency_mod_rate, &tone->frequency_mod_range, &tone->has_frequency_mod, buffer);
    synth_optional_pair_get(
        &tone->amplitude_mod_rate, &tone->amplitude_mod_range, &tone->has_amplitude_mod, buffer);
    synth_optional_pair_get(&tone->release, &tone->attack, &tone->has_gate, buffer);

    /* Breaks on a zero volume; a short read reads 0, so it breaks there too. */
    for( int harmonic = 0; harmonic < RSCACHE_SOUND_HARMONICS; harmonic++ )
    {
        int volume = gsmart1or2(buffer);
        if( volume == 0 )
            break;
        tone->harmonic_volume[harmonic] = volume;
        tone->harmonic_semitone[harmonic] = gsmart1or2s(buffer);
        tone->harmonic_delay[harmonic] = gsmart1or2(buffer);
        tone->harmonic_count = harmonic + 1;
    }

    tone->reverb_delay = gsmart1or2(buffer);
    tone->reverb_volume = gsmart1or2(buffer);
    tone->length = g2_12(buffer);
    tone->start = g2_12(buffer);
}

static void
synth_filter_get(
    struct RSCache_SoundFilter* filter,
    struct RSCache_Buffer* buffer)
{
    int packed;
    int declared[2];

    memset(filter, 0, sizeof(*filter));
    packed = g1(buffer);
    declared[0] = packed >> 4;
    declared[1] = packed & 0xF;
    filter->pairs[0] = declared[0] > RSCACHE_SOUND_FILTER_PAIRS ? RSCACHE_SOUND_FILTER_PAIRS
                                                               : declared[0];
    filter->pairs[1] = declared[1] > RSCACHE_SOUND_FILTER_PAIRS ? RSCACHE_SOUND_FILTER_PAIRS
                                                               : declared[1];
    filter->pairs_dropped = (declared[0] - filter->pairs[0]) + (declared[1] - filter->pairs[1]);
    /* No pairs at all: the reference returns before reading anything else. */
    if( packed == 0 )
        return;

    filter->inverse_gain[0] = g2_12(buffer);
    filter->inverse_gain[1] = g2_12(buffer);
    filter->migrated = g1(buffer);

    /* `declared` is a nibble: at most 15 pairs a direction are read; pairs
     * past RSCACHE_SOUND_FILTER_PAIRS are consumed and dropped. */
    for( int dir = 0; dir < 2; dir++ )
    {
        for( int pair = 0; pair < declared[dir]; pair++ )
        {
            int octave = g2_12(buffer);
            int gain = g2_12(buffer);
            if( pair < RSCACHE_SOUND_FILTER_PAIRS )
            {
                filter->octaves[dir][0][pair] = octave;
                filter->gain[dir][0][pair] = gain;
            }
        }
    }
    for( int dir = 0; dir < 2; dir++ )
    {
        for( int pair = 0; pair < declared[dir]; pair++ )
        {
            bool distinct = (filter->migrated & ((1 << (dir * 4)) << pair)) != 0;
            int octave;
            int gain;
            if( distinct )
            {
                octave = g2_12(buffer);
                gain = g2_12(buffer);
            }
            else if( pair < RSCACHE_SOUND_FILTER_PAIRS )
            {
                octave = filter->octaves[dir][0][pair];
                gain = filter->gain[dir][0][pair];
            }
            else
            {
                continue;
            }
            if( pair < RSCACHE_SOUND_FILTER_PAIRS )
            {
                filter->octaves[dir][1][pair] = octave;
                filter->gain[dir][1][pair] = gain;
            }
        }
    }

    if( filter->migrated != 0 || filter->inverse_gain[1] != filter->inverse_gain[0] )
    {
        synth_envelope_stages_get(&filter->envelope, buffer);
        filter->has_envelope = true;
        return;
    }

    /* Nothing on the wire: the reference's filter envelope keeps the values its
     * constructor set — a two-stage 0..65535 ramp — and the render sweeps the
     * filter across it anyway. Leaving it empty would freeze the sweep at zero.
     * Encode writes no stage list for this case, so the round trip is unaffected. */
    filter->envelope.stage_count = 2;
    filter->envelope.times = RSCACHE_MALLOC(2 * sizeof(int));
    assert(filter->envelope.times);
    filter->envelope.levels = RSCACHE_MALLOC(2 * sizeof(int));
    assert(filter->envelope.levels);
    filter->envelope.times[0] = 0;
    filter->envelope.times[1] = 65535;
    filter->envelope.levels[0] = 0;
    filter->envelope.levels[1] = 65535;
}

static bool
synth_effect_get(
    const struct RSCache_SynthForm* form,
    struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer)
{
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        /* A 0 byte is an absent tone; a short read reads 0 and latches. */
        if( g1(buffer) == 0 )
            continue;
        buffer->position--;
        effect->tones[slot] = RSCACHE_MALLOC(sizeof(struct RSCache_SoundTone));
        assert(effect->tones[slot]);
        /* Stop at the first short tone rather than reading garbage on. */
        if( !form->tone_get(effect->tones[slot], buffer) )
            return false;
    }
    effect->loop_begin = g2_12(buffer);
    effect->loop_end = g2_12(buffer);
    return !RSCache_BufferShortRead(buffer);
}

/* --- put ----------------------------------------------------------------- */

static void
synth_envelope_stages_put(
    const struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    p1(buffer, envelope->stage_count);
    for( int i = 0; i < envelope->stage_count; i++ )
    {
        p2_12(buffer, envelope->times[i]);
        p2_12(buffer, envelope->levels[i]);
    }
}

static void
synth_envelope_put(
    const struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    p1(buffer, envelope->form);
    p4_1234(buffer, envelope->start);
    p4_1234(buffer, envelope->end);
    synth_envelope_stages_put(envelope, buffer);
}

static void
synth_optional_pair_put(
    const struct RSCache_SoundEnvelope* first,
    const struct RSCache_SoundEnvelope* second,
    bool present,
    struct RSCache_Buffer* buffer)
{
    if( !present )
    {
        p1(buffer, 0);
        return;
    }
    synth_envelope_put(first, buffer);
    synth_envelope_put(second, buffer);
}

static void
synth_tone_body_put(
    const struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer)
{
    synth_envelope_put(&tone->frequency_base, buffer);
    synth_envelope_put(&tone->amplitude_base, buffer);
    synth_optional_pair_put(
        &tone->frequency_mod_rate, &tone->frequency_mod_range, tone->has_frequency_mod, buffer);
    synth_optional_pair_put(
        &tone->amplitude_mod_rate, &tone->amplitude_mod_range, tone->has_amplitude_mod, buffer);
    synth_optional_pair_put(&tone->release, &tone->attack, tone->has_gate, buffer);

    for( int harmonic = 0; harmonic < tone->harmonic_count; harmonic++ )
    {
        psmart1or2(buffer, tone->harmonic_volume[harmonic]);
        psmart1or2s(buffer, tone->harmonic_semitone[harmonic]);
        psmart1or2(buffer, tone->harmonic_delay[harmonic]);
    }
    /* The reader's loop runs at most RSCACHE_SOUND_HARMONICS times, so a full
     * list needs no terminator — it stops on the count alone. */
    if( tone->harmonic_count < RSCACHE_SOUND_HARMONICS )
        psmart1or2(buffer, 0);

    psmart1or2(buffer, tone->reverb_delay);
    psmart1or2(buffer, tone->reverb_volume);
    p2_12(buffer, tone->length);
    p2_12(buffer, tone->start);
}

static void
synth_filter_put(
    const struct RSCache_SoundFilter* filter,
    struct RSCache_Buffer* buffer)
{
    int packed = (filter->pairs[0] << 4) | (filter->pairs[1] & 0xF);
    p1(buffer, packed);
    if( packed == 0 )
        return;
    p2_12(buffer, filter->inverse_gain[0]);
    p2_12(buffer, filter->inverse_gain[1]);
    p1(buffer, filter->migrated);
    for( int dir = 0; dir < 2; dir++ )
        for( int pair = 0; pair < filter->pairs[dir]; pair++ )
        {
            p2_12(buffer, filter->octaves[dir][0][pair]);
            p2_12(buffer, filter->gain[dir][0][pair]);
        }
    for( int dir = 0; dir < 2; dir++ )
        for( int pair = 0; pair < filter->pairs[dir]; pair++ )
            if( (filter->migrated & ((1 << (dir * 4)) << pair)) != 0 )
            {
                p2_12(buffer, filter->octaves[dir][1][pair]);
                p2_12(buffer, filter->gain[dir][1][pair]);
            }
    if( filter->has_envelope )
        synth_envelope_stages_put(&filter->envelope, buffer);
}

static void
synth_effect_put(
    const struct RSCache_SynthForm* form,
    const struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer)
{
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        if( !effect->tones[slot] )
        {
            p1(buffer, 0);
            continue;
        }
        form->tone_put(effect->tones[slot], buffer);
    }
    p2_12(buffer, effect->loop_begin);
    p2_12(buffer, effect->loop_end);
}

/* --- encode bounds -------------------------------------------------------- */

static uint32_t
synth_envelope_bound(const struct RSCache_SoundEnvelope* envelope)
{
    return 10u + (uint32_t)envelope->stage_count * 4u;
}

static uint32_t
synth_tone_bound(const struct RSCache_SoundTone* tone)
{
    uint32_t size = 1u;
    size += synth_envelope_bound(&tone->frequency_base);
    size += synth_envelope_bound(&tone->amplitude_base);
    size += 1u + synth_envelope_bound(&tone->frequency_mod_rate) +
            synth_envelope_bound(&tone->frequency_mod_range);
    size += 1u + synth_envelope_bound(&tone->amplitude_mod_rate) +
            synth_envelope_bound(&tone->amplitude_mod_range);
    size += 1u + synth_envelope_bound(&tone->release) + synth_envelope_bound(&tone->attack);
    size += (uint32_t)RSCACHE_SOUND_HARMONICS * 6u + 2u;
    size += 4u + 4u;
    /* filter: header + gains + two passes of pairs + a stage list */
    size += 6u + ((uint32_t)(2 * RSCACHE_SOUND_FILTER_PAIRS) * 8u) + 1u +
            ((uint32_t)tone->filter.envelope.stage_count * 4u);
    return size;
}

static uint32_t
synth_effect_bound(const struct RSCache_SoundEffect* effect)
{
    uint32_t size = 4u;
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
        size += effect->tones[slot] ? synth_tone_bound(effect->tones[slot]) : 1u;
    return size;
}
