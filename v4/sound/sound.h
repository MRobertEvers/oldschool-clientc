#ifndef V4_SOUND_SOUND_H
#define V4_SOUND_SOUND_H

/*
 * What plays, and how loud: effects, what hums near the listener, the ambience of a place, the
 * song.
 *
 * It has no samples and tells nobody. Every 20 ms GameCore goes through this, in this order:
 *
 *     Sound_Begin      where the listener stands
 *     Sound_FindNearby       each thing on his level that sounds by itself (World has the list)
 *     Sound_Clips      which sounds are needed: GameCore locks and unlocks them in Scene, and says
 *                      which of them are here
 *     Sound_Step       what is due and here is played: the orders for the mixer
 *
 * No packet waits for a sound. An effect that is not here within ten cycles of its time is dropped,
 * as in v3: better none than one that belongs to the last blow. What hums, and a song, begins when
 * it is here.
 *
 * Tiles are absolute, so another map changes nothing. A cycle is 20 ms.
 */

#include "audio/torirs_audio.h"

#include <stdbool.h>
#include <stdint.h>

struct OldMusicRules;
struct RS_Soundscapes;
struct Sound;

struct Sound*
Sound_New(struct RS_Soundscapes const* soundscapes); /* kept, read later */
void
Sound_Free(struct Sound* s); /* NULL is fine */
/* The session has ended: silence. The volumes stay. */
void
Sound_Clear(struct Sound* s);

/* ---- what is wanted ---- */

/* 0..TORIRS_AUDIO_VOLUME_MAX, the master's in it. All are 0 at first. Nothing is asked for that a
 * volume of 0 would silence. */
void
Sound_SetVolume(
    struct Sound* s,
    enum ToriRS_AudioBus bus,
    int volume);

/* The client of 2004: an effect that would be over before the last one is not played at all; the
 * last one again always is. */
void
Sound_SetOneEffect(
    struct Sound* s,
    bool one);

struct SoundPlace
{
    int x;
    int z;
    int radius; /* tiles; it is silent beyond. 0: not said */
    int inner;  /* tiles; it is at its full volume within */
};
/* `at` NULL: everywhere the same. */
void
Sound_Play(
    struct Sound* s,
    int effect,
    int loops,
    int delay,
    struct SoundPlace const* at);
/* Over and over. One that plays already goes on. `second` (-1: none): what Sound_SwapSong changes
 * it for. */
void
Sound_PlaySong(
    struct Sound* s,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms);
void
Sound_SwapSong(
    struct Sound* s,
    int fade_out_ms,
    int fade_in_ms);
void
Sound_StopSong(
    struct Sound* s,
    int fade_out_ms);
/* Once; then the song begins again. */
void
Sound_PlayJingle(
    struct Sound* s,
    int jingle);
/* ---- THE SONGS OF 2004 (old_song.c): in place of the four above ---- */

/* From now on. What the rules are v3 says (game/rs_old_music.h): the server names one song after
 * another, and says of a jingle after how long its song begins again. */
void
Sound_UseOldSongs(
    struct Sound* s,
    struct OldMusicRules const* rules);
void
Sound_PlayTitleSong(
    struct Sound* s,
    int song);
/* They end: so how long each lasts has to be said (struct SoundClip). */
bool
Sound_HasOldSongs(struct Sound const* s);
/* -1: none is named any more. What plays goes on. */
void
Sound_PlayOldSong(
    struct Sound* s,
    int song);
void
Sound_PlayOldJingle(
    struct Sound* s,
    int jingle,
    int length_ms);
/* The player's: 0 the loudest, 3 the lowest, 4 none. Others are no level. */
void
Sound_SetMusicLevel(
    struct Sound* s,
    int level);

/* A soundscape of the cache, or, if it has none of that name, one effect. -1: none. */
void
Sound_SetAmbience(
    struct Sound* s,
    int id,
    int fade_ms);

/* ---- every 20 ms ---- */

/* `anew`: World's list of what sounds is another one than in the last cycle. Then every source of
 * it is said, on all levels, and Sound forgets those that are not in it any more. */
void
Sound_Begin(
    struct Sound* s,
    int x,
    int z,
    int level,
    bool anew);

/* A loc that hums, that clanks now and then, or both. */
struct SoundSource
{
    int loc;
    int x; /* its south-west tile */
    int z;
    int level;
    int size_x;
    int size_z;
    int radius;
    int inner;
    int hum;           /* -1: none */
    int const* others; /* one of them now and then. Read until Sound_Step */
    int other_count;
    int wait_min; /* cycles between two of them */
    int wait_max;
};
void
Sound_FindNearby(
    struct Sound* s,
    struct SoundSource const* source);

enum SoundKind
{
    SOUND_EFFECT,
    SOUND_SONG,
    SOUND_JINGLE
};

/* One that is needed, or was. `asset`, `here`, `lead` and `length` are GameCore's to write. */
struct SoundClip
{
    enum SoundKind kind;
    int id;    /* the cache's */
    int asset; /* locked. 0: not yet */
    bool here;
    int lead;   /* cycles of silence that were cut off its front */
    int length; /* cycles, rounded up. A song's only if Sound_HasOldSongs */

    bool needed; /* else it is to be unlocked: GameCore does, and Sound forgets it in this step */
    int voice;   /* played last */
    int64_t plays_until;
};
struct SoundClip*
Sound_Clips(
    struct Sound* s,
    int* out_count);

struct SoundOrder
{
    enum
    {
        SOUND_PLAY,
        SOUND_CHANGE,
        SOUND_STOP,
        SOUND_VOLUME /* of `bus` */
    } what;
    int voice;
    int asset;
    enum ToriRS_AudioBus bus;
    /* As in struct ToriRS_AudioCommand. */
    int volume;
    int pan;
    int loops;
    int fade_ms;
};
/* Good until something else is called. */
struct SoundOrder const*
Sound_Step(
    struct Sound* s,
    int* out_count);

#endif
