/* Loads an animation of a cache of 2004 (dat1) for Scene.
 *
 * A sequence names its frames by number, and a file of the cache has the frames of one skeleton. In
 * which file a frame is, the cache does not say. So startup reads every file once and only the
 * numbers stay here: the frames themselves would be 3.5 MB, beside the copy that Scene makes of
 * each sequence that it shows. The files of a sequence are read again when it is loaded, and freed
 * when no load needs them any more. */
#include "datatypes/dat1_anim_frame.h"
#include "datatypes/dat1_config_seq.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/store_read.h"
#include "game/cache_reader.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

void
Dat1Loaders_SetFrameFile(
    struct Dat1Loaders* loaders,
    int file,
    int frame)
{
    if( frame < 0 )
        return;
    if( frame >= loaders->frame_cap )
    {
        int const cap = frame + 1024;

        loaders->frame_files = ToriMem_Realloc(
            ToriMem_Assets(), loaders->frame_files, (size_t)cap * sizeof(*loaders->frame_files));
        assert(loaders->frame_files);
        memset(
            loaders->frame_files + loaders->frame_cap,
            0,
            (size_t)(cap - loaders->frame_cap) * sizeof(*loaders->frame_files));
        loaders->frame_cap = cap;
    }
    assert(file >= 0);
    assert(file < UINT16_MAX);
    loaders->frame_files[frame] = (uint16_t)(file + 1);
}

struct Task_LoadDat1Animation
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    struct ToriDraw_Scene* scene;
    int sequence;
    int next; /* frame to look at */
    int file; /* that is being read */
    struct StoreRead read;
};

static struct Dat1Loaders*
get_loaders(struct Task_LoadDat1Animation const* self)
{
    return (struct Dat1Loaders*)self->provider->vtable;
}

/* A file that has a frame of the sequence and is not in memory. -1: there is none. */
static int
find_next_file(struct Task_LoadDat1Animation* self)
{
    struct Dat1BuildCache* const cache = (struct Dat1BuildCache*)self->provider;
    struct Dat1Loaders const* const loaders = get_loaders(self);
    struct RSCache_Dat1ConfigSeqList const* const all = dat1_buildcache_get_seq_list(cache);
    struct RSCache_Dat1ConfigSeq const* const sequence =
        self->sequence < all->seqs_count ? &all->seqs[self->sequence] : NULL;

    for( ; sequence && sequence->frames && self->next < sequence->frame_count; self->next++ )
    {
        int const frame = sequence->frames[self->next];
        int const file =
            frame >= 0 && frame < loaders->frame_cap ? loaders->frame_files[frame] - 1 : -1;

        if( file >= 0 && !dat1_buildcache_animbaseframes_get(cache, file) )
            return file;
    }
    return -1;
}

/* Another load may have read the same file meanwhile, and made its animation of it. */
static void
store_frames(struct Task_LoadDat1Animation* self)
{
    struct Dat1BuildCache* const cache = (struct Dat1BuildCache*)self->provider;
    struct RSCache_Dat1AnimBaseFrames* const frames = StoreRead_AnimBaseFrames(&self->read);

    StoreRead_End(&self->read);
    if( !frames )
    {
        TORIRS_ERR("cache: the animations' file %d is not there any more\n", self->file);
        self->next++;
    }
    else if( dat1_buildcache_animbaseframes_get(cache, self->file) )
        RSCache_Dat1AnimBaseFramesFree(frames);
    else
        dat1_buildcache_animbaseframes_add(cache, self->file, frames);
}

static enum ToriRS_TaskStep
load_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoadDat1Animation* const self = (struct Task_LoadDat1Animation*)task;

    PT_BEGIN(&self->pt);
    while( (self->file = find_next_file(self)) >= 0 )
    {
        TASK_AWAIT_STORE(
            self,
            self->provider,
            &self->read,
            TaskArchiveBytes_SpaceKey(
                TASK_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_ANIMATIONS, self->file));
        store_frames(self);
    }
    TASK_AWAIT_TASK_IF(
        self, CreateTask_Dat1SequenceLoad(self->provider, self->scene, self->sequence));
    PT_END(&self->pt);
}

/* v3 leaves its table of where each frame is as it was, and its loader takes what is in there for a
 * frame that is in memory. */
static void
free_animation_files(struct Dat1BuildCache* cache)
{
    dat1_buildcache_animbaseframes_cleanup(cache);
    if( cache->anim_frame_dir )
        memset(
            cache->anim_frame_dir,
            0,
            (size_t)cache->anim_frame_dir_cap * sizeof(*cache->anim_frame_dir));
}

static void
load_free(struct ToriRS_Task* task)
{
    struct Task_LoadDat1Animation* const self = (struct Task_LoadDat1Animation*)task;
    struct Dat1Loaders* const loaders = get_loaders(self);

    StoreRead_End(&self->read);
    assert(loaders->animation_loads > 0);
    if( --loaders->animation_loads == 0 )
        free_animation_files((struct Dat1BuildCache*)self->provider);
    ToriMem_Free(ToriMem_Assets(), task);
}

struct ToriRS_Task*
CreateTask_LoadDat1Animation(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int sequence)
{
    static struct ToriRS_TaskVTable const k_load = { .step = load_step, .free = load_free };
    struct Task_LoadDat1Animation* self;

    if( sequence < 0 || ToriDraw_SceneAnimationHas(scene, sequence) )
        return NULL;
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_load;
    strcpy(self->task.name, "LoadDat1Animation");
    self->provider = provider;
    self->scene = scene;
    self->sequence = sequence;
    get_loaders(self)->animation_loads++;
    PT_INIT(&self->pt);
    return &self->task;
}
