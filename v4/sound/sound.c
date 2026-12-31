/* Effects, and what all parts of Sound use: the clips that are needed, the orders, how far away it
 * is. */
#include "datatypes/dat2_config_sequence.h"
#include "mem/torirs_mem.h"
#include "sound/sound_internal.h"

#include <assert.h>
#include <string.h>

/* Fine units a tile. */
#define TILE 128
/* The real client's, for a sound that does not say how far it carries. */
#define RADIUS 12

struct Sound*
Sound_New(struct RS_Soundscapes const* soundscapes)
{
    struct Sound* const s = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*s));

    assert(s);
    assert(soundscapes);
    s->soundscapes = soundscapes;
    s->last_effect = -1;
    s->frame_sound_random_state = FIRST_RANDOM_STATE;
    Sound_Reset(s);
    return s;
}

void
Sound_Free(struct Sound* s)
{
    if( !s )
        return;
    ToriMem_Free(ToriMem_Audio(), s->clips);
    ToriMem_Free(ToriMem_Audio(), s->commands);
    ToriMem_Free(ToriMem_Audio(), s);
}

/* ---- orders ---- */

/* One more command for the mixer; the caller fills it in. */
struct SoundCommand*
Sound_AddCommand(struct Sound* s)
{
    struct SoundCommand* order;

    if( s->commands_taken )
        s->command_count = 0;
    s->commands_taken = false;
    if( s->command_count == s->command_capacity )
    {
        s->command_capacity = s->command_capacity ? s->command_capacity * 2 : 64;
        s->commands = ToriMem_Realloc(
            ToriMem_Audio(), s->commands, (size_t)s->command_capacity * sizeof(*s->commands));
        assert(s->commands);
    }
    order = &s->commands[s->command_count++];
    memset(order, 0, sizeof(*order));
    return order;
}

static void
stop_voice(
    struct Sound* s,
    int voice)
{
    *Sound_AddCommand(s) = (struct SoundCommand){ .kind = SOUND_STOP, .voice = voice };
}

/* It is locked until its last play is over: what Scene lets go of falls silent. */
void
Sound_KeepClipLocked(
    struct Sound const* s,
    struct SoundClip* clip,
    int cycles)
{
    int64_t const until = s->cycle + cycles + MIXER_BLOCK_CYCLES;

    if( clip->plays_until < until )
        clip->plays_until = until;
}

int
Sound_StartVoice(
    struct Sound* s,
    struct SoundClip* clip,
    enum ToriRS_AudioBus bus,
    int volume,
    int pan,
    int loops,
    int fade_ms)
{
    *Sound_AddCommand(s) = (struct SoundCommand){
        .kind = SOUND_PLAY,
        .voice = ++s->last_voice,
        .asset = clip->asset,
        .bus = bus,
        .volume = volume,
        .pan = pan,
        .loops = loops,
        .fade_ms = fade_ms,
    };
    clip->last_voice = s->last_voice;
    if( loops >= 0 )
        Sound_KeepClipLocked(s, clip, clip->length_cycles * (loops + 1));
    return s->last_voice;
}

void
Sound_FadeOutVoice(
    struct Sound* s,
    enum SoundKind kind,
    int id,
    int* voice,
    int fade_ms)
{
    struct SoundClip* clip;

    if( *voice == 0 )
        return;
    clip = SoundClip_FindLoaded(s, kind, id);
    assert(clip); /* needed as long as it plays */
    if( fade_ms > 0 )
        *Sound_AddCommand(s) = (struct SoundCommand){ .kind = SOUND_CHANGE,
                                                      .voice = *voice,
                                                      .pan = TORIRS_AUDIO_PAN_CENTRE,
                                                      .fade_ms = fade_ms };
    else
        stop_voice(s, *voice);
    Sound_KeepClipLocked(s, clip, (fade_ms + 19) / 20);
    *voice = 0;
}

void
Sound_SetVolume(
    struct Sound* s,
    enum ToriRS_AudioBus bus,
    int volume)
{
    assert(s);
    assert(volume >= 0);
    assert(volume <= TORIRS_AUDIO_VOLUME_MAX);
    s->volume[bus] = volume;
    *Sound_AddCommand(s) =
        (struct SoundCommand){ .kind = SOUND_BUS_VOLUME, .bus = bus, .volume = volume };
}

