#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"
#include "varp/varp_manager.h"

#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * Load every varplayer type into the VarPManager, once, at boot.
 *
 * The twin of CreateTask_Dat2VarbitLoad, and it exists for the same reason: the
 * manager knew how to answer `VarPManager_GetClientcode` and had nothing to
 * answer from. Its only varplayer loader parsed the dat1 `varp.dat` blob and
 * was called from tests alone, so on a dat2 boot `varp_types` stayed NULL and
 * every clientcode read 0 — which is "this varp drives no built-in behaviour".
 *
 * A varplayer's `clientcode` is the whole point of the record for a client: it
 * ties a server-synced variable to behaviour baked into the client rather than
 * to a script. Code 4 is the sound-effect volume slider; 18 and 22 are the
 * Controls panel's two Attack-options dropdowns (rs_attack_option.h). None of
 * those could fire on an OldSchool cache before this loaded.
 *
 * Whole-group and eager for the same two reasons the varbit loader is:
 * VarPManager_SetVarpTypes takes the whole table at once, and the read happens
 * on the packet path where there is nowhere to yield to a load.
 *
 * Note the install ORDER at the call site — this runs before the varbit load.
 * SetVarpTypes reallocates (and therefore zeroes) the var value arrays;
 * SetVarbitTypes does not touch them. Installing varps second would be correct
 * only as long as nothing had written a varp yet, which is a property of the
 * boot sequence rather than of this file.
 */

struct Task_Dat2VarpLoad
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct VarPManager* varps;
    /* RS2 shards varplayers across a whole table, so the load walks groups.
     * Both the walk state and the accumulator outlive a PT_YIELD. */
    struct RSCache_RecordAddress addr;
    struct RSCache_ReferenceTable* ref;
    int group_index;
    /* The records read, in the order read: (ids[i], types[i]). */
    int32_t* ids;
    struct VarPType* types;
    int type_count;
    int type_capacity;
    int decoded;
    struct StoreRead read;
};

/* Room for one more record. */
static void
varp_types_reserve(struct Task_Dat2VarpLoad* task)
{
    if( task->type_count < task->type_capacity )
        return;
    task->type_capacity = task->type_capacity ? task->type_capacity * 2 : 1024;
    task->ids = ToriMem_Realloc(ToriRS_TaskMem(&task->task), task->ids,
                                (size_t)task->type_capacity * sizeof(*task->ids));
    task->types = ToriMem_Realloc(ToriRS_TaskMem(&task->task), task->types,
                                  (size_t)task->type_capacity * sizeof(*task->types));
    assert(task->ids);
    assert(task->types);
}

static void
varp_decode_one(
    struct Task_Dat2VarpLoad* task,
    int id,
    char const* data,
    int size)
{
    struct RSCache_Dat2ConfigVarplayer entry;

    if( id < 0 || size <= 0 )
        return;
    varp_types_reserve(task);

    memset(&entry, 0, sizeof(entry));
    RSCache_Dat2ConfigVarplayerDecodeInplace(&entry, (uint8_t const*)data, size);

    if( entry._consumed != size )
        TORIRS_LOG("varp %d: decode consumed %d of %d bytes\n", id, entry._consumed, size);

    memset(&task->types[task->type_count], 0, sizeof(task->types[0]));
    task->types[task->type_count].clientcode = entry.clientcode;
    task->ids[task->type_count] = id;
    task->type_count++;
    task->decoded++;
}

static void
varp_decode_group(
    struct Task_Dat2VarpLoad* task,
    struct RSCache_Dat2DiskArchive* archive,
    struct RSCache_FileList* filelist,
    int base_id)
{
    for( int i = 0; i < filelist->file_count; i++ )
        varp_decode_one(
            task,
            base_id + archive->file_ids[i],
            filelist->files[i],
            filelist->file_sizes[i]);
}

/* Ascending by id; a later record of the same id replaces the earlier
 * (insertion sort keeps equal ids in read order). Then install exactly these
 * ids as declared: an id the cache has no record of has no slot. */
static void
varp_install(struct Task_Dat2VarpLoad* task)
{
    int kept = 0;

    for( int i = 1; i < task->type_count; i++ )
    {
        int32_t id = task->ids[i];
        struct VarPType type = task->types[i];
        int j = i - 1;

        while( j >= 0 && task->ids[j] > id )
        {
            task->ids[j + 1] = task->ids[j];
            task->types[j + 1] = task->types[j];
            j--;
        }
        task->ids[j + 1] = id;
        task->types[j + 1] = type;
    }
    for( int i = 0; i < task->type_count; i++ )
    {
        if( kept > 0 && task->ids[kept - 1] == task->ids[i] )
            kept--;
        task->ids[kept] = task->ids[i];
        task->types[kept] = task->types[i];
        kept++;
    }
    if( !VarPManager_SetVarpTypesDeclared(task->varps, task->ids, task->types, kept) )
        TORIRS_ERR("varp: failed to install %d types\n", kept);
    else
        TORIRS_LOG("varp load: %d declared (%d records; %d direct slots, %d wide)\n", kept,
            task->decoded, task->varps->varp_direct_count, task->varps->varp_high_count);
    ToriMem_Free(ToriRS_TaskMem(&task->task), task->ids);
    ToriMem_Free(ToriRS_TaskMem(&task->task), task->types);
    task->ids = NULL;
    task->types = NULL;
    task->type_count = 0;
    task->type_capacity = 0;
}

