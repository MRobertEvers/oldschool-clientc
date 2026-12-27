#ifndef TORIRS_MODEL_FROM_RSCACHE_H
#define TORIRS_MODEL_FROM_RSCACHE_H

#include "engine/torirs_types.h"

#include <rscache.h>

/** `src` as the client keeps a model: one block of the ASSET group
 *  (ToriRS_ModelFree). `src` stays the caller's. */
struct ToriRS_Model*
ToriRS_ModelFromRSCache(struct RSCache_Model const* src);

/** The same in memory of the caller's, 8-aligned: exactly as many bytes as
 *  ToriRS_ModelBlockBytes says. The model is at its start. */
size_t
ToriRS_ModelBlockBytes(struct RSCache_Model const* src);

struct ToriRS_Model*
ToriRS_ModelInBlock(
    struct RSCache_Model const* src,
    void* memory,
    size_t bytes);

/** Make the block of `model` one that can be copied elsewhere: until it is
 *  unpacked there, its pointers are offsets. */
void
ToriRS_ModelPack(struct ToriRS_Model* model);

struct ToriRS_Model*
ToriRS_ModelUnpack(void* block);

#endif
