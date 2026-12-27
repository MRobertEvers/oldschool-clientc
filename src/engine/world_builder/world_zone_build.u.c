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
 * the next. So before a zone is lit, everything that REACHES it is gathered:
 * every sharelight placement whose adjacency (gather_adjacent_tiles) covers a
 * tile one of the zone's placements is anchored on. A gather is made once,
 * whichever zone asks for it first, and leaves the placements of zones still
 * to come with part of their sum; the models it touches are made for it. The
 * gathers are listed by the zones of the tiles they cover ("reach"), so that a
 * wide loc is found from every zone it touches.
 *
 * A placement anchored in one zone and positioned in the next (a wide loc:
 * the position is the footprint's middle) is finished with the zone it is
 * positioned in, after the gathers that reach its anchor.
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
    ToriMem_Free(ToriMem_Scene(), z->reach);
    ToriMem_Free(ToriMem_Scene(), z->reach_first);
    ToriMem_Free(ToriMem_Scene(), z->gathered);
    ToriMem_Free(ToriMem_Scene(), z->wanted);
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

/* The zones a gather of `p` covers tiles of, as gather_adjacent_tiles lists
 * them: from one tile before its anchor to its footprint's far edge. */
static void
world_placement_reach(
    struct WorldBuildPlacement const* p,
    int size,
    int* x0,
    int* z0,
    int* x1,
    int* z1)
{
    *x0 = world_zone_clamp((p->x - 1) >> 3, size);
    *z0 = world_zone_clamp((p->z - 1) >> 3, size);
    *x1 = world_zone_clamp((p->x + p->size_x) >> 3, size);
    *z1 = world_zone_clamp((p->z + p->size_z) >> 3, size);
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

/* Lists every placement by the zone it is finished with, and every sharelight
 * one by the zones it reaches. */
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
    z->reach_first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*z->reach_first));
    assert(z->reach_first);
    z->gathered = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones, sizeof(*z->gathered));
    assert(z->gathered);

    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement* p = &z->placements[i];
        struct ToriDraw_SceneElement const* el =
            ToriDraw_SceneElementGet(builder->scene, p->element_id);

        assert(el);
        p->zone = (int16_t)world_zone_of_position(&el->world_position, z->size);
        z->member_first[p->zone + 2]++;
        if( p->light >= 0 && p->shared )
        {
            int x0, z0, x1, z1;

            world_placement_reach(p, z->size, &x0, &z0, &x1, &z1);
            for( int rz = z0; rz <= z1; rz++ )
                for( int rx = x0; rx <= x1; rx++ )
                    z->reach_first[rx + rz * z->size + 2]++;
        }
    }
    (void)world_zone_starts(z->member_first, zones);
    z->reach = ToriMem_Alloc(
        ToriMem_Scene(),
        (size_t)(world_zone_starts(z->reach_first, zones) + 1) * sizeof(*z->reach));
    assert(z->reach);
    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[i];

        z->members[z->member_first[p->zone + 1]++] = i;
        if( p->light >= 0 && p->shared )
        {
            int x0, z0, x1, z1;

            world_placement_reach(p, z->size, &x0, &z0, &x1, &z1);
            for( int rz = z0; rz <= z1; rz++ )
                for( int rx = x0; rx <= x1; rx++ )
                    z->reach[z->reach_first[rx + rz * z->size + 1]++] = i;
        }
    }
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

/* Every gather that covers a tile of zone `zone`, made if it has not been. */
static void
world_zone_gather(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildZones* z = &builder->zones;

    if( z->gathered[zone] )
        return;
    z->gathered[zone] = 1;
    for( int r = z->reach_first[zone]; r < z->reach_first[zone + 1]; r++ )
    {
        struct WorldBuildPlacement* p = &z->placements[z->reach[r]];

        if( p->gathered )
            continue;
        p->gathered = 1;
        world_placement_make_model(builder, p);
        sharelight_gather_element(
            builder, &builder->sharelight_map->pool[p->light].element, p->x, p->z, p->level);
    }
}

/* ---- what a zone needs that has not come ------------------------------------- */

/* Distinct models one zone can want; a power of two, twice over. */
#define WORLD_ZONE_WANTED_SLOTS 32768

struct WorldZoneWants
{
    int* ids;
    int cap;
    int count;
};