static enum ToriRS_TaskStep
Task_Dat2VarpLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2VarpLoad* task = (struct Task_Dat2VarpLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_FileList* filelist = NULL;

    PT_BEGIN(&task->pt);

    /* OSRS packs every varplayer into config group 16; RS2 gives them their own
     * table. Same split as the varbit loader, and for the same reason. */
    task->addr = RSCache_RecordAddressFor(
        CacheProvider_Profile(&task->bc->base), RSCACHE_TYPE_VARPLAYER);

    if( task->addr.group_shift != 0 )
    {
        TASK_AWAIT_STORE_LISTING(task, &task->bc->base, &task->read, task->addr.table);
        task->ref = StoreRead_TakeListing(&task->read);
        if( !task->ref )
        {
            TORIRS_LOG("varp: table %d absent; every clientcode will read 0\n",
                task->addr.table);
            PT_EXIT(&task->pt);
        }

        /* Every group the table names, fetched together. @see the same wave in
         * task_dat2_varbit_load.c: the ids are all known the instant the
         * reference table lands, so the walk below reads them out of the
         * resident store instead of paying a round trip apiece. The table owns
         * the id array and outlives the yield, so it is lent, not copied. */
        if( task->ref->id_count > 1 )
        {
            ToriRS_IO_QueueCachePrefetch(
                pass->door,
                &task->ask,
                0,
                task->addr.table,
                TORIRS_IO_CACHE_DAT2,
                task->ref->ids,
                task->ref->id_count);
            TASK_AWAIT_READ(task, &task->ask);
            ToriRS_IO_ClearItem(&task->ask.item);
        }

        for( task->group_index = 0; task->group_index < task->ref->id_count;
             task->group_index++ )
        {
            TASK_AWAIT_STORE(
                task,
                &task->bc->base,
                &task->read,
                TaskArchiveBytes_Key(task->addr.table, task->ref->ids[task->group_index]));
            archive = StoreRead_KeepDat2(&task->read);
            if( !archive )
                continue;
            filelist = RSCache_FileListNewFromDecode(
                archive->data, archive->data_size, archive->file_count);
            if( filelist && archive->file_ids )
                varp_decode_group(
                    task,
                    archive,
                    filelist,
                    task->ref->ids[task->group_index] << task->addr.group_shift);
            RSCache_FileListFree(filelist);
            RSCache_Dat2DiskArchiveFree(archive);
        }

        RSCache_ReferenceTableFree(task->ref);
        task->ref = NULL;
        varp_install(task);
        PT_EXIT(&task->pt);
    }

    TASK_AWAIT_STORE(
        task,
        &task->bc->base,
        &task->read,
        TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER));
    archive = StoreRead_KeepDat2(&task->read);
    if( !archive )
    {
        /* Not every cache carries the group. Leaving the table NULL keeps the
         * manager in untyped mode, which is the pre-existing behaviour: varps
         * still store and transmit, they just drive no client behaviour. */
        TORIRS_LOG("varp: config group absent; every clientcode will read 0\n");
        PT_EXIT(&task->pt);
    }

    filelist =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !filelist || !archive->file_ids )
    {
        TORIRS_ERR("varp: failed to split the config group\n");
        RSCache_FileListFree(filelist);
        RSCache_Dat2DiskArchiveFree(archive);
        PT_EXIT(&task->pt);
    }

    varp_decode_group(task, archive, filelist, 0);

    RSCache_FileListFree(filelist);
    RSCache_Dat2DiskArchiveFree(archive);

    varp_install(task);

    PT_END(&task->pt);
}

static void
Task_Dat2VarpLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2VarpLoad* task = (struct Task_Dat2VarpLoad*)task_base;
    ToriMem_Free(ToriRS_TaskMem(task_base), task->ids);
    ToriMem_Free(ToriRS_TaskMem(task_base), task->types);
    ToriRS_IO_Drop(&((struct Task_Dat2VarpLoad*)task_base)->ask, task_base->completed);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2VarpLoad_VTable = {
    .step = Task_Dat2VarpLoad_Step,
    .free = Task_Dat2VarpLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2VarpLoad(
    struct CacheProvider* provider,
    struct VarPManager* varps)
{
    assert(provider);
    assert(varps);

    struct Task_Dat2VarpLoad* task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2VarpLoad_VTable;
    strcpy(task->task.name, "Dat2VarpLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    task->varps = varps;
    PT_INIT(&task->pt);
    return &task->task;
}
