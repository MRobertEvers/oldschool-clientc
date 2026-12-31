#include "game/rs_instance_grid.h"

#include <assert.h>
#include <stddef.h>

enum
{
    ZONE_TILES = 8,
    /* The reference's MapConstants::IsRegionCoord: DynamicMaps begin here. */
    FIRST_INSTANCE_X = 6400
};

static int
pack_coord(
    int level,
    int x,
    int z)
{
    return level << 28 | x << 14 | z;
}

/* A tile within its zone, `turns` quarters further: what the zone's copy is turned by. */
static void
turn_in_zone(
    int turns,
    int* x,
    int* z)
{
    for( int i = 0; i < turns; i++ )
    {
        int const was_x = *x;

        *x = *z;
        *z = ZONE_TILES - 1 - was_x;
    }
}

int
RS_InstanceGrid_FindSource(
    struct RS_InstanceGrid const* grid,
    int coord)
{
    int const level = coord >> 28 & 3;
    int x = coord >> 14 & 0x3fff;
    int z = coord & 0x3fff;
    int zone_x;
    int zone_z;
    int32_t cell;

    assert(grid);
    if( !grid->cells )
        return coord;
    zone_x = x / ZONE_TILES - grid->zone_x;
    zone_z = z / ZONE_TILES - grid->zone_z;
    if( zone_x < 0 || zone_x >= RS_INSTANCE_GRID_SIDE || zone_z < 0 ||
        zone_z >= RS_INSTANCE_GRID_SIDE )
        return coord;
    cell = grid->cells[(level * RS_INSTANCE_GRID_SIDE + zone_x) * RS_INSTANCE_GRID_SIDE + zone_z];
    if( cell == 0 )
        return coord;
    x %= ZONE_TILES;
    z %= ZONE_TILES;
    turn_in_zone((4 - (cell >> 1 & 3)) & 3, &x, &z); /* back */
    return pack_coord(
        cell >> 24 & 3,
        (cell >> 14 & 0x3ff) * ZONE_TILES + x,
        (cell >> 3 & 0x7ff) * ZONE_TILES + z);
}

int
RS_InstanceGrid_FindNextCopy(
    struct RS_InstanceGrid const* grid,
    int source,
    int* cell)
{
    int const zone = (source >> 28 & 3) << 24 | (source >> 14 & 0x3fff) / ZONE_TILES << 14 |
                     (source & 0x3fff) / ZONE_TILES << 3;

    assert(grid);
    assert(cell);
    assert(*cell >= 0);
    if( !grid->cells )
        return (*cell)++ == 0 ? source : -1;
    while( *cell < RS_INSTANCE_GRID_CELLS )
    {
        int const at = (*cell)++;
        int32_t const template = grid->cells[at];
        int x = (source >> 14 & 0x3fff) % ZONE_TILES;
        int z = (source & 0x3fff) % ZONE_TILES;

        if( template == 0 || (template & ~7) != zone )
            continue;
        turn_in_zone(template >> 1 & 3, &x, &z);
        return pack_coord(
            at / (RS_INSTANCE_GRID_SIDE * RS_INSTANCE_GRID_SIDE),
            (grid->zone_x + at / RS_INSTANCE_GRID_SIDE % RS_INSTANCE_GRID_SIDE) * ZONE_TILES + x,
            (grid->zone_z + at % RS_INSTANCE_GRID_SIDE) * ZONE_TILES + z);
    }
    return -1;
}

bool
RS_InstanceGrid_IsInstanceCoord(int coord)
{
    return (coord >> 14 & 0x3fff) >= FIRST_INSTANCE_X;
}
