/* v3's device for this platform as it is, behind platform/sound_device.h. On Android
 * (platform_audio_opensles.c, ANDROID-AUDIO-001) OpenSL ES, four blocks of 20 ms on its own thread;
 * in a browser (platform_audio_wasm.c, WEB-AUDIO-001 to 004) WebAudio, mixed ahead once a frame.
 * Either copies the samples. */
#include "mem/torirs_mem.h"
#include "platform/platform_audio.h"
#include "platform/sound_device.h"
#include "telemetry/telemetry.h"
#include <toridraw_types.h>

#include <assert.h>
#include <rscache.h>

struct SoundDevice
{
    struct PlatformAudio* audio;
};

struct SoundDevice*
SoundDevice_Open(void)
{
    struct PlatformAudio* const audio = PlatformAudio_New();
    struct SoundDevice* d;

    /* It says why itself. */
    if( !PlatformAudio_Init(audio, TORIRS_AUDIO_SAMPLE_RATE) )
    {
        PlatformAudio_Free(audio);
        return NULL;
    }
    d = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*d));
    assert(d);
    d->audio = audio;
    return d;
}

void
SoundDevice_Close(struct SoundDevice* d)
{
    struct PlatformAudioStats const stats = PlatformAudio_Stats(d->audio);

    TORI_TELEM_LINE(
        DEVICE,
        "sound: %d blocks of %.0f ms, the longest %.2f ms, %d missed; %d voices, %d of them for "
        "want of room\n",
        stats.updates,
        stats.callback_period_ms,
        stats.render_max_ms,
        stats.underruns,
        stats.voices_started,
        stats.voices_stolen);
    PlatformAudio_Free(d->audio);
    ToriMem_Free(ToriMem_Audio(), d);
}

int
SoundDevice_GetBlockFrames(struct SoundDevice const* d)
{
    return PlatformAudio_BlockFrames(d->audio);
}

void
SoundDevice_SubmitCommands(
    struct SoundDevice* d,
    struct ToriRS_AudioCommand const* commands,
    int count)
{
    PlatformAudio_SubmitAll(d->audio, commands, count);
}

void
SoundDevice_AddSamples(
    struct SoundDevice* d,
    SceneId id,
    struct ToriDraw_Sound const* data)
{
    struct ToriRS_AudioCommand load;

    ToriRS_AudioCommand_Init(&load, TORIRS_AUDIO_CMD_ASSET_LOAD);
    load.asset_id = id;
    load.pcm = data->samples;
    load.sample_count = data->sample_count;
    load.sample_rate = data->sample_rate;
    load.loop_start = data->loop_start;
    load.loop_end = data->loop_end;
    load.ping_pong = data->ping_pong;
    PlatformAudio_SubmitAll(d->audio, &load, 1);
}

void
SoundDevice_Update(struct SoundDevice* d)
{
    PlatformAudio_Update(d->audio);
}

void
SoundDevice_CountVoices(
    struct SoundDevice* d,
    struct SoundVoiceCounts* out)
{
    struct PlatformAudioStats const stats = PlatformAudio_Stats(d->audio);

    assert(out);
    *out = (struct SoundVoiceCounts){ .playing = stats.voices_live,
                                      .stolen = stats.voices_stolen,
                                      .dropped_frames = stats.stream_dropped_frames };
}
