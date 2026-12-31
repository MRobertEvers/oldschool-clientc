#ifndef SRC_GAME_RS_OLD_MUSIC_H
#define SRC_GAME_RS_OLD_MUSIC_H

/*
 * When a song of the 2004 clients begins and ends. It plays nothing: each call says what the
 * music player is to do. Reference Client: midiSong, nextMidiSong, nextMusicDelay, midiActive
 * (Java 225, 245.2 and 254, and LostCity's TypeScript client for 289).
 *
 *   the title's song     begins with the client, and is no song of the world's: the first one
 *                        the server names replaces it. It does not come back after a logout.
 *   a song               goes out before the next begins. The same one again changes nothing.
 *                        When it is over it begins again, or it is silent then (OldMusicRules).
 *   a jingle             at once. The song begins again when the time is over that the packet
 *                        gives the jingle, not when the jingle is.
 *   music off            silence, and what the server names meanwhile is remembered.
 *
 * What the volume and the fade are is LostCity's TypeScript client's: in the original this is
 * in the part of the client that nobody has.
 */

#include <stdbool.h>

/* ---- to change after listening ---- */

/* A song goes down so far, and is cut off there; the next begins at its full volume. */
#define OLD_MUSIC_FADE_DB 36
#define OLD_MUSIC_FADE_DB_PER_SECOND 5
/* The player's four settings, in decibels. */
#define OLD_MUSIC_VOLUME_DB { 0, -4, -8, -12 }

struct OldMusicRules
{
    /* 254 and later: a song named while a jingle plays waits for the jingle's end. Before,
     * it ends the jingle. */
    bool song_waits_for_jingle;
    /* A song begins again when it is over. Not where the music tab has a LOOP button (274
     * and later): there the server does it, when the player wants it, by sending the song
     * again after its time, with one that is silence before it. */
    bool songs_repeat;
};

struct OldMusic
{
    struct OldMusicRules rules;
    bool on;
    /* The server's, -1: none yet. */
    int song;
    /* Of the jingle, 20 ms each: 0 when none plays. */
    int cycles_left;
    /* What plays now began as a song: only that is faded out. */
    bool fades;
    int level;
};

enum OldMusicDoes
{
    OLD_MUSIC_NOTHING = 0,
    OLD_MUSIC_SONG,
    OLD_MUSIC_JINGLE,
    OLD_MUSIC_STOP
};

struct OldMusicOrder
{
    enum OldMusicDoes what;
    int id;
    bool repeats;
    /* What plays goes down by so many decibels first, in so many milliseconds. 0: at once. */
    int fade_db;
    int fade_ms;
};

/* Its settings are the loudest until OldMusic_SetLevel. */
void
OldMusic_Init(
    struct OldMusic* music,
    struct OldMusicRules const* rules);

struct OldMusicOrder
OldMusic_Title(
    struct OldMusic* music,
    int song);

/* MIDI_SONG. -1: none. */
struct OldMusicOrder
OldMusic_Song(
    struct OldMusic* music,
    int song);

/* MIDI_JINGLE. */
struct OldMusicOrder
OldMusic_Jingle(
    struct OldMusic* music,
    int jingle,
    int length_ms);

/* 20 ms have passed. */
struct OldMusicOrder
OldMusic_Cycle(struct OldMusic* music);

/* The player's setting (varp clientcode 3): 0 loudest .. 3, 4 off. */
struct OldMusicOrder
OldMusic_SetLevel(
    struct OldMusic* music,
    int level);

/* Of `level`, 0..`most`; `most` when it is off. */
int
OldMusic_Volume(
    struct OldMusic const* music,
    int most);

struct OldMusicOrder
OldMusic_Logout(struct OldMusic* music);

#endif
