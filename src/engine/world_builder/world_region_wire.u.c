#ifndef WORLD_REGION_WIRE_U_C
#define WORLD_REGION_WIRE_U_C

#include "painters/painters.h"
#include "toridraw_brightness.h"
#include "world_builder.h"
#include "world_wire_parts.h"
#include "world/map/minimap.h"
#include "world/world_wire.h"

/*
 * THE REGION AS BYTES: what a builder that has one (WorldBuilder_RegionComplete)
 * tells the game of it. The window and what the build read of it; every
 * element's name and place, by zone, with the writer's element index; the
 * World's half and the painter's. No model: those come with the zones
 * (world_zone_wire.u.c), by the same element indices.
 *
 * AN ELEMENT'S NAME is the same in every window that has what it is: the loc,
 * what it is shown as, how it stands and where in its zone; or that it is the
 * ground of a tile. So a zone two windows have, of the same map (the zone facts),
 * is the same if its names are, in their order: the order of the map squares'
 * locs, then of the tiles.
 */

/* ---- written -------------------------------------------------------------- */

static uint32_t
world_name_mix(
    uint32_t name,
    int value)
{
    name = (name ^ (uint32_t)value) * 0x85ebca6bu;
    return name ^ name >> 15;
}

/* `level`: of the tile it is the ground of, or -1. */
static uint32_t
world_element_name(
    struct WorldBuilder* builder,
    int id,
    int level,
    struct ToriDraw_Position const* place)
{
    struct World_EntityPool* const pool = &builder->world->entities.scenery;
    uint32_t name = 0x9e3779b9u;

    name = world_name_mix(name, place->x);
    name = world_name_mix(name, place->z);
    name = world_name_mix(name, level);
    if( level < 0 && id < pool->count && World_EntityPoolIsActive(pool, id) )
    {
        struct WorldEntity_Scenery const* const sc = World_EntityPoolGet(pool, id);

        name = world_name_mix(name, sc->loc_id);
        name = world_name_mix(name, sc->shown_loc_id);
        name = world_name_mix(name, sc->shape * 4 + sc->angle);
        name = world_name_mix(name, sc->grid_position.level);
    }
    return name ? name : 1u;
}

/* The elements by the zone they are in, each zone's in the order they were made. */
struct WorldRegionElements
{
    int side;
    /* By zone, one further: how many, then where the next one goes. */
    int* first;
    struct WorldWireElement* all;
    int count;
    int limit;
};

/* One more in the zone at `place`; with `all`, put there. `level`: of the tile it is the
 * ground of, or -1. */
static void
world_region_put_one(
    struct WorldBuilder* builder,
    struct WorldRegionElements* to,
    int id,
    int level,
    struct ToriDraw_Position place)
{
    int const zone = world_zone_of_position(&place, to->side);

    if( !to->all )
    {
        to->first[zone + 2]++;
        to->count++;
        to->limit = id + 1 > to->limit ? id + 1 : to->limit;
        return;
    }
    place.x -= zone % to->side * TORIDRAW_ZONE_UNITS;
    place.z -= zone / to->side * TORIDRAW_ZONE_UNITS;
    to->all[to->first[zone + 1]++] =
        (struct WorldWireElement){ id, world_element_name(builder, id, level, &place), place };
}

/* The locs, each by its place among the placements, and the ground of every tile that has
 * one: a number after them. */
static void
world_region_each_element(
    struct WorldBuilder* builder,
    struct WorldRegionElements* to)
{
    struct WorldBuildZones const* const z = &builder->zones;
    struct World const* const world = builder->world;
    int const size = world->_scene_size;

    for( int i = 0; i < z->placement_count; i++ )
        world_region_put_one(builder, to, i, -1, world_placement_position(&z->placements[i]));
    for( int i = 0; i < size * size * WORLD_MAP_TERRAIN_LEVELS; i++ )
        if( world->terrain_element[i] >= 0 )
            world_region_put_one(
                builder,
                to,
                ToriDraw_ElementIndexOfRaw(world->terrain_element[i]),
                i / (size * size),
                (struct ToriDraw_Position){
                    .x = i % size * WORLD_TILE_SIZE,
                    .z = i / size % size * WORLD_TILE_SIZE,
                });
}

