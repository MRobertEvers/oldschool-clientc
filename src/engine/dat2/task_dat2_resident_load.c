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
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_resident.h"
#include "engine/store_read.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat2ResidentTable* resident;
    enum RSCache_Dat2Table table_id;
    /* The ids are the reference table's, which outlives this task. */
    int* ids;
    int count;
};

static enum ToriRS_TaskStep
Task_Dat2ResidentWave_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2ResidentWave* task = (struct Task_Dat2ResidentWave*)task_base;
    int const first = task->ids[0];
    int const last = task->ids[task->count - 1];

    PT_BEGIN(&task->pt);

    ToriRS_IO_QueueCachePrefetch(pass->door, &task->ask, 0, task->table_id, TORIRS_IO_CACHE_DAT2, task->ids, task->count);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
    ToriRS_IO_ClearItem(&task->ask.item);

    ToriRS_IO_QueueCacheGather(pass->door, &task->ask, 0, task->table_id, TORIRS_IO_CACHE_DAT2, first, last - first + 1);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
    {
        struct ToriRS_IOItem* item = &task->ask.item;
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
    ToriRS_IO_Drop(&((struct Task_Dat2ResidentWave*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ResidentWave_VTable = {
    .step = Task_Dat2ResidentWave_Step,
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
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct StoreRead read;
    /* All of these outlive the protothread's yields. */
    int at;
    enum RSCache_Dat2Table table_id;
    struct RSCache_ReferenceTable const* ref;
    int wave_at;
    /* The waves in flight. */
    int join;
    /* The tables kept as one derived record (resident_keep_name): its name,
     * "" when none is kept; whether this boot took them from it; the record
     * being written. */
    char keep_name[48];
    bool kept;
    uint8_t* keep_blob;
};

/*
 * THE TABLES, KEPT. Filling them is ~11,300 group reads on every boot: on the
 * web a warm boot spent ~0.57 s taking them out of the browser's database one
 * row at a time, and a cold one ~1.6 s over JS5 (2026-12-13, WP wb). So where
 * the page keeps derived records (TORIRS_MODULE_TAG set, the web), the filled
 * tables are written as ONE record and a later boot reads that instead, when
 * the reference tables are the same: the name is an FNV-1a 64 of each
 * table's id, its group ids and every group's CRC and version, so a group a
 * Submit or a live reload changed names another record. TORIRS_BOOT_KEEP=0
 * is the off switch; =1 turns it on without a module tag (a test).
 *
 * The record: "RSD1", the table count, then per table its id, its byte count
 * and one gather answer of its whole id range (Dat2Resident_AddGather's
 * shape: a count, a size per id, 0 for an absent group, then the bodies).
 */
#define RESIDENT_KEEP_MAGIC 0x31445352u /* "RSD1" */

static bool
resident_keep_wanted(void)
{
    char const* env = getenv("TORIRS_BOOT_KEEP");
    char const* tag = getenv("TORIRS_MODULE_TAG");

    if( env && env[0] == '0' )
        return false;
    return (env && env[0] == '1') || (tag && tag[0]);
}

static void
resident_keep_name(struct Task_Dat2ResidentLoad* task)
{
    uint64_t h = 1469598103934665603ull;

    assert(task);
    task->keep_name[0] = '\0';
    if( !resident_keep_wanted() )
        return;
#define RESIDENT_FNV(v)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        uint32_t const fnv_v = (uint32_t)(v);                                                                          \
        for( int fnv_b = 0; fnv_b < 4; fnv_b++ )                                                                       \
            h = (h ^ (uint8_t)(fnv_v >> (8 * fnv_b))) * 1099511628211ull;                                             \
    } while( 0 )
    RESIDENT_FNV(RESIDENT_KEEP_MAGIC);
    for( int t = 0; t < RESIDENT_TABLE_COUNT; t++ )
    {
        struct RSCache_ReferenceTable const* ref =
            dat2_buildcache_reference_table_get(task->bc, k_resident_tables[t]);
        if( !ref )
            return; /* nothing to key a table without its listing on */
        RESIDENT_FNV(k_resident_tables[t]);
        RESIDENT_FNV(ref->id_count);
        RESIDENT_FNV(ref->archive_count);
        for( int i = 0; i < ref->id_count; i++ )
        {
            int const id = ref->ids[i];
            RESIDENT_FNV(id);
            if( id >= 0 && id < ref->archive_count )
            {
                RESIDENT_FNV(ref->archives[id].crc);
                RESIDENT_FNV(ref->archives[id].version);
            }
        }
    }
#undef RESIDENT_FNV
    snprintf(task->keep_name, sizeof(task->keep_name), "resident-%016llx.bin", (unsigned long long)h);
}

/* Take the tables from a kept record, when it reads whole: every table's
 * answer must account for its bytes exactly before any is filed. */
static bool
resident_keep_adopt(
    struct Task_Dat2ResidentLoad* task,
    uint8_t const* in,
    int size)
{
    uint32_t magic, count;
    size_t at = 8;

    assert(task);
    assert(in);
    if( size < 8 )
        return false;
    memcpy(&magic, in, 4);
    memcpy(&count, in + 4, 4);
    if( magic != RESIDENT_KEEP_MAGIC || count != (uint32_t)RESIDENT_TABLE_COUNT )
        return false;
    /* Check every table's answer first. */
    for( uint32_t t = 0; t < count; t++ )
    {
        uint32_t table_id, bytes, ids;
        uint64_t body = 0;
        struct RSCache_ReferenceTable const* ref;

        if( at + 8 > (size_t)size )
            return false;
        memcpy(&table_id, in + at, 4);
        memcpy(&bytes, in + at + 4, 4);
        at += 8;
        if( table_id != (uint32_t)k_resident_tables[t] || bytes < 4 || at + bytes > (size_t)size )
            return false;
        ref = dat2_buildcache_reference_table_get(task->bc, (int)table_id);
        memcpy(&ids, in + at, 4);
        if( !ref || ids != (uint32_t)ref->archive_count || 4u + 4u * (uint64_t)ids > bytes )
            return false;
        for( uint32_t i = 0; i < ids; i++ )
        {
            uint32_t s;
            memcpy(&s, in + at + 4 + 4 * i, 4);
            body += s;
        }
        if( 4u + 4u * (uint64_t)ids + body != bytes )
            return false;
        at += bytes;
    }
    if( at != (size_t)size )
        return false;
    /* Then file them. */
    at = 8;
    for( uint32_t t = 0; t < count; t++ )
    {
        uint32_t table_id, bytes;
        struct RSCache_ReferenceTable const* ref;

        memcpy(&table_id, in + at, 4);
        memcpy(&bytes, in + at + 4, 4);
        at += 8;
        ref = dat2_buildcache_reference_table_get(task->bc, (int)table_id);
        if( !task->bc->resident[table_id] )
            task->bc->resident[table_id] = Dat2Resident_New((int)table_id, ref->archive_count);
        (void)Dat2Resident_AddGather(task->bc->resident[table_id], 0, in + at, (int)bytes);
        at += bytes;
    }
    return true;
}

/* The filled tables as one record (the shape resident_keep_adopt reads);
 * NULL when a table is missing. ToriMem_Assets, the caller frees it. */
static uint8_t*
resident_keep_blob(
    struct Task_Dat2ResidentLoad* task,
    int* out_size)
{
    size_t total = 8;
    size_t at;
    uint8_t* out;
    uint32_t v;

    assert(task);
    assert(out_size);
    for( int t = 0; t < RESIDENT_TABLE_COUNT; t++ )
    {
        struct Dat2ResidentTable const* r = task->bc->resident[k_resident_tables[t]];
        if( !r )
            return NULL;
        total += 8 + 4 + 4 * (size_t)r->id_count + r->held_bytes;
    }
    if( total > (size_t)INT32_MAX )
        return NULL;
    out = ToriMem_Alloc(ToriMem_Assets(), total);
    assert(out);
    v = RESIDENT_KEEP_MAGIC;
    memcpy(out, &v, 4);
    v = (uint32_t)RESIDENT_TABLE_COUNT;
    memcpy(out + 4, &v, 4);
    at = 8;
    for( int t = 0; t < RESIDENT_TABLE_COUNT; t++ )
    {
        struct Dat2ResidentTable const* r = task->bc->resident[k_resident_tables[t]];
        size_t const bytes = 4 + 4 * (size_t)r->id_count + r->held_bytes;
        size_t body;

        v = (uint32_t)k_resident_tables[t];
        memcpy(out + at, &v, 4);
        v = (uint32_t)bytes;
        memcpy(out + at + 4, &v, 4);
        at += 8;
        v = (uint32_t)r->id_count;
        memcpy(out + at, &v, 4);
        body = at + 4 + 4 * (size_t)r->id_count;
        for( int i = 0; i < r->id_count; i++ )
        {
            v = r->bytes[i] ? r->sizes[i] : 0u;
            memcpy(out + at + 4 + 4 * (size_t)i, &v, 4);
            if( v )
            {
                memcpy(out + body, r->bytes[i], v);
                body += v;
            }
        }
        at += bytes;
        assert(body == at);
    }
    assert(at == total);
    *out_size = (int)total;
    return out;
}

static enum ToriRS_TaskStep
Task_Dat2ResidentLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2ResidentLoad* task = (struct Task_Dat2ResidentLoad*)task_base;

    PT_BEGIN(&task->pt);

    CacheProvider_BootMark(&task->bc->base, "resident:start");
    /* Each table's reference table, where the profile's preload did not open
     * it. One at a time: there are two, and each is one small read. */
    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT; task->at++ )
    {
        task->table_id = k_resident_tables[task->at];
        if( dat2_buildcache_reference_table_has(task->bc, task->table_id) )
            continue;
        STORE_READ_LISTING(&task->task, &task->pt, pass, &task->bc->base, &task->read, task->table_id);
        {
            struct RSCache_ReferenceTable* table = StoreRead_TakeListing(&task->read);
            if( table && !dat2_buildcache_reference_table_has(task->bc, task->table_id) )
                dat2_buildcache_reference_table_add(task->bc, task->table_id, table);
            else if( table )
                RSCache_ReferenceTableFree(table);
        }
    }

    /* The tables as an earlier boot of these same listings kept them. */
    resident_keep_name(task);
    if( task->keep_name[0] )
    {
        ToriRS_IO_QueueDerivedRead(pass->door, &task->ask, task->keep_name);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
        {
            struct ToriRS_IOItem* item = &task->ask.item;
            if( item->error_code == 0 && item->data )
                task->kept = resident_keep_adopt(task, item->data, item->data_size);
            ToriRS_IO_ClearItem(item);
        }
    }

    /* Every wave of both tables, side by side. */
    for( task->at = 0; task->at < RESIDENT_TABLE_COUNT && !task->kept; task->at++ )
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
            "resident: table %d held, %d of %d groups, %zu bytes%s\n",
            (int)k_resident_tables[task->at],
            resident->held_groups,
            ref ? ref->id_count : -1,
            Dat2Resident_Bytes(resident),
            task->kept ? " (kept from an earlier boot)" : "");
    }
    /* Kept for the next boot: an optimisation, so a write that fails leaves
     * the next boot to fill them again. */
    if( !task->kept && task->keep_name[0] )
    {
        int blob_size = 0;
        task->keep_blob = resident_keep_blob(task, &blob_size);
        if( task->keep_blob )
        {
            ToriRS_IO_QueueDerivedWrite(pass->door, &task->ask, task->keep_name, task->keep_blob, blob_size);
            TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
            ToriRS_IO_ClearItem(&task->ask.item);
            ToriMem_Free(ToriMem_Assets(), task->keep_blob);
            task->keep_blob = NULL;
        }
    }
    /* The wall time is the boot report's (TORIRS_BOOT_STATS=1; the page's
     * telemetry): the gap from resident:start. Not printed here, so a run's
     * log stays the same run to run. */
    CacheProvider_BootMark(&task->bc->base, "resident:filled");

    PT_END(&task->pt);
}

static void
Task_Dat2ResidentLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), ((struct Task_Dat2ResidentLoad*)task_base)->keep_blob);
    ToriRS_IO_Drop(&((struct Task_Dat2ResidentLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ResidentLoad_VTable = {
    .step = Task_Dat2ResidentLoad_Step,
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
