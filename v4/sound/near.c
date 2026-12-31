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
draw(
    struct SoundShots* shots,
    int below)
{
    shots->dice = shots->dice * 1664525u + 1013904223u;
    return (int)((shots->dice >> 16) % (uint32_t)below);
}

static int
draw_wait(struct SoundShots* shots)
{
    int const more = shots->wait_max - shots->wait_min;

    return shots->wait_min + (more > 0 ? draw(shots, more) : 0);
}

/* Only the one that is due is asked for, not all that it could be. */
void
SoundShots_RequestClips(
    struct Sound* s,
    struct SoundShots* shots)
{
    if( shots->count <= 0 || shots->wait > 0 )
        return;
    if( shots->pick < 0 )
        shots->pick = shots->ids[draw(shots, shots->count)];
    if( shots->pick >= 0 )
        SoundClip_Request(s, SOUND_EFFECT, shots->pick);
}

static void
step_shots(
    struct Sound* s,
    struct SoundShots* shots,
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
    clip = shots->pick >= 0 ? SoundClip_Find(s, SOUND_EFFECT, shots->pick) : NULL;
    /* The cache may not have it: then another. */
    if( !clip && shots->late++ < LATE_MOST )
        return;
    shots->late = 0;
    shots->pick = -1;
    if( !clip )
        return;
    shots->wait = draw_wait(shots);
    if( shots->wait <= 0 )
        shots->wait = WAIT;
    (void)Sound_Start(s, clip, TORIRS_AUDIO_BUS_AREA, volume, pan, 0, 0);
}

/* ---- locs ---- */

static bool
same(
    struct SoundSource const* a,
    struct SoundSource const* b)
{
    return a->loc == b->loc && a->x == b->x && a->z == b->z && a->level == b->level;
}

static struct SoundSite*
find(
    struct Sound* s,
    struct SoundSource const* source)
{
    for( int i = 0; i < PLACES_MOST; i++ )
        if( same(&s->sites[i].of, source) )
            return &s->sites[i];
    return NULL;
}

/* A free row, else that which was not heard for the longest time. NULL: all are heard. */
static struct SoundSite*
new_site(
    struct Sound* s,
    struct SoundSource const* source)
{
    struct SoundSite* oldest = NULL;

    for( int i = 0; i < PLACES_MOST; i++ )
    {
        struct SoundSite* const site = &s->sites[i];

        if( site->of.loc < 0 ? !oldest || oldest->of.loc >= 0
                             : !site->heard && site->voice == 0 &&
                                   (!oldest || site->heard_at < oldest->heard_at) )
            oldest = site;
    }
    if( oldest )
        *oldest = (struct SoundSite){
            .shots.pick = -1,
            .shots.dice = (uint32_t)source->x * 73856093u ^ (uint32_t)source->z * 19349663u ^
                          (uint32_t)source->loc * 83492791u,
        };
    return oldest;
}

void
Sound_FindNearby(
    struct Sound* s,
    struct SoundSource const* source)
{
    struct SoundPlace const at = {
        .x = source->x, .z = source->z, .radius = source->radius, .inner = source->inner
    };
    struct SoundSite* site = NULL;
    int volume;
    int pan;

    assert(s);
    assert(source);
    assert(source->loc >= 0);
    if( s->anew && (site = find(s, source)) )
        site->there = true;
    if( source->level != s->level || s->volume[TORIRS_AUDIO_BUS_AREA] == 0 ||
        !Sound_HeardAt(s, &at, source->size_x, source->size_z, &volume, &pan) )
        return;
    if( !site && !(site = find(s, source)) && !(site = new_site(s, source)) )
        return;
    site->there = true;
    site->of = *source;
    site->shots.ids = source->others;
    site->shots.count = source->other_count;
    site->shots.wait_min = source->wait_min;
    site->shots.wait_max = source->wait_max;
    site->heard = true;
    site->heard_at = s->cycle;
    site->moved = site->volume != volume || site->pan != pan;
    site->volume = volume;
    site->pan = pan;
}

