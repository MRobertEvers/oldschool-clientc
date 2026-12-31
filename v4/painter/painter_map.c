#include "painter/painter_map.h"

#include "engine/world_builder/world_paint.h"
#include "mem/torirs_mem.h"
#include "painters/painters_i.h"
#include "toridraw_element_id.h"
#include "world/world.h"

#include <assert.h>

/* Of v3's reader's units, in one piece: about what a phone does in half a millisecond. */
#define UNITS_A_PIECE 48

struct PainterMap*
PainterMap_New(
    struct World* world,
    struct ToriDraw_WireIn bytes)
{
    struct PainterMap* const map = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*map));
    int const locs = world->entities.scenery.count;

    assert(map);
    map->base_x = world->_base_tile_x >> 3;
    map->base_z = world->_base_tile_z >> 3;
    map->side = world->_scene_size >> 3;
    map->zones =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)(map->side * map->side), sizeof(*map->zones));
    assert(map->zones);
    map->loc_elements =
        ToriMem_Alloc(ToriMem_Scene(), ((size_t)locs + 1) * sizeof(*map->loc_elements));
    assert(map->loc_elements);
    map->identity = ToriMem_Alloc(ToriMem_Scene(), ((size_t)locs + 1) * sizeof(*map->identity));
    assert(map->identity);
    map->loc_count = locs;
    for( int i = 0; i < locs; i++ )
    {
        map->loc_elements[i] = -1;
        map->identity[i] = i;
    }
    map->grid = WorldPaint_New(world, NULL);
    WorldPaint_Reset(map->grid);
    PainterWireReader_Begin(&map->reader, &bytes);
    map->units_left = PainterWireReader_Units(&map->reader);
    return map;
}

bool
PainterMap_ReadStep(struct PainterMap* map)
{
    uint32_t const units = map->units_left < UNITS_A_PIECE ? map->units_left : UNITS_A_PIECE;
    struct ToriDraw_WireMap const same = {
        .elements = map->identity,
        .limit = map->loc_count,
        .slots = map->loc_count,
        .index_mask = TORIDRAW_ELEMENT_INDEX_MASK,
    };

    PainterWireReader_Read(&map->reader, map->grid->painter, &same, units);
    map->units_left -= units;
    if( map->units_left > 0 )
        return false;
    PainterWireReader_End(&map->reader, map->grid->painter);
    ToriMem_Free(ToriMem_Scene(), map->identity);
    map->identity = NULL;
    return true;
}

void
PainterMap_FreeGrid(struct PainterMap* map)
{
    assert(map);
    WorldPaint_Free(map->grid);
    map->grid = NULL;
}

void
PainterMap_Free(struct PainterMap* map)
{
    if( !map )
        return;
    for( int i = 0; i < map->side * map->side; i++ )
        ToriMem_Free(ToriMem_Scene(), map->zones[i].locs);
    ToriMem_Free(ToriMem_Scene(), map->zones);
    ToriMem_Free(ToriMem_Scene(), map->loc_elements);
    ToriMem_Free(ToriMem_Scene(), map->identity);
    WorldPaint_Free(map->grid);
    ToriMem_Free(ToriMem_Scene(), map);
}

struct PainterMapZone*
PainterMap_GetZone(
    struct PainterMap const* map,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - map->base_x;
    int const z = zone_z - map->base_z;

    return x < 0 || z < 0 || x >= map->side || z >= map->side ? NULL
                                                              : &map->zones[x + z * map->side];
}

/* Where an element says what is drawn of it. */
static int*
get_element_id(
    struct PainterMap const* map,
    int element)
{
    struct PaintersElement* const e = painter_element_at(map->grid->painter, element);

    if( e->kind == PNTRELEM_SCENERY )
        return (int*)&e->_scenery.entity;
    if( e->kind == PNTRELEM_WALL_A || e->kind == PNTRELEM_WALL_B )
        return (int*)&e->_wall.entity;
    if( e->kind == PNTRELEM_WALL_DECOR )
        return (int*)&e->_wall_decor.entity;
    assert(e->kind == PNTRELEM_GROUND_DECOR);
    return &e->_ground_decor.entity;
}

int
PainterMap_ListIds(
    struct PainterMap const* map,
    struct World const* world,
    int* out)
{
    int const tiles = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    int count = 0;

    for( int i = 0; i < map->loc_count + tiles; i++ )
    {
        int const loc = i < map->loc_count ? map->loc_elements[i] : -1;
        int const id = i >= map->loc_count ? world->terrain_element[i - map->loc_count]
                       : loc >= 0          ? *get_element_id(map, loc)
                                           : 0;

        if( id > 0 && out )
            out[count] = id;
        count += id > 0;
    }
    return count;
}

void
PainterMap_SetLocId(
    struct PainterMap* map,
    int loc,
    int id)
{
    assert(loc >= 0);
    assert(loc < map->loc_count);
    if( map->loc_elements[loc] >= 0 )
        *get_element_id(map, map->loc_elements[loc]) = id;
}

void
PainterMap_RemoveLoc(
    struct PainterMap* map,
    int loc,
    int x,
    int z,
    int paint_level)
{
    struct Painter* const grid = map->grid->painter;
    int id;

    assert(loc >= 0);
    assert(loc < map->loc_count);
    if( map->loc_elements[loc] < 0 )
        return;
    id = *get_element_id(map, map->loc_elements[loc]);
    painter_release_wall(grid, x, z, paint_level, id);
    painter_release_scenery(grid, x, z, paint_level, id);
    painter_release_decor(grid, x, z, paint_level, id);
    map->loc_elements[loc] = -1;
}

void
PainterMap_ClearIds(
    struct PainterMap* map,
    struct World* world)
{
    struct Painter* const grid = map->grid->painter;
    int const tiles = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;

    for( int i = 0; i < grid->element_count; i++ )
    {
        int* const drawn = get_element_id(map, i);
        int const loc = ToriDraw_ElementIndexOfRaw(*drawn);

        assert(loc < map->loc_count);
        assert(map->loc_elements[loc] < 0);
        map->loc_elements[loc] = i;
        *drawn = -2 - loc;
    }
    for( int i = 0; i < tiles; i++ )
        if( world->terrain_element[i] >= 0 )
            world->terrain_element[i] = 0;
}

int
PainterMap_FindLoc(
    struct PainterMap const* map,
    int id)
{
    assert(map);
    assert(id > 0);
    for( int i = 0; i < map->loc_count; i++ )
        if( map->loc_elements[i] >= 0 && *get_element_id(map, map->loc_elements[i]) == id )
            return i;
    return -1;
}

int
PainterMap_GetLocId(
    struct PainterMap const* map,
    int loc)
{
    assert(map);
    assert(loc >= 0);
    return loc < map->loc_count && map->loc_elements[loc] >= 0
               ? *get_element_id(map, map->loc_elements[loc])
               : 0;
}
