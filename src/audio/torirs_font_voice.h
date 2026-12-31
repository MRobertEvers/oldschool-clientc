#ifndef SRC_AUDIO_TORIRS_FONT_VOICE_H
#define SRC_AUDIO_TORIRS_FONT_VOICE_H

/*
 * One sounding sample of a SoundFont instrument (audio/torirs_font.h). The synth
 * has the song, the channels and the notes; this is only how one of them sounds.
 *
 * How loud a velocity, a channel's volume and its pan are, and how an envelope
 * runs, is as in TinySoundFont (Bernhard Schelling, MIT; after SFZero by Steve
 * Folta): it is what the LostCity client in the browser plays these songs with.
 * The code is not its: here the volume moves in straight lines between two steps of
 * the envelope, where it jumps there, and the arithmetic of a sample is in integers.
 */

#include "audio/torirs_font.h"
#include "audio/torirs_pcm.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The modulation wheel (controller 1) as a vibrato, of 50 cents when it is all the
 * way up: what the SoundFont format says, and what the synth of the 2004 player's
 * system did. The LostCity client ignores it, and so does this, until it is 1.
 */
#ifndef TORIRS_FONT_WHEEL_VIBRATO
#define TORIRS_FONT_WHEEL_VIBRATO 0
#endif
#define TORIRS_FONT_WHEEL_CENTS 50

enum ToriRS_FontStage
{
    TORIRS_FONT_DELAY = 0,
    TORIRS_FONT_ATTACK,
    TORIRS_FONT_HOLD,
    TORIRS_FONT_DECAY,
    TORIRS_FONT_SUSTAIN,
    TORIRS_FONT_RELEASE,
    TORIRS_FONT_OVER
};

struct ToriRS_FontEnvelopeRun
{
    enum ToriRS_FontStage stage;
    /* Frames left of the stage. */
    int left;
    float level;
    /* For a frame: what is added, or, of a volume's decay and release, how much it
     * falls (e to the power of it). */
    float slope;
};

struct ToriRS_FontOscillator
{
    /* Frames until it begins. */
    int delay;
    /* -1..1, a triangle. */
    float level;
    float slope;
};

/* What the channel has set, for all its notes alike. */
struct ToriRS_FontChannel
{
    /* 0..1 of each: 7 and 11 together. */
    float volume;
    /* -0.5 left .. 0.5 right. */
    float pan;
    /* The bend. */
    float cents;
    /* The modulation wheel, 0..1. */
    float wheel;
};

struct ToriRS_FontVoice
{
    struct ToriRS_FontRegion const* region; /* NULL: it is not one */
    struct ToriRS_PcmSound const* sound;

    /* In samples, with 32 bits below the point. */
    uint64_t position;
    bool looping;
    bool released;

    /* Of the sample when nothing bends it: cents, and what plays it at its own rate. */
    double cents;
    double rate;
    /* The note's own gain: its velocity and the region's attenuation. */
    float gain;
    /* What the last frame had, 26 bits below the point. */
    int32_t left;
    int32_t right;

    /* The region's, for this key. */
    struct ToriRS_FontEnvelope volume_of_key;
    struct ToriRS_FontEnvelope pitch_of_key;
    struct ToriRS_FontEnvelopeRun volume;
    struct ToriRS_FontEnvelopeRun pitch;
    struct ToriRS_FontOscillator tremolo;
    struct ToriRS_FontOscillator vibrato;
#if TORIRS_FONT_WHEEL_VIBRATO
    struct ToriRS_FontOscillator wheel;
#endif
    /* Frames until the next step of the envelopes. */
    int step_left;
    uint64_t step;
    int32_t left_slope;
    int32_t right_slope;
    int velocity;
};

void
ToriRS_FontVoice_Start(
    struct ToriRS_FontVoice* voice,
    struct ToriRS_FontRegion const* region,
    struct ToriRS_PcmSound const* sound,
    int key,
    int velocity,
    int sample_rate);

/* The key is up. */
void
ToriRS_FontVoice_Release(
    struct ToriRS_FontVoice* voice,
    int sample_rate);

/* Out in 10 ms, whatever its own release is. */
void
ToriRS_FontVoice_Silence(
    struct ToriRS_FontVoice* voice,
    int sample_rate);

/* Adds `frames` of it to `out` (stereo, a full sample is 32767; NULL: they only
 * pass). False: it is over. */
bool
ToriRS_FontVoice_Mix(
    struct ToriRS_FontVoice* voice,
    struct ToriRS_FontChannel const* channel,
    int sample_rate,
    int32_t* out,
    int frames);

#endif
