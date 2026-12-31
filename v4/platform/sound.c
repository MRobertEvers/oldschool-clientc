#include "platform/sound.h"

#include "audio/torirs_music.h"
#include "mem/torirs_mem.h"
#include "platform/sound_device.h"
#include "scene/commands.h"

#include <assert.h>
#include <rscache.h>

struct PlatformSound
{
    struct MixerCommands* commands;
    struct SoundDevice* device;
};

/* ---- a song, which the device's thread computes ---- */

static void
start_song(
    void* user,
    int loop_count)
{
    struct ToriRS_MusicPlayer* const song = user;

    ToriRS_MidiSynth_Play(&song->synth, song->song->midi, song->song->midi_size, loop_count != 0);
}

static int
render_song(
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

/* ---- Scene's commands: the game's thread ---- */

static struct ToriRS_AudioCommand
make_audio_command(
    enum ToriRS_AudioCommandKind kind,
    struct MixerCommand const* from)
{
    struct SceneVoiceSettings const* const how = &from->u.settings;
    struct ToriRS_AudioCommand command;

    ToriRS_AudioCommand_Init(&command, kind);
    command.voice_id = from->voice;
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
start_voice(
    struct PlatformSound* sound,
    struct MixerCommand const* from)
{
    struct ToriRS_AudioCommand both[] = {
        make_audio_command(TORIRS_AUDIO_CMD_VOICE_START, from),
        make_audio_command(TORIRS_AUDIO_CMD_VOICE_UPDATE, from),
    };
    bool const comes_up = from->u.settings.fade_ms > 0;

    if( comes_up )
        both[0].volume = 0;
    SoundDevice_SubmitCommands(sound->device, both, comes_up ? 2 : 1);
}

static void
execute_command(
    struct PlatformSound* sound,
    struct MixerCommand const* from)
{
    struct ToriRS_AudioCommand command;

    switch( from->kind )
    {
    case MIXER_ADD_SAMPLES:
        SoundDevice_AddSamples(sound->device, from->id, from->u.samples);
        return;
    case MIXER_PLAY_VOICE:
        start_voice(sound, from);
        return;
    case MIXER_ADD_SONG:
        ToriRS_Music_Reserve(from->u.song, SoundDevice_GetBlockFrames(sound->device));
        ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_ASSET_LOAD);
        command.asset_id = from->id;
        command.source = (struct ToriRS_AudioSource){ .start = start_song,
                                                      .render = render_song,
                                                      .ctx = from->u.song };
        break;
    case MIXER_REMOVE:
        ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_ASSET_UNLOAD);
        command.asset_id = from->id;
        break;
    case MIXER_SET_BUS_VOLUME:
        ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_BUS_VOLUME);
        command.target_bus = from->u.volume.bus;
        command.volume = from->u.volume.level;
        break;
    case MIXER_CHANGE_VOICE:
        command = make_audio_command(
            from->u.settings.volume > 0 ? TORIRS_AUDIO_CMD_VOICE_UPDATE
                                        : TORIRS_AUDIO_CMD_VOICE_STOP,
            from);
        break;
    case MIXER_STOP_VOICE:
        ToriRS_AudioCommand_Init(&command, TORIRS_AUDIO_CMD_VOICE_STOP);
        command.voice_id = from->voice;
        break;
    default:
        assert(0 && "not a kind");
        return;
    }
    SoundDevice_SubmitCommands(sound->device, &command, 1);
}

void
PlatformSound_ReadCommands(struct PlatformSound* sound)
{
    struct MixerCommand const* command;

    while( sound && (command = MixerCommands_TakeNext(sound->commands)) )
        execute_command(sound, command);
}

/* ---- */

struct PlatformSound*
PlatformSound_Open(struct MixerCommands* commands)
{
    struct SoundDevice* const device = SoundDevice_Open();
    struct PlatformSound* sound;

    assert(commands);
    if( !device )
        return NULL;
    sound = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*sound));
    assert(sound);
    sound->device = device;
    sound->commands = commands;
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

void
PlatformSound_Update(struct PlatformSound* sound)
{
    if( sound )
        SoundDevice_Update(sound->device);
}

void
PlatformSound_CountVoices(
    struct PlatformSound* sound,
    struct SoundVoiceCounts* out)
{
    assert(sound);
    assert(out);
    SoundDevice_CountVoices(sound->device, out);
}
