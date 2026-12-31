/* The songs of 2004. When one begins and ends v3's OldMusic says; here it is played: the fade, and
 * a song that is played once more. */
#include "sound/sound_internal.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>

enum
{
    CYCLE_MS = 20,
    LOWER_EACH = 5,      /* cycles: a fade in decibels is made of short straight ones */
    TAIL_CYCLES = 3 * 50 /* the last notes ring on */
};

void
Sound_UseOldSongs(
    struct Sound* s,
    struct OldMusicRules const* rules)
{
    assert(s);
    assert(rules);
    s->old.used = true;
    OldMusic_Init(&s->old.rules, rules);
}

bool
Sound_HasOldSongs(struct Sound const* s)
{
    assert(s);
    return s->old.used;
}

static bool
sounds(struct Sound const* s)
{
    return s->music.voice != 0 && (s->old.repeats || s->cycle < s->music.until);
}

static void
do_order(
    struct Sound* s,
    struct OldMusicOrder order)
{
    struct SoundMusic* const m = &s->music;
    struct SoundOldSongs* const o = &s->old;
    struct SoundTrack const next = { .id = order.id, .jingle = order.what == OLD_MUSIC_JINGLE };
    bool const fades = m->has_next && o->fade_left > 0;

    if( order.what == OLD_MUSIC_NOTHING )
        return;
    /* A server that repeats a song sends one of silence and then the song again, both at once, when
     * it takes it to be over: as much too soon as the fade before it took. */
    if( fades && o->fade_left == o->fade_cycles && sounds(s) && next.id == m->now.id &&
        next.jingle == m->now.jingle )
    {
        m->has_next = false;
        o->fade_left = 0;
        o->again = true;
        return;
    }
    o->again = false;
    m->has_next = true;
    m->next = next;
    o->next_repeats = order.repeats;
    if( fades && order.fade_db > 0 )
        return; /* that fade goes on */
    o->fade_db = order.fade_db;
    o->fade_cycles = order.fade_db > 0 && sounds(s) ? (order.fade_ms + CYCLE_MS - 1) / CYCLE_MS : 0;
    o->fade_left = o->fade_cycles;
}

void
Sound_PlayTitleSong(
    struct Sound* s,
    int song)
{
    assert(s);
    assert(s->old.used);
    do_order(s, OldMusic_Title(&s->old.rules, song));
}

void
Sound_PlayOldSong(
    struct Sound* s,
    int song)
{
    assert(s);
    assert(s->old.used);
    do_order(s, OldMusic_Song(&s->old.rules, song));
}

void
Sound_PlayOldJingle(
    struct Sound* s,
    int jingle,
    int length_ms)
{
    assert(s);
    assert(s->old.used);
    do_order(s, OldMusic_Jingle(&s->old.rules, jingle, length_ms));
}

void
Sound_SetMusicLevel(
    struct Sound* s,
    int level)
{
    assert(s);
    assert(s->old.used);
    do_order(s, OldMusic_SetLevel(&s->old.rules, level));
    Sound_SetVolume(
        s, TORIRS_AUDIO_BUS_MUSIC, OldMusic_Volume(&s->old.rules, TORIRS_AUDIO_VOLUME_MAX));
}

void
Sound_ForgetOldSongs(struct Sound* s)
{
    if( !s->old.used )
        return;
    (void)OldMusic_Logout(&s->old.rules);
    s->old.again = false;
    s->old.fade_left = 0;
}

static void
start(
    struct Sound* s,
    struct SoundClip* clip)
{
    struct SoundMusic* const m = &s->music;

    m->until = s->cycle + clip->length + BLOCK_CYCLES;
    m->voice = Sound_Start(
        s,
        clip,
        TORIRS_AUDIO_BUS_MUSIC,
        TORIRS_AUDIO_VOLUME_MAX,
        TORIRS_AUDIO_PAN_CENTRE,
        s->old.repeats ? -1 : 0,
        0);
    if( !s->old.repeats )
        Sound_KeepClip(s, clip, clip->length + TAIL_CYCLES);
}

/* It has come to its end by itself. */
static void
end(struct Sound* s)
{
    struct SoundMusic* const m = &s->music;
    enum SoundKind const kind = m->now.jingle ? SOUND_JINGLE : SOUND_SONG;

    if( s->old.again )
        start(s, SoundClip_Find(s, kind, m->now.id));
    else
    {
        m->voice = 0;
        m->now.id = -1;
    }
    s->old.again = false;
}

/* False: it is not over. */
static bool
step_fade(struct Sound* s)
{
    struct SoundOldSongs* const o = &s->old;
    int const gone = o->fade_cycles - o->fade_left;

    if( o->fade_left == 0 || !s->music.voice )
        return true;
    if( gone % LOWER_EACH == 0 )
    {
        double const db = (double)o->fade_db * (gone + LOWER_EACH) / o->fade_cycles;
        int const volume = (int)(pow(10.0, -db / 20.0) * TORIRS_AUDIO_VOLUME_MAX + 0.5);

        *Sound_QueueCommand(s) = (struct SoundOrder){
            .what = SOUND_CHANGE,
            .voice = s->music.voice,
            .volume = volume > 0 ? volume : 1, /* 0 would be its end */
            .pan = TORIRS_AUDIO_PAN_CENTRE,
            .fade_ms = LOWER_EACH * CYCLE_MS,
        };
    }
    return --o->fade_left == 0;
}

void
Sound_StepOldSongs(struct Sound* s)
{
    struct SoundMusic* const m = &s->music;
    enum SoundKind const kind = m->now.jingle ? SOUND_JINGLE : SOUND_SONG;
    struct SoundClip* clip;

    do_order(s, OldMusic_Cycle(&s->old.rules));
    if( m->voice && !sounds(s) )
        end(s);
    if( !m->has_next || !step_fade(s) )
        return;
    s->old.fade_left = 0;
    if( m->next.id >= 0 && s->volume[TORIRS_AUDIO_BUS_MUSIC] == 0 )
        return;
    Sound_FadeOut(s, kind, m->now.id, &m->voice, 0);
    m->now.id = -1;
    clip = m->next.id >= 0
               ? SoundClip_Find(s, m->next.jingle ? SOUND_JINGLE : SOUND_SONG, m->next.id)
               : NULL;
    m->has_next = m->next.id >= 0 && !clip;
    if( !clip )
        return;
    m->now = m->next;
    s->old.repeats = s->old.next_repeats;
    start(s, clip);
}
