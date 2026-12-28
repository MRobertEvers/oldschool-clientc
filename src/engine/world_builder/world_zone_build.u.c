#ifndef WORLD_ZONE_BUILD_U_C
#define WORLD_ZONE_BUILD_U_C

#include "world_builder.h"

/*
 * THE SCENE, ZONE BY ZONE. The stages before this one place the whole window:
 * heights, collision, records, painter entries, terrain meshes, every loc's
 * element id and position. This one makes what is drawn of the locs, for the
 * window's 8 x 8-tile zones one at a time, nearest its centre first (the order
 * and the zone of an element are the renderer's: toridraw_scene.c
 * td_zone_plan_new, td_zone_of_position). When a zone's unit has run, every
 * element whose position is in it is FINAL: nothing later in the build writes
 * its model (TORIRS_ZONE_FINAL_CHECK, world_zone_final.u.c).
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
    ToriMem_Free(ToriMem_Scene(), z->order);
    ToriMem_Free(ToriMem_Scene(), z->placements);
    ToriMem_Free(ToriMem_Scene(), z->members);
    ToriMem_Free(ToriMem_Scene(), z->member_first);
    ToriMem_Free(ToriMem_Scene(), z->wanted);
    ToriMem_Free(ToriMem_Scene(), z->written);
    world_zone_mem_release(z);
    memset(z, 0, sizeof(*z));
}

/* Nearest the centre first: Chebyshev rings, then distance, then row and
 * column (td_zone_plan_new's order). */
static void
world_zones_order(struct WorldBuildZones* z)
{
    int const zones = z->size * z->size;
    int const centre = z->size / 2;
    int count = 0;

    for( int ring = 0; count < zones; ring++ )
    {
        int const first = count;

        for( int k = 0; k < zones; k++ )
        {
            int const dx = abs(k % z->size - centre);
            int const dz = abs(k / z->size - centre);
            int const dist = dx * dx + dz * dz;
            int at;

            if( (dx > dz ? dx : dz) != ring )
                continue;
            for( at = count; at > first; at-- )
            {
                int const other = z->order[at - 1];
                int const ox = abs(other % z->size - centre);
                int const oz = abs(other / z->size - centre);

                if( ox * ox + oz * oz <= dist )
                    break;
                z->order[at] = other;
            }
            z->order[at] = k;
            count++;
        }
    }
}

/* Of the zones still to come, those `first` marks before the others, but not
 * before the nine in the middle. */
static void
world_zones_first(
    struct WorldBuildZones* z,
    uint8_t const* first)
{
    int const zones = z->size * z->size;
    int const centre = z->size / 2;
    int* order = ToriMem_Alloc(ToriMem_Scene(), (size_t)zones * sizeof(*order));
    int n = 0;

    assert(order);
    /* None is finished: `finished` and the cursor would name others. */
    assert(z->finished == 0);
    for( int pass = 0; pass < 3; pass++ )
        for( int i = 0; i < zones; i++ )
        {
            int const k = z->order[i];
            int const near = abs(k % z->size - centre) <= 1 && abs(k / z->size - centre) <= 1;

            if( pass == (near ? 0 : first[k] ? 1 : 2) )
                order[n++] = k;
        }
    assert(n == zones);
    ToriMem_Free(ToriMem_Scene(), z->order);
    z->order = order;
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

/* Lists every placement by the zone it is finished with, and every light by the
 * zone it is anchored in. */
static void
world_zones_list(struct WorldBuilder* builder)
{
    struct WorldBuildZones* z = &builder->zones;
    int const scene_size = builder->world->_scene_size;
    int const n = z->placement_count;
    int zones;

    assert(!z->order);
    z->size = (scene_size + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    zones = z->size * z->size;
    z->order = ToriMem_Alloc(ToriMem_Scene(), (size_t)zones * sizeof(*z->order));
    assert(z->order);
    world_zones_order(z);
    z->members = ToriMem_Alloc(ToriMem_Scene(), (size_t)(n + 1) * sizeof(*z->members));
    assert(z->members);
    z->member_first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*z->member_first));
    assert(z->member_first);

    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement* p = &z->placements[i];
        struct ToriDraw_SceneElement const* el =
            ToriDraw_SceneElementGet(builder->scene, p->element_id);

        assert(el);
        p->zone = (int16_t)world_zone_of_position(&el->world_position, z->size);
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
        assert(builder->build.models_late);
        builder->zones.models_missing++;
        world_zone_facts_missing(builder, p->x, p->z, WORLD_ZONE_FACTS_MISSING_LOC);
        return;
    }
    scenery_mount_model(builder, p->element_id, hnd);
    if( p->post_orient )
        ToriDraw_ModelSetPostOrient(
            ToriDraw_SceneElementGet(builder->scene, p->element_id)->model.u.model.model,
            p->post_orient);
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
            ToriDraw_SceneElementGet(builder->scene, p->element_id)->world_position.y,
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

