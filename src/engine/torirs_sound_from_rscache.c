#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "engine/torirs_sound_from_rscache.h"
#include "taskworker/taskworker_sound_render.h"
#include "taskworker/taskworker_sample_decode.h"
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

struct ToriRS_Sound*
ToriRS_SoundFromWorkerSample(
    int sound_id,
    struct TaskWorker_SampleDecodeResult* pcm)
{
    struct ToriRS_Sound* sound;

    assert(pcm);
    if( !pcm->samples || pcm->head.sample_count <= 0 || pcm->head.sample_rate <= 0 )
        return NULL;
    sound = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sound));
    assert(sound);
    sound->id = sound_id;
    sound->pcm16 = pcm->samples;
    pcm->samples = NULL;
    sound->sample_count = pcm->head.sample_count;
    sound->sample_rate = pcm->head.sample_rate;
    sound->channels = 1;
    sound->loop_start = pcm->head.loop ? pcm->head.loop_start : -1;
    sound->loop_end = pcm->head.loop ? pcm->head.loop_end : -1;
    sound->ping_pong = pcm->head.loop != 0;
    sound->queue_delay = 0;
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

struct ToriRS_Sound*
ToriRS_SoundFromWorkerPcm(
    int sound_id,
    struct TaskWorker_SoundRenderPcmView const* view)
{
    struct RSCache_SoundPcm pcm;

    assert(view);
    memset(&pcm, 0, sizeof(pcm));
    pcm.sample_count = view->head.sample_count;
    pcm.sample_rate = view->head.sample_rate;
    pcm.loop_start = view->head.loop_start;
    pcm.loop_end = view->head.loop_end;
    if( pcm.sample_count > 0 )
    {
        pcm.samples = RSCACHE_MALLOC((size_t)pcm.sample_count);
        assert(pcm.samples);
        memcpy(pcm.samples, view->samples, (size_t)pcm.sample_count);
    }
    return ToriRS_SoundFromRSCachePcm(sound_id, &pcm, view->head.queue_delay);
}
