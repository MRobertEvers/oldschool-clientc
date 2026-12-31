#ifndef TASK_MODEL_DECODE_H
#define TASK_MODEL_DECODE_H

/*
 * MODEL DECODE: a model of either cache container, as the client keeps it.
 */

#include "task/task_sealed.h"
#include "engine/torirs_types.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct TaskModelDecodeIn
{
    struct TaskCacheProfile profile;
    /* Its archive's key (task_archive_bytes.h). */
    uint64_t key;
};

/* The part. */
struct TaskModelDecodeOut
{
    int32_t format_version;
    uint32_t bytes;
    /* ToriRS_ModelPack. */
    TaskOffset block;
    uint32_t reserved;
};

struct TaskParcel*
TaskModelDecode_In(
    struct RSCache const* profile,
    int model_id);

/* The model in `part`, the caller's (ToriRS_ModelFree). */
struct ToriRS_Model*
TaskModelDecode_Open(struct TaskParcel const* part);

enum ToriRS_TaskStep
TaskModelDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskModelDecode_Step(struct TaskSealed* self);

/* Its peak: the largest model of rev 242 is 160 KB, 400 KB decoded, held as
 * the library decodes it and as a part. */
#define TASK_MODEL_DECODE_KIND                                                                     \
    { .name = "model decode",                                                                      \
      .peak_bytes = 1024u * 1024u,                                                                 \
      .rounds_max = 1,                                                                             \
      .begin = TaskModelDecode_Begin,                                                              \
      .step = TaskModelDecode_Step }

#endif
