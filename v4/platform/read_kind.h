#ifndef V4_PLATFORM_READ_KIND_H
#define V4_PLATFORM_READ_KIND_H

/* A row of the table (worker_kinds.c). It opens the files of the cache by itself, on the thread
 * that may wait for the disk. */
#include "task/task_sealed.h"

struct ReadKindState
{
    int done; /* groups */
};

enum ToriRS_TaskStep
ReadKind_Begin(struct TaskSealed* self);
enum ToriRS_TaskStep
ReadKind_Step(struct TaskSealed* self);

#define READ_KIND                                                                                  \
    { .name = "Read",                                                                              \
      .state_bytes = sizeof(struct ReadKindState),                                                 \
      .peak_bytes = (size_t)2 * 1024 * 1024,                                                       \
      .rounds_max = 1,                                                                             \
      .begin = ReadKind_Begin,                                                                     \
      .step = ReadKind_Step }

#endif
