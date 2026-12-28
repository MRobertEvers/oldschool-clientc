#ifndef WORLD_REGION_SWAP_U_C
#define WORLD_REGION_SWAP_U_C

#include "world_builder.h"

/*
 * A scene whose region is complete goes into the live world, before its zones
 * are made (world_builder.h WorldBuilder_RegionSwap). What the old window drew
 * goes on standing in for the zones to come, element by element: the old
 * element of the same placement of the same loc, or of the same tile's ground.
 */

/* The facts of the window `live` drew, and of the one it takes: is window zone
 * (x, z) of the new one a zone of the same map in both? */
static int
world_region_same_zone(
    struct WorldZoneFacts const* old,
    struct WorldZoneFacts const* now,
    int x,
    int z)
{
    int const ox = x + (now->base_tile_x - old->base_tile_x) / 8;
    int const oz = z + (now->base_tile_z - old->base_tile_z) / 8;
    int const instance = now->kind == WORLD_BUILD_INSTANCE;

    if( old->magic != WORLD_ZONE_FACTS_MAGIC || ox < 0 || oz < 0 || ox >= old->size ||
        oz >= old->size )
        return 0;
    if( instance != (old->kind == WORLD_BUILD_INSTANCE) )
        return 0;
    if( !instance )
        return 1;
    /* An instance's zone is its template's. */
    if( old->size > WORLD_ZONE_FACTS_SIDE || now->size > WORLD_ZONE_FACTS_SIDE )
        return 0;
    for( int level = 0; level < 4; level++ )
        if( old->templates[level][ox + oz * old->size] != now->templates[level][x + z * now->size] )
            return 0;
    return 1;
}

static int
world_region_same_placement(
    struct WorldEntity_Scenery const* a,
    struct WorldEntity_Scenery const* b)
{
    return a->loc_id == b->loc_id && a->shown_loc_id == b->shown_loc_id && a->shape == b->shape &&
           a->angle == b->angle && !a->runtime_spawn && !b->runtime_spawn;
}

/* The `nth` placement like `like` on a tile, -1 none; with `stop` >= 0, the
 * number of them before that slot instead. A loc can take a tile twice: the
 * two halves of a corner wall. */
static int
world_region_placement(
    struct World* world,
    struct WorldEntity_Scenery const* like,
    int x,
    int z,
    int nth,
    int stop)
{
    int const level = like->grid_position.level;
    int seen = 0;

    for( int i = World_SceneryFindAt(world, x, z, level, like->shape); i >= 0;
         i = World_SceneryFindAtAfter(world, x, z, level, like->shape, i) )
    {
        if( i == stop )
            return seen;
        if( !world_region_same_placement(World_EntityPoolGet(&world->entities.scenery, i), like) )
            continue;
        if( stop < 0 && seen == nth )
            return i;
        seen++;
    }
    return -1;
}

/* Every new element of a zone `same` marks is given the old one that stands
 * where it will. `old` has the scene that was drawn. */
static void
world_region_stand_ins(
    struct ToriDraw_Scene* scene,
    struct World* old,
    struct World* now,
    uint8_t const* same,
    int size)
{
    int const dx = now->_base_tile_x - old->_base_tile_x;
    int const dz = now->_base_tile_z - old->_base_tile_z;
    struct World_EntityPool* pool = &now->entities.scenery;

    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int z = 0; z < now->_scene_size; z++ )
            for( int x = 0; x < now->_scene_size; x++ )
            {
                int const id = World_TerrainElementAt(now, x, z, level);
                int old_id;

                if( id < 0 || !same[(x >> 3) + (z >> 3) * size] || x + dx >= old->_scene_size ||
                    z + dz >= old->_scene_size )
                    continue;
                old_id = World_TerrainElementAt(old, x + dx, z + dz, level);
                if( old_id >= 0 )
                    ToriDraw_SceneElementSetStandIn(scene, id, old_id);
            }
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* sc = World_EntityPoolGet(pool, i);
        int const x = sc->grid_position.x;
        int const z = sc->grid_position.z;
        int nth;
        int at;

        if( sc->element_id < 0 || !same[(x >> 3) + (z >> 3) * size] || x + dx >= old->_scene_size ||
            z + dz >= old->_scene_size )
            continue;
        nth = world_region_placement(now, sc, x, z, 0, i);
        assert(nth >= 0);
        at = world_region_placement(old, sc, x + dx, z + dz, nth, -1);
        if( at >= 0 )
            ToriDraw_SceneElementSetStandIn(
                scene,
                sc->element_id,
                ((struct WorldEntity_Scenery const*)World_EntityPoolGet(&old->entities.scenery, at))
                    ->element_id);
    }
}

/* What there is to make of the window, in the order it is wanted: the nine in
 * its middle, then what stands at the old window's edge, which is shown
 * together (toridraw_scene_stream.u.c SEAMS) and waits for its last, then the
 * rest, nearest first. A zone that did not change is taken over as it is, and
 * one with nothing in it is there. */
static void
world_region_queue(
    struct WorldBuilder* live,
    uint8_t const* same,
    int size,
    struct WorldZoneQueue* queue)
{
    struct ToriDraw_Scene* const scene = live->scene;
    struct WorldBuildZones order = { .size = size };
    uint8_t* const edge = ToriMem_Calloc(ToriMem_Scene(), (size_t)(size * size), 1);

