#ifndef TASK_SPRITE_DECODE_H
#define TASK_SPRITE_DECODE_H

/*
 * SPRITE DECODE: a dat2 sprite archive as the client keeps it, each frame's
 * pixels in 32-bit colour.
 */

#include "task/task_sealed.h"
#include "engine/torirs_types.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct TaskSpriteDecodeIn
{
    struct TaskCacheProfile profile;
    int32_t sprite_id;
    int32_t reserved;
};

/* The part: `count` frames follow the root. */
struct TaskSpriteDecodeOut
{
    int32_t sprite_id;
    int32_t count;
    TaskOffset frames;
    uint32_t reserved;
};

struct TaskSpriteFrame
{
    /* Its `pixels_argb` is NULL: they are at `pixels`, or, with 0 there, the
     * frame has none. */
    struct ToriRS_SpriteFrame frame;
    TaskOffset pixels;
    uint32_t reserved;
};

struct TaskParcel*
TaskSpriteDecode_In(
    struct RSCache const* profile,
    int sprite_id);

/* The sprite in `part`, the caller's (ToriRS_SpriteFree). */
struct ToriRS_Sprite*
TaskSpriteDecode_Open(struct TaskParcel const* part);

enum ToriRS_TaskStep
TaskSpriteDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskSpriteDecode_Step(struct TaskSealed* self);

/* Its peak: the largest sprite of rev 242 is 3 MB of pixels, made over 2 MB of
 * indexed ones and the archive. */
#define TASK_SPRITE_DECODE_KIND                                                                    \
    { .name = "sprite decode",                                                                     \
      .peak_bytes = 7u * 1024u * 1024u,                                                            \
      .rounds_max = 1,                                                                             \
      .begin = TaskSpriteDecode_Begin,                                                             \
      .step = TaskSpriteDecode_Step }

#endif
