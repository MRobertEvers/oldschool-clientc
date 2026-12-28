#ifndef COOP_SEQUENCE_DECODE_H
#define COOP_SEQUENCE_DECODE_H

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
#define COOP_SEQUENCE_ARCHIVES_MAX 24
#define COOP_SEQUENCE_MAPS_MAX 8

struct CoopSequenceDecodeIn
{
    struct CoopProfile profile;
    int32_t seq_id;
    int32_t record_bytes;
    CoopOffset record;
    uint32_t reserved;
};

struct CoopParcel*
CoopSequenceDecode_In(
    struct RSCache const* profile,
    int seq_id,
    void const* record,
    int record_bytes);

/* The animation in the part, the caller's: one block (ToriDraw_AnimationFree). */
struct ToriDraw_Animation*
CoopSequenceDecode_Open(struct CoopParcel const* part);

enum ToriRS_TaskStep
CoopSequenceDecode_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopSequenceDecode_Step(struct CoopSealed* self);

void
CoopSequenceDecode_Free(void* state);

struct CoopSequenceFrame;

struct CoopSequenceDecodeState
{
    /* What was asked for last. */
    int asked;
    struct RSCache profile;
    struct RSCache_Dat2ConfigSequence* seq;
    /* A frame each: where it is, once its archive has come. */
    struct CoopSequenceFrame* frames;
    int archives[COOP_SEQUENCE_ARCHIVES_MAX];
    struct RSCache_FileList* files[COOP_SEQUENCE_ARCHIVES_MAX];
    int archive_count;
    int maps[COOP_SEQUENCE_MAPS_MAX];
    int map_count;
};

/* Its peak: the frames as made and as a part. */
#define COOP_SEQUENCE_DECODE_KIND                                                                  \
    { .name = "sequence decode",                                                                   \
      .state_bytes = sizeof(struct CoopSequenceDecodeState),                                       \
      .peak_bytes = 14u * 1024u * 1024u,                                                           \
      .rounds_max = 2,                                                                             \
      .begin = CoopSequenceDecode_Begin,                                                           \
      .step = CoopSequenceDecode_Step,                                                             \
      .free = CoopSequenceDecode_Free }

#endif