static void
step_site(
    struct Sound* s,
    struct SoundSite* site)
{
    struct SoundClip* const hum =
        site->of.hum >= 0 ? SoundClip_Find(s, SOUND_EFFECT, site->of.hum) : NULL;

    if( !site->heard )
    {
        Sound_FadeOut(s, SOUND_EFFECT, site->of.hum, &site->voice, FADE_MS);
        if( !site->there )
            site->of.loc = -1;
        return;
    }
    if( hum && site->voice == 0 )
        site->voice = Sound_Start(s, hum, TORIRS_AUDIO_BUS_AREA, site->volume, site->pan, -1, 0);
    else if( hum && site->moved )
        *Sound_QueueCommand(s) = (struct SoundOrder){ .what = SOUND_CHANGE,
                                                      .voice = site->voice,
                                                      .volume = site->volume,
                                                      .pan = site->pan,
                                                      .fade_ms = 20 };
    step_shots(s, &site->shots, site->volume, site->pan);
}

void
Sound_StepSites(struct Sound* s)
{
    for( int i = 0; i < PLACES_MOST; i++ )
        if( s->sites[i].of.loc >= 0 )
            step_site(s, &s->sites[i]);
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
        Sound_FadeOut(s, SOUND_EFFECT, a->loops[i].id, &a->loops[i].voice, fade_ms);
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
    for( ; a->loop_count < scape->loop_count && a->loop_count < LOOPS_MOST; a->loop_count++ )
        a->loops[a->loop_count].id = scape->loop_ids[a->loop_count];
    for( ; a->set_count < scape->set_count && a->set_count < SETS_MOST; a->set_count++ )
    {
        struct RS_SoundscapeSet const* const from = &scape->sets[a->set_count];
        struct SoundShots* const set = &a->sets[a->set_count];

        *set = (struct SoundShots){
            .ids = from->ids,
            .count = from->id_count,
            .wait_min = from->min_ms / 20,
            .wait_max = from->max_ms / 20,
            .pick = -1,
            .dice = (uint32_t)id * 2654435761u ^ (uint32_t)(a->set_count + 1) * 40503u,
        };
        set->wait = draw_wait(set); /* not all at once */
    }
}

void
Sound_RequestNearby(struct Sound* s)
{
    struct SoundAmbience* const a = &s->ambience;

    for( int i = 0; i < PLACES_MOST; i++ )
    {
        struct SoundSite* const site = &s->sites[i];

        if( site->of.loc < 0 || (!site->heard && site->voice == 0) )
            continue;
        if( site->of.hum >= 0 )
            SoundClip_Request(s, SOUND_EFFECT, site->of.hum);
        if( site->heard )
            SoundShots_RequestClips(s, &site->shots);
    }
    for( int i = 0; i < a->loop_count; i++ )
        if( a->loops[i].voice || s->volume[TORIRS_AUDIO_BUS_AREA] > 0 )
            SoundClip_Request(s, SOUND_EFFECT, a->loops[i].id);
    for( int i = 0; s->volume[TORIRS_AUDIO_BUS_AREA] > 0 && i < a->set_count; i++ )
        SoundShots_RequestClips(s, &a->sets[i]);
}

void
Sound_StepAmbience(struct Sound* s)
{
    struct SoundAmbience* const a = &s->ambience;

    if( s->volume[TORIRS_AUDIO_BUS_AREA] == 0 )
        return;
    for( int i = 0; i < a->loop_count; i++ )
    {
        struct SoundClip* const clip = SoundClip_Find(s, SOUND_EFFECT, a->loops[i].id);

        if( clip && a->loops[i].voice == 0 )
            a->loops[i].voice = Sound_Start(
                s,
                clip,
                TORIRS_AUDIO_BUS_AREA,
                TORIRS_AUDIO_VOLUME_MAX,
                TORIRS_AUDIO_PAN_CENTRE,
                -1,
                0);
    }
    for( int i = 0; i < a->set_count; i++ )
        step_shots(s, &a->sets[i], TORIRS_AUDIO_VOLUME_MAX, TORIRS_AUDIO_PAN_CENTRE);
}
