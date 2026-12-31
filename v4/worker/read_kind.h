#ifndef V4_WORKER_READ_KIND_H
#define V4_WORKER_READ_KIND_H

/* worker/ alone: a row of the table (kinds.c). */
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
