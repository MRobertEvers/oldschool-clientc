#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * One group, fetched and dropped. See CreateTask_Dat2GroupTouch.
 *
 * Why a task at all, rather than the preload task queueing the items itself:
 * the queue's contract is that a task's items are complete when it resumes,
 * and a fan-out of thousands has to be waited on as a set. Siblings joined
 * with PT_TASK_JOIN are how every other fan-out in this tree does that
 * (task_uibuilder_assets_load.c, app_world_spawn.c), so this is the same shape
 * with the smallest possible body.
 */
struct Task_Dat2GroupTouch
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int table_id;
    int group_id;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat2GroupTouch_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2GroupTouch* task = (struct Task_Dat2GroupTouch*)task_base;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&task->pt);

    STORE_READ(&task->task, &task->pt, io, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(task->table_id, task->group_id));
    /* A group the cache does not hold decodes to NULL, which is not an error
     * here: the reference table listed it and the server has no reply for
     * "no such group", so the producer answered with nothing. Nothing to keep
     * either way. */
    archive = StoreRead_KeepDat2(&task->read);
    if( archive )
        RSCache_Dat2DiskArchiveFree(archive);

    PT_END(&task->pt);
}

static void
Task_Dat2GroupTouch_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2GroupTouch_VTable = {
    .step = Task_Dat2GroupTouch_Step,
    .free = Task_Dat2GroupTouch_Free,
};

struct ToriRS_Task*
CreateTask_Dat2GroupTouch(
    struct CacheProvider* provider,
    int table_id,
    int group_id)
{
    struct Task_Dat2GroupTouch* task;

    assert(provider);
    assert(table_id >= 0);
    assert(group_id >= 0);

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2GroupTouch_VTable;
    strcpy(task->task.name, "Dat2GroupTouch");
    task->bc = (struct Dat2BuildCache*)provider;
    task->table_id = table_id;
    task->group_id = group_id;
    PT_INIT(&task->pt);
    return &task->task;
}
