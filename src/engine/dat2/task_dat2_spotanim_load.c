#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "engine/torirs_spotanimtype_from_rscache.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2SpotanimLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int spotanim_id;
    /* Borrowed from the buildcache's split-group LRU — never freed here. */
    struct Dat2Group const* group;
};

/* Decode a single spotanim id out of the config group and hand the converted
 * type to the provider. Unlike the npc/obj path there is no dat2 buildcache
 * spotanim store: the provider caches the ToriRS type and
 * CacheProvider_SpotanimtypeHas gates re-loads, so the raw config is transient.
 * The split group is held by the buildcache LRU, so a burst of spotanims (a
 * fight spawning projectiles) splits the group once rather than per id. */
static enum ToriRS_TaskStep
Task_Dat2SpotanimLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SpotanimLoad* task = (struct Task_Dat2SpotanimLoad*)task_base;
    struct RSCache_Dat2ConfigSpotanim* rscache_spotanim = NULL;
    struct ToriRS_Spotanimtype* torirs_spotanim = NULL;
    int pos;

    PT_BEGIN(&task->pt);

    DAT2_GROUP_AWAIT(
        &task->task, &task->pt, io, task->bc, RSCACHE_DAT2_TABLE_CONFIGS,
        RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, task->group);

    if( !task->group )
    {
        TORIRS_ERR("Failed to decode dat2 spotanim config group for %d\n", task->spotanim_id);
        PT_EXIT(&task->pt);
    }

    pos = Dat2Group_IndexOf(task->group, task->spotanim_id);
    if( pos >= 0 )
    {
        rscache_spotanim = RSCache_Dat2ConfigSpotanimNewDecode(
            task->group->revision,
            Dat2Group_Member(task->group, pos),
            Dat2Group_MemberSize(task->group, pos));
    }

    if( rscache_spotanim )
    {
        torirs_spotanim =
            ToriRS_SpotanimtypeFromRSCacheDat2(task->spotanim_id, rscache_spotanim);
        RSCache_Dat2ConfigSpotanimFree(rscache_spotanim);
    }

    if( !torirs_spotanim )
    {
        TORIRS_ERR("Failed to load dat2 spotanim %d\n", task->spotanim_id);
        PT_EXIT(&task->pt);
    }

    CacheProvider_SpotanimtypeAdd(&task->bc->base, task->spotanim_id, torirs_spotanim);

    PT_END(&task->pt);
}

static void
Task_Dat2SpotanimLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SpotanimLoad_VTable = {
    .step = Task_Dat2SpotanimLoad_Step,
    .free = Task_Dat2SpotanimLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SpotanimLoad(
    struct CacheProvider* provider,
    int spotanim_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2SpotanimLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_SpotanimtypeHas(provider, spotanim_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SpotanimLoad_VTable;
    strcpy(task->task.name, "Dat2SpotanimLoad");
    task->bc = dat2_buildcache;
    task->spotanim_id = spotanim_id;
    PT_INIT(&task->pt);
    return &task->task;
}
