/*
 * A model, of either cache container: decoded by a sealed task
 * (task/kinds/task_model_decode.h) and added to the provider. Whoever loads one
 * waits for it, and a decode is microseconds, so it is never sliced.
 */
#include "engine/task_model_load.h"

#include "task/workers/task_workers.h"
#include "task/kinds/task_model_decode.h"
#include "engine/cache_provider.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <string.h>

struct Task_ModelLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    int model_id;
    struct SealedAnswer answer;
};

static void
model_add(
    struct Task_ModelLoad const* task,
    struct TaskParcel const* part)
{
    struct ToriRS_Model* model;

    /* Two loads of one model share the decode; the first added it. */
    if( CacheProvider_ModelHas(task->provider, task->model_id) )
        return;
    model = TaskModelDecode_Open(part);
    if( ToriTelemetry_DebugEnv("TORIRS_MODEL_FMT_DEBUG") )
        TORIRS_LOG("model_fmt: id=%d format_version=%d verts=%d\n", task->model_id,
            TASK_PARCEL_READ_ROOT(part, struct TaskModelDecodeOut)->format_version, model->vertex_count);
    CacheProvider_ModelAdd(task->provider, task->model_id, model);
}

static enum ToriRS_TaskStep
Task_ModelLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_ModelLoad* const task = (struct Task_ModelLoad*)task_base;
    struct TaskParcel* part;

    PT_BEGIN(&task->pt);
    TASK_AWAIT_TASK(task,
        CreateTask_SealedNow(task->provider->task_workers, TASK_KIND_MODEL_DECODE, (uint64_t)task->model_id + 1u,
            TaskModelDecode_In(CacheProvider_Profile(task->provider), task->model_id), &task->answer));
    part = task->answer.part;
    if( part )
    {
        model_add(task, part);
        TaskParcel_Free(part);
    }
    else if( task->answer.status == TASK_NOT_RESIDENT )
        ToriRS_TaskNotResident(&task->task);
    else
        TORIRS_ERR("Failed to decode model %d\n", task->model_id);
    PT_END(&task->pt);
}

static void
Task_ModelLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_ModelLoad_VTable = {
    .step = Task_ModelLoad_Step,
    .free = Task_ModelLoad_Free,
};

struct ToriRS_Task*
CreateTask_SealedModelLoad(
    struct CacheProvider* provider,
    int model_id)
{
    struct Task_ModelLoad* task;

    assert(provider);
    assert(provider->task_workers);
    if( CacheProvider_ModelHas(provider, model_id) )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_ModelLoad_VTable;
    strcpy(task->task.name, "ModelLoad");
    task->provider = provider;
    task->model_id = model_id;
    PT_INIT(&task->pt);
    return &task->task;
}
