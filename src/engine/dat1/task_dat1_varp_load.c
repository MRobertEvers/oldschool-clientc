#include "engine/dat1/dat1_tasks.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "varp/varp_manager.h"

#include "asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Load every varplayer type into the VarPManager, once, at boot -- the dat1 half
 * of what CreateTask_Dat2VarpLoad does. dat1 packs the records into one
 * `varp.dat` in the config jagfile: a u16 count, then that many records.
 *
 * It is what DECLARES the varps: an id the cache has no record of has no slot,
 * and a write of it is a fault and is dropped (VarPManager_Fault). Without this
 * every varp a dat1 server sent was one of those (2026-12-12 to 2026-12-28).
 *
 * Before the varbits, as on dat2: installing the varps makes the value arrays.
 */

struct Task_Dat1VarpLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    struct VarPManager* varps;
};

static enum ToriRS_TaskStep
Task_Dat1VarpLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat1VarpLoad* task = (struct Task_Dat1VarpLoad*)task_base;
    struct RSCache_FileListDat* config_jagfile = NULL;
    int data_idx;

    PT_BEGIN(&task->pt);

    TASK_AWAITEX_IF(
        &task->task, &task->pt, pass, CreateTask_Dat1JagfileLoad(task->bc, RSCACHE_DAT1_CONFIG_CONFIGS));
    config_jagfile = dat1_buildcache_get_config_jagfile(task->bc);
    if( !config_jagfile )
    {
        TORIRS_ERR("varp: failed to decode the dat1 config jagfile\n");
        PT_EXIT(&task->pt);
    }

    data_idx = RSCache_FileListDatFindFileByName(config_jagfile, "varp.dat");
    if( data_idx < 0 )
    {
        TORIRS_ERR("varp: no varp.dat in the config jagfile: every varp the server sends will be "
                   "dropped\n");
        PT_EXIT(&task->pt);
    }

    if( !VarPManager_LoadVarpDat(
            task->varps,
            (const uint8_t*)config_jagfile->files[data_idx],
            (size_t)config_jagfile->file_sizes[data_idx]) )
    {
        TORIRS_ERR("varp: failed to load varp.dat\n");
        PT_EXIT(&task->pt);
    }

    TORIRS_LOG("varp load (dat1): %d types from varp.dat\n", task->varps->varp_type_count);

    PT_END(&task->pt);
}

static void
Task_Dat1VarpLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1VarpLoad_VTable = {
    .step = Task_Dat1VarpLoad_Step,
    .free = Task_Dat1VarpLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1VarpLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps)
{
    assert(provider);
    assert(varps);

    struct Task_Dat1VarpLoad* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1VarpLoad_VTable;
    strcpy(task->task.name, "Dat1VarpLoad");
    task->bc = (struct Dat1BuildCache*)provider;
    task->varps = varps;
    PT_INIT(&task->pt);
    return &task->task;
}
