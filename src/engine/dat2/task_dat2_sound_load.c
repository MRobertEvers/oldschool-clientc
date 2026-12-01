#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "taskworker/taskworker_sound_render.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* The imported rev-727 lane keeps its incompatible index-14 setup here and
 * assigns recorded effects only in this high namespace. Ordinary OSRS effects
 * are always tried first, which preserves the native table-4 contract. */
#define RS2012_SAMPLE_SETUP_ID 16000
#define RS2012_SAMPLE_ID_MIN 14000

/*
 * Make one dat2 sound effect resident.
 *
 * One archive per effect id, so unlike dat1 this is a genuine per-id load. Two
 * shapes have to be handled:
 *
 *   - single file: the synth record is the whole archive (every cache up to
 *     OldSchool 230, and both RS2 caches).
 *   - two files: modern OldSchool pairs the synth record (file 0) with a
 *     Jagex-compressed sample (file 1). The sample is not decoded — see
 *     rscache's EXCEPTIONS.md B20 — so the synth record is used, which is the
 *     same effect at lower fidelity rather than silence.
 *
 * A handful of modern ids are sample-only, with no synth record at all. Those
 * are skipped: playing the compressed bytes as PCM would be noise.
 *
 * ## The render: a worker pair
 *
 * RENDERING the record is not small -- an FM synthesiser program run sample by
 * sample, up to 7.9 ms of processor time natively for one osrs242 effect (id
 * 8787), several times that in wasm -- so it is TaskWorker_SoundRender's
 * worker half (taskworker/taskworker_sound_render.h). Its CLIENT is not this
 * load but a small DETACHED task the load hands it to and joins
 * (Task_Dat2SoundRender, on the deferred queue, CacheProvider::compute_queue):
 * a table load runs on the parallel queue, pumped without a clock, and a
 * render is the heavy half the owner's rule time-slices. Detached, the client
 * is sliced with the deferred queue when its half runs inline, and in an
 * unlocked run on a platform with a worker its half runs on the worker thread
 * (taskworker/taskworker.h decides, at the open). Anywhere but the asset
 * queue the load runs the client inline instead: run by hand on no queue
 * (CacheProvider_SoundRenderFinish, "needed now") or inline by a main-queue
 * task (the boot's soundscape preload), its half runs inline on the spot, as
 * the awaiter needs it now; inline in a detached task it is detached
 * already. The worker reads the
 * effect's group from the persisted store itself; when the store does not
 * hold it yet, the client reads it -- the read that fetches and stores it --
 * and sends the record. The client adds the sound in its step that reads the
 * reply, and the load ends after it, so the assets table holds the one load
 * until the sound is in.
 *
 * A rev-727 recorded sample's Vorbis decode is a job on the compute queue
 * (Task_Dat2SoundSampleDecode, SOUND_SAMPLE_DECODE_FRAMES frames a step),
 * joined here, as the render's client is.
 */

/* Frames of a rev-727 sample's Vorbis decode a background step does (as the
 * music decode's). */
#define SOUND_SAMPLE_DECODE_FRAMES 4096

struct Task_Dat2SoundLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sound_id;
    /* The render client's, then the rev-727 sample decode's join
     * (TASK_AWAIT_JOIN). */
    int rendering;
    /* What the render client found (enum Dat2SoundRenderOutcome). */
    int outcome;
};

/* What the render client says to its load. */
enum Dat2SoundRenderOutcome
{
    /* Rendered and added, or found already there, or nothing to render. */
    DAT2_SOUND_RENDER_DONE = 0,
    /* No effect archive at all: the load tries the rev-727 samples. */
    DAT2_SOUND_RENDER_NO_ARCHIVE,
};

/* ---- the render's client: detached, on the compute queue -------------------- */

struct Task_Dat2SoundRender
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sound_id;
    /* The load's `outcome`: the load awaits this task (its join, or inline),
     * so it outlives it. */
    int* outcome;
    /* The render's conversation (TaskWorker_SoundRender). */
    struct TaskWorker_Client worker;
};

/* ---- a rev-727 recorded sample's decode: the same, for a Vorbis sample ------- */

struct Task_Dat2SoundSampleDecode
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sound_id;
    /* The sample's archive, which the decoder reads from between steps. */
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_VorbisSampleDecode* decode;
};

