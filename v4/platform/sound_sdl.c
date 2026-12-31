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
    int blocks;
    int late; /* came more than half a block late: silence may have been heard */
    Uint64 last_at;
    Uint64 longest;
};

/* The device's thread. */
static void
mix(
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
    d->longest = took > d->longest ? took : d->longest;
    d->late += d->blocks > 0 && began - d->last_at > block * 3 / 2;
    d->last_at = began;
    d->blocks++;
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
        .callback = mix,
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
        d->blocks,
        d->block_frames,
        (double)d->longest * 1000.0 / (double)SDL_GetPerformanceFrequency(),
        d->late,
        d->mixer.stats.voices_started,
        d->mixer.stats.voices_stolen);
    assert(ToriRS_Mixer_LiveAssetCount(&d->mixer) == 0); /* Scene has said removed() of each */
    ToriRS_Mixer_Free(&d->mixer);
    ToriMem_Free(ToriMem_Audio(), d);
}

int
SoundDevice_BlockFrames(struct SoundDevice const* d)
{
    assert(d);
    return d->block_frames;
}

void
SoundDevice_Submit(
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
SoundDevice_Samples(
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
SoundDevice_Frame(struct SoundDevice* d)
{}
