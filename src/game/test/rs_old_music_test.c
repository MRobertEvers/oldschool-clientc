/*
 * When a song of the 2004 clients begins and ends (game/rs_old_music.h). The rules are the
 * reference's (Client: midiSong, nextMidiSong, nextMusicDelay, midiActive); each case here says
 * what the packets are and what the player is then told.
 *
 *   make -C src test-old-music
 */

#include "game/rs_old_music.h"

#include <stdio.h>

static int g_failures;
/* What the rules say of a song that is over. */
static bool g_repeats;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                 \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static bool
is(
    struct OldMusicOrder order,
    enum OldMusicDoes what,
    int id,
    int fade_db)
{
    bool const ok = order.what == what &&
                    (what == OLD_MUSIC_NOTHING || what == OLD_MUSIC_STOP || order.id == id) &&
                    order.fade_db == fade_db &&
                    order.fade_ms == fade_db * 1000 / OLD_MUSIC_FADE_DB_PER_SECOND &&
                    order.repeats == (what == OLD_MUSIC_SONG && g_repeats);

    if( !ok )
        printf(
            "  is %d id %d, %d dB in %d ms\n",
            (int)order.what,
            order.id,
            order.fade_db,
            order.fade_ms);
    return ok;
}

#define NOTHING(order) CHECK(is(order, OLD_MUSIC_NOTHING, -1, 0))
#define SONG(order, id, fade) CHECK(is(order, OLD_MUSIC_SONG, id, fade))
#define JINGLE(order, id) CHECK(is(order, OLD_MUSIC_JINGLE, id, 0))
#define STOP(order) CHECK(is(order, OLD_MUSIC_STOP, -1, 0))

/* `count` cycles in which nothing is to happen. */
static void
quiet(
    struct OldMusic* m,
    int count)
{
    for( int i = 0; i < count; i++ )
        NOTHING(OldMusic_Cycle(m));
}

static void
begin(
    struct OldMusic* m,
    bool song_waits)
{
    OldMusic_Init(
        m,
        &(struct OldMusicRules){ .song_waits_for_jingle = song_waits, .songs_repeat = g_repeats });
}

static void
test_songs(void)
{
    struct OldMusic m;

    begin(&m, true);
    SONG(OldMusic_Title(&m, 0), 0, 0);
    /* The first song fades the title's out, also when it is the same one. */
    SONG(OldMusic_Song(&m, 76), 76, 36);
    NOTHING(OldMusic_Song(&m, 76));
    quiet(&m, 1000);
    SONG(OldMusic_Song(&m, 62), 62, 36);
    /* None is no reason to stop. */
    NOTHING(OldMusic_Song(&m, -1));
    SONG(OldMusic_Song(&m, 62), 62, 36);
    STOP(OldMusic_Logout(&m));
    /* The next session's first is new, whatever it is, and nothing is left to fade. */
    SONG(OldMusic_Song(&m, 62), 62, 0);
}

static void
test_jingle(void)
{
    struct OldMusic m;

    begin(&m, true);
    SONG(OldMusic_Song(&m, 76), 76, 0);
    JINGLE(OldMusic_Jingle(&m, 233, 1010), 233);
    /* 1010 ms are 51 cycles. */
    quiet(&m, 50);
    SONG(OldMusic_Cycle(&m), 76, 0);
    quiet(&m, 100);

    /* A jingle over a jingle: the time is the second's. */
    JINGLE(OldMusic_Jingle(&m, 233, 1000), 233);
    quiet(&m, 40);
    JINGLE(OldMusic_Jingle(&m, 233, 1000), 233);
    quiet(&m, 49);
    /* From 254 on a song waits for it. */
    NOTHING(OldMusic_Song(&m, 5));
    SONG(OldMusic_Cycle(&m), 5, 0);
    quiet(&m, 100);

    /* No song before it: silence after it. */
    begin(&m, true);
    JINGLE(OldMusic_Jingle(&m, 233, 40), 233);
    quiet(&m, 10);

    /* Before 254 it ends the jingle, and the same song again takes its return away (sic). */
    begin(&m, false);
    SONG(OldMusic_Song(&m, 76), 76, 0);
    JINGLE(OldMusic_Jingle(&m, 233, 1000), 233);
    SONG(OldMusic_Song(&m, 5), 5, 0);
    quiet(&m, 100);
    JINGLE(OldMusic_Jingle(&m, 233, 1000), 233);
    NOTHING(OldMusic_Song(&m, 5));
    quiet(&m, 100);
}

/* The server's own loop (the content of 274 and later, musicplayer.rs2): after the song's time
 * comes a song that is silence, and in the same tick the song again. Both have to be asked for;
 * that nothing is faded then, because nothing plays any more, is the player's to know. */
static void
test_server_loop(void)
{
    struct OldMusic m;

    begin(&m, true);
    SONG(OldMusic_Song(&m, 76), 76, 0);
    quiet(&m, 5000);
    SONG(OldMusic_Song(&m, 151), 151, 36);
    SONG(OldMusic_Song(&m, 76), 76, 36);
}

static void
test_levels(void)
{
    static int const volumes[] = { 255, 161, 102, 64 };
    struct OldMusic m;

    begin(&m, true);
    SONG(OldMusic_Song(&m, 76), 76, 0);
    for( int level = 0; level < 4; level++ )
    {
        NOTHING(OldMusic_SetLevel(&m, level));
        CHECK(OldMusic_Volume(&m, 255) == volumes[level]);
    }
    /* A fade begins where the level has it: 12 dB down there are 24 left. */
    SONG(OldMusic_Song(&m, 77), 77, 24);

    STOP(OldMusic_SetLevel(&m, 4));
    NOTHING(OldMusic_SetLevel(&m, 4));
    NOTHING(OldMusic_Song(&m, 5));
    NOTHING(OldMusic_Jingle(&m, 233, 1000));
    quiet(&m, 100);
    SONG(OldMusic_SetLevel(&m, 1), 5, 0);

    /* Off in the middle of a jingle: the time is up. */
    JINGLE(OldMusic_Jingle(&m, 233, 1000), 233);
    STOP(OldMusic_SetLevel(&m, 4));
    quiet(&m, 100);
    SONG(OldMusic_SetLevel(&m, 0), 5, 0);
    /* A value that is no level. */
    NOTHING(OldMusic_SetLevel(&m, 9));
    CHECK(OldMusic_Volume(&m, 255) == 255);
}

int
main(void)
{
    for( int i = 0; i < 2; i++ )
    {
        g_repeats = i == 1;
        test_songs();
        test_jingle();
        test_server_loop();
        test_levels();
    }
    printf("rs_old_music_test: %d failures\n", g_failures);
    return g_failures != 0;
}
