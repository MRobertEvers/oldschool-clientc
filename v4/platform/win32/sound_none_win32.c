/* platform/sound_device.h on Windows: there is no device (WINDOWS-HOST-001). v3's silent one mixes
 * every block and throws it away; with none the game loads no sound at all. */
#include "log/torirs_log.h"
#include "platform/sound_device.h"

#include <assert.h>
#include <stddef.h>

struct SoundDevice*
SoundDevice_Open(void)
{
    TORIRS_LOG("sound: none, for this client has no device for Windows\n");
    return NULL;
}

/* Nothing below is called: there is no device to call it with. */

void
SoundDevice_Close(struct SoundDevice* device)
{
    assert(device);
}

int
SoundDevice_GetBlockFrames(struct SoundDevice const* device)
{
    assert(device);
    return 0;
}

void
SoundDevice_SubmitCommands(
    struct SoundDevice* device,
    struct ToriRS_AudioCommand const* commands,
    int count)
{
    assert(device);
}

void
SoundDevice_AddSamples(
    struct SoundDevice* device,
    SceneId id,
    struct ToriDraw_Sound const* data)
{
    assert(device);
}

void
SoundDevice_Update(struct SoundDevice* device)
{
    assert(device);
}

void
SoundDevice_CountVoices(
    struct SoundDevice* device,
    struct SoundVoiceCounts* out)
{
    assert(device);
}
