#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_sprite_decode.h"
#include "engine/dat2/dat2_tasks.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/store_read.h"

#include "asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * A sprite that did not come, judged: absent, or failed.
 *
 * The two look the same from here -- no sprite -- and mean opposite things.
 * An id the sprites table does not list will never arrive, and is recorded so
 * nothing asks again; an id it DOES list came back empty because the read
 * failed (a dropped JS5 socket, a browser storage error), and recording that
 * as absent is what used to leave an interface without its art for the rest of
 * the session. With no table resident yet nothing is decided: a later attempt
 * will have one.
 */
static void
dat2_sprite_judge_absent(
    struct Dat2BuildCache* bc,
    int sprite_id)
{
    struct RSCache_ReferenceTable* table;

    assert(bc);
    if( !dat2_buildcache_reference_table_has(bc, RSCACHE_DAT2_TABLE_SPRITES) )
        return;
    table = dat2_buildcache_reference_table_get(bc, RSCACHE_DAT2_TABLE_SPRITES);
    assert(table);
    if( !RSCache_ReferenceTableHasArchive(table, sprite_id) )
        CacheProvider_SpriteMarkAbsent(&bc->base, sprite_id);
}

struct Task_Dat2SpriteLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sprite_id;
    struct CoopJob job;
};

/* The sprite, decoded by a sealed task (coop/kinds/coop_sprite_decode.h). */
static enum ToriRS_TaskStep
Task_Dat2SpriteLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2SpriteLoad* task = (struct Task_Dat2SpriteLoad*)task_base;
    struct CacheProvider* const provider = &task->bc->base;
    struct CoopParcel* part;

    PT_BEGIN(&task->pt);
    CoopJob_StartNow(provider->coop, &task->task, &task->job, COOP_KIND_SPRITE_DECODE, (uint64_t)task->sprite_id + 1u,
        CoopSpriteDecode_In(CacheProvider_Profile(provider), task->sprite_id));
    COOP_AWAIT_PART(&task->pt, &task->job);
    part = CoopJob_TakePart(&task->job);
    if( part )
    {
        /* Two loads of one sprite share the decode; the first added it. */
        if( !CacheProvider_SpriteHas(provider, task->sprite_id) )
            CacheProvider_SpriteAdd(provider, task->sprite_id, CoopSpriteDecode_Open(part));
        CoopParcel_Free(part);
        PT_EXIT(&task->pt);
    }
    if( CoopJob_Status(&task->job) == COOP_NOT_RESIDENT )
    {
        ToriRS_TaskNotResident(&task->task);
        PT_EXIT(&task->pt);
    }
    TORIRS_ERR("Failed to decode dat2 sprite archive %d\n", task->sprite_id);
    dat2_sprite_judge_absent(task->bc, task->sprite_id);
    PT_END(&task->pt);
}

static void
Task_Dat2SpriteLoad_Free(struct ToriRS_Task* task_base)
{
    CoopJob_End(&((struct Task_Dat2SpriteLoad*)task_base)->job);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SpriteLoad_VTable = {
    .step = Task_Dat2SpriteLoad_Step,
    .free = Task_Dat2SpriteLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SpriteLoad(
    struct CacheProvider* provider,
    int sprite_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2SpriteLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_SpriteHas(provider, sprite_id) ||
        CacheProvider_SpriteAbsent(provider, sprite_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SpriteLoad_VTable;
    strcpy(task->task.name, "Dat2SpriteLoad");
    task->bc = dat2_buildcache;
    task->sprite_id = sprite_id;
    PT_INIT(&task->pt);
    return &task->task;
}

#define DAT2_SPRITE_NAME_MAX 63

struct Task_Dat2SpriteLoadByName
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct StoreRead read;
    char archive_name[DAT2_SPRITE_NAME_MAX + 1];
    int sprite_id;
};

static int
dat2_resolve_sprite_archive_by_name(
    struct RSCache_ReferenceTable* table,
    char* name)
{
    int name_hash;
    int i;

    assert(table);
    assert(name);
    name_hash = RSCache_ArchiveNameHashDat2(name);
    for( i = 0; i < table->archive_count; i++ )
    {
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    }
    return -1;
}

static enum ToriRS_TaskStep
Task_Dat2SpriteLoadByName_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2SpriteLoadByName* task = (struct Task_Dat2SpriteLoadByName*)task_base;
    struct RSCache_ReferenceTable* table = NULL;

    PT_BEGIN(&task->pt);

    /* A name the table has already answered "no archive" for. Without this the
     * failure is re-walked and re-logged on every scheduling — the static-sprite
     * pass runs per interface open, and a dat1-era name like "hitmark" (osrs
     * splats are per-type archives hitmark_0.., driven by the hitsplat configs)
     * turned every open into a stderr line. */
    if( CacheProvider_SpriteIdByName(&task->bc->base, task->archive_name) ==
        CACHE_PROVIDER_SPRITE_ABSENT )
        PT_EXIT(&task->pt);

    if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_SPRITES) )
    {
        STORE_READ_LISTING(&task->task, &task->pt, pass, &task->bc->base, &task->read, RSCACHE_DAT2_TABLE_SPRITES);

        table = StoreRead_TakeListing(&task->read);
        if( !table )
        {
            TORIRS_ERR("Failed to load sprites reference table\n");
            PT_EXIT(&task->pt);
        }
        dat2_buildcache_reference_table_add(task->bc, RSCACHE_DAT2_TABLE_SPRITES, table);
    }

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_SPRITES);
    assert(table);

    task->sprite_id = dat2_resolve_sprite_archive_by_name(table, task->archive_name);
    if( task->sprite_id < 0 )
    {
        TORIRS_ERR("Dat2SpriteLoadByName: archive '%s' not found in sprites table\n",
            task->archive_name);
        CacheProvider_SpriteNameMapPut(
            &task->bc->base, task->archive_name, CACHE_PROVIDER_SPRITE_ABSENT);
        PT_EXIT(&task->pt);
    }

    CacheProvider_SpriteNameMapPut(&task->bc->base, task->archive_name, task->sprite_id);

    TASK_AWAITEX_IF(
        &task->task, &task->pt, pass, CreateTask_Dat2SpriteLoad(&task->bc->base, task->sprite_id));

    PT_END(&task->pt);
}

static void
Task_Dat2SpriteLoadByName_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2SpriteLoadByName_VTable = {
    .step = Task_Dat2SpriteLoadByName_Step,
    .free = Task_Dat2SpriteLoadByName_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SpriteLoadByName(
    struct CacheProvider* provider,
    char const* archive_name)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2SpriteLoadByName* task;
    int existing_id;

    assert(provider);
    assert(archive_name);
    assert(archive_name[0] != '\0');

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    existing_id = CacheProvider_SpriteIdByName(provider, archive_name);
    if( existing_id >= 0 && CacheProvider_SpriteHas(provider, existing_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SpriteLoadByName_VTable;
    strcpy(task->task.name, "Dat2SpriteLoadByName");
    task->bc = dat2_buildcache;
    task->sprite_id = -1;
    strncpy(task->archive_name, archive_name, DAT2_SPRITE_NAME_MAX);
    task->archive_name[DAT2_SPRITE_NAME_MAX] = '\0';
    PT_INIT(&task->pt);
    return &task->task;
}
