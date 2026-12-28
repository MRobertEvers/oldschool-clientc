#include "engine/dat2/dat2_group_await.h"
#include "engine/store_read.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct Task_Dat2GroupLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int table;
    int group;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat2GroupLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2GroupLoad* const task = (struct Task_Dat2GroupLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&task->pt);
    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read, CoopArchiveBytes_Key(task->table, task->group));
    archive = StoreRead_KeepDat2(&task->read);
    if( archive )
        (void)Dat2GroupCache_Put(task->bc->group_cache, task->table, task->group, archive);
    RSCache_Dat2DiskArchiveFree(archive);
    PT_END(&task->pt);
}

static void
Task_Dat2GroupLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2GroupLoad_VTable = {
    .step = Task_Dat2GroupLoad_Step,
    .free = Task_Dat2GroupLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2GroupLoad(
    struct Dat2BuildCache* bc,
    int table,
    int group)
{
    struct Task_Dat2GroupLoad* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(bc);
    task->task.vtable = &Task_Dat2GroupLoad_VTable;
    strcpy(task->task.name, "Dat2GroupLoad");
    task->bc = bc;
    task->table = table;
    task->group = group;
    PT_INIT(&task->pt);
    return &task->task;
}
