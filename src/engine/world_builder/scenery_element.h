#ifndef ENGINE_WORLD_BUILDER_SCENERY_ELEMENT_H
#define ENGINE_WORLD_BUILDER_SCENERY_ELEMENT_H

/*
 * Scene element <-> World scenery: the bridge's half of placing a loc.
 *
 * World keeps its scenery in slots it is handed (World_SceneryRegister) and
 * stores each one's element id as a plain field; it does not know what an
 * element id encodes. The world builder chooses the slot: the element's own
 * index in the scene, so the scenery a picked or changed element names is
 * found with no search -- the arrangement the terrain pool uses for tiles.
 * This header is that choice, and the lookup it allows.
 */

#include "toridraw_element_id.h"
#include "world/entity_pool.h"
#include "world/world.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

/** The scenery slot the builder gives a loc drawn by `element_id`. */
static inline int
SceneryElement_Slot(int element_id)
{
    assert(element_id >= 0);
    return ToriDraw_ElementIndexOfRaw(element_id);
}

/**
 * The scenery drawn by `element_id`, or NULL. An identity check, not a
 * search: is that element's slot live, and is the entity in it still the
 * one this id names? A freed-and-reused slot fails the second test, which is
 * why both are here.
 */
static inline struct WorldEntity_Scenery*
SceneryElement_Get(
    struct World* world,
    int element_id)
{
    struct World_EntityPool* pool;
    struct WorldEntity_Scenery* scenery;
    int idx;

    assert(world);
    if( element_id < 0 )
        return NULL;
    pool = &world->entities.scenery;
    idx = ToriDraw_ElementIndexOfRaw(element_id);
    if( idx < 0 || idx >= pool->count || !World_EntityPoolIsActive(pool, idx) )
        return NULL;
    scenery = (struct WorldEntity_Scenery*)World_EntityPoolAt(pool, idx);
    if( scenery->element_id != element_id )
        return NULL;
    return scenery;
}

/** Live scenery a lookup by its own element finds: what a pick can reach
 *  (World_SceneSummary.scenery_pickable). Tooling and tests only. */
static inline int
SceneryElement_PickableCount(struct World* world)
{
    struct World_EntityPool* pool;
    int n = 0;

    assert(world);
    pool = &world->entities.scenery;
    /* tree-walk-exempt: a rebuild's summary and tests, never a steady frame */
    for( int i = pool->head; i != WORLD_ENTITY_NIL; i = pool->nodes[i].next )
    {
        struct WorldEntity_Scenery* rec = (struct WorldEntity_Scenery*)World_EntityPoolAt(pool, i);
        if( SceneryElement_Get(world, rec->element_id) == rec )
            n++;
    }
    return n;
}

/* The reader's element for the writer's `element_id`: `remap[index]` is the
 * reader's element index for the writer's (-1: none); the kind bits stay.
 * -1 when there is none. */
static inline int
SceneryElement_Remap(
    int element_id,
    int const* remap,
    int remap_limit)
{
    int const index = (int)((uint32_t)element_id & TORIDRAW_ELEMENT_INDEX_MASK);
    uint32_t const kind_bits = (uint32_t)element_id & ~TORIDRAW_ELEMENT_INDEX_MASK;

    if( element_id < 0 || index >= remap_limit || remap[index] < 0 )
        return -1;
    return (int)(kind_bits | (uint32_t)remap[index]);
}

/*
 * The reader's half of World_WireSceneGet: the records still name the
 * WRITER's scene elements, in the writer's slots. Terrain is remapped in
 * place (World.terrain_element is indexed by tile). Scenery moves: the reader's scene gave each
 * element an index of its own, and a record's slot is its element's index, so
 * each live record goes to the slot of its remapped element, in the writer's
 * live order -- otherwise a pick after a threaded swap finds no scenery
 * wherever the two scenes' indices differ.
 */
static inline void
SceneryElement_WireRemap(
    struct World* world,
    int const* remap,
    int remap_limit)
{
    struct World_EntityPool* pool;
    struct WorldEntity_Scenery* recs;
    int live = 0;

    assert(world);
    assert(remap || remap_limit == 0);
    {
        int const tiles = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;

        for( int i = 0; i < tiles; i++ )
            if( world->terrain_element[i] >= 0 )
            {
                world->terrain_element[i] =
                    SceneryElement_Remap(world->terrain_element[i], remap, remap_limit);
                assert(world->terrain_element[i] >= 0);
            }
    }

    pool = &world->entities.scenery;
    if( pool->active_count == 0 )
        return;
    recs = (struct WorldEntity_Scenery*)ToriMem_Calloc(ToriMem_Scene(), (size_t)pool->active_count, sizeof(*recs));
    assert(recs);
    for( int i = pool->head; i != WORLD_ENTITY_NIL; i = pool->nodes[i].next )
        memcpy(&recs[live++], World_EntityPoolAt(pool, i), sizeof(*recs));
    assert(live == pool->active_count);
    World_EntityPoolReset(pool);
    for( int i = 0; i < live; i++ )
    {
        int slot;

        /* A build registers scenery only with an element (World_SceneryRegister). */
        assert(recs[i].element_id >= 0);
        recs[i].element_id = SceneryElement_Remap(recs[i].element_id, remap, remap_limit);
        assert(recs[i].element_id >= 0);
        slot = SceneryElement_Slot(recs[i].element_id);
        /* Two of the writer's entities on one element: not a build. */
        assert(slot >= pool->count || !World_EntityPoolIsActive(pool, slot));
        (void)World_EntityPoolEnsureSlot(pool, slot);
        memcpy(World_EntityPoolAt(pool, slot), &recs[i], sizeof(recs[i]));
    }
    ToriMem_Free(ToriMem_Scene(), recs);
    pool->epoch++;
}

#endif
