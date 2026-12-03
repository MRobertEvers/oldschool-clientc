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

#include <assert.h>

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

#endif