static void
world_region_put_elements(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out)
{
    int const side = (builder->build.scene_size + 7) / 8;
    struct WorldRegionElements to = { .side = side };

    to.first = ToriMem_Calloc(ToriMem_Scene(), (size_t)(side * side + 2), sizeof(*to.first));
    assert(to.first);
    world_region_each_element(builder, &to);
    for( int i = 2; i < side * side + 2; i++ )
        to.first[i] += to.first[i - 1];
    to.all = ToriMem_Calloc(ToriMem_Scene(), (size_t)to.count + 1u, sizeof(*to.all));
    assert(to.all);
    world_region_each_element(builder, &to);
    ToriDraw_WirePutI32(out, to.limit);
    ToriDraw_WirePutI32(out, side);
    ToriDraw_WirePutI32(out, to.count);
    ToriDraw_WirePut(out, to.first, (size_t)(side * side + 1) * sizeof(*to.first));
    ToriDraw_WirePut(out, to.all, (size_t)to.count * sizeof(*to.all));
    ToriMem_Free(ToriMem_Scene(), to.all);
    ToriMem_Free(ToriMem_Scene(), to.first);
}

void
WorldBuilder_RegionPut(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out)
{
    struct WorldBuilderBuild const* b;

    assert(builder);
    assert(out);
    assert(WorldBuilder_RegionComplete(builder));
    b = &builder->build;
    ToriDraw_WirePutI32(out, b->kind);
    ToriDraw_WirePutI32(out, b->zone_center_x);
    ToriDraw_WirePutI32(out, b->zone_center_z);
    ToriDraw_WirePutI32(out, b->scene_size);
    ToriDraw_WirePutI32(out, b->chunk_count);
    ToriDraw_WirePut(out, b->chunks_xz, (size_t)b->chunk_count * 2 * sizeof(int));
    ToriDraw_WirePut(out, &builder->zone_facts, sizeof(builder->zone_facts));
    world_region_put_elements(builder, out);
    World_SetLoadComplete(builder->world, true);
    World_WireScenePut(out, builder->world);
    World_WireProvenancePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
    WorldBuilder_WireHiddenPut(out, builder);
}

void
WorldBuilder_RegionPutDone(struct WorldBuilder* builder)
{
    assert(builder);
    assert(WorldBuilder_RegionComplete(builder));
    World_DropForGame(builder->world);
    WorldPaint_Drop(builder->paint);
    blendmap_drop_underlays(builder->blendmap);
}

/* ---- read ----------------------------------------------------------------- */

enum
{
    /* An empty World and painter for the window: about what so many units take. */
    WORLD_REGION_EMPTY_UNITS = 64,
    WORLD_REGION_PLACES_A_UNIT = 12,
};

