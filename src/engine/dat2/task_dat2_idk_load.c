#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"
#include "engine/torirs_idk_from_rscache.h"

#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2IdkLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int idk_id;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat2IdkLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2IdkLoad* task = (struct Task_Dat2IdkLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_Dat2ConfigIdk* rscache_idk = NULL;
    struct ToriRS_Idk* torirs_idk = NULL;

    PT_BEGIN(&task->pt);

    /* The whole group decodes on first touch; later tasks skip the archive
     * load entirely instead of re-decompressing it per id. */
    if( !task->bc->identkits_whole && !dat2_buildcache_identkit_get(task->bc, task->idk_id) )
    {
        TASK_AWAIT_STORE(
            task,
            &task->bc->base,
            &task->read,
            TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT));
        archive = StoreRead_KeepDat2(&task->read);
        if( !archive )
        {
            TORIRS_ERR("Failed to decode dat2 identkit config group for idk %d\n", task->idk_id);
            PT_EXIT(&task->pt);
        }

        dat2_buildcache_identkits_init_from_archive(task->bc, archive, NULL, 0);
        RSCache_Dat2DiskArchiveFree(archive);
    }

    rscache_idk = dat2_buildcache_identkit_get(task->bc, task->idk_id);
    if( !rscache_idk )
    {
        /* Absent from the cache. Said once per kit: whoever asks keeps
         * asking (a player wearing it is composed again every time its
         * appearance is), and the answer does not change. */
        static uint8_t said[4096 / 8];

        if( task->idk_id < 0 || task->idk_id >= 4096 ||
            !(said[task->idk_id >> 3] & (1u << (task->idk_id & 7))) )
        {
            if( task->idk_id >= 0 && task->idk_id < 4096 )
                said[task->idk_id >> 3] |= (uint8_t)(1u << (task->idk_id & 7));
            TORIRS_ERR("Failed to load dat2 idk %d: the cache's identkit group has no such kit\n",
                       task->idk_id);
        }
        PT_EXIT(&task->pt);
    }

    torirs_idk = ToriRS_IdkFromRSCacheDat2(task->idk_id, rscache_idk);
    if( !torirs_idk )
    {
        TORIRS_ERR("Failed to convert dat2 idk %d\n", task->idk_id);
        PT_EXIT(&task->pt);
    }

    CacheProvider_IdkAdd(&task->bc->base, task->idk_id, torirs_idk);

    PT_END(&task->pt);
}

static void
Task_Dat2IdkLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2IdkLoad_VTable = {
    .step = Task_Dat2IdkLoad_Step,
    .free = Task_Dat2IdkLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2IdkLoad(
    struct CacheProvider* provider,
    int idk_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2IdkLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_IdkHas(provider, idk_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2IdkLoad_VTable;
    strcpy(task->task.name, "Dat2IdkLoad");
    task->bc = dat2_buildcache;
    task->idk_id = idk_id;
    PT_INIT(&task->pt);
    return &task->task;
}

/* --- The whole kit table: what a scan of it waits for (ASSET_CONFIG_IDK_TABLE).
 * The identkit group is one archive, decoded whole on first touch; every kit
 * from 0 up to the first id it does not hold is converted and added here, in
 * one task, rather than by one awaited Task_Dat2IdkLoad per kit -- a chain as
 * long as the table, one link per pump of the queue that waits on it. --- */

struct Task_Dat2IdkTableLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat2IdkTableLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2IdkTableLoad* task = (struct Task_Dat2IdkTableLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    PT_BEGIN(&task->pt);

    if( !task->bc->identkits_whole )
    {
        TASK_AWAIT_STORE(
            task,
            &task->bc->base,
            &task->read,
            TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT));
        archive = StoreRead_KeepDat2(&task->read);
        if( !archive )
        {
            TORIRS_ERR("Failed to decode dat2 identkit config group for the kit table\n");
            PT_EXIT(&task->pt);
        }

        dat2_buildcache_identkits_init_from_archive(task->bc, archive, NULL, 0);
        RSCache_Dat2DiskArchiveFree(archive);
    }

    for( int id = 0;; id++ )
    {
        struct RSCache_Dat2ConfigIdk* rscache_idk;
        struct ToriRS_Idk* torirs_idk;

        if( CacheProvider_IdkHas(&task->bc->base, id) )
            continue;
        rscache_idk = dat2_buildcache_identkit_get(task->bc, id);
        if( !rscache_idk )
            break;
        torirs_idk = ToriRS_IdkFromRSCacheDat2(id, rscache_idk);
        if( !torirs_idk )
        {
            TORIRS_ERR("Failed to convert dat2 idk %d\n", id);
            break;
        }
        CacheProvider_IdkAdd(&task->bc->base, id, torirs_idk);
    }
    task->bc->base.idk_table_loaded = true;

    PT_END(&task->pt);
}

static void
Task_Dat2IdkTableLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2IdkTableLoad_VTable = {
    .step = Task_Dat2IdkTableLoad_Step,
    .free = Task_Dat2IdkTableLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2IdkTableLoad(struct CacheProvider* provider)
{
    struct Task_Dat2IdkTableLoad* task;

    assert(provider);
    if( provider->idk_table_loaded )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2IdkTableLoad_VTable;
    strcpy(task->task.name, "Dat2IdkTableLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    PT_INIT(&task->pt);
    return &task->task;
}
