#include "platform/sound.h"

#include "audio/torirs_music.h"
#include "mem/torirs_mem.h"
#include "platform/sound_device.h"
#include "scene/scene_host.h"

#include <assert.h>
#include <rscache.h>

struct PlatformSound
{
    struct SceneMixer table; /* `user`: this one */
    struct SoundDevice* device;
};

/* ---- a song, which the device's thread computes ---- */

static void
song_begins(
    void* user,
    int loop_count)
{
    struct ToriRS_MusicPlayer* const song = user;

    ToriRS_MidiSynth_Play(&song->synth, song->song->midi, song->song->midi_size, loop_count != 0);
}

static int
song_plays(
    void* user,
    int16_t* out,
    int frames)
{
    struct ToriRS_MusicPlayer* const song = user;

    if( ToriRS_MidiSynth_Finished(&song->synth) )
        return 0;
    ToriRS_MidiSynth_Render(&song->synth, out, frames);
    return frames;
}

/* ---- Scene's table: the game's thread ---- */

static void
tell(
    struct PlatformSound* sound,
    struct ToriRS_AudioCommand const* command)
{
    SoundDevice_Submit(sound->device, command, 1);
}

static void
samples(
    void* user,
    SceneId id,
    struct ToriDraw_Sound const* data)
{
    SoundDevice_Samples(((struct PlatformSound*)user)->device, id, data);
}

static void
song(
    void* user,
    SceneId id,
    struct ToriRS_MusicPlayer* data)
{
    struct PlatformSound* const sound = user;
    struct ToriRS_AudioCommand command;

    ToriRS_Music_Reserve(data, SoundDevice_BlockFrames(sound->device));
    ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_ASSET_LOAD);
    command.asset_id = id;
    command.source =
        (struct ToriRS_AudioSource){ .start = song_begins, .render = song_plays, .ctx = data };
    tell(sound, &command);
}

static void
removed(
    void* user,
    SceneId id)
{
    struct ToriRS_AudioCommand command;

    ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_ASSET_UNLOAD);
    command.asset_id = id;
    tell(user, &command);
}

static void
volume(
    void* user,
    enum ToriRS_AudioBus bus,
    int level)
{
    struct ToriRS_AudioCommand command;

    ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_BUS_VOLUME);
    command.target_bus = bus;
    command.volume = level;
    tell(user, &command);
}

static struct ToriRS_AudioCommand
command_of(
    enum ToriRS_AudioCommandKind kind,
    int voice,
    struct SceneHow const* how)
{
    struct ToriRS_AudioCommand command;

    ToriRS_AudioCommand_Init(&command, kind);
    command.voice_id = voice;
    command.asset_id = how->sound;
    command.bus = how->bus;
    command.volume = how->volume;
    command.pan = how->pan;
    command.rate = how->rate;
    command.loop_count = how->loop_count;
    command.fade_ms = how->fade_ms;
    return command;
}

/* v3's mixer starts at once, so one that comes up is started at 0 and then raised, in one block. */
static void
play(
    void* user,
    int voice,
    struct SceneHow const* how)
{
    struct ToriRS_AudioCommand both[] = {
        command_of(TORIRS_AUDIO_CMD_VOICE_START, voice, how),
        command_of(TORIRS_AUDIO_CMD_VOICE_UPDATE, voice, how),
    };

    if( how->fade_ms > 0 )
        both[0].volume = 0;
    SoundDevice_Submit(((struct PlatformSound*)user)->device, both, how->fade_ms > 0 ? 2 : 1);
}

static void
change(
    void* user,
    int voice,
    struct SceneHow const* how)
{
    struct ToriRS_AudioCommand const command = command_of(
        how->volume > 0 ? TORIRS_AUDIO_CMD_VOICE_UPDATE : TORIRS_AUDIO_CMD_VOICE_STOP, voice, how);

    tell(user, &command);
}

static void
stop(
    void* user,
    int voice)
{
    struct ToriRS_AudioCommand command;

    ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_VOICE_STOP);
    command.voice_id = voice;
    tell(user, &command);
}

/* ---- */

struct PlatformSound*
PlatformSound_Open(void)
{
    struct SoundDevice* const device = SoundDevice_Open();
    struct PlatformSound* sound;

    if( !device )
        return NULL;
    sound = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*sound));
    assert(sound);
    sound->device = device;
    sound->table = (struct SceneMixer){
        .user = sound,
        .samples = samples,
        .song = song,
        .removed = removed,
        .volume = volume,
        .play = play,
        .change = change,
        .stop = stop,
    };
    return sound;
}

void
PlatformSound_Close(struct PlatformSound* sound)
{
    if( !sound )
        return;
    SoundDevice_Close(sound->device);
    ToriMem_Free(ToriMem_Audio(), sound);
}

struct SceneMixer const*
PlatformSound_Table(struct PlatformSound const* sound)
{
    assert(sound);
    return &sound->table;
}

void
PlatformSound_Frame(struct PlatformSound* sound)
{
    if( sound )
        SoundDevice_Frame(sound->device);
}
