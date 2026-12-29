#ifndef WORLD_ZONE_BUILD_U_C
#define WORLD_ZONE_BUILD_U_C

#include "world_builder.h"

/*
 * THE SCENE, ZONE BY ZONE. The region places the whole window: heights, collision,
 * records, painter entries, where every loc stands. This makes what is
 * drawn of the locs, for the window's 8 x 8-tile zones one at a time, in any order.
 *
 * A placement's light depends on the placements beside it, in its own zone or
 * the next: on their shape alone, never on their light. So a zone is lit from
 * its own placements and the models of those that join them
 * (world_zone_light.u.c), which are made for it if they have not been, and the
 * order of the zones is nothing to the result.
 *
 * A placement anchored in one zone and positioned in the next (a wide loc: the
 * position is the footprint's middle) is finished with the zone it is
 * positioned in.
 */

static int
world_zone_clamp(
    int zone,
    int size)
{
    return zone < 0 ? 0 : zone >= size ? size - 1 : zone;
}

/* The zone of a window `size` zones a side that a position is in, clamped into
 * the window (td_zone_of_position). */
static int
world_zone_of_position(
    struct ToriDraw_Position const* position,
    int size)
{
    return world_zone_clamp(position->x >> 10, size) +
           world_zone_clamp(position->z >> 10, size) * size;
}

static void
world_zones_release(struct WorldBuildZones* z)
{
    assert(z);
    ToriMem_Free(ToriMem_Scene(), z->placements);
    ToriMem_Free(ToriMem_Scene(), z->members);
    ToriMem_Free(ToriMem_Scene(), z->member_first);
    ToriMem_Free(ToriMem_Scene(), z->wanted);
    ToriMem_Free(ToriMem_Scene(), z->written);
    world_zone_mem_release(z);
    memset(z, 0, sizeof(*z));
}

/* A bucket list's index array: counts are added at [k + 2]; this makes
 * [k + 1] the start of bucket k; filling through [k + 1]++ then leaves [k] its
 * start and [k + 1] its end. Returns the number of entries. */
static int
world_zone_starts(
    int* first,
    int buckets)
{
    for( int k = 2; k < buckets + 2; k++ )
        first[k] += first[k - 1];
    return first[buckets + 1];
}

static void
world_zone_lights_list(struct WorldBuilder* builder);

static struct ToriDraw_Position
world_placement_position(struct WorldBuildPlacement const* p)
{
    return (struct ToriDraw_Position){ .x = p->pos_x, .y = p->pos_y, .z = p->pos_z, .yaw = p->yaw };
}

/* All is placed: a placement is its record from here on. The scene's elements, one for
 * each and none with a model, are given back. */
static void
world_placements_settle(struct WorldBuilder* builder)
{
    struct WorldBuildZones* z = &builder->zones;

    assert(ToriDraw_SceneElementLiveCount(builder->scene) == z->placement_count);
    for( int i = 0; i < z->placement_count; i++ )
    {
        struct WorldBuildPlacement* p = &z->placements[i];
        struct ToriDraw_Position const* const at =
            &ToriDraw_SceneElementGet(builder->scene, p->element_id)->world_position;

        assert(ToriDraw_ElementIndexOfRaw(p->element_id) == i);
        assert(!p->modelled);
        assert(at->pitch == 0);
        assert(at->roll == 0);
        p->pos_x = at->x;
        p->pos_y = at->y;
        p->pos_z = at->z;
        p->yaw = (int16_t)at->yaw;
        p->element_id = -1;
    }
    ToriDraw_SceneClearPool(builder->scene, builder->static_pool);
    ToriDraw_SceneElementsRelease(builder->scene);
    if( z->placement_count == 0 )
        return;
    z->placement_cap = z->placement_count;
    z->placements = ToriMem_Realloc(
        ToriMem_Scene(), z->placements, (size_t)z->placement_cap * sizeof(*z->placements));
    assert(z->placements);
}

