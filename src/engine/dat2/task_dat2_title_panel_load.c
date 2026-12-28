#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"
#include "engine/title_panel.h"
#include "engine/torirs_types.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * The modern lane's title backdrop.
 *
 * Same picture and same assembly as the old lane -- half a screen, mirrored --
 * but a different address: OldSchool keeps it in the BINARY table under the
 * name `title.jpg` rather than as a member of a jagfile. That difference is
 * the entire reason this task exists beside the dat1 one; the composite itself
 * is shared (engine/title_panel.h), because the reference builds it the same
 * way in both eras.
 */

/** Which composite the archive's bytes are built into. */
enum Dat2TitlePanelKind
{
    /** title.jpg: ToriRS_TitlePanelFromJpeg. */
    DAT2_TITLE_PANEL_JPEG,
    /** titlewide.png: ToriRS_TitleWidePanelFromPng. */
    DAT2_TITLE_PANEL_WIDE_PNG,
};

struct Task_Dat2TitlePanelLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    enum Dat2TitlePanelKind kind;
    /** Binary-table archive name, from revconfig `archive=`. */
    char archive_name[64];
    /** Provider name the composited panel is registered under. */
    char sprite_name[64];
    int archive_id;
    struct StoreRead read;
};

static int
resolve_by_name(
    struct RSCache_ReferenceTable* table,
    char const* name)
{
    char buf[64];
    int name_hash;

    assert(table);
    assert(name);
    snprintf(buf, sizeof(buf), "%s", name);
    name_hash = RSCache_ArchiveNameHashDat2(buf);
    for( int i = 0; i < table->archive_count; i++ )
    {
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    }
    return -1;
}

static enum ToriRS_TaskStep
Task_Dat2TitlePanelLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2TitlePanelLoad* task = (struct Task_Dat2TitlePanelLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct ToriRS_Sprite* sprite = NULL;
    int sprite_id;

    PT_BEGIN(&task->pt);

    if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_BINARY) )
    {
        RSCache_IO_Dat2ReferenceTableLoad(io, 0, RSCACHE_DAT2_TABLE_BINARY);
        TASK_AWAIT_READ(&task->pt, io);

        table = RSCache_IO_Dat2ReferenceTableDecode(io, 0);
        if( !table )
        {
            TORIRS_ERR("title panel: no binary reference table in this cache\n");
            PT_EXIT(&task->pt);
        }
        dat2_buildcache_reference_table_add(task->bc, RSCACHE_DAT2_TABLE_BINARY, table);
    }

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_BINARY);
    assert(table);

    task->archive_id = resolve_by_name(table, task->archive_name);
    if( task->archive_id < 0 )
    {
        TORIRS_ERR("title panel: binary table has no '%s'\n", task->archive_name);
        PT_EXIT(&task->pt);
    }

    /* Decoded here: it is one picture a session, which the boot is waiting for,
     * and a sealed task would put a JPEG decoder in the worker for it. */
    STORE_READ(&task->task, &task->pt, io, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_BINARY, task->archive_id));
    archive = StoreRead_Dat2(&task->read);
    if( archive && task->kind == DAT2_TITLE_PANEL_WIDE_PNG )
        sprite = ToriRS_TitleWidePanelFromPng(archive->data, archive->data_size);
    else if( archive )
        sprite = ToriRS_TitlePanelFromJpeg(archive->data, archive->data_size);
    StoreRead_End(&task->read);
    if( !sprite )
    {
        TORIRS_ERR(
            "title panel: '%s' did not decode as a %s\n", task->archive_name,
            task->kind == DAT2_TITLE_PANEL_WIDE_PNG ? "PNG" : "JPEG");
        PT_EXIT(&task->pt);
    }

    strncpy(sprite->name, task->sprite_name, sizeof(sprite->name) - 1);
    sprite_id = CACHE_PROVIDER_SPRITE_TITLE_PANEL;
    CacheProvider_SpriteAdd(&task->bc->base, sprite_id, sprite);
    CacheProvider_SpriteNameMapPut(&task->bc->base, task->sprite_name, sprite_id);

    PT_END(&task->pt);
}

static void
Task_Dat2TitlePanelLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2TitlePanelLoad_VTable = {
    .step = Task_Dat2TitlePanelLoad_Step,
    .free = Task_Dat2TitlePanelLoad_Free,
};

static struct ToriRS_Task*
dat2_title_panel_task(
    struct CacheProvider* provider,
    char const* archive_name,
    char const* sprite_name,
    enum Dat2TitlePanelKind kind)
{
    struct Task_Dat2TitlePanelLoad* task;

    assert(provider);
    assert(archive_name && archive_name[0]);
    assert(sprite_name && sprite_name[0]);

    if( CacheProvider_SpriteIdByName(provider, sprite_name) >= 0 )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2TitlePanelLoad_VTable;
    strcpy(task->task.name, "Dat2TitlePanelLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    task->kind = kind;
    strncpy(task->archive_name, archive_name, sizeof(task->archive_name) - 1);
    strncpy(task->sprite_name, sprite_name, sizeof(task->sprite_name) - 1);
    task->archive_id = -1;
    PT_INIT(&task->pt);
    return &task->task;
}

struct ToriRS_Task*
CreateTask_Dat2TitlePanelLoad(
    struct CacheProvider* provider,
    char const* archive_name,
    char const* sprite_name)
{
    return dat2_title_panel_task(provider, archive_name, sprite_name, DAT2_TITLE_PANEL_JPEG);
}

struct ToriRS_Task*
CreateTask_Dat2TitleWidePanelLoad(
    struct CacheProvider* provider,
    char const* archive_name,
    char const* sprite_name)
{
    return dat2_title_panel_task(provider, archive_name, sprite_name, DAT2_TITLE_PANEL_WIDE_PNG);
}
