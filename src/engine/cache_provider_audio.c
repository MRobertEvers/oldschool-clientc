/*
 * The provider's seam with the worker service: the sound renders in flight
 * (struct CacheProvider::sound_renders) and the attached re-ask that finishes
 * one now (CacheProvider_SoundRenderFinish). A module of its own so that the
 * provider (cache_provider.c) names no TaskWorker service: a provider built
 * inside a worker program links without it (logs/taskq/worker_loading_path).
 * Reached only from the audio loads its owner installs
 * (CacheProvider_SetAudioLoads) and from the game thread's audio tick.
 */
#include "engine/cache_provider.h"

#include "asyncio.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <stddef.h>

void
CacheProvider_SoundRenderBegin(
    struct CacheProvider* provider,
    int sound_id,
    struct ToriRS_Task* task,
    struct TaskWorker_Service* workers)
{
    assert(provider);
    assert(task);
    assert(workers);
    assert(provider->sound_render_count < CACHE_PROVIDER_SOUND_RENDERS_MAX);
    provider->sound_renders[provider->sound_render_count].sound_id = sound_id;
    provider->sound_renders[provider->sound_render_count].task = task;
    provider->sound_renders[provider->sound_render_count].workers = workers;
    provider->sound_render_count++;
}

void
CacheProvider_SoundRenderEnd(
    struct CacheProvider* provider,
    struct ToriRS_Task* task)
{
    assert(provider);
    assert(task);
    for( int i = 0; i < provider->sound_render_count; i++ )
    {
        if( provider->sound_renders[i].task != task )
            continue;
        provider->sound_renders[i] = provider->sound_renders[--provider->sound_render_count];
        return;
    }
}

bool
CacheProvider_SoundRenderFinish(
    struct CacheProvider* provider,
    int sound_id)
{
    struct TaskWorker_Service* workers = NULL;
    struct ToriRS_Task* asker;
    struct ToriRS_IOBatch* io;
    int res;

    assert(provider);
    if( CacheProvider_SoundHas(provider, sound_id) )
        return true;
    for( int i = 0; i < provider->sound_render_count && !workers; i++ )
        if( provider->sound_renders[i].sound_id == sound_id )
            workers = provider->sound_renders[i].workers;
    /* No load in flight: nothing has been read that a render could use. */
    if( !workers )
        return false;
    asker = CreateTask_SoundLoad(provider, sound_id);
    assert(asker);
    /* On no queue: attached, so its conversation is inline; a batch of its
     * own with no slice, so it runs as far as it can in one step. */
    io = ToriRS_IOBatch_New();
    io->task = asker;
    io->workers = workers;
    res = task_run(asker, io);
    if( res == PT_ENDED || res == PT_EXITED )
        asker->completed = 1;
    /* Ended, or stopped for a read this caller cannot wait for: either way it
     * goes, and a read it queued goes with it unsent (task_free). */
    task_free(asker);
    ToriRS_IOBatch_Free(io);
    return CacheProvider_SoundHas(provider, sound_id);
}
