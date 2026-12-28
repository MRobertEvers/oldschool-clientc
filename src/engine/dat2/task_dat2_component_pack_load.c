#include "asyncio.h"
#include "mem/torirs_mem.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"
#include "engine/torirs_component_from_rscache.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* The group in `archive`, which stays the caller's. NULL, with a line naming
 * the group, when its bytes are none. The interfaces table's version is the
 * cache revision the if1/if3 field layout is keyed on (see
 * RSCACHE_DAT2_COMPONENT_INDEX_REVISION_237). */
static struct ToriRS_ComponentPack*
pack_from_archive(
    struct Dat2BuildCache* bc,
    int iface_id,
    struct RSCache_Dat2DiskArchive* archive)
{
    struct RSCache_ReferenceTable const* const listing =
        dat2_buildcache_reference_table_get(bc, RSCACHE_DAT2_TABLE_INTERFACES);
    struct RSCache_Dat2ComponentPack* rscache_pack;
    struct ToriRS_ComponentPack* torirs_pack;

    assert(listing);
    rscache_pack = RSCache_Dat2ComponentPackNewFromArchive(
        archive, iface_id, RSCache_Dat2ComponentDecodeRevFromProfile(CacheProvider_Profile(&bc->base), listing->version));
    if( !rscache_pack )
    {
        TORIRS_ERR("Failed to decode interface group %d\n", iface_id);
        return NULL;
    }
    /* Copies every field by value and deep-copies every array it keeps, so the
     * decoded form has no reader left. */
    torirs_pack = ToriRS_ComponentPackFromRSCacheDat2(rscache_pack);
    RSCache_Dat2ComponentPackFree(rscache_pack);
    if( !torirs_pack )
        TORIRS_ERR("Failed to convert interface group %d\n", iface_id);
    return torirs_pack;
}

/*
 * An interface group's ComponentPack from the archive the boot made resident,
 * decoded on the calling thread (the provider's ComponentPackDecode):
 * class340.method7901's shape, where the reference decodes a whole group from
 * its resident archive the first time any of its components is named. No
 * sprite, font or model is needed for that. NULL when the cache has no such
 * group, or no archive was made resident.
 */
struct ToriRS_ComponentPack*
Dat2_ComponentPackDecodeResident(
    struct CacheProvider* provider,
    int iface_id)
{
    struct Dat2BuildCache* bc = (struct Dat2BuildCache*)provider;
    struct Dat2ResidentTable const* table;
    struct RSCache_ReferenceTable* listing;
    struct RSCache_Dat2DiskArchive* archive;
    struct ToriRS_ComponentPack* pack;

    assert(provider);
    table = bc->resident[RSCACHE_DAT2_TABLE_INTERFACES];
    if( !table || !Dat2Resident_Has(table, iface_id) )
        return NULL;
    listing = dat2_buildcache_reference_table_get(bc, RSCACHE_DAT2_TABLE_INTERFACES);
    assert(listing);
    archive = Dat2Resident_Decode(table, iface_id, listing);
    if( !archive )
    {
        TORIRS_ERR("Failed to decompress resident interface group %d\n", iface_id);
        return NULL;
    }
    pack = pack_from_archive(bc, iface_id, archive);
    RSCache_Dat2DiskArchiveFree(archive);
    return pack;
}

struct Task_Dat2ComponentPackLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int iface_id;
    struct StoreRead read;
};

/* From the resident archive where there is one, as every client has from its
 * boot on: nothing is read for a group in memory. */
static enum ToriRS_TaskStep
Task_Dat2ComponentPackLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ComponentPackLoad* task = (struct Task_Dat2ComponentPackLoad*)task_base;
    struct ToriRS_ComponentPack* pack = NULL;
    struct RSCache_ReferenceTable* table;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&task->pt);

    if( CacheProvider_ComponentPackRequire(&task->bc->base, task->iface_id) )
        PT_EXIT(&task->pt);

    if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_INTERFACES) )
    {
        RSCache_IO_Dat2ReferenceTableLoad(io, 0, RSCACHE_DAT2_TABLE_INTERFACES);
        TASK_AWAIT_READ(&task->pt, io);

        table = RSCache_IO_Dat2ReferenceTableDecode(io, 0);
        if( !table )
        {
            TORIRS_ERR("Failed to load interfaces reference table\n");
            PT_EXIT(&task->pt);
        }
        dat2_buildcache_reference_table_add(task->bc, RSCACHE_DAT2_TABLE_INTERFACES, table);
    }

    STORE_READ(&task->task, &task->pt, io, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_INTERFACES, task->iface_id));
    archive = StoreRead_Dat2(&task->read);
    if( archive )
        pack = pack_from_archive(task->bc, task->iface_id, archive);
    else
        TORIRS_ERR("Failed to read interface group %d\n", task->iface_id);
    StoreRead_End(&task->read);
    if( pack )
        CacheProvider_ComponentPackAdd(&task->bc->base, task->iface_id, pack);

    PT_END(&task->pt);
}

static void
Task_Dat2ComponentPackLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ComponentPackLoad_VTable = {
    .step = Task_Dat2ComponentPackLoad_Step,
    .free = Task_Dat2ComponentPackLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2ComponentPackLoad(
    struct CacheProvider* provider,
    int iface_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2ComponentPackLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_ComponentPackHas(provider, iface_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ComponentPackLoad_VTable;
    strcpy(task->task.name, "Dat2ComponentPackLoad");
    task->bc = dat2_buildcache;
    task->iface_id = iface_id;
    PT_INIT(&task->pt);
    return &task->task;
}
