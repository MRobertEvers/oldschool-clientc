/* Effects, and what all parts of Sound use: the clips that are needed, the orders, how far away it
 * is. */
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
    Sound_Clear(s);
    return s;
}

void
Sound_Free(struct Sound* s)
{
    if( !s )
        return;
    ToriMem_Free(ToriMem_Audio(), s->clips);
    ToriMem_Free(ToriMem_Audio(), s->orders);
    ToriMem_Free(ToriMem_Audio(), s);
}

/* ---- orders ---- */

struct SoundOrder*
Sound_QueueCommand(struct Sound* s)
{
    struct SoundOrder* order;

    if( s->orders_taken )
        s->order_count = 0;
    s->orders_taken = false;
    if( s->order_count == s->order_cap )
    {
        s->order_cap = s->order_cap ? s->order_cap * 2 : 64;
        s->orders =
            ToriMem_Realloc(ToriMem_Audio(), s->orders, (size_t)s->order_cap * sizeof(*s->orders));
        assert(s->orders);
    }
    order = &s->orders[s->order_count++];
    memset(order, 0, sizeof(*order));
    return order;
}

static void
stop(
    struct Sound* s,
    int voice)
{
    *Sound_QueueCommand(s) = (struct SoundOrder){ .what = SOUND_STOP, .voice = voice };
}

/* It is locked until its last play is over: what Scene lets go of falls silent. */
void
Sound_KeepClip(
    struct Sound const* s,
    struct SoundClip* clip,
    int cycles)
{
    int64_t const until = s->cycle + cycles + BLOCK_CYCLES;

    if( clip->plays_until < until )
        clip->plays_until = until;
}

int
Sound_Start(
    struct Sound* s,
    struct SoundClip* clip,
    enum ToriRS_AudioBus bus,
    int volume,
    int pan,
    int loops,
    int fade_ms)
{
    *Sound_QueueCommand(s) = (struct SoundOrder){
        .what = SOUND_PLAY,
        .voice = ++s->voices,
        .asset = clip->asset,
        .bus = bus,
        .volume = volume,
        .pan = pan,
        .loops = loops,
        .fade_ms = fade_ms,
    };
    clip->voice = s->voices;
    if( loops >= 0 )
        Sound_KeepClip(s, clip, clip->length * (loops + 1));
    return s->voices;
}

void
Sound_FadeOut(
    struct Sound* s,
    enum SoundKind kind,
    int id,
    int* voice,
    int fade_ms)
{
    struct SoundClip* clip;

    if( *voice == 0 )
        return;
    clip = SoundClip_Find(s, kind, id);
    assert(clip); /* needed as long as it plays */
    if( fade_ms > 0 )
        *Sound_QueueCommand(s) = (struct SoundOrder){ .what = SOUND_CHANGE,
                                                      .voice = *voice,
                                                      .pan = TORIRS_AUDIO_PAN_CENTRE,
                                                      .fade_ms = fade_ms };
    else
        stop(s, *voice);
    Sound_KeepClip(s, clip, (fade_ms + 19) / 20);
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
    *Sound_QueueCommand(s) =
        (struct SoundOrder){ .what = SOUND_VOLUME, .bus = bus, .volume = volume };
}

void
Sound_Clear(struct Sound* s)
{
    assert(s);
    for( int i = 0; i < s->clip_count; i++ )
    {
        if( s->clips[i].voice )
            stop(s, s->clips[i].voice);
        s->clips[i].voice = 0;
        s->clips[i].plays_until = 0;
    }
    /* Two that hum may have one clip. */
    for( int i = 0; i < PLACES_MOST; i++ )
    {
        if( s->sites[i].voice )
            stop(s, s->sites[i].voice);
        s->sites[i] = (struct SoundSite){ .of.loc = -1 };
    }
    s->effect_count = 0;
    s->ambience = (struct SoundAmbience){ .id = -1 };
    Sound_ForgetOldSongs(s);
    s->music = (struct SoundMusic){ .now.id = -1, .next.id = -1, .resume = -1, .second = -1 };
}

/* ---- clips ---- */

