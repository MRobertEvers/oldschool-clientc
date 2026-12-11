#include "telemetry/telemetry.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_model_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2ModelLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int model_id;
};

static int
Task_Dat2ModelLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ModelLoad* task = (struct Task_Dat2ModelLoad*)task_base;
    struct RSCache_Model* rscache_model = NULL;
    struct ToriRS_Model* torirs_model = NULL;

    PT_BEGIN(&task->pt);

    RSCache_IO_Dat2ModelLoad(io, 0, task->model_id);
    PT_YIELD(&task->pt);

    rscache_model = RSCache_IO_Dat2ModelDecode(io, 0, CacheProvider_Profile(&task->bc->base));
    if( !rscache_model )
    {
        TORIRS_ERR("Failed to decode dat2 model %d\n", task->model_id);
        PT_EXIT(&task->pt);
    }

    if( ToriTelemetry_DebugEnv("TORIRS_MODEL_FMT_DEBUG") )
        TORIRS_LOG("model_fmt: id=%d format_version=%d verts=%d\n",
            task->model_id,
            rscache_model->format_version,
            rscache_model->vertex_count);

    /*
     * The decode is consumed here and nothing else reads it: the client works
     * off the ToriRS_Model, and the buildcache's raw model store has no reader
     * in the client (only the offline tools fill and read it). Stashing the
     * decode there kept every model the session ever loaded until shutdown --
     * and a model reloaded after the derived cache evicted it overwrote the
     * entry, leaking the previous copy on top. The conversion steals the
     * vertex arrays out of the decode, so the free below releases the rest.
     */
    torirs_model = ToriRS_ModelFromRSCache(rscache_model);
    RSCache_ModelFree(rscache_model);
    rscache_model = NULL;
    CacheProvider_ModelAdd(&task->bc->base, task->model_id, torirs_model);

    PT_END(&task->pt);
}

static void
Task_Dat2ModelLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ModelLoad_VTable = {
    .run = Task_Dat2ModelLoad_Run,
    .free = Task_Dat2ModelLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2ModelLoad(
    struct CacheProvider* provider,
    int model_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2ModelLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_ModelHas(provider, model_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ModelLoad_VTable;
    strcpy(task->task.name, "Dat2ModelLoad");
    task->bc = dat2_buildcache;
    task->model_id = model_id;
    PT_INIT(&task->pt);
    return &task->task;
}
