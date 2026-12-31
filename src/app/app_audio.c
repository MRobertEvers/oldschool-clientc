/*
 * The audio entry points: a thin forward to the RS_Audio engine.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "app/app_internal.h"
#include "engine/dat1/dat1_music.h"

void
App_PlaySound(
    struct App* app,
    int sound_id,
    int loops,
    int delay)
{
    assert(app);
    if( ToriTelemetry_DebugEnv("TORIRS_SOUND_DEBUG") )
        TORIRS_LOG("sound: synth=%d loops=%d delay=%d\n", sound_id, loops, delay);
    RS_Audio_Synth(&app->audio, sound_id, loops, delay);
}

void
app_old_music_init(struct App* app)
{
    struct RevConfigMusicItem const* const music = &app->revconfig_profile.music;
    struct OldMusicRules const rules = { .song_waits_for_jingle = music->song_waits_for_jingle == 1,
                                         .songs_repeat = music->songs_repeat == 1 };

    assert(app->provider);
    if( app->cfg.cache_kind != APP_CACHE_DAT1 ||
        (!music->soundfont[0] && !music->soundfont_file[0]) )
        return;
    Dat1_MusicSetFont(app->provider, music->soundfont, music->soundfont_file);
    RS_Audio_SetOldMusic(&app->audio, &rules);
}

int
app_old_music_title_song(struct App* app)
{
    /* What the client of 225 says before a server has told it anything of its songs. */
    enum
    {
        UNKNOWN_CRC = 12345678,
        UNKNOWN_LENGTH = 40000
    };
    char const* const song = app->revconfig_profile.music.title_song;

    if( !song[0] )
        return -1;
    if( song[0] >= '0' && song[0] <= '9' )
        return atoi(song);
    return Dat1_MusicNamedSong(app->provider, song, UNKNOWN_CRC, UNKNOWN_LENGTH);
}

void
App_PlaySoundAt(
    struct App* app,
    int sound_id,
    int loops,
    int delay,
    int tile_x,
    int tile_z,
    int radius,
    int inner)
{
    assert(app);
    RS_Audio_SynthAt(&app->audio, sound_id, loops, delay, tile_x, tile_z, radius, inner);
}

void
App_SetAudioFeedback(
    struct App* app,
    const struct ToriRS_AudioFeedback* feedback)
{
    assert(app);
    if( feedback )
        app->sound.feedback = *feedback;
    else
        memset(&app->sound.feedback, 0, sizeof(app->sound.feedback));
}

void
App_SetAudioDevicePresent(
    struct App* app,
    bool present)
{
    assert(app);
    RS_Audio_SetDevicePresent(&app->audio, present);
}

void
App_PlaySong(
    struct App* app,
    int song_id,
    bool loop,
    int fade_out_ms,
    int fade_in_ms)
{
    assert(app);
    RS_Audio_Song(&app->audio, song_id, loop, fade_out_ms, fade_in_ms);
}

void
App_PlaySongWithSecondary(
    struct App* app,
    int primary_id,
    int secondary_id,
    int fade_out_ms,
    int fade_in_ms)
{
    assert(app);
    RS_Audio_SongWithSecondary(&app->audio, primary_id, secondary_id, fade_out_ms, fade_in_ms);
}

void
App_SwapSong(
    struct App* app,
    int fade_out_ms,
    int fade_in_ms)
{
    assert(app);
    RS_Audio_SongSwap(&app->audio, fade_out_ms, fade_in_ms);
}

void
App_PlayJingle(
    struct App* app,
    int jingle_id,
    int length_ms)
{
    assert(app);
    RS_Audio_Jingle(&app->audio, jingle_id, length_ms);
}

void
App_StopSong(
    struct App* app,
    int fade_out_ms)
{
    assert(app);
    RS_Audio_SongStop(&app->audio, fade_out_ms);
}

void
App_SetAmbientSound(
    struct App* app,
    int sound_id,
    int fade_ms)
{
    assert(app);
    RS_Audio_SetAmbient(&app->audio, sound_id, fade_ms);
}

int
App_DrainAudio(
    struct App* app,
    struct ToriRS_AudioCommand* out,
    int max)
{
    assert(app);
    return ToriRS_AudioQueue_Drain(&app->sound.out, out, max);
}
