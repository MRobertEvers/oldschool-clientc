#include "music_song.h"
#include "../forms/music/music_forms.h"

/*
 * The public song entry points. The decoder is the jmid_v1 form
 * (src/forms/music/jmid_v1.c, sharing jmid_parts.c): every dat2 revision lays
 * tracks and jingles out that way, and the decode takes no profile, so these
 * forward to it unconditionally. A caller that wants the revision's statement
 * of it reads `rev->music.track.form` / `.jingle.form`.
 */

struct RSCache_MusicSong*
RSCache_MusicSongNewDecode(
    const char* data,
    int data_size)
{
    return jmid_v1_decode(data, data_size);
}

void
RSCache_MusicSongFree(struct RSCache_MusicSong* song)
{
    jmid_song_free(song);
}

struct RSCache_MusicSongDecode*
RSCache_MusicSongDecodeNew(
    const char* data,
    int data_size)
{
    return jmid_v1_decode_new(data, data_size);
}

bool
RSCache_MusicSongDecodeStep(
    struct RSCache_MusicSongDecode* decode,
    int unit_budget)
{
    return jmid_decode_step(decode, unit_budget);
}

struct RSCache_MusicSong*
RSCache_MusicSongDecodeTake(struct RSCache_MusicSongDecode* decode)
{
    return jmid_decode_take(decode);
}

void
RSCache_MusicSongDecodeFree(struct RSCache_MusicSongDecode* decode)
{
    jmid_decode_free(decode);
}
