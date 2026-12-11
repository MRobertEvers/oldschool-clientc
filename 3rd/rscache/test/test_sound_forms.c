/*
 * Sound forms vs. the code they replaced — a differential test.
 *
 * The sound area moved from one decoder/renderer that tested
 * `RSCache_SoundFlags(cache) & RSCACHE_SOUND_HAS_FILTER` and
 * `RSCache_SoundCodecVersion(cache)` inside its bodies to three independent
 * slots per revision (src/forms/sound/sound_slots.h): a record form (synth_v1,
 * synth_v2), a packaging (synth_bank_v1, synth_archive_v1) and a mixer
 * (synth_mix_v1, synth_mix_v2). This test holds the new code to the old one.
 *
 * The ORACLE below is a verbatim copy of src/datatypes/sound_synth.c and
 * sound_render.c as they were before the change (commit d77a438d), with only
 * mechanical edits so it can sit in this file next to the library: its public
 * functions are renamed RSCache_Sound* -> oracle_Sound* and made static, the
 * opaque render struct is `struct oracle_SoundRender`, includes are dropped,
 * and the two calls `RSCache_SoundFlags(cache)` / `RSCache_SoundCodecVersion
 * (cache)` in its decode/encode/render bodies read the globals `oracle_flags`
 * / `oracle_codec` instead, so the oracle can be put in every combination the
 * new slots can express (synth_v1 with synth_mix_v2 has no profile). The two
 * functions themselves are kept, renamed, and compared against every revision
 * table and the legacy-profile bridge.
 *
 * What is checked, with a fixed seed so a failure reproduces:
 *
 *   records   pseudo-random valid effects, generated as BYTES (so a filter can
 *             declare more than four pairs a direction and have them dropped):
 *             absent tones, optional envelope pairs, 0..10 harmonics, filters
 *             with 0..15 pairs and with/without a stage list, loop spans
 *             valid/past the end/reversed/random. For synth_v1 and synth_v2:
 *             old and new decode field for field, `_consumed`, encode bytes,
 *             encode bound, and old-decode(new bytes) == new-decode.
 *   render    every record under synth_mix_v1 and synth_mix_v2, old vs new:
 *             ok, PCM bytes, sample_count, loop points; also stepped at
 *             budgets 1, 7, 1000 and INT_MAX, with the step count compared.
 *   banks     dat1 `sounds.dat` banks incl. duplicate ids: wire order, bytes.
 *   short     every prefix of a sample of records and banks (copied to an
 *             exact-size heap block so a sanitizer sees any over-read), random
 *             garbage and single-byte mutations: same success/failure, same
 *             fields when both succeed.
 *   slots     every revision table, and a sweep of hand-built profiles (rev
 *             NULL, the legacy-profile bridge), against the old Flags/Codec.
 *   cache     cache254.lostcity's real sounds.dat through the table path and
 *             the bridge: exact consumption, byte-identical re-encode, every
 *             effect's PCM identical to the oracle. Skipped when absent.
 *
 * Run it under -fsanitize=address,undefined too (see the commit message).
 */

#include "rscache_test.h"

#include <rscache.h>
#include <rscache_revs.h>

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef RSCACHE_TEST_REPO_ROOT
#define RSCACHE_TEST_REPO_ROOT "../.."
#endif

/* The constants the old header carried (removed with the functions). */
#define RSCACHE_SOUND_HAS_FILTER 0x1
#define RSCACHE_CODEC_SOUND_WAVE 1
#define RSCACHE_CODEC_SOUND_SYNTH 2

/* What the oracle's bodies read where they used to call Flags/CodecVersion. */
static int oracle_flags;
static int oracle_codec;

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

/* The old header's prototypes the oracle relies on (its free functions are
 * called before they are defined). */
static void
oracle_SoundEffectFree(struct RSCache_SoundEffect* effect);
static void
oracle_SoundBankFree(struct RSCache_SoundBank* bank);

/* ---- BEGIN ORACLE: src/datatypes/sound_synth.c at d77a438d (pre-forms) ---- */



static int
oracle_SoundCodecVersion(const struct RSCache* cache)
{
    /* dat1 254 and earlier have no filter; dat1 377 and every dat2 cache do.
     * See the header for the corpus measurements behind the boundary. There is
     * no archive-revision fallback: the sound table carries no per-group
     * revision this library records, so an unidentified profile takes the
     * modern layout (every dat2 cache in the corpus, and the only container
     * this can be asked about without a stated epoch). */
    if( RSCache_IsDat1(cache) )
        return RSCache_RevisionAtLeastRs2(
                   cache, RSCACHE_TYPE_SOUND, 377, RSCACHE_GROUP_REVISION_UNKNOWN, false)
                   ? RSCACHE_CODEC_SOUND_SYNTH
                   : RSCACHE_CODEC_SOUND_WAVE;
    return RSCACHE_CODEC_SOUND_SYNTH;
}

static int
oracle_SoundFlags(const struct RSCache* cache)
{
    /* The filter arrived before the mixer rewrite, so it is gated on its own
     * boundary rather than on the codec generation: rs2/dat1 289 carries it
     * (every one of LostCity 289's 975 .synth records consumes exactly with it,
     * none without) while still mixing the WAVE way (webclient JagFX.ts). */
    if( RSCache_IsDat1(cache) )
        return RSCache_RevisionAtLeastRs2(
                   cache, RSCACHE_TYPE_SOUND, 289, RSCACHE_GROUP_REVISION_UNKNOWN, false)
                   ? RSCACHE_SOUND_HAS_FILTER
                   : 0;
    return RSCACHE_SOUND_HAS_FILTER;
}

static enum RSCache_SoundSampleKind
oracle_SoundSampleKindOf(
    const char* data,
    int data_size)
{
    /* Jagex's compressed-audio container. The magic is "BCV" + a version byte;
     * its offset differs by table (6 in the OldSchool sound-effects table, 2 in
     * the music-samples table), so the first 16 bytes are scanned rather than a
     * fixed offset assumed. A synth record cannot collide: byte 0 of a synth
     * record is a tone's envelope form (0..4) or a 0 skip byte, and no synth
     * record in the corpus contains this sequence in its first 16 bytes. */
    if( data_size < 12 )
        return RSCACHE_SOUND_SAMPLE_NONE;
    assert(data);
    for( int i = 0; i + 4 <= 16 && i + 4 <= data_size; i++ )
    {
        if( data[i] == 'B' && data[i + 1] == 'C' && data[i + 2] == 'V' )
            return RSCACHE_SOUND_SAMPLE_BCV;
    }
    return RSCACHE_SOUND_SAMPLE_NONE;
}

static bool
oracle_SoundIsSampleBlob(
    const char* data,
    int data_size)
{
    return oracle_SoundSampleKindOf(data, data_size) != RSCACHE_SOUND_SAMPLE_NONE;
}

/* Every read below is guarded: a truncated or misframed record must fail the
 * decode, not walk off the archive. */
#define SOUND_NEED(buffer, n)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( RSCache_BufferRemaining(buffer) < (uint32_t)(n) )                                       \
            return false;                                                                          \
    } while( 0 )

/** Bytes an unsigned short-smart at the cursor will consume, or 0 if truncated. */
static int
usmart_width(struct RSCache_Buffer* buffer)
{
    if( RSCache_BufferRemaining(buffer) < 1 )
        return 0;
    int peek = buffer->data[buffer->position] & 0xFF;
    if( peek < 128 )
        return 1;
    return RSCache_BufferRemaining(buffer) >= 2 ? 2 : 0;
}

/* Only the stage list, which is all the filter's sweep envelope carries
 * (reference SynthEnvelope.decodeStages). */
static bool
decode_envelope_stages(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    SOUND_NEED(buffer, 1);
    envelope->stage_count = g1(buffer);
    SOUND_NEED(buffer, envelope->stage_count * 4);
    if( envelope->stage_count > 0 )
    {
        envelope->times = RSCACHE_MALLOC((size_t)envelope->stage_count * sizeof(int));
        envelope->levels = RSCACHE_MALLOC((size_t)envelope->stage_count * sizeof(int));
        if( !envelope->times || !envelope->levels )
            return false;
        for( int i = 0; i < envelope->stage_count; i++ )
        {
            envelope->times[i] = g2_12(buffer);
            envelope->levels[i] = g2_12(buffer);
        }
    }
    return true;
}

static bool
decode_envelope(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    memset(envelope, 0, sizeof(*envelope));
    SOUND_NEED(buffer, 10);
    envelope->form = g1(buffer);
    envelope->start = g4_1234(buffer);
    envelope->end = g4_1234(buffer);
    return decode_envelope_stages(envelope, buffer);
}

static void
free_envelope(struct RSCache_SoundEnvelope* envelope)
{
    RSCACHE_FREE(envelope->times);
    RSCACHE_FREE(envelope->levels);
    envelope->times = NULL;
    envelope->levels = NULL;
    envelope->stage_count = 0;
}

/**
 * An optional envelope pair. The wire marks absence with a single zero byte
 * (a present envelope starts with a non-zero form), which the reference
 * consumes; a present one is rewound over and decoded.
 */
static bool
decode_optional_pair(
    struct RSCache_SoundEnvelope* first,
    struct RSCache_SoundEnvelope* second,
    bool* out_present,
    struct RSCache_Buffer* buffer)
{
    *out_present = false;
    SOUND_NEED(buffer, 1);
    if( g1(buffer) == 0 )
        return true;
    buffer->position--;
    if( !decode_envelope(first, buffer) )
        return false;
    if( !decode_envelope(second, buffer) )
        return false;
    *out_present = true;
    return true;
}

static bool
decode_filter(
    struct RSCache_SoundFilter* filter,
    struct RSCache_Buffer* buffer)
{
    memset(filter, 0, sizeof(*filter));
    SOUND_NEED(buffer, 1);
    int packed = g1(buffer);
    int declared[2] = { packed >> 4, packed & 0xF };
    filter->pairs[0] = declared[0] > RSCACHE_SOUND_FILTER_PAIRS ? RSCACHE_SOUND_FILTER_PAIRS
                                                               : declared[0];
    filter->pairs[1] = declared[1] > RSCACHE_SOUND_FILTER_PAIRS ? RSCACHE_SOUND_FILTER_PAIRS
                                                               : declared[1];
    filter->pairs_dropped = (declared[0] - filter->pairs[0]) + (declared[1] - filter->pairs[1]);
    /* No pairs at all: the reference returns before reading anything else. */
    if( packed == 0 )
        return true;

    SOUND_NEED(buffer, 5);
    filter->inverse_gain[0] = g2_12(buffer);
    filter->inverse_gain[1] = g2_12(buffer);
    filter->migrated = g1(buffer);

    for( int dir = 0; dir < 2; dir++ )
    {
        for( int pair = 0; pair < declared[dir]; pair++ )
        {
            SOUND_NEED(buffer, 4);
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
                SOUND_NEED(buffer, 4);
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
        if( !decode_envelope_stages(&filter->envelope, buffer) )
            return false;
        filter->has_envelope = true;
        return true;
    }

    /* Nothing on the wire: the reference's filter envelope keeps the values its
     * constructor set — a two-stage 0..65535 ramp — and the render sweeps the
     * filter across it anyway. Leaving it empty would freeze the sweep at zero.
     * Encode writes no stage list for this case, so the round trip is unaffected. */
    filter->envelope.stage_count = 2;
    filter->envelope.times = RSCACHE_MALLOC(2 * sizeof(int));
    filter->envelope.levels = RSCACHE_MALLOC(2 * sizeof(int));
    if( !filter->envelope.times || !filter->envelope.levels )
        return false;
    filter->envelope.times[0] = 0;
    filter->envelope.times[1] = 65535;
    filter->envelope.levels[0] = 0;
    filter->envelope.levels[1] = 65535;
    return true;
}

static bool
decode_tone(
    struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer,
    int flags)
{
    memset(tone, 0, sizeof(*tone));
    tone->reverb_volume = 100;
    tone->length = 500;

    if( !decode_envelope(&tone->frequency_base, buffer) )
        return false;
    if( !decode_envelope(&tone->amplitude_base, buffer) )
        return false;
    if( !decode_optional_pair(
            &tone->frequency_mod_rate,
            &tone->frequency_mod_range,
            &tone->has_frequency_mod,
            buffer) )
        return false;
    if( !decode_optional_pair(
            &tone->amplitude_mod_rate,
            &tone->amplitude_mod_range,
            &tone->has_amplitude_mod,
            buffer) )
        return false;
    if( !decode_optional_pair(&tone->release, &tone->attack, &tone->has_gate, buffer) )
        return false;

    for( int harmonic = 0; harmonic < RSCACHE_SOUND_HARMONICS; harmonic++ )
    {
        int volume;
        if( !usmart_width(buffer) )
            return false;
        volume = gsmart1or2(buffer);
        if( volume == 0 )
            break;
        tone->harmonic_volume[harmonic] = volume;
        if( !usmart_width(buffer) )
            return false;
        tone->harmonic_semitone[harmonic] = gsmart1or2s(buffer);
        if( !usmart_width(buffer) )
            return false;
        tone->harmonic_delay[harmonic] = gsmart1or2(buffer);
        tone->harmonic_count = harmonic + 1;
    }

    if( !usmart_width(buffer) )
        return false;
    tone->reverb_delay = gsmart1or2(buffer);
    if( !usmart_width(buffer) )
        return false;
    tone->reverb_volume = gsmart1or2(buffer);
    SOUND_NEED(buffer, 4);
    tone->length = g2_12(buffer);
    tone->start = g2_12(buffer);

    if( flags & RSCACHE_SOUND_HAS_FILTER )
    {
        if( !decode_filter(&tone->filter, buffer) )
            return false;
        tone->has_filter = true;
    }
    return true;
}

static void
free_tone(struct RSCache_SoundTone* tone)
{
    if( !tone )
        return;
    free_envelope(&tone->frequency_base);
    free_envelope(&tone->amplitude_base);
    free_envelope(&tone->frequency_mod_rate);
    free_envelope(&tone->frequency_mod_range);
    free_envelope(&tone->amplitude_mod_rate);
    free_envelope(&tone->amplitude_mod_range);
    free_envelope(&tone->release);
    free_envelope(&tone->attack);
    free_envelope(&tone->filter.envelope);
    RSCACHE_FREE(tone);
}

static bool
decode_effect(
    struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer,
    int flags)
{
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        SOUND_NEED(buffer, 1);
        if( g1(buffer) == 0 )
            continue;
        buffer->position--;
        effect->tones[slot] = RSCACHE_MALLOC(sizeof(struct RSCache_SoundTone));
        if( !effect->tones[slot] )
            return false;
        if( !decode_tone(effect->tones[slot], buffer, flags) )
            return false;
    }
    SOUND_NEED(buffer, 4);
    effect->loop_begin = g2_12(buffer);
    effect->loop_end = g2_12(buffer);
    return true;
}

