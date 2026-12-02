/*
 * Make the tables a client script reaches into synchronously resident, under
 * the loading bar: the clientscripts and the interfaces (dat2_resident.h).
 *
 * The reference loads both whole before it says "Loaded interfaces" (deob
 * Statics.java 38779-38783: archive 3 and archive 12 among the five it waits
 * on), and from then on decodes a script (Statics.method6974) or an interface
 * group (class340.method7901) from those bytes the first time it is named.
 * This is the boot step that gives this client the same bytes; the decodes
 * are the provider's ClientScriptDecode and ComponentPackDecode.
 *
 * Per table: its reference table (opened here when the profile's preload did
 * not), then waves of RESIDENT_WAVE groups, each one item at a time on this
 * task's own slot: a PREFETCH of the wave's ids, so a lane whose groups live
 * on a server (the browser; a desktop with a JS5 backing) has them in its
 * executor's store, then a GATHER of the same range, which hands the raw
 * containers over. On a desktop reading its own disk the PREFETCH is answered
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
#include "platform/platform_window.h"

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
};
#define RESIDENT_TABLE_COUNT ((int)(sizeof(k_resident_tables) / sizeof(k_resident_tables[0])))

struct Task_Dat2ResidentLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    /* All of these outlive the protothread's yields. */
    int at;
    enum RSCache_Dat2Table table_id;
    struct RSCache_ReferenceTable const* ref;
    struct Dat2ResidentTable* resident;
    int wave_at;
    int wave_count;
    int first_id;
    int last_id;
    uint64_t started_ms;
};

static int
Task_Dat2ResidentLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ResidentLoad* task = (struct Task_Dat2ResidentLoad*)task_base;

    PT_BEGIN(&task->pt);

    task->started_ms = PlatformWindow_Ticks64();
    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT; task->at++ )
    {
        task->table_id = k_resident_tables[task->at];
        if( task->bc->resident[task->table_id] && task->bc->resident[task->table_id]->filled )
            continue;

        if( !dat2_buildcache_reference_table_has(task->bc, task->table_id) )
        {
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
        task->resident = task->bc->resident[task->table_id];

        for( task->wave_at = 0; task->wave_at < task->ref->id_count; task->wave_at += RESIDENT_WAVE )
        {
            task->wave_count = task->ref->id_count - task->wave_at;
            if( task->wave_count > RESIDENT_WAVE )
                task->wave_count = RESIDENT_WAVE;
            task->first_id = task->ref->ids[task->wave_at];
            task->last_id = task->ref->ids[task->wave_at + task->wave_count - 1];

            /* Into the executor's store first, where it has one to fill. The
             * ids are the reference table's, which outlives this item. */
            ToriRS_IO_QueueCachePrefetch(
                io,
                0,
                0,
                task->table_id,
                TORIRS_IO_CACHE_DAT2,
                task->ref->ids + task->wave_at,
                task->wave_count);
            PT_YIELD(&task->pt);
            ToriRS_IO_ClearItem(ToriRS_IO_TaskSlot(io, 0));

            ToriRS_IO_QueueCacheGather(
                io,
                0,
                0,
                task->table_id,
                TORIRS_IO_CACHE_DAT2,
                task->first_id,
                task->last_id - task->first_id + 1);
            PT_YIELD(&task->pt);
            {
                struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, 0);
                if( item->error_code == 0 && item->data )
                    (void)Dat2Resident_AddGather(
                        task->resident, task->first_id, item->data, item->data_size);
                else
                    TORIRS_ERR(
                        "resident: table %d groups %d..%d did not arrive\n",
                        (int)task->table_id,
                        task->first_id,
                        task->last_id);
                ToriRS_IO_ClearItem(item);
            }
        }
        task->resident->filled = true;
        fprintf(
            stderr,
            "resident: table %d held, %d of %d groups, %zu bytes\n",
            (int)task->table_id,
            task->resident->held_groups,
            task->ref->id_count,
            Dat2Resident_Bytes(task->resident));
    }
    ToriRS_BootTelemetry_Mark("resident:filled");
    fprintf(
        stderr,
        "resident: filled in %llu ms\n",
        (unsigned long long)(PlatformWindow_Ticks64() - task->started_ms));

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
