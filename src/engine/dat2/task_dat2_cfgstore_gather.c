/*
 * The containers the CS2 config store is built from (cfgstore/cfgstore.h),
 * handed to the client under the loading bar, on every platform.
 *
 * The reference has the config archive (2) and the db table index (21)
 * resident before it leaves "Loading config" (deob Statics.java 38485-38486)
 * and answers every value a script reads from them synchronously. This
 * client keeps a dense store of exactly those answers instead
 * (logs/taskq/cs2_store/DESIGN.md); this task brings it the bytes to build
 * from: the config groups CfgStore_ConfigGroups names and every group of
 * table 21, each a PREFETCH (so a lane whose groups live on a server has them
 * in its executor's store) then a GATHER that hands the raw containers over,
 * all on the wire at once (siblings on the parallel queue), as the resident
 * fill does (task_dat2_resident_load.c).
 *
 * The config groups are gathered with `keep` (ToriRS_IO_QueueCacheGatherKeep):
 * the decoded config tables still read them through the executor after this,
 * so the browser's store must not give them up. The db index is the store's
 * alone. Nothing gathered is kept after the build: the caller frees the
 * containers once CfgStore_StagedFinish has the store.
 */
#include "engine/dat2/dat2_tasks.h"

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "cfgstore/cfgstore_disk.h"
#include "engine/dat2/dat2_buildcache.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    CFGSTORE_GATHER_WAVE = 512,
    /* Waves: one per config group, and the db index's in RESIDENT-sized runs. */
    CFGSTORE_GATHER_WAVES_MAX = 64,
};

/*
 * The cache cannot give the store what it is built from: stop, in every build.
 *
 * Not an assert. An assert is compiled out of a release build, and the code
 * after it carried on with nothing: a cold browser boot with its JS5 server
 * not answering reached here with no config reference table, sized the store
 * from garbage and died three steps later as "torimem: FATAL: calloc size
 * overflows", naming nothing (2026-12-01). A server that is merely not up yet
 * never reaches this: in a browser its reads wait in the producer
 * (src/web/torirs_js5.js) and this task waits on them; a native client with a
 * JS5 backing does not start its boot before the metadata barrier
 * (MainExecutor_PrepareJs5Cache). What arrives here is an answer, and an
 * answer without these is a broken cache or a producer that has given up for
 * good.
 */
static void
cfgstore_gather_die(char const* fmt, ...)
{
    va_list ap;

    fputs("cfgstore: FATAL: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputs("\n", stderr);
    fflush(stderr);
    abort();
}

/* One wave's answer, kept until the parent files every wave in order (the
 * waves land in any order; the store wants its containers in a fixed one). */
struct CfgStoreGatherAnswer
{
    int table_id;
    int first;
    uint8_t* bytes;
    int size;
};

struct Task_Dat2CfgStoreWave
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CfgStoreGatherAnswer* answer;
    enum RSCache_Dat2Table table_id;
    int keep;
    /* The ids are the reference table's (or the parent's), which outlive this task. */
    int* ids;
    int count;
};

static int
Task_Dat2CfgStoreWave_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2CfgStoreWave* task = (struct Task_Dat2CfgStoreWave*)task_base;
    int const first = task->ids[0];
    int const last = task->ids[task->count - 1];

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueCachePrefetch(io, 0, 0, task->table_id, TORIRS_IO_CACHE_DAT2, task->ids, task->count);
    PT_YIELD(&task->pt);
    ToriRS_IO_ClearItem(ToriRS_IO_TaskSlot(io, 0));

    if( task->keep )
        ToriRS_IO_QueueCacheGatherKeep(io, 0, 0, task->table_id, TORIRS_IO_CACHE_DAT2, first, last - first + 1);
    else
        ToriRS_IO_QueueCacheGather(io, 0, 0, task->table_id, TORIRS_IO_CACHE_DAT2, first, last - first + 1);
    PT_YIELD(&task->pt);
    {
        struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, 0);
        /* A dead transport is the one failure the queue reports; the store
         * cannot be built without these bytes and every script reads it. */
        if( item->error_code != 0 || !item->data || item->data_size < 4 )
            cfgstore_gather_die(
                "table %d groups %d..%d did not arrive (the reference table lists them): "
                "the config store cannot be built",
                (int)task->table_id,
                first,
                last);
        task->answer->table_id = (int)task->table_id;
        task->answer->first = first;
        task->answer->size = item->data_size;
        task->answer->bytes = ToriMem_Alloc(ToriMem_Assets(), (size_t)item->data_size);
        assert(task->answer->bytes);
        memcpy(task->answer->bytes, item->data, (size_t)item->data_size);
        ToriRS_IO_ClearItem(item);
    }

    PT_END(&task->pt);
}

