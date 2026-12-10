#include "sound_synth.h"
#include "../rscache_alloc.h"

#include "../forms/sound/synth_parts.h"
#include "../rscache_rev.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum RSCache_SoundSampleKind
RSCache_SoundSampleKindOf(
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

bool
RSCache_SoundIsSampleBlob(
    const char* data,
    int data_size)
{
    return RSCache_SoundSampleKindOf(data, data_size) != RSCACHE_SOUND_SAMPLE_NONE;
}

/* --- forms --------------------------------------------------------------- */

/*
 * LEGACY-PROFILE BRIDGE — delete when a NULL `struct RSCache::rev` is refused.
 *
 * Many callers (src/torirsserver, the client's dat1 loaders, tests) build a
 * profile by hand, so `cache->rev` is NULL and no revision table says which
 * forms apply. Until those are refused, this reproduces the derivation the
 * removed RSCache_SoundFlags / RSCache_SoundCodecVersion made from the
 * profile, and is the ONLY place the sound area still reads one:
 *
 *   dat1, RS2 revision >= 377  synth_v2, synth_bank_v1, synth_mix_v2
 *   dat1, RS2 revision >= 289  synth_v2, synth_bank_v1, synth_mix_v1
 *   dat1, anything else        synth_v1, synth_bank_v1, synth_mix_v1
 *   not dat1                   synth_v2, synth_archive_v1, synth_mix_v2
 *
 * "Not dat1" includes an unset epoch: there is no archive-revision fallback
 * (the sound table carries no per-group revision this library records), so an
 * unidentified profile takes the modern layout, as it always did.
 */
static const struct RSCache_SoundSlots SOUND_LEGACY_DAT1_V1 = {
    .synth = &RSCACHE_SYNTH_V1,
    .pack = &RSCACHE_SYNTH_BANK_V1,
    .mixer = &RSCACHE_SYNTH_MIX_V1,
};
static const struct RSCache_SoundSlots SOUND_LEGACY_DAT1_FILTER = {
    .synth = &RSCACHE_SYNTH_V2,
    .pack = &RSCACHE_SYNTH_BANK_V1,
    .mixer = &RSCACHE_SYNTH_MIX_V1,
};
static const struct RSCache_SoundSlots SOUND_LEGACY_DAT1_V2 = {
    .synth = &RSCACHE_SYNTH_V2,
    .pack = &RSCACHE_SYNTH_BANK_V1,
    .mixer = &RSCACHE_SYNTH_MIX_V2,
};
static const struct RSCache_SoundSlots SOUND_LEGACY_DAT2 = {
    .synth = &RSCACHE_SYNTH_V2,
    .pack = &RSCACHE_SYNTH_ARCHIVE_V1,
    .mixer = &RSCACHE_SYNTH_MIX_V2,
};

static const struct RSCache_SoundSlots*
sound_slots_from_legacy_profile(const struct RSCache* cache)
{
    if( !RSCache_IsDat1(cache) )
        return &SOUND_LEGACY_DAT2;
    if( RSCache_RevisionAtLeastRs2(
            cache, RSCACHE_TYPE_SOUND, 377, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        return &SOUND_LEGACY_DAT1_V2;
    if( RSCache_RevisionAtLeastRs2(
            cache, RSCACHE_TYPE_SOUND, 289, RSCACHE_GROUP_REVISION_UNKNOWN, false) )
        return &SOUND_LEGACY_DAT1_FILTER;
    return &SOUND_LEGACY_DAT1_V1;
}

const struct RSCache_SoundSlots*
RSCache_SoundSlotsFor(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev && cache->rev->sound.synth )
        return &cache->rev->sound;
    return sound_slots_from_legacy_profile(cache);
}

/* --- decode / encode ------------------------------------------------------ */

/* A lone record is synth_archive_v1 and a bank synth_bank_v1 on every revision
 * (see RSCache_SynthPack); the revision chooses the record form. */

struct RSCache_SoundEffect*
RSCache_SoundEffectNewDecode(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    return RSCACHE_SYNTH_ARCHIVE_V1.effect_decode(
        RSCache_SoundSlotsFor(cache)->synth, data, data_size);
}

struct RSCache_SoundBank*
RSCache_SoundBankNewDecode(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    return RSCACHE_SYNTH_BANK_V1.bank_decode(RSCache_SoundSlotsFor(cache)->synth, data, data_size);
}

uint32_t
RSCache_SoundEffectEncodeBound(const struct RSCache_SoundEffect* effect)
{
    assert(effect);
    return synth_effect_bound(effect);
}

uint32_t
RSCache_SoundEffectEncode(
    const struct RSCache* cache,
    const struct RSCache_SoundEffect* effect,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCACHE_SYNTH_ARCHIVE_V1.effect_encode(
        RSCache_SoundSlotsFor(cache)->synth, effect, out, out_capacity);
}

uint32_t
RSCache_SoundBankEncodeBound(const struct RSCache_SoundBank* bank)
{
    assert(bank);
    return synth_bank_v1_bound(bank);
}

uint32_t
RSCache_SoundBankEncode(
    const struct RSCache* cache,
    const struct RSCache_SoundBank* bank,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCACHE_SYNTH_BANK_V1.bank_encode(
        RSCache_SoundSlotsFor(cache)->synth, bank, out, out_capacity);
}

/* --- derived quantities -------------------------------------------------- */

int
RSCache_SoundEffectDurationMs(const struct RSCache_SoundEffect* effect)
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

int
RSCache_SoundEffectTrim(struct RSCache_SoundEffect* effect)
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
free_envelope(struct RSCache_SoundEnvelope* envelope)
{
    RSCACHE_FREE(envelope->times);
    RSCACHE_FREE(envelope->levels);
    envelope->times = NULL;
    envelope->levels = NULL;
    envelope->stage_count = 0;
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

void
RSCache_SoundEffectFree(struct RSCache_SoundEffect* effect)
{
    if( !effect )
        return;
    for( int slot = 0; slot < RSCACHE_SOUND_TONES; slot++ )
        free_tone(effect->tones[slot]);
    RSCACHE_FREE(effect);
}

void
RSCache_SoundBankFree(struct RSCache_SoundBank* bank)
{
    if( !bank )
        return;
    for( int id = 0; id < bank->count; id++ )
        RSCache_SoundEffectFree(bank->effects[id]);
    RSCACHE_FREE(bank->effects);
    RSCACHE_FREE(bank->order);
    RSCACHE_FREE(bank);
}