static int
Task_Dat2SoundSampleDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SoundSampleDecode* task = (struct Task_Dat2SoundSampleDecode*)task_base;
    struct RSCache_AudioSample* sample;
    struct ToriRS_Sound* sound;

    PT_BEGIN(&task->pt);

    /* The setup is the provider's, read and decoded by the load before it
     * handed this over; it lives as long as the provider. */
    assert(task->bc->rs2012_vorbis_setup);
    task->decode = RSCache_VorbisSampleDecodeNew(
        task->bc->rs2012_vorbis_setup, task->archive->data, task->archive->data_size);
    if( !task->decode )
    {
        TORIRS_LOG("dat2 sound: rev-727 sample %d did not decode\n", task->sound_id);
        PT_EXIT(&task->pt);
    }
    while( !RSCache_VorbisSampleDecodeStep(task->decode, SOUND_SAMPLE_DECODE_FRAMES) )
        TASK_YIELD_IF_SPENT(&task->task, &task->pt, io);

    sample = RSCache_VorbisSampleDecodeTake(task->decode);
    if( !sample )
    {
        TORIRS_LOG("dat2 sound: rev-727 sample %d did not decode\n", task->sound_id);
        PT_EXIT(&task->pt);
    }
    sound = ToriRS_SoundFromRSCacheSample(task->sound_id, sample);
    RSCache_AudioSampleFree(sample);
    if( !sound )
    {
        TORIRS_LOG("dat2 sound: rev-727 sample %d decoded empty\n", task->sound_id);
        PT_EXIT(&task->pt);
    }
    /* Another load may have put it there while this one decoded. */
    if( CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
    {
        ToriRS_SoundFree(sound);
        PT_EXIT(&task->pt);
    }
    CacheProvider_SoundAdd(&task->bc->base, task->sound_id, sound);
    if( getenv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG("dat2 sound: rev-727 sample %d decoded exactly, %d samples @ %d Hz\n",
                task->sound_id, sound->sample_count, sound->sample_rate);

    PT_END(&task->pt);
}

static void
Task_Dat2SoundSampleDecode_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2SoundSampleDecode* task = (struct Task_Dat2SoundSampleDecode*)task_base;

    RSCache_VorbisSampleDecodeFree(task->decode);
    RSCache_Dat2DiskArchiveFree(task->archive);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2SoundSampleDecode_VTable = {
    .run = Task_Dat2SoundSampleDecode_Run,
    .free = Task_Dat2SoundSampleDecode_Free,
};

/* The decode job for the sample in `archive`, which it takes. */
static struct ToriRS_Task*
create_sample_decode(
    struct Dat2BuildCache* bc,
    int sound_id,
    struct RSCache_Dat2DiskArchive* archive)
{
    struct Task_Dat2SoundSampleDecode* task;

    assert(bc);
    assert(archive);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SoundSampleDecode_VTable;
    strcpy(task->task.name, "Dat2SoundSampleDecode");
    task->bc = bc;
    task->sound_id = sound_id;
    task->archive = archive;
    PT_INIT(&task->pt);
    return &task->task;
}

/* Add what the render's reply holds (another load may have added it while
 * this one rendered). */
static void
install_reply(struct Task_Dat2SoundRender* task)
{
    struct TaskWorker_SoundRenderPcmView pcm;

    if( TaskWorker_SoundRender_ClientRenderReply(&task->worker, &pcm) != TASKWORKER_SOUND_RENDERED )
        return;
    if( CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
        return;
    {
        struct ToriRS_Sound* sound = ToriRS_SoundFromWorkerPcm(task->sound_id, &pcm);

        CacheProvider_SoundAdd(&task->bc->base, task->sound_id, sound);
        if( getenv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat2 sound: effect %d rendered, %d samples, delay %d ticks\n",
                task->sound_id,
                sound->sample_count,
                sound->queue_delay);
    }
}

static int
Task_Dat2SoundRender_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SoundRender* task = (struct Task_Dat2SoundRender*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    PT_BEGIN(&task->pt);

    /* The worker reads the stored effect and renders it. */
    TaskWorker_SoundRender_ClientOpen(io, &task->worker, CacheProvider_Profile(&task->bc->base), task->sound_id);
    TaskWorker_SoundRender_ClientRenderId(io, &task->worker);
    TASKWORKER_CLIENT_AWAIT(&task->task, &task->pt, io, &task->worker);

    if( TaskWorker_SoundRender_ClientStatus(&task->worker) == TASKWORKER_SOUND_MISSING )
    {
        /* Not stored yet: read it here, which fetches and stores it, and send
         * the record. */
        RSCache_IO_Dat2SoundLoad(io, 0, task->sound_id);
        PT_YIELD(&task->pt);

        archive = RSCache_IO_Dat2SoundDecode(io, 0);
        if( !archive )
        {
            /* No effect archive at all: not a render. */
            TaskWorker_ClientClose(&task->worker);
            *task->outcome = DAT2_SOUND_RENDER_NO_ARCHIVE;
            PT_EXIT(&task->pt);
        }
        {
            struct RSCache_FileList* group = NULL;
            char const* record;
            int record_size;

            TaskWorker_SoundRender_RecordOf(archive, &record, &record_size, &group);
            if( record_size > 0 )
                TaskWorker_SoundRender_ClientRenderRecord(io, &task->worker, record, record_size);
            if( group )
                RSCache_FileListFree(group);
            RSCache_Dat2DiskArchiveFree(archive);
            archive = NULL;
            if( record_size <= 0 )
                PT_EXIT(&task->pt);
        }
        TASKWORKER_CLIENT_AWAIT(&task->task, &task->pt, io, &task->worker);
    }
    install_reply(task);

    PT_END(&task->pt);
}

static void
Task_Dat2SoundRender_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2SoundRender* task = (struct Task_Dat2SoundRender*)task_base;

    /* A reply on its way is dropped. */
    TaskWorker_ClientClose(&task->worker);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SoundRender_VTable = {
    .run = Task_Dat2SoundRender_Run,
    .free = Task_Dat2SoundRender_Free,
};

static struct ToriRS_Task*
create_render(
    struct Dat2BuildCache* bc,
    int sound_id,
    int* outcome)
{
    struct Task_Dat2SoundRender* task;

    assert(bc);
    assert(outcome);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SoundRender_VTable;
    strcpy(task->task.name, "Dat2SoundRender");
    task->bc = bc;
    task->sound_id = sound_id;
    task->outcome = outcome;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- the read: on the asset queue ------------------------------------------- */

static int
Task_Dat2SoundLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SoundLoad* task = (struct Task_Dat2SoundLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    PT_BEGIN(&task->pt);

    /* A render an owner can finish now (CacheProvider_SoundRenderFinish)
     * while this load waits for it. */
    CacheProvider_SoundRenderBegin(&task->bc->base, task->sound_id, &task->task, io->workers);
    task->outcome = DAT2_SOUND_RENDER_DONE;
    if( Task_QueueOf(&task->task) && Task_QueueOf(&task->task) == task->bc->base.asset_queue )
    {
        /* On the asset queue (a table load), which is pumped without a
         * clock: the render's client goes to the deferred queue, detached,
         * and this load joins it. */
        assert(task->bc->base.compute_queue);
        Task_SpawnOn(
            &task->task, task->bc->base.compute_queue, create_render(task->bc, task->sound_id, &task->outcome),
            &task->rendering);
        TASK_AWAIT_JOIN(&task->task, &task->pt, task->rendering);
    }
    else
    {
        /* Anywhere else the client runs inline: run by hand, or inline by a
         * main-queue task, the sound is needed now (on the spot, unsliced);
         * inline in a detached task, it is detached already (sliced, or the
         * worker thread). */
        TASK_AWAITEX(&task->task, &task->pt, io, create_render(task->bc, task->sound_id, &task->outcome));
    }
    CacheProvider_SoundRenderEnd(&task->bc->base, &task->task);
    if( task->outcome != DAT2_SOUND_RENDER_NO_ARCHIVE )
        PT_EXIT(&task->pt);

    if( task->sound_id < RS2012_SAMPLE_ID_MIN )
    {
        if( getenv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat2 sound: no archive for effect %d\n", task->sound_id);
        PT_EXIT(&task->pt);
    }

    if( !task->bc->rs2012_vorbis_setup )
    {
        RSCache_IO_Dat2MusicLoad(
            io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, RS2012_SAMPLE_SETUP_ID);
        PT_YIELD(&task->pt);
        archive = RSCache_IO_Dat2MusicDecode(
            io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
        if( archive )
        {
            /* The setup is small (0.2 ms natively): decoded where it is read,
             * as the music load's. */
            task->bc->rs2012_vorbis_setup =
                RSCache_VorbisSetupNewDecode(archive->data, archive->data_size);
            RSCache_Dat2DiskArchiveFree(archive);
            archive = NULL;
        }
        if( !task->bc->rs2012_vorbis_setup )
        {
            TORIRS_ERR("dat2 sound: rev-727 Vorbis setup index 14:%d is absent or invalid\n",
                    RS2012_SAMPLE_SETUP_ID);
            PT_EXIT(&task->pt);
        }
    }

    RSCache_IO_Dat2MusicLoad(
        io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, task->sound_id);
    PT_YIELD(&task->pt);
    archive = RSCache_IO_Dat2MusicDecode(io, 0, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
    if( !archive )
    {
        TORIRS_LOG("dat2 sound: high id %d is absent from effects and rev-727 samples\n",
                task->sound_id);
        PT_EXIT(&task->pt);
    }
    /* Decoded on the compute queue -- the deferred queue: a heavy half, time
     * sliced -- in steps; the job takes the archive. */
    assert(task->bc->base.compute_queue);
    Task_SpawnOn(
        &task->task, task->bc->base.compute_queue, create_sample_decode(task->bc, task->sound_id, archive),
        &task->rendering);
    archive = NULL;
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->rendering);

    PT_END(&task->pt);
}

static void
Task_Dat2SoundLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2SoundLoad* task = (struct Task_Dat2SoundLoad*)task_base;

    /* No longer a render an owner can finish. */
    CacheProvider_SoundRenderEnd(&task->bc->base, task_base);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SoundLoad_VTable = {
    .run = Task_Dat2SoundLoad_Run,
    .free = Task_Dat2SoundLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SoundLoad(
    struct CacheProvider* provider,
    int sound_id)
{
    struct Task_Dat2SoundLoad* task;

    assert(provider);

    if( CacheProvider_SoundHas(provider, sound_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SoundLoad_VTable;
    strcpy(task->task.name, "Dat2SoundLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    task->sound_id = sound_id;
    PT_INIT(&task->pt);
    return &task->task;
}
