#ifndef V4_SOUND_SOUND_INTERNAL_H
#define V4_SOUND_SOUND_INTERNAL_H

/* sound/ alone. */
#include "game/rs_old_music.h"
#include "sound/sound.h"

/* v3's, for the sounds of frames. */
#define FIRST_RANDOM_STATE 0x9e3779b9u

enum
{
    MAX_EFFECTS = 50,       /* the real client's: one more is not played */
    MAX_CYCLES_LATE = 10,   /* cycles; its too */
    MAX_AMBIENCE_LOOPS = 8, /* of a soundscape */
    MAX_AMBIENCE_RANDOM_SETS = 8,
    MAX_SOURCES = 48,
    FADE_MS = 150, /* of what hums: cut off at once it would click */
    /* A voice ends a block of the mixer (46 ms) later than was counted. */
    MIXER_BLOCK_CYCLES = 3
};

struct SoundEffect
{
    int id;
    int loops;
    int delay;       /* cycles left; it plays below 0 */
    bool lead_added; /* the clip's lead is in `delay` */
    bool has_position;
    struct SoundPosition position;
};

/* One of several sounds, now and then. */
struct RandomSounds
{
    int const* ids;
    int count;
    int wait_min;
    int wait_max;
    int wait;       /* cycles to the next */
    int next_sound; /* the next one, when it is due; -1: not drawn */
    int cycles_late;
    uint32_t random_state;
};

/* A SoundSource that was near once. It is remembered out of hearing too, as long as World has it:
 * so its shots go on where they were. */
struct SoundSourceState
{
    struct SoundSource source; /* loc -1: a free row */
    bool in_world_list;        /* in World's new list */
    bool is_heard;             /* in this cycle */
    bool has_changed;          /* its volume or side is another one than before */
    int64_t last_heard_cycle;
    int volume;
    int pan;
    int voice; /* that hums; 0: none */
    struct RandomSounds random_sounds;
};

struct SoundAmbience
{
    int id; /* -1: none */
    int fade_ms;
    struct
    {
        int id;
        int voice;
    } loops[MAX_AMBIENCE_LOOPS];
    int loop_count;
    struct RandomSounds sets[MAX_AMBIENCE_RANDOM_SETS];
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
    int64_t end_cycle; /* a jingle's end */
    bool has_next;
    int fade_cycles_left;   /* cycles until `next` may begin */
    struct SoundTrack next; /* id -1: silence */
    int next_fade_in_ms;
    int resume_song; /* the song that a jingle broke off; -1: none */
    int swap_song;
};

/* Of 2004: song_2004.c. It shares SoundMusic, but for `fade`, `resume` and `second`. */
struct SoundSongs2004
{
    bool is_active;
    struct OldMusic rules;
    bool repeats; /* what plays now */
    bool next_repeats;
    bool plays_again; /* when it is over, once more */
    int fade_db;
    int fade_cycles;
    int fade_left; /* before the next one begins */
};

struct Sound
{
    struct RS_Soundscapes const* soundscapes;
    int64_t cycle;
    int volume[TORIRS_AUDIO_BUS_COUNT];
    int last_voice; /* handed out: a number is never used again */
    int x;
    int z;
    int level;
    bool sources_listed;

    bool single_effect_rule;
    int64_t effect_end_cycle; /* the end of the last one that was not the same again */
    int last_effect;          /* -1: none */
    int last_loops;
    uint32_t frame_sound_random_state; /* Sound_ChooseFrameSound's */
    struct SoundEffect effects[MAX_EFFECTS];
    int effect_count;
    struct SoundSourceState sources[MAX_SOURCES];
    struct SoundAmbience ambience;
    struct SoundMusic music;
    struct SoundSongs2004 songs_2004;

    struct SoundClip* clips;
    int clip_count;
    int clip_cap;
    struct SoundCommand* commands;
    int command_count;
    int command_capacity;
    bool commands_taken; /* by the caller of the last Sound_EndStep */
};

/* ---- sound.c ---- */

/* 0 up to `below`, without it. v3's row of numbers, so that a recording sounds the same each
 * time. */
int
Sound_DrawRandom(
    uint32_t* state,
    int below);

void
SoundClip_RequestAsset(
    struct Sound* s,
    enum SoundKind kind,
    int id);
/* The clip if it is loaded, else NULL. */
struct SoundClip*
SoundClip_FindLoaded(
    struct Sound* s,
    enum SoundKind kind,
    int id);

/* One more command for the mixer; the caller fills it in. */
struct SoundCommand*
Sound_AddCommand(struct Sound* s);
/* The clip stays locked for so many cycles from now, because something plays it: Scene stops
 * what it unloads. */
void
Sound_KeepClipLocked(
    struct Sound const* s,
    struct SoundClip* clip,
    int cycles);
/* Plays a clip and returns its voice. `loops` -1: forever. */
int
Sound_StartVoice(
    struct Sound* s,
    struct SoundClip* clip,
    enum ToriRS_AudioBus bus,
    int volume,
    int pan,
    int loops,
    int fade_ms);
/* Fades a looping voice out and ends it. Does nothing if `*voice` is 0. */
void
Sound_FadeOutVoice(
    struct Sound* s,
    enum SoundKind kind,
    int id,
    int* voice,
    int fade_ms);
/* How a sound at this place is heard by the player. False: too far away. As in the real client:
 * the distance from the nearest edge, along x plus along z, less half a tile; left and right
 * follow the map, not the camera. */
bool
Sound_CalculateVolumeAndPan(
    struct Sound const* s,
    struct SoundPosition const* at,
    int size_x,
    int size_z,
    int* volume,
    int* pan);

/* ---- area_sounds.c ---- */

/* Asks for the sound that is played next, once it is due. */
void
RandomSounds_RequestClip(
    struct Sound* s,
    struct RandomSounds* shots);

/* Asks for the clips of the sources and the ambience. */
void
Sound_RequestAreaClips(struct Sound* s);
void
Sound_StepAmbience(struct Sound* s);

/* Starts, changes and fades the sounds of all sources. */
void
Sound_StepSources(struct Sound* s);

/* ---- song.c ---- */

/* Asks for the current song and the next one, which can load while the old one fades out. */
void
Sound_RequestSongClips(struct Sound* s);
void
Sound_StepSong(struct Sound* s);

/* ---- song_2004.c ---- */

void
Sound_StepSongs2004(struct Sound* s);
/* The session has ended. */
void
Sound_ResetSongs2004(struct Sound* s);

#endif
