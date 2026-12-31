#include "audio/torirs_mixer.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/sound_device.h"
#include "telemetry/telemetry.h"

#include <SDL.h>
#include <assert.h>
#include <rscache.h>

/* 46 ms. v3's. */
#define BLOCK_FRAMES 1024

struct SoundDevice
{
    struct ToriRS_Mixer mixer; /* the thread's too: under the device's lock */
    SDL_AudioDeviceID device;
    int block_frames;

    /* The thread's, read when it is gone. */
    int block_count;
    int late_blocks; /* came more than half a block late: silence may have been heard */
    Uint64 last_at;
    Uint64 longest_block;
};

/* The device's thread. */
static void
fill_audio_block(
    void* user,
    Uint8* out,
    int bytes)
{
    struct SoundDevice* const d = user;
    int const frames = bytes / (int)(TORIRS_AUDIO_CHANNELS * sizeof(int16_t));
    Uint64 const began = SDL_GetPerformanceCounter();
    Uint64 const block = SDL_GetPerformanceFrequency() * (Uint64)frames / TORIRS_AUDIO_SAMPLE_RATE;
    Uint64 took;

    assert(frames <= d->block_frames); /* or the mixer would allocate */
    ToriRS_Mixer_Render(&d->mixer, (int16_t*)(void*)out, frames);
    took = SDL_GetPerformanceCounter() - began;
    d->longest_block = took > d->longest_block ? took : d->longest_block;
    d->late_blocks += d->block_count > 0 && began - d->last_at > block * 3 / 2;
    d->last_at = began;
    d->block_count++;
}

struct SoundDevice*
SoundDevice_Open(void)
{
    struct SoundDevice* const d = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*d));
    SDL_AudioSpec const want = {
        .freq = TORIRS_AUDIO_SAMPLE_RATE,
        .format = AUDIO_S16SYS,
        .channels = TORIRS_AUDIO_CHANNELS,
        .samples = BLOCK_FRAMES,
        .callback = fill_audio_block,
        .userdata = d,
    };
    SDL_AudioSpec have;

    assert(d);
    if( SDL_InitSubSystem(SDL_INIT_AUDIO) == 0 )
        d->device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if( !d->device )
    {
        TORIRS_LOG("sound: no device: %s\n", SDL_GetError());
        ToriMem_Free(ToriMem_Audio(), d);
        return NULL;
    }
    d->block_frames = have.samples;
    ToriRS_Mixer_Init(&d->mixer, TORIRS_AUDIO_SAMPLE_RATE);
    ToriRS_Mixer_Reserve(&d->mixer, have.samples);
    SDL_PauseAudioDevice(d->device, 0);
    return d;
}

void
SoundDevice_Close(struct SoundDevice* d)
{
    assert(d);
    SDL_CloseAudioDevice(d->device);
    TORI_TELEM_LINE(
        DEVICE,
        "sound: %d blocks of %d, the longest %.2f ms, %d late; %d voices, %d of them for want of "
        "room\n",
        d->block_count,
        d->block_frames,
        (double)d->longest_block * 1000.0 / (double)SDL_GetPerformanceFrequency(),
        d->late_blocks,
        d->mixer.stats.voices_started,
        d->mixer.stats.voices_stolen);
    ToriRS_Mixer_Free(&d->mixer);
    ToriMem_Free(ToriMem_Audio(), d);
}

int
SoundDevice_GetBlockFrames(struct SoundDevice const* d)
{
    assert(d);
    return d->block_frames;
}

void
SoundDevice_SubmitCommands(
    struct SoundDevice* d,
    struct ToriRS_AudioCommand const* commands,
    int count)
{
    assert(d);
    SDL_LockAudioDevice(d->device);
    for( int i = 0; i < count; i++ )
        ToriRS_Mixer_Apply(&d->mixer, &commands[i]);
    SDL_UnlockAudioDevice(d->device);
}

/* As v3's asset_load, without its copy: Scene keeps them. */
void
SoundDevice_AddSamples(
    struct SoundDevice* d,
    SceneId id,
    struct ToriDraw_Sound const* data)
{
    struct ToriRS_Mixer* const mixer = &d->mixer;
    int at = 0;

    while( at < TORIRS_MIXER_MAX_ASSETS && mixer->assets[at].asset_id >= 0 )
        at++;
    if( at == TORIRS_MIXER_MAX_ASSETS )
    {
        TORIRS_ERR("sound: the mixer has %d sounds and takes no more; one is silent\n", at);
        return;
    }
    SDL_LockAudioDevice(d->device);
    mixer->assets[at] = (struct ToriRS_MixerAsset){
        .asset_id = id,
        .sound = {
            .samples = data->samples,
            .sample_count = data->sample_count,
            .sample_rate = data->sample_rate,
            .loop_start = data->loop_start,
            .loop_end = data->loop_end,
            .ping_pong = data->ping_pong,
        },
    };
    mixer->stats.assets_live++;
    SDL_UnlockAudioDevice(d->device);
}

void
SoundDevice_Update(struct SoundDevice* d)
{}

void
SoundDevice_CountVoices(
    struct SoundDevice* d,
    struct SoundVoiceCounts* out)
{
    struct ToriRS_MixerStats stats;

    assert(d);
    assert(out);
    SDL_LockAudioDevice(d->device);
    stats = ToriRS_Mixer_Stats(&d->mixer);
    SDL_UnlockAudioDevice(d->device);
    *out = (struct SoundVoiceCounts){ .playing = stats.voices_live,
                                      .stolen = stats.voices_stolen,
                                      .dropped_frames = stats.stream_dropped_frames };
}
