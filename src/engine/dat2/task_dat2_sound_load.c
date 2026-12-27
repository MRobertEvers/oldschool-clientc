#include "telemetry/telemetry.h"
#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_sample_decode.h"
#include "coop/kinds/coop_sound_render.h"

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
 * ## The render
 *
 * Rendering the record is not small -- an FM synthesiser program run sample by
 * sample, up to 7.9 ms of processor time natively for one osrs242 effect (id
 * 8787), several times that in wasm -- so it is a sealed task
 * (coop/kinds/coop_sound_render.h) that this load awaits: sliced on this
 * thread or done on the worker, and unsliced here when a main-queue task runs
 * the load. An audio deadline finishes one on the spot
 * (CacheProvider_SoundRenderFinish). The record is read in the background
 * queue's time too (Task_Dat2SoundRead): a modern group carries its recorded
 * sample along, and a handful of them are milliseconds to decompress.
 *
 * A rev-727 recorded sample's Vorbis decode is a sealed task as well
 * (coop/kinds/coop_sample_decode.h).
 */

struct Task_Dat2SoundLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sound_id;
    /* The read's join; whether it found the effect's group, and in it a record
     * to render. */
    int reading;
    int found;
    int record_size;
    struct CoopJob job;
};

/* Start the render of the synth record in `archive`, for `task` to await: the
 * whole of it, or file 0 of a two-file one. */
static void
start_render(
    struct Task_Dat2SoundLoad* task,
    struct RSCache_Dat2DiskArchive const* archive)
{
    struct CacheProvider* const provider = &task->bc->base;
    struct RSCache_FileList* group = NULL;
    char const* record = archive->data;

    task->record_size = archive->data_size;
    if( archive->file_count > 1 )
        group = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( group && group->file_count > 0 )
    {
        record = group->files[0];
        task->record_size = group->file_sizes[0];
    }
    if( task->record_size > 0 )
        CoopJob_Start(provider->coop, &task->task, &task->job, COOP_KIND_SOUND_RENDER,
            CoopSoundRender_Share(task->sound_id),
            CoopSoundRender_In(CacheProvider_Profile(provider), record, task->record_size));
    RSCache_FileListFree(group);
}

/* The read of an effect's group. It starts the render too, so that both have
 * the same slice of the queue it is on. Its load awaits it. */
struct Task_Dat2SoundRead
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Task_Dat2SoundLoad* load;
};

static int
Task_Dat2SoundRead_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SoundRead* task = (struct Task_Dat2SoundRead*)task_base;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&task->pt);
    RSCache_IO_Dat2SoundLoad(io, 0, task->load->sound_id);
    PT_YIELD(&task->pt);
    archive = RSCache_IO_Dat2SoundDecode(io, 0);
    if( archive )
    {
        task->load->found = 1;
        start_render(task->load, archive);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    PT_END(&task->pt);
}

static void
Task_Dat2SoundRead_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SoundRead_VTable = {
    .run = Task_Dat2SoundRead_Run,
    .free = Task_Dat2SoundRead_Free,
};

static struct ToriRS_Task*
create_read(struct Task_Dat2SoundLoad* load)
{
    struct Task_Dat2SoundRead* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    task->task.vtable = &Task_Dat2SoundRead_VTable;
    strcpy(task->task.name, "Dat2SoundRead");
    task->load = load;
    PT_INIT(&task->pt);
    return &task->task;
}

/* Keep what the render gave, or say why there is nothing. Takes `part`. */
static void
install_render(
    struct Task_Dat2SoundLoad* task,
    struct CoopParcel* part)
{
    struct CoopSoundRenderOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopSoundRenderOut);
    int const debug = ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") != NULL;
    struct ToriRS_Sound* sound;

    if( out->result == COOP_SOUND_NOT_DECODED )
        TORIRS_LOG("dat2 sound: effect %d did not decode\n", task->sound_id);
    if( out->result == COOP_SOUND_IS_SAMPLE && debug )
        TORIRS_LOG("dat2 sound: effect %d is a compressed sample, not decoded\n", task->sound_id);
    if( out->consumed != 0 && out->consumed != task->record_size )
        TORIRS_LOG("dat2 sound: effect %d consumed %d of %d bytes\n", task->sound_id, out->consumed, task->record_size);
    if( out->result == COOP_SOUND_NO_TONE && debug )
        TORIRS_LOG("dat2 sound: effect %d has no audible tone\n", task->sound_id);
    /* Another load may have put it there meanwhile. */
    if( CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
    {
        CoopParcel_Free(part);
        return;
    }
    sound = ToriRS_SoundFromRenderPart(task->sound_id, part);
    if( !sound )
        return;
    CacheProvider_SoundAdd(&task->bc->base, task->sound_id, sound);
    if( debug )
        TORIRS_LOG("dat2 sound: effect %d rendered, %d samples, delay %d ticks\n", task->sound_id,
            sound->sample_count, sound->queue_delay);
}

