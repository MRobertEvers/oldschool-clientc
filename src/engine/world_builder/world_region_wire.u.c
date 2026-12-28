#ifndef WORLD_REGION_WIRE_U_C
#define WORLD_REGION_WIRE_U_C

#include "painters/painters.h"
#include "world_builder.h"
#include "world_wire_parts.h"
#include "world/world_wire.h"

/*
 * THE REGION AS BYTES: what a builder that has one (WorldBuilder_RegionComplete)
 * tells the game of it. The window; every element's place, by the writer's
 * element index; the World's half and the painter's; and what the build left
 * out. No model: those come with the zones (world_zone_wire.u.c), by the same
 * element indices.
 */

void
WorldBuilder_RegionPut(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out)
{
    struct WorldBuilderBuild const* b;
    struct ToriDraw_Scene* scene;
    int elements = 0;
    int limit = 0;

    assert(builder);
    assert(out);
    assert(WorldBuilder_RegionComplete(builder));
    b = &builder->build;
    scene = builder->scene;
    ToriDraw_WirePutI32(out, b->kind);
    ToriDraw_WirePutI32(out, b->zone_center_x);
    ToriDraw_WirePutI32(out, b->zone_center_z);
    ToriDraw_WirePutI32(out, b->scene_size);
    ToriDraw_WirePutI32(out, b->chunk_count);
    ToriDraw_WirePut(out, b->chunks_xz, (size_t)b->chunk_count * 2 * sizeof(int));

    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        if( ToriDraw_SceneElementPool(scene, id) == builder->static_pool )
        {
            elements++;
            limit = id + 1 > limit ? id + 1 : limit;
        }
    ToriDraw_WirePutI32(out, limit);
    ToriDraw_WirePutI32(out, elements);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        if( ToriDraw_SceneElementPool(scene, id) == builder->static_pool )
        {
            struct WorldWireElement const place = {
                id,
                ToriDraw_SceneElementGet(scene, id)->world_position,
            };

            ToriDraw_WirePut(out, &place, sizeof(place));
        }

    World_SetLoadComplete(builder->world, true);
    World_WireScenePut(out, builder->world);
    World_WireProvenancePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
    WorldBuilder_WireHiddenPut(out, builder);
}

/* ---- read ----------------------------------------------------------------- */

static int
world_region_reader_element(
    void* userdata,
    int element_id)
{
    struct WorldRegionReader const* const self = userdata;

    return SceneryElement_Remap(element_id, self->map, self->map_limit);
}

/* An area sound's ids are this side's config's: the config outlives the scene
 * (World_AddAreaSound). */
static void
world_region_reader_sounds(struct WorldBuilder* builder)
{
    struct World* world = builder->world;

    for( int i = 0; i < world->area_sound_count; i++ )
    {
        struct World_AreaSound* sound = &world->area_sounds[i];
        struct ToriRS_Location const* loc;

        if( sound->sound_id_count <= 0 )
            continue;
        loc = WorldAssets_Location(&builder->assets, sound->loc_id);
        assert(loc);
        assert(loc->ambient_sound_ids);
        assert(loc->ambient_sound_id_count == sound->sound_id_count);
        sound->sound_ids = loc->ambient_sound_ids;
    }
}

void
WorldRegionReader_Begin(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder,
    void const* bytes,
    size_t size)
{
    int kind;
    int zone_x;
    int zone_z;
    int scene_size;
    int chunk_count;
    int const* chunks;

    assert(self);
    assert(builder);
    assert(bytes);
    memset(self, 0, sizeof(*self));
    self->builder = builder;
    ToriDraw_WireIn(&self->in, bytes, size);
    kind = ToriDraw_WireGetI32(&self->in);
    zone_x = ToriDraw_WireGetI32(&self->in);
    zone_z = ToriDraw_WireGetI32(&self->in);
    scene_size = ToriDraw_WireGetI32(&self->in);
    chunk_count = ToriDraw_WireGetI32(&self->in);
    chunks = ToriDraw_WireTake(&self->in, (size_t)chunk_count * 2 * sizeof(int));
    if( kind == WORLD_BUILD_CHUNKLIST )
        World_ResetSceneChunkList(builder->world, chunks, chunk_count);
    else
        World_ResetScene(builder->world, zone_x, zone_z, scene_size);
    WorldPaint_Reset(builder->paint);
    self->map_limit = ToriDraw_WireGetI32(&self->in);
    self->elements_left = ToriDraw_WireGetI32(&self->in);
    self->map = ToriMem_Alloc(ToriMem_Scene(), (size_t)(self->map_limit + 1) * sizeof(int));
    assert(self->map);
    for( int i = 0; i < self->map_limit; i++ )
        self->map[i] = -1;
}

static void
world_region_reader_places(
    struct WorldRegionReader* self,
    int count)
{
    struct ToriDraw_Scene* const scene = self->builder->scene;

    for( ; count > 0 && self->elements_left > 0; count--, self->elements_left-- )
    {
        struct WorldWireElement place;
        int id;

        ToriDraw_WireGet(&self->in, &place, sizeof(place));
        assert(place.element >= 0);
        assert(place.element < self->map_limit);
        id = ToriDraw_SceneElementAddPool(scene, self->builder->static_pool);
        self->map[place.element] = id;
        ToriDraw_SceneElementGet(scene, id)->world_position = place.position;
    }
}

enum WorldRegionReaderStep
WorldRegionReader_Next(struct WorldRegionReader const* self)
{
    assert(self);
    return self->elements_left > 0 ? WORLD_REGION_READ_PLACES : self->next;
}

void
WorldRegionReader_Step(
    struct WorldRegionReader* self,
    int places)
{
    struct WorldBuilder* builder;

    assert(self);
    builder = self->builder;
    switch( WorldRegionReader_Next(self) )
    {
    case WORLD_REGION_READ_PLACES:
        world_region_reader_places(self, places);
        return;
    case WORLD_REGION_READ_WORLD:
        World_WireSceneGet(&self->in, builder->world);
        World_WireProvenanceGet(&self->in, builder->world);
        world_region_reader_sounds(builder);
        SceneryElement_WireRemap(builder->world, self->map, self->map_limit);
        self->next = WORLD_REGION_READ_PAINTER;
        return;
    case WORLD_REGION_READ_PAINTER:
        painter_wire_get(&self->in, builder->paint->painter, world_region_reader_element, self);
        WorldBuilder_WireHiddenGet(&self->in, builder);
        assert(self->in.at == self->in.size);
        self->next = WORLD_REGION_READ_DONE;
        return;
    case WORLD_REGION_READ_DONE:
        break;
    }
    assert(0 && "the region is read");
}

void
WorldRegionReader_End(struct WorldRegionReader* self)
{
    assert(self);
    ToriMem_Free(ToriMem_Scene(), self->map);
    memset(self, 0, sizeof(*self));
}

#endif