static void
Task_Dat2CfgStoreWave_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2CfgStoreWave_VTable = {
    .run = Task_Dat2CfgStoreWave_Run,
    .free = Task_Dat2CfgStoreWave_Free,
};

static struct ToriRS_Task*
CreateTask_Dat2CfgStoreWave(
    struct CfgStoreGatherAnswer* answer,
    enum RSCache_Dat2Table table_id,
    int keep,
    int* ids,
    int count)
{
    struct Task_Dat2CfgStoreWave* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(answer);
    assert(ids);
    assert(count > 0);
    task->task.vtable = &Task_Dat2CfgStoreWave_VTable;
    strcpy(task->task.name, "Dat2CfgStoreWave");
    task->answer = answer;
    task->table_id = table_id;
    task->keep = keep;
    task->ids = ids;
    task->count = count;
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_Dat2CfgStoreGather
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct CfgStore_Containers* out;
    int at;
    enum RSCache_Dat2Table table_id;
    /* The config group ids, lent to their waves. */
    int config_ids[16];
    int config_count;
    struct CfgStoreGatherAnswer answers[CFGSTORE_GATHER_WAVES_MAX];
    int wave_count;
    int join;
};

/* Config groups the store holds that a cache may predate: struct (34),
 * area (35), dbrow (38) and dbtable (39) arrived years into OldSchool, and
 * the launch cache (revision 1) has none of them. Their absence is an era,
 * not a broken cache, and the store builds with those groups empty. Every
 * other group the store names is in every OldSchool cache. */
static bool
cfgstore_group_may_be_absent(int group)
{
    return group == RSCACHE_DAT2_CONFIG_KIND_STRUCT || group == RSCACHE_DAT2_CONFIG_KIND_AREA ||
           group == RSCACHE_DAT2_CONFIG_KIND_DBROW || group == RSCACHE_DAT2_CONFIG_KIND_DBTABLE;
}

static enum RSCache_Dat2Table const k_cfgstore_tables[] = {
    RSCACHE_DAT2_TABLE_CONFIGS,
    RSCACHE_DAT2_TABLE_DBTABLE_INDEX,
};
#define CFGSTORE_TABLE_COUNT ((int)(sizeof(k_cfgstore_tables) / sizeof(k_cfgstore_tables[0])))

/* File one wave's answer (a uint32 count, the sizes, the containers) into
 * the containers, ids from the table's reference table. */
static void
cfgstore_gather_file(
    struct CfgStore_Containers* out,
    struct RSCache_ReferenceTable const* ref,
    struct CfgStoreGatherAnswer const* a)
{
    uint8_t const* in = a->bytes;
    uint32_t count;
    size_t at;

    assert(a->bytes);
    assert(a->size >= 4);
    memcpy(&count, in, 4);
    at = 4u + 4u * (size_t)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t size;
        int const id = a->first + (int)i;
        int ids[4096];
        int* file_ids = ids;
        int n;

        memcpy(&size, in + 4 + 4 * i, 4);
        if( size == 0 )
            continue;
        assert(at + size <= (size_t)a->size);
        assert(RSCache_ReferenceTableHasArchive(ref, id));
        n = RSCache_ReferenceTableChildCount(ref, id);
        if( n > (int)(sizeof(ids) / sizeof(ids[0])) )
        {
            file_ids = ToriMem_Alloc(ToriMem_Assets(), (size_t)n * sizeof(int));
            assert(file_ids);
        }
        for( int f = 0; f < n; f++ )
            file_ids[f] = RSCache_ReferenceTableChildId(ref, id, f);
        /* The store names its two tables by their disk ids. */
        CfgStore_ContainersAdd(
            out,
            a->table_id == RSCACHE_DAT2_TABLE_CONFIGS ? CFGSTORE_TABLE_CONFIGS : CFGSTORE_TABLE_DBINDEX,
            id,
            in + at,
            (int)size,
            n,
            file_ids);
        if( file_ids != ids )
            ToriMem_Free(ToriMem_Assets(), file_ids);
        at += size;
    }
}

