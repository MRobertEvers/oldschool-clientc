#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "engine/torirs_struct_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2StructLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int struct_id;
    int group_id;
    /* Borrowed from the buildcache's split-group LRU — never freed here. */
    struct Dat2Group const* group;
};

static enum ToriRS_TaskStep
Task_Dat2StructLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2StructLoad* task = (struct Task_Dat2StructLoad*)task_base;
    struct RSCache_Dat2ConfigStruct entry = { 0 };
    struct ToriRS_Struct* torirs = NULL;
    int pos;

    PT_BEGIN(&task->pt);

    /* Which config group holds structs is era-dependent — OldSchool 34, RS2 26 —
     * so the profile answers it (RSCache_RecordAddressFor). */
    task->group_id = RSCache_RecordAddressFor(
                         CacheProvider_Profile(&task->bc->base), RSCACHE_TYPE_STRUCT)
                         .group;
    if( task->group_id < 0 )
        task->group_id = RSCACHE_DAT2_CONFIG_KIND_STRUCT;

    DAT2_GROUP_AWAIT(
        &task->task, &task->pt, io, task->bc, RSCACHE_DAT2_TABLE_CONFIGS,
        task->group_id, task->group);

    if( !task->group )
    {
        TORIRS_ERR("Failed to decode dat2 struct config group for struct %d\n", task->struct_id);
        PT_EXIT(&task->pt);
    }

    pos = Dat2Group_IndexOf(task->group, task->struct_id);
    if( pos < 0 )
    {
        TORIRS_ERR("Failed to find dat2 struct %d in config group\n", task->struct_id);
        PT_EXIT(&task->pt);
    }

    entry.id = task->struct_id;
    RSCache_Dat2ConfigStructDecodeInplace(
        &entry, Dat2Group_Member(task->group, pos), Dat2Group_MemberSize(task->group, pos));

    torirs = ToriRS_StructFromRSCacheDat2(task->struct_id, &entry);
    if( !torirs )
    {
        RSCache_Dat2ConfigStructFreeInplace(&entry);
        TORIRS_ERR("Failed to convert dat2 struct %d\n", task->struct_id);
        PT_EXIT(&task->pt);
    }

    CacheProvider_StructAdd(&task->bc->base, task->struct_id, torirs);

    PT_END(&task->pt);
}

static void
Task_Dat2StructLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2StructLoad_VTable = {
    .step = Task_Dat2StructLoad_Step,
    .free = Task_Dat2StructLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2StructLoad(
    struct CacheProvider* provider,
    int struct_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2StructLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_StructHas(provider, struct_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2StructLoad_VTable;
    strcpy(task->task.name, "Dat2StructLoad");
    task->bc = dat2_buildcache;
    task->struct_id = struct_id;
    PT_INIT(&task->pt);
    return &task->task;
}