static struct SoundClip*
find(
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
SoundClip_Request(
    struct Sound* s,
    enum SoundKind kind,
    int id)
{
    struct SoundClip* clip = find(s, kind, id);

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
SoundClip_Find(
    struct Sound* s,
    enum SoundKind kind,
    int id)
{
    struct SoundClip* const clip = find(s, kind, id);

    return clip && clip->here ? clip : NULL;
}

struct SoundClip*
Sound_Clips(
    struct Sound* s,
    int* out_count)
{
    assert(s);
    assert(out_count);
    for( int i = 0; i < s->clip_count; i++ )
        s->clips[i].needed = s->clips[i].plays_until > s->cycle;
    for( int i = 0; i < s->effect_count; i++ )
        SoundClip_Request(s, SOUND_EFFECT, s->effects[i].id);
    Sound_RequestNearby(s);
    Sound_RequestSong(s);
    *out_count = s->clip_count;
    return s->clips;
}

/* GameCore has unlocked them. */
static void
forget_clips(struct Sound* s)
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
Sound_HeardAt(
    struct Sound const* s,
    struct SoundPlace const* at,
    int size_x,
    int size_z,
    int* volume,
    int* pan)
{
    int const radius = (at->radius > 0 ? at->radius : RADIUS) * TILE;
    int const inner = at->inner * TILE;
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

void
Sound_Play(
    struct Sound* s,
    int effect,
    int loops,
    int delay,
    struct SoundPlace const* at)
{
    assert(s);
    /* A script and a sequence say -1 for none; no loops is nothing, not once (the real client's
     * rule). */
    if( effect < 0 || loops == 0 || s->volume[TORIRS_AUDIO_BUS_EFFECTS] == 0 ||
        s->effect_count == EFFECTS_MOST )
        return;
    s->effects[s->effect_count++] = (struct SoundEffect){
        .id = effect,
        .loops = loops > 0 ? loops - 1 : 0,
        .delay = delay,
        .placed = at != NULL,
        .at = at ? *at : (struct SoundPlace){ 0 },
    };
}

void
Sound_SetOneEffect(
    struct Sound* s,
    bool one)
{
    assert(s);
    s->one_effect = one;
}

/* False: it waits. */
static bool
step_effect(
    struct Sound* s,
    struct SoundEffect* e)
{
    struct SoundClip* clip;
    int volume = TORIRS_AUDIO_VOLUME_MAX;
    int pan = TORIRS_AUDIO_PAN_CENTRE;
    int64_t until;
    bool is_again;

    if( --e->delay < -LATE_MOST )
        return true;
    clip = SoundClip_Find(s, SOUND_EFFECT, e->id);
    if( !clip )
        return false;
    if( !e->led )
        e->delay += clip->lead;
    e->led = true;
    if( e->delay >= 0 )
        return false;
    until = s->cycle + (int64_t)clip->length * (e->loops + 1);
    is_again = e->id == s->last_effect && e->loops == s->last_loops;
    if( s->one_effect && !is_again && until <= s->effect_until )
        return true;
    if( e->placed && !Sound_HeardAt(s, &e->at, 1, 1, &volume, &pan) )
        return true;
    (void)Sound_Start(s, clip, TORIRS_AUDIO_BUS_EFFECTS, volume, pan, e->loops, 0);
    if( !is_again )
        s->effect_until = until;
    s->last_effect = e->id;
    s->last_loops = e->loops;
    return true;
}

static void
step_effects(struct Sound* s)
{
    int count = 0;

    for( int i = 0; i < s->effect_count; i++ )
        if( !step_effect(s, &s->effects[i]) )
            s->effects[count++] = s->effects[i];
    s->effect_count = count;
}

/* ---- every 20 ms ---- */

void
Sound_Begin(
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
    s->anew = anew;
    for( int i = 0; i < PLACES_MOST; i++ )
    {
        s->sites[i].heard = false;
        s->sites[i].there = !anew;
    }
}

struct SoundOrder const*
Sound_Step(
    struct Sound* s,
    int* out_count)
{
    assert(s);
    assert(out_count);
    if( s->orders_taken )
        s->order_count = 0;
    forget_clips(s);
    step_effects(s);
    Sound_StepAmbience(s);
    Sound_StepSites(s);
    if( s->old.used )
        Sound_StepOldSongs(s);
    else
        Sound_StepSong(s);
    s->orders_taken = true;
    *out_count = s->order_count;
    return s->orders;
}
