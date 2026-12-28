#include "asyncio.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/cs2_jit_cache.h"
#include "engine/cs2_script_decode.h"
#include "engine/cs2vm2_script_from_rscache.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2ClientScriptLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int script_id;
    struct StoreRead read;
};

/*
 * A script's archive to a prepared script with its jit overlay, ready to be
 * filed: what both loads below end in. `archive` stays the caller's. NULL, with
 * a line naming the script, when its bytes are no client script.
 *
 * The trailer decides the layout, by trying rather than by revision: on
 * cache.osrs239 (revision >= 237, so its table says v2) most scripts are still
 * v1, and a few -- 392, 714 and 1707, the world map's -- are only v2. The
 * decoder takes both. The launch build's container (clientscript_launch_v1,
 * OldSchool revision 1) is refused by both and tried last, through the cache
 * library's decoder; that try is the loud one, because a script all three
 * refuse really is undecodable.
 */
static struct CS2VM2_Script*
clientscript_from_archive(
    struct Dat2BuildCache* bc,
    int script_id,
    struct RSCache_Dat2DiskArchive* archive)
{
    struct CS2VM2_Dialect const* const dialect = CS2_DialectForCache(CacheProvider_Profile(&bc->base));
    struct CS2VM2_Script* script = NULL;

    assert(archive);
    if( !bc->script_decoder )
        bc->script_decoder = CS2ScriptDecoder_New(dialect);

    if( archive->data_size > 0 )
        script = CS2ScriptDecoder_Decode(
            bc->script_decoder, script_id, (uint8_t const*)archive->data, archive->data_size);
    if( !script && archive->data_size > 0 )
    {
        struct RSCache_ClientScript* const launch =
            RSCache_ClientScriptNewFromArchive(archive, script_id, &clientscript_launch_v1, false);
        if( launch )
        {
            script = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*script));
            assert(script);
            /* False only for a script of no instructions, which no form decodes. */
            bool const copied = CS2VM2_ScriptCopyFromRSCache(&launch->script, script, dialect);
            assert(copied);
            (void)copied;
            RSCache_ClientScriptFree(launch);
        }
    }
    if( !script )
    {
        TORIRS_ERR("Failed to decode dat2 clientscript %d\n", script_id);
        return NULL;
    }

    /* The load-time jit (docs/archive/2026-11/CS2_JIT.md 4.1): the overlay, from the
     * platform cache's pack or built in memory, attached while no frame can
     * reference this script yet. Never waits and does no IO. */
    CacheProvider_ClientScriptJit(&bc->base, script);
    return script;
}

static enum ToriRS_TaskStep
Task_Dat2ClientScriptLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2ClientScriptLoad* task = (struct Task_Dat2ClientScriptLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct CS2VM2_Script* script = NULL;

    PT_BEGIN(&task->pt);

    /* Only for a script no resident archive has: CreateTask looked. */
    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_CLIENTSCRIPT, task->script_id));
    archive = StoreRead_Dat2(&task->read);
    if( archive )
        script = clientscript_from_archive(task->bc, task->script_id, archive);
    else
        TORIRS_ERR("Failed to read dat2 clientscript %d\n", task->script_id);
    StoreRead_End(&task->read);
    if( !script )
        PT_EXIT(&task->pt);

    /* If the provider keeps an earlier decode instead, this one is freed whole,
     * its overlay with it. */
    CacheProvider_ClientScriptAdd(&task->bc->base, task->script_id, script);

    PT_END(&task->pt);
}

/*
 * A client script from the archive the boot made resident, decoded and
 * prepared on the calling thread (the provider's ClientScriptDecode), from
 * bytes already in memory: Statics.method6974's shape, where the reference
 * decodes a script from its resident archive the first time it is called. NULL
 * when the cache has no such script, or no archive was made resident.
 */
struct CS2VM2_Script*
Dat2_ClientScriptDecodeResident(
    struct CacheProvider* provider,
    int script_id)
{
    struct Dat2BuildCache* bc = (struct Dat2BuildCache*)provider;
    struct Dat2ResidentTable const* table;
    struct RSCache_ReferenceTable* listing;
    struct RSCache_Dat2DiskArchive* archive;
    struct CS2VM2_Script* script;

    assert(provider);
    table = bc->resident[RSCACHE_DAT2_TABLE_CLIENTSCRIPT];
    if( !table || !Dat2Resident_Has(table, script_id) )
        return NULL;
    listing = dat2_buildcache_reference_table_get(bc, RSCACHE_DAT2_TABLE_CLIENTSCRIPT);
    assert(listing);
    archive = Dat2Resident_Decode(table, script_id, listing);
    if( !archive )
    {
        TORIRS_ERR("Failed to decompress resident clientscript %d\n", script_id);
        return NULL;
    }
    script = clientscript_from_archive(bc, script_id, archive);
    RSCache_Dat2DiskArchiveFree(archive);
    return script;
}

static void
Task_Dat2ClientScriptLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2ClientScriptLoad_VTable = {
    .step = Task_Dat2ClientScriptLoad_Step,
    .free = Task_Dat2ClientScriptLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2ClientScriptLoad(
    struct CacheProvider* provider,
    int script_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2ClientScriptLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_ClientScriptHas(provider, script_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2ClientScriptLoad_VTable;
    strcpy(task->task.name, "Dat2ClientScriptLoad");
    task->bc = dat2_buildcache;
    task->script_id = script_id;
    PT_INIT(&task->pt);
    return &task->task;
}
