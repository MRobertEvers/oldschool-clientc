#ifndef TORIRS_MODEL_INST_CACHE_H
#define TORIRS_MODEL_INST_CACHE_H

/*
 * Models put together, recoloured and lit, kept most recently used first; whoever
 * draws one poses a copy of it (ToriDraw_ModelCopy) and never keeps the cached
 * pointer.
 *
 *   SPOT  a spot animation's, by its id: 30 of them, as SpotType.modelCache.
 *   NPC   an npc type's body, by the type and its customisation
 *         (World_NpcBodyModelKey): as many as fit the bytes given to Init. The
 *         reference keeps 50 (rev-239 deob class405.field5133, "npcModelCache") and
 *         asks for one only when it draws the npc; here a town's 30 to 40 types are
 *         asked for by the one packet that brings them into view, and a type that
 *         was let go costs six times one that is here.
 */

#include "engine/torirs_lru.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ToriDraw_Model;

enum TorirsModelInstKind
{
    TORIRS_MODEL_INST_SPOT = 0,
    TORIRS_MODEL_INST_NPC,
    TORIRS_MODEL_INST_KIND_COUNT
};

struct TorirsModelInstEntry
{
    struct TorirsLruNode node;
    struct ToriDraw_Model* model;
    size_t bytes;
};

struct TorirsModelInstCache
{
    struct TorirsLru lrus[TORIRS_MODEL_INST_KIND_COUNT];
    size_t npc_bytes;
    size_t npc_bytes_max;
    int inited;
};

/** `npc_bytes_max`: what the npc bodies may hold together. */
void
TorirsModelInstCache_Init(
    struct TorirsModelInstCache* cache,
    size_t npc_bytes_max);
void TorirsModelInstCache_Free(struct TorirsModelInstCache* cache);
void TorirsModelInstCache_Clear(struct TorirsModelInstCache* cache);

/** Look up a cached base. Does not transfer ownership. Touches LRU on hit. */
struct ToriDraw_Model* TorirsModelInstCache_Get(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key);

/** Insert a newly built base. Takes ownership of `model`. What was used longest ago
 *  goes until it fits; a body larger than the bound itself is not kept. */
void TorirsModelInstCache_Put(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key,
    struct ToriDraw_Model* model);

/** Convenience: hit → ModelCopy; miss → NULL (caller builds + Put + Copy). */
struct ToriDraw_Model* TorirsModelInstCache_CopyGet(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key);

#endif /* TORIRS_MODEL_INST_CACHE_H */
