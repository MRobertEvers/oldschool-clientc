#include "audio/torirs_font_voice.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* Between two steps of the envelopes: 3 ms at 22050 Hz. */
#define FONT_STEP_FRAMES 64
/* A release, or a silencing, of no time would click. */
#define FONT_SHORTEST_RELEASE 0.01f
/* A decay ends 80 dB down (e to the power of this). */
#define FONT_DECAY_FALL (-9.226f)
#define FONT_GAIN_SHIFT 26
/* 12 dB over the sample: no more than a tremolo adds to a note at its full volume. */
#define FONT_GAIN_MOST 3.99f

/* ---- envelopes ---- */

static int
frames_of(
    float seconds,
    int sample_rate)
{
    /* The format allows 100 s for each; more is a broken file. */
    if( seconds > 1000.0f )
        seconds = 1000.0f;
    return seconds > 0.0f ? (int)(seconds * (float)sample_rate) : 0;
}

/* The next stage that takes any time, from `stage` on. */
static void
envelope_enter(
    struct ToriRS_FontEnvelopeRun* run,
    struct ToriRS_FontEnvelope const* envelope,
    enum ToriRS_FontStage stage,
    bool is_volume,
    int velocity,
    int sample_rate)
{
    run->stage = stage;
    run->slope = 0.0f;
    if( stage == TORIRS_FONT_DELAY )
    {
        run->level = 0.0f;
        run->left = frames_of(envelope->delay, sample_rate);
        if( run->left > 0 )
            return;
        stage = TORIRS_FONT_ATTACK;
    }
    if( stage == TORIRS_FONT_ATTACK )
    {
        float seconds = envelope->attack;

        /* The harder a key is struck, the sooner the pitch gets there: in an
         * eighth of the time at most. */
        if( !is_volume )
            seconds *= (float)(145 - velocity) / 144.0f;
        run->stage = TORIRS_FONT_ATTACK;
        run->level = 0.0f;
        run->left = frames_of(seconds, sample_rate);
        if( run->left > 0 )
        {
            run->slope = 1.0f / (float)run->left;
            return;
        }
        stage = TORIRS_FONT_HOLD;
    }
    if( stage == TORIRS_FONT_HOLD )
    {
        run->stage = TORIRS_FONT_HOLD;
        run->level = 1.0f;
        run->left = frames_of(envelope->hold, sample_rate);
        if( run->left > 0 )
            return;
        stage = TORIRS_FONT_DECAY;
    }
    if( stage == TORIRS_FONT_DECAY )
    {
        int const whole = frames_of(envelope->decay, sample_rate);

        run->stage = TORIRS_FONT_DECAY;
        run->level = 1.0f;
        if( whole > 0 )
        {
            run->slope = (is_volume ? FONT_DECAY_FALL : -1.0f) / (float)whole;
            run->left = !is_volume ? (int)((float)whole * (1.0f - envelope->sustain))
                        : envelope->sustain > 0.0f ? (int)(logf(envelope->sustain) / run->slope)
                                                   : whole;
            if( run->left > 0 )
                return;
        }
        stage = TORIRS_FONT_SUSTAIN;
    }
    if( stage == TORIRS_FONT_SUSTAIN )
    {
        run->stage = TORIRS_FONT_SUSTAIN;
        run->level = envelope->sustain;
        run->slope = 0.0f;
        run->left = INT32_MAX;
        return;
    }
    if( stage == TORIRS_FONT_RELEASE )
    {
        float const seconds = envelope->release > 0.0f ? envelope->release : FONT_SHORTEST_RELEASE;

        run->left = frames_of(seconds, sample_rate);
        if( run->left < 1 )
            run->left = 1;
        run->slope = (is_volume ? FONT_DECAY_FALL : -run->level) / (float)run->left;
        return;
    }
    run->stage = TORIRS_FONT_OVER;
    run->level = 0.0f;
    run->left = INT32_MAX;
}

static void
envelope_step(
    struct ToriRS_FontEnvelopeRun* run,
    struct ToriRS_FontEnvelope const* envelope,
    bool is_volume,
    int velocity,
    int sample_rate,
    int frames)
{
    bool const falls =
        is_volume && (run->stage == TORIRS_FONT_DECAY || run->stage == TORIRS_FONT_RELEASE);

    if( falls )
        run->level *= expf(run->slope * (float)frames);
    else
        run->level += run->slope * (float)frames;
    if( run->left == INT32_MAX )
        return;
    run->left -= frames;
    if( run->left <= 0 )
        envelope_enter(
            run,
            envelope,
            (enum ToriRS_FontStage)(run->stage + 1),
            is_volume,
            velocity,
            sample_rate);
}

/* `envelope` for `key`: the times that depend on it are seconds then. */
static struct ToriRS_FontEnvelope
envelope_of_key(
    struct ToriRS_FontEnvelope const* envelope,
    int key)
{
    struct ToriRS_FontEnvelope e = *envelope;

    if( e.hold_by_key != 0.0f )
        e.hold = powf(2.0f, (e.hold + e.hold_by_key * (float)(60 - key)) / 1200.0f);
    if( e.decay_by_key != 0.0f )
        e.decay = powf(2.0f, (e.decay + e.decay_by_key * (float)(60 - key)) / 1200.0f);
    return e;
}

