#ifndef V4_SOUND_SOUND_INTERNAL_H
#define V4_SOUND_SOUND_INTERNAL_H

/* sound/ alone. */
#include "game/rs_old_music.h"
#include "sound/sound.h"

enum
{
    EFFECTS_MOST = 50, /* the real client's: one more is not played */
    LATE_MOST = 10,    /* cycles; its too */
    LOOPS_MOST = 8,    /* of a soundscape */
    SETS_MOST = 8,
    PLACES_MOST = 48,
    FADE_MS = 150, /* of what hums: cut off at once it would click */
    /* A voice ends a block of the mixer (46 ms) later than was counted. */
    BLOCK_CYCLES = 3
};

struct SoundEffect
{
    int id;
    int loops;
    int delay; /* cycles left; it plays below 0 */
    bool led;  /* the clip's lead is in `delay` */
    bool placed;
    struct SoundPlace at;
};

/* One of several sounds, now and then. */
struct SoundShots
{
    int const* ids;
    int count;
    int wait_min;
    int wait_max;
    int wait; /* cycles to the next */
    int pick; /* the next one, when it is due; -1: not drawn */
    int late;
    uint32_t dice;
};

/* A SoundSource that was near once. It is remembered out of hearing too, as long as World has it:
 * so its shots go on where they were. */
struct SoundSite
{
    struct SoundSource of; /* loc -1: a free row */
    bool there;            /* in World's new list */
    bool heard;            /* in this cycle */
    bool moved;            /* its volume or side is another one than before */
    int64_t heard_at;
    int volume;
    int pan;
    int voice; /* that hums; 0: none */
    struct SoundShots shots;
};

struct SoundAmbience
{
    int id; /* -1: none */
    int fade_ms;
    struct
    {
        int id;
        int voice;
    } loops[LOOPS_MOST];
    int loop_count;
    struct SoundShots sets[SETS_MOST];
    int set_count;
};

struct SoundTrack
{
    int id; /* -1: none */
    bool jingle;
};

struct SoundMusic
{
    struct SoundTrack now;
    int voice;
    int64_t until; /* a jingle's end */
    bool has_next;
    int fade;               /* cycles until `next` may begin */
    struct SoundTrack next; /* id -1: silence */
    int next_fade_in_ms;
    int resume; /* the song that a jingle broke off; -1: none */
    int second;
};

/* Of 2004: old_song.c. It shares SoundMusic, but for `fade`, `resume` and `second`. */
struct SoundOldSongs
{
    bool used;
    struct OldMusic rules;
    bool repeats; /* what plays now */
    bool next_repeats;
    bool again; /* when it is over, once more */
    int fade_db;
    int fade_cycles;
    int fade_left; /* before the next one begins */
};

struct Sound
{
    struct RS_Soundscapes const* soundscapes;
    int64_t cycle;
    int volume[TORIRS_AUDIO_BUS_COUNT];
    int voices; /* handed out: a number is never used again */
    int x;
    int z;
    int level;
    bool anew;

    bool one_effect;
    int64_t effect_until; /* the end of the last one that was not the same again */
    int last_effect;      /* -1: none */
    int last_loops;
    struct SoundEffect effects[EFFECTS_MOST];
    int effect_count;
    struct SoundSite sites[PLACES_MOST];
    struct SoundAmbience ambience;
    struct SoundMusic music;
    struct SoundOldSongs old;

    struct SoundClip* clips;
    int clip_count;
    int clip_cap;
    struct SoundOrder* orders;
    int order_count;
    int order_cap;
    bool orders_taken; /* by the caller of the last Sound_Step */
};

/* ---- sound.c ---- */

void
SoundClip_Request(
    struct Sound* s,
    enum SoundKind kind,
    int id);
/* NULL: it is not here. */
struct SoundClip*
SoundClip_Find(
    struct Sound* s,
    enum SoundKind kind,
    int id);
struct SoundOrder*
Sound_QueueCommand(struct Sound* s);
/* It is locked for so many cycles from now. */
void
Sound_KeepClip(
    struct Sound const* s,
    struct SoundClip* clip,
    int cycles);
/* Returns the voice. `loops` -1: for ever. */
int
Sound_Start(
    struct Sound* s,
    struct SoundClip* clip,
    enum ToriRS_AudioBus bus,
    int volume,
    int pan,
    int loops,
    int fade_ms);
/* A voice that loops: it fades and is over. 0 is fine: it plays not. */
void
Sound_FadeOut(
    struct Sound* s,
    enum SoundKind kind,
    int id,
    int* voice,
    int fade_ms);
/* How it is heard from where the listener stands. False: not at all. */
bool
Sound_HeardAt(
    struct Sound const* s,
    struct SoundPlace const* at,
    int size_x,
    int size_z,
    int* volume,
    int* pan);

/* ---- near.c ---- */

void
SoundShots_RequestClips(
    struct Sound* s,
    struct SoundShots* shots);
void
Sound_RequestNearby(struct Sound* s);
void
Sound_StepAmbience(struct Sound* s);
void
Sound_StepSites(struct Sound* s);

/* ---- song.c ---- */

void
Sound_RequestSong(struct Sound* s);
void
Sound_StepSong(struct Sound* s);

/* ---- old_song.c ---- */

void
Sound_StepOldSongs(struct Sound* s);
/* The session has ended. */
void
Sound_ForgetOldSongs(struct Sound* s);

#endif
