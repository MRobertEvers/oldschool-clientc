#ifndef TASK_SEQUENCE_DECODE_H
#define TASK_SEQUENCE_DECODE_H

/*
 * SEQUENCE DECODE: a dat2 sequence as the animation that is drawn. A classic
 * one is frames of transforms over a framemap. A skeletal one (Animaya) is all
 * that its record says and no more: its matrices are SKELETAL DECODE's.
 *
 * Its record is the input: the group it is in is the client's, split already.
 * The rest is asked for: a classic one's frame archives, then its framemaps.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriDraw_Animation;

/* The most archives the frames of one sequence are in (no cache has one with
 * more than 13), and framemaps they use. */
#define TASK_SEQUENCE_ARCHIVES_MAX 24
#define TASK_SEQUENCE_MAPS_MAX 8

struct TaskSequenceDecodeIn
{
    struct TaskCacheProfile profile;
    int32_t seq_id;
    int32_t record_bytes;
    TaskOffset record;
    uint32_t reserved;
};

struct TaskParcel*
TaskSequenceDecode_In(
    struct RSCache const* profile,
    int seq_id,
    void const* record,
    int record_bytes);

/* The animation in the part, the caller's: one block (ToriDraw_AnimationFree). */
struct ToriDraw_Animation*
TaskSequenceDecode_Open(struct TaskParcel const* part);

enum ToriRS_TaskStep
TaskSequenceDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskSequenceDecode_Step(struct TaskSealed* self);

void
TaskSequenceDecode_Free(void* state);

struct TaskSequenceFrame;

struct TaskSequenceDecodeState
{
    /* What was asked for last. */
    int asked;
    struct RSCache profile;
    struct RSCache_Dat2ConfigSequence* seq;
    /* A frame each: where it is, once its archive has come. */
    struct TaskSequenceFrame* frames;
    int archives[TASK_SEQUENCE_ARCHIVES_MAX];
    struct RSCache_FileList* files[TASK_SEQUENCE_ARCHIVES_MAX];
    int archive_count;
    int maps[TASK_SEQUENCE_MAPS_MAX];
    int map_count;
};

/* Its peak: the frames as made and as a part. */
#define TASK_SEQUENCE_DECODE_KIND                                                                  \
    { .name = "sequence decode",                                                                   \
      .state_bytes = sizeof(struct TaskSequenceDecodeState),                                       \
      .peak_bytes = 14u * 1024u * 1024u,                                                           \
      .rounds_max = 2,                                                                             \
      .begin = TaskSequenceDecode_Begin,                                                           \
      .step = TaskSequenceDecode_Step,                                                             \
      .free = TaskSequenceDecode_Free }

#endif
