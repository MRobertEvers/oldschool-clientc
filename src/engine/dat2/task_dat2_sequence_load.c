#include "engine/dat2/task_dat2_sequence_load.h"

#include "task/asyncio.h"
#include "task/workers/task_workers.h"
#include "task/kinds/task_sequence_decode.h"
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
    struct SealedAnswer answer;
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

/* The decode of the record; NULL: the cache has no such record. */
static struct ToriRS_Task*
create_decode(struct Task_Dat2SequenceLoad* self)
{
    int const at = self->group ? Dat2Group_IndexOf(self->group, self->file_id) : -1;

    if( at < 0 )
        return NULL;
    return CreateTask_SealedNow(self->provider->task_workers, TASK_KIND_SEQUENCE_DECODE, (uint64_t)self->seq_id + 1u,
        TaskSequenceDecode_In(CacheProvider_Profile(self->provider), self->seq_id, Dat2Group_Member(self->group, at),
            Dat2Group_MemberSize(self->group, at)),
        &self->answer);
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
        if( anim && anim->is_skeletal )
            TORIRS_LOG("seq_load: seq=%d skeletal curves=%d ticks=%d play=%d\n", self->seq_id,
                anim->skeletal_id >> 16, anim->skeletal_ticks, anim->frame_count);
        else if( !anim )
            TORIRS_LOG("seq_load: seq=%d unavailable\n", self->seq_id);
    }
    if( !anim )
        anim = TORIDRAW_CALLOC(1, sizeof(*anim));
    assert(anim);
    ToriDraw_SceneAnimationAdd(self->scene, self->seq_id, anim);
}

static enum ToriRS_TaskStep
Task_Dat2SequenceLoad_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2SequenceLoad* self = (struct Task_Dat2SequenceLoad*)base;
    struct ToriRS_Task* decode;
    struct TaskParcel* part;

    PT_BEGIN(&self->pt);
    find_record(self);
    /* The group stays split in the LRU, so a run of sequence loads out of the
     * same group pays the split once instead of once per id -- which for the
     * OSRS layout (every sequence in one group) was a malloc per sequence in
     * the cache, per lookup. */
    TASK_AWAIT_GROUP(self, (struct Dat2BuildCache*)self->provider, self->group_table, self->group_id, self->group);
    decode = create_decode(self);
    if( !decode )
    {
        add_to_scene(self, NULL);
        PT_EXIT(&self->pt);
    }
    TASK_AWAIT_TASK(self, decode);
    part = self->answer.part;
    /* A loc change and its LOC_ANIM in one tick load one sequence twice: they
     * share the decode, and the first registered it. */
    if( !ToriDraw_SceneAnimationHas(self->scene, self->seq_id) )
        add_to_scene(self, part ? TaskSequenceDecode_Open(part) : NULL);
    TaskParcel_Free(part);
    PT_END(&self->pt);
}

static void
Task_Dat2SequenceLoad_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Assets(), base);
}

static struct ToriRS_TaskVTable Task_Dat2SequenceLoad_VTable = {
    .step = Task_Dat2SequenceLoad_Step,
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
