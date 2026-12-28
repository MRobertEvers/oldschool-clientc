/*
 * One of the login's config groups, split into the provider's parsed-group
 * cache during the boot (CreateTask_Dat2ConfigWarm, dat2_tasks.h).
 *
 * WHY (logs/taskq/worker_archive_decode/NOTES.md, step 1): every login of an
 * OSRS cache reads the same four config groups -- loc, seq, npc, obj, 2.0 MB
 * stored, 9.2 MB decoded -- and their decompression was 119-128 ms of the
 * login's three long frames, one indivisible bzip2 pass of 21-43 ms each,
 * half of it under the blocking login world build. The boot awaits them
 * behind its loading bar instead (Task_AppBoot, the "Loading config" step),
 * one group at a time with a frame between, so the title screen appearing
 * means they are split; the login's record loads find them through
 * DAT2_GROUP_AWAIT (the cache first) and read nothing.
 *
 * WHERE THE DECOMPRESSION RUNS: the read opts into the worker thread's
 * latency (IOItem_Cache::off_thread_ok): with a worker thread up and the run
 * not frame-locked the executor decompresses it there (the bar keeps
 * drawing); with none it is decompressed inline in the executor, as any read.
 *
 * WHAT IT HOLDS: nothing of its own. The group goes where every record load
 * puts it, the parsed-group cache, within its byte budget (24 MB; it holds
 * all twelve config groups, ~13 MB, from the login on anyway). A miss -- an
 * eviction -- is the load's own read, as before.
 *
 * The split is a step at a time with the slice asked in between, as the loc
 * load's (Dat2GroupCache_SplitOffer / SplitStep): one split per group is in
 * flight whoever started it. On the parallel queue, which has no slice, it
 * ends in the step it starts.
 */
#include "engine/dat2/dat2_tasks.h"

#include "asyncio.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct Task_Dat2ConfigWarm
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int table;
    int group;
    struct Dat2Group const* split;
};

static struct RSCache_Dat2DiskArchive*
take_archive(struct ToriRS_IOBatch* io)
{
    struct ToriRS_IOItem* const item = ToriRS_IO_TaskSlot(io, 0);
    struct RSCache_Dat2DiskArchive* const archive = item->data;

    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    return archive;
}

static enum ToriRS_TaskStep
Task_Dat2ConfigWarm_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ConfigWarm* self = (struct Task_Dat2ConfigWarm*)task_base;
    struct Dat2GroupCache* cache = self->bc->group_cache;

    PT_BEGIN(&self->pt);
    self->split = Dat2GroupCache_Get(cache, self->table, self->group);
    while( !self->split )
    {
        TASK_YIELD_BEFORE(&self->task, &self->pt, io, LEDGER_CONFIG, 1);
        if( !Dat2GroupCache_Splitting(cache, self->table, self->group) )
        {
            ToriRS_IO_QueueCache(io, 0, 0, self->table, self->group, TORIRS_IO_CACHE_DAT2);
            /* Behind the loading bar: the worker thread's latency is fine. */
            ToriRS_IO_TaskSlot(io, 0)->u.cache.off_thread_ok = 1;
            PT_TASK_AWAIT_READ();
            {
                struct RSCache_Dat2DiskArchive* archive = take_archive(io);

                /* Not to be had (the store cannot serve it now): the login's
                 * own load reads it. */
                if( !archive )
                    break;
                Dat2GroupCache_SplitOffer(cache, self->table, self->group, archive);
            }
        }
        self->split = Dat2GroupCache_SplitStep(cache, self->table, self->group);
        if( self->split )
            break;
        if( !Dat2GroupCache_Splitting(cache, self->table, self->group) &&
            !Dat2GroupCache_Get(cache, self->table, self->group) )
            break;
    }
    PT_END(&self->pt);
}

static void
Task_Dat2ConfigWarm_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ConfigWarm_VTable = {
    .step = Task_Dat2ConfigWarm_Step,
    .free = Task_Dat2ConfigWarm_Free,
};

/* The four the login reads, in the order it reads them. */
static struct
{
    enum RSCache_Type type;
    int kind;
} const k_login_groups[DAT2_CONFIG_WARM_GROUPS] = {
    { RSCACHE_TYPE_LOC, RSCACHE_DAT2_CONFIG_KIND_LOCS },
    { RSCACHE_TYPE_SEQUENCE, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE },
    { RSCACHE_TYPE_NPC, RSCACHE_DAT2_CONFIG_KIND_NPC },
    { RSCACHE_TYPE_OBJ, RSCACHE_DAT2_CONFIG_KIND_OBJECT },
};

int
Dat2_ConfigWarmIsResident(
    struct CacheProvider* provider,
    int which)
{
    struct RSCache_RecordAddress addr;

    assert(provider);
    assert(which >= 0);
    assert(which < DAT2_CONFIG_WARM_GROUPS);
    addr = RSCache_RecordAddressFor(CacheProvider_Profile(provider), k_login_groups[which].type);
    if( addr.group_shift )
        return 0;
    return Dat2GroupCache_Get(
               ((struct Dat2BuildCache*)provider)->group_cache, RSCACHE_DAT2_TABLE_CONFIGS, k_login_groups[which].kind) !=
           NULL;
}

struct ToriRS_Task*
CreateTask_Dat2ConfigWarm(
    struct CacheProvider* provider,
    int which)
{
    struct Task_Dat2ConfigWarm* task;
    struct RSCache_RecordAddress addr;

    assert(provider);
    assert(which >= 0);
    assert(which < DAT2_CONFIG_WARM_GROUPS);
    /* Only a whole-group layout (OSRS): a sharded one (RS2) has no one group
     * the login reads. */
    addr = RSCache_RecordAddressFor(CacheProvider_Profile(provider), k_login_groups[which].type);
    if( addr.group_shift )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ConfigWarm_VTable;
    strcpy(task->task.name, "Dat2ConfigWarm");
    task->bc = (struct Dat2BuildCache*)provider;
    task->table = RSCACHE_DAT2_TABLE_CONFIGS;
    task->group = k_login_groups[which].kind;
    PT_INIT(&task->pt);
    return &task->task;
}
