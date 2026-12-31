#include "painter/painter_map.h"

#include "mem/torirs_mem.h"
#include "painter/world_painter.h"
#include "painters/painters_i.h"
#include "toridraw_element_id.h"
#include "world/world.h"

#include <assert.h>

/* Of v3's reader's units, in one piece: about what a phone does in half a millisecond. */
#define UNITS_A_PIECE 48

struct PainterMap*
PainterMap_New(
    struct World const* world,
    struct ToriDraw_WireIn bytes)
{
    struct PainterMap* const map = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*map));
    int const locs = world->entities.scenery.count;
    int const size = world->_scene_size;
    int const tiles = size * size * WORLD_MAP_TERRAIN_LEVELS;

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
    map->ground = ToriMem_Alloc(ToriMem_Scene(), (size_t)tiles * sizeof(*map->ground));
    assert(map->ground);
    for( int i = 0; i < tiles; i++ )
        map->ground[i] = world->terrain_element[i] >= 0 ? 0 : -1;
    map->grid = painter_new(size, size, WORLD_MAP_TERRAIN_LEVELS, PAINTER_NEW_CTX_BUCKET);
    assert(map->grid);
    painter_bind_terrain(
        map->grid,
        map->ground,
        world->heightmap->heights,
        world->heightmap->size_x,
        world->heightmap->size_z);
    map->no_cull_map = painters_cullmap_new_nocull();
    assert(map->no_cull_map);
    painter_set_cullmap(map->grid, map->no_cull_map);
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

    PainterWireReader_Read(&map->reader, map->grid, &same, units);
    map->units_left -= units;
    if( map->units_left > 0 )
        return false;
    PainterWireReader_End(&map->reader, map->grid);
    ToriMem_Free(ToriMem_Scene(), map->identity);
    map->identity = NULL;
    return true;
}

void
PainterMap_FreeGrid(struct PainterMap* map)
{
    assert(map);
    if( map->grid )
        painter_free(map->grid);
    if( map->no_cull_map )
        painters_cullmap_free(map->no_cull_map);
    ToriMem_Free(ToriMem_Scene(), map->ground);
    map->grid = NULL;
    map->no_cull_map = NULL;
    map->ground = NULL;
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
    PainterMap_FreeGrid(map);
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
    struct PaintersElement* const e = painter_element_at(map->grid, element);

    if( e->kind == PNTRELEM_SCENERY )
        return (int*)&e->_scenery.entity;
    if( e->kind == PNTRELEM_WALL_A || e->kind == PNTRELEM_WALL_B )
        return (int*)&e->_wall.entity;
    if( e->kind == PNTRELEM_WALL_DECOR )
        return (int*)&e->_wall_decor.entity;
    assert(e->kind == PNTRELEM_GROUND_DECOR);
    return &e->_ground_decor.entity;
}

/* What stands in the grid for a loc of which nothing is drawn: a number that no other loc has. */
static int
get_empty_element_id(int loc)
{
    return -2 - loc;
}

int
PainterMap_ListIds(
    struct PainterMap const* map,
    int* out)
{
    int const tiles = map->side * map->side * PAINTER_MAP_ZONE_TILES;
    int count = 0;

    for( int i = 0; i < map->loc_count + tiles; i++ )
    {
        int const loc = i < map->loc_count ? map->loc_elements[i] : -1;
        int const id = i >= map->loc_count ? map->ground[i - map->loc_count]
                       : loc >= 0          ? *get_element_id(map, loc)
                                           : 0;

        if( id > 0 && out )
            out[count] = id;
        count += id > 0;
    }
    return count;
}

void
PainterMap_SetZoneGround(
    struct PainterMap* map,
    int zone,
    int const tiles[PAINTER_MAP_ZONE_TILES])
{
    int const side = map->side * 8;

    assert(map->ground);
    for( int i = 0; i < PAINTER_MAP_ZONE_TILES; i++ )
    {
        int const x = zone % map->side * 8 + i % 8;
        int const z = zone / map->side * 8 + i / 8 % 8;
        int32_t* const tile = &map->ground[x + (z + i / 64 * side) * side];

        if( tiles[i] && *tile >= 0 )
            *tile = tiles[i];
    }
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
    struct Painter* const grid = map->grid;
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
PainterMap_ClearIds(struct PainterMap* map)
{
    struct Painter* const grid = map->grid;

    for( int i = 0; i < grid->element_count; i++ )
    {
        int* const drawn = get_element_id(map, i);
        int const loc = ToriDraw_ElementIndexOfRaw(*drawn);

        assert(loc < map->loc_count);
        assert(map->loc_elements[loc] < 0);
        map->loc_elements[loc] = i;
        *drawn = get_empty_element_id(loc);
    }
}

void
PainterMap_ClearModelIds(struct PainterMap* map)
{
    int side;

    assert(map);
    assert(map->grid);
    assert(map->ground);
    side = map->side * 8;
    for( int loc = 0; loc < map->loc_count; loc++ )
    {
        int* const drawn =
            map->loc_elements[loc] >= 0 ? get_element_id(map, map->loc_elements[loc]) : NULL;

        if( drawn && *drawn > 0 && !(*drawn & WORLD_PAINTER_ENTITY) )
            *drawn = get_empty_element_id(loc);
    }
    for( int i = 0; i < side * side * WORLD_MAP_TERRAIN_LEVELS; i++ )
        if( map->ground[i] >= 0 )
            map->ground[i] = 0;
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