int
WorldBuilder_NextZoneWants(
    struct WorldBuilder* builder,
    int ahead,
    int* ids,
    int cap)
{
    struct WorldBuildZones* z;
    struct WorldZoneWants wants = { ids, cap, 0 };
    int zone = -1;

    assert(builder);
    assert(builder->build.active);
    assert(ahead >= 0);
    assert(ids || cap == 0);
    z = &builder->zones;
    if( builder->build.stage != WORLD_BUILD_STAGE_END_LIGHTING )
        return -1;
    for( int at = builder->build.lighting.at; at < z->size * z->size; at++ )
    {
        int const k = z->order[at];

        /* A zone with nothing to make is finished on the way to the next. */
        if( z->member_first[k] == z->member_first[k + 1] )
            continue;
        if( ahead-- == 0 )
        {
            zone = k;
            break;
        }
    }
    if( zone < 0 )
        return -1;
    world_wants_begin(builder);
    world_zone_each_model(builder, zone, world_want_placement, &wants);
    return wants.count;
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
    struct WorldBuildLighting* cur,
    int zone)
{
    struct WorldBuildZones* z = &builder->zones;
    int const end = z->member_first[zone + 1];
    int const timing = wb_timing_on();
    double t0 = timing ? wb_now_ms() : 0.0;
    double t;

    z->config = NULL;
    for( int m = z->member_first[zone]; m < end; m++ )
        world_placement_make_model(builder, &z->placements[z->members[m]]);
    t = timing ? wb_now_ms() : 0.0;
    cur->t_model += t - t0;
    world_zone_light(builder, zone);
    cur->t_light += timing ? wb_now_ms() - t : 0.0;
}

#include "world_zone_final.u.c"

enum WorldLightStage
{
    WORLD_LIGHT_ZONES = 0,
    WORLD_LIGHT_DONE,
};

#ifdef WORLD_ZONE_LIGHT_TEST
/* A test's own order, or its own threads (test/zone_light_variant.u.c). */
#include WORLD_ZONE_LIGHT_TEST
#endif

static void
world_build_lighting_init(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur)
{
    assert(builder);
    assert(builder->sharelight_map);
    assert(cur);
    memset(cur, 0, sizeof(*cur));
    cur->stage = WORLD_LIGHT_ZONES;
#ifdef WORLD_ZONE_LIGHT_TEST
    world_zone_light_variant(builder, cur);
#endif
}

/* One unit of the pass: one zone with something to finish. Returns 1 once the pass is complete (and
 * has printed its TORIRS_REBUILD_TIMING line). */
static int
world_build_lighting_step(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur)
{
    struct WorldBuildZones* z;

    assert(builder);
    assert(builder->sharelight_map);
    assert(cur);
    z = &builder->zones;

    assert(cur->stage == WORLD_LIGHT_ZONES);
    while( cur->at < z->size * z->size )
    {
        int const zone = z->order[cur->at++];

        int const empty = z->member_first[zone] == z->member_first[zone + 1];

        if( !empty )
            world_zone_finish(builder, cur, zone);
        world_zone_final_note(builder, zone, z->size);
        world_zone_mem_seal(z, zone);
        z->finished = cur->at;
        z->made++;
        if( !empty )
            break;
    }
    if( cur->at < z->size * z->size )
        return 0;
    cur->stage = WORLD_LIGHT_DONE;
    if( wb_timing_on() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "rebuild_timing: zones model=%.1fms light=%.1fms\n",
            cur->t_model,
            cur->t_light);
    return 1;
}

/* The whole pass at once: the blocking build's End. */
static void
world_build_lighting(struct WorldBuilder* builder)
{
    struct WorldBuildLighting cur;

    world_build_lighting_init(builder, &cur);
    while( !world_build_lighting_step(builder, &cur) )
    {
    }
}

int
WorldBuilder_TakeFinishedZone(struct WorldBuilder* builder)
{
    struct WorldBuildZones* z;

    assert(builder);
    z = &builder->zones;
    return z->taken < z->finished ? z->order[z->taken++] : -1;
}

int
WorldBuilder_ZoneElements(
    struct WorldBuilder* builder,
    int zone,
    int* out,
    int cap,
    int* animated)
{
    struct WorldBuildZones const* z;
    struct World* world;
    int n = 0;

    assert(builder);
    assert(out || cap == 0);
    assert(animated);
    *animated = 0;
    z = &builder->zones;
    world = builder->world;
    assert(z->order);
    assert(zone >= 0);
    assert(zone < z->size * z->size);
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[z->members[m]];

        if( p->seq_id >= 0 && p->binds_seq )
        {
            (*animated)++;
            continue;
        }
        if( n < cap )
            out[n] = p->element_id;
        n++;
    }
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int tz = (zone / z->size) * 8; tz < (zone / z->size) * 8 + 8; tz++ )
            for( int tx = (zone % z->size) * 8; tx < (zone % z->size) * 8 + 8; tx++ )
            {
                int id;

                if( tx >= world->_scene_size || tz >= world->_scene_size )
                    continue;
                id = World_TerrainElementAt(world, tx, tz, level);
                if( id < 0 )
                    continue;
                if( n < cap )
                    out[n] = id;
                n++;
            }
    return n;
}

#endif