static struct RSCache_SoundEffect*
oracle_SoundEffectNewDecode(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    struct RSCache_SoundEffect* effect;
    struct RSCache_Buffer buffer;
    int flags = oracle_flags;

    if( data_size <= 0 )
        return NULL;
    assert(data);

    effect = RSCACHE_MALLOC(sizeof(*effect));
    if( !effect )
        return NULL;
    memset(effect, 0, sizeof(*effect));
    effect->id = -1;

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    if( !decode_effect(effect, &buffer, flags) )
    {
        oracle_SoundEffectFree(effect);
        return NULL;
    }
    effect->_consumed = (int)buffer.position;
    return effect;
}

static struct RSCache_SoundBank*
oracle_SoundBankNewDecode(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    struct RSCache_SoundBank* bank;
    struct RSCache_Buffer buffer;
    int flags = oracle_flags;
    int capacity = 0;
    int order_capacity = 0;

    if( data_size <= 0 )
        return NULL;
    assert(data);

    bank = RSCACHE_MALLOC(sizeof(*bank));
    if( !bank )
        return NULL;
    memset(bank, 0, sizeof(*bank));

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    while( true )
    {
        struct RSCache_SoundEffect* effect;
        int id;

        if( RSCache_BufferRemaining(&buffer) < 2 )
            goto error; /* ran out before the 65535 terminator */
        id = g2_12(&buffer);
        if( id == 65535 )
            break;

        if( id >= bank->count )
        {
            int want = id + 1;
            if( want > capacity )
            {
                int grow = capacity ? capacity * 2 : 64;
                struct RSCache_SoundEffect** grown;
                if( grow < want )
                    grow = want;
                grown = RSCACHE_REALLOC(bank->effects, (size_t)grow * sizeof(*grown));
                if( !grown )
                    goto error;
                memset(grown + capacity, 0, (size_t)(grow - capacity) * sizeof(*grown));
                bank->effects = grown;
                capacity = grow;
            }
            bank->count = want;
        }
        /* A duplicate id would leak the earlier record; the reference simply
         * overwrites, so free first and keep the last one. */
        if( bank->effects[id] )
        {
            oracle_SoundEffectFree(bank->effects[id]);
            bank->effects[id] = NULL;
        }

        effect = RSCACHE_MALLOC(sizeof(*effect));
        if( !effect )
            goto error;
        memset(effect, 0, sizeof(*effect));
        effect->id = id;
        if( !decode_effect(effect, &buffer, flags) )
        {
            oracle_SoundEffectFree(effect);
            goto error;
        }
        effect->_consumed = 0;
        bank->effects[id] = effect;

        if( bank->order_count == order_capacity )
        {
            int grow = order_capacity ? order_capacity * 2 : 64;
            int* grown = RSCACHE_REALLOC(bank->order, (size_t)grow * sizeof(int));
            if( !grown )
                goto error;
            bank->order = grown;
            order_capacity = grow;
        }
        bank->order[bank->order_count++] = id;
    }

    bank->_consumed = (int)buffer.position;
    return bank;

error:
    oracle_SoundBankFree(bank);
    return NULL;
}

/* --- encode ------------------------------------------------------------- */

static void
encode_envelope_stages(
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
encode_envelope(
    const struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer)
{
    p1(buffer, envelope->form);
    p4_1234(buffer, envelope->start);
    p4_1234(buffer, envelope->end);
    encode_envelope_stages(envelope, buffer);
}

static void
encode_filter(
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
        encode_envelope_stages(&filter->envelope, buffer);
}

static void
encode_tone(
    const struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer,
    int flags)
{
    encode_envelope(&tone->frequency_base, buffer);
    encode_envelope(&tone->amplitude_base, buffer);
    if( tone->has_frequency_mod )
    {
        encode_envelope(&tone->frequency_mod_rate, buffer);
        encode_envelope(&tone->frequency_mod_range, buffer);
    }
    else
    {
        p1(buffer, 0);
    }
    if( tone->has_amplitude_mod )
    {
        encode_envelope(&tone->amplitude_mod_rate, buffer);
        encode_envelope(&tone->amplitude_mod_range, buffer);
    }
    else
    {
        p1(buffer, 0);
    }
    if( tone->has_gate )
    {
        encode_envelope(&tone->release, buffer);
        encode_envelope(&tone->attack, buffer);
    }
    else
    {
        p1(buffer, 0);
    }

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

    if( flags & RSCACHE_SOUND_HAS_FILTER )
        encode_filter(&tone->filter, buffer);
}

static void
encode_effect(
    const struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer,
    int flags)
{
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        if( !effect->tones[slot] )
        {
            p1(buffer, 0);
            continue;
        }
        encode_tone(effect->tones[slot], buffer, flags);
    }
    p2_12(buffer, effect->loop_begin);
    p2_12(buffer, effect->loop_end);
}

static uint32_t
envelope_bound(const struct RSCache_SoundEnvelope* envelope)
{
    return 10u + (uint32_t)envelope->stage_count * 4u;
}

static uint32_t
tone_bound(const struct RSCache_SoundTone* tone)
{
    uint32_t size = 1u;
    size += envelope_bound(&tone->frequency_base);
    size += envelope_bound(&tone->amplitude_base);
    size += 1u + envelope_bound(&tone->frequency_mod_rate) +
            envelope_bound(&tone->frequency_mod_range);
    size += 1u + envelope_bound(&tone->amplitude_mod_rate) +
            envelope_bound(&tone->amplitude_mod_range);
    size += 1u + envelope_bound(&tone->release) + envelope_bound(&tone->attack);
    size += (uint32_t)RSCACHE_SOUND_HARMONICS * 6u + 2u;
    size += 4u + 4u;
    /* filter: header + gains + two passes of pairs + a stage list */
    size += 6u + ((uint32_t)(2 * RSCACHE_SOUND_FILTER_PAIRS) * 8u) + 1u +
            ((uint32_t)tone->filter.envelope.stage_count * 4u);
    return size;
}

static uint32_t
oracle_SoundEffectEncodeBound(const struct RSCache_SoundEffect* effect)
{
    uint32_t size = 4u;
    assert(effect);
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
        size += effect->tones[slot] ? tone_bound(effect->tones[slot]) : 1u;
    return size;
}

static uint32_t
oracle_SoundEffectEncode(
    const struct RSCache* cache,
    const struct RSCache_SoundEffect* effect,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;
    assert(effect);
    assert(out);
    if( out_capacity < oracle_SoundEffectEncodeBound(effect) )
        return 0;
    RSCache_BufferInit(&buffer, out, out_capacity);
    encode_effect(effect, &buffer, oracle_flags);
    return RSCache_BufferLength(&buffer);
}

static uint32_t
oracle_SoundBankEncodeBound(const struct RSCache_SoundBank* bank)
{
    uint32_t size = 2u;
    assert(bank);
    for( int id = 0; id < bank->count; id++ )
        if( bank->effects[id] )
            size += 2u + oracle_SoundEffectEncodeBound(bank->effects[id]);
    return size;
}

static uint32_t
oracle_SoundBankEncode(
    const struct RSCache* cache,
    const struct RSCache_SoundBank* bank,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;
    int flags;
    assert(bank);
    assert(out);
    if( out_capacity < oracle_SoundBankEncodeBound(bank) )
        return 0;
    flags = oracle_flags;
    RSCache_BufferInit(&buffer, out, out_capacity);
    /* Wire order, not id order — see RSCache_SoundBank.order. */
    for( int index = 0; index < bank->order_count; index++ )
    {
        int sound_id = bank->order[index];
        if( sound_id < 0 || sound_id >= bank->count || !bank->effects[sound_id] )
            continue;
        p2_12(&buffer, sound_id);
        encode_effect(bank->effects[sound_id], &buffer, flags);
    }
    p2_12(&buffer, 65535);
    return RSCache_BufferLength(&buffer);
}

/* --- derived quantities -------------------------------------------------- */

static int
oracle_SoundEffectDurationMs(const struct RSCache_SoundEffect* effect)
{
    int duration = 0;
    assert(effect);
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        const struct RSCache_SoundTone* tone = effect->tones[slot];
        if( tone && tone->length + tone->start > duration )
            duration = tone->length + tone->start;
    }
    return duration;
}

static int
oracle_SoundEffectTrim(struct RSCache_SoundEffect* effect)
{
    int start = 9999999;

    assert(effect);
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        const struct RSCache_SoundTone* tone = effect->tones[slot];
        if( tone && tone->start / 20 < start )
            start = tone->start / 20;
    }
    if( effect->loop_begin < effect->loop_end && effect->loop_begin / 20 < start )
        start = effect->loop_begin / 20;

    if( start == 9999999 || start == 0 )
        return 0;

    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
        if( effect->tones[slot] )
            effect->tones[slot]->start -= start * 20;
    if( effect->loop_begin < effect->loop_end )
    {
        effect->loop_begin -= start * 20;
        effect->loop_end -= start * 20;
    }
    return start;
}

static void
oracle_SoundEffectFree(struct RSCache_SoundEffect* effect)
{
    if( !effect )
        return;
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
        free_tone(effect->tones[slot]);
    RSCACHE_FREE(effect);
}

static void
oracle_SoundBankFree(struct RSCache_SoundBank* bank)
{
    if( !bank )
        return;
    for( int id = 0; id < bank->count; id++ )
        oracle_SoundEffectFree(bank->effects[id]);
    RSCACHE_FREE(bank->effects);
    RSCACHE_FREE(bank->order);
    RSCACHE_FREE(bank);
}

/* ---- END ORACLE sound_synth.c ---- */

/* ---- BEGIN ORACLE: src/datatypes/sound_render.c at d77a438d (pre-forms) ---- */


/* Byte-identical on every target, the browser included: no FMA. */
#include "rscache_fp_exact_begin.h"

/* Waveform lookup tables, shared by every render. 32768 entries each, exactly
 * as the reference builds them at static-init time. */
#define SOUND_TABLE_SIZE 32768

static int g_sound_sine[SOUND_TABLE_SIZE];
static int g_sound_noise[SOUND_TABLE_SIZE];
static bool g_sound_tables_ready = false;

/* java.util.Random, seeded with 0 — the sequence rt4's noise table is filled
 * from. Reproduced rather than approximated so a render is byte-stable across
 * platforms and runs (see the header's note on this deviation). */
struct java_random
{
    uint64_t seed;
};

