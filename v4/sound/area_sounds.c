/* What sounds by itself: locs that hum, and the ambience of a place. */
#include "game/rs_soundscape.h"
#include "sound/sound_internal.h"

#include <assert.h>
#include <stddef.h>

/* Cycles between two shots when the cache says none. */
#define WAIT 500

/* The next one, now and then. v3's row of numbers, so that a recording sounds the same each
 * time. */
static int
next_random(
    struct RandomSounds* shots,
    int below)
{
    shots->random_state = shots->random_state * 1664525u + 1013904223u;
    return (int)((shots->random_state >> 16) % (uint32_t)below);
}

static int
random_wait(struct RandomSounds* shots)
{
    int const more = shots->wait_max - shots->wait_min;

    return shots->wait_min + (more > 0 ? next_random(shots, more) : 0);
}

/* Only the one that is due is asked for, not all that it could be. */
void
RandomSounds_RequestClip(
    struct Sound* s,
    struct RandomSounds* shots)
{
    if( shots->count <= 0 || shots->wait > 0 )
        return;
    if( shots->next_sound < 0 )
        shots->next_sound = shots->ids[next_random(shots, shots->count)];
    if( shots->next_sound >= 0 )
        SoundClip_RequestAsset(s, SOUND_EFFECT, shots->next_sound);
}

static void
step_random_sounds(
    struct Sound* s,
    struct RandomSounds* shots,
    int volume,
    int pan)
{
    struct SoundClip* clip;

    if( shots->count <= 0 )
        return;
    if( shots->wait > 0 )
    {
        shots->wait--;
        return;
    }
    clip = shots->next_sound >= 0 ? SoundClip_FindLoaded(s, SOUND_EFFECT, shots->next_sound) : NULL;
    /* The cache may not have it: then another. */
    if( !clip && shots->cycles_late++ < MAX_CYCLES_LATE )
        return;
    shots->cycles_late = 0;
    shots->next_sound = -1;
    if( !clip )
        return;
    shots->wait = random_wait(shots);
    if( shots->wait <= 0 )
        shots->wait = WAIT;
    (void)Sound_StartVoice(s, clip, TORIRS_AUDIO_BUS_AREA, volume, pan, 0, 0);
}

/* ---- locs ---- */

static bool
is_same_source(
    struct SoundSource const* a,
    struct SoundSource const* b)
{
    return a->loc == b->loc && a->x == b->x && a->z == b->z && a->level == b->level;
}

static struct SoundSourceState*
find_site(
    struct Sound* s,
    struct SoundSource const* source)
{
    for( int i = 0; i < MAX_SOURCES; i++ )
        if( is_same_source(&s->sources[i].source, source) )
            return &s->sources[i];
    return NULL;
}

/* A free row, else that which was not heard for the longest time. NULL: all are heard. */
static struct SoundSourceState*
allocate_site(
    struct Sound* s,
    struct SoundSource const* source)
{
    struct SoundSourceState* oldest = NULL;

    for( int i = 0; i < MAX_SOURCES; i++ )
    {
        struct SoundSourceState* const site = &s->sources[i];

        if( site->source.loc < 0
                ? !oldest || oldest->source.loc >= 0
                : !site->is_heard && site->voice == 0 &&
                      (!oldest || site->last_heard_cycle < oldest->last_heard_cycle) )
            oldest = site;
    }
    if( oldest )
        *oldest = (struct SoundSourceState){
            .random_sounds.next_sound = -1,
            .random_sounds.random_state = (uint32_t)source->x * 73856093u ^
                                          (uint32_t)source->z * 19349663u ^
                                          (uint32_t)source->loc * 83492791u,
        };
    return oldest;
}

void
Sound_AddSource(
    struct Sound* s,
    struct SoundSource const* source)
{
    struct SoundPosition const at = { .x = source->x,
                                      .z = source->z,
                                      .radius = source->radius,
                                      .full_volume_radius = source->full_volume_radius };
    struct SoundSourceState* site = NULL;
    int volume;
    int pan;

    assert(s);
    assert(source);
    assert(source->loc >= 0);
    if( s->sources_listed && (site = find_site(s, source)) )
        site->in_world_list = true;
    if( source->level != s->level || s->volume[TORIRS_AUDIO_BUS_AREA] == 0 ||
        !Sound_CalculateVolumeAndPan(s, &at, source->size_x, source->size_z, &volume, &pan) )
        return;
    if( !site && !(site = find_site(s, source)) && !(site = allocate_site(s, source)) )
        return;
    site->in_world_list = true;
    site->source = *source;
    site->random_sounds.ids = source->random_sounds;
    site->random_sounds.count = source->random_sound_count;
    site->random_sounds.wait_min = source->wait_min;
    site->random_sounds.wait_max = source->wait_max;
    site->is_heard = true;
    site->last_heard_cycle = s->cycle;
    site->has_changed = site->volume != volume || site->pan != pan;
    site->volume = volume;
    site->pan = pan;
}