/* Lists every placement by the zone it is finished with, and every light by the
 * zone it is anchored in. */
static void
world_zones_list(struct WorldBuilder* builder)
{
    struct WorldBuildZones* z = &builder->zones;
    int const scene_size = builder->world->_scene_size;
    int const n = z->placement_count;
    int zones;

    assert(!z->members);
    world_placements_settle(builder);
    z->size = (scene_size + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    zones = z->size * z->size;
    z->members = ToriMem_Alloc(ToriMem_Scene(), (size_t)(n + 1) * sizeof(*z->members));
    assert(z->members);
    z->member_first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*z->member_first));
    assert(z->member_first);

    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement* p = &z->placements[i];
        struct ToriDraw_Position const at = world_placement_position(p);

        p->zone = (int16_t)world_zone_of_position(&at, z->size);
        z->member_first[p->zone + 2]++;
    }
    (void)world_zone_starts(z->member_first, zones);
    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[i];

        z->members[z->member_first[p->zone + 1]++] = i;
    }
    world_zone_lights_list(builder);
}

/* The model of placement `p`, if it is not made: built or cloned, mounted,
 * posed, and contoured to the ground. */
static void
world_placement_make_model(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement* p)
{
    struct ToriRS_Location* config_loc;
    struct ToriDraw_ModelHandle hnd;
    struct ToriDraw_SceneElement* el;

    assert(p);
    if( p->modelled )
        return;
    p->modelled = 1;
    if( !builder->zones.config || builder->zones.config_id != p->config_id )
    {
        builder->zones.config = WorldAssets_Location(&builder->assets, p->config_id);
        builder->zones.config_id = p->config_id;
        assert(builder->zones.config);
    }
    config_loc = builder->zones.config;
    builder->scenery_deferred_angle = p->deferred_angle;
    builder->scenery_base_loc_id = p->loc_id;
    builder->zones.making = p->zone;
    hnd = scenery_acquire_model(builder, config_loc, p->seq_id, p->shape, p->rotation);
    if( hnd.kind == TORIDRAWMK_NONE )
    {
        /* The placement asked before it took a place (scenery_model_ask), and a
         * model that was there then is there now. One that was to come late
         * may never have: its loc keeps its place and draws nothing. */
        world_zone_facts_missing(builder, p->x, p->z, WORLD_ZONE_FACTS_MISSING_LOC);
        return;
    }
    assert(p->element_id == -1);
    p->element_id = scenery_element_new(builder);
    el = ToriDraw_SceneElementGet(builder->scene, p->element_id);
    el->world_position = world_placement_position(p);
    scenery_mount_model(builder, p->element_id, hnd);
    if( p->post_orient )
        ToriDraw_ModelSetPostOrient(el->model.u.model.model, p->post_orient);
    if( p->binds_seq )
        scenery_bind_animation(builder, p->element_id, p->seq_id);
    /* What the painter and the tiles were told. */
    assert(p->height == ToriDraw_SceneElementOcclusionHeight(builder->scene, p->element_id));
    /* Contoured when its own config says so, by the map loc's. */
    if( config_loc->contour_ground_type != 0 && p->loc_id != p->config_id )
    {
        config_loc = WorldAssets_Location(&builder->assets, p->loc_id);
        assert(config_loc);
    }
    /* Where it was put, before a wall decor's offset moved it. */
    if( config_loc->contour_ground_type != 0 )
        world_contour_ground_element(
            builder,
            p->element_id,
            config_loc,
            p->level,
            p->positioned ? p->x * WORLD_TILE_SIZE + 64 * p->size_x : 0,
            p->pos_y,
            p->positioned ? p->z * WORLD_TILE_SIZE + 64 * p->size_z : 0);
}

#include "world_zone_light.u.c"

/* ---- what a zone needs that has not come ------------------------------------- */

/* Distinct models one zone can want; a power of two, twice over. */
#define WORLD_ZONE_WANTED_SLOTS 32768

