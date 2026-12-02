#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "taskworker/taskworker_sound_render.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Make one dat1 sound effect resident.
 *
 * The bank behind it (`sounds.dat` in the sound-effects jagfile) is decoded once
 * into the buildcache — it has no index, so there is no such thing as reading
 * one record out of it — and the render stays per id, because rendering all ~700
 * effects up front would cost several megabytes of PCM and a visible hitch on
 * the frame that happened to ask for the first sound.
 *
 * ## The render: a worker pair
 *
 * As the dat2 loader (task_dat2_sound_load.c): RENDERING the record -- an FM
 * synthesiser program run sample by sample, about 1 ms natively for the
 * costliest effect of cache254, several times that in wasm -- is
 * TaskWorker_SoundRender's worker half (taskworker/taskworker_sound_render.h),
 * and its client is a small DETACHED task this load hands it to and joins
 * (Task_Dat1SoundRender, on the deferred queue): the load is a table load on
 * the parallel queue, the render the heavy half the owner's rule time-slices
 * (inline, sliced, or on the worker thread in an unlocked run). Anywhere but
 * the asset queue -- run by hand (CacheProvider_SoundRenderFinish), inline by
 * a main-queue task, inline in a detached task -- the load runs the client
 * inline, as the dat2 load does. The bank has no per-record address in the store, so
 * the load prepares the record itself: trimmed here, on the bank's record,
 * as it always was (the first load of an id takes the lead-in, and the trim
 * is idempotent after that), then encoded and handed to the client, which
 * sends it and adds the sound in the step that reads the reply.
 */

struct Task_Dat1SoundLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    int sound_id;
    /* The render client's join (TASK_AWAIT_JOIN). */
    int rendering;
};

/* ---- the render's client: detached, on the compute queue -------------------- */

struct Task_Dat1SoundRender
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    int sound_id;
    int queue_delay;
    /* The encoded, trimmed record (owned until it is sent). */
    uint8_t* record;
    uint32_t record_size;
    /* The render's conversation (TaskWorker_SoundRender). */
    struct TaskWorker_Client worker;
};

static int
Task_Dat1SoundRender_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat1SoundRender* task = (struct Task_Dat1SoundRender*)task_base;

    PT_BEGIN(&task->pt);

    TaskWorker_SoundRender_ClientOpen(io, &task->worker, CacheProvider_Profile(&task->bc->base), task->sound_id);
    TaskWorker_SoundRender_ClientRenderTrimmed(
        io, &task->worker, task->queue_delay, task->record, (int)task->record_size);
    ToriMem_Free(ToriMem_Assets(), task->record);
    task->record = NULL;
    TASKWORKER_CLIENT_AWAIT(&task->task, &task->pt, io, &task->worker);

    {
        struct TaskWorker_SoundRenderPcmView pcm;

        /* Another load may have put it there while this one rendered. */
        if( TaskWorker_SoundRender_ClientRenderReply(&task->worker, &pcm) == TASKWORKER_SOUND_RENDERED &&
            !CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
        {
            struct ToriRS_Sound* sound = ToriRS_SoundFromWorkerPcm(task->sound_id, &pcm);

            CacheProvider_SoundAdd(&task->bc->base, task->sound_id, sound);
            if( getenv("TORIRS_AUDIO_DEBUG") )
                TORIRS_LOG("dat1 sound: effect %d rendered, %d samples, delay %d ticks\n",
                    task->sound_id,
                    sound->sample_count,
                    sound->queue_delay);
        }
    }

    PT_END(&task->pt);
}

static void
Task_Dat1SoundRender_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat1SoundRender* task = (struct Task_Dat1SoundRender*)task_base;

    /* A reply on its way is dropped. */
    TaskWorker_ClientClose(&task->worker);
    ToriMem_Free(ToriMem_Assets(), task->record);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1SoundRender_VTable = {
    .run = Task_Dat1SoundRender_Run,
    .free = Task_Dat1SoundRender_Free,
};