static void
java_random_init(struct java_random* rng, uint64_t seed)
{
    rng->seed = (seed ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
}

static int32_t
java_random_next_int(struct java_random* rng)
{
    rng->seed = (rng->seed * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
    return (int32_t)(uint32_t)(rng->seed >> 16);
}

static void
sound_tables_init(void)
{
    struct java_random rng;
    if( g_sound_tables_ready )
        return;
    java_random_init(&rng, 0);
    for( int i = 0; i < SOUND_TABLE_SIZE; i++ )
        g_sound_noise[i] = (java_random_next_int(&rng) & 0x2) - 1;
    for( int i = 0; i < SOUND_TABLE_SIZE; i++ )
        g_sound_sine[i] = (int)(sin((double)i / 5215.1903) * 16384.0);
    g_sound_tables_ready = true;
}

static void
oracle_SoundRenderPrepare(void)
{
    sound_tables_init();
}

/* The reference's synth arithmetic is Java int arithmetic: it wraps, and
 * long tones and deep modulation rely on it (a phase accumulator runs past
 * 2^31 and comes round). Signed overflow is undefined in C, so the sums and
 * products that can wrap are done in uint32_t and cast back to the
 * two's-complement int. */
static inline int
wrap_add(
    int a,
    int b)
{
    return (int)((uint32_t)a + (uint32_t)b);
}

static inline int
wrap_sub(
    int a,
    int b)
{
    return (int)((uint32_t)a - (uint32_t)b);
}

static inline int
wrap_mul(
    int a,
    int b)
{
    return (int)((uint32_t)a * (uint32_t)b);
}

/* --- envelope playback --------------------------------------------------- */

/**
 * The mutable half of an envelope during a render. The reference keeps this on
 * the envelope object itself; separating it keeps decoded records immutable and
 * lets one record be rendered more than once.
 */
struct env_state
{
    int threshold;
    int position;
    int delta;
    int amplitude;
    int ticks;
};

static void
env_reset(struct env_state* state)
{
    memset(state, 0, sizeof(*state));
}

/* Reference Envelope.evaluate / SynthEnvelope.nextLevel. */
static int
env_eval(
    const struct RSCache_SoundEnvelope* envelope,
    struct env_state* state,
    int total)
{
    if( envelope->stage_count <= 0 )
        return 0;
    if( state->ticks >= state->threshold )
    {
        state->amplitude = envelope->levels[state->position++] << 15;
        if( state->position >= envelope->stage_count )
            state->position = envelope->stage_count - 1;
        state->threshold =
            (int)((double)envelope->times[state->position] / 65536.0 * (double)total);
        if( state->threshold > state->ticks )
            state->delta =
                wrap_sub(envelope->levels[state->position] << 15, state->amplitude) /
                (state->threshold - state->ticks);
    }
    state->amplitude = wrap_add(state->amplitude, state->delta);
    state->ticks++;
    return wrap_sub(state->amplitude, state->delta) >> 15;
}

/* Reference Tone.generate's inner `generate` / SynthInstrument.method3504. */
static int
waveform(
    int amplitude,
    int phase,
    int form)
{
    switch( form )
    {
    case 1:
        return (phase & 0x7FFF) < 16384 ? amplitude : -amplitude;
    case 2:
        return wrap_mul(g_sound_sine[phase & 0x7FFF], amplitude) >> 14;
    case 3:
        return wrap_sub(wrap_mul(phase & 0x7FFF, amplitude) >> 14, amplitude);
    case 4:
        return wrap_mul(g_sound_noise[(phase / 2607) & 0x7FFF], amplitude);
    default:
        return 0;
    }
}

/* --- filter -------------------------------------------------------------- */

/* Reference SynthFilter's static coefficient scratch. Held per render rather
 * than globally; the two compute() calls share it and the sample loop reads
 * what they left, so it must persist across both. */
struct filter_ctx
{
    float float_coefficients[2][8];
    int32_t coefficients[2][8];
    float float_inverse_a0;
    int32_t inverse_a0;
};

static float
filter_octave_phase(float octaves)
{
    float frequency = (float)pow(2.0, (double)octaves) * 32.703197f;
    return frequency * 3.1415927f / 11025.0f;
}

static float
filter_amplitude(
    const struct RSCache_SoundFilter* filter,
    int direction,
    int pair,
    float alpha)
{
    float gain = (float)filter->gain[direction][0][pair] +
                 alpha * (float)(filter->gain[direction][1][pair] -
                                 filter->gain[direction][0][pair]);
    float decibels = gain * 0.0015258789f;
    return 1.0f - (float)pow(10.0, (double)(-decibels / 20.0f));
}

static float
filter_phase(
    const struct RSCache_SoundFilter* filter,
    int direction,
    int pair,
    float alpha)
{
    float octave = (float)filter->octaves[direction][0][pair] +
                   alpha * (float)(filter->octaves[direction][1][pair] -
                                   filter->octaves[direction][0][pair]);
    return filter_octave_phase(octave * 1.2207031e-4f);
}

/* Reference SynthFilter.compute: builds the polynomial coefficients for one
 * direction at sweep position `alpha`, returning how many there are. */
static int
filter_compute(
    const struct RSCache_SoundFilter* filter,
    struct filter_ctx* ctx,
    int direction,
    float alpha)
{
    float amplitude;

    if( direction == 0 )
    {
        float gain = (float)filter->inverse_gain[0] +
                     (float)(filter->inverse_gain[1] - filter->inverse_gain[0]) * alpha;
        float decibels = gain * 0.0030517578f;
        ctx->float_inverse_a0 = (float)pow(0.1, (double)(decibels / 20.0f));
        ctx->inverse_a0 = (int32_t)(ctx->float_inverse_a0 * 65536.0f);
    }
    if( filter->pairs[direction] == 0 )
        return 0;

    amplitude = filter_amplitude(filter, direction, 0, alpha);
    ctx->float_coefficients[direction][0] =
        -2.0f * amplitude * (float)cos((double)filter_phase(filter, direction, 0, alpha));
    ctx->float_coefficients[direction][1] = amplitude * amplitude;

    for( int pair = 1; pair < filter->pairs[direction]; pair++ )
    {
        float linear;
        float quadratic;
        float* coefficients = ctx->float_coefficients[direction];
        amplitude = filter_amplitude(filter, direction, pair, alpha);
        linear =
            -2.0f * amplitude * (float)cos((double)filter_phase(filter, direction, pair, alpha));
        quadratic = amplitude * amplitude;
        coefficients[(pair * 2) + 1] = coefficients[(pair * 2) - 1] * quadratic;
        coefficients[pair * 2] = (coefficients[(pair * 2) - 1] * linear) +
                                 (coefficients[(pair * 2) - 2] * quadratic);
        for( int i = (pair * 2) - 1; i >= 2; i-- )
            coefficients[i] +=
                (coefficients[i - 1] * linear) + (coefficients[i - 2] * quadratic);
        coefficients[1] += (coefficients[0] * linear) + quadratic;
        coefficients[0] += linear;
    }

    if( direction == 0 )
        for( int i = 0; i < filter->pairs[0] * 2; i++ )
            ctx->float_coefficients[0][i] *= ctx->float_inverse_a0;
    for( int i = 0; i < filter->pairs[direction] * 2; i++ )
        ctx->coefficients[direction][i] =
            (int32_t)(ctx->float_coefficients[direction][i] * 65536.0f);
    return filter->pairs[direction] * 2;
}

static int32_t
mul16(
    int32_t sample,
    int32_t coefficient)
{
    return (int32_t)(((int64_t)sample * (int64_t)coefficient) >> 16);
}

/* --- tone synthesis ------------------------------------------------------ */

/*
 * One tone's render, kept between steps (tone_run_begin, tone_run_step).
 *
 * The reference renders a tone in one call (rt4 SynthInstrument.getSamples /
 * Client-TS Tone.generate): the oscillators sample by sample, then the gate,
 * the reverb, the filter and the clamp, each a pass over the tone's samples.
 * A long tone with a filter is tens of milliseconds of processor time, so a
 * caller that must stop between bounded pieces of work (a background job that
 * checks its clock) needs to stop INSIDE a tone. Every pass here is that
 * loop with its variables kept in the run instead of in locals, and a step
 * does at most `*budget` samples of work, across passes, before it returns.
 * The arithmetic is the one-call loops' own, in their order, so the samples
 * are the same however the work is cut (oracle_SoundEffectRender is these
 * steps with an unbounded budget).
 */
enum tone_pass
{
    TONE_SYNTH,
    TONE_GATE,
    TONE_REVERB,
    TONE_FILTER,
    TONE_CLAMP,
    TONE_DONE,
};

/* The filter's own phases (filter_apply in the reference's three loops). */
enum filter_pass
{
    FILTER_BEGIN,
    FILTER_PRIME,
    FILTER_BLOCK,
    FILTER_STEADY,
    FILTER_TAIL,
};

struct tone_run
{
    const struct RSCache_SoundTone* tone;
    int32_t* samples;
    struct filter_ctx* filter;
    int sample_count;
    int pass;
    int cursor;

    /* The oscillators. */
    double samples_per_step;
    struct env_state frequency_state;
    struct env_state amplitude_state;
    struct env_state frequency_mod_rate_state;
    struct env_state frequency_mod_range_state;
    struct env_state amplitude_mod_rate_state;
    struct env_state amplitude_mod_range_state;
    int frequency_start;
    int frequency_duration;
    int frequency_phase;
    int amplitude_start;
    int amplitude_duration;
    int amplitude_phase;
    int harmonic_phase[RSCACHE_SOUND_HARMONICS];
    int harmonic_delay[RSCACHE_SOUND_HARMONICS];
    int harmonic_scaled_volume[RSCACHE_SOUND_HARMONICS];
    int harmonic_step[RSCACHE_SOUND_HARMONICS];
    int harmonic_base_step[RSCACHE_SOUND_HARMONICS];

    /* The gate. */
    struct env_state release_state;
    struct env_state attack_state;
    int gate_counter;
    bool muted;

    /* The reverb's delay, in samples. */
    int reverb_delay;

    /* The filter. */
    int filter_pass;
    struct env_state filter_state;
    int level;
    int forward;
    int feedback;
    int limit;
};

/* The reference's oscillator arrays are five long and its render loop only
 * ever sums five, even though the wire can carry more. */
#define TONE_HARMONICS 5

/* The pass after `pass` that this tone has (a gate, a reverb and a filter
 * only when it carries one), with that pass's state set up. */
static void
tone_run_next(struct tone_run* r)
{
    const struct RSCache_SoundTone* tone = r->tone;

    r->cursor = 0;
    if( r->pass < TONE_GATE && tone->has_gate )
    {
        r->pass = TONE_GATE;
        env_reset(&r->release_state);
        env_reset(&r->attack_state);
        r->gate_counter = 0;
        r->muted = true;
        return;
    }
    if( r->pass < TONE_REVERB && tone->reverb_delay > 0 && tone->reverb_volume > 0 )
    {
        int const delay = (int)((double)tone->reverb_delay * r->samples_per_step);

        if( delay > 0 )
        {
            r->pass = TONE_REVERB;
            r->reverb_delay = delay;
            r->cursor = delay;
            return;
        }
    }
    if( r->pass < TONE_FILTER && tone->has_filter )
    {
        r->pass = TONE_FILTER;
        r->filter_pass = FILTER_BEGIN;
        return;
    }
    r->pass = r->pass < TONE_CLAMP ? TONE_CLAMP : TONE_DONE;
}

/* Reference Tone.generate / SynthInstrument.getSamples' set-up. */
static void
tone_run_begin(
    struct tone_run* r,
    const struct RSCache_SoundTone* tone,
    int sample_count,
    int length_ms,
    int32_t* samples,
    struct filter_ctx* filter_scratch)
{
    memset(r, 0, sizeof(*r));
    r->tone = tone;
    r->samples = samples;
    r->filter = filter_scratch;
    r->sample_count = sample_count;
    memset(samples, 0, (size_t)sample_count * sizeof(int32_t));
    if( length_ms < 10 )
    {
        r->pass = TONE_DONE;
        return;
    }

    r->samples_per_step = (double)sample_count / (double)length_ms;
    if( tone->has_frequency_mod )
    {
        r->frequency_start =
            (int)((double)(tone->frequency_mod_rate.end - tone->frequency_mod_rate.start) *
                  32.768 / r->samples_per_step);
        r->frequency_duration =
            (int)((double)tone->frequency_mod_rate.start * 32.768 / r->samples_per_step);
    }
    if( tone->has_amplitude_mod )
    {
        r->amplitude_start =
            (int)((double)(tone->amplitude_mod_rate.end - tone->amplitude_mod_rate.start) *
                  32.768 / r->samples_per_step);
        r->amplitude_duration =
            (int)((double)tone->amplitude_mod_rate.start * 32.768 / r->samples_per_step);
    }
    for( int harmonic = 0; harmonic < TONE_HARMONICS; harmonic++ )
    {
        if( tone->harmonic_volume[harmonic] == 0 )
            continue;
        r->harmonic_delay[harmonic] =
            (int)((double)tone->harmonic_delay[harmonic] * r->samples_per_step);
        r->harmonic_scaled_volume[harmonic] = (tone->harmonic_volume[harmonic] << 14) / 100;
        r->harmonic_step[harmonic] =
            (int)((double)(tone->frequency_base.end - tone->frequency_base.start) * 32.768 *
                  pow(1.0057929410678534, (double)tone->harmonic_semitone[harmonic]) /
                  r->samples_per_step);
        r->harmonic_base_step[harmonic] =
            (int)((double)tone->frequency_base.start * 32.768 / r->samples_per_step);
    }
    r->pass = TONE_SYNTH;
}

/* The oscillators over samples [cursor, end). */
static void
tone_synth(
    struct tone_run* r,
    int end)
{
    const struct RSCache_SoundTone* tone = r->tone;
    int32_t* samples = r->samples;
    int const sample_count = r->sample_count;

    for( int sample = r->cursor; sample < end; sample++ )
    {
        int frequency = env_eval(&tone->frequency_base, &r->frequency_state, sample_count);
        int amplitude = env_eval(&tone->amplitude_base, &r->amplitude_state, sample_count);

        if( tone->has_frequency_mod )
        {
            int rate =
                env_eval(&tone->frequency_mod_rate, &r->frequency_mod_rate_state, sample_count);
            int range =
                env_eval(&tone->frequency_mod_range, &r->frequency_mod_range_state, sample_count);
            frequency = wrap_add(
                frequency, waveform(range, r->frequency_phase, tone->frequency_mod_rate.form) >> 1);
            r->frequency_phase =
                wrap_add(r->frequency_phase,
                         wrap_add(wrap_mul(rate, r->frequency_start) >> 16, r->frequency_duration));
        }
        if( tone->has_amplitude_mod )
        {
            int rate =
                env_eval(&tone->amplitude_mod_rate, &r->amplitude_mod_rate_state, sample_count);
            int range =
                env_eval(&tone->amplitude_mod_range, &r->amplitude_mod_range_state, sample_count);
            amplitude =
                wrap_mul(amplitude,
                         wrap_add(waveform(range, r->amplitude_phase, tone->amplitude_mod_rate.form) >>
                                      1,
                                  32768)) >>
                15;
            r->amplitude_phase =
                wrap_add(r->amplitude_phase,
                         wrap_add(wrap_mul(rate, r->amplitude_start) >> 16, r->amplitude_duration));
        }

        for( int harmonic = 0; harmonic < TONE_HARMONICS; harmonic++ )
        {
            int position;
            if( tone->harmonic_volume[harmonic] == 0 )
                continue;
            position = sample + r->harmonic_delay[harmonic];
            if( position >= sample_count )
                continue;
            samples[position] = wrap_add(
                samples[position],
                waveform(
                    wrap_mul(amplitude, r->harmonic_scaled_volume[harmonic]) >> 15,
                    r->harmonic_phase[harmonic],
                    tone->frequency_base.form));
            r->harmonic_phase[harmonic] = wrap_add(
                r->harmonic_phase[harmonic],
                wrap_add(
                    wrap_mul(frequency, r->harmonic_step[harmonic]) >> 16,
                    r->harmonic_base_step[harmonic]));
        }
    }
    r->cursor = end;
}

/* Gate: chop the tone into pulses whose on/off lengths sweep with the
 * release (closed) and attack (open) envelopes. Samples [cursor, end). */
static void
tone_gate(
    struct tone_run* r,
    int end)
{
    const struct RSCache_SoundTone* tone = r->tone;

    for( int sample = r->cursor; sample < end; sample++ )
    {
        int release_value = env_eval(&tone->release, &r->release_state, r->sample_count);
        int attack_value = env_eval(&tone->attack, &r->attack_state, r->sample_count);
        int threshold = wrap_add(
            tone->release.start,
            wrap_mul(
                wrap_sub(tone->release.end, tone->release.start),
                r->muted ? release_value : attack_value) >>
                8);
        r->gate_counter += 256;
        if( r->gate_counter >= threshold )
        {
            r->gate_counter = 0;
            r->muted = !r->muted;
        }
        if( r->muted )
            r->samples[sample] = 0;
    }
    r->cursor = end;
}

/*
 * The tone's filter, at most `*budget` output samples of it.
 *
 * Ported from rt4 SynthInstrument.getSamples' filter block: an IIR sweep whose
 * coefficients are recomputed every 128 samples from the filter envelope, with
 * three phases (priming while there is no history, steady state, then a tail
 * where the look-ahead runs past the end of the buffer). `cursor` is the
 * reference's `index`. Returns true once the filter is done.
 */
static bool
tone_filter(
    struct tone_run* r,
    int* budget)
{
    const struct RSCache_SoundFilter* filter = &r->tone->filter;
    struct filter_ctx* ctx = r->filter;
    int32_t* samples = r->samples;
    int const count = r->sample_count;

    while( *budget > 0 )
    {
        if( r->filter_pass == FILTER_BEGIN )
        {
            if( filter->pairs[0] <= 0 && filter->pairs[1] <= 0 )
                return true;
            env_reset(&r->filter_state);
            r->level = env_eval(&filter->envelope, &r->filter_state, count + 1);
            r->forward = filter_compute(filter, ctx, 0, (float)r->level / 65536.0f);
            r->feedback = filter_compute(filter, ctx, 1, (float)r->level / 65536.0f);
            if( count < r->forward + r->feedback )
                return true;
            r->cursor = 0;
            r->limit = r->feedback > count - r->forward ? count - r->forward : r->feedback;
            r->filter_pass = FILTER_PRIME;
            continue;
        }
        if( r->filter_pass == FILTER_PRIME )
        {
            /* Fewer output samples exist than the feedback taps want, so the
             * inner feedback sum runs only over what has been written. */
            while( r->cursor < r->limit && *budget > 0 )
            {
                int const index = r->cursor;
                int32_t accumulator = mul16(samples[index + r->forward], ctx->inverse_a0);
                for( int tap = 0; tap < r->forward; tap++ )
                    accumulator +=
                        mul16(samples[index + r->forward - tap - 1], ctx->coefficients[0][tap]);
                for( int tap = 0; tap < index; tap++ )
                    accumulator -= mul16(samples[index - tap - 1], ctx->coefficients[1][tap]);
                samples[index] = accumulator;
                r->level = env_eval(&filter->envelope, &r->filter_state, count + 1);
                r->cursor++;
                (*budget)--;
            }
            if( r->cursor < r->limit )
                return false;
            r->limit = 128;
            r->filter_pass = FILTER_BLOCK;
            continue;
        }
        if( r->filter_pass == FILTER_BLOCK )
        {
            /* A 128-sample block of the steady state, cut short where the
             * look-ahead tap would run past the end. */
            if( r->limit > count - r->forward )
                r->limit = count - r->forward;
            r->filter_pass = FILTER_STEADY;
            continue;
        }
        if( r->filter_pass == FILTER_STEADY )
        {
            while( r->cursor < r->limit && *budget > 0 )
            {
                int const index = r->cursor;
                int32_t accumulator = mul16(samples[index + r->forward], ctx->inverse_a0);
                for( int tap = 0; tap < r->forward; tap++ )
                    accumulator +=
                        mul16(samples[index + r->forward - tap - 1], ctx->coefficients[0][tap]);
                for( int tap = 0; tap < r->feedback; tap++ )
                    accumulator -= mul16(samples[index - tap - 1], ctx->coefficients[1][tap]);
                samples[index] = accumulator;
                r->level = env_eval(&filter->envelope, &r->filter_state, count + 1);
                r->cursor++;
                (*budget)--;
            }
            if( r->cursor < r->limit )
                return false;
            if( r->cursor >= count - r->forward )
            {
                r->filter_pass = FILTER_TAIL;
                continue;
            }
            /* The next block's coefficients, from the envelope. */
            r->forward = filter_compute(filter, ctx, 0, (float)r->level / 65536.0f);
            r->feedback = filter_compute(filter, ctx, 1, (float)r->level / 65536.0f);
            r->limit += 128;
            r->filter_pass = FILTER_BLOCK;
            continue;
        }
        /* FILTER_TAIL: only the in-range look-ahead taps contribute. */
        while( r->cursor < count && *budget > 0 )
        {
            int const index = r->cursor;
            int32_t accumulator = 0;
            for( int tap = index + r->forward - count; tap < r->forward; tap++ )
                accumulator +=
                    mul16(samples[index + r->forward - tap - 1], ctx->coefficients[0][tap]);
            for( int tap = 0; tap < r->feedback; tap++ )
                accumulator -= mul16(samples[index - tap - 1], ctx->coefficients[1][tap]);
            samples[index] = accumulator;
            env_eval(&filter->envelope, &r->filter_state, count + 1);
            r->cursor++;
            (*budget)--;
        }
        return r->cursor >= count;
    }
    return false;
}

/* At most `*budget` samples of the tone's passes. True once it is rendered. */
static bool
tone_run_step(
    struct tone_run* r,
    int* budget)
{
    while( r->pass != TONE_DONE && *budget > 0 )
    {
        int const count = r->sample_count;
        int n;
        int end;

        if( r->pass == TONE_FILTER )
        {
            if( !tone_filter(r, budget) )
                return false;
            tone_run_next(r);
            continue;
        }
        n = count - r->cursor;
        if( n <= 0 )
        {
            tone_run_next(r);
            continue;
        }
        if( n > *budget )
            n = *budget;
        end = r->cursor + n;
        *budget -= n;
        if( r->pass == TONE_SYNTH )
            tone_synth(r, end);
        else if( r->pass == TONE_GATE )
            tone_gate(r, end);
        else if( r->pass == TONE_REVERB )
        {
            for( int sample = r->cursor; sample < end; sample++ )
                r->samples[sample] +=
                    r->samples[sample - r->reverb_delay] * r->tone->reverb_volume / 100;
            r->cursor = end;
        }
        else
        {
            assert(r->pass == TONE_CLAMP);
            for( int sample = r->cursor; sample < end; sample++ )
            {
                if( r->samples[sample] < -32768 )
                    r->samples[sample] = -32768;
                else if( r->samples[sample] > 32767 )
                    r->samples[sample] = 32767;
            }
            r->cursor = end;
        }
        if( r->cursor >= count )
            tone_run_next(r);
    }
    return r->pass == TONE_DONE;
}

/* --- effect mixing ------------------------------------------------------- */

static int
ms_to_samples(int milliseconds)
{
    return (int)(((int64_t)milliseconds * RSCACHE_SOUND_SAMPLE_RATE) / 1000);
}

/*
 * An effect's render in steps (oracle_SoundRenderNew): what the one-call
 * render keeps in locals across its tone loop, kept here between steps.
 */
struct oracle_SoundRender
{
    const struct RSCache_SoundEffect* effect; /* borrowed */
    int codec;
    int sample_count;
    int reported_count;
    int allocated_count;
    int loop_start;
    int loop_end;
    bool loop_valid;
    int32_t* tone_samples;
    uint8_t* pcm;
    struct filter_ctx filter_scratch;
    /* The next tone slot to render. */
    int slot;
    /* The tone being rendered (`tone_active`), where it mixes in, and how far
     * its mix has got. */
    struct tone_run tone;
    bool tone_active;
    int tone_start;
    int tone_sample_count;
    int mix_cursor;
    /* Every tone is in: the bias pass (SYNTH only) up to here. */
    bool tones_done;
    int bias_cursor;
    bool finished;
};

static void
oracle_SoundRenderFree(struct oracle_SoundRender* render)
{
    if( !render )
        return;
    RSCACHE_FREE(render->pcm);
    RSCACHE_FREE(render->tone_samples);
    RSCACHE_FREE(render);
}

static struct oracle_SoundRender*
oracle_SoundRenderNew(
    const struct RSCache* cache,
    const struct RSCache_SoundEffect* effect)
{
    struct oracle_SoundRender* render;
    int duration;
    int max_tone_samples = 0;

    assert(effect);
    render = RSCACHE_CALLOC(1, sizeof(*render));
    if( !render )
        return NULL;
    render->effect = effect;
    render->codec = oracle_codec;

    duration = oracle_SoundEffectDurationMs(effect);
    render->sample_count = ms_to_samples(duration);
    if( duration <= 0 || render->sample_count <= 0 )
    {
        oracle_SoundRenderFree(render);
        return NULL;
    }

    render->loop_start = ms_to_samples(effect->loop_begin);
    render->loop_end = ms_to_samples(effect->loop_end);
    render->loop_valid = render->loop_start >= 0 && render->loop_end >= 0 &&
                         render->loop_end <= render->sample_count &&
                         render->loop_start < render->loop_end;

    /*
     * The WAVE generation's output is not always the natural length.
     *
     * Its length is `sampleCount + span * (loopCount - 1)`, and an unusable loop
     * range forces loopCount to 0 — which leaves `sampleCount - span`. So an
     * effect whose loop end runs past its own duration comes out *shorter* than
     * its tones (id 221 in cache254.lostcity loses 200ms of tail), and one whose
     * loop bounds are reversed comes out *longer*, padded with silence (id 383
     * gains 1.2s). Both are what the client plays, so both are reproduced: nine
     * of the 696 effects in that cache depend on it, and skipping it means every
     * one of the nine is a different length from the reference.
     *
     * The modern generation has no equivalent — it hands its loop points to the
     * mixer and always returns the natural length.
     */
    render->reported_count = render->sample_count;
    if( render->codec == RSCACHE_CODEC_SOUND_WAVE && !render->loop_valid )
        render->reported_count = render->sample_count - (render->loop_end - render->loop_start);
    if( render->reported_count <= 0 )
    {
        oracle_SoundRenderFree(render);
        return NULL;
    }
    render->allocated_count = render->reported_count > render->sample_count
                                  ? render->reported_count
                                  : render->sample_count;

    sound_tables_init();

    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        int need;
        if( !effect->tones[slot] )
            continue;
        need = ms_to_samples(effect->tones[slot]->length);
        if( need > max_tone_samples )
            max_tone_samples = need;
    }

    render->pcm = RSCACHE_MALLOC((size_t)render->allocated_count);
    render->tone_samples =
        max_tone_samples > 0 ? RSCACHE_MALLOC((size_t)max_tone_samples * sizeof(int32_t)) : NULL;
    if( !render->pcm || (max_tone_samples > 0 && !render->tone_samples) )
    {
        oracle_SoundRenderFree(render);
        return NULL;
    }

    /* Silence differs between the generations: WAVE mixes in a u8 buffer biased
     * by 128, SYNTH in a signed one. Both are normalised to u8 on the way out. */
    memset(
        render->pcm,
        render->codec == RSCACHE_CODEC_SOUND_WAVE ? 0x80 : 0x00,
        (size_t)render->allocated_count);
    memset(&render->filter_scratch, 0, sizeof(render->filter_scratch));
    return render;
}

/* Mix samples [mix_cursor, end) of the current tone into the PCM. */
static void
render_mix(
    struct oracle_SoundRender* render,
    int end)
{
    uint8_t* pcm = render->pcm;
    int32_t const* tone_samples = render->tone_samples;
    int const start = render->tone_start;

    if( render->codec == RSCACHE_CODEC_SOUND_WAVE )
    {
        /* Wrapping 8-bit add, as Client-TS's Uint8Array += does. */
        for( int sample = render->mix_cursor; sample < end; sample++ )
            pcm[sample + start] = (uint8_t)(pcm[sample + start] + (uint8_t)(tone_samples[sample] >> 8));
    }
    else
    {
        /* Clamping signed add (rt4). The buffer holds signed values until
         * the bias is applied at the end. */
        for( int sample = render->mix_cursor; sample < end; sample++ )
        {
            int mixed = (int8_t)pcm[sample + start] + (tone_samples[sample] >> 8);
            if( mixed < -128 )
                mixed = -128;
            else if( mixed > 127 )
                mixed = 127;
            pcm[sample + start] = (uint8_t)(int8_t)mixed;
        }
    }
    render->mix_cursor = end;
}

/* Start the next tone slot that renders anything; false when none is left. */
static bool
render_next_tone(struct oracle_SoundRender* render)
{
    const struct RSCache_SoundEffect* effect = render->effect;

    while( render->slot < RSCACHE_SOUND_TONES )
    {
        const struct RSCache_SoundTone* tone = effect->tones[render->slot++];
        int tone_sample_count;
        int start;
        if( !tone )
            continue;
        tone_sample_count = ms_to_samples(tone->length);
        start = ms_to_samples(tone->start);
        if( tone_sample_count <= 0 )
            continue;
        if( start + tone_sample_count > render->sample_count )
            tone_sample_count = render->sample_count - start;
        if( tone_sample_count <= 0 )
            continue;
        tone_run_begin(
            &render->tone, tone, tone_sample_count, tone->length, render->tone_samples,
            &render->filter_scratch);
        render->tone_active = true;
        render->tone_start = start;
        render->tone_sample_count = tone_sample_count;
        render->mix_cursor = 0;
        return true;
    }
    return false;
}

static bool
oracle_SoundRenderStep(
    struct oracle_SoundRender* render,
    int budget)
{
    assert(render);
    assert(budget > 0);
    while( !render->finished && budget > 0 )
    {
        if( !render->tones_done )
        {
            int n;

            if( !render->tone_active && !render_next_tone(render) )
            {
                render->tones_done = true;
                continue;
            }
            if( !tone_run_step(&render->tone, &budget) )
                continue;
            n = render->tone_sample_count - render->mix_cursor;
            if( n > budget )
                n = budget;
            budget -= n;
            render_mix(render, render->mix_cursor + n);
            if( render->mix_cursor >= render->tone_sample_count )
                render->tone_active = false;
            continue;
        }
        if( render->codec == RSCACHE_CODEC_SOUND_WAVE )
        {
            render->finished = true;
            break;
        }
        {
            /* signed -> unsigned bias */
            int n = render->allocated_count - render->bias_cursor;

            if( n > budget )
                n = budget;
            budget -= n;
            for( int sample = render->bias_cursor; sample < render->bias_cursor + n; sample++ )
                render->pcm[sample] = (uint8_t)(render->pcm[sample] ^ 0x80);
            render->bias_cursor += n;
            if( render->bias_cursor >= render->allocated_count )
                render->finished = true;
        }
    }
    return render->finished;
}

static void
oracle_SoundRenderTake(
    struct oracle_SoundRender* render,
    struct RSCache_SoundPcm* out)
{
    assert(render);
    assert(render->finished);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->loop_start = -1;
    out->loop_end = -1;
    out->samples = render->pcm;
    render->pcm = NULL;
    out->sample_count = render->reported_count;
    out->sample_rate = RSCACHE_SOUND_SAMPLE_RATE;
    if( render->loop_valid )
    {
        out->loop_start = render->loop_start;
        out->loop_end = render->loop_end;
    }
}

static bool
oracle_SoundEffectRender(
    const struct RSCache* cache,
    const struct RSCache_SoundEffect* effect,
    struct RSCache_SoundPcm* out)
{
    struct oracle_SoundRender* render;

    assert(out);
    memset(out, 0, sizeof(*out));
    out->loop_start = -1;
    out->loop_end = -1;
    assert(effect);
    render = oracle_SoundRenderNew(cache, effect);
    if( !render )
        return false;
    while( !oracle_SoundRenderStep(render, INT_MAX) )
        ;
    oracle_SoundRenderTake(render, out);
    oracle_SoundRenderFree(render);
    return true;
}

static bool
oracle_SoundPcmExpandLoops(
    struct RSCache_SoundPcm* pcm,
    int loop_count)
{
    int span;
    int total;
    int end_offset;
    uint8_t* grown;

    assert(pcm);
    if( !pcm->samples )
        return false;
    if( pcm->loop_start < 0 || pcm->loop_end <= pcm->loop_start )
        return true; /* no usable span; the render already accounted for it */

    span = pcm->loop_end - pcm->loop_start;

    /* The reference's length is `count + span * (loopCount - 1)`, so a repeat
     * count of zero *shortens* the clip by one span rather than playing it once.
     * Servers send at least 1, but reproducing it costs nothing and removes the
     * last place this differs from the reference by choice. */
    if( loop_count <= 0 )
    {
        pcm->sample_count = pcm->sample_count - span;
        if( pcm->sample_count < 0 )
            pcm->sample_count = 0;
        return true;
    }
    if( loop_count == 1 )
        return true;
    total = pcm->sample_count + span * (loop_count - 1);
    grown = RSCACHE_REALLOC(pcm->samples, (size_t)total);
    if( !grown )
        return false;
    pcm->samples = grown;

    /* Move the post-loop tail to the end, then stamp the loop body in behind
     * it (reference Wave.generate's expansion, descending so the growing copy
     * never overwrites a source byte it still needs). */
    end_offset = total - pcm->sample_count;
    for( int sample = pcm->sample_count - 1; sample >= pcm->loop_end; sample-- )
        grown[sample + end_offset] = grown[sample];
    for( int loop = 1; loop < loop_count; loop++ )
    {
        int offset = span * loop;
        for( int sample = pcm->loop_start; sample < pcm->loop_end; sample++ )
            grown[sample + offset] = grown[sample];
    }

    pcm->sample_count = total;
    return true;
}

static uint32_t
oracle_SoundPcmWriteWav(
    const struct RSCache_SoundPcm* pcm,
    uint8_t* out,
    uint32_t out_capacity)
{
    uint32_t needed;
    uint32_t offset = 0;

    assert(pcm);
    assert(out);
    if( !pcm->samples )
        return 0;
    needed = 44u + (uint32_t)pcm->sample_count;
    if( out_capacity < needed )
        return 0;

#define WAV_P4BE(v)                                                                                \
    do                                                                                             \
    {                                                                                              \
        out[offset++] = (uint8_t)((v) >> 24);                                                       \
        out[offset++] = (uint8_t)((v) >> 16);                                                       \
        out[offset++] = (uint8_t)((v) >> 8);                                                        \
        out[offset++] = (uint8_t)(v);                                                               \
    } while( 0 )
#define WAV_P4LE(v)                                                                                \
    do                                                                                             \
    {                                                                                              \
        out[offset++] = (uint8_t)(v);                                                               \
        out[offset++] = (uint8_t)((v) >> 8);                                                        \
        out[offset++] = (uint8_t)((v) >> 16);                                                       \
        out[offset++] = (uint8_t)((v) >> 24);                                                       \
    } while( 0 )
#define WAV_P2LE(v)                                                                                \
    do                                                                                             \
    {                                                                                              \
        out[offset++] = (uint8_t)(v);                                                               \
        out[offset++] = (uint8_t)((v) >> 8);                                                        \
    } while( 0 )

    WAV_P4BE(0x52494646u);                    /* "RIFF" */
    WAV_P4LE((uint32_t)pcm->sample_count + 36u);
    WAV_P4BE(0x57415645u);                    /* "WAVE" */
    WAV_P4BE(0x666D7420u);                    /* "fmt " */
    WAV_P4LE(16u);
    WAV_P2LE(1u);                             /* PCM */
    WAV_P2LE(1u);                             /* mono */
    WAV_P4LE((uint32_t)pcm->sample_rate);
    WAV_P4LE((uint32_t)pcm->sample_rate);     /* byte rate = rate * 1 * 1 */
    WAV_P2LE(1u);                             /* block align */
    WAV_P2LE(8u);                             /* bits per sample */
    WAV_P4BE(0x64617461u);                    /* "data" */
    WAV_P4LE((uint32_t)pcm->sample_count);
    memcpy(out + offset, pcm->samples, (size_t)pcm->sample_count);
    offset += (uint32_t)pcm->sample_count;

#undef WAV_P4BE
#undef WAV_P4LE
#undef WAV_P2LE
    return offset;
}

static void
oracle_SoundPcmRelease(struct RSCache_SoundPcm* pcm)
{
    if( !pcm )
        return;
    RSCACHE_FREE(pcm->samples);
    pcm->samples = NULL;
    pcm->sample_count = 0;
}

#include "rscache_fp_exact_end.h"

/* ---- END ORACLE sound_render.c ---- */

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ========================================================================= */
/* The test proper.                                                          */
/* ========================================================================= */

/* --- rng ------------------------------------------------------------------ */

static uint64_t t_rng_state = 0x9E3779B97F4A7C15ull;

static uint32_t
t_rand(void)
{
    uint64_t x = t_rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    t_rng_state = x;
    return (uint32_t)(x >> 16);
}

/* [0, n) */
static int
t_below(int n)
{
    return (int)(t_rand() % (uint32_t)n);
}

/* [lo, hi] */
static int
t_range(
    int lo,
    int hi)
{
    return lo + t_below(hi - lo + 1);
}

static bool
t_chance(int percent)
{
    return t_below(100) < percent;
}

/* --- combinations ---------------------------------------------------------- */

struct t_combo
{
    const char* name;
    const struct RSCache_SynthForm* synth;
    const struct RSCache_SynthMixer* mixer;
    int oracle_flags;
    int oracle_codec;
};

static const struct t_combo T_COMBOS[] = {
    { "v1+mix_v1", &RSCACHE_SYNTH_V1, &RSCACHE_SYNTH_MIX_V1, 0, RSCACHE_CODEC_SOUND_WAVE },
    { "v1+mix_v2", &RSCACHE_SYNTH_V1, &RSCACHE_SYNTH_MIX_V2, 0, RSCACHE_CODEC_SOUND_SYNTH },
    { "v2+mix_v1",
      &RSCACHE_SYNTH_V2,
      &RSCACHE_SYNTH_MIX_V1,
      RSCACHE_SOUND_HAS_FILTER,
      RSCACHE_CODEC_SOUND_WAVE },
    { "v2+mix_v2",
      &RSCACHE_SYNTH_V2,
      &RSCACHE_SYNTH_MIX_V2,
      RSCACHE_SOUND_HAS_FILTER,
      RSCACHE_CODEC_SOUND_SYNTH },
};
#define T_COMBO_COUNT ((int)(sizeof(T_COMBOS) / sizeof(T_COMBOS[0])))

/* A profile whose revision table states exactly `combo`'s forms, and the
 * oracle set to the same. */
static struct RSCache_Rev t_rev;
static struct RSCache t_profile;

static void
t_use_combo(const struct t_combo* combo)
{
    memset(&t_rev, 0, sizeof(t_rev));
    t_rev.name = combo->name;
    t_rev.sound.synth = combo->synth;
    t_rev.sound.pack = &RSCACHE_SYNTH_ARCHIVE_V1;
    t_rev.sound.mixer = combo->mixer;
    t_profile = RSCache_ProfileZero();
    t_profile.rev = &t_rev;
    oracle_flags = combo->oracle_flags;
    oracle_codec = combo->oracle_codec;
}

/* --- field comparison ------------------------------------------------------ */

static bool
t_env_eq(
    const struct RSCache_SoundEnvelope* a,
    const struct RSCache_SoundEnvelope* b)
{
    if( a->form != b->form || a->start != b->start || a->end != b->end ||
        a->stage_count != b->stage_count )
        return false;
    for( int i = 0; i < a->stage_count; i++ )
        if( a->times[i] != b->times[i] || a->levels[i] != b->levels[i] )
            return false;
    return true;
}

static bool
t_filter_eq(
    const struct RSCache_SoundFilter* a,
    const struct RSCache_SoundFilter* b)
{
    return memcmp(a->pairs, b->pairs, sizeof(a->pairs)) == 0 &&
           memcmp(a->inverse_gain, b->inverse_gain, sizeof(a->inverse_gain)) == 0 &&
           memcmp(a->octaves, b->octaves, sizeof(a->octaves)) == 0 &&
           memcmp(a->gain, b->gain, sizeof(a->gain)) == 0 && a->migrated == b->migrated &&
           t_env_eq(&a->envelope, &b->envelope) && a->has_envelope == b->has_envelope &&
           a->pairs_dropped == b->pairs_dropped;
}

static bool
t_tone_eq(
    const struct RSCache_SoundTone* a,
    const struct RSCache_SoundTone* b)
{
    return t_env_eq(&a->frequency_base, &b->frequency_base) &&
           t_env_eq(&a->amplitude_base, &b->amplitude_base) &&
           t_env_eq(&a->frequency_mod_rate, &b->frequency_mod_rate) &&
           t_env_eq(&a->frequency_mod_range, &b->frequency_mod_range) &&
           a->has_frequency_mod == b->has_frequency_mod &&
           t_env_eq(&a->amplitude_mod_rate, &b->amplitude_mod_rate) &&
           t_env_eq(&a->amplitude_mod_range, &b->amplitude_mod_range) &&
           a->has_amplitude_mod == b->has_amplitude_mod && t_env_eq(&a->release, &b->release) &&
           t_env_eq(&a->attack, &b->attack) && a->has_gate == b->has_gate &&
           memcmp(a->harmonic_volume, b->harmonic_volume, sizeof(a->harmonic_volume)) == 0 &&
           memcmp(a->harmonic_semitone, b->harmonic_semitone, sizeof(a->harmonic_semitone)) ==
               0 &&
           memcmp(a->harmonic_delay, b->harmonic_delay, sizeof(a->harmonic_delay)) == 0 &&
           a->harmonic_count == b->harmonic_count && a->reverb_delay == b->reverb_delay &&
           a->reverb_volume == b->reverb_volume && a->length == b->length &&
           a->start == b->start && t_filter_eq(&a->filter, &b->filter) &&
           a->has_filter == b->has_filter;
}

/* Both NULL, or both present and equal field for field incl. `_consumed`. */
static bool
t_effect_eq(
    const struct RSCache_SoundEffect* a,
    const struct RSCache_SoundEffect* b)
{
    if( !a || !b )
        return !a && !b;
    if( a->id != b->id || a->loop_begin != b->loop_begin || a->loop_end != b->loop_end ||
        a->_consumed != b->_consumed )
        return false;
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        if( !a->tones[slot] || !b->tones[slot] )
        {
            if( a->tones[slot] || b->tones[slot] )
                return false;
            continue;
        }
        if( !t_tone_eq(a->tones[slot], b->tones[slot]) )
            return false;
    }
    return true;
}