void
WorldRegionReader_Begin(
    struct WorldRegionReader* self,
    void const* bytes,
    size_t size)
{
    struct ToriDraw_WireIn in;

    assert(self);
    assert(bytes);
    memset(self, 0, sizeof(*self));
    ToriDraw_WireIn(&in, bytes, size);
    self->kind = ToriDraw_WireGetI32(&in);
    self->zone_x = ToriDraw_WireGetI32(&in);
    self->zone_z = ToriDraw_WireGetI32(&in);
    self->scene_size = ToriDraw_WireGetI32(&in);
    self->chunk_count = ToriDraw_WireGetI32(&in);
    self->chunks = ToriDraw_WireTake(&in, (size_t)self->chunk_count * 2 * sizeof(int));
    ToriDraw_WireGet(&in, &self->facts, sizeof(self->facts));
    self->limit = ToriDraw_WireGetI32(&in);
    self->side = ToriDraw_WireGetI32(&in);
    self->element_count = ToriDraw_WireGetI32(&in);
    {
        size_t const firsts = (size_t)(self->side * self->side + 1) * sizeof(int32_t);

        self->zone_first = ToriMem_Alloc(ToriMem_Scene(), firsts);
        assert(self->zone_first);
        ToriDraw_WireGet(&in, self->zone_first, firsts);
    }
    self->elements =
        ToriDraw_WireTake(&in, (size_t)self->element_count * sizeof(struct WorldWireElement));
    World_WireReader_Begin(&self->world, &in);
    PainterWireReader_Begin(&self->painter, &in);
    self->hidden = in.base + in.at;
    self->hidden_bytes = in.size - in.at;

    self->sections[WORLD_REGION_EMPTY] =
        (struct ToriDraw_WireSection){ NULL, WORLD_REGION_EMPTY_UNITS, 1 };
    self->sections[WORLD_REGION_PLACES] = (struct ToriDraw_WireSection){
        NULL, (uint32_t)self->element_count, WORLD_REGION_PLACES_A_UNIT
    };
    self->sections[WORLD_REGION_WORLD] =
        (struct ToriDraw_WireSection){ NULL, World_WireReader_Units(&self->world), 1 };
    self->sections[WORLD_REGION_PAINTER] =
        (struct ToriDraw_WireSection){ NULL, PainterWireReader_Units(&self->painter), 1 };
    self->sections[WORLD_REGION_REST] = (struct ToriDraw_WireSection){ NULL, 1, 1 };

    self->map = ToriMem_Alloc(ToriMem_Scene(), (size_t)(self->limit + 1) * sizeof(*self->map));
    self->zones =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)(self->side * self->side), sizeof(*self->zones));
    assert(self->map);
    assert(self->zones);
}

uint32_t
WorldRegionReader_Units(struct WorldRegionReader const* self)
{
    assert(self);
    return ToriDraw_WireSectionsUnits(self->sections, WORLD_REGION_SECTIONS);
}

static struct WorldWireElement const*
world_region_element(
    struct WorldRegionReader const* self,
    int at)
{
    return (struct WorldWireElement const*)self->elements + at;
}

bool
WorldRegionReader_ZoneIs(
    struct WorldRegionReader const* self,
    struct ToriDraw_Scene const* scene,
    int place,
    ToriDraw_ZoneId zone)
{
    int const side = self->side;
    int const from = self->zone_first[place];
    int const to = self->zone_first[place + 1];
    int const have = ToriDraw_SceneZoneElementCount(scene, zone);
    int at = 0;

    assert(place >= 0);
    assert(place < side * side);
    for( int e = from; e < to; e++, at++ )
    {
        while( at < have &&
               ToriDraw_SceneZoneNameAt(scene, zone, at) != world_region_element(self, e)->name )
            at++;
        if( at >= have )
            return false;
    }
    /* A loc whose foot is outside the window is not of it, and may stand in a
     * zone at its edge as it was. */
    return have == to - from || place % side == 0 || place / side == 0 ||
           place % side == side - 1 || place / side == side - 1;
}

/* Elements [from, to): of a carried zone, those it has; else new ones. */
static void
world_region_read_places(
    struct WorldRegionReader* self,
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId const* carried,
    uint32_t from,
    uint32_t to)
{
    for( uint32_t e = from; e < to; e++ )
    {
        struct WorldWireElement const* const element = world_region_element(self, (int)e);
        ToriDraw_ZoneId zone;
        int id;

        while( self->zone_first[self->place + 1] <= (int32_t)e )
        {
            self->place++;
            self->place_at = 0;
        }
        zone = self->zones[self->place];
        assert(element->element >= 0);
        assert(element->element < self->limit);
        if( carried[self->place] == TORIDRAW_ZONE_ID_NONE )
            id = ToriDraw_SceneZoneElementAdd(scene, zone, element->name, &element->place);
        else
        {
            while( ToriDraw_SceneZoneNameAt(scene, zone, self->place_at) != element->name )
                self->place_at++;
            id = ToriDraw_SceneZoneElementAt(scene, zone, self->place_at++);
        }
        self->map[element->element] = id;
        self->slots = id + 1 > self->slots ? id + 1 : self->slots;
    }
}

