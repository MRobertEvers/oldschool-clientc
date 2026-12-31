#include "painter/drawn_map.h"

#include "engine/world_builder/world_paint.h"
#include "mem/torirs_mem.h"
#include "painters/painters_i.h"
#include "toridraw_element_id.h"
#include "world/world.h"

#include <assert.h>

/* Of v3's reader's units, in one piece: about what a phone does in half a millisecond. */
#define UNITS_A_PIECE 48

struct DrawnMap*
DrawnMap_New(
    struct World* world,
    struct ToriDraw_WireIn bytes)
{
    struct DrawnMap* const map = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*map));
    int const locs = world->entities.scenery.count;

    assert(map);
    map->base_x = world->_base_tile_x >> 3;
    map->base_z = world->_base_tile_z >> 3;
    map->side = world->_scene_size >> 3;
    map->zones =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)(map->side * map->side), sizeof(*map->zones));
    assert(map->zones);
    map->in_grid = ToriMem_Alloc(ToriMem_Scene(), ((size_t)locs + 1) * sizeof(*map->in_grid));
    assert(map->in_grid);
    map->same = ToriMem_Alloc(ToriMem_Scene(), ((size_t)locs + 1) * sizeof(*map->same));
    assert(map->same);
    map->in_grid_count = locs;
    for( int i = 0; i < locs; i++ )
    {
        map->in_grid[i] = -1;
        map->same[i] = i;
    }
    map->grid = WorldPaint_New(world, NULL);
    WorldPaint_Reset(map->grid);
    PainterWireReader_Begin(&map->from, &bytes);
    map->left = PainterWireReader_Units(&map->from);
    return map;
}

bool
DrawnMap_Read(struct DrawnMap* map)
{
    uint32_t const units = map->left < UNITS_A_PIECE ? map->left : UNITS_A_PIECE;
    struct ToriDraw_WireMap const same = {
        .elements = map->same,
        .limit = map->in_grid_count,
        .slots = map->in_grid_count,
        .index_mask = TORIDRAW_ELEMENT_INDEX_MASK,
    };

    PainterWireReader_Read(&map->from, map->grid->painter, &same, units);
    map->left -= units;
    if( map->left > 0 )
        return false;
    PainterWireReader_End(&map->from, map->grid->painter);
    ToriMem_Free(ToriMem_Scene(), map->same);
    map->same = NULL;
    return true;
}

void
DrawnMap_DropGrid(struct DrawnMap* map)
{
    assert(map);
    WorldPaint_Free(map->grid);
    map->grid = NULL;
}

void
DrawnMap_Free(struct DrawnMap* map)
{
    if( !map )
        return;
    for( int i = 0; i < map->side * map->side; i++ )
        ToriMem_Free(ToriMem_Scene(), map->zones[i].locs);
    ToriMem_Free(ToriMem_Scene(), map->zones);
    ToriMem_Free(ToriMem_Scene(), map->in_grid);
    ToriMem_Free(ToriMem_Scene(), map->same);
    WorldPaint_Free(map->grid);
    ToriMem_Free(ToriMem_Scene(), map);
}

struct DrawnZone*
DrawnMap_Zone(
    struct DrawnMap const* map,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - map->base_x;
    int const z = zone_z - map->base_z;

    return x < 0 || z < 0 || x >= map->side || z >= map->side ? NULL
                                                              : &map->zones[x + z * map->side];
}

uint8_t
DrawnMap_FixEdges(
    struct DrawnMap const* map,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - map->base_x;
    int const z = zone_z - map->base_z;
    int const last = map->side - 1;

    return (uint8_t)((x == 0) | (x == last) << 1 | (z == 0) << 2 | (z == last) << 3);
}

/* Where an element says what is drawn of it. */
static int*
drawn_of(
    struct DrawnMap const* map,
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
DrawnMap_ListIds(
    struct DrawnMap const* map,
    struct World const* world,
    int* out)
{
    int const tiles = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    int count = 0;

    for( int i = 0; i < map->in_grid_count + tiles; i++ )
    {
        int const loc = i < map->in_grid_count ? map->in_grid[i] : -1;
        int const id = i >= map->in_grid_count ? world->terrain_element[i - map->in_grid_count]
                       : loc >= 0              ? *drawn_of(map, loc)
                                               : 0;

        if( id > 0 && out )
            out[count] = id;
        count += id > 0;
    }
    return count;
}

void
DrawnMap_Put(
    struct DrawnMap* map,
    int loc,
    int id)
{
    assert(loc >= 0);
    assert(loc < map->in_grid_count);
    if( map->in_grid[loc] >= 0 )
        *drawn_of(map, map->in_grid[loc]) = id;
}

void
DrawnMap_RemoveLoc(
    struct DrawnMap* map,
    int loc,
    int x,
    int z,
    int paint_level)
{
    struct Painter* const grid = map->grid->painter;
    int id;

    assert(loc >= 0);
    assert(loc < map->in_grid_count);
    if( map->in_grid[loc] < 0 )
        return;
    id = *drawn_of(map, map->in_grid[loc]);
    painter_release_wall(grid, x, z, paint_level, id);
    painter_release_scenery(grid, x, z, paint_level, id);
    painter_release_decor(grid, x, z, paint_level, id);
    map->in_grid[loc] = -1;
}

void
DrawnMap_Begin(
    struct DrawnMap* map,
    struct World* world)
{
    struct Painter* const grid = map->grid->painter;
    int const tiles = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;

    for( int i = 0; i < grid->element_count; i++ )
    {
        int* const drawn = drawn_of(map, i);
        int const loc = ToriDraw_ElementIndexOfRaw(*drawn);

        assert(loc < map->in_grid_count);
        assert(map->in_grid[loc] < 0);
        map->in_grid[loc] = i;
        *drawn = -2 - loc;
    }
    for( int i = 0; i < tiles; i++ )
        if( world->terrain_element[i] >= 0 )
            world->terrain_element[i] = 0;
}

int
DrawnMap_LocOf(
    struct DrawnMap const* map,
    int id)
{
    assert(map);
    assert(id > 0);
    for( int i = 0; i < map->in_grid_count; i++ )
        if( map->in_grid[i] >= 0 && *drawn_of(map, map->in_grid[i]) == id )
            return i;
    return -1;
}

int
DrawnMap_ThingOf(
    struct DrawnMap const* map,
    int loc)
{
    assert(map);
    assert(loc >= 0);
    return loc < map->in_grid_count && map->in_grid[loc] >= 0 ? *drawn_of(map, map->in_grid[loc])
                                                              : 0;
}
