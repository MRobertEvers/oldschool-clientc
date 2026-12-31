/* What the types of a cache of 2004 (dat1) are made from, for Configs: its archives of named files,
 * all at once, and then the frames of all animations. */
#include "configs/configs.h"
#include "datatypes/dat1_anim_frame.h"
#include "datatypes/dat1_config_component.h"
#include "datatypes/dat1_config_seq.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/store_read.h"
#include "game/cache_reader.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"
#include "ui/ifstore.h"

#include <assert.h>
#include <filelist.h>
#include <stdlib.h>
#include <string.h>

enum
{
    PERCENT_AFTER_ARCHIVES = 50, /* of the bar, by the time each part takes */
    PERCENT_AFTER_ANIMATIONS = 95,
    MAX_PARALLEL_READS = 32
};

/* Everything in them is asked for without looking whether it is there, so each has to be. The
 * sounds are not among them: a client without sound does without. */
static int const k_archives[] = {
    RSCACHE_DAT1_CONFIG_VERSION_LIST,    RSCACHE_DAT1_CONFIG_CONFIGS,
    RSCACHE_DAT1_CONFIG_TITLE_AND_FONTS, RSCACHE_DAT1_CONFIG_MEDIA_2D,
    RSCACHE_DAT1_CONFIG_TEXTURES,
};
#define ARCHIVES ((int)(sizeof(k_archives) / sizeof(k_archives[0])))

struct Task_ReadConfigs
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheReader* reader;
    struct Configs* configs;
    int pending; /* what was started together */
    int next;    /* file of frames */
};

/* ---- one archive that v3 reads only with its own loading screen: the interfaces ---- */

struct Task_ReadFile
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheReader* reader;
    struct Configs* configs;
    int table;
    int file;
    struct StoreRead read;
};

/* Kept packed, as v3 has it: a component is read when its interface is opened. */
static void
store_interfaces(struct Task_ReadFile* self)
{
    struct RSCache_FileListDat* const files = StoreRead_Jagfile(&self->read);
    int const at = files ? RSCache_FileListDatFindFileByName(files, "data") : -1;

    if( at < 0 )
    {
        TORIRS_ERR("cache: the cache has no interfaces\n");
        exit(1);
    }
    dat1_buildcache_set_interfaces_store(
        self->reader->mounts.dat1_bc,
        IfStore_NewDat1(
            (uint8_t const*)files->files[at],
            (size_t)files->file_sizes[at],
            RSCache_Dat1ConfigComponentForm(CacheProvider_Profile(self->reader->provider))));
    RSCache_FileListDatFree(files);
}

/* What stays of them is how long each is and where. A file of frames that the list names and nobody
 * has is no reason to stop: its sequences are not seen. */
static void
read_animation_frames(struct Task_ReadFile* self)
{
    struct RSCache_Dat1AnimBaseFrames* const frames = StoreRead_AnimBaseFrames(&self->read);

    for( int i = 0; frames && i < frames->frame_count; i++ )
    {
        Configs_SetFrameLength(self->configs, frames->frames[i].id, frames->frames[i].delay);
        Dat1Loaders_SetFrameFile(&self->reader->dat1_loaders, self->file, frames->frames[i].id);
    }
    if( frames )
        RSCache_Dat1AnimBaseFramesFree(frames);
    else
        TORIRS_ERR("cache: the animations' file %d is not there\n", self->file);
}

static enum ToriRS_TaskStep
read_file_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadFile* const self = (struct Task_ReadFile*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_STORE(
        self,
        self->reader->provider,
        &self->read,
        TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1, self->table, self->file));
    if( self->table == RSCACHE_DAT1_DISK_TABLE_ANIMATIONS )
        read_animation_frames(self);
    else
        store_interfaces(self);
    PT_END(&self->pt);
}

