#ifndef V4_PLATFORM_SOUND_DEVICE_H
#define V4_PLATFORM_SOUND_DEVICE_H

/* The device under platform/sound.c: SDL's on a desktop (sound_sdl.c), v3's OpenSL ES on Android
 * or WebAudio in a browser (not_desktop/sound_v3_device.c). Either mixes on its own thread, a block
 * at a time, with v3's mixer. */
#include "audio/torirs_audio.h"
#include "scene/scene_host.h"

struct SoundDevice;

/* NULL: there is none. */
struct SoundDevice*
SoundDevice_Open(void);
void
SoundDevice_Close(struct SoundDevice* device);
/* The largest block that it ever mixes. */
int
SoundDevice_BlockFrames(struct SoundDevice const* device);
/* All of them between two blocks: before the next one. */
void
SoundDevice_Submit(
    struct SoundDevice* device,
    struct ToriRS_AudioCommand const* commands,
    int count);
void
SoundDevice_Samples(
    struct SoundDevice* device,
    SceneId id,
    struct ToriDraw_Sound const* data);
/* Once a frame: a phone's is silent while the app is away. */
void
SoundDevice_Frame(struct SoundDevice* device);

#endif
