#ifndef V4_PLATFORM_SOUND_H
#define V4_PLATFORM_SOUND_H

/*
 * The mixer: v3's (audio/torirs_mixer.h), run by the device's own thread (sound_device.h), a block
 * of 46 ms at a time, on Android of 20. So a late frame is not heard. What it is to play it reads
 * from Scene's commands (scene/commands.h).
 *
 * Each command is done under the lock that the device holds while it mixes: that waits for one
 * block at most, and mixing one takes well under a millisecond. After a MIXER_REMOVE that thread
 * has no pointer to what was handed over, for the mixer's tables are all that it reads.
 *
 * That thread allocates nothing: what it needs for a block is made when the device opens, and for a
 * song's notes when the song is read. The device never asks for a larger block.
 *
 * The samples are not copied on a desktop: Scene keeps them until MIXER_REMOVE is read. v3's device
 * for Android has a copy.
 */
struct PlatformSound;
struct MixerCommands;
struct SoundVoiceCounts;

/* NULL: there is no sound device; nothing is played or loaded. `commands` has to outlive it. */
struct PlatformSound*
PlatformSound_Open(struct MixerCommands* commands);
/* Before the sounds are freed that it plays. */
void
PlatformSound_Close(struct PlatformSound* sound); /* NULL is fine */
/* Does all that is in the buffer: after each step of the game. NULL is fine. */
void
PlatformSound_ReadCommands(struct PlatformSound* sound);
/* Once a frame: a phone is silent while the app is in the background. NULL is allowed. */
void
PlatformSound_Update(struct PlatformSound* sound);
/* For who shows it (sound_device.h). */
void
PlatformSound_CountVoices(
    struct PlatformSound* sound,
    struct SoundVoiceCounts* out);

#endif
