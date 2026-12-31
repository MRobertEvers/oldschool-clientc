#ifndef TASK_KINDS_H
#define TASK_KINDS_H

/*
 * Every kind of sealed task the client starts. A kind's number is the same on
 * every thread, and a worker links this table and nothing of the client.
 */

#include "task/task_sealed.h"

enum TaskKind
{
    TASK_KIND_SOUND_RENDER = 0,
    TASK_KIND_SAMPLE_DECODE,
    TASK_KIND_WORLDMAP_DECODE,
    TASK_KIND_MODEL_DECODE,
    TASK_KIND_SPRITE_DECODE,
    TASK_KIND_SEQUENCE_DECODE,
    TASK_KIND_ARCHIVE_READ,
    TASK_KIND_FONT_DECODE,
    TASK_KIND_TEXTURE_DECODE,
    TASK_KIND_WORLDMAP_REGION,
    TASK_KIND_SONG_UNPACK,
    TASK_KIND_WORLD_REGION,
    TASK_KIND_WORLD_ZONE,
    TASK_KIND_SKELETAL_DECODE,
    TASK_KIND_ARCHIVE_UNPACK,
    TASK_KIND_COUNT,
};

/* TASK_KIND_COUNT rows. */
struct TaskSealedKind const*
TaskKinds(void);

/* Make the tables the kinds read: on this module's first thread, before a
 * second runs any of them. */
void
TaskKinds_Prepare(void);

#endif
