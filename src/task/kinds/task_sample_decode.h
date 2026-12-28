#ifndef TASK_SAMPLE_DECODE_H
#define TASK_SAMPLE_DECODE_H

/*
 * SAMPLE DECODE: audio samples made into 16-bit PCM, a part a sample, in the
 * order of the input. One task takes a list, so everything is asked for in one
 * message. What Vorbis samples share is their setup, 0.12 ms to parse: it stays
 * parsed for as long as the thread's archive holds its bytes.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stddef.h>
#include <stdint.h>

/* The most samples one task takes: its asks are these and the setup. */
#define TASK_SAMPLES_MAX (TASK_ASKS_MAX - 1)

/* What a parsed setup holds (150 KB for the OSRS one). */
#define TASK_SAMPLE_SETUP_BYTES (160u * 1024u)

/* Vorbis frames a step. */
#define TASK_SAMPLE_DECODE_STEP_FRAMES 4096

struct TaskSampleId
{
    /* 1: a sound effect's record, rendered whole with its lead-in and widened
     * to 16 bits (a song's percussion). 0: a Vorbis blob of the music samples
     * table, decoded against the setup. */
    int32_t effect;
    int32_t id;
};

struct TaskSampleDecodeIn
{
    struct TaskCacheProfile profile;
    /* The setup's archive in the music samples table. */
    int32_t setup_id;
    int32_t count;
    struct TaskSampleId samples[TASK_SAMPLES_MAX];
};

enum TaskSampleDecodeResult
{
    TASK_SAMPLE_DECODED = 1,
    /* The cache has no such sample. */
    TASK_SAMPLE_ABSENT,
    /* The setup is absent, or did not decode. */
    TASK_SAMPLE_NO_SETUP,
    TASK_SAMPLE_NOT_DECODED,
};

/* A part. */
struct TaskSampleDecodeOut
{
    struct TaskSampleId sample;
    int32_t result;
    int32_t sample_rate;
    int32_t loop_start;
    int32_t loop_end;
    int32_t loop;
    /* int16_t each. */
    int32_t sample_count;
    TaskOffset samples;
    int32_t reserved;
};

struct TaskParcel*
TaskSampleDecode_In(
    struct RSCache const* profile,
    int setup_id,
    struct TaskSampleId const* samples,
    int count);

enum ToriRS_TaskStep
TaskSampleDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskSampleDecode_Step(struct TaskSealed* self);

void
TaskSampleDecode_Free(void* state);

struct TaskSampleDecodeState
{
    struct RSCache profile;
    /* The setup's answer; -1: no sample needs one. */
    int setup_at;
    int setup_tried;
    /* The sample in hand, and its part, which a Vorbis one is decoded into. */
    int at;
    struct RSCache_VorbisSampleDecode* vorbis;
    struct TaskParcel* part;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
};

/* Its peak: the longest recorded effect of rev 727 decodes to 4.4 MB. A
 * song's samples are at most 792 KB each, one at a time, and under 1 MB
 * together as they are stored. */
#define TASK_SAMPLE_DECODE_KIND                                                                    \
    { .name = "sample decode",                                                                     \
      .state_bytes = sizeof(struct TaskSampleDecodeState),                                         \
      .peak_bytes = 6u * 1024u * 1024u,                                                            \
      .rounds_max = 1,                                                                             \
      .begin = TaskSampleDecode_Begin,                                                             \
      .step = TaskSampleDecode_Step,                                                               \
      .free = TaskSampleDecode_Free }

#endif
