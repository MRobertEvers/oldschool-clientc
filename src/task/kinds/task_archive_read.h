#ifndef TASK_ARCHIVE_READ_H
#define TASK_ARCHIVE_READ_H

/*
 * ARCHIVE READ: archives of the cache as they are, a part each, in the order
 * asked: for work that has to be done where its owner is.
 */

#include "task/task_sealed.h"

#include <stdint.h>

struct TaskArchiveReadIn
{
    int32_t count;
    int32_t reserved;
    /* `count` of them. */
    uint64_t keys[TASK_ASKS_MAX];
};

struct TaskParcel*
TaskArchiveRead_In(
    uint64_t const* keys,
    int count);

/* A part is the store's answer (task_archive_bytes.h). It may be another's
 * too: it is only read. */
enum ToriRS_TaskStep
TaskArchiveRead_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskArchiveRead_Step(struct TaskSealed* self);

struct TaskArchiveReadState
{
    int at;
};

#define TASK_ARCHIVE_READ_KIND                                                                     \
    { .name = "archive read",                                                                      \
      .state_bytes = sizeof(struct TaskArchiveReadState),                                          \
      .peak_bytes = 2u * 1024u * 1024u,                                                            \
      .rounds_max = 1,                                                                             \
      .begin = TaskArchiveRead_Begin,                                                              \
      .step = TaskArchiveRead_Step }

#endif