struct WorldZoneWants
{
    int* ids;
    int cap;
    int count;
};

/* 1: `id` is in `slots` (WORLD_ZONE_WANTED_SLOTS of them); it is from now on. */
static int
world_ids_seen(
    int32_t* slots,
    int id)
{
    uint32_t at = ((uint32_t)id * 2654435761u) & (WORLD_ZONE_WANTED_SLOTS - 1u);

    while( slots[at] )
    {
        if( slots[at] == id + 1 )
            return 1;
        at = (at + 1u) & (WORLD_ZONE_WANTED_SLOTS - 1u);
    }
    slots[at] = id + 1;
    return 0;
}

static void
world_want_id(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    int id)
{
    if( world_ids_seen(builder->zones.wanted, id) )
        return;
    assert(wants->count < WORLD_ZONE_WANTED_SLOTS / 2);
    if( wants->count < wants->cap )
        wants->ids[wants->count] = id;
    wants->count++;
}

static void
world_wants_begin(struct WorldBuilder* builder)
{
    struct WorldBuildZones* z = &builder->zones;

    if( !z->wanted )
    {
        z->wanted = ToriMem_Alloc(ToriMem_Scene(), WORLD_ZONE_WANTED_SLOTS * sizeof(*z->wanted));
        assert(z->wanted);
    }
    memset(z->wanted, 0, WORLD_ZONE_WANTED_SLOTS * sizeof(*z->wanted));
}

/* The models placement `p` is still to be built from: none when it has its
 * own, or a store holds what it would be a copy of. */
static void
world_want_placement(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    struct WorldBuildPlacement const* p)
{
    struct ToriRS_Location* config_loc;
    int model_ids[10] = { 0 };
    int count;
    int64_t key;

    if( p->modelled )
        return;
    config_loc = WorldAssets_Location(&builder->assets, p->config_id);
    assert(config_loc);
    key = world_shared_key(scenery_model_key(config_loc->id, p->shape, p->rotation));
    if( scenery_loc_model_shareable(config_loc, p->seq_id)
            ? ToriDraw_SharedModelStoreHas(ToriDraw_SceneSharedModels(builder->scene), key)
            : p->seq_id == -1 && ToriDraw_SharedFacesStoreHasTemplate(
                                     ToriDraw_SceneSharedFaces(builder->scene), key) )
        return;
    count = scenery_loc_model_ids(builder, config_loc, p->shape, model_ids);
    for( int i = 0; i < count; i++ )
        if( !WorldAssets_Model(&builder->assets, model_ids[i]) )
            world_want_id(builder, wants, model_ids[i]);
}

/* `want` for every placement whose model zone `zone` is made with: its own,
 * and those it is lit from. */
static void
world_zone_each_model(
    struct WorldBuilder* builder,
    int zone,
    void (*want)(
        struct WorldBuilder* builder,
        struct WorldZoneWants* wants,
        struct WorldBuildPlacement const* p),
    struct WorldZoneWants* wants)
{
    struct WorldBuildZones const* z = &builder->zones;
    struct ZoneLightTask* const task = &builder->sharelight_map->task;

    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
        want(builder, wants, &z->placements[z->members[m]]);
    world_zone_light_plan(builder, task, zone);
    for( int i = task->own_count; i < task->item_count; i++ )
        want(builder, wants, &z->placements[task->items[i].light->place]);
}

/* The models of one map loc whose facts nobody has, as it would be placed. */
static void
world_want_facts(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    int32_t* asked,
    struct ToriRS_MapLoc const* map_loc)
{
    int const shape = scenery_model_shape(map_loc->shape_select);
    struct ToriRS_Location* config_loc;
    int model_ids[10] = { 0 };
    int count;

