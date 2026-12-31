#ifndef TASK_TEXTURE_DECODE_H
#define TASK_TEXTURE_DECODE_H

/*
 * TEXTURE DECODE: a dat2 texture that is made of sprites, laid over each other
 * at the size it is drawn at. Its definition is the client's, and the input
 * says what is needed of it.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriRS_Texture;
struct RSCache_Dat2Texture;

/* The most sprites in one texture; no cache has one with more than 4. */
#define TASK_TEXTURE_LAYERS_MAX 16

struct TaskTextureLayer
{
    int32_t sprite_id;
    /* 0: it replaces what is under it. Nothing else is drawn. */
    int32_t blend_type;
};

struct TaskTextureDecodeIn
{
    struct TaskCacheProfile profile;
    /* 64 or 128. */
    int32_t size;
    /* 0: the mean of what comes out. */
    int32_t average_hsl;
    int32_t layer_count;
    struct TaskTextureLayer layers[TASK_TEXTURE_LAYERS_MAX];
};

/* `def` has a layer, and no more than TASK_TEXTURE_LAYERS_MAX. */
struct TaskParcel*
TaskTextureDecode_In(
    struct RSCache const* profile,
    struct RSCache_Dat2Texture const* def,
    int size);

/* The part. */
struct TaskTextureDecodeOut
{
    int32_t size;
    int32_t opaque;
    int32_t average_hsl;
    /* `size` * `size` of int32_t. */
    TaskOffset texels;
};

/* The texture `def` in `part`, the caller's (ToriRS_TextureFree). */
struct ToriRS_Texture*
TaskTextureDecode_Open(
    struct TaskParcel const* part,
    struct RSCache_Dat2Texture const* def);

enum ToriRS_TaskStep
TaskTextureDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskTextureDecode_Step(struct TaskSealed* self);

#define TASK_TEXTURE_DECODE_KIND                                                                   \
    { .name = "texture decode",                                                                    \
      .peak_bytes = 512u * 1024u,                                                                  \
      .rounds_max = 1,                                                                             \
      .begin = TaskTextureDecode_Begin,                                                            \
      .step = TaskTextureDecode_Step }

#endif
