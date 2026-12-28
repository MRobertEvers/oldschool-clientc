#ifndef WORLD_ZONE_LIGHT_U_C
#define WORLD_ZONE_LIGHT_U_C

/*
 * The builder's side of the zone light (zonelight/zone_light_task.h): the
 * window's placements as one list a zone, a placement's model as the task
 * reads one, and the task's answers put where the scene keeps them.
 *
 * The lists are in world tiles and hold no element and no model: what a zone
 * would keep after the build. Here they live as long as the sharelight map.
 */

#include "zonelight/zone_light_task.h"

static struct ZoneLight
world_zone_light_of(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement const* p)
{
    struct SharelightMapElement const* e = &builder->sharelight_map->pool[p->light].element;

    return (struct ZoneLight){
        .model = (uint32_t)p->config_id,
        .place = (uint32_t)e->placement,
        .ambient = e->light_ambient,
        .contrast = e->light_attenuation,
        .height = (int16_t)heightmap_get_center(builder->world->heightmap, p->x, p->z, p->level),
        .tile = ZoneLight_Tile(p->x, p->z, p->level),
        .size_x = p->size_x,
        .size_z = p->size_z,
        .form = (uint8_t)(p->shape | p->rotation << 6),
    };
}

/* Every light of the window, once the last loc is placed. */
static void
world_zone_lights_list(struct WorldBuilder* builder)
{
    struct WorldBuildZones const* z = &builder->zones;
    struct SharelightMap* map = builder->sharelight_map;
    int const zones = z->size * z->size;
    int const n = z->placement_count;
    int* first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*first));
    struct ZoneLight* lights = ToriMem_Alloc(ToriMem_Scene(), ((size_t)n + 1) * sizeof(*lights));
    int alone = 0;

    assert(first);
    assert(lights);
    assert(!map->zones);
    /* A zone of the window is a zone of the world. */
    assert((builder->world->_base_tile_x & 7) == 0);
    assert((builder->world->_base_tile_z & 7) == 0);
    map->zones = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones, sizeof(*map->zones));
    assert(map->zones);
    map->zone_count = zones;
    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[i];

        if( p->light >= 0 && p->shared )
            first[(p->x >> 3) + (p->z >> 3) * z->size + 2]++;
        else if( p->light >= 0 )
            alone++;
    }
    (void)world_zone_starts(first, zones);
    map->alone = ToriMem_Alloc(ToriMem_Scene(), ((size_t)alone + 1) * sizeof(*map->alone));
    assert(map->alone);
    alone = 0;
    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[i];

        if( p->light >= 0 && p->shared )
            lights[first[(p->x >> 3) + (p->z >> 3) * z->size + 1]++] =
                world_zone_light_of(builder, p);
        else if( p->light >= 0 )
        {
            map->pool[p->light].element.listed = alone;
            map->alone[alone++] = world_zone_light_of(builder, p);
        }
    }
    for( int zone = 0; zone < zones; zone++ )
    {
        int const count = first[zone + 1] - first[zone];
        struct ZoneLights* list = ZoneLights_Write(
            ToriMem_Alloc(ToriMem_Scene(), ZoneLights_Bytes(count)),
            (builder->world->_base_tile_x >> 3) + zone % z->size,
            (builder->world->_base_tile_z >> 3) + zone / z->size,
            &lights[first[zone]],
            count);

        map->zones[zone] = list;
        for( int i = 0; i < count; i++ )
            map->pool[z->placements[list->lights[i].place].light].element.listed = i;
    }
    ToriMem_Free(ToriMem_Scene(), lights);
    ToriMem_Free(ToriMem_Scene(), first);
    ZoneLightTask_Init(&map->task, ToriMem_Scene());
}

/* The model of placement `p` as the task reads one; no faces for one that has
 * nothing to light. */
static struct ZoneLightModel
world_zone_light_model(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement const* p)
{
    struct ToriDraw_SceneElement const* el =
        ToriDraw_SceneElementGet(builder->scene, p->element_id);
    struct ZoneLightModel none = { 0 };
    struct ToriDraw_Model const* m;

    if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) )
        return none;
    m = el->model.u.model.model;
    if( !ToriDraw_ModelIsLightable(m) )
        return none;
    return (struct ZoneLightModel){
        .vertex_count = m->vertex_count,
        .face_count = m->face_count,
        .vertices_x = m->vertices_x,
        .vertices_y = m->vertices_y,
        .vertices_z = m->vertices_z,
        .face_indices_a = m->face_indices_a,
        .face_indices_b = m->face_indices_b,
        .face_indices_c = m->face_indices_c,
        .face_colors = m->face_colors,
        .face_alphas = m->face_alphas,
        .face_textures = m->face_textures,
        .face_infos = m->face_infos,
    };
}