void
Sound_Reset(struct Sound* s)
{
    assert(s);
    for( int i = 0; i < s->clip_count; i++ )
    {
        if( s->clips[i].last_voice )
            stop_voice(s, s->clips[i].last_voice);
        s->clips[i].last_voice = 0;
        s->clips[i].plays_until = 0;
    }
    /* Two that hum may have one clip. */
    for( int i = 0; i < MAX_SOURCES; i++ )
    {
        if( s->sources[i].voice )
            stop_voice(s, s->sources[i].voice);
        s->sources[i] = (struct SoundSourceState){ .source.loc = -1 };
    }
    s->effect_count = 0;
    s->ambience = (struct SoundAmbience){ .id = -1 };
    Sound_ResetSongs2004(s);
    s->music =
        (struct SoundMusic){ .now.id = -1, .next.id = -1, .resume_song = -1, .swap_song = -1 };
}

/* ---- clips ---- */

static struct SoundClip*
find_clip(
    struct Sound* s,
    enum SoundKind kind,
    int id)
{
    for( int i = 0; i < s->clip_count; i++ )
        if( s->clips[i].id == id && s->clips[i].kind == kind )
            return &s->clips[i];
    return NULL;
}

void
SoundClip_RequestAsset(
    struct Sound* s,
    enum SoundKind kind,
    int id)
{
    struct SoundClip* clip = find_clip(s, kind, id);

    if( !clip )
    {
        if( s->clip_count == s->clip_cap )
        {
            s->clip_cap = s->clip_cap ? s->clip_cap * 2 : 32;
            s->clips =
                ToriMem_Realloc(ToriMem_Audio(), s->clips, (size_t)s->clip_cap * sizeof(*s->clips));
            assert(s->clips);
        }
        clip = &s->clips[s->clip_count++];
        *clip = (struct SoundClip){ .kind = kind, .id = id };
    }
    clip->needed = true;
}

struct SoundClip*
SoundClip_FindLoaded(
    struct Sound* s,
    enum SoundKind kind,
    int id)
{
    struct SoundClip* const clip = find_clip(s, kind, id);

    return clip && clip->is_loaded ? clip : NULL;
}

/* Every clip that Sound uses, for GameCore to load or unlock (SoundClip::needed). */
struct SoundClip*
Sound_ListClips(
    struct Sound* s,
    int* out_count)
{
    assert(s);
    assert(out_count);
    for( int i = 0; i < s->clip_count; i++ )
        s->clips[i].needed = s->clips[i].plays_until > s->cycle;
    for( int i = 0; i < s->effect_count; i++ )
        SoundClip_RequestAsset(s, SOUND_EFFECT, s->effects[i].id);
    Sound_RequestAreaClips(s);
    Sound_RequestSongClips(s);
    *out_count = s->clip_count;
    return s->clips;
}

/* GameCore has unlocked them. */
static void
remove_unused_clips(struct Sound* s)
{
    int count = 0;

    for( int i = 0; i < s->clip_count; i++ )
        if( s->clips[i].needed )
            s->clips[count++] = s->clips[i];
    s->clip_count = count;
}

/* ---- how it is heard from here ---- */

/* The real client's: past the nearest edge of its tiles, along x and along z together, less half a
 * tile. And it sounds from the side where it stands on the map, however the camera is turned. */
bool
Sound_CalculateVolumeAndPan(
    struct Sound const* s,
    struct SoundPosition const* at,
    int size_x,
    int size_z,
    int* volume,
    int* pan)
{
    int const radius = (at->radius > 0 ? at->radius : RADIUS) * TILE;
    int const inner = at->full_volume_radius * TILE;
    int const west = (at->x - s->x) * TILE - TILE / 2;
    int const south = (at->z - s->z) * TILE - TILE / 2;
    int const east = west + size_x * TILE;
    int const north = south + size_z * TILE;
    int const middle = (west + east) / 2;
    int far = (west > 0   ? west
               : east < 0 ? -east
                          : 0) +
              (south > 0   ? south
               : north < 0 ? -north
                           : 0) -
              TILE / 2;

    if( far < 0 )
        far = 0;
    if( far > radius )
        return false;
    *volume = inner >= radius || far <= inner
                  ? TORIRS_AUDIO_VOLUME_MAX
                  : TORIRS_AUDIO_VOLUME_MAX * (radius - far) / (radius - inner);
    *pan = middle <= -radius  ? 0
           : middle >= radius ? TORIRS_AUDIO_PAN_MAX
                              : TORIRS_AUDIO_PAN_CENTRE + middle * TORIRS_AUDIO_PAN_CENTRE / radius;
    return *volume > 0;
}

/* ---- effects ---- */