static int
Task_Dat2CfgStoreGather_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2CfgStoreGather* task = (struct Task_Dat2CfgStoreGather*)task_base;

    PT_BEGIN(&task->pt);

    CacheProvider_BootMark(&task->bc->base, "cfgstore:gather");
    /* Both tables' reference tables, where the profile's preload did not
     * open them. One at a time: each is one small read. */
    for( task->at = 0; task->at < CFGSTORE_TABLE_COUNT; task->at++ )
    {
        task->table_id = k_cfgstore_tables[task->at];
        if( dat2_buildcache_reference_table_has(task->bc, task->table_id) )
            continue;
        RSCache_IO_Dat2ReferenceTableLoad(io, 0, task->table_id);
        PT_YIELD(&task->pt);
        {
            struct RSCache_ReferenceTable* table = RSCache_IO_Dat2ReferenceTableDecode(io, 0);
            if( table && !dat2_buildcache_reference_table_has(task->bc, task->table_id) )
                dat2_buildcache_reference_table_add(task->bc, task->table_id, table);
            else if( table )
                RSCache_ReferenceTableFree(table);
        }
    }

    {
        struct RSCache_ReferenceTable const* configs =
            dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_CONFIGS);
        struct RSCache_ReferenceTable const* dbindex =
            dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_DBTABLE_INDEX);
        int const* groups;
        int const ngroups = CfgStore_ConfigGroups(&groups);

        if( !configs )
            cfgstore_gather_die(
                "no reference table for table %d (configs): the cache has none, or its "
                "producer gave up for good; the config store cannot be built",
                (int)RSCACHE_DAT2_TABLE_CONFIGS);
        assert(ngroups <= (int)(sizeof(task->config_ids) / sizeof(task->config_ids[0])));
        /* Every config group in its own wave: they are not adjacent ids. */
        for( int i = 0; i < ngroups; i++ )
        {
            if( !RSCache_ReferenceTableHasArchive(configs, groups[i]) &&
                cfgstore_group_may_be_absent(groups[i]) )
            {
                TORIRS_LOG("cfgstore: this cache has no config group %d; built empty\n", groups[i]);
                continue;
            }
            if( !RSCache_ReferenceTableHasArchive(configs, groups[i]) )
                cfgstore_gather_die(
                    "the reference table for table %d (configs) has no group %d, which "
                    "the config store needs: a broken cache",
                    (int)RSCACHE_DAT2_TABLE_CONFIGS,
                    groups[i]);
            task->config_ids[i] = groups[i];
            assert(task->wave_count < CFGSTORE_GATHER_WAVES_MAX);
            (void)Task_Spawn(
                &task->task,
                CreateTask_Dat2CfgStoreWave(
                    &task->answers[task->wave_count++], RSCACHE_DAT2_TABLE_CONFIGS, 1, &task->config_ids[i], 1),
                &task->join);
        }
        task->config_count = ngroups;
        /* The db index whole; a cache before db tables has none. */
        for( int at = 0; dbindex && at < dbindex->id_count; at += CFGSTORE_GATHER_WAVE )
        {
            int n = dbindex->id_count - at;
            if( n > CFGSTORE_GATHER_WAVE )
                n = CFGSTORE_GATHER_WAVE;
            assert(task->wave_count < CFGSTORE_GATHER_WAVES_MAX);
            (void)Task_Spawn(
                &task->task,
                CreateTask_Dat2CfgStoreWave(
                    &task->answers[task->wave_count++], RSCACHE_DAT2_TABLE_DBTABLE_INDEX, 0, dbindex->ids + at, n),
                &task->join);
        }
    }
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->join);

    /* Filed in wave order: the config groups in CfgStore_ConfigGroups'
     * order, then the db index ascending. */
    {
        int cap = 0;
        for( int w = 0; w < task->wave_count; w++ )
        {
            uint32_t count;
            assert(task->answers[w].bytes);
            memcpy(&count, task->answers[w].bytes, 4);
            cap += (int)count;
        }
        CfgStore_ContainersInit(task->out, cap);
        for( int w = 0; w < task->wave_count; w++ )
        {
            struct CfgStoreGatherAnswer* a = &task->answers[w];
            cfgstore_gather_file(
                task->out, dat2_buildcache_reference_table_get(task->bc, (enum RSCache_Dat2Table)a->table_id), a);
            ToriMem_Free(ToriMem_Assets(), a->bytes);
            a->bytes = NULL;
        }
    }
    CacheProvider_BootMark(&task->bc->base, "cfgstore:gathered");

    PT_END(&task->pt);
}

static void
Task_Dat2CfgStoreGather_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2CfgStoreGather* task = (struct Task_Dat2CfgStoreGather*)task_base;

    for( int w = 0; w < task->wave_count; w++ )
        ToriMem_Free(ToriMem_Assets(), task->answers[w].bytes);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2CfgStoreGather_VTable = {
    .run = Task_Dat2CfgStoreGather_Run,
    .free = Task_Dat2CfgStoreGather_Free,
};

struct ToriRS_Task*
CreateTask_Dat2CfgStoreGather(
    struct CacheProvider* provider,
    struct CfgStore_Containers* out)
{
    struct Task_Dat2CfgStoreGather* task;

    assert(provider);
    assert(out);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2CfgStoreGather_VTable;
    strcpy(task->task.name, "Dat2CfgStoreGather");
    task->bc = (struct Dat2BuildCache*)provider;
    task->out = out;
    PT_INIT(&task->pt);
    return &task->task;
}