/* ---- oscillators ---- */

static struct ToriRS_FontOscillator
oscillator(
    float delay,
    float hertz,
    int sample_rate)
{
    struct ToriRS_FontOscillator o = { frames_of(delay, sample_rate),
                                       0.0f,
                                       4.0f * hertz / (float)sample_rate };

    return o;
}

static void
oscillator_step(
    struct ToriRS_FontOscillator* o,
    int frames)
{
    if( o->delay > frames )
    {
        o->delay -= frames;
        return;
    }
    o->level += o->slope * (float)frames;
    if( o->level > 1.0f )
    {
        o->level = 2.0f - o->level;
        o->slope = -o->slope;
    }
    else if( o->level < -1.0f )
    {
        o->level = -2.0f - o->level;
        o->slope = -o->slope;
    }
}

/* ---- a voice ---- */

void
ToriRS_FontVoice_Start(
    struct ToriRS_FontVoice* voice,
    struct ToriRS_FontRegion const* region,
    struct ToriRS_PcmSound const* sound,
    int key,
    int velocity,
    int sample_rate)
{
    assert(voice);
    assert(region);
    assert(sound);
    assert(sound->samples);
    assert(region->end <= sound->sample_count);
    assert(region->loop == TORIRS_FONT_LOOP_NONE || region->loop_end < region->end);
    assert(velocity > 0);
    assert(sample_rate > 0);
    memset(voice, 0, sizeof(*voice));
    voice->volume_of_key = envelope_of_key(&region->volume, key);
    voice->pitch_of_key = envelope_of_key(&region->pitch, key);
    voice->region = region;
    voice->sound = sound;
    voice->velocity = velocity;
    voice->position = (uint64_t)(uint32_t)region->start << 32;
    voice->looping = region->loop != TORIRS_FONT_LOOP_NONE;
    voice->cents = (double)((key - region->root_key) * region->cents_per_key) +
                   (double)region->tune * (double)region->cents_per_key / 100.0;
    voice->rate = (double)sound->sample_rate / (double)sample_rate;
    voice->gain = powf(10.0f, region->attenuation * -0.05f) * (float)velocity / 127.0f;
    envelope_enter(
        &voice->volume, &voice->volume_of_key, TORIRS_FONT_DELAY, true, velocity, sample_rate);
    envelope_enter(
        &voice->pitch, &voice->pitch_of_key, TORIRS_FONT_DELAY, false, velocity, sample_rate);
    voice->tremolo = oscillator(region->tremolo_delay, region->tremolo_hertz, sample_rate);
    voice->vibrato = oscillator(region->vibrato_delay, region->vibrato_hertz, sample_rate);
#if TORIRS_FONT_WHEEL_VIBRATO
    voice->wheel = oscillator(region->vibrato_delay, region->vibrato_hertz, sample_rate);
#endif
    voice->left = -1;
}

void
ToriRS_FontVoice_Release(
    struct ToriRS_FontVoice* voice,
    int sample_rate)
{
    assert(voice);
    assert(voice->region);
    if( voice->released )
        return;
    voice->released = true;
    if( voice->volume.stage < TORIRS_FONT_OVER )
        envelope_enter(
            &voice->volume,
            &voice->volume_of_key,
            TORIRS_FONT_RELEASE,
            true,
            voice->velocity,
            sample_rate);
    if( voice->pitch.stage < TORIRS_FONT_OVER )
        envelope_enter(
            &voice->pitch,
            &voice->pitch_of_key,
            TORIRS_FONT_RELEASE,
            false,
            voice->velocity,
            sample_rate);
    if( voice->region->loop == TORIRS_FONT_LOOP_HELD )
        voice->looping = false;
}

void
ToriRS_FontVoice_Silence(
    struct ToriRS_FontVoice* voice,
    int sample_rate)
{
    assert(voice);
    assert(voice->region);
    voice->released = true;
    voice->volume_of_key.release = FONT_SHORTEST_RELEASE;
    if( voice->volume.stage < TORIRS_FONT_OVER )
        envelope_enter(
            &voice->volume,
            &voice->volume_of_key,
            TORIRS_FONT_RELEASE,
            true,
            voice->velocity,
            sample_rate);
}

