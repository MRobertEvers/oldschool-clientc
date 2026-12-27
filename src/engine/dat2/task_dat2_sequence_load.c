#include "engine/dat2/task_dat2_sequence_load.h"

#include "asyncio.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_sequence_decode.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_await.h"
#include "log/torirs_log.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"
#include "torirs_env.h"

#include <assert.h>
#include <string.h>

struct Task_Dat2SequenceLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    struct ToriDraw_Scene* scene;
    int seq_id;
    /* The group its record is in, which the buildcache owns, split. */
    struct Dat2Group const* group;
    int group_table;
    int group_id;
    int file_id;
    struct CoopJob job;
};

/*
 * Where the record is depends on the era (same story as loc/npc):
 *   OSRS -- config table group 12, file id == seq id
 *   RS2  -- table 20, sharded 128 per group
 */
static void
find_record(struct Task_Dat2SequenceLoad* self)
{
    struct RSCache_RecordAddress const addr =
        RSCache_RecordAddressFor(CacheProvider_Profile(self->provider), RSCACHE_TYPE_SEQUENCE);

    self->group_table = addr.group_shift ? addr.table : RSCACHE_DAT2_TABLE_CONFIGS;
    self->group_id = addr.group_shift ? self->seq_id >> addr.group_shift : RSCACHE_DAT2_CONFIG_KIND_SEQUENCE;
    self->file_id = addr.group_shift ? self->seq_id & addr.file_mask : self->seq_id;
}

/* 1: the decode is under way. 0: the cache has no such record. */
static int
start_decode(struct Task_Dat2SequenceLoad* self)
{
    int const at = self->group ? Dat2Group_IndexOf(self->group, self->file_id) : -1;

    if( at < 0 )
        return 0;
    CoopJob_StartNow(self->provider->coop, &self->task, &self->job, COOP_KIND_SEQUENCE_DECODE,
        (uint64_t)self->seq_id + 1u,
        CoopSequenceDecode_In(CacheProvider_Profile(self->provider), self->seq_id, Dat2Group_Member(self->group, at),
            Dat2Group_MemberSize(self->group, at)));
    return 1;
}

/*
 * What was made, or, for a sequence that cannot be had, an animation with
 * nothing in it: the tick driver (UITreeAnim) can then tell "unavailable" from
 * "still loading" without guessing from queue state, and does not ask again.
 */
static void
add_to_scene(
    struct Task_Dat2SequenceLoad const* self,
    struct ToriDraw_Animation* anim)
{
    if( torirs_env_anim_debug() )
    {
        if( anim && anim->skeletal )
            TORIRS_LOG("seq_load: seq=%d skeletal rig=%d bones=%d baked=%d play=%d\n", self->seq_id,
                anim->skeletal->base_id, anim->skeletal->bone_count, anim->skeletal->frame_count, anim->frame_count);
        else if( !anim )
            TORIRS_LOG("seq_load: seq=%d unavailable\n", self->seq_id);
    }
    if( !anim )
        anim = TORIDRAW_CALLOC(1, sizeof(*anim));
    assert(anim);
    ToriDraw_SceneAnimationAdd(self->scene, self->seq_id, anim);
}

static int
Task_Dat2SequenceLoad_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2SequenceLoad* self = (struct Task_Dat2SequenceLoad*)base;
    struct CoopParcel* part;

    PT_BEGIN(&self->pt);
    find_record(self);
    /* The group stays split in the LRU, so a run of sequence loads out of the
     * same group pays the split once instead of once per id -- which for the
     * OSRS layout (every sequence in one group) was a malloc per sequence in
     * the cache, per lookup. */
    DAT2_GROUP_AWAIT(&self->pt, io, 0, ((struct Dat2BuildCache*)self->provider)->group_cache, self->group_table,
        self->group_id, self->group);
    if( !start_decode(self) )
    {
        add_to_scene(self, NULL);
        PT_EXIT(&self->pt);
    }
    COOP_AWAIT_PART(&self->pt, &self->job);
    part = CoopJob_TakePart(&self->job);
    /* A loc change and its LOC_ANIM in one tick load one sequence twice: they
     * share the decode, and the first registered it. */
    if( !ToriDraw_SceneAnimationHas(self->scene, self->seq_id) )
        add_to_scene(self, part ? CoopSequenceDecode_Open(part) : NULL);
    CoopParcel_Free(part);
    PT_END(&self->pt);
}

static void
Task_Dat2SequenceLoad_Free(struct ToriRS_Task* base)
{
    CoopJob_End(&((struct Task_Dat2SequenceLoad*)base)->job);
    ToriMem_Free(ToriMem_Assets(), base);
}

static struct ToriRS_TaskVTable Task_Dat2SequenceLoad_VTable = {
    .run = Task_Dat2SequenceLoad_Run,
    .free = Task_Dat2SequenceLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2SequenceLoad(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int seq_id)
{
    struct Task_Dat2SequenceLoad* task;
    assert(provider && scene);
    if( seq_id < 0 || ToriDraw_SceneAnimationHas(scene, seq_id) )
        return NULL;
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    task->task.vtable = &Task_Dat2SequenceLoad_VTable;
    strncpy(task->task.name, "Dat2SequenceLoad", sizeof(task->task.name) - 1);
    task->provider = provider;
    task->scene = scene;
    task->seq_id = seq_id;
    PT_INIT(&task->pt);
    return &task->task;
}