static bool
t_bank_eq(
    const struct RSCache_SoundBank* a,
    const struct RSCache_SoundBank* b)
{
    if( !a || !b )
        return !a && !b;
    if( a->count != b->count || a->order_count != b->order_count || a->_consumed != b->_consumed )
        return false;
    for( int i = 0; i < a->order_count; i++ )
        if( a->order[i] != b->order[i] )
            return false;
    for( int id = 0; id < a->count; id++ )
        if( !t_effect_eq(a->effects[id], b->effects[id]) )
            return false;
    return true;
}

/* --- record generator ------------------------------------------------------ */

#define T_RECORD_MAX 16384

/* A generated record: its bytes, and what the generator knows about it. */
struct t_record
{
    uint8_t bytes[T_RECORD_MAX];
    int size;
    /* Some filter declared more than RSCACHE_SOUND_FILTER_PAIRS pairs: the
     * decode drops them, so a re-encode cannot reproduce the bytes. */
    bool dropped;
};

static void
t_gen_envelope(
    struct RSCache_Buffer* b,
    bool nonzero_form)
{
    int stages = t_below(7);
    p1(b, nonzero_form ? t_range(1, 4) : t_below(5));
    p4_1234(b, t_range(-2000, 100000));
    p4_1234(b, t_range(-2000, 100000));
    p1(b, stages);
    for( int i = 0; i < stages; i++ )
    {
        p2_12(b, t_chance(20) ? 65535 : t_below(65536));
        p2_12(b, t_below(65536));
    }
}