    assert(edge);
    order.order = ToriMem_Alloc(ToriMem_Scene(), (size_t)(size * size) * sizeof(*order.order));
    assert(order.order);
    world_zones_order(&order);
    for( int i = 0; same && i < size * size; i++ )
        edge[i] = (uint8_t)ToriDraw_SceneStreamZoneIsEdge(scene, i);
    if( same )
        world_zones_first(&order, edge);
    ToriMem_Free(ToriMem_Scene(), edge);
    *queue = (struct WorldZoneQueue){ .zones = order.order };
    for( int i = 0; i < size * size; i++ )
    {
        int const zone = order.order[i];

        if( ToriDraw_SceneStreamZoneIsEmpty(scene, zone) )
        {
            ToriDraw_SceneStreamZoneArrived(scene, zone);
            continue;
        }
        if( same && same[zone] && ToriDraw_SceneStreamZoneCarry(scene, zone) )
        {
            /* None is of the edge ring, whose heights at the window's end are
             * the window's own (world_zone_facts.u.c). */
            assert(zone % size > 0);
            assert(zone % size < size - 1);
            assert(zone / size > 0);
            assert(zone / size < size - 1);
            continue;
        }
        queue->zones[queue->count++] = zone;
    }
}

void
WorldBuilder_PictureDrop(struct WorldBuilder* live)
{
    assert(live);
    assert(!live->build.active);
    ToriDraw_SceneClearPool(live->scene, live->static_pool);
    WorldPaint_Drop(live->paint);
    live->zone_facts.magic = 0;
}

void
WorldBuilder_RegionSwap(
    struct WorldBuilder* live,
    struct WorldBuilder* staged,
    struct WorldZoneQueue* queue)
{
    struct ToriDraw_Scene* scene;
    struct World* old;
    struct WorldBuilderHiddenLoc* hidden_locs;
    int hidden_count;
    int hidden_capacity;
    uint8_t* same;
    int size;
    int any = 0;
    double const t0 = wb_timing_on() ? wb_now_ms() : 0.0;
    double t_world;
    double t_stand;
    double t_begin;
    double t_carry;

    assert(live);
    assert(staged);
    assert(queue);
    assert(live != staged);
    scene = live->scene;
    assert(scene == staged->scene);
    assert(!live->build.active);
    assert(!staged->build.active);
    assert(staged->world != live->world);
    /* The game's layout on both. EDIT keeps build maps resident and ties
     * them to its world's window, which a swap would split from the scene. */
    assert(!live->edit);
    assert(!staged->edit);
    assert(live->static_pool == TORIDRAW_SCENE_POOL_STATIC);
    assert(staged->static_pool != live->static_pool);
    assert(live->dynamic_pool != staged->dynamic_pool);

    assert(staged->world->load_complete);
    /* The world's scene half... */
    old = staged->world;
    World_SwapScene(live->world, old);
    WorldPaint_SwapScene(live->paint, staged->paint);
    /* ...and the builder state that describes it: the placements its build
     * found hidden behind a -1 multiloc rung, and its rules. */
    hidden_locs = live->hidden_locs;
    hidden_count = live->hidden_loc_count;
    hidden_capacity = live->hidden_loc_capacity;
    live->hidden_locs = staged->hidden_locs;
    live->hidden_loc_count = staged->hidden_loc_count;
    live->hidden_loc_capacity = staged->hidden_loc_capacity;
    staged->hidden_locs = hidden_locs;
    staged->hidden_loc_count = hidden_count;
    staged->hidden_loc_capacity = hidden_capacity;
    live->lowmem_level = staged->lowmem_level;
    live->lowmem_level_only = staged->lowmem_level_only;
    live->loc_occluders_off = staged->loc_occluders_off;
    live->ground_decor_blocks_inactive = staged->ground_decor_blocks_inactive;
    t_world = wb_timing_on() ? wb_now_ms() : 0.0;

    size = (live->world->_scene_size + 7) / 8;
    same = ToriMem_Calloc(ToriMem_Scene(), (size_t)size * (size_t)size, 1);
    assert(same);
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
        {
            same[x + z * size] =
                (uint8_t)world_region_same_zone(&live->zone_facts, &staged->zone_facts, x, z);
            any |= same[x + z * size];
        }
    ToriDraw_SceneSetZoneWindow(
        scene, live->world->_base_tile_x, live->world->_base_tile_z, live->world->_scene_size);
    if( any )
        world_region_stand_ins(scene, old, live->world, same, size);
    else if( ToriDraw_ScenePoolCount(scene, live->static_pool) > 0 )
        /* Nothing of it stands in: the old scene goes whole, its models over
         * the next frames (ToriDraw_SceneGraveyardDrain). */
        ToriDraw_SceneClearPoolDeferFree(scene, live->static_pool);
    t_stand = wb_timing_on() ? wb_now_ms() : 0.0;
    world_zone_facts_send(staged);
    ToriDraw_SceneStreamBegin(
        scene,
        staged->static_pool,
        any ? live->world->_base_tile_x - old->_base_tile_x : 0,
        any ? live->world->_base_tile_z - old->_base_tile_z : 0,
        any ? (old->_scene_size + 7) / 8 : 0,
        any ? same : NULL);
    t_begin = wb_timing_on() ? wb_now_ms() : 0.0;
    world_region_queue(live, any ? same : NULL, size, queue);
    ToriMem_Free(ToriMem_Scene(), same);
    t_carry = wb_timing_on() ? wb_now_ms() : 0.0;
    live->zone_facts = staged->zone_facts;

    /* The orphan sweep a build in place runs at its reset (RESET_POOL), over
     * the LIVE world's entities and dynamic pool. */
    world_builder_reconcile_dynamic_elements(live);
    if( wb_timing_on() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "rebuild_timing: region swap world=%.2fms stand_ins=%.2fms begin=%.2fms carry=%.2fms "
            "rest=%.2fms\n",
            t_world - t0,
            t_stand - t_world,
            t_begin - t_stand,
            t_carry - t_begin,
            wb_now_ms() - t_carry);
}

#endif