    if( world_ids_seen(asked, map_loc->loc_id << 5 | shape) )
        return;
    config_loc = WorldAssets_Location(&builder->assets, map_loc->loc_id);
    if( config_loc )
        config_loc = world_builder_resolve_loc(builder, config_loc);
    if( !config_loc )
        return;
    count = scenery_loc_model_ids(builder, config_loc, shape, model_ids);
    for( int i = 0; i < count; i++ )
    {
        struct ModelFacts_Model facts;

        if( !scenery_model_facts(builder, model_ids[i], &facts) )
            world_want_id(builder, wants, model_ids[i]);
    }
}

/* Every model the window's locs would draw: the facts of the resident ones
 * taken, the ids of the others into `wants`. */
static void
world_region_facts(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants)
{
    struct WorldBuilderBuild const* b = &builder->build;
    /* A window places a few hundred locs some ten thousand times. */
    int32_t* const asked = ToriMem_Calloc(ToriMem_Scene(), WORLD_ZONE_WANTED_SLOTS, sizeof(*asked));

    assert(asked);
    world_wants_begin(builder);
    for( int i = 0; i < b->count; i++ )
    {
        int mapx;
        int mapz;
        struct ToriRS_MapLocs const* map_locs;

        if( b->kind == WORLD_BUILD_INSTANCE )
        {
            /* One zone of the grid, a copy of a zone somewhere. */
            int const side = b->scene_size / 8;
            int32_t const v = b->zones
                                  [i / (side * side) * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES +
                                   i / side % side * WORLD_INSTANCE_ZONES + i % side];
            int const zone_z = (v >> 3) & 0x7ff;
            int const zone_x = (v >> 14) & 0x3ff;

            if( v == 0 )
                continue;
            map_locs = WorldAssets_MapScenery(
                &builder->assets, WorldAssets_MapId(zone_x >> 3, zone_z >> 3));
            for( int l = 0; map_locs && l < map_locs->locs_count; l++ )
                if( map_locs->locs[l].chunk_pos_level == ((v >> 24) & 0x3) &&
                    map_locs->locs[l].chunk_pos_x >> 3 == (zone_x & 7) &&
                    map_locs->locs[l].chunk_pos_z >> 3 == (zone_z & 7) )
                    world_want_facts(builder, wants, asked, &map_locs->locs[l]);
            continue;
        }
        world_builder_build_square(builder, i, &mapx, &mapz);
        map_locs = WorldAssets_MapScenery(&builder->assets, WorldAssets_MapId(mapx, mapz));
        for( int l = 0; map_locs && l < map_locs->locs_count; l++ )
        {
            struct ToriRS_MapLoc const* map_loc = &map_locs->locs[l];

            if( scene_in_bounds(
                    builder,
                    World_ToSceneX(builder->world, mapx, map_loc->chunk_pos_x),
                    World_ToSceneZ(builder->world, mapz, map_loc->chunk_pos_z)) )
                world_want_facts(builder, wants, asked, map_loc);
        }
    }
    ToriMem_Free(ToriMem_Scene(), asked);
}

static void
world_region_take_facts(struct WorldBuilder* builder)
{
    struct WorldZoneWants none = { NULL, 0, 0 };

    world_region_facts(builder, &none);
}

int
WorldBuilder_RegionWants(
    struct WorldBuilder* builder,
    int* ids,
    int cap)
{
    struct WorldZoneWants wants = { ids, cap, 0 };

    assert(builder);
    assert(ids || cap == 0);
    assert(builder->build.active);
    if( !world_builder_before_scenery(&builder->build) )
        return 0;
    world_region_facts(builder, &wants);
    return wants.count;
}

/* Finish zone `zone`: its models, and their light.
 * Its elements are final after this. */
static void
world_zone_finish(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildZones* z = &builder->zones;
    int const end = z->member_first[zone + 1];

    z->config = NULL;
    for( int m = z->member_first[zone]; m < end; m++ )
        world_placement_make_model(builder, &z->placements[z->members[m]]);
    world_zone_light(builder, zone);
}

#endif
