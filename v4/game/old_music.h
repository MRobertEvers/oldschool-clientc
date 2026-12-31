#ifndef V4_GAME_OLD_MUSIC_H
#define V4_GAME_OLD_MUSIC_H

/* The songs of a world of 2004: General MIDI, on the instruments of a SoundFont, both from the
 * server (RevConfig [music], engine/dat1/dat1_music.h). When one begins is sound/old_song.c's.
 * Included by game/ alone. */
#include <stdbool.h>

struct GameCore;
struct PktMidiJingle;
struct PktMidiSong;

/* With Sound. Nothing where RevConfig names no instruments. */
void
GameCore_OpenOldMusic(struct GameCore* core);
/* The title's song, once: with the start of the client. */
void
GameCore_PlayTitleSong(struct GameCore* core);
/* False: this world's songs are not of 2004. */
bool
GameCore_PlayOldSong(
    struct GameCore* core,
    struct PktMidiSong const* packet);
bool
GameCore_PlayOldJingle(
    struct GameCore* core,
    struct PktMidiJingle const* packet);
/* The player's setting, 0 the loudest .. 4 none. */
void
GameCore_SetOldMusicLevel(
    struct GameCore* core,
    int level);

#endif
