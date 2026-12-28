#ifndef COOP_TEXTURE_DECODE_H
#define COOP_TEXTURE_DECODE_H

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
#define COOP_TEXTURE_LAYERS_MAX 16

struct CoopTextureLayer
{
    int32_t sprite_id;
    /* 0: it replaces what is under it. Nothing else is drawn. */
    int32_t blend_type;
};

struct CoopTextureDecodeIn
{
    struct CoopProfile profile;
    /* 64 or 128. */
    int32_t size;
    /* 0: the mean of what comes out. */
    int32_t average_hsl;
    int32_t layer_count;
    struct CoopTextureLayer layers[COOP_TEXTURE_LAYERS_MAX];
};

/* `def` has a layer, and no more than COOP_TEXTURE_LAYERS_MAX. */
struct CoopParcel*
CoopTextureDecode_In(
    struct RSCache const* profile,
    struct RSCache_Dat2Texture const* def,
    int size);

/* The part. */
struct CoopTextureDecodeOut
{
    int32_t size;
    int32_t opaque;
    int32_t average_hsl;
    /* `size` * `size` of int32_t. */
    CoopOffset texels;
};

/* The texture `def` in `part`, the caller's (ToriRS_TextureFree). */
struct ToriRS_Texture*
CoopTextureDecode_Open(
    struct CoopParcel const* part,
    struct RSCache_Dat2Texture const* def);

enum ToriRS_TaskStep
CoopTextureDecode_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopTextureDecode_Step(struct CoopSealed* self);

#define COOP_TEXTURE_DECODE_KIND                                                                   \
    { .name = "texture decode",                                                                    \
      .peak_bytes = 512u * 1024u,                                                                  \
      .rounds_max = 1,                                                                             \
      .begin = CoopTextureDecode_Begin,                                                            \
      .step = CoopTextureDecode_Step }

#endif
