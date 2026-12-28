/*
 * One of the archives of named files a dat1 cache keeps its records, art and
 * sounds in, made resident: the loader of anything in it awaits this first.
 */
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/store_read.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* `archive` is an RSCACHE_DAT1_CONFIG_*. */
static int
is_resident(
    struct Dat1BuildCache* bc,
    int archive)
{
    if( archive == RSCACHE_DAT1_CONFIG_TITLE_AND_FONTS )
        return bc->title_fonts_jagfile != NULL;
    if( archive == RSCACHE_DAT1_CONFIG_CONFIGS )
        return bc->config_jagfile != NULL;
    if( archive == RSCACHE_DAT1_CONFIG_MEDIA_2D )
        return bc->media_2d_graphics_jagfile != NULL;
    if( archive == RSCACHE_DAT1_CONFIG_VERSION_LIST )
        return bc->versionlist_jagfile != NULL;
    if( archive == RSCACHE_DAT1_CONFIG_TEXTURES )
        return bc->textures_jagfile != NULL;
    assert(archive == RSCACHE_DAT1_CONFIG_SOUND_EFFECTS);
    return bc->sounds_jagfile != NULL;
}

/* Takes `jagfile`. */
static void
keep(
    struct Dat1BuildCache* bc,
    int archive,
    struct RSCache_FileListDat* jagfile)
{
    if( archive == RSCACHE_DAT1_CONFIG_TITLE_AND_FONTS )
        dat1_buildcache_set_title_fonts_jagfile(bc, jagfile);
    else if( archive == RSCACHE_DAT1_CONFIG_CONFIGS )
        dat1_buildcache_set_config_jagfile(bc, jagfile);
    else if( archive == RSCACHE_DAT1_CONFIG_MEDIA_2D )
        dat1_buildcache_set_media_2d_graphics_jagfile(bc, jagfile);
    else if( archive == RSCACHE_DAT1_CONFIG_VERSION_LIST )
        dat1_buildcache_set_versionlist_jagfile(bc, jagfile);
    else if( archive == RSCACHE_DAT1_CONFIG_TEXTURES )
        dat1_buildcache_set_textures_jagfile(bc, jagfile);
    else
        dat1_buildcache_set_sounds_jagfile(bc, jagfile);
}

struct Task_Dat1JagfileLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    int archive;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat1JagfileLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat1JagfileLoad* const task = (struct Task_Dat1JagfileLoad*)task_base;
    struct RSCache_FileListDat* jagfile;

    PT_BEGIN(&task->pt);
    TASK_AWAIT_STORE(
        task,
        &task->bc->base,
        &task->read,
        CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_CONFIGS, task->archive));
    /* Another load of something in it may have made it resident meanwhile. */
    if( !is_resident(task->bc, task->archive) )
    {
        jagfile = StoreRead_Jagfile(&task->read);
        if( jagfile )
            keep(task->bc, task->archive, jagfile);
        else
            TORIRS_ERR("Failed to decode dat1 archive %d\n", task->archive);
    }
    StoreRead_End(&task->read);
    PT_END(&task->pt);
}

static void
Task_Dat1JagfileLoad_Free(struct ToriRS_Task* task_base)
{
    StoreRead_End(&((struct Task_Dat1JagfileLoad*)task_base)->read);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1JagfileLoad_VTable = {
    .step = Task_Dat1JagfileLoad_Step,
    .free = Task_Dat1JagfileLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1JagfileLoad(
    struct Dat1BuildCache* bc,
    int archive)
{
    struct Task_Dat1JagfileLoad* task;

    assert(bc);
    if( is_resident(bc, archive) )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1JagfileLoad_VTable;
    strcpy(task->task.name, "Dat1JagfileLoad");
    task->bc = bc;
    task->archive = archive;
    PT_INIT(&task->pt);
    return &task->task;
}