static void
step_source(
    struct Sound* s,
    struct SoundSourceState* site)
{
    struct SoundClip* const hum =
        site->source.loop_sound >= 0
            ? SoundClip_FindLoaded(s, SOUND_EFFECT, site->source.loop_sound)
            : NULL;

    if( !site->is_heard )
    {
        Sound_FadeOutVoice(s, SOUND_EFFECT, site->source.loop_sound, &site->voice, FADE_MS);
        if( !site->in_world_list )
            site->source.loc = -1;
        return;
    }
    if( hum && site->voice == 0 )
        site->voice =
            Sound_StartVoice(s, hum, TORIRS_AUDIO_BUS_AREA, site->volume, site->pan, -1, 0);
    else if( hum && site->has_changed )
        *Sound_AddCommand(s) = (struct SoundCommand){ .kind = SOUND_CHANGE,
                                                      .voice = site->voice,
                                                      .volume = site->volume,
                                                      .pan = site->pan,
                                                      .fade_ms = 20 };
    step_random_sounds(s, &site->random_sounds, site->volume, site->pan);
}

void
Sound_StepSources(struct Sound* s)
{
    for( int i = 0; i < MAX_SOURCES; i++ )
        if( s->sources[i].source.loc >= 0 )
            step_source(s, &s->sources[i]);
}

/* ---- the ambience ---- */

void
Sound_SetAmbience(
    struct Sound* s,
    int id,
    int fade_ms)
{
    struct SoundAmbience* const a = &s->ambience;
    struct RS_Soundscape const* scape;

    assert(s);
    if( a->id == id )
        return;
    for( int i = 0; i < a->loop_count; i++ )
        Sound_FadeOutVoice(s, SOUND_EFFECT, a->loops[i].id, &a->loops[i].voice, fade_ms);
    *a = (struct SoundAmbience){ .id = id };
    if( id < 0 )
        return;
    scape = RS_Soundscapes_Get(s->soundscapes, id);
    if( !scape )
    {
        /* A cache older than revision 231: the id is an effect's. */
        a->loops[a->loop_count++].id = id;
        return;
    }
    for( ; a->loop_count < scape->loop_count && a->loop_count < MAX_AMBIENCE_LOOPS;
         a->loop_count++ )
        a->loops[a->loop_count].id = scape->loop_ids[a->loop_count];
    for( ; a->set_count < scape->set_count && a->set_count < MAX_AMBIENCE_RANDOM_SETS;
         a->set_count++ )
    {
        struct RS_SoundscapeSet const* const from = &scape->sets[a->set_count];
        struct RandomSounds* const set = &a->sets[a->set_count];

        *set = (struct RandomSounds){
            .ids = from->ids,
            .count = from->id_count,
            .wait_min = from->min_ms / 20,
            .wait_max = from->max_ms / 20,
            .next_sound = -1,
            .random_state = (uint32_t)id * 2654435761u ^ (uint32_t)(a->set_count + 1) * 40503u,
        };
        set->wait = random_wait(set); /* not all at once */
    }
}

void
Sound_RequestAreaClips(struct Sound* s)
{
    struct SoundAmbience* const a = &s->ambience;

    for( int i = 0; i < MAX_SOURCES; i++ )
    {
        struct SoundSourceState* const site = &s->sources[i];

        if( site->source.loc < 0 || (!site->is_heard && site->voice == 0) )
            continue;
        if( site->source.loop_sound >= 0 )
            SoundClip_RequestAsset(s, SOUND_EFFECT, site->source.loop_sound);
        if( site->is_heard )
            RandomSounds_RequestClip(s, &site->random_sounds);
    }
    for( int i = 0; i < a->loop_count; i++ )
        if( a->loops[i].voice || s->volume[TORIRS_AUDIO_BUS_AREA] > 0 )
            SoundClip_RequestAsset(s, SOUND_EFFECT, a->loops[i].id);
    for( int i = 0; s->volume[TORIRS_AUDIO_BUS_AREA] > 0 && i < a->set_count; i++ )
        RandomSounds_RequestClip(s, &a->sets[i]);
}

void
Sound_StepAmbience(struct Sound* s)
{
    struct SoundAmbience* const a = &s->ambience;

    if( s->volume[TORIRS_AUDIO_BUS_AREA] == 0 )
        return;
    for( int i = 0; i < a->loop_count; i++ )
    {
        struct SoundClip* const clip = SoundClip_FindLoaded(s, SOUND_EFFECT, a->loops[i].id);

        if( clip && a->loops[i].voice == 0 )
            a->loops[i].voice = Sound_StartVoice(
                s,
                clip,
                TORIRS_AUDIO_BUS_AREA,
                TORIRS_AUDIO_VOLUME_MAX,
                TORIRS_AUDIO_PAN_CENTRE,
                -1,
                0);
    }
    for( int i = 0; i < a->set_count; i++ )
        step_random_sounds(s, &a->sets[i], TORIRS_AUDIO_VOLUME_MAX, TORIRS_AUDIO_PAN_CENTRE);
}