static void
t_gen_pair(struct RSCache_Buffer* b)
{
    if( t_chance(40) )
    {
        p1(b, 0);
        return;
    }
    /* A present pair is told apart by its first envelope's non-zero form. */
    t_gen_envelope(b, true);
    t_gen_envelope(b, false);
}

static void
t_gen_filter(
    struct RSCache_Buffer* b,
    bool* dropped)
{
    int declared[2];
    int inverse_gain[2];
    int migrated;

    if( t_chance(20) )
    {
        p1(b, 0);
        return;
    }
    if( t_chance(10) )
    {
        /* Past the four the reference holds: consumed, then dropped. */
        declared[0] = t_below(16);
        declared[1] = t_below(16);
    }
    else
    {
        declared[0] = t_below(5);
        declared[1] = t_below(5);
    }
    if( declared[0] > RSCACHE_SOUND_FILTER_PAIRS || declared[1] > RSCACHE_SOUND_FILTER_PAIRS )
        *dropped = true;
    p1(b, (declared[0] << 4) | declared[1]);
    if( declared[0] == 0 && declared[1] == 0 )
        return;
    inverse_gain[0] = t_below(65536);
    inverse_gain[1] = t_chance(50) ? inverse_gain[0] : t_below(65536);
    migrated = t_chance(40) ? 0 : t_below(256);
    p2_12(b, inverse_gain[0]);
    p2_12(b, inverse_gain[1]);
    p1(b, migrated);
    for( int dir = 0; dir < 2; dir++ )
        for( int pair = 0; pair < declared[dir]; pair++ )
        {
            p2_12(b, t_below(65536)); /* octave */
            p2_12(b, t_below(20000)); /* gain: keep the IIR from running away */
        }
    for( int dir = 0; dir < 2; dir++ )
        for( int pair = 0; pair < declared[dir]; pair++ )
            if( (migrated & ((1 << (dir * 4)) << pair)) != 0 )
            {
                p2_12(b, t_below(65536));
                p2_12(b, t_below(20000));
            }
    if( migrated != 0 || inverse_gain[1] != inverse_gain[0] )
    {
        int stages = t_below(6);
        p1(b, stages);
        for( int i = 0; i < stages; i++ )
        {
            p2_12(b, t_below(65536));
            p2_12(b, t_below(65536));
        }
    }
}