static void
read_file_free(struct ToriRS_Task* task)
{
    StoreRead_End(&((struct Task_ReadFile*)task)->read);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_Task*
create_read_file_task(
    struct Task_ReadConfigs* from,
    int table,
    int file)
{
    static struct ToriRS_TaskVTable const k_file = { .step = read_file_step,
                                                     .free = read_file_free };
    struct Task_ReadFile* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_file;
    strcpy(self->task.name, "ReadDat1File");
    self->reader = from->reader;
    self->configs = from->configs;
    self->table = table;
    self->file = file;
    PT_INIT(&self->pt);
    return &self->task;
}

/* ---- all ---- */

static void
check_archives(struct Dat1BuildCache* bc)
{
    if( !dat1_buildcache_get_versionlist_jagfile(bc) || !dat1_buildcache_get_config_jagfile(bc) ||
        !dat1_buildcache_get_title_fonts_jagfile(bc) ||
        !dat1_buildcache_get_media_2d_graphics_jagfile(bc) ||
        !dat1_buildcache_get_textures_jagfile(bc) )
    {
        TORIRS_ERR("cache: the cache lacks one of its archives, named above\n");
        exit(1);
    }
}

static void
set_configs_files(struct Task_ReadConfigs* self)
{
    struct Dat1BuildCache* const bc = self->reader->mounts.dat1_bc;
    struct ConfigsDat1Files const files = {
        .config_archive = dat1_buildcache_get_config_jagfile(bc),
        .loc_index = dat1_buildcache_get_loc_index(bc),
        .sequences = dat1_buildcache_get_seq_list(bc),
        .spotanims = dat1_buildcache_get_spotanim_list(bc),
        .interfaces = dat1_buildcache_get_interfaces_store(bc),
    };

    Configs_SetDat1Files(self->configs, &files);
}

/* The next one that the list has. -1: there are no more. */
static int
find_next_animation_file(struct Task_ReadConfigs* self)
{
    int count = 0;
    uint16_t const* const versions =
        dat1_buildcache_get_anim_versions(self->reader->mounts.dat1_bc, &count);

    while( self->next < count && versions[self->next] == 0 )
        self->next++;
    self->reader->configs_percent =
        PERCENT_AFTER_ARCHIVES +
        (count > 0 ? self->next * (PERCENT_AFTER_ANIMATIONS - PERCENT_AFTER_ARCHIVES) / count : 0);
    return self->next < count ? self->next++ : -1;
}

/* How long a sequence's frames are is said in the frames themselves, and in which file a frame is,
 * nowhere: the servers of today write an empty list of that. So all are read here, as the client of
 * 2004 does it: 289 has some 300 files. The client of 2004 keeps them. */
static bool
start_animation_reads(struct Task_ReadConfigs* self)
{
    int file = -1;

    while( self->pending < MAX_PARALLEL_READS && (file = find_next_animation_file(self)) >= 0 )
        (void)Task_Spawn(
            &self->task,
            create_read_file_task(self, RSCACHE_DAT1_DISK_TABLE_ANIMATIONS, file),
            &self->pending);
    return self->pending > 0;
}

static enum ToriRS_TaskStep
read_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadConfigs* const self = (struct Task_ReadConfigs*)task;
    struct CacheReader* const r = self->reader;
    struct Dat1BuildCache* const bc = r->mounts.dat1_bc;

    PT_BEGIN(&self->pt);
    for( int i = 0; i < ARCHIVES; i++ )
        (void)Task_Spawn(task, CreateTask_Dat1JagfileLoad(bc, k_archives[i]), &self->pending);
    (void)Task_Spawn(
        task,
        create_read_file_task(
            self, RSCACHE_DAT1_DISK_TABLE_CONFIGS, RSCACHE_DAT1_CONFIG_INTERFACES),
        &self->pending);
    while( self->pending > 0 )
    {
        r->configs_percent =
            PERCENT_AFTER_ARCHIVES * (ARCHIVES + 1 - self->pending) / (ARCHIVES + 1);
        TASK_AWAIT_COUNT_DROP(self, TORIRS_TASK_WAIT_JOIN, &self->pending);
    }
    check_archives(bc);
    set_configs_files(self);
    dat1_buildcache_idks_init_from_config_jagfile(bc); /* for v3's own loaders */
    /* All ground at once: the file has no index. */
    TASK_AWAIT_TASK_IF(self, CreateTask_Dat1FlotypeLoad(r->provider, 0));
    while( start_animation_reads(self) )
        TASK_AWAIT_COUNT_DROP(self, TORIRS_TASK_WAIT_JOIN, &self->pending);
    CacheReader_SetConfigsTables(r, self->configs);
    r->configs_percent = 100;
    PT_END(&self->pt);
}

static void
read_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Assets(), task);
}

struct ToriRS_Task*
CreateTask_ReadConfigsDat1(
    struct CacheReader* reader,
    struct Configs* configs)
{
    static struct ToriRS_TaskVTable const k_read = { .step = read_step, .free = read_free };
    struct Task_ReadConfigs* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read;
    strcpy(self->task.name, "ReadConfigsDat1");
    self->reader = reader;
    self->configs = configs;
    PT_INIT(&self->pt);
    return &self->task;
}
