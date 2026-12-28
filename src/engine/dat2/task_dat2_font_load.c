#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_font_decode.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_resident.h"
#include "engine/torirs_font_from_rscache.h"

#include "asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2FontLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    int font_id;
    struct CoopJob job;
};

/* The font, decoded by a sealed task (coop/kinds/coop_font_decode.h). */
static enum ToriRS_TaskStep
Task_Dat2FontLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2FontLoad* task = (struct Task_Dat2FontLoad*)task_base;
    struct CoopParcel* part;

    PT_BEGIN(&task->pt);
    CoopJob_StartNow(task->provider->coop, &task->task, &task->job, COOP_KIND_FONT_DECODE,
        (uint64_t)task->font_id + 1u, CoopFontDecode_In(CacheProvider_Profile(task->provider), task->font_id));
    COOP_AWAIT_PART(&task->pt, &task->job);
    part = CoopJob_TakePart(&task->job);
    if( part )
    {
        if( !CacheProvider_FontHas(task->provider, task->font_id) )
            CacheProvider_FontAdd(task->provider, task->font_id, CoopFontDecode_Open(part));
        CoopParcel_Free(part);
    }
    else if( CoopJob_Status(&task->job) == COOP_NOT_RESIDENT )
        ToriRS_TaskNotResident(&task->task);
    else
        TORIRS_ERR("Failed to decode dat2 font %d\n", task->font_id);
    PT_END(&task->pt);
}

static void
Task_Dat2FontLoad_Free(struct ToriRS_Task* task_base)
{
    CoopJob_End(&((struct Task_Dat2FontLoad*)task_base)->job);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2FontLoad_VTable = {
    .step = Task_Dat2FontLoad_Step,
    .free = Task_Dat2FontLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2FontLoad(
    struct CacheProvider* provider,
    int font_id)
{
    struct Task_Dat2FontLoad* task;

    assert(provider);

    if( CacheProvider_FontHas(provider, font_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2FontLoad_VTable;
    strcpy(task->task.name, "Dat2FontLoad");
    task->provider = provider;
    task->font_id = font_id;
    PT_INIT(&task->pt);
    return &task->task;
}

/*
 * A font's text widths from the resident fonts table (task_dat2_resident_load.c
 * makes it resident with the clientscripts and the interfaces), decoded on the
 * calling thread: parawidth and paraheight never wait for a font, as the
 * reference measures with the metrics it holds from boot (deob Statics.java
 * 54355-54380).
 */
bool
Dat2_FontWidthsDecodeResident(
    struct CacheProvider* provider,
    int font_id,
    int out_draw_width[256])
{
    struct Dat2BuildCache* bc = (struct Dat2BuildCache*)provider;
    struct Dat2ResidentTable const* table;
    struct RSCache_ReferenceTable* listing;
    struct RSCache_Dat2DiskArchive* archive;

    assert(provider);
    assert(out_draw_width);
    table = bc->resident[RSCACHE_DAT2_TABLE_FONTS];
    if( !table || !Dat2Resident_Has(table, font_id) )
        return false;
    listing = dat2_buildcache_reference_table_get(bc, RSCACHE_DAT2_TABLE_FONTS);
    assert(listing);
    archive = Dat2Resident_Decode(table, font_id, listing);
    if( !archive )
        return false;
    return ToriRS_FontDrawWidthsFromDat2Metrics(CacheProvider_Profile(provider), archive, out_draw_width);
}