/* One tone; returns its start + length in ms. */
static int
t_gen_tone(
    struct RSCache_Buffer* b,
    bool filter,
    bool* dropped)
{
    int harmonics = t_below(11);
    int length;
    int start;

    t_gen_envelope(b, true); /* frequency base: a present tone's first byte */
    t_gen_envelope(b, false);
    t_gen_pair(b);
    t_gen_pair(b);
    t_gen_pair(b);
    for( int h = 0; h < harmonics; h++ )
    {
        psmart1or2(b, t_chance(10) ? t_range(1, 32767) : t_range(1, 200));
        psmart1or2s(b, t_chance(20) ? t_range(-16384, 16383) : t_range(-64, 63));
        psmart1or2(b, t_chance(10) ? t_range(0, 32767) : t_range(0, 60));
    }
    if( harmonics < RSCACHE_SOUND_HARMONICS )
        psmart1or2(b, 0);
    psmart1or2(b, t_chance(40) ? 0 : t_range(0, 300));
    psmart1or2(b, t_chance(10) ? 0 : t_range(0, 150));
    length = t_chance(10) ? t_below(12) : t_range(0, 500);
    start = t_chance(30) ? 0 : t_range(0, 300);
    p2_12(b, length);
    p2_12(b, start);
    if( filter )
        t_gen_filter(b, dropped);
    return start + length;
}

static void
t_gen_record(
    struct t_record* r,
    bool filter)
{
    struct RSCache_Buffer b;
    int duration = 0;
    int mode;
    int begin;
    int end;

    RSCache_BufferInit(&b, r->bytes, T_RECORD_MAX);
    r->dropped = false;
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        int span;
        if( t_chance(55) )
        {
            p1(&b, 0);
            continue;
        }
        span = t_gen_tone(&b, filter, &r->dropped);
        if( span > duration )
            duration = span;
    }
    mode = t_below(6);
    if( mode == 0 || duration <= 1 )
    {
        begin = 0;
        end = 0;
    }
    else if( mode == 1 )
    {
        /* valid: inside the effect */
        begin = t_below(duration - 1);
        end = t_range(begin + 1, duration);
    }
    else if( mode == 2 )
    {
        /* end past the duration */
        begin = t_below(duration);
        end = duration + t_range(1, 300);
    }
    else if( mode == 3 )
    {
        /* reversed */
        end = t_below(duration);
        begin = t_range(end + 1, duration + 200);
    }
    else if( mode == 4 )
    {
        begin = end = t_below(duration + 1);
    }
    else
    {
        begin = t_below(65536);
        end = t_below(65536);
    }
    p2_12(&b, begin);
    p2_12(&b, end);
    r->size = (int)RSCache_BufferLength(&b);
}

/* An exact-size heap copy of the first `size` bytes, so any read past the
 * span is an over-read a sanitizer reports. Never NULL (size 0 too). */
static char*
t_copy(
    const uint8_t* data,
    int size)
{
    char* copy = malloc(size > 0 ? (size_t)size : 1u);
    assert(copy);
    if( size > 0 )
        memcpy(copy, data, (size_t)size);
    return copy;
}

/* --- render comparison ----------------------------------------------------- */

static int t_render_mismatches = 0;

static bool
t_pcm_eq(
    bool ok_a,
    const struct RSCache_SoundPcm* a,
    bool ok_b,
    const struct RSCache_SoundPcm* b)
{
    if( ok_a != ok_b )
        return false;
    if( !ok_a )
        return true;
    return a->sample_count == b->sample_count && a->sample_rate == b->sample_rate &&
           a->loop_start == b->loop_start && a->loop_end == b->loop_end &&
           (a->sample_count <= 0 || memcmp(a->samples, b->samples, (size_t)a->sample_count) == 0);
}

/* The new renderer, stepped at `budget`; answers the number of steps taken
 * (0 when New refused the effect). */
static int
t_new_stepped(
    const struct RSCache_SoundEffect* effect,
    int budget,
    struct RSCache_SoundPcm* out)
{
    struct RSCache_SoundRender* render = RSCache_SoundRenderNew(&t_profile, effect);
    int steps = 0;
    memset(out, 0, sizeof(*out));
    if( !render )
        return 0;
    do
        steps++;
    while( !RSCache_SoundRenderStep(render, budget) );
    RSCache_SoundRenderTake(render, out);
    RSCache_SoundRenderFree(render);
    return steps;
}

static int
t_old_stepped(
    const struct RSCache_SoundEffect* effect,
    int budget,
    struct RSCache_SoundPcm* out)
{
    struct oracle_SoundRender* render = oracle_SoundRenderNew(NULL, effect);
    int steps = 0;
    memset(out, 0, sizeof(*out));
    if( !render )
        return 0;
    do
        steps++;
    while( !oracle_SoundRenderStep(render, budget) );
    oracle_SoundRenderTake(render, out);
    oracle_SoundRenderFree(render);
    return steps;
}

/* One effect under the current combo: the one-call render and, when
 * `stepped`, the stepped one at every budget. */
static void
t_compare_render(
    const struct RSCache_SoundEffect* effect,
    bool budget_one)
{
    static const int budgets[] = { 1, 7, 1000, INT_MAX };
    struct RSCache_SoundPcm old_pcm;
    struct RSCache_SoundPcm new_pcm;
    bool old_ok = oracle_SoundEffectRender(NULL, effect, &old_pcm);
    bool new_ok = RSCache_SoundEffectRender(&t_profile, effect, &new_pcm);
    bool same = t_pcm_eq(old_ok, &old_pcm, new_ok, &new_pcm);

    RSCACHE_CHECK(same);
    if( !same )
        t_render_mismatches++;
    oracle_SoundPcmRelease(&old_pcm);
    RSCache_SoundPcmRelease(&new_pcm);

    for( size_t i = 0; i < sizeof(budgets) / sizeof(budgets[0]); i++ )
    {
        int old_steps;
        int new_steps;
        if( budgets[i] == 1 && !budget_one )
            continue;
        old_steps = t_old_stepped(effect, budgets[i], &old_pcm);
        new_steps = t_new_stepped(effect, budgets[i], &new_pcm);
        RSCACHE_CHECK_EQ(new_steps, old_steps);
        same = t_pcm_eq(old_steps > 0, &old_pcm, new_steps > 0, &new_pcm);
        RSCACHE_CHECK(same);
        if( !same || new_steps != old_steps )
            t_render_mismatches++;
        oracle_SoundPcmRelease(&old_pcm);
        RSCache_SoundPcmRelease(&new_pcm);
    }
}

/* --- records ---------------------------------------------------------------- */

#define T_RECORDS 240

static struct t_record t_records[T_RECORDS];

