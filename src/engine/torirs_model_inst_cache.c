#include "engine/torirs_model_inst_cache.h"
#include "mem/torirs_mem.h"

#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define SPOTS_KEPT 30u
#define NPC_SLOTS_FIRST 64u

void
TorirsModelInstCache_Init(
    struct TorirsModelInstCache* cache,
    size_t npc_bytes_max)
{
    bool spots;
    bool npcs;

    assert(cache);
    memset(cache, 0, sizeof(*cache));
    cache->npc_bytes_max = npc_bytes_max;
    spots = TorirsLru_Init(&cache->lrus[TORIRS_MODEL_INST_SPOT], SPOTS_KEPT * 2u, SPOTS_KEPT);
    npcs = TorirsLru_Init(&cache->lrus[TORIRS_MODEL_INST_NPC], NPC_SLOTS_FIRST, 0);
    assert(spots);
    assert(npcs);
    (void)spots;
    (void)npcs;
    cache->inited = 1;
}

static void
torirs_model_inst_free_entry(struct TorirsModelInstEntry* e)
{
    if( !e )
        return;
    if( e->model )
        ToriDraw_ModelFree(e->model);
    ToriMem_Free(ToriMem_Assets(), e);
}

void
TorirsModelInstCache_Clear(struct TorirsModelInstCache* cache)
{
    int k;
    assert(cache);
    if( !cache->inited )
        return;
    for( k = 0; k < TORIRS_MODEL_INST_KIND_COUNT; k++ )
    {
        struct TorirsLruNode* n;
        while( (n = TorirsLru_EvictOldest(&cache->lrus[k])) != NULL )
        {
            torirs_model_inst_free_entry((struct TorirsModelInstEntry*)n);
        }
    }
    cache->npc_bytes = 0;
}

void
TorirsModelInstCache_Free(struct TorirsModelInstCache* cache)
{
    int k;
    if( !cache )
        return;
    TorirsModelInstCache_Clear(cache);
    for( k = 0; k < TORIRS_MODEL_INST_KIND_COUNT; k++ )
        TorirsLru_Free(&cache->lrus[k]);
    cache->inited = 0;
}

struct ToriDraw_Model*
TorirsModelInstCache_Get(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key)
{
    struct TorirsLruNode* n;
    assert(cache);
    assert(cache->inited);
    assert(kind >= 0);
    assert(kind < TORIRS_MODEL_INST_KIND_COUNT);
    n = TorirsLru_Find(&cache->lrus[kind], key);
    if( !n )
    {
        return NULL;
    }
    TorirsLru_Touch(&cache->lrus[kind], n);
    return ((struct TorirsModelInstEntry*)n)->model;
}

void
TorirsModelInstCache_Put(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key,
    struct ToriDraw_Model* model)
{
    struct TorirsModelInstEntry* e;
    struct TorirsLruNode* evicted = NULL;
    assert(cache);
    assert(cache->inited);
    assert(model);
    assert(kind >= 0);
    assert(kind < TORIRS_MODEL_INST_KIND_COUNT);

    /* Replace existing. */
    {
        struct TorirsLruNode* existing = TorirsLru_Find(&cache->lrus[kind], key);
        if( existing )
        {
            TorirsLru_Remove(&cache->lrus[kind], existing);
            if( kind == TORIRS_MODEL_INST_NPC )
                cache->npc_bytes -= ((struct TorirsModelInstEntry*)existing)->bytes;
            torirs_model_inst_free_entry((struct TorirsModelInstEntry*)existing);
        }
    }

    e = (struct TorirsModelInstEntry*)ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*e));
    assert(e);
    e->model = model;
    e->node.map_slot = -1;
    TorirsLru_Insert(&cache->lrus[kind], &e->node, key, &evicted);
    if( evicted )
    {
        torirs_model_inst_free_entry((struct TorirsModelInstEntry*)evicted);
    }
    if( kind != TORIRS_MODEL_INST_NPC )
        return;
    e->bytes = sizeof(*e) + ToriDraw_ModelHeapBytes(model);
    cache->npc_bytes += e->bytes;
    while( cache->npc_bytes > cache->npc_bytes_max )
    {
        struct TorirsModelInstEntry* const last =
            (struct TorirsModelInstEntry*)TorirsLru_EvictOldest(&cache->lrus[kind]);

        assert(last);
        cache->npc_bytes -= last->bytes;
        torirs_model_inst_free_entry(last);
    }
}

struct ToriDraw_Model*
TorirsModelInstCache_CopyGet(
    struct TorirsModelInstCache* cache,
    enum TorirsModelInstKind kind,
    int64_t key)
{
    struct ToriDraw_Model* base = TorirsModelInstCache_Get(cache, kind, key);
    if( !base )
        return NULL;
    return ToriDraw_ModelCopy(base);
}
