/* The songs of 2004. When one begins and ends v3's OldMusic says; here it is played: the fade, and
 * a song that is played once more. */
#include "sound/sound_internal.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>

enum
{
    CYCLE_MS = 20,
    FADE_STEP_CYCLES = 5,     /* cycles: a fade in decibels is made of short straight ones */
    SONG_TAIL_CYCLES = 3 * 50 /* the last notes ring on */
};

void
Sound_UseSongRules2004(
    struct Sound* s,
    struct OldMusicRules const* rules)
{
    assert(s);
    assert(rules);
    s->songs_2004.is_active = true;
    OldMusic_Init(&s->songs_2004.rules, rules);
}

bool
Sound_HasSongRules2004(struct Sound const* s)
{
    assert(s);
    return s->songs_2004.is_active;
}

static bool
is_playing(struct Sound const* s)
{
    return s->music.voice != 0 && (s->songs_2004.repeats || s->cycle < s->music.end_cycle);
}

static void
apply_music_command(
    struct Sound* s,
    struct OldMusicOrder order)
{
    struct SoundMusic* const m = &s->music;
    struct SoundSongs2004* const o = &s->songs_2004;
    struct SoundTrack const next = { .id = order.id, .jingle = order.what == OLD_MUSIC_JINGLE };
    bool const fades = m->has_next && o->fade_left > 0;

    if( order.what == OLD_MUSIC_NOTHING )
        return;
    /* A server that repeats a song sends one of silence and then the song again, both at once, when
     * it takes it to be over: as much too soon as the fade before it took. */
    if( fades && o->fade_left == o->fade_cycles && is_playing(s) && next.id == m->now.id &&
        next.jingle == m->now.jingle )
    {
        m->has_next = false;
        o->fade_left = 0;
        o->plays_again = true;
        return;
    }
    o->plays_again = false;
    m->has_next = true;
    m->next = next;
    o->next_repeats = order.repeats;
    if( fades && order.fade_db > 0 )
        return; /* that fade goes on */
    o->fade_db = order.fade_db;
    o->fade_cycles =
        order.fade_db > 0 && is_playing(s) ? (order.fade_ms + CYCLE_MS - 1) / CYCLE_MS : 0;
    o->fade_left = o->fade_cycles;
}

void
Sound_PlayTitleSong(
    struct Sound* s,
    int song)
{
    assert(s);
    assert(s->songs_2004.is_active);
    apply_music_command(s, OldMusic_Title(&s->songs_2004.rules, song));
}

void
Sound_PlaySong2004(
    struct Sound* s,
    int song)
{
    assert(s);
    assert(s->songs_2004.is_active);
    apply_music_command(s, OldMusic_Song(&s->songs_2004.rules, song));
}

void
Sound_PlayJingle2004(
    struct Sound* s,
    int jingle,
    int length_ms)
{
    assert(s);
    assert(s->songs_2004.is_active);
    apply_music_command(s, OldMusic_Jingle(&s->songs_2004.rules, jingle, length_ms));
}

void
Sound_SetMusicLevel2004(
    struct Sound* s,
    int level)
{
    assert(s);
    assert(s->songs_2004.is_active);
    apply_music_command(s, OldMusic_SetLevel(&s->songs_2004.rules, level));
    Sound_SetVolume(
        s, TORIRS_AUDIO_BUS_MUSIC, OldMusic_Volume(&s->songs_2004.rules, TORIRS_AUDIO_VOLUME_MAX));
}

void
Sound_ResetSongs2004(struct Sound* s)
{
    if( !s->songs_2004.is_active )
        return;
    (void)OldMusic_Logout(&s->songs_2004.rules);
    s->songs_2004.plays_again = false;
    s->songs_2004.fade_left = 0;
}

static void
start_song(
    struct Sound* s,
    struct SoundClip* clip)
{
    struct SoundMusic* const m = &s->music;

    m->end_cycle = s->cycle + clip->length_cycles + MIXER_BLOCK_CYCLES;
    m->voice = Sound_StartVoice(
        s,
        clip,
        TORIRS_AUDIO_BUS_MUSIC,
        TORIRS_AUDIO_VOLUME_MAX,
        TORIRS_AUDIO_PAN_CENTRE,
        s->songs_2004.repeats ? -1 : 0,
        0);
    if( !s->songs_2004.repeats )
        Sound_KeepClipLocked(s, clip, clip->length_cycles + SONG_TAIL_CYCLES);
}

/* It has come to its end by itself. */
static void
handle_song_end(struct Sound* s)
{
    struct SoundMusic* const m = &s->music;
    enum SoundKind const kind = m->now.jingle ? SOUND_JINGLE : SOUND_SONG;

    if( s->songs_2004.plays_again )
        start_song(s, SoundClip_FindLoaded(s, kind, m->now.id));
    else
    {
        m->voice = 0;
        m->now.id = -1;
    }
    s->songs_2004.plays_again = false;
}

/* False: it is not over. */
static bool
step_fade_out(struct Sound* s)
{
    struct SoundSongs2004* const o = &s->songs_2004;
    int const gone = o->fade_cycles - o->fade_left;

    if( o->fade_left == 0 || !s->music.voice )
        return true;
    if( gone % FADE_STEP_CYCLES == 0 )
    {
        double const db = (double)o->fade_db * (gone + FADE_STEP_CYCLES) / o->fade_cycles;
        int const volume = (int)(pow(10.0, -db / 20.0) * TORIRS_AUDIO_VOLUME_MAX + 0.5);

        *Sound_AddCommand(s) = (struct SoundCommand){
            .kind = SOUND_CHANGE,
            .voice = s->music.voice,
            .volume = volume > 0 ? volume : 1, /* 0 would be its end */
            .pan = TORIRS_AUDIO_PAN_CENTRE,
            .fade_ms = FADE_STEP_CYCLES * CYCLE_MS,
        };
    }
    return --o->fade_left == 0;
}

void
Sound_StepSongs2004(struct Sound* s)
{
    struct SoundMusic* const m = &s->music;
    enum SoundKind const kind = m->now.jingle ? SOUND_JINGLE : SOUND_SONG;
    struct SoundClip* clip;

    apply_music_command(s, OldMusic_Cycle(&s->songs_2004.rules));
    if( m->voice && !is_playing(s) )
        handle_song_end(s);
    if( !m->has_next || !step_fade_out(s) )
        return;
    s->songs_2004.fade_left = 0;
    if( m->next.id >= 0 && s->volume[TORIRS_AUDIO_BUS_MUSIC] == 0 )
        return;
    Sound_FadeOutVoice(s, kind, m->now.id, &m->voice, 0);
    m->now.id = -1;
    clip = m->next.id >= 0
               ? SoundClip_FindLoaded(s, m->next.jingle ? SOUND_JINGLE : SOUND_SONG, m->next.id)
               : NULL;
    m->has_next = m->next.id >= 0 && !clip;
    if( !clip )
        return;
    m->now = m->next;
    s->songs_2004.repeats = s->songs_2004.next_repeats;
    start_song(s, clip);
}
