#ifndef COOP_ARCHIVE_READ_H
#define COOP_ARCHIVE_READ_H

/*
 * ARCHIVE READ: archives of the cache as they are, a part each, in the order
 * asked: for work that has to be done where its owner is.
 */

#include "coop/coop_sealed.h"

#include <stdint.h>

struct CoopArchiveReadIn
{
    int32_t count;
    int32_t reserved;
    /* `count` of them. */
    uint64_t keys[COOP_ASKS_MAX];
};

struct CoopParcel*
CoopArchiveRead_In(
    uint64_t const* keys,
    int count);

/* A part is the store's answer (coop_archive_bytes.h). It may be another's
 * too: it is only read. */
enum ToriRS_TaskStep
CoopArchiveRead_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopArchiveRead_Step(struct CoopSealed* self);

struct CoopArchiveReadState
{
    int at;
};

#define COOP_ARCHIVE_READ_KIND                                                                     \
    { .name = "archive read",                                                                      \
      .state_bytes = sizeof(struct CoopArchiveReadState),                                          \
      .peak_bytes = 2u * 1024u * 1024u,                                                            \
      .rounds_max = 1,                                                                             \
      .begin = CoopArchiveRead_Begin,                                                              \
      .step = CoopArchiveRead_Step }

#endif
