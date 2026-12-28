#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "engine/torirs_sound_from_rscache.h"
#include "task/kinds/task_sample_decode.h"
#include "task/kinds/task_sound_render.h"
#include <assert.h>

#include <stdlib.h>
#include <string.h>

struct ToriRS_Sound*
ToriRS_SoundFromRSCache(
    const struct RSCache* profile,
    int sound_id,
    struct RSCache_SoundEffect* effect)
{
    struct RSCache_SoundPcm pcm;
    int queue_delay;

    assert(profile);
    assert(effect);

    /* Trim before rendering: it moves the tone starts, which is what sizes the
     * render. Doing it after would render the silent lead-in and then throw the
     * offset away. */
    queue_delay = RSCache_SoundEffectTrim(effect);

    if( !RSCache_SoundEffectRender(profile, effect, &pcm) )
        return NULL;
    return ToriRS_SoundFromRSCachePcm(sound_id, &pcm, queue_delay);
}

struct ToriRS_Sound*
ToriRS_SoundFromRSCachePcm(
    int sound_id,
    struct RSCache_SoundPcm* pcm,
    int queue_delay)
{
    struct ToriRS_Sound* sound;

    assert(pcm);
    sound = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sound));
    assert(sound);

    sound->id = sound_id;
    /* ownership moves to the ToriRS type: RSCache -> ASSET */
    sound->pcm = pcm->samples && pcm->sample_count > 0
                     ? ToriMem_TakeFromRSCache(ToriMem_Assets(), pcm->samples, (size_t)pcm->sample_count)
                     : NULL;
    if( !sound->pcm )
        RSCACHE_FREE(pcm->samples);
    pcm->samples = NULL;
    sound->sample_count = pcm->sample_count;
    sound->sample_rate = pcm->sample_rate;
    sound->channels = 1;
    sound->loop_start = pcm->loop_start;
    sound->loop_end = pcm->loop_end;
    sound->queue_delay = queue_delay;
    return sound;
}

struct ToriRS_Sound*
ToriRS_SoundFromRSCacheSample(
    int sound_id,
    struct RSCache_AudioSample* sample)
{
    struct ToriRS_Sound* sound;

    assert(sample);
    if( !sample->samples || sample->sample_count <= 0 || sample->sample_rate <= 0 )
        return NULL;
    sound = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sound));
    assert(sound);
    sound->id = sound_id;
    sound->pcm16 = ToriMem_TakeFromRSCache(
        ToriMem_Assets(), sample->samples, (size_t)sample->sample_count * sizeof(*sample->samples));
    sample->samples = NULL;
    sound->sample_count = sample->sample_count;
    sound->sample_rate = sample->sample_rate;
    sound->channels = 1;
    sound->loop_start = sample->loop ? sample->loop_start : -1;
    sound->loop_end = sample->loop ? sample->loop_end : -1;
    sound->ping_pong = sample->loop;
    sound->queue_delay = 0;
    return sound;
}

/* A sound whose samples stay where they are in `*part`, which it owns from
 * here. One that somebody else holds too is copied first. */
static struct ToriRS_Sound*
sound_in_part(
    int sound_id,
    struct CoopParcel** part)
{
    struct ToriRS_Sound* sound = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sound));

    assert(sound);
    if( (*part)->holders > 1u )
    {
        struct CoopParcel* const mine = CoopParcel_Copy(*part);

        CoopParcel_Free(*part);
        *part = mine;
    }
    sound->id = sound_id;
    sound->channels = 1;
    sound->block = CoopParcel_ToBlock(*part, &sound->block_bytes);
    return sound;
}

struct ToriRS_Sound*
ToriRS_SoundFromRenderPart(
    int sound_id,
    struct CoopParcel* part)
{
    struct CoopSoundRenderOut const* head;
    struct ToriRS_Sound* sound;

    assert(part);
    if( COOP_PARCEL_READ_ROOT(part, struct CoopSoundRenderOut)->result != COOP_SOUND_RENDERED )
    {
        CoopParcel_Free(part);
        return NULL;
    }
    sound = sound_in_part(sound_id, &part);
    head = COOP_PARCEL_READ_ROOT(part, struct CoopSoundRenderOut);
    if( head->sample_count > 0 )
        sound->pcm = COOP_PARCEL_AT(part, head->samples, uint8_t);
    sound->sample_count = head->sample_count;
    sound->sample_rate = head->sample_rate;
    sound->loop_start = head->loop_start;
    sound->loop_end = head->loop_end;
    sound->queue_delay = head->queue_delay;
    return sound;
}

struct ToriRS_Sound*
ToriRS_SoundFromSamplePart(
    int sound_id,
    struct CoopParcel* part)
{
    struct CoopSampleDecodeOut const* head;
    struct ToriRS_Sound* sound;

    assert(part);
    head = COOP_PARCEL_READ_ROOT(part, struct CoopSampleDecodeOut);
    if( head->sample_count <= 0 || head->sample_rate <= 0 )
    {
        CoopParcel_Free(part);
        return NULL;
    }
    sound = sound_in_part(sound_id, &part);
    head = COOP_PARCEL_READ_ROOT(part, struct CoopSampleDecodeOut);
    sound->pcm16 = COOP_PARCEL_AT(part, head->samples, int16_t);
    sound->sample_count = head->sample_count;
    sound->sample_rate = head->sample_rate;
    sound->loop_start = head->loop ? head->loop_start : -1;
    sound->loop_end = head->loop ? head->loop_end : -1;
    sound->ping_pong = head->loop != 0;
    return sound;
}

uint8_t*
ToriRS_SoundExpandLoops(
    const struct ToriRS_Sound* sound,
    int loop_count,
    int* out_sample_count)
{
    struct RSCache_SoundPcm pcm;
    uint8_t* copy;

    assert(sound);
    if( !sound->pcm || sound->sample_count <= 0 )
        return NULL;

    /* RSCache's: RSCache_SoundPcmExpandLoops grows it with its own realloc.
     * The result is taken into ASSET below. */
    copy = ToriMem_MemdupIntoRSCache(sound->pcm, (size_t)sound->sample_count);

    memset(&pcm, 0, sizeof(pcm));
    pcm.samples = copy;
    pcm.sample_count = sound->sample_count;
    pcm.sample_rate = sound->sample_rate;
    pcm.loop_start = sound->loop_start;
    pcm.loop_end = sound->loop_end;

    if( !RSCache_SoundPcmExpandLoops(&pcm, loop_count) )
    {
        /* Expansion failed to grow the buffer (and so left it untouched); the
         * un-looped copy is still a correct single play. */
        if( out_sample_count )
            *out_sample_count = pcm.sample_count;
        return ToriMem_TakeFromRSCache(ToriMem_Assets(), pcm.samples, (size_t)pcm.sample_count);
    }

    if( out_sample_count )
        *out_sample_count = pcm.sample_count;
    return ToriMem_TakeFromRSCache(ToriMem_Assets(), pcm.samples, (size_t)pcm.sample_count);
}