static void
world_want_id(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    int id)
{
    int32_t* slots = builder->zones.wanted;
    uint32_t at = ((uint32_t)id * 2654435761u) & (WORLD_ZONE_WANTED_SLOTS - 1u);

    while( slots[at] )
    {
        if( slots[at] == id + 1 )
            return;
        at = (at + 1u) & (WORLD_ZONE_WANTED_SLOTS - 1u);
    }
    assert(wants->count < WORLD_ZONE_WANTED_SLOTS / 2);
    slots[at] = id + 1;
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
    key = World_ArenaKey(builder->world, scenery_model_key(config_loc->id, p->shape, p->rotation));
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

/* What gathering for `p` would touch (sharelight_gather_element). */
static void
world_want_gather(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    struct WorldBuildPlacement const* p)
{
    struct SharelightMap* map = builder->sharelight_map;
    struct TileCoord tiles[ADJACENT_TILES_COUNT];
    int const count = gather_adjacent_tiles(
        map->width,
        map->height,
        tiles,
        ADJACENT_TILES_COUNT,
        p->x,
        p->z,
        p->level,
        p->size_x,
        p->size_z);

    world_want_placement(builder, wants, p);
    for( int t = 0; t < count; t++ )
        for( int32_t k = sharelight_map_tile_at(map, tiles[t].x, tiles[t].z, tiles[t].level)
                             ->sharelight_head;
             k != -1;
             k = map->pool[k].next )
            world_want_placement(
                builder, wants, &builder->zones.placements[map->pool[k].element.placement]);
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
    int gathers_of = -1;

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

        /* A zone with no loc in it is finished on the way to the next. */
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
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[z->members[m]];
        int const anchor = (p->x >> 3) + (p->z >> 3) * z->size;

        world_want_placement(builder, &wants, p);
        /* As world_zone_finish: every gather that covers the zone it is
         * anchored in. */
        if( p->light < 0 || !p->shared || anchor == gathers_of || z->gathered[anchor] )
            continue;
        gathers_of = anchor;
        for( int r = z->reach_first[anchor]; r < z->reach_first[anchor + 1]; r++ )
            if( !z->placements[z->reach[r]].gathered )
                world_want_gather(builder, &wants, &z->placements[z->reach[r]]);
    }
    return wants.count;
}

/* The models of one map loc whose facts nobody has, as it would be placed. */
static void
world_want_facts(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    struct ToriRS_MapLoc const* map_loc)
{
    struct ToriRS_Location* config_loc = WorldAssets_Location(&builder->assets, map_loc->loc_id);
    int model_ids[10] = { 0 };
    int count;

    if( config_loc )
        config_loc = world_builder_resolve_loc(builder, config_loc);
    if( !config_loc )
        return;
    count = scenery_loc_model_ids(
        builder, config_loc, scenery_model_shape(map_loc->shape_select), model_ids);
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
                    world_want_facts(builder, wants, &map_locs->locs[l]);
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
                world_want_facts(builder, wants, map_loc);
        }
    }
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

/* Finish zone `zone`: its models, everything that reaches them, their light.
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
    for( int m = z->member_first[zone]; m < end; m++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[z->members[m]];

        if( p->light >= 0 && p->shared )
            world_zone_gather(builder, (p->x >> 3) + (p->z >> 3) * z->size);
    }
    t0 = timing ? wb_now_ms() : 0.0;
    cur->t_merge += t0 - t;
    for( int m = z->member_first[zone]; m < end; m++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[z->members[m]];
        struct SharelightMapElement* e;

        /* A prototype was lit when it was built (scenery_acquire_model). */
        if( p->light < 0 )
            continue;
        e = &builder->sharelight_map->pool[p->light].element;
        assert(!e->lit);
        if( p->shared )
            sharelight_apply_element(builder, e);
        else
            defaultlight_element(builder, e);
        e->lit = true;
    }
    cur->t_apply += timing ? wb_now_ms() - t0 : 0.0;
}

#include "world_zone_final.u.c"

enum WorldLightStage
{
    WORLD_LIGHT_ZONES = 0,
    WORLD_LIGHT_DONE,
};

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
        z->finished = cur->at;
        if( !empty )
            break;
    }
    if( cur->at < z->size * z->size )
        return 0;
    cur->stage = WORLD_LIGHT_DONE;
    if( wb_timing_on() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "rebuild_timing: zones model=%.1fms merge=%.1fms apply=%.1fms\n",
            cur->t_model,
            cur->t_merge,
            cur->t_apply);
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
