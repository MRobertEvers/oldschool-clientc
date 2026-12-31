#include "game/rs_old_music.h"

#include <assert.h>
#include <math.h>
#include <string.h>

enum
{
    CYCLE_MS = 20,
    LEVEL_OFF = 4
};

static int const k_volume_db[LEVEL_OFF] = OLD_MUSIC_VOLUME_DB;

void
OldMusic_Init(
    struct OldMusic* music,
    struct OldMusicRules const* rules)
{
    assert(music);
    assert(rules);
    memset(music, 0, sizeof(*music));
    music->rules = *rules;
    music->on = true;
    music->song = -1;
}

static struct OldMusicOrder
order(
    struct OldMusic* music,
    enum OldMusicDoes what,
    int id)
{
    struct OldMusicOrder o = {
        what, id, what == OLD_MUSIC_SONG && music->rules.songs_repeat, 0, 0
    };

    if( what == OLD_MUSIC_SONG && music->fades )
    {
        /* From where the player's setting has it. */
        o.fade_db = OLD_MUSIC_FADE_DB + k_volume_db[music->level];
        o.fade_ms = o.fade_db * 1000 / OLD_MUSIC_FADE_DB_PER_SECOND;
    }
    music->fades = what == OLD_MUSIC_SONG;
    return o;
}

static struct OldMusicOrder
nothing(void)
{
    return (struct OldMusicOrder){ OLD_MUSIC_NOTHING, -1, false, 0, 0 };
}

/* The server's song, which nothing must have stopped it from playing. */
static struct OldMusicOrder
play_song(struct OldMusic* music)
{
    return music->on && music->song >= 0 ? order(music, OLD_MUSIC_SONG, music->song) : nothing();
}

struct OldMusicOrder
OldMusic_Title(
    struct OldMusic* music,
    int song)
{
    assert(music);
    assert(song >= 0);
    return music->on ? order(music, OLD_MUSIC_SONG, song) : nothing();
}

struct OldMusicOrder
OldMusic_Song(
    struct OldMusic* music,
    int song)
{
    bool same;

    assert(music);
    same = song == music->song;
    music->song = song;
    if( music->cycles_left > 0 && music->rules.song_waits_for_jingle )
        return nothing();
    music->cycles_left = 0;
    return same ? nothing() : play_song(music);
}

struct OldMusicOrder
OldMusic_Jingle(
    struct OldMusic* music,
    int jingle,
    int length_ms)
{
    assert(music);
    if( !music->on )
        return nothing();
    music->cycles_left = (length_ms + CYCLE_MS - 1) / CYCLE_MS;
    return order(music, OLD_MUSIC_JINGLE, jingle);
}

struct OldMusicOrder
OldMusic_Cycle(struct OldMusic* music)
{
    assert(music);
    if( music->cycles_left == 0 || --music->cycles_left > 0 )
        return nothing();
    return play_song(music);
}

struct OldMusicOrder
OldMusic_SetLevel(
    struct OldMusic* music,
    int level)
{
    bool was_on;

    assert(music);
    if( level < 0 || level > LEVEL_OFF )
        return nothing();
    was_on = music->on;
    music->on = level != LEVEL_OFF;
    if( music->on )
        music->level = level;
    if( music->on == was_on )
        return nothing();
    music->cycles_left = 0;
    return music->on ? play_song(music) : order(music, OLD_MUSIC_STOP, -1);
}

int
OldMusic_Volume(
    struct OldMusic const* music,
    int most)
{
    assert(music);
    return (int)(pow(10.0, (double)k_volume_db[music->level] / 20.0) * (double)most + 0.5);
}

struct OldMusicOrder
OldMusic_Logout(struct OldMusic* music)
{
    assert(music);
    music->song = -1;
    music->cycles_left = 0;
    return order(music, OLD_MUSIC_STOP, -1);
}
