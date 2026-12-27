#include "telemetry/telemetry.h"
#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_sound_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_sound_render.h"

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
 * ## The render
 *
 * As the dat2 loader's (task_dat2_sound_load.c): a sealed task this load
 * awaits, about 1 ms natively for the costliest effect of cache254, several
 * times that in wasm. The record it is given is the bank's, trimmed here (the
 * first load of an id takes the lead-in, and the trim is idempotent after
 * that) and encoded again.
 */

struct Task_Dat1SoundLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    int sound_id;
    struct CoopJob job;
};

static void
install_render(
    struct Task_Dat1SoundLoad* task,
    struct CoopParcel* part)
{
    struct CoopSoundRenderOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopSoundRenderOut);
    struct ToriRS_Sound* sound;

    if( out->result == COOP_SOUND_NOT_DECODED )
        TORIRS_LOG("dat1 sound: effect %d did not decode\n", task->sound_id);
    if( out->result == COOP_SOUND_NO_TONE && ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG("dat1 sound: effect %d has no audible tone\n", task->sound_id);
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
    if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
        TORIRS_LOG("dat1 sound: effect %d rendered, %d samples, delay %d ticks\n", task->sound_id,
            sound->sample_count, sound->queue_delay);
}

static int
Task_Dat1SoundLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat1SoundLoad* task = (struct Task_Dat1SoundLoad*)task_base;
    struct RSCache_SoundBank* bank = NULL;
    int queue_delay;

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
        if( ToriTelemetry_DebugEnv("TORIRS_AUDIO_DEBUG") )
            TORIRS_LOG("dat1 sound: no effect %d in this bank\n", task->sound_id);
        PT_EXIT(&task->pt);
    }

    /* Before the render: the trim moves the tone starts, which size it. */
    queue_delay = RSCache_SoundEffectTrim(bank->effects[task->sound_id]);
    CoopJob_Start(task->bc->base.coop, &task->task, &task->job, COOP_KIND_SOUND_RENDER,
        CoopSoundRender_Share(task->sound_id),
        CoopSoundRender_InTrimmed(
            CacheProvider_Profile(&task->bc->base), bank->effects[task->sound_id], queue_delay));
    COOP_AWAIT_PART(&task->pt, &task->job);
    install_render(task, CoopJob_TakePart(&task->job));

    PT_END(&task->pt);
}

static void
Task_Dat1SoundLoad_Free(struct ToriRS_Task* task_base)
{
    CoopJob_End(&((struct Task_Dat1SoundLoad*)task_base)->job);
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