/* Of the note as it is now, each side. */
static void
gains(
    struct ToriRS_FontVoice const* voice,
    struct ToriRS_FontChannel const* channel,
    int32_t* left,
    int32_t* right)
{
    struct ToriRS_FontRegion const* const region = voice->region;
    float gain =
        voice->gain * voice->volume.level * channel->volume * channel->volume * channel->volume;
    float pan = region->pan + channel->pan;

    if( region->tremolo_decibels != 0.0f )
        gain *= powf(10.0f, voice->tremolo.level * region->tremolo_decibels * 0.05f);
    if( gain > FONT_GAIN_MOST )
        gain = FONT_GAIN_MOST;
    if( pan < -0.5f )
        pan = -0.5f;
    if( pan > 0.5f )
        pan = 0.5f;
    *left = (int32_t)(gain * sqrtf(0.5f - pan) * (float)(1 << FONT_GAIN_SHIFT));
    *right = (int32_t)(gain * sqrtf(0.5f + pan) * (float)(1 << FONT_GAIN_SHIFT));
}

/* The envelopes and the oscillators go on to the end of the next step, and the volume
 * goes there in a straight line. */
static void
begin_step(
    struct ToriRS_FontVoice* voice,
    struct ToriRS_FontChannel const* channel,
    int sample_rate)
{
    struct ToriRS_FontRegion const* const region = voice->region;
    double cents = voice->cents + (double)channel->cents;
    double step;
    int32_t left;
    int32_t right;

    cents += (double)(voice->pitch.level * (float)region->pitch_envelope_cents);
    cents += (double)(voice->tremolo.level * (float)region->tremolo_cents);
    cents += (double)(voice->vibrato.level * (float)region->vibrato_cents);
#if TORIRS_FONT_WHEEL_VIBRATO
    cents += (double)(voice->wheel.level * channel->wheel * (float)TORIRS_FONT_WHEEL_CENTS);
    oscillator_step(&voice->wheel, FONT_STEP_FRAMES);
#endif
    step = pow(2.0, cents / 1200.0) * voice->rate;
    /* Five octaves up, and no less than a sample in 65536 frames. */
    if( step > 64.0 )
        step = 64.0;
    voice->step = (uint64_t)(step * 4294967296.0) | 65536u;

    if( voice->left < 0 ) /* it begins: no slope from silence, but for its attack */
        gains(voice, channel, &voice->left, &voice->right);
    /* A stage shorter than a step ends with the step it is in. */
    envelope_step(
        &voice->volume,
        &voice->volume_of_key,
        true,
        voice->velocity,
        sample_rate,
        FONT_STEP_FRAMES);
    envelope_step(
        &voice->pitch, &voice->pitch_of_key, false, voice->velocity, sample_rate, FONT_STEP_FRAMES);
    oscillator_step(&voice->tremolo, FONT_STEP_FRAMES);
    oscillator_step(&voice->vibrato, FONT_STEP_FRAMES);
    gains(voice, channel, &left, &right);
    voice->left_slope = (left - voice->left) / FONT_STEP_FRAMES;
    voice->right_slope = (right - voice->right) / FONT_STEP_FRAMES;
    voice->step_left = FONT_STEP_FRAMES;
}

/* False: the sample is at its end. */
static bool
mix_run(
    struct ToriRS_FontVoice* voice,
    int32_t* out,
    int frames)
{
    struct ToriRS_FontRegion const* const region = voice->region;
    int16_t const* const samples = voice->sound->samples;
    uint64_t const end = (uint64_t)(uint32_t)(voice->looping ? region->loop_end + 1 : region->end)
                         << 32;
    uint64_t const span = (uint64_t)(uint32_t)(region->loop_end + 1 - region->loop_start) << 32;
    /* What comes after the last one before `end`. */
    int const last = (int)(end >> 32) - 1;
    int const after = voice->looping ? region->loop_start : last;
    uint64_t position = voice->position;
    int32_t left = voice->left;
    int32_t right = voice->right;

    for( int i = 0; i < frames; i++ )
    {
        int at;
        int value;

        if( position >= end )
        {
            if( !voice->looping )
                return false;
            position -= span * ((position - end) / span + 1u);
        }
        at = (int)(position >> 32);
        value = samples[at];
        value +=
            ((samples[at < last ? at + 1 : after] - value) * (int)((uint32_t)position >> 18)) >> 14;
        if( out )
        {
            out[i * 2] += (value * (left >> 12) + 8192) >> 14;
            out[i * 2 + 1] += (value * (right >> 12) + 8192) >> 14;
        }
        left += voice->left_slope;
        right += voice->right_slope;
        position += voice->step;
    }
    voice->position = position;
    voice->left = left;
    voice->right = right;
    return true;
}

bool
ToriRS_FontVoice_Mix(
    struct ToriRS_FontVoice* voice,
    struct ToriRS_FontChannel const* channel,
    int sample_rate,
    int32_t* out,
    int frames)
{
    assert(voice);
    assert(voice->region);
    assert(channel);
    while( frames > 0 )
    {
        int run;

        if( voice->step_left == 0 )
        {
            if( voice->volume.stage == TORIRS_FONT_OVER )
                return false;
            begin_step(voice, channel, sample_rate);
        }
        run = voice->step_left < frames ? voice->step_left : frames;
        if( !mix_run(voice, out, run) )
            return false;
        if( out )
            out += run * 2;
        frames -= run;
        voice->step_left -= run;
    }
    return true;
}