static void
t_test_records(
    const struct t_combo* decode_combo,
    int* out_rendered)
{
    int exact = 0;
    int dropped = 0;
    int mismatches = 0;
    bool filter = decode_combo->oracle_flags != 0;

    for( int i = 0; i < T_RECORDS; i++ )
    {
        struct t_record* r = &t_records[i];
        struct RSCache_SoundEffect* old_effect;
        struct RSCache_SoundEffect* new_effect;
        struct RSCache_SoundEffect* old_of_new;
        char* data;
        uint32_t old_bound;
        uint32_t new_bound;
        uint8_t* old_bytes;
        uint8_t* new_bytes;
        uint32_t old_size;
        uint32_t new_size;

        t_gen_record(r, filter);
        t_use_combo(decode_combo);
        data = t_copy(r->bytes, r->size);
        old_effect = oracle_SoundEffectNewDecode(NULL, data, r->size);
        new_effect = RSCache_SoundEffectNewDecode(&t_profile, data, r->size);
        RSCACHE_CHECK(new_effect != NULL);
        RSCACHE_CHECK(t_effect_eq(old_effect, new_effect));
        if( !new_effect || !t_effect_eq(old_effect, new_effect) )
        {
            mismatches++;
            oracle_SoundEffectFree(old_effect);
            RSCache_SoundEffectFree(new_effect);
            free(data);
            continue;
        }
        RSCACHE_CHECK_EQ(new_effect->_consumed, r->size);

        old_bound = oracle_SoundEffectEncodeBound(old_effect);
        new_bound = RSCache_SoundEffectEncodeBound(new_effect);
        RSCACHE_CHECK_EQ(new_bound, old_bound);
        old_bytes = malloc(old_bound);
        new_bytes = malloc(new_bound);
        assert(old_bytes);
        assert(new_bytes);
        old_size = oracle_SoundEffectEncode(NULL, old_effect, old_bytes, old_bound);
        new_size = RSCache_SoundEffectEncode(&t_profile, new_effect, new_bytes, new_bound);
        RSCACHE_CHECK_EQ(new_size, old_size);
        RSCACHE_CHECK(new_size == old_size && memcmp(new_bytes, old_bytes, new_size) == 0);
        /* Too small a buffer: both refuse. */
        RSCACHE_CHECK_EQ(
            RSCache_SoundEffectEncode(&t_profile, new_effect, new_bytes, new_bound - 1),
            oracle_SoundEffectEncode(NULL, old_effect, old_bytes, old_bound - 1));
        new_size = RSCache_SoundEffectEncode(&t_profile, new_effect, new_bytes, new_bound);
        if( r->dropped )
            dropped++;
        else if( new_size == (uint32_t)r->size && memcmp(new_bytes, r->bytes, new_size) == 0 )
            exact++;
        else
            RSCACHE_CHECK(!"re-encode of a record with no dropped pairs differs");

        /* The new bytes, read by the old decoder, give the new decode back
         * (a dropped-pair record re-reads without its dropped pairs). */
        old_of_new = oracle_SoundEffectNewDecode(NULL, (char*)new_bytes, (int)new_size);
        RSCACHE_CHECK(old_of_new != NULL);
        if( old_of_new && !r->dropped )
            RSCACHE_CHECK(t_effect_eq(old_of_new, new_effect));
        oracle_SoundEffectFree(old_of_new);

        for( int c = 0; c < T_COMBO_COUNT; c++ )
        {
            if( T_COMBOS[c].synth != decode_combo->synth )
                continue;
            t_use_combo(&T_COMBOS[c]);
            t_compare_render(new_effect, i % 16 == 0);
            (*out_rendered)++;
        }

        free(old_bytes);
        free(new_bytes);
        oracle_SoundEffectFree(old_effect);
        RSCache_SoundEffectFree(new_effect);
        free(data);
    }
    printf(
        "   %-10s records=%d byte_exact=%d with_dropped_pairs=%d decode_mismatches=%d\n",
        decode_combo->synth->name,
        T_RECORDS,
        exact,
        dropped,
        mismatches);
    RSCACHE_CHECK_EQ(exact + dropped, T_RECORDS);
    RSCACHE_CHECK(filter ? dropped > 0 : dropped == 0);
}

/* --- wrapping arithmetic (Fix 13) -------------------------------------------
 *
 * The reference's filter accumulator and reverb are Java int arithmetic, which
 * wraps; the C port wrote them as plain int `+=`/`-=`/`*`, which is undefined
 * once they overflow (UBSan: sound_render.c, the filter's steady and tail
 * feedback sums and the reverb product). They now go through wrap_add /
 * wrap_sub / wrap_mul. These records are built to overflow both: ten
 * harmonics near full volume (samples ~1e8), a reverb volume up to 32767 and a
 * filter on every tone. The PCM must still equal the oracle's bit for bit, and
 * under -fsanitize=undefined no report may name src/ (the oracle's own copy in
 * this file still overflows, by design).
 */
static void
t_gen_loud_record(struct t_record* r)
{
    struct RSCache_Buffer b;
    bool dropped = false;

    RSCache_BufferInit(&b, r->bytes, T_RECORD_MAX);
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
    {
        if( slot >= 2 )
        {
            p1(&b, 0);
            continue;
        }
        /* frequency base: a waveform, then a sweep */
        p1(&b, t_range(1, 4));
        p4_1234(&b, t_range(100, 30000));
        p4_1234(&b, t_range(100, 30000));
        p1(&b, 2);
        p2_12(&b, 0);
        p2_12(&b, 65535);
        p2_12(&b, 65535);
        p2_12(&b, 65535);
        /* amplitude base: full level throughout */
        p1(&b, 1);
        p4_1234(&b, 0);
        p4_1234(&b, 0);
        p1(&b, 2);
        p2_12(&b, 0);
        p2_12(&b, 65535);
        p2_12(&b, 65535);
        p2_12(&b, 65535);
        p1(&b, 0); /* no frequency modulation */
        p1(&b, 0); /* no amplitude modulation */
        p1(&b, 0); /* no gate */
        for( int h = 0; h < RSCACHE_SOUND_HARMONICS; h++ )
        {
            psmart1or2(&b, t_range(20000, 32767));
            psmart1or2s(&b, t_range(-64, 63));
            psmart1or2(&b, t_range(0, 20));
        }
        psmart1or2(&b, t_range(1, 60));      /* reverb delay */
        psmart1or2(&b, t_range(100, 32767)); /* reverb volume */
        p2_12(&b, t_range(50, 300));              /* length */
        p2_12(&b, 0);                             /* start */
        t_gen_filter(&b, &dropped);
    }
    p2_12(&b, 0);
    p2_12(&b, 0);
    r->size = (int)RSCache_BufferLength(&b);
    r->dropped = dropped;
}

static void
t_test_wrapping(void)
{
    struct t_record r;
    int rendered = 0;
    int before = t_render_mismatches;

    for( int i = 0; i < 48; i++ )
    {
        t_use_combo(&T_COMBOS[3]);
        t_gen_loud_record(&r);
        char* data = t_copy(r.bytes, r.size);
        struct RSCache_SoundEffect* effect = RSCache_SoundEffectNewDecode(&t_profile, data, r.size);
        RSCACHE_CHECK(effect != NULL);
        if( effect )
        {
            for( int c = 0; c < T_COMBO_COUNT; c++ )
            {
                if( T_COMBOS[c].synth != &RSCACHE_SYNTH_V2 )
                    continue;
                t_use_combo(&T_COMBOS[c]);
                t_compare_render(effect, i % 8 == 0);
                rendered++;
            }
        }
        RSCache_SoundEffectFree(effect);
        free(data);
    }
    printf("   loud records rendered=%d mismatches=%d\n", rendered, t_render_mismatches - before);
    RSCACHE_CHECK_EQ(t_render_mismatches, before);
}

/* --- truncation and garbage ------------------------------------------------- */

/* Decode `size` bytes of `data` (copied exact-size) with both; the results
 * must agree. Answers whether the new decode succeeded. */
static bool
t_decode_both(
    const uint8_t* data,
    int size)
{
    char* copy = t_copy(data, size);
    struct RSCache_SoundEffect* old_effect = oracle_SoundEffectNewDecode(NULL, copy, size);
    struct RSCache_SoundEffect* new_effect = RSCache_SoundEffectNewDecode(&t_profile, copy, size);
    bool same = t_effect_eq(old_effect, new_effect);
    bool ok = new_effect != NULL;

    RSCACHE_CHECK(same);
    if( !same )
        printf("   decode disagrees at size %d (old %s, new %s)\n", size,
               old_effect ? "ok" : "NULL", new_effect ? "ok" : "NULL");
    oracle_SoundEffectFree(old_effect);
    RSCache_SoundEffectFree(new_effect);
    free(copy);
    return ok;
}

static bool
t_bank_decode_both(
    const uint8_t* data,
    int size)
{
    char* copy = t_copy(data, size);
    struct RSCache_SoundBank* old_bank = oracle_SoundBankNewDecode(NULL, copy, size);
    struct RSCache_SoundBank* new_bank = RSCache_SoundBankNewDecode(&t_profile, copy, size);
    bool same = t_bank_eq(old_bank, new_bank);
    bool ok = new_bank != NULL;

    RSCACHE_CHECK(same);
    if( !same )
        printf("   bank decode disagrees at size %d\n", size);
    oracle_SoundBankFree(old_bank);
    RSCache_SoundBankFree(new_bank);
    free(copy);
    return ok;
}

static void
t_test_short(const struct t_combo* combo)
{
    int prefixes = 0;
    int prefix_ok = 0;
    int garbage = 0;
    int garbage_ok = 0;
    int mutated = 0;
    int mutated_ok = 0;
    uint8_t scratch[600];

    t_use_combo(combo);
    for( int i = 0; i < 48; i++ )
    {
        struct t_record* r = &t_records[0];
        t_gen_record(r, combo->oracle_flags != 0);
        for( int size = 0; size <= r->size; size++ )
        {
            prefixes++;
            if( t_decode_both(r->bytes, size) )
                prefix_ok++;
        }
        RSCACHE_CHECK(t_decode_both(r->bytes, r->size));
        /* Single-byte mutations of a valid record. */
        for( int m = 0; m < 64; m++ )
        {
            uint8_t saved;
            int at = t_below(r->size);
            saved = r->bytes[at];
            r->bytes[at] = (uint8_t)t_rand();
            mutated++;
            if( t_decode_both(r->bytes, r->size - t_below(3)) )
                mutated_ok++;
            r->bytes[at] = saved;
        }
    }
    for( int i = 0; i < 3000; i++ )
    {
        int size = t_below((int)sizeof(scratch));
        for( int k = 0; k < size; k++ )
            scratch[k] = (uint8_t)(t_chance(30) ? 0 : t_rand());
        garbage++;
        if( t_decode_both(scratch, size) )
            garbage_ok++;
    }
    printf(
        "   %-10s prefixes=%d (decoded %d) mutated=%d (decoded %d) garbage=%d (decoded %d)\n",
        combo->synth->name,
        prefixes,
        prefix_ok,
        mutated,
        mutated_ok,
        garbage,
        garbage_ok);
    /* A strict prefix of a record never decodes: only the 48 whole ones do. */
    RSCACHE_CHECK_EQ(prefix_ok, 48);
}

/* --- banks ------------------------------------------------------------------ */

