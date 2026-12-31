#include "telemetry/telemetry.h"
#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"
#include "engine/torirs_sound_from_rscache.h"

#include "task/asyncio.h"
#include "task/workers/task_workers.h"
#include "task/kinds/task_sample_decode.h"
#include "task/kinds/task_sound_render.h"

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
 * (task/kinds/task_sound_render.h) that this load awaits: sliced on this
 * thread or done on the worker, and unsliced here when a main-queue task runs
 * the load. An audio deadline finishes one on the spot
 * (CacheProvider_SoundRenderFinish), which is why this load reads the record and
 * the render does not ask for it: a render that waits for bytes cannot be
 * finished. The frame's budget for reads bounds what a burst of them costs: a
 * modern group carries its recorded sample along, and a handful of them are
 * milliseconds to decompress.
 *
 * A rev-727 recorded sample's Vorbis decode is a sealed task as well
 * (task/kinds/task_sample_decode.h).
 */

struct Task_Dat2SoundLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sound_id;
    struct StoreRead read;
    int record_size;
    struct SealedAnswer answer;
};

/* The render of the synth record in `archive`: the whole of it, or file 0 of a
 * two-file one. NULL: there is no record. */
static struct ToriRS_Task*
create_render(
    struct Task_Dat2SoundLoad* task,
    struct RSCache_Dat2DiskArchive const* archive)
{
    struct CacheProvider* const provider = &task->bc->base;
    struct RSCache_FileList* group = NULL;
    struct ToriRS_Task* render = NULL;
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
        render = CreateTask_Sealed(provider->task_workers, TASK_KIND_SOUND_RENDER, TaskSoundRender_Share(task->sound_id),
            TaskSoundRender_In(CacheProvider_Profile(provider), record, task->record_size), &task->answer);
    RSCache_FileListFree(group);
    return render;
}

/* Keep what the render gave, or say why there is nothing. Takes `part`. */
static void
install_render(
    struct Task_Dat2SoundLoad* task,
    struct TaskParcel* part)
{
    struct TaskSoundRenderOut const* const out = TASK_PARCEL_READ_ROOT(part, struct TaskSoundRenderOut);
    int const debug = ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") != NULL;
    struct ToriRS_Sound* sound;

    if( out->result == TASK_SOUND_NOT_DECODED )
        TORIRS_LOG("dat2 sound: effect %d did not decode\n", task->sound_id);
    if( out->result == TASK_SOUND_IS_SAMPLE && debug )
        TORIRS_LOG("dat2 sound: effect %d is a compressed sample, not decoded\n", task->sound_id);
    if( out->consumed != 0 && out->consumed != task->record_size )
        TORIRS_LOG("dat2 sound: effect %d consumed %d of %d bytes\n", task->sound_id, out->consumed, task->record_size);
    if( out->result == TASK_SOUND_NO_TONE && debug )
        TORIRS_LOG("dat2 sound: effect %d has no audible tone\n", task->sound_id);
    /* Another load may have put it there meanwhile. */
    if( CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
    {
        TaskParcel_Free(part);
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
    struct TaskParcel* part)
{
    struct TaskSampleDecodeOut const* const out = TASK_PARCEL_READ_ROOT(part, struct TaskSampleDecodeOut);
    struct ToriRS_Sound* sound;

    if( out->result == TASK_SAMPLE_ABSENT )
        TORIRS_LOG("dat2 sound: high id %d is absent from effects and rev-727 samples\n", task->sound_id);
    else if( out->result == TASK_SAMPLE_NO_SETUP )
        TORIRS_ERR("dat2 sound: rev-727 Vorbis setup index 14:%d is absent or invalid\n", RS2012_SAMPLE_SETUP_ID);
    else if( out->result != TASK_SAMPLE_DECODED )
        TORIRS_LOG("dat2 sound: rev-727 sample %d did not decode\n", task->sound_id);
    if( out->result != TASK_SAMPLE_DECODED || CacheProvider_SoundHas(&task->bc->base, task->sound_id) )
    {
        TaskParcel_Free(part);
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

static enum ToriRS_TaskStep
Task_Dat2SoundLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2SoundLoad* task = (struct Task_Dat2SoundLoad*)task_base;
    struct RSCache_Dat2DiskArchive const* archive;
    struct ToriRS_Task* render;

    PT_BEGIN(&task->pt);

    TASK_AWAIT_STORE(
        task, &task->bc->base, &task->read, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_SOUND_EFFECTS, task->sound_id));
    archive = StoreRead_Dat2(&task->read);
    if( archive )
    {
        render = create_render(task, archive);
        StoreRead_End(&task->read);
        if( !render )
            PT_EXIT(&task->pt);
        TASK_AWAIT_TASK(task, render);
        install_render(task, task->answer.part);
        PT_EXIT(&task->pt);
    }
    StoreRead_End(&task->read);

    if( task->sound_id < RS2012_SAMPLE_ID_MIN )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat2 sound: no archive for effect %d\n", task->sound_id);
        PT_EXIT(&task->pt);
    }
    TASK_AWAIT_TASK(task,
        CreateTask_Sealed(task->bc->base.task_workers, TASK_KIND_SAMPLE_DECODE, 0,
            TaskSampleDecode_In(CacheProvider_Profile(&task->bc->base), RS2012_SAMPLE_SETUP_ID,
                &(struct TaskSampleId){ .effect = 0, .id = task->sound_id }, 1),
            &task->answer));
    install_sample(task, task->answer.part);

    PT_END(&task->pt);
}

static void
Task_Dat2SoundLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SoundLoad_VTable = {
    .step = Task_Dat2SoundLoad_Step,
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
