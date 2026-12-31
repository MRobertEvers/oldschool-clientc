#ifndef V4_GAME_MUSIC_2004_H
#define V4_GAME_MUSIC_2004_H

/* The songs of a world of 2004: General MIDI, on the instruments of a SoundFont, both from the
 * server (RevConfig [music], engine/dat1/dat1_music.h). When one begins is sound/song_2004.c's.
 * Included by game/ alone. */
#include <stdbool.h>

struct GameCore;
struct PktMidiJingle;
struct PktMidiSong;

/* With Sound. Does nothing if RevConfig names no instruments. */
void
GameCore_InitMusic2004(struct GameCore* core);
/* The title screen's song, once at the start. */
void
GameCore_PlayTitleSong(struct GameCore* core);
/* False: this world's songs are not of 2004. */
bool
GameCore_PlaySong2004(
    struct GameCore* core,
    struct PktMidiSong const* packet);
bool
GameCore_PlayJingle2004(
    struct GameCore* core,
    struct PktMidiJingle const* packet);
/* The player's setting, 0 loudest to 4 off. */
void
GameCore_SetMusicLevel2004(
    struct GameCore* core,
    int level);

#endif
