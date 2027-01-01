#ifndef SRC_GAME_RS_INSTANCE_GRID_H
#define SRC_GAME_RS_INSTANCE_GRID_H

/*
 * An instance's tiles and the tiles of the world map they are copied from.
 *
 * An instance is built of zones (8 x 8 tiles) copied from the map, each with a
 * level of its own and turned by quarters. The server names the copies in the
 * template grid of a REBUILD_REGION: 4 levels of 13 x 13 zones,
 * `[level * 169 + x * 13 + z]`, counted from the scene's south-west zone. A cell is
 * `level << 24 | zone_x << 14 | zone_z << 3 | turns << 1`, and 0 for no zone.
 *
 * This converts between the two for one tile: the reference's
 * Client::WorldCoordToSourceCoord, and FindNextOccurrenceOfStoredHighlight for the
 * way back, since one tile of the map may have several copies in a scene. It knows
 * neither who builds the scene nor what the tile is wanted for.
 *
 * Tiles are packed as CS2's `coord` packs them: `level << 28 | x << 14 | z`,
 * absolute.
 */

#include <stdbool.h>
#include <stdint.h>

#define RS_INSTANCE_GRID_LEVELS 4
#define RS_INSTANCE_GRID_SIDE 13
#define RS_INSTANCE_GRID_CELLS                                                                     \
    (RS_INSTANCE_GRID_LEVELS * RS_INSTANCE_GRID_SIDE * RS_INSTANCE_GRID_SIDE)

/** The scene that is shown. */
struct RS_InstanceGrid
{
    /** RS_INSTANCE_GRID_CELLS cells, borrowed. NULL: the scene is a piece of the
     *  world map as it is, and every tile is its own source. */
    int32_t const* cells;
    /** The south-west zone. */
    int zone_x;
    int zone_z;
};

/** The tile that `coord` shows a copy of. `coord` itself where the grid has no copied
 *  zone. */
int
RS_InstanceGrid_FindSource(
    struct RS_InstanceGrid const* grid,
    int coord);

/**
 * The next tile of the scene that shows `source`, or -1 for no more. `*cell` is the
 * walk's place: 0 before the first call.
 */
int
RS_InstanceGrid_FindNextCopy(
    struct RS_InstanceGrid const* grid,
    int source,
    int* cell);

/** Whether `coord` is where the server builds its instances, off the world map: a tile
 *  there means another place each time. */
bool
RS_InstanceGrid_IsInstanceCoord(int coord);

#endif /* SRC_GAME_RS_INSTANCE_GRID_H */
