#ifndef RSCACHE_FORMS_SOUND_SLOTS_H
#define RSCACHE_FORMS_SOUND_SLOTS_H

/*
 * The sound area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * sound datatype, the canonical form a revision calls.
 *
 * Covers: synth (jagfx) sounds and vorbis sound effects.
 *
 * OWNED BY THE SOUND AREA AGENT. Only that agent edits this file, its
 * src/forms/sound/ directory and src/revisions/slots/slots_sound.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 *
 * ## Three independent axes
 *
 * A synth sound effect is described by three things that changed at three
 * different times, so each is its own versioned form:
 *
 *   record    the tone layout.     synth_v1: no filter (rs2/dat1 up to 254).
 *                                  synth_v2: a trailing filter + its sweep
 *                                  envelope (rs2/dat1 289 on, every dat2).
 *   packaging how records sit in   synth_bank_v1: dat1 `sounds.dat`,
 *             the cache.           `(u16 id, record)*` then 65535.
 *                                  synth_archive_v1: one record per archive.
 *   mixer     how rendered tones   synth_mix_v1: Client-TS Wave (u8 biased by
 *             are summed to PCM.   128, wrapping add, no finishing pass).
 *                                  synth_mix_v2: rt4 SynthSound (signed,
 *                                  clamping add, bias pass at the end).
 *
 * The filter (289) and the mixer rewrite (377) are not the same boundary:
 * rs2/dat1 289 is synth_v2 with synth_mix_v1. See sound_synth.h for the
 * corpus measurements behind each.
 *
 * Plus one vorbis packaging, vorbis_embedded_v1 (a sound effect's second group
 * file, carrying its own setup). It is a named form, not a slot: its public
 * entry point takes no profile, and which revisions ship it is not measured.
 */

#include <stdbool.h>
#include <stdint.h>

struct RSCache_Buffer;
struct RSCache_SoundTone;
struct RSCache_SoundEffect;
struct RSCache_SoundBank;
struct RSCache_AudioSample;

/**
 * A tone record layout (synth_v1, synth_v2).
 *
 * tone_get reads one present tone into `*tone` (which it initialises) and
 * answers false when the bytes ran short. It reads through the buffer's
 * short-read latch: after a false return the cursor is meaningless and the
 * record must be discarded. tone_put writes the same layout back; the caller
 * has sized the buffer with RSCache_SoundEffectEncodeBound.
 */
struct RSCache_SynthForm
{
    const char* name;
    bool (*tone_get)(
        struct RSCache_SoundTone* tone,
        struct RSCache_Buffer* buffer);
    void (*tone_put)(
        const struct RSCache_SoundTone* tone,
        struct RSCache_Buffer* buffer);
};

/**
 * How records are packaged in a cache (synth_bank_v1, synth_archive_v1). Each
 * takes the record form as an argument; a packaging fills only the members
 * that describe it (the bank has no lone-record entry points, the archive no
 * bank ones).
 *
 * The public entry points do not choose between the two by this slot: a lone
 * record (RSCache_SoundEffectNewDecode) is synth_archive_v1 on every revision,
 * because callers hand lone records around whatever their cache stores (the
 * task worker ships a dat1 effect to a thread as one encoded record), and a
 * bank (RSCache_SoundBankNewDecode) is synth_bank_v1. The slot states which
 * container the revision's cache itself stores effects in.
 */
struct RSCache_SynthPack
{
    const char* name;
    struct RSCache_SoundEffect* (*effect_decode)(
        const struct RSCache_SynthForm* form,
        char* data,
        int data_size);
    uint32_t (*effect_encode)(
        const struct RSCache_SynthForm* form,
        const struct RSCache_SoundEffect* effect,
        uint8_t* out,
        uint32_t out_capacity);
    struct RSCache_SoundBank* (*bank_decode)(
        const struct RSCache_SynthForm* form,
        char* data,
        int data_size);
    uint32_t (*bank_encode)(
        const struct RSCache_SynthForm* form,
        const struct RSCache_SoundBank* bank,
        uint8_t* out,
        uint32_t out_capacity);
};

/**
 * How rendered tones are summed into the 8-bit output (synth_mix_v1,
 * synth_mix_v2). The tone synthesis itself is shared (sound_render.c).
 *
 *   silence         the byte the PCM buffer starts filled with.
 *   add             mix tone samples [from, to) into pcm[from..to) — `pcm`
 *                   already points at the tone's start.
 *   finish          one pass over pcm[from, to) after every tone is in, or
 *                   NULL when the mixer has none (its buffer is already the
 *                   output format).
 *   reported_count  the PCM length the client plays, from the natural length
 *                   and the loop span in samples (`loop_valid` = the span is
 *                   usable). May exceed `sample_count`: the tail is silence.
 */
struct RSCache_SynthMixer
{
    const char* name;
    uint8_t silence;
    void (*add)(
        uint8_t* pcm,
        const int32_t* tone_samples,
        int from,
        int to);
    void (*finish)(
        uint8_t* pcm,
        int from,
        int to);
    int (*reported_count)(
        int sample_count,
        int loop_start,
        int loop_end,
        bool loop_valid);
};

struct RSCache_SoundSlots
{
    /** Tone record layout. */
    const struct RSCache_SynthForm* synth;
    /** The container this revision's cache stores effects in. */
    const struct RSCache_SynthPack* pack;
    /** Mixing generation. */
    const struct RSCache_SynthMixer* mixer;
};

/* The forms (src/forms/sound/<name>.c). */
extern const struct RSCache_SynthForm RSCACHE_SYNTH_V1;
extern const struct RSCache_SynthForm RSCACHE_SYNTH_V2;
extern const struct RSCache_SynthPack RSCACHE_SYNTH_BANK_V1;
extern const struct RSCache_SynthPack RSCACHE_SYNTH_ARCHIVE_V1;
extern const struct RSCache_SynthMixer RSCACHE_SYNTH_MIX_V1;
extern const struct RSCache_SynthMixer RSCACHE_SYNTH_MIX_V2;

/** vorbis_embedded_v1: `u4 setupLength`, a setup header, then the sample
 *  header and packets (src/forms/sound/vorbis_embedded_v1.c). */
struct RSCache_AudioSample*
vorbis_embedded_v1_decode(
    const char* data,
    int data_size);

#endif
