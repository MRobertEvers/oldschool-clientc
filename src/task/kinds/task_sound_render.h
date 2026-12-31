#ifndef TASK_SOUND_RENDER_H
#define TASK_SOUND_RENDER_H

/*
 * SOUND RENDER: a sound effect's synth record made into 8-bit PCM. Its input
 * carries the record, so it asks for nothing: whoever has a deadline for the
 * sound can have it run to its end on the spot.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stddef.h>
#include <stdint.h>

/* How much of a render one step does (RSCache_SoundRenderStep's budget, in
 * samples of work): a fraction of a millisecond of processor time natively,
 * whatever the effect. */
#define TASK_SOUND_RENDER_STEP_SAMPLES 4096

struct TaskSoundRenderIn
{
    struct TaskCacheProfile profile;
    /* 1: the record is trimmed already, by `queue_delay` ticks of lead-in. */
    int32_t trimmed;
    int32_t queue_delay;
    int32_t record_size;
    TaskOffset record;
};

enum TaskSoundRenderResult
{
    TASK_SOUND_RENDERED = 1,
    /* No audible tone: play nothing. */
    TASK_SOUND_NO_TONE,
    /* A compressed sample, not a synth record. */
    TASK_SOUND_IS_SAMPLE,
    /* It did not decode. */
    TASK_SOUND_NOT_DECODED,
};

struct TaskSoundRenderOut
{
    int32_t result;
    /* The lead-in the trim removed, in ticks. */
    int32_t queue_delay;
    /* How much of the record the decode read. */
    int32_t consumed;
    int32_t sample_rate;
    int32_t loop_start;
    int32_t loop_end;
    /* uint8_t each. */
    int32_t sample_count;
    TaskOffset samples;
};

/* What names the render of `sound_id`: the same one asked for twice is done
 * once, and a deadline finds it. */
static inline uint64_t
TaskSoundRender_Share(int sound_id)
{
    return (uint64_t)(uint32_t)sound_id + 1u;
}

/* The input for `record` (copied), as the cache stores it. */
struct TaskParcel*
TaskSoundRender_In(
    struct RSCache const* profile,
    char const* record,
    int record_size);

/* The input for an effect already trimmed by `queue_delay` ticks. */
struct TaskParcel*
TaskSoundRender_InTrimmed(
    struct RSCache const* profile,
    struct RSCache_SoundEffect const* effect,
    int queue_delay);

enum ToriRS_TaskStep
TaskSoundRender_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskSoundRender_Step(struct TaskSealed* self);

void
TaskSoundRender_Free(void* state);

void
TaskSoundRender_Prepare(void);

struct TaskSoundRenderState
{
    struct RSCache profile;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
    int queue_delay;
};

/* Its peak: the longest osrs242 effect renders to about 200 KB, from mixing
 * buffers of an int a sample. */
#define TASK_SOUND_RENDER_KIND                                                                     \
    { .name = "sound render",                                                                      \
      .state_bytes = sizeof(struct TaskSoundRenderState),                                          \
      .peak_bytes = 2u * 1024u * 1024u,                                                            \
      .rounds_max = 0,                                                                             \
      .begin = TaskSoundRender_Begin,                                                              \
      .step = TaskSoundRender_Step,                                                                \
      .free = TaskSoundRender_Free,                                                                \
      .prepare = TaskSoundRender_Prepare }

#endif
