/*
 * The provider's seam with the worker service: the sound renders in flight
 * (struct CacheProvider::sound_renders) and what finishes one now
 * (CacheProvider_SoundRenderFinish: an inline render run to its end, a
 * threaded one rendered now from the persisted store). A module of its own so that the
 * provider (cache_provider.c) names no TaskWorker service: a provider built
 * inside a worker program links without it (logs/taskq/worker_loading_path).
 * Reached only from the audio loads its owner installs
 * (CacheProvider_SetAudioLoads) and from the game thread's audio tick.
 */
#include "engine/cache_provider.h"

#include "asyncio.h"
#include "taskworker/taskworker_sound_render.h"

#include <assert.h>
#include <stddef.h>

void
CacheProvider_SoundRenderBegin(
    struct CacheProvider* provider,
    int sound_id,
    struct ToriRS_Task* task,
    struct TaskWorker_Client* client)
{
    assert(provider);
    assert(task);
    assert(client);
    assert(provider->sound_render_count < CACHE_PROVIDER_SOUND_RENDERS_MAX);
    provider->sound_renders[provider->sound_render_count].sound_id = sound_id;
    provider->sound_renders[provider->sound_render_count].task = task;
    provider->sound_renders[provider->sound_render_count].client = client;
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
    struct ToriRS_Task* task = NULL;
    struct TaskWorker_Client* client = NULL;
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_IOBatch* io;

    assert(provider);
    if( CacheProvider_SoundHas(provider, sound_id) )
        return true;
    for( int i = 0; i < provider->sound_render_count && !task; i++ )
    {
        if( provider->sound_renders[i].sound_id != sound_id )
            continue;
        task = provider->sound_renders[i].task;
        client = provider->sound_renders[i].client;
    }
    /* No render in flight: nothing has been asked that a render could use. */
    if( !task )
        return false;
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_THREADED )
    {
        /* On a worker thread, which is never waited for: the sound is made
         * here, now, when the persisted store answers at once (a disk); the
         * thread's answer then finds it resident. */
        struct ToriRS_Sound* sound =
            TaskWorker_SoundRender_RenderNow(client->service, CacheProvider_Profile(provider), sound_id);

        if( sound && !CacheProvider_SoundHas(provider, sound_id) )
            CacheProvider_SoundAdd(provider, sound_id, sound);
        else if( sound )
            ToriRS_SoundFree(sound);
        return CacheProvider_SoundHas(provider, sound_id);
    }
    /* An inline render still waiting on its record: not now. */
    if( !TaskWorker_SoundRender_ClientRendering(client) )
        return false;
    /* A client its load awaits inline is run by that load (unsliced when
     * something needs it now); only a queued client is run here. */
    queue = Task_QueueOf(task);
    if( !queue )
        return false;
    /* An inline render yields at its slice; it never parks. */
    assert(!task->parked);
    /* A batch of its own with no slice: the render runs to its end, the
     * client installs the sound and ends (the queue frees it, and its join
     * wakes the load). */
    io = ToriRS_IOBatch_New();
    io->workers = client->service;
    (void)ToriRS_TaskQueue_RunTask(queue, io, task);
    assert(io->active_count == 0);
    ToriRS_IOBatch_Free(io);
    return CacheProvider_SoundHas(provider, sound_id);
}
