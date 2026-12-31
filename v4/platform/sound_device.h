#ifndef V4_PLATFORM_SOUND_DEVICE_H
#define V4_PLATFORM_SOUND_DEVICE_H

/* The device under platform/sound.c: SDL's on a desktop (sound_sdl.c), v3's OpenSL ES on Android
 * or WebAudio in a browser (sound_v3_device.c). Either mixes on its own thread, a block
 * at a time, with v3's mixer. */
#include "audio/torirs_audio.h"
#include "scene/commands.h"

struct SoundDevice;

struct SoundVoiceCounts
{
    int playing;
    int stolen;         /* since the start: stopped for another, for want of room */
    int dropped_frames; /* since the start: of music, that came when the device had enough */
};

/* NULL: there is none. */
struct SoundDevice*
SoundDevice_Open(void);
void
SoundDevice_Close(struct SoundDevice* device);
/* The largest block that it mixes at once. */
int
SoundDevice_GetBlockFrames(struct SoundDevice const* device);
/* All of them before the next block. */
void
SoundDevice_SubmitCommands(
    struct SoundDevice* device,
    struct ToriRS_AudioCommand const* commands,
    int count);

/* A sound for the mixer. SDL's keeps no copy: Scene has the samples. */
void
SoundDevice_AddSamples(
    struct SoundDevice* device,
    SceneId id,
    struct ToriDraw_Sound const* data);
/* Once a frame: a phone's is silent while the app is away. */
void
SoundDevice_Update(struct SoundDevice* device);
void
SoundDevice_CountVoices(
    struct SoundDevice* device,
    struct SoundVoiceCounts* out);

#endif
