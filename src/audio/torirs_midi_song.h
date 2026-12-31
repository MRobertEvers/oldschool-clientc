#ifndef SRC_AUDIO_TORIRS_MIDI_SONG_H
#define SRC_AUDIO_TORIRS_MIDI_SONG_H

/*
 * A General MIDI file (what a cache of 2004 has for a song) as the song that the music
 * player takes: the file, and which instruments it plays, on which keys. The song of an
 * Old School cache brings that list with it; here it is read from the notes.
 */

#include "audio/torirs_sf2.h"

#include <stdint.h>

struct RSCache_MusicSong;

/* Copies `midi`. NULL: it is no MIDI file. Its instruments are numbered as the synth does
 * it (ToriRS_MidiChannel::patch_id). For RSCache_MusicSongFree. */
struct RSCache_MusicSong*
ToriRS_MidiSong_New(
    uint8_t const* midi,
    int size);

/*
 * The preset of `font` for the synth's instrument `patch_id`, or -1. Where the font has not
 * the variation asked for, it is the plain instrument, or the standard drums: as in
 * TinySoundFont (tsf_channel_set_presetnumber).
 */
int
ToriRS_MidiSong_PresetOf(
    struct ToriRS_Sf2 const* font,
    int patch_id);

#endif
