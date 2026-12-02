/*
 * Make the tables a client script reaches into synchronously resident, under
 * the loading bar: the clientscripts, the interfaces and the font metrics
 * (dat2_resident.h).
 *
 * The reference loads both whole before it says "Loaded interfaces" (deob
 * Statics.java 38779-38783: archive 3 and archive 12 among the five it waits
 * on), and from then on decodes a script (Statics.method6974) or an interface
 * group (class340.method7901) from those bytes the first time it is named.
 * This is the boot step that gives this client the same bytes; the decodes
 * are the provider's ClientScriptDecode and ComponentPackDecode.
 *
 * Per table: its reference table (opened here when the profile's preload did
 * not), then waves of RESIDENT_WAVE groups, all in flight at once (siblings
 * on the parallel queue): each a PREFETCH of the wave's ids, so a lane whose
 * groups live on a server (the browser; a desktop with a JS5 backing) has
 * them in its executor's store, then a GATHER of the same range, which hands
 * the raw containers over. On a desktop reading its own disk the PREFETCH is answered
 * without a read and the GATHER reads the disk. Runs on every platform and
 * every dat2 profile, whether or not the profile lists the table: a script
 * that cannot find its callee is an error, not a wait.
 */
#include "engine/dat2/dat2_tasks.h"

#include "asyncio.h"
#include "boot_telemetry.h"
#include "cache/rscache_io.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_resident.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    RESIDENT_WAVE = 512,
};

/* The tables made resident, in the order they are filled. */
static enum RSCache_Dat2Table const k_resident_tables[] = {
    RSCACHE_DAT2_TABLE_INTERFACES,
    RSCACHE_DAT2_TABLE_CLIENTSCRIPT,
    /* The font metrics (archive 13, 21 small groups): what parawidth and
     * paraheight measure text with, as the reference holds them from the
     * same boot step (Statics.java 38783). */
    RSCACHE_DAT2_TABLE_FONTS,
};
#define RESIDENT_TABLE_COUNT ((int)(sizeof(k_resident_tables) / sizeof(k_resident_tables[0])))

/*
 * One wave: a PREFETCH of up to RESIDENT_WAVE of the table's ids (so a lane
 * whose groups live on a server has them in its executor's store), then a
 * GATHER of the same range, filed into the resident table. A sibling of the
 * load task, so every wave of both tables is on the wire at once: on a slow
 * read (the browser, TORIRS_IO_DEFER_FRAMES) the fill costs one read's
 * latency, not one per wave.
 */
struct Task_Dat2ResidentWave
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2ResidentTable* resident;
    enum RSCache_Dat2Table table_id;
    /* The ids are the reference table's, which outlives this task. */
    int* ids;
    int count;
};

static int
Task_Dat2ResidentWave_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ResidentWave* task = (struct Task_Dat2ResidentWave*)task_base;
    int const first = task->ids[0];
    int const last = task->ids[task->count - 1];

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueCachePrefetch(io, 0, 0, task->table_id, TORIRS_IO_CACHE_DAT2, task->ids, task->count);
    PT_YIELD(&task->pt);
    ToriRS_IO_ClearItem(ToriRS_IO_TaskSlot(io, 0));

    ToriRS_IO_QueueCacheGather(io, 0, 0, task->table_id, TORIRS_IO_CACHE_DAT2, first, last - first + 1);
    PT_YIELD(&task->pt);
    {
        struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, 0);
        if( item->error_code == 0 && item->data )
            (void)Dat2Resident_AddGather(task->resident, first, item->data, item->data_size);
        else
            TORIRS_ERR(
                "resident: table %d groups %d..%d did not arrive\n", (int)task->table_id, first, last);
        ToriRS_IO_ClearItem(item);
    }

    PT_END(&task->pt);
}

static void
Task_Dat2ResidentWave_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ResidentWave_VTable = {
    .run = Task_Dat2ResidentWave_Run,
    .free = Task_Dat2ResidentWave_Free,
};

static struct ToriRS_Task*
CreateTask_Dat2ResidentWave(
    struct Dat2ResidentTable* resident,
    enum RSCache_Dat2Table table_id,
    int* ids,
    int count)
{
    struct Task_Dat2ResidentWave* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(resident);
    assert(ids);
    assert(count > 0);
    task->task.vtable = &Task_Dat2ResidentWave_VTable;
    strcpy(task->task.name, "Dat2ResidentWave");
    task->resident = resident;
    task->table_id = table_id;
    task->ids = ids;
    task->count = count;
    PT_INIT(&task->pt);
    return &task->task;
}

struct Task_Dat2ResidentLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    /* All of these outlive the protothread's yields. */
    int at;
    enum RSCache_Dat2Table table_id;
    struct RSCache_ReferenceTable const* ref;
    int wave_at;
    /* The waves in flight. */
    int join;
};

