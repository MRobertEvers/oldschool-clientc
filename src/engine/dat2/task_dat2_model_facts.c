/*
 * The models' facts (modelfacts/modelfacts.h) between runs, for a dat2 cache.
 *
 * Kept as a derived record (asyncio.h TORIRS_IOK_DERIVED_*), as the CS2 config
 * store is: scoped to the cache by the executor, optional by contract. Its
 * name is a sum of the models' reference table -- every listed id with its crc
 * and version -- so a cache whose models changed has another record, and an
 * old one is never read for it.
 *
 * One task, started at the boot and after each build. The first reads what an
 * earlier run kept, and tells the table every id the cache does not list: a
 * model that is not there needs no asking. Whatever else is not known stays
 * unknown, and is learned from the models as builds meet them. Then, and
 * every time after, what was learned and is in no record is written.
 *
 * dat1 has no such table to be named by, and its executor keeps no records:
 * there the facts last as long as the process.
 */
#include "asyncio.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"
#include "mem/torirs_mem.h"
#include "modelfacts/modelfacts.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_Dat2ModelFacts
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct CacheProvider* provider;
    struct StoreRead read;
    /* The bytes lent to the write: the table may move under it. */
    struct ModelFacts* kept;
};

static uint64_t
model_facts_mix(
    uint64_t h,
    uint32_t v)
{
    for( int i = 0; i < 4; i++ )
        h = (h ^ (uint8_t)(v >> (i * 8))) * 1099511628211ull;
    return h;
}

/* Name the record after `table`, and tell the facts the ids it leaves out. */
static void
model_facts_take_table(
    struct CacheProvider* provider,
    struct RSCache_ReferenceTable const* table)
{
    uint64_t h = model_facts_mix(1469598103934665603ull, MODELFACTS_VERSION);
    int const ids = table->archive_count;
    int unlisted = 0;

    ModelFacts_Reserve(&provider->model_facts, ids);
    for( int id = 0; id < ids; id++ )
    {
        if( !RSCache_ReferenceTableHasArchive(table, id) )
        {
            ModelFacts_Set(&provider->model_facts, id, false, false, 0);
            unlisted++;
            continue;
        }
        h = model_facts_mix(h, (uint32_t)id);
        h = model_facts_mix(h, (uint32_t)RSCache_ReferenceTableCrc(table, id));
    }
    snprintf(
        provider->model_facts_name,
        sizeof(provider->model_facts_name),
        "modelfacts-%016llx.bin",
        (unsigned long long)h);
    /* What the table says is not worth a record of its own. */
    provider->model_facts_kept = unlisted;
}

static enum ToriRS_TaskStep
Task_Dat2ModelFacts_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2ModelFacts* task = (struct Task_Dat2ModelFacts*)task_base;

    PT_BEGIN(&task->pt);

    if( !task->provider->model_facts_name[0] )
    {
        STORE_READ_LISTING(&task->task, &task->pt, pass, task->provider, &task->read, RSCACHE_DAT2_TABLE_MODELS);
        {
            struct RSCache_ReferenceTable* table = StoreRead_TakeListing(&task->read);

            /* No table, no name: nothing is kept, everything is learned. */
            if( !table )
                PT_EXIT(&task->pt);
            model_facts_take_table(task->provider, table);
            RSCache_ReferenceTableFree(table);
        }
        ToriRS_IO_QueueDerivedRead(pass->door, &task->ask, task->provider->model_facts_name);
        TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
        {
            struct ToriRS_IOItem* item = &task->ask.item;
            struct ModelFacts* kept = NULL;

            if( item->error_code == 0 && item->data )
                kept = ModelFacts_FromBytes(item->data, (size_t)item->data_size);
            ToriRS_IO_ClearItem(item);
            if( kept )
            {
                ModelFacts_Merge(&task->provider->model_facts, kept);
                task->provider->model_facts_kept = kept->known_count;
            }
            ModelFacts_Free(kept);
        }
    }

    /* Two of these at once: the second finds nothing new. */
    if( !CacheProvider_ModelFactsUnkept(task->provider) )
        PT_EXIT(&task->pt);
    task->kept = ToriMem_Alloc(ToriMem_Assets(), task->provider->model_facts->total_bytes);
    assert(task->kept);
    memcpy(task->kept, task->provider->model_facts, task->provider->model_facts->total_bytes);
    ModelFacts_Seal(task->kept);
    task->provider->model_facts_kept = task->kept->known_count;
    ToriRS_IO_QueueDerivedWrite(
        pass->door, &task->ask, task->provider->model_facts_name, task->kept, (int)task->kept->total_bytes);
    TASK_AWAIT_READ(&task->task, &task->pt, &task->ask);
    ToriRS_IO_ClearItem(&task->ask.item);

    PT_END(&task->pt);
}

static void
Task_Dat2ModelFacts_Free(struct ToriRS_Task* task_base)
{
    ModelFacts_Free(((struct Task_Dat2ModelFacts*)task_base)->kept);
    ToriRS_IO_Drop(&((struct Task_Dat2ModelFacts*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ModelFacts_VTable = {
    .step = Task_Dat2ModelFacts_Step,
    .free = Task_Dat2ModelFacts_Free,
};

struct ToriRS_Task*
CreateTask_Dat2ModelFacts(struct CacheProvider* provider)
{
    struct Task_Dat2ModelFacts* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(provider);
    task->task.vtable = &Task_Dat2ModelFacts_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "Dat2ModelFacts");
    task->provider = provider;
    PT_INIT(&task->pt);
    return &task->task;
}