/* What zone `zone` is lit with: the placements that are finished with it, and
 * the halo. No model is touched. */
static void
world_zone_light_plan(
    struct WorldBuilder* builder,
    struct ZoneLightTask* task,
    int zone)
{
    struct WorldBuildZones const* z = &builder->zones;
    struct SharelightMap const* map = builder->sharelight_map;
    struct ZoneLightsAround const around = ZoneLightsAround_Make(
        (struct ZoneLights const* const*)map->zones,
        builder->world->_base_tile_x >> 3,
        builder->world->_base_tile_z >> 3,
        z->size,
        z->size);

    ZoneLightTask_Begin(task, &around);
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* p = &z->placements[z->members[m]];

        /* A prototype was lit when it was built (scenery_acquire_model). */
        if( p->light < 0 )
            continue;
        if( p->shared )
            ZoneLightTask_Add(
                task,
                map->zones[(p->x >> 3) + (p->z >> 3) * z->size],
                map->pool[p->light].element.listed);
        else
            ZoneLightTask_AddAlone(task, &map->alone[map->pool[p->light].element.listed]);
    }
    ZoneLightTask_Plan(task);
}

/* How many zones off the shape of a zone's placements can light another. */
static int
world_zone_light_reach(struct WorldBuilder const* builder)
{
    struct SharelightMap const* map = builder->sharelight_map;
    int footprint = 1;

    for( int zone = 0; zone < map->zone_count; zone++ )
    {
        footprint = map->zones[zone]->reach_x > footprint ? map->zones[zone]->reach_x : footprint;
        footprint = map->zones[zone]->reach_z > footprint ? map->zones[zone]->reach_z : footprint;
    }
    return ZoneLights_ReachZones(footprint);
}

static struct ZoneLightParams
world_zone_light_params(void)
{
    struct ToriDraw_LightProfile const* p = ToriDraw_LightSceneProfile();

    return (struct ZoneLightParams){ p->ambient, p->attenuation, p->src_x, p->src_y, p->src_z };
}

/* What the task answered beside the colours, which it wrote in place: the
 * face types become the model's own, and the colours are shared. */
static void
world_zone_light_keep(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement const* p,
    struct ToriDraw_SceneElement* el,
    struct ZoneLightItem const* item)
{
    if( item->hid )
    {
        struct ToriDraw_Model* m = el->model.u.model.model;

        if( ToriDraw_FaceInfosOwned(m->face_infos) )
        {
            /* Its own words may be a slice of the model's one block. */
            memcpy(
                (uint32_t*)m->face_infos.words,
                item->infos.words,
                ToriDraw_FaceInfosWordCount(item->infos.count) * sizeof(uint32_t));
            m->face_infos.flags |= item->infos.flags & TORIDRAW_FACEINFOS_ANY_MASK;
        }
        else
        {
            struct WorldMemScope const scope = world_zone_scope(builder, p->zone);

            m->face_infos = item->infos;
            ToriDraw_ModelFaceInfosMakeOwn(m);
            world_mem_scope_leave(scope);
        }
    }
    sharelight_intern_colours(builder, el);
}

/* Light zone `zone`, whose own models are made; the halo's are made here. */
static void
world_zone_light(
    struct WorldBuilder* builder,
    int zone)
{
    struct ZoneLightTask* task = &builder->sharelight_map->task;
    struct ZoneLightParams const params = world_zone_light_params();

    world_zone_light_plan(builder, task, zone);
    for( int i = 0; i < task->item_count; i++ )
    {
        struct WorldBuildPlacement* p = &builder->zones.placements[task->items[i].light->place];

        world_placement_make_model(builder, p);
        task->items[i].model = world_zone_light_model(builder, p);
    }
    for( int i = 0; i < task->own_count; i++ )
    {
        struct ZoneLightItem const* item = &task->items[i];
        struct ToriDraw_SceneElement* el;
        struct ToriDraw_Model* m;

        if( item->model.face_count == 0 )
        {
            ZoneLightTask_Light(task, i, params, NULL, NULL, NULL);
            continue;
        }
        el = ToriDraw_SceneElementGet(
            builder->scene, builder->zones.placements[item->light->place].element_id);
        m = el->model.u.model.model;
        /* Lit once: interned colours are other placements' too. */
        assert(!ToriDraw_LitColoursIsInterned(el->model));
        sharelight_colours_begin(builder, el);
        ZoneLightTask_Light(task, i, params, m->face_colors_a, m->face_colors_b, m->face_colors_c);
        world_zone_light_keep(builder, &builder->zones.placements[item->light->place], el, item);
    }
}

#endif
