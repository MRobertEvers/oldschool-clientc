#ifndef COOP_MODEL_DECODE_H
#define COOP_MODEL_DECODE_H

/*
 * MODEL DECODE: a model of either cache container, as the client keeps it.
 */

#include "task/task_sealed.h"
#include "engine/torirs_types.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct CoopModelDecodeIn
{
    struct CoopProfile profile;
    /* Its archive's key (task_archive_bytes.h). */
    uint64_t key;
};

/* The part. */
struct CoopModelDecodeOut
{
    int32_t format_version;
    uint32_t bytes;
    /* ToriRS_ModelPack. */
    CoopOffset block;
    uint32_t reserved;
};

struct CoopParcel*
CoopModelDecode_In(
    struct RSCache const* profile,
    int model_id);

/* The model in `part`, the caller's (ToriRS_ModelFree). */
struct ToriRS_Model*
CoopModelDecode_Open(struct CoopParcel const* part);

enum ToriRS_TaskStep
CoopModelDecode_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopModelDecode_Step(struct CoopSealed* self);

/* Its peak: the largest model of rev 242 is 160 KB, 400 KB decoded, held as
 * the library decodes it and as a part. */
#define COOP_MODEL_DECODE_KIND                                                                     \
    { .name = "model decode",                                                                      \
      .peak_bytes = 1024u * 1024u,                                                                 \
      .rounds_max = 1,                                                                             \
      .begin = CoopModelDecode_Begin,                                                              \
      .step = CoopModelDecode_Step }

#endif
