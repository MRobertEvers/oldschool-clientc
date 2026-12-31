#ifndef RSCACHE_FORMS_SOUND_SYNTH_PARTS_H
#define RSCACHE_FORMS_SOUND_SYNTH_PARTS_H

/*
 * Parts every synth record form shares (synth_parts.c): the pieces of a tone
 * and an effect that never changed between synth_v1 and synth_v2.
 *
 * Area-local: only the sound forms and src/datatypes/sound_synth.c (later in
 * the one TU) call these. Static on purpose -- the library is one translation
 * unit -- so include this header only from files compiled into rscache_unity.c.
 *
 * Getters read through the buffer's short-read latch (src/rsbuffer.h, "Short
 * reads"): they never test the cursor, and the caller tests
 * RSCache_BufferShortRead once a record is read. Every count they allocate
 * from is a byte or a nibble on the wire (an envelope's stage count is a u8,
 * a filter's pairs a nibble), so garbage cannot ask for an unbounded
 * allocation before the latch is consulted.
 */

#include "../../datatypes/sound_synth.h"
#include "../../rsbuffer.h"
#include "sound_slots.h"

#include <stdbool.h>
#include <stdint.h>

/* --- get ----------------------------------------------------------------- */

/** An envelope's stage list only (the filter sweep carries nothing else). */
static void
synth_envelope_stages_get(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer);

/** A whole envelope: form, start, end, stage list. */
static void
synth_envelope_get(
    struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer);

/** An optional envelope pair: a single 0 byte when absent. */
static void
synth_optional_pair_get(
    struct RSCache_SoundEnvelope* first,
    struct RSCache_SoundEnvelope* second,
    bool* out_present,
    struct RSCache_Buffer* buffer);

/** Everything in a tone that never changed: envelopes, optional pairs,
 *  harmonics, reverb, length, start. Initialises `*tone`. */
static void
synth_tone_body_get(
    struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer);

/** synth_v2's trailing filter and its sweep envelope. */
static void
synth_filter_get(
    struct RSCache_SoundFilter* filter,
    struct RSCache_Buffer* buffer);

/** Ten tone slots in `form`'s layout, then the loop span. False when the
 *  bytes ran short (the effect holds what was read; free it). */
static bool
synth_effect_get(
    const struct RSCache_SynthForm* form,
    struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer);

/* --- put ----------------------------------------------------------------- */

static void
synth_envelope_stages_put(
    const struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer);

static void
synth_envelope_put(
    const struct RSCache_SoundEnvelope* envelope,
    struct RSCache_Buffer* buffer);

static void
synth_optional_pair_put(
    const struct RSCache_SoundEnvelope* first,
    const struct RSCache_SoundEnvelope* second,
    bool present,
    struct RSCache_Buffer* buffer);

static void
synth_tone_body_put(
    const struct RSCache_SoundTone* tone,
    struct RSCache_Buffer* buffer);

static void
synth_filter_put(
    const struct RSCache_SoundFilter* filter,
    struct RSCache_Buffer* buffer);

static void
synth_effect_put(
    const struct RSCache_SynthForm* form,
    const struct RSCache_SoundEffect* effect,
    struct RSCache_Buffer* buffer);

/* --- encode bounds -------------------------------------------------------- */

/** Bytes an encode of `effect` can take in ANY record form (a filter is
 *  counted whether or not the form writes one). */
static uint32_t
synth_effect_bound(const struct RSCache_SoundEffect* effect);

#endif