/* An empty World and painter for the window, and its zones. */
static void
world_region_read_empty(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder,
    ToriDraw_ZoneId const* carried)
{
    struct World* const world = builder->world;

    if( self->kind == WORLD_BUILD_CHUNKLIST )
        World_ResetSceneChunkList(world, self->chunks, self->chunk_count);
    else
        World_ResetScene(world, self->zone_x, self->zone_z, self->scene_size);
    WorldPaint_Reset(builder->paint);
    builder->zone_facts = self->facts;
    /* Decided where the region was made (world_builder_lowmem_decide). The level
     * change is found from it (App_WorldLowmemLevelPoll). */
    builder->lowmem_level_only = self->facts.lowmem_level_only;
    for( int i = 0; i < self->limit; i++ )
        self->map[i] = -1;
    for( int i = 0; i < self->side * self->side; i++ )
        self->zones[i] = carried[i] != TORIDRAW_ZONE_ID_NONE
                             ? carried[i]
                             : ToriDraw_SceneZoneNew(
                                   builder->scene,
                                   builder->static_pool / TORIDRAW_SCENE_POOL_VIEW_STRIDE,
                                   world->_base_tile_x / 8 + i % self->side,
                                   world->_base_tile_z / 8 + i / self->side,
                                   self->zone_first[i + 1] - self->zone_first[i]);
}

/* An area sound's ids are this side's config's: the config outlives the scene
 * (World_AddAreaSound). */
static void
world_region_read_sounds(struct WorldBuilder* builder)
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

static void
world_region_read_rest(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder)
{
    struct ToriDraw_WireIn in;

    World_WireReader_End(&self->world, builder->world);
    if( !ToriDraw_IsBrightnessDefault() )
        minimap_palette_change_levels(builder->world->minimap, g_toridraw_brightness_levels);
    PainterWireReader_End(&self->painter, builder->paint->painter);
    world_region_read_sounds(builder);
    ToriDraw_WireIn(&in, self->hidden, self->hidden_bytes);
    WorldBuilder_WireHiddenGet(&in, builder);
    assert(in.at == in.size);
}

void
WorldRegionReader_Read(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder,
    ToriDraw_ZoneId const* carried,
    uint32_t units)
{
    int which;
    uint32_t from;
    uint32_t to;

    assert(self);
    assert(builder);
    assert(carried);
    while( ToriDraw_WireSectionsNext(
        self->sections, WORLD_REGION_SECTIONS, &self->cursor, &units, &which, &from, &to) )
    {
        struct ToriDraw_WireMap const map = {
            .elements = self->map,
            .limit = self->limit,
            .slots = self->slots,
            .index_mask = TORIDRAW_ELEMENT_INDEX_MASK,
        };

        switch( (enum WorldRegionSection)which )
        {
        case WORLD_REGION_EMPTY:
            /* With the first of them, whole. */
            if( from == 0 )
                world_region_read_empty(self, builder, carried);
            continue;
        case WORLD_REGION_PLACES:
            world_region_read_places(self, builder->scene, carried, from, to);
            continue;
        case WORLD_REGION_WORLD:
            World_WireReader_Read(&self->world, builder->world, &map, to - from);
            continue;
        case WORLD_REGION_PAINTER:
            PainterWireReader_Read(&self->painter, builder->paint->painter, &map, to - from);
            continue;
        case WORLD_REGION_REST:
            world_region_read_rest(self, builder);
            continue;
        case WORLD_REGION_SECTIONS:
            break;
        }
        assert(0 && "no such section");
    }
}

void
WorldRegionReader_End(struct WorldRegionReader* self)
{
    assert(self);
    ToriMem_Free(ToriMem_Scene(), self->zone_first);
    ToriMem_Free(ToriMem_Scene(), self->map);
    ToriMem_Free(ToriMem_Scene(), self->zones);
    memset(self, 0, sizeof(*self));
}

#endif
