#ifndef V4_SOUND_SOUND_H
#define V4_SOUND_SOUND_H

/*
 * What plays, and how loud: effects, what hums near the listener, the ambience of a place, the
 * song.
 *
 * It has no samples and tells nobody. Every 20 ms GameCore goes through this, in this order:
 *
 *     Sound_BeginStep      where the listener stands
 *     Sound_AddSource       each thing on his level that sounds by itself (World has the list)
 *     Sound_ListClips      which sounds are needed: GameCore locks and unlocks them in Scene, and
 *                          says
 *                      which of them are here
 *     Sound_EndStep       what is due and here is played: the orders for the mixer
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
struct RSCache_Dat2ConfigFrameSound;
struct Sound;

struct Sound*
Sound_New(struct RS_Soundscapes const* soundscapes); /* kept, read later */
void
Sound_Free(struct Sound* s); /* NULL is fine */
/* The session has ended: silence. The volumes stay. */
void
Sound_Reset(struct Sound* s);

/* ---- what is wanted ---- */

/* 0..TORIRS_AUDIO_VOLUME_MAX, with the master volume included. All are 0 at first. While a bus
 * has volume 0, nothing is loaded for it. */
void
Sound_SetVolume(
    struct Sound* s,
    enum ToriRS_AudioBus bus,
    int volume);

/* The rule of 2004: an effect that would end before the last one is not played. */
void
Sound_SetSingleEffectRule(
    struct Sound* s,
    bool one);

struct SoundPosition
{
    int x;
    int z;
    int radius;             /* tiles; it is silent beyond. 0: not said */
    int full_volume_radius; /* tiles; it is at its full volume within */
};
/* Plays an effect after `delay` cycles. `at` NULL: everywhere the same. */
void
Sound_PlayEffect(
    struct Sound* s,
    int effect,
    int loops,
    int delay,
    struct SoundPosition const* at);
/* A frame of a sequence may have several sounds: the one of them that is heard this time, at random
 * and by their weights. `count` 1 or more. */
struct RSCache_Dat2ConfigFrameSound const*
Sound_ChooseFrameSound(
    struct Sound* s,
    struct RSCache_Dat2ConfigFrameSound const* sounds,
    int count);
/* Plays the song in a loop; if it plays already, it goes on. `second` (-1: none): the song for
 * Sound_SwapToSecondSong. */
void
Sound_PlaySong(
    struct Sound* s,
    int song,
    int second,
    int fade_out_ms,
    int fade_in_ms);
void
Sound_SwapToSecondSong(
    struct Sound* s,
    int fade_out_ms,
    int fade_in_ms);
void
Sound_StopSong(
    struct Sound* s,
    int fade_out_ms);
/* Plays the jingle once; then the song begins again. */
void
Sound_PlayJingle(
    struct Sound* s,
    int jingle);
/* ---- THE SONGS OF 2004 (song_2004.c): in place of the four above ---- */

/* From now on songs follow the rules of 2004 (v3's game/rs_old_music.h): the server names one
 * song after another, and a jingle says when its song goes on. */
void
Sound_UseSongRules2004(
    struct Sound* s,
    struct OldMusicRules const* rules);
void
Sound_PlayTitleSong(
    struct Sound* s,
    int song);
/* Songs end there, so the length of each has to be given (SoundClip::length_cycles). */
bool
Sound_HasSongRules2004(struct Sound const* s);
/* The song for this area. -1: none; the one that plays goes on to its end. */
void
Sound_PlaySong2004(
    struct Sound* s,
    int song);
void
Sound_PlayJingle2004(
    struct Sound* s,
    int jingle,
    int length_ms);
/* The player's setting: 0 is the loudest, 3 the quietest, 4 off. Other values are ignored. */
void
Sound_SetMusicLevel2004(
    struct Sound* s,
    int level);

/* A soundscape of the cache or, if there is none by this id, a single effect. -1: none. */
void
Sound_SetAmbience(
    struct Sound* s,
    int id,
    int fade_ms);

/* ---- every 20 ms ---- */

/* Starts a step with the player's position. `anew`: World's list of sound sources has changed:
 * all are added again, and those that are not are dropped. */
void
Sound_BeginStep(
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
    int full_volume_radius;
    int loop_sound;           /* -1: none */
    int const* random_sounds; /* one of them now and then. Read until Sound_EndStep */
    int random_sound_count;
    int wait_min; /* cycles between two of them */
    int wait_max;
};

/* This loc makes a sound: finds out whether and how loud the player hears it. Called for every
 * source near the player in each step. */
void
Sound_AddSource(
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
    bool is_loaded;
    int lead_cycles;   /* cycles of silence that were cut off its front */
    int length_cycles; /* cycles, rounded up. A song's only if Sound_HasSongRules2004 */

    bool needed; /* else it is to be unlocked: GameCore does, and Sound forgets it in this step */
    int last_voice; /* played last */
    int64_t plays_until;
};

/* Every clip that Sound uses, for GameCore to load or unlock (SoundClip::needed). */
struct SoundClip*
Sound_ListClips(
    struct Sound* s,
    int* out_count);

struct SoundCommand
{
    enum
    {
        SOUND_PLAY,
        SOUND_CHANGE,
        SOUND_STOP,
        SOUND_BUS_VOLUME /* of `bus` */
    } kind;
    int voice;
    int asset;
    enum ToriRS_AudioBus bus;
    /* As in struct ToriRS_AudioCommand. */
    int volume;
    int pan;
    int loops;
    int fade_ms;
};
/* Plays what is due, and returns the mixer commands of this step; valid until the next call to
 * Sound. */
struct SoundCommand const*
Sound_EndStep(
    struct Sound* s,
    int* out_count);

#endif
