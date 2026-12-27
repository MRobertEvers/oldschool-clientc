#ifndef COOP_SEQUENCE_DECODE_H
#define COOP_SEQUENCE_DECODE_H

/*
 * SEQUENCE DECODE: a dat2 sequence as the animation that is drawn. A classic
 * one is frames of transforms over a framemap; a skeletal one (Animaya) is
 * curves over a rig, sampled here into matrices.
 *
 * Its record is the input: the group it is in is the client's, split already.
 * The rest is asked for: a classic one's frame archives, then its framemaps; a
 * skeletal one's curves, then its rig.
 */

#include "coop/coop_sealed.h"
#include "taskworker/taskworker_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriDraw_Animation;

/* The most archives the frames of one sequence are in (no cache has one with
 * more than 13), and framemaps they use. */
#define COOP_SEQUENCE_ARCHIVES_MAX 24
#define COOP_SEQUENCE_MAPS_MAX 8

struct CoopSequenceDecodeIn
{
    struct TaskWorker_WireProfile profile;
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

enum CoopStep
CoopSequenceDecode_Step(struct CoopSealed* self);

void
CoopSequenceDecode_Drop(void* state);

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
    struct RSCache_Dat2AnimMaya* maya;
};

/* Its peak: the largest of rev 242 is 6 MB of matrices, held as made and as a
 * part. */
#define COOP_SEQUENCE_DECODE_KIND                                                                  \
    {                                                                                              \
        .name = "sequence decode", .state_bytes = sizeof(struct CoopSequenceDecodeState),          \
        .peak_bytes = 14u * 1024u * 1024u, .rounds_max = 2, .step = CoopSequenceDecode_Step,       \
        .drop = CoopSequenceDecode_Drop                                                            \
    }

#endif