int
Sound_DrawRandom(
    uint32_t* state,
    int below)
{
    assert(state);
    assert(below > 0);
    *state = *state * 1664525u + 1013904223u;
    return (int)((*state >> 16) % (uint32_t)below);
}

static int
get_weight(struct RSCache_Dat2ConfigFrameSound const* sound)
{
    return sound->weight > 0 ? sound->weight : 1;
}

struct RSCache_Dat2ConfigFrameSound const*
Sound_ChooseFrameSound(
    struct Sound* s,
    struct RSCache_Dat2ConfigFrameSound const* sounds,
    int count)
{
    int weights = 0;
    int roll;

    assert(s);
    assert(sounds);
    assert(count > 0);
    if( count == 1 )
        return sounds; /* and no number is drawn */
    for( int i = 0; i < count; i++ )
        weights += get_weight(&sounds[i]);
    for( roll = Sound_DrawRandom(&s->frame_sound_random_state, weights); roll >= get_weight(sounds);
         sounds++ )
        roll -= get_weight(sounds);
    return sounds;
}

void
Sound_PlayEffect(
    struct Sound* s,
    int effect,
    int loops,
    int delay,
    struct SoundPosition const* at)
{
    assert(s);
    /* A script and a sequence say -1 for none; no loops is nothing, not once (the real client's
     * rule). */
    if( effect < 0 || loops == 0 || s->volume[TORIRS_AUDIO_BUS_EFFECTS] == 0 ||
        s->effect_count == MAX_EFFECTS )
        return;
    s->effects[s->effect_count++] = (struct SoundEffect){
        .id = effect,
        .loops = loops > 0 ? loops - 1 : 0,
        .delay = delay,
        .has_position = at != NULL,
        .position = at ? *at : (struct SoundPosition){ 0 },
    };
}

void
Sound_SetSingleEffectRule(
    struct Sound* s,
    bool one)
{
    assert(s);
    s->single_effect_rule = one;
}

/* False: it waits. */
static bool
try_start_effect(
    struct Sound* s,
    struct SoundEffect* e)
{
    struct SoundClip* clip;
    int volume = TORIRS_AUDIO_VOLUME_MAX;
    int pan = TORIRS_AUDIO_PAN_CENTRE;
    int64_t until;
    bool is_again;

    if( --e->delay < -MAX_CYCLES_LATE )
        return true;
    clip = SoundClip_FindLoaded(s, SOUND_EFFECT, e->id);
    if( !clip )
        return false;
    if( !e->lead_added )
        e->delay += clip->lead_cycles;
    e->lead_added = true;
    if( e->delay >= 0 )
        return false;
    until = s->cycle + (int64_t)clip->length_cycles * (e->loops + 1);
    is_again = e->id == s->last_effect && e->loops == s->last_loops;
    if( s->single_effect_rule && !is_again && until <= s->effect_end_cycle )
        return true;
    if( e->has_position && !Sound_CalculateVolumeAndPan(s, &e->position, 1, 1, &volume, &pan) )
        return true;
    (void)Sound_StartVoice(s, clip, TORIRS_AUDIO_BUS_EFFECTS, volume, pan, e->loops, 0);
    if( !is_again )
        s->effect_end_cycle = until;
    s->last_effect = e->id;
    s->last_loops = e->loops;
    return true;
}

static void
step_effects(struct Sound* s)
{
    int count = 0;

    for( int i = 0; i < s->effect_count; i++ )
        if( !try_start_effect(s, &s->effects[i]) )
            s->effects[count++] = s->effects[i];
    s->effect_count = count;
}

/* ---- every 20 ms ---- */

void
Sound_BeginStep(
    struct Sound* s,
    int x,
    int z,
    int level,
    bool anew)
{
    assert(s);
    s->cycle++;
    s->x = x;
    s->z = z;
    s->level = level;
    s->sources_listed = anew;
    for( int i = 0; i < MAX_SOURCES; i++ )
    {
        s->sources[i].is_heard = false;
        s->sources[i].in_world_list = !anew;
    }
}

struct SoundCommand const*
Sound_EndStep(
    struct Sound* s,
    int* out_count)
{
    assert(s);
    assert(out_count);
    if( s->commands_taken )
        s->command_count = 0;
    remove_unused_clips(s);
    step_effects(s);
    Sound_StepAmbience(s);
    Sound_StepSources(s);
    if( s->songs_2004.is_active )
        Sound_StepSongs2004(s);
    else
        Sound_StepSong(s);
    s->commands_taken = true;
    *out_count = s->command_count;
    return s->commands;
}
