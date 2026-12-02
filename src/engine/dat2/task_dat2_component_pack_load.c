#include "asyncio.h"
#include "mem/torirs_mem.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_component_from_rscache.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2ComponentPackLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int iface_id;
};

static int
Task_Dat2ComponentPackLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2ComponentPackLoad* task = (struct Task_Dat2ComponentPackLoad*)task_base;
    struct RSCache_Dat2ComponentPack* rscache_pack = NULL;
    struct ToriRS_ComponentPack* torirs_pack = NULL;
    struct RSCache_ReferenceTable* table = NULL;

    PT_BEGIN(&task->pt);

    /* The interfaces table version is the cache revision the if1/if3 field
     * layout is keyed on (see RSCACHE_DAT2_COMPONENT_INDEX_REVISION_237). */
    if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_INTERFACES) )
    {
        RSCache_IO_Dat2ReferenceTableLoad(io, 0, RSCACHE_DAT2_TABLE_INTERFACES);
        PT_YIELD(&task->pt);

        table = RSCache_IO_Dat2ReferenceTableDecode(io, 0);
        if( !table )
        {
            TORIRS_ERR("Failed to load interfaces reference table\n");
            PT_EXIT(&task->pt);
        }
        dat2_buildcache_reference_table_add(task->bc, RSCACHE_DAT2_TABLE_INTERFACES, table);
    }

    RSCache_IO_Dat2ComponentPackLoad(io, 0, task->iface_id);
    PT_YIELD(&task->pt);

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_INTERFACES);
    rscache_pack = RSCache_IO_Dat2ComponentPackDecode(
        io,
        0,
        table ? table->version : RSCACHE_DAT2_COMPONENT_INDEX_REVISION_UNKNOWN,
        CacheProvider_Profile(&task->bc->base));
    if( !rscache_pack )
    {
        TORIRS_ERR("Failed to decode dat2 component pack %d\n", task->iface_id);
        PT_EXIT(&task->pt);
    }

    torirs_pack = ToriRS_ComponentPackFromRSCacheDat2(rscache_pack);
    /* The converted pack copies every field by value and deep-copies every
     * array it keeps, so the decoded form has no reader left the moment this
     * returns. It used to be handed to the build cache, which held all 25 of
     * them for the session and was never asked for one. */
    RSCache_Dat2ComponentPackFree(rscache_pack);
    rscache_pack = NULL;
    if( !torirs_pack )
    {
        TORIRS_ERR("Failed to convert dat2 component pack %d\n", task->iface_id);
        PT_EXIT(&task->pt);
    }

    CacheProvider_ComponentPackAdd(&task->bc->base, task->iface_id, torirs_pack);

    PT_END(&task->pt);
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
    struct RSCache_Dat2ComponentPack* rscache_pack;
    struct ToriRS_ComponentPack* torirs_pack;
    const struct RSCache* profile;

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
    profile = CacheProvider_Profile(provider);
    rscache_pack = RSCache_Dat2ComponentPackNewFromArchive(
        archive, iface_id, RSCache_Dat2ComponentDecodeRevFromProfile(profile, listing->version));
    RSCache_Dat2DiskArchiveFree(archive);
    if( !rscache_pack )
    {
        TORIRS_ERR("Failed to decode resident interface group %d\n", iface_id);
        return NULL;
    }
    torirs_pack = ToriRS_ComponentPackFromRSCacheDat2(rscache_pack);
    RSCache_Dat2ComponentPackFree(rscache_pack);
    if( !torirs_pack )
        TORIRS_ERR("Failed to convert resident interface group %d\n", iface_id);
    return torirs_pack;
}

static void
Task_Dat2ComponentPackLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ComponentPackLoad_VTable = {
    .run = Task_Dat2ComponentPackLoad_Run,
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