static void
t_test_banks(const struct t_combo* combo)
{
    static uint8_t bank_bytes[T_RECORD_MAX * 8];
    int banks = 0;
    int exact = 0;
    int with_dup = 0;

    t_use_combo(combo);
    for( int i = 0; i < 40; i++ )
    {
        struct RSCache_Buffer b;
        int records = t_below(8);
        bool dup = false;
        bool dropped = false;
        int ids[8];
        char* copy;
        struct RSCache_SoundBank* old_bank;
        struct RSCache_SoundBank* new_bank;

        RSCache_BufferInit(&b, bank_bytes, sizeof(bank_bytes));
        for( int k = 0; k < records; k++ )
        {
            struct t_record* r = &t_records[k];
            ids[k] = t_chance(10) && k > 0 ? ids[t_below(k)] : t_below(3000);
            for( int j = 0; j < k; j++ )
                if( ids[j] == ids[k] )
                    dup = true;
            t_gen_record(r, combo->oracle_flags != 0);
            dropped = dropped || r->dropped;
            p2_12(&b, ids[k]);
            memcpy(bank_bytes + b.position, r->bytes, (size_t)r->size);
            b.position += (uint32_t)r->size;
        }
        p2_12(&b, 65535);

        copy = t_copy(bank_bytes, (int)b.position);
        old_bank = oracle_SoundBankNewDecode(NULL, copy, (int)b.position);
        new_bank = RSCache_SoundBankNewDecode(&t_profile, copy, (int)b.position);
        RSCACHE_CHECK(new_bank != NULL);
        RSCACHE_CHECK(t_bank_eq(old_bank, new_bank));
        if( new_bank )
        {
            uint32_t old_bound = oracle_SoundBankEncodeBound(old_bank);
            uint32_t new_bound = RSCache_SoundBankEncodeBound(new_bank);
            uint8_t* old_out = malloc(old_bound);
            uint8_t* new_out = malloc(new_bound);
            uint32_t old_size;
            uint32_t new_size;

            assert(old_out);
            assert(new_out);
            RSCACHE_CHECK_EQ(new_bank->_consumed, (int)b.position);
            RSCACHE_CHECK_EQ(new_bank->order_count, records);
            for( int k = 0; k < new_bank->order_count && k < records; k++ )
                RSCACHE_CHECK_EQ(new_bank->order[k], ids[k]);
            new_size = RSCache_SoundBankEncode(&t_profile, new_bank, new_out, new_bound);
            RSCACHE_CHECK(new_size > 0);
            if( dup )
            {
                /* A duplicate id: `order` names it twice and both entries
                 * encode the last record. The old bound counted it once and
                 * the old encode asserted writing past it, so there is no
                 * oracle to compare with; the new bound covers it, and the
                 * bytes decode back to the same bank. */
                struct RSCache_SoundBank* again;
                RSCACHE_CHECK(new_bound >= old_bound);
                again = RSCache_SoundBankNewDecode(&t_profile, (char*)new_out, (int)new_size);
                RSCACHE_CHECK(again != NULL);
                if( again && !dropped ) /* dropped pairs do not re-read */
                {
                    again->_consumed = new_bank->_consumed;
                    RSCACHE_CHECK(t_bank_eq(again, new_bank));
                }
                RSCache_SoundBankFree(again);
            }
            else
            {
                RSCACHE_CHECK_EQ(new_bound, old_bound);
                old_size = oracle_SoundBankEncode(NULL, old_bank, old_out, old_bound);
                RSCACHE_CHECK_EQ(new_size, old_size);
                RSCACHE_CHECK(new_size == old_size && memcmp(new_out, old_out, new_size) == 0);
            }
            if( !dup && !dropped )
            {
                RSCACHE_CHECK(new_size == b.position && memcmp(new_out, bank_bytes, new_size) == 0);
                if( new_size == b.position && memcmp(new_out, bank_bytes, new_size) == 0 )
                    exact++;
            }
            free(old_out);
            free(new_out);
        }
        if( dup )
            with_dup++;
        banks++;
        oracle_SoundBankFree(old_bank);
        RSCache_SoundBankFree(new_bank);
        free(copy);

        /* Every prefix of the first few banks: same failure from both. */
        if( i < 6 )
            for( int size = 0; size < (int)b.position; size++ )
                RSCACHE_CHECK(!t_bank_decode_both(bank_bytes, size));
    }
    printf(
        "   %-10s banks=%d byte_exact=%d with_duplicate_ids=%d\n",
        combo->synth->name,
        banks,
        exact,
        with_dup);
}

/* --- slots ------------------------------------------------------------------ */

/* What the old Flags/CodecVersion said, as the forms they meant. */
static void
t_check_slots_against_oracle(
    const struct RSCache* profile,
    const struct RSCache_SoundSlots* slots)
{
    int flags = oracle_SoundFlags(profile);
    int codec = oracle_SoundCodecVersion(profile);
    RSCACHE_CHECK(
        slots->synth == ((flags & RSCACHE_SOUND_HAS_FILTER) ? &RSCACHE_SYNTH_V2 : &RSCACHE_SYNTH_V1));
    RSCACHE_CHECK(
        slots->mixer ==
        (codec == RSCACHE_CODEC_SOUND_WAVE ? &RSCACHE_SYNTH_MIX_V1 : &RSCACHE_SYNTH_MIX_V2));
    RSCACHE_CHECK(
        slots->pack ==
        (RSCache_IsDat1(profile) ? &RSCACHE_SYNTH_BANK_V1 : &RSCACHE_SYNTH_ARCHIVE_V1));
}

static void
t_test_slots(void)
{
    static const int games[] = { RSCACHE_GAME_UNSET, RSCACHE_GAME_OLDSCHOOL, RSCACHE_GAME_RS2 };
    static const int epochs[] = { RSCACHE_EPOCH_UNSET, RSCACHE_EPOCH_DAT1, RSCACHE_EPOCH_DAT2 };
    static const int revisions[] = { RSCACHE_REVISION_UNKNOWN, 1, 225, 254, 288, 289, 290,
                                     376, 377, 378, 530, 643, 727 };
    int swept = 0;

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* rev = rscache_revs[i];
        struct RSCache profile = RSCache_ProfileZero();

        RSCACHE_CHECK(rev->sound.synth != NULL);
        RSCACHE_CHECK(rev->sound.pack != NULL);
        RSCACHE_CHECK(rev->sound.mixer != NULL);
        profile.game = rev->game;
        profile.epoch = rev->epoch;
        profile.revision = rev->revision;
        profile.quirks = rev->quirks;
        /* The table states exactly what the old derivation gave its profile. */
        t_check_slots_against_oracle(&profile, &rev->sound);
        /* The bridge (rev NULL) gives the same forms as the table. */
        RSCACHE_CHECK(RSCache_SoundSlotsFor(&profile)->synth == rev->sound.synth);
        RSCACHE_CHECK(RSCache_SoundSlotsFor(&profile)->pack == rev->sound.pack);
        RSCACHE_CHECK(RSCache_SoundSlotsFor(&profile)->mixer == rev->sound.mixer);
        /* With rev set, the table is what answers. */
        profile.rev = rev;
        RSCACHE_CHECK(RSCache_SoundSlotsFor(&profile) == &rev->sound);
        printf(
            "   %-16s %s + %s + %s\n",
            rev->name,
            rev->sound.synth->name,
            rev->sound.pack->name,
            rev->sound.mixer->name);
    }

    /* The bridge over hand-built profiles, incl. a group revision the old
     * derivation would have consulted only with a known threshold (never). */
    for( size_t g = 0; g < sizeof(games) / sizeof(games[0]); g++ )
        for( size_t e = 0; e < sizeof(epochs) / sizeof(epochs[0]); e++ )
            for( size_t r = 0; r < sizeof(revisions) / sizeof(revisions[0]); r++ )
                for( int group = 0; group < 2; group++ )
                {
                    struct RSCache profile = RSCache_ProfileZero();
                    profile.game = games[g];
                    profile.epoch = epochs[e];
                    profile.revision = revisions[r];
                    if( group )
                        RSCache_ProfileSetGroupRevision(&profile, RSCACHE_TYPE_SOUND, 400);
                    t_check_slots_against_oracle(&profile, RSCache_SoundSlotsFor(&profile));
                    swept++;
                }
    printf("   legacy-profile bridge: %d hand-built profiles agree with the old derivation\n",
           swept);
}

/* --- the real cache ---------------------------------------------------------- */

static void
t_test_cache254(void)
{
    char path[512];
    struct RSCache_Dat1Disk* disk;
    struct RSCache_Dat1DiskArchive* archive;
    struct RSCache_FileListDat* jagfile;
    int index;
    char* data;
    int size;
    struct RSCache profiles[2];
    const char* profile_names[2] = { "lc254 table", "hand-built 254 (bridge)" };

    snprintf(path, sizeof(path), "%s/%s", RSCACHE_TEST_REPO_ROOT, "cache254.lostcity");
    disk = RSCache_Dat1DiskNewFromDirectory(path);
    if( !disk )
    {
        printf("   SKIP cache254.lostcity: not present\n");
        return;
    }
    archive = RSCache_Dat1DiskArchiveNewLoad(
        disk, RSCACHE_DAT1_DISK_TABLE_CONFIGS, RSCACHE_DAT1_CONFIG_SOUND_EFFECTS);
    RSCACHE_CHECK(archive != NULL);
    jagfile = archive ? RSCache_FileListDatNewFromDecode(archive->data, archive->data_size) : NULL;
    RSCACHE_CHECK(jagfile != NULL);
    index = jagfile ? RSCache_FileListDatFindFileByName(jagfile, "sounds.dat") : -1;
    RSCACHE_CHECK(index >= 0);
    if( index < 0 )
        goto done;
    size = jagfile->file_sizes[index];
    data = t_copy((const uint8_t*)jagfile->files[index], size);

    profiles[0] = RSCache_ProfileDat1Lc254();
    RSCACHE_CHECK(profiles[0].rev == &RSCACHE_REV_LC254);
    profiles[1] = RSCache_ProfileZero();
    profiles[1].game = RSCACHE_GAME_RS2;
    profiles[1].epoch = RSCACHE_EPOCH_DAT1;
    profiles[1].revision = 254;

    oracle_flags = 0;
    oracle_codec = RSCACHE_CODEC_SOUND_WAVE;
    for( int p = 0; p < 2; p++ )
    {
        struct RSCache_SoundBank* old_bank = oracle_SoundBankNewDecode(NULL, data, size);
        struct RSCache_SoundBank* new_bank = RSCache_SoundBankNewDecode(&profiles[p], data, size);
        int effects = 0;
        int same_pcm = 0;
        int records = 0;
        int record_prefixes = 0;
        uint32_t bound;
        uint8_t* out;
        uint32_t written;

        RSCACHE_CHECK(new_bank != NULL);
        RSCACHE_CHECK(t_bank_eq(old_bank, new_bank));
        if( !new_bank )
        {
            oracle_SoundBankFree(old_bank);
            continue;
        }
        RSCACHE_CHECK_EQ(new_bank->_consumed, size);
        bound = RSCache_SoundBankEncodeBound(new_bank);
        out = malloc(bound);
        assert(out);
        written = RSCache_SoundBankEncode(&profiles[p], new_bank, out, bound);
        RSCACHE_CHECK_EQ(written, (uint32_t)size);
        RSCACHE_CHECK(written == (uint32_t)size && memcmp(out, data, (size_t)size) == 0);

        for( int id = 0; id < new_bank->count; id++ )
        {
            struct RSCache_SoundPcm old_pcm;
            struct RSCache_SoundPcm new_pcm;
            bool old_ok;
            bool new_ok;
            const struct RSCache_SoundEffect* effect = new_bank->effects[id];
            if( !effect )
                continue;
            effects++;
            old_ok = oracle_SoundEffectRender(NULL, effect, &old_pcm);
            new_ok = RSCache_SoundEffectRender(&profiles[p], effect, &new_pcm);
            if( t_pcm_eq(old_ok, &old_pcm, new_ok, &new_pcm) )
                same_pcm++;
            oracle_SoundPcmRelease(&old_pcm);
            RSCache_SoundPcmRelease(&new_pcm);

            /* Every prefix of a sample of the real records, as lone records. */
            if( p == 0 && id % 12 == 0 )
            {
                uint32_t record_bound = RSCache_SoundEffectEncodeBound(effect);
                uint8_t* record = malloc(record_bound);
                uint32_t record_size;
                assert(record);
                record_size =
                    RSCache_SoundEffectEncode(&profiles[p], effect, record, record_bound);
                t_profile = profiles[p];
                for( uint32_t k = 0; k < record_size; k++ )
                {
                    record_prefixes++;
                    RSCACHE_CHECK(!t_decode_both(record, (int)k));
                }
                RSCACHE_CHECK(t_decode_both(record, (int)record_size));
                records++;
                free(record);
            }
        }
        printf(
            "   %-26s effects=%d bytes=%d byte_exact=%s pcm_identical=%d sampled_records=%d "
            "prefixes=%d\n",
            profile_names[p],
            effects,
            new_bank->_consumed,
            written == (uint32_t)size && memcmp(out, data, (size_t)size) == 0 ? "yes" : "NO",
            same_pcm,
            records,
            record_prefixes);
        RSCACHE_CHECK_EQ(effects, 696);
        RSCACHE_CHECK_EQ(same_pcm, effects);

        free(out);
        oracle_SoundBankFree(old_bank);
        RSCache_SoundBankFree(new_bank);
    }

    /* Prefixes of the whole bank: the first 2 KB byte by byte, then a sample. */
    t_profile = profiles[0];
    for( int k = 0; k < 2048 && k < size; k++ )
        RSCACHE_CHECK(!t_bank_decode_both((const uint8_t*)data, k));
    for( int k = 0; k < 64; k++ )
        RSCACHE_CHECK(!t_bank_decode_both((const uint8_t*)data, t_below(size)));
    free(data);

done:
    RSCache_FileListDatFree(jagfile);
    RSCache_Dat1DiskArchiveFree(archive);
    RSCache_Dat1DiskFree(disk);
}

int
main(void)
{
    int rendered = 0;

    RSCACHE_TEST_GROUP("slots");
    t_test_slots();

    RSCACHE_TEST_GROUP("records (decode, encode, render)");
    t_test_records(&T_COMBOS[0], &rendered); /* synth_v1, rendered under both mixers */
    t_test_records(&T_COMBOS[2], &rendered); /* synth_v2, rendered under both mixers */
    printf("   renders compared=%d mismatches=%d\n", rendered, t_render_mismatches);
    RSCACHE_CHECK_EQ(t_render_mismatches, 0);

    RSCACHE_TEST_GROUP("short, mutated and garbage input");
    t_test_short(&T_COMBOS[0]);
    t_test_short(&T_COMBOS[3]);

    RSCACHE_TEST_GROUP("banks");
    t_test_banks(&T_COMBOS[0]);
    t_test_banks(&T_COMBOS[3]);

    RSCACHE_TEST_GROUP("cache254.lostcity");
    t_test_cache254();

    RSCACHE_TEST_GROUP("wrapping arithmetic: filter and reverb (Fix 13)");
    t_test_wrapping();

    return rscache_test_report("test_sound_forms");
}
