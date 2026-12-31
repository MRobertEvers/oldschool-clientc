/* The song, and the jingle that breaks it off. */
#include "sound/sound_internal.h"

#include <assert.h>
#include <stddef.h>

static bool
is_same_track(
    struct SoundTrack a,
    struct SoundTrack b)
{
    return a.id == b.id && a.jingle == b.jingle;
}

static enum SoundKind
get_track_kind(struct SoundTrack track)
{
    return track.jingle ? SOUND_JINGLE : SOUND_SONG;
}

/* v3's rules (ToriRS_Music_Request). `next.id` -1: silence. */
static void
change_track(
    struct Sound* s,
    struct SoundTrack next,
    int fade_out_ms,
    int fade_in_ms)
{
    struct SoundMusic* const m = &s->music;

    if( next.jingle && m->now.id >= 0 && !m->now.jingle )
        m->resume_song = m->now.id;
    else if( !next.jingle )
        m->resume_song = -1;
    /* The server says a region's song again and again. */
    if( m->has_next && is_same_track(next, m->next) )
        return;
    if( is_same_track(next, m->now) && (m->voice || next.id < 0) )
    {
        m->has_next = false;
        return;
    }
    m->has_next = true;
    m->next = next;
    m->next_fade_in_ms = fade_in_ms;
    /* This cycle is one of the fade, and the next song begins in the one after it. */
    m->fade_cycles_left = fade_out_ms > 0 ? (fade_out_ms + 19) / 20 + 1 : 0;
    if( m->voice && m->fade_cycles_left > 0 )
        Sound_FadeOutVoice(s, get_track_kind(m->now), m->now.id, &m->voice, fade_out_ms);
}

void
Sound_PlaySong(
    struct Sound* s,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms)
{
    assert(s);
    change_track(s, (struct SoundTrack){ .id = song < 0 ? -1 : song }, fade_out_ms, fade_in_ms);
    if( second >= 0 )
        s->music.swap_song = second;
}

void
Sound_StopSong(
    struct Sound* s,
    int fade_out_ms)
{
    Sound_PlaySong(s, -1, -1, fade_out_ms, 0);
}

void
Sound_SwapToSecondSong(
    struct Sound* s,
    int fade_out_ms,
    int fade_in_ms)
{
    struct SoundMusic* const m = &s->music;
    int const out = m->now.id;

    assert(s);
    if( m->swap_song < 0 || out < 0 || m->now.jingle || m->has_next )
        return;
    change_track(s, (struct SoundTrack){ .id = m->swap_song }, fade_out_ms, fade_in_ms);
    m->swap_song = out;
}

void
Sound_PlayJingle(
    struct Sound* s,
    int jingle)
{
    assert(s);
    if( jingle >= 0 )
        change_track(s, (struct SoundTrack){ .id = jingle, .jingle = true }, 0, 0);
}

/* The next one is asked for while the old one fades: so it is here in time. */
void
Sound_RequestSongClips(struct Sound* s)
{
    struct SoundMusic const* const m = &s->music;

    if( m->voice )
        SoundClip_RequestAsset(s, get_track_kind(m->now), m->now.id);
    if( s->volume[TORIRS_AUDIO_BUS_MUSIC] == 0 )
        return;
    if( m->has_next && m->next.id >= 0 )
        SoundClip_RequestAsset(s, get_track_kind(m->next), m->next.id);
}

void
Sound_StepSong(struct Sound* s)
{
    struct SoundMusic* const m = &s->music;
    struct SoundClip* clip;

    if( m->now.jingle && m->now.id >= 0 && s->cycle >= m->end_cycle )
    {
        int const back = m->resume_song;

        m->now = (struct SoundTrack){ .id = -1 };
        m->voice = 0; /* it has ended by itself */
        if( back >= 0 && !m->has_next )
            change_track(s, (struct SoundTrack){ .id = back }, 0, 0);
        m->resume_song = -1;
        return;
    }
    if( !m->has_next || (m->fade_cycles_left > 0 && --m->fade_cycles_left > 0) )
        return;
    Sound_FadeOutVoice(s, get_track_kind(m->now), m->now.id, &m->voice, 0);
    m->now = (struct SoundTrack){ .id = -1 };
    if( m->next.id < 0 )
        m->has_next = false;
    clip = m->next.id >= 0 && s->volume[TORIRS_AUDIO_BUS_MUSIC] > 0
               ? SoundClip_FindLoaded(s, get_track_kind(m->next), m->next.id)
               : NULL;
    if( !clip )
        return;
    m->now = m->next;
    m->has_next = false;
    m->end_cycle = s->cycle + clip->length_cycles + MIXER_BLOCK_CYCLES;
    m->voice = Sound_StartVoice(
        s,
        clip,
        TORIRS_AUDIO_BUS_MUSIC,
        TORIRS_AUDIO_VOLUME_MAX,
        TORIRS_AUDIO_PAN_CENTRE,
        m->now.jingle ? 0 : -1,
        m->next_fade_in_ms);
}
