#ifndef V4_PLATFORM_SOUND_H
#define V4_PLATFORM_SOUND_H

/*
 * The mixer behind Scene's table: v3's (audio/torirs_mixer.h), run by the device's own thread
 * (sound_device.h), a block of 46 ms at a time, on Android of 20. So a late frame is not heard.
 *
 * Each call of the table acts at once, under the lock that the device holds while it mixes: it
 * waits for one block at most, and mixing one takes well under a millisecond. After removed() that
 * thread has no pointer to what was handed over, for the mixer's tables are all that it reads.
 *
 * That thread allocates nothing: what it needs for a block is made when the device opens, and for a
 * song's notes when Scene hands the song over. The device never asks for a larger block.
 *
 * The samples are not copied on a desktop: Scene keeps them until removed(). v3's device for
 * Android has a copy.
 */
struct PlatformSound;
struct SceneMixer;

/* NULL: this machine has no device; the client is silent, and loads no sound. */
struct PlatformSound*
PlatformSound_Open(void);
void
PlatformSound_Close(struct PlatformSound* sound); /* NULL is fine */
struct SceneMixer const*
PlatformSound_Table(struct PlatformSound const* sound);
/* Once a frame: a phone is silent while the app is away. NULL is fine. */
void
PlatformSound_Frame(struct PlatformSound* sound);

#endif