static void
install_sample(
    struct Task_Dat2SoundLoad* task,
    struct CoopParcel* part)
{
    struct CoopSampleDecodeOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopSampleDecodeOut);
    struct ToriRS_Sound* sound;

    if( out->result == COOP_SAMPLE_ABSENT )
        TORIRS_LOG("dat2 sound: high id %d is absent from effects and rev-727 samples\n", task->sound_id);
    else if( out->result == COOP_SAMPLE_NO_SETUP )
        TORIRS_ERR("dat2 sound: rev-727 Vorbis setup index 14:%d is absent or invalid\n", RS2012_SAMPLE_SETUP_ID);
    else if( out->result != COOP_SAMPLE_DECODED )
        TORIRS_LOG("dat2 sound: rev-727 sample %d did not decode\n", task->sound_id);
    if( out->result != COOP_SAMPLE_DECODED || CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
    {
        CoopParcel_Free(part);
        return;
    }
    sound = ToriRS_SoundFromSamplePart(task->sound_id, part);
    if( !sound )
    {
        TORIRS_LOG("dat2 sound: rev-727 sample %d decoded empty\n", task->sound_id);
        return;
    }
    CacheProvider_SoundAdd(&task->bc->base, task->sound_id, sound);
    if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG("dat2 sound: rev-727 sample %d decoded exactly, %d samples @ %d Hz\n", task->sound_id,
            sound->sample_count, sound->sample_rate);
}

static int
Task_Dat2SoundLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SoundLoad* task = (struct Task_Dat2SoundLoad*)task_base;

    PT_BEGIN(&task->pt);

    if( Task_QueueOf(&task->task) && Task_QueueOf(&task->task) == task->bc->base.asset_queue )
    {
        /* A table load, on the queue that is pumped without a clock. */
        assert(task->bc->base.compute_queue);
        Task_SpawnOn(&task->task, task->bc->base.compute_queue, create_read(task), &task->reading);
        TASK_AWAIT_JOIN(&task->task, &task->pt, task->reading);
    }
    else
        TASK_AWAITEX(&task->task, &task->pt, io, create_read(task));
    if( task->found )
    {
        if( task->record_size <= 0 )
            PT_EXIT(&task->pt);
        COOP_AWAIT_PART(&task->pt, &task->job);
        install_render(task, CoopJob_TakePart(&task->job));
        PT_EXIT(&task->pt);
    }

    if( task->sound_id < RS2012_SAMPLE_ID_MIN )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat2 sound: no archive for effect %d\n", task->sound_id);
        PT_EXIT(&task->pt);
    }
    CoopJob_Start(task->bc->base.coop, &task->task, &task->job, COOP_KIND_SAMPLE_DECODE, 0,
        CoopSampleDecode_In(CacheProvider_Profile(&task->bc->base), RS2012_SAMPLE_SETUP_ID,
            &(struct CoopSampleId){ .effect = 0, .id = task->sound_id }, 1));
    COOP_AWAIT_PART(&task->pt, &task->job);
    install_sample(task, CoopJob_TakePart(&task->job));

    PT_END(&task->pt);
}

static void
Task_Dat2SoundLoad_Free(struct ToriRS_Task* task_base)
{
    CoopJob_End(&((struct Task_Dat2SoundLoad*)task_base)->job);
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

/* ---- the dat2 audio loads, for the owner to install --------------------- */

static struct CacheProviderAudioLoads const k_dat2_audio_loads_threaded = {
    .Task_SoundLoad = CreateTask_Dat2SoundLoad,
    .Task_MusicLoad = CreateTask_Dat2MusicLoad,
};

struct CacheProviderAudioLoads const*
Dat2_AudioLoadsThreaded(void)
{
    return &k_dat2_audio_loads_threaded;
}
