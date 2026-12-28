#ifndef COOP_SONG_UNPACK_H
#define COOP_SONG_UNPACK_H

/*
 * SONG UNPACK: a track or a jingle of the music tables as a MIDI file, with the
 * instruments it plays and the notes it plays on each.
 */

#include "task/task_sealed.h"

#include <rscache.h>

#include <stdint.h>

struct RSCache_MusicSong;
struct RSCache_MusicSongDecode;

/* How much of an unpack one step does (RSCache_MusicSongDecodeStep's units):
 * a fraction of a millisecond, of up to 2.9 ms natively. */
#define COOP_SONG_UNPACK_STEP_UNITS 16384

struct CoopSongUnpackIn
{
    /* RSCACHE_DAT2_TABLE_MUSIC_TRACKS or _JINGLES. */
    int32_t table;
    int32_t song_id;
};

/* The part. */
struct CoopSongUnpackOut
{
    int32_t midi_size;
    int32_t track_count;
    int32_t division;
    int32_t patch_count;
    CoopOffset midi;
    /* struct RSCache_MusicSongPatch. */
    CoopOffset patches;
};

struct CoopParcel*
CoopSongUnpack_In(
    int table,
    int song_id);

/* The song in `part`, the caller's (RSCache_MusicSongFree). */
struct RSCache_MusicSong*
CoopSongUnpack_Open(struct CoopParcel const* part);

enum ToriRS_TaskStep
CoopSongUnpack_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopSongUnpack_Step(struct CoopSealed* self);

void
CoopSongUnpack_Free(void* state);

struct CoopSongUnpackState
{
    struct RSCache_MusicSongDecode* decode;
};

#define COOP_SONG_UNPACK_KIND                                                                      \
    { .name = "song unpack",                                                                       \
      .state_bytes = sizeof(struct CoopSongUnpackState),                                           \
      .peak_bytes = 1024u * 1024u,                                                                 \
      .rounds_max = 1,                                                                             \
      .begin = CoopSongUnpack_Begin,                                                               \
      .step = CoopSongUnpack_Step,                                                                 \
      .free = CoopSongUnpack_Free }

#endif
