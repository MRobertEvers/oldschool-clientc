/*
 * The matrices of a skeletal sequence, for the scene that has the sequence. Hundreds
 * of kilobytes made from hundreds more, so nobody waits for it: the task lives on
 * the load queue, and its work is done in steps when a frame has time, or by the
 * worker (coop/kinds/coop_skeletal_decode.h).
 */
#include "engine/dat2/dat2_tasks.h"

#include "asyncio.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_skeletal_decode.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

struct Task_Dat2SkeletalLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct ToriDraw_Scene* scene;
    int seq_id;
    int pending;
    int part_number;
    struct CoopJob job;
    struct ToriDraw_SkeletalAnim* made;
};

/* 1: the decode is under way. 0: the cache has no such file. */
static int
start_decode(struct Task_Dat2SkeletalLoad* self)
{
    struct ToriDraw_Animation const* const anim = ToriDraw_SceneAnimationGet(self->scene, self->seq_id);
    struct RSCache_ReferenceTable* const listing =
        dat2_buildcache_reference_table_get(self->bc, RSCACHE_DAT2_TABLE_ANIMAYAS);
    struct CoopSkeletalDecodeIn wanted = { .seq_id = self->seq_id,
        .group = anim->skeletal_id >> 16 & 0xFFFF,
        .file_index = -1,
        .ticks = anim->skeletal_ticks };

    if( !listing || wanted.group >= listing->archive_count ||
        !RSCache_ReferenceTableHasArchive(listing, wanted.group) )
        return 0;
    wanted.file_count = RSCache_ReferenceTableChildCount(listing, wanted.group);
    for( int i = 0; i < wanted.file_count; i++ )
        if( RSCache_ReferenceTableChildId(listing, wanted.group, i) == (anim->skeletal_id & 0xFFFF) )
            wanted.file_index = i;
    if( wanted.file_index < 0 )
        return 0;
    CoopJob_Start(self->bc->base.coop, &self->task, &self->job, COOP_KIND_SKELETAL_DECODE,
        (uint64_t)self->seq_id + 1u, CoopSkeletalDecode_In(CacheProvider_Profile(&self->bc->base), wanted));
    return 1;
}

static enum ToriRS_TaskStep
Task_Dat2SkeletalLoad_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2SkeletalLoad* self = (struct Task_Dat2SkeletalLoad*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    if( !dat2_buildcache_reference_table_has(self->bc, RSCACHE_DAT2_TABLE_ANIMAYAS) )
    {
        Assets_Await(self->bc->assets, AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_ANIMAYAS, 0),
            &self->pending);
        TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    }
    if( !start_decode(self) )
    {
        TORIRS_LOG("skeletal: sequence %d has no curves in this cache\n", self->seq_id);
        PT_EXIT(&self->pt);
    }
    for( self->part_number = 0; self->part_number < COOP_SKELETAL_DECODE_PARTS; self->part_number++ )
    {
        COOP_AWAIT_PART(&self->pt, &self->job);
        {
            struct CoopParcel* const part = CoopJob_TakePart(&self->job);

            if( !part )
            {
                TORIRS_LOG("skeletal: sequence %d did not decode\n", self->seq_id);
                PT_EXIT(&self->pt);
            }
            CoopSkeletalDecode_TakePart(part, self->part_number, &self->made);
        }
    }
    ToriDraw_SceneSkeletalSet(self->scene, self->seq_id, self->made);
    self->made = NULL;
    PT_END(&self->pt);
}

static void
Task_Dat2SkeletalLoad_Free(struct ToriRS_Task* base)
{
    struct Task_Dat2SkeletalLoad* self = (struct Task_Dat2SkeletalLoad*)base;

    if( self->pending > 0 )
        Assets_Unjoin(self->bc->assets, &self->pending);
    CoopJob_End(&self->job);
    ToriDraw_SkeletalAnimFree(self->made);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable Task_Dat2SkeletalLoad_VTable = {
    .step = Task_Dat2SkeletalLoad_Step,
    .free = Task_Dat2SkeletalLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SkeletalLoad(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int seq_id)
{
    struct ToriDraw_Animation const* anim;
    struct Task_Dat2SkeletalLoad* task;

    assert(provider);
    assert(scene);
    anim = ToriDraw_SceneAnimationGet(scene, seq_id);
    assert(anim);
    assert(anim->is_skeletal);
    if( anim->skeletal )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2SkeletalLoad_VTable;
    strncpy(task->task.name, "Dat2SkeletalLoad", sizeof(task->task.name) - 1);
    task->bc = (struct Dat2BuildCache*)provider;
    task->scene = scene;
    task->seq_id = seq_id;
    PT_INIT(&task->pt);
    return &task->task;
}
