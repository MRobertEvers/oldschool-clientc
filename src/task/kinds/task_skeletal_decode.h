#ifndef TASK_SKELETAL_DECODE_H
#define TASK_SKELETAL_DECODE_H

/*
 * SKELETAL DECODE: the matrices of a skeletal (Animaya) sequence, from the stored
 * group of its curves: unpacked, read, sampled, and baked over its rig, all in
 * steps of less than half a millisecond. What it unpacks is its own and goes as
 * soon as it is read.
 *
 * It gives three parts: all of the animation but its tracks, then its two tracks
 * (enum ToriDraw_SkeletalTrackId). None at all: it cannot be had.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriDraw_SkeletalAnim;
struct ToriDraw_SkeletalMake;
struct RSCache_Dat2AnimMayaDecode;
struct RSCache_Dat2SkeletalBase;

#define TASK_SKELETAL_DECODE_PARTS 3

struct TaskSkeletalDecodeIn
{
    struct TaskCacheProfile profile;
    int32_t seq_id;
    /* The group of the curves, how many files it has, and which of them. */
    int32_t group;
    int32_t file_count;
    int32_t file_index;
    /* The ticks the sequence can show, from the curves' first. */
    int32_t ticks;
};

struct TaskParcel*
TaskSkeletalDecode_In(
    struct RSCache const* profile,
    struct TaskSkeletalDecodeIn wanted);

/* The next part (taken) put into `*anim`, NULL before the first: the caller's
 * (ToriDraw_SkeletalAnimFree), whole after the last. A track stays in the memory it
 * came in. */
void
TaskSkeletalDecode_TakePart(
    struct TaskParcel* part,
    int number,
    struct ToriDraw_SkeletalAnim** anim);

enum ToriRS_TaskStep
TaskSkeletalDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskSkeletalDecode_Step(struct TaskSealed* self);

void
TaskSkeletalDecode_Free(void* state);

struct TaskSkeletalDecodeState
{
    /* What the next step does. */
    int stage;
    struct RSCache profile;
    struct RSCache_Unpack* unpack;
    uint8_t* unpacked;
    /* Of a group of several files: they, and `unpacked` is gone. */
    struct RSCache_FileList* files;
    struct RSCache_Dat2AnimMayaDecode* decode;
    struct RSCache_Dat2AnimMaya* maya;
    struct RSCache_Dat2Framemap* framemap;
    struct RSCache_Dat2SkeletalBase* rig;
    struct ToriDraw_SkeletalMake* make;
    /* A track being laid out in the part it will be. */
    struct TaskParcel* laying;
};

/* Its peak, for the largest of rev 243: 5.8 MB of matrices as they are made, and a
 * track of them as a part. */
#define TASK_SKELETAL_DECODE_KIND                                                                  \
    { .name = "skeletal decode",                                                                   \
      .state_bytes = sizeof(struct TaskSkeletalDecodeState),                                       \
      .peak_bytes = 10u * 1024u * 1024u,                                                           \
      .rounds_max = 2,                                                                             \
      .work_least = 20000u,                                                                        \
      .work_most = RSCACHE_UNPACK_SLICE,                                                           \
      .begin = TaskSkeletalDecode_Begin,                                                           \
      .step = TaskSkeletalDecode_Step,                                                             \
      .free = TaskSkeletalDecode_Free }

#endif
