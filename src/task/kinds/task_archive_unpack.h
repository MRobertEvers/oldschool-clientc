#ifndef TASK_ARCHIVE_UNPACK_H
#define TASK_ARCHIVE_UNPACK_H

/*
 * ARCHIVE UNPACK: a dat2 group as it is stored, decrypted and decompressed, a step at
 * a time. What the store's reader starts for every key that names an archive: nothing
 * else in the client unpacks one, but the task that reads a skeletal animation's file.
 *
 * Its input is the stored group (TaskArchiveBytes `is_stored`), its one part the
 * archive, with the revision and the file ids the group's table lists. It fails on
 * bytes that are no container, or not one under the key they came with.
 */

#include "task/task_sealed.h"
#include "unpack.h"

struct TaskArchiveUnpackState
{
    struct RSCache_Unpack* unpack;
};

enum ToriRS_TaskStep
TaskArchiveUnpack_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskArchiveUnpack_Step(struct TaskSealed* self);

void
TaskArchiveUnpack_Free(void* state);

/* The largest groups are 5 MB unpacked, and their stored bytes are held with
 * them. */
#define TASK_ARCHIVE_UNPACK_KIND                                                                   \
    { .name = "archive unpack",                                                                    \
      .state_bytes = sizeof(struct TaskArchiveUnpackState),                                        \
      .peak_bytes = 8u * 1024u * 1024u,                                                            \
      .small_first = 1,                                                                            \
      .feeds_tasks = 1,                                                                            \
      .work_least = 20000u,                                                                        \
      .work_most = RSCACHE_UNPACK_SLICE,                                                           \
      .begin = TaskArchiveUnpack_Begin,                                                            \
      .step = TaskArchiveUnpack_Step,                                                              \
      .free = TaskArchiveUnpack_Free }

#endif