/* The client for `record` (`record_size` bytes), which it takes. */
static struct ToriRS_Task*
create_render(
    struct Dat1BuildCache* bc,
    int sound_id,
    int queue_delay,
    uint8_t* record,
    uint32_t record_size)
{
    struct Task_Dat1SoundRender* task;

    assert(bc);
    assert(record);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1SoundRender_VTable;
    strcpy(task->task.name, "Dat1SoundRender");
    task->bc = bc;
    task->sound_id = sound_id;
    task->queue_delay = queue_delay;
    task->record = record;
    task->record_size = record_size;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- the read: on the asset queue ------------------------------------------- */

static int
Task_Dat1SoundLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat1SoundLoad* task = (struct Task_Dat1SoundLoad*)task_base;
    struct RSCache_SoundBank* bank = NULL;

    PT_BEGIN(&task->pt);

    if( !dat1_buildcache_get_sound_bank(task->bc) )
    {
        struct RSCache_FileListDat* jagfile = NULL;

        RSCache_IO_Dat1JagfileLoad(io, 0, RSCACHE_DAT1_CONFIG_SOUND_EFFECTS);
        PT_YIELD(&task->pt);

        jagfile = RSCache_IO_Dat1JagfileDecode(io, 0, RSCACHE_DAT1_CONFIG_SOUND_EFFECTS);
        if( !jagfile )
        {
            TORIRS_LOG("dat1 sound: sound-effects jagfile did not decode\n");
            PT_EXIT(&task->pt);
        }
        dat1_buildcache_set_sounds_jagfile(task->bc, jagfile);
    }

    bank = dat1_buildcache_get_sound_bank(task->bc);
    if( !bank || task->sound_id < 0 || task->sound_id >= bank->count ||
        !bank->effects[task->sound_id] )
    {
        /* Not an error: servers reference ids a given cache does not carry, and
         * the reference client plays nothing for them. */
        if( getenv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat1 sound: no effect %d in this bank\n", task->sound_id);
        PT_EXIT(&task->pt);
    }

    /* Trimmed here, before the render, as ToriRS_SoundFromRSCache orders it
     * (it moves the tone starts, which size the render), and encoded for the
     * client: the worker renders it as it stands. */
    CacheProvider_SoundRenderBegin(&task->bc->base, task->sound_id, &task->task, io->workers);
    {
        struct RSCache_SoundEffect const* effect = bank->effects[task->sound_id];
        struct RSCache const* profile = CacheProvider_Profile(&task->bc->base);
        int const queue_delay = RSCache_SoundEffectTrim(bank->effects[task->sound_id]);
        uint32_t const bound = RSCache_SoundEffectEncodeBound(effect);
        uint8_t* record = ToriMem_Alloc(ToriMem_Assets(), bound);
        uint32_t const size = RSCache_SoundEffectEncode(profile, effect, record, bound);

        assert(record);
        assert(size > 0);
        task->pt.user = create_render(task->bc, task->sound_id, queue_delay, record, size);
    }
    if( Task_QueueOf(&task->task) && Task_QueueOf(&task->task) == task->bc->base.asset_queue )
    {
        /* On the asset queue (a table load), which is pumped without a
         * clock: the client goes to the deferred queue, detached, and this
         * load joins it. */
        struct ToriRS_Task* render = task->pt.user;

        task->pt.user = NULL;
        assert(task->bc->base.compute_queue);
        Task_SpawnOn(&task->task, task->bc->base.compute_queue, render, &task->rendering);
        TASK_AWAIT_JOIN(&task->task, &task->pt, task->rendering);
    }
    else
    {
        /* Anywhere else the client runs inline (the child made above, in
         * pt.user): by hand or inline by a main-queue task, needed now;
         * inline in a detached task, detached already. */
        TASK_AWAITEX(&task->task, &task->pt, io, NULL);
    }
    CacheProvider_SoundRenderEnd(&task->bc->base, &task->task);

    PT_END(&task->pt);
}

static void
Task_Dat1SoundLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat1SoundLoad* task = (struct Task_Dat1SoundLoad*)task_base;

    /* No longer a render an owner can finish. */
    CacheProvider_SoundRenderEnd(&task->bc->base, task_base);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1SoundLoad_VTable = {
    .run = Task_Dat1SoundLoad_Run,
    .free = Task_Dat1SoundLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1SoundLoad(
    struct CacheProvider* provider,
    int sound_id)
{
    struct Task_Dat1SoundLoad* task;

    assert(provider);

    if( CacheProvider_SoundHas(provider, sound_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1SoundLoad_VTable;
    strcpy(task->task.name, "Dat1SoundLoad");
    task->bc = (struct Dat1BuildCache*)provider;
    task->sound_id = sound_id;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- the dat1 audio loads, for the owner to install --------------------- */

static struct CacheProviderAudioLoads const k_dat1_audio_loads_threaded = {
    .Task_SoundLoad = CreateTask_Dat1SoundLoad,
    .Task_MusicLoad = NULL,
};

struct CacheProviderAudioLoads const*
Dat1_AudioLoadsThreaded(void)
{
    return &k_dat1_audio_loads_threaded;
}