static int
Task_Dat2ResidentLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ResidentLoad* task = (struct Task_Dat2ResidentLoad*)task_base;

    PT_BEGIN(&task->pt);

    ToriRS_BootTelemetry_Mark("resident:start");
    /* Each table's reference table, where the profile's preload did not open
     * it. One at a time: there are two, and each is one small read. */
    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT; task->at++ )
    {
        task->table_id = k_resident_tables[task->at];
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

    /* Every wave of both tables, side by side. */
    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT; task->at++ )
    {
        struct Dat2ResidentTable* resident;

        task->table_id = k_resident_tables[task->at];
        if( task->bc->resident[task->table_id] && task->bc->resident[task->table_id]->filled )
            continue;
        task->ref = dat2_buildcache_reference_table_get(task->bc, task->table_id);
        if( !task->ref )
        {
            /* A cache without the table: nothing a script can reach there. */
            TORIRS_ERR("resident: no reference table for table %d\n", (int)task->table_id);
            continue;
        }
        if( !task->bc->resident[task->table_id] )
            task->bc->resident[task->table_id] =
                Dat2Resident_New((int)task->table_id, task->ref->archive_count);
        resident = task->bc->resident[task->table_id];
        for( task->wave_at = 0; task->wave_at < task->ref->id_count; task->wave_at += RESIDENT_WAVE )
        {
            int n = task->ref->id_count - task->wave_at;
            if( n > RESIDENT_WAVE )
                n = RESIDENT_WAVE;
            (void)Task_Spawn(
                &task->task,
                CreateTask_Dat2ResidentWave(resident, task->table_id, task->ref->ids + task->wave_at, n),
                &task->join);
        }
    }
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->join);

    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT; task->at++ )
    {
        struct Dat2ResidentTable* resident = task->bc->resident[k_resident_tables[task->at]];
        struct RSCache_ReferenceTable const* ref =
            dat2_buildcache_reference_table_get(task->bc, k_resident_tables[task->at]);
        if( !resident || resident->filled )
            continue;
        resident->filled = true;
        fprintf(
            stderr,
            "resident: table %d held, %d of %d groups, %zu bytes\n",
            (int)k_resident_tables[task->at],
            resident->held_groups,
            ref ? ref->id_count : -1,
            Dat2Resident_Bytes(resident));
    }
    /* The wall time is the boot report's (TORIRS_BOOT_STATS=1; the page's
     * telemetry): the gap from resident:start. Not printed here, so a run's
     * log stays the same run to run. */
    ToriRS_BootTelemetry_Mark("resident:filled");

    PT_END(&task->pt);
}

static void
Task_Dat2ResidentLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ResidentLoad_VTable = {
    .run = Task_Dat2ResidentLoad_Run,
    .free = Task_Dat2ResidentLoad_Free,
};

/*
 * A live reload rebuilt a resident group (CACHE_INVALIDATE: the provider's
 * InvalidateArchive). Its old bytes are forgotten at once, so nothing decodes
 * the old group from here on, and one wave of one group gathers the new
 * ones. Until it lands a script that names the group finds it absent; the
 * server's open of it reads the disk as always. Detached: nobody waits.
 */
void
Dat2Resident_Refresh(
    struct CacheProvider* provider,
    int table_id,
    int group)
{
    struct Dat2BuildCache* bc = (struct Dat2BuildCache*)provider;
    struct Dat2ResidentTable* resident;
    int* id;

    assert(provider);
    assert(table_id >= 0);
    assert(table_id < RSCACHE_DAT2_TABLE_COUNT);
    resident = bc->resident[table_id];
    if( !resident || group < 0 || group >= resident->id_count )
        return;
    Dat2Resident_Forget(resident, group);
    /* The wave lends an id array for its prefetch; one int that lives as
     * long as the table does (the last refresh of a group wins). */
    if( !bc->resident_refresh_ids )
    {
        bc->resident_refresh_ids = ToriMem_Calloc(ToriMem_Assets(), (size_t)resident->id_count + 1, sizeof(int));
        assert(bc->resident_refresh_ids);
        bc->resident_refresh_count = resident->id_count + 1;
    }
    assert(group < bc->resident_refresh_count);
    id = &bc->resident_refresh_ids[group];
    *id = group;
    ToriRS_TaskQueue_Add(
        CacheProvider_AssetLoadQueue(provider),
        CreateTask_Dat2ResidentWave(resident, (enum RSCache_Dat2Table)table_id, id, 1));
}

struct ToriRS_Task*
CreateTask_Dat2ResidentLoad(struct CacheProvider* provider)
{
    struct Dat2BuildCache* bc = (struct Dat2BuildCache*)provider;
    struct Task_Dat2ResidentLoad* task;
    bool wanted = false;

    assert(provider);
    for( int i = 0; i < RESIDENT_TABLE_COUNT; i++ )
    {
        struct Dat2ResidentTable const* t = bc->resident[k_resident_tables[i]];
        if( !t || !t->filled )
            wanted = true;
    }
    if( !wanted )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ResidentLoad_VTable;
    strcpy(task->task.name, "Dat2ResidentLoad");
    task->bc = bc;
    PT_INIT(&task->pt);
    return &task->task;
}
