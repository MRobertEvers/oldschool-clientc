#include "engine/dat1/dat1_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/torirs_model_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat1ModelLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    int model_id;
};

static int
Task_Dat1ModelLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat1ModelLoad* task = (struct Task_Dat1ModelLoad*)task_base;
    struct RSCache_Model* rscache_model = NULL;
    struct ToriRS_Model* torirs_model = NULL;

    PT_BEGIN(&task->pt);

    RSCache_IO_Dat1ModelLoad(io, 0, task->model_id);
    PT_YIELD(&task->pt);

    rscache_model = RSCache_IO_Dat1ModelDecode(io, 0, CacheProvider_Profile(&task->bc->base));
    if( !rscache_model )
    {
        TORIRS_ERR("Failed to decode dat1 model %d\n", task->model_id);
        PT_EXIT(&task->pt);
    }

    /* Consumed here, not stashed in the buildcache's raw store: no client
     * code reads that store, so it only grew (see the dat2 task). */
    torirs_model = ToriRS_ModelFromRSCache(rscache_model);
    RSCache_ModelFree(rscache_model);
    rscache_model = NULL;
    CacheProvider_ModelAdd(&task->bc->base, task->model_id, torirs_model);

    PT_END(&task->pt);
}

static void
Task_Dat1ModelLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1ModelLoad_VTable = {
    .run = Task_Dat1ModelLoad_Run,
    .free = Task_Dat1ModelLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1ModelLoad(
    struct CacheProvider* provider,
    int model_id)
{
    struct Dat1BuildCache* dat1_buildcache;
    struct Task_Dat1ModelLoad* task;

    assert(provider);

    dat1_buildcache = (struct Dat1BuildCache*)provider;
    if( CacheProvider_ModelHas(provider, model_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1ModelLoad_VTable;
    strcpy(task->task.name, "Dat1ModelLoad");
    task->bc = dat1_buildcache;
    task->model_id = model_id;
    PT_INIT(&task->pt);
    return &task->task;
}
