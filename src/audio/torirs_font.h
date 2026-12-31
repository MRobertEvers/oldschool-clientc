#ifndef SRC_AUDIO_TORIRS_FONT_H
#define SRC_AUDIO_TORIRS_FONT_H

/*
 * One instrument of a SoundFont, as the synth plays it: what a bank entry holds
 * where the client's music is General MIDI (2004: the cache has songs and no
 * instruments), in place of the cache's own patch (RSCache_MusicPatch).
 *
 * The cache's patch cannot say it. A SoundFont's envelopes decay in decibels, it
 * tunes in cents (a voice's 8.8 step is up to 27 of them off), and it has an
 * envelope for the pitch and two oscillators. What of a SoundFont is left out: its
 * filters, its modulators, and the sends to a reverb and a chorus.
 */

#include <stdbool.h>
#include <stdint.h>

/* Seconds. */
struct ToriRS_FontEnvelope
{
    float delay;
    float attack;
    float hold;
    /* To silence, not to `sustain`. */
    float decay;
    /* Of the volume a gain, of the pitch a part of the whole: 0..1. */
    float sustain;
    float release;
    /* Cents of time for each key below middle C; when it is not 0, the time it is
     * for is in cents too, and the note works it out. */
    float hold_by_key;
    float decay_by_key;
};

enum ToriRS_FontLoop
{
    TORIRS_FONT_LOOP_NONE = 0,
    TORIRS_FONT_LOOP_ALWAYS,
    /* While the key is down. */
    TORIRS_FONT_LOOP_HELD
};

/* A sample, and how it sounds on some keys at some velocities. */
struct ToriRS_FontRegion
{
    uint8_t key_low;
    uint8_t key_high;
    uint8_t velocity_low;
    uint8_t velocity_high;

    /* The bank's id of the sample, and its place there: -1 until it is there. */
    int sample_id;
    int sample;
    /* In samples from its start; the loop has both its ends in it. */
    int start;
    int end;
    int loop_start;
    int loop_end;
    enum ToriRS_FontLoop loop;

    /* The key that plays it as it is, and its tuning: cents. */
    int root_key;
    int tune;
    /* Cents from one key to the next. */
    int cents_per_key;

    /* Decibels down. */
    float attenuation;
    /* -0.5 left .. 0.5 right. */
    float pan;
    /* A note silences the one before it of the same group; 0: none. */
    int group;

    struct ToriRS_FontEnvelope volume;
    struct ToriRS_FontEnvelope pitch;
    /* Cents, at the envelope's top. */
    int pitch_envelope_cents;

    /* The oscillators: when they begin (seconds), how fast (hertz), how far. */
    float tremolo_delay;
    float tremolo_hertz;
    int tremolo_cents;
    float tremolo_decibels;
    float vibrato_delay;
    float vibrato_hertz;
    int vibrato_cents;
};

struct ToriRS_FontPreset
{
    int region_count;
    struct ToriRS_FontRegion regions[];
};

#endif
