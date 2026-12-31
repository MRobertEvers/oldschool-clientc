#include "world/ground.h"

#include "world/map/heightmap.h"
#include "world/world.h"

#include <assert.h>

#define ROUND 4

int
Ground_GetHeight(
    struct World const* map,
    int x,
    int z,
    int level)
{
    return World_HeightAt(map, x, z, level);
}

int
Ground_GetHeightUnderSquare(
    struct World const* map,
    int x,
    int z,
    int level,
    int square)
{
    int const half = square / 2;
    int const corners[4][2] = {
        { x - half, z - half },
        { x - half, z + half },
        { x + half, z - half },
        { x + half, z + half }
    };
    int ground = World_HeightAt(map, x, z, level);

    if( square <= 0 )
        return ground;
    for( int tile_x = ((x - half) >> 7) + 1; tile_x <= (x + half) >> 7; tile_x++ )
        for( int tile_z = ((z - half) >> 7) + 1; tile_z <= (z + half) >> 7; tile_z++ )
        {
            int const height = World_HeightAt(map, tile_x << 7, tile_z << 7, level);

            ground = height < ground ? height : ground;
        }
    for( int i = 0; i < 4; i++ )
    {
        int const height = World_HeightAt(map, corners[i][0], corners[i][1], level);

        ground = height < ground ? height : ground;
    }
    return ground;
}

int
Ground_GetHighestAround(
    struct World const* map,
    int x,
    int z,
    int level)
{
    struct Heightmap* const heights = map->heightmap;
    int const at_x = x >> 7;
    int const at_z = z >> 7;
    int highest = World_HeightAt(map, x, z, level);

    if( at_x < ROUND || at_z < ROUND || at_x >= heights->size_x - ROUND ||
        at_z >= heights->size_z - ROUND )
        return highest;
    for( int dx = -ROUND; dx <= ROUND; dx++ )
        for( int dz = -ROUND; dz <= ROUND; dz++ )
        {
            int const height = heightmap_get(heights, at_x + dx, at_z + dz, level);

            highest = height < highest ? height : highest;
        }
    return highest;
}

int
Ground_GetItemHeight(
    struct World const* map,
    struct WorldEntity_ObjStack const* item)
{
    int const x = item->grid_position.x;
    int const z = item->grid_position.z;
    int const level = item->grid_position.level;

    return World_HeightAt(map, x * 128 + 64, z * 128 + 64, level) -
           World_ObjRaiseGet(map, x, z, level);
}

struct GroundPosition
Ground_GetLocPosition(
    struct World const* map,
    struct WorldEntity_Scenery const* loc)
{
    struct WorldEntityFacet_GridPosition const* const at = &loc->grid_position;
    struct HeightmapHeights heights;

    heightmap_get_heights_sized(
        map->heightmap, at->x, at->z, at->level, loc->draw_size_x, loc->draw_size_z, &heights);
    return (struct GroundPosition){
        .x = at->x * 128 + 64 * loc->draw_size_x,
        .y = heights.height_center,
        .z = at->z * 128 + 64 * loc->draw_size_z,
    };
}

int
Ground_GetWalkedLevel(
    struct World const* map,
    int x,
    int z,
    int seen)
{
    return World_TerrainWalkLevel(map, x, z, seen);
}

int
Ground_GetLocCacheLevel(
    struct World const* map,
    int x,
    int z,
    int walked)
{
    return World_LocCacheLevel(map, x, z, walked);
}

int
Ground_GetLocPaintLevel(
    struct World const* map,
    int x,
    int z,
    int level)
{
    return World_LocPaintLevel(map, x, z, level);
}

bool
Ground_FindTile(
    struct World const* map,
    int coord,
    int* x,
    int* z,
    int* level)
{
    return World_CoordToSceneTile(map, coord, x, z, level);
}
