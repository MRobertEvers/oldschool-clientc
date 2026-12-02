/*
 * The login's config groups, split into the provider's parsed-group cache
 * ahead of the login (CreateTask_Dat2ConfigWarm, dat2_tasks.h).
 *
 * WHY (logs/taskq/worker_archive_decode/NOTES.md, step 1): every login of an
 * OSRS cache reads the same four config groups -- loc, npc, obj, seq, 2.0 MB
 * stored, 9.2 MB decoded -- and their decompression was 119-128 ms of the
 * login's three long frames, one indivisible bzip2 pass of 21-43 ms each,
 * half of it under the blocking login world build (the main queue draining
 * on it). Read here, by a DETACHED task during the title screen, the reads
 * are ones the main queue is not draining on, so the executor decompresses
 * them on the platform's worker thread (platform/platform_worker_decode.h),
 * and the login's record loads find the groups split (DAT2_GROUP_AWAIT: the
 * cache first) and read nothing.
 *
 * WHAT IT HOLDS: nothing of its own. The groups go where every record load
 * puts them, the parsed-group cache, within its byte budget (24 MB; it holds
 * all twelve config groups, ~13 MB, from the login on anyway). A miss -- the
 * login came first, an eviction -- is the load's own read, as before.
 *
 * Each group is split a step at a time with the slice asked in between, as
 * the loc load does (Dat2GroupCache_SplitOffer / SplitStep): one split per
 * group is in flight whoever started it, so a login that arrives mid-split
 * steps the same one.
 */
#include "engine/dat2/dat2_tasks.h"

#include "asyncio.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

#define CONFIG_WARM_MAX 4

struct Task_Dat2ConfigWarm
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int table[CONFIG_WARM_MAX];
    int group[CONFIG_WARM_MAX];
    int count;
    int at;
    struct Dat2Group const* split;
};

static int
Task_Dat2ConfigWarm_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ConfigWarm* self = (struct Task_Dat2ConfigWarm*)task_base;
    struct Dat2GroupCache* cache = self->bc->group_cache;

    PT_BEGIN(&self->pt);
    for( self->at = 0; self->at < self->count; self->at++ )
    {
        self->split = Dat2GroupCache_Get(cache, self->table[self->at], self->group[self->at]);
        while( !self->split )
        {
            if( !Dat2GroupCache_Splitting(cache, self->table[self->at], self->group[self->at]) )
            {
                ToriRS_IO_QueueCache(io, 0, 0, self->table[self->at], self->group[self->at], TORIRS_IO_CACHE_DAT2);
                PT_YIELD(&self->pt);
                {
                    struct RSCache_Dat2DiskArchive* archive = Dat2Group_TakeArchive(io, 0);

                    /* Not to be had now (the store does not hold it): the
                     * login's own load reads it. */
                    if( !archive )
                        break;
                    Dat2GroupCache_SplitOffer(cache, self->table[self->at], self->group[self->at], archive);
                }
            }
            self->split = Dat2GroupCache_SplitStep(cache, self->table[self->at], self->group[self->at]);
            if( self->split )
                break;
            if( !Dat2GroupCache_Splitting(cache, self->table[self->at], self->group[self->at]) &&
                !Dat2GroupCache_Get(cache, self->table[self->at], self->group[self->at]) )
                break;
            TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);
        }
    }
    PT_END(&self->pt);
}

static void
Task_Dat2ConfigWarm_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ConfigWarm_VTable = {
    .run = Task_Dat2ConfigWarm_Run,
    .free = Task_Dat2ConfigWarm_Free,
};

struct ToriRS_Task*
CreateTask_Dat2ConfigWarm(struct CacheProvider* provider)
{
    /* The four the login reads, in the order it reads them. */
    static struct
    {
        enum RSCache_Type type;
        int kind;
    } const k_login[CONFIG_WARM_MAX] = {
        { RSCACHE_TYPE_LOC, RSCACHE_DAT2_CONFIG_KIND_LOCS },
        { RSCACHE_TYPE_SEQUENCE, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE },
        { RSCACHE_TYPE_NPC, RSCACHE_DAT2_CONFIG_KIND_NPC },
        { RSCACHE_TYPE_OBJ, RSCACHE_DAT2_CONFIG_KIND_OBJECT },
    };
    struct Task_Dat2ConfigWarm* task;

    assert(provider);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ConfigWarm_VTable;
    strcpy(task->task.name, "Dat2ConfigWarm");
    task->bc = (struct Dat2BuildCache*)provider;
    for( int i = 0; i < CONFIG_WARM_MAX; i++ )
    {
        struct RSCache_RecordAddress addr = RSCache_RecordAddressFor(CacheProvider_Profile(provider), k_login[i].type);

        /* Only a whole-group layout (OSRS): a sharded one (RS2) has no one
         * group the login reads. */
        if( addr.group_shift )
            continue;
        task->table[task->count] = RSCACHE_DAT2_TABLE_CONFIGS;
        task->group[task->count] = k_login[i].kind;
        task->count++;
    }
    PT_INIT(&task->pt);
    return &task->task;
}
