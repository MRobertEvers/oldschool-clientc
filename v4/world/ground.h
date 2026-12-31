#ifndef V4_WORLD_GROUND_H
#define V4_WORLD_GROUND_H

/*
 * A part of GameWorld: THE GROUND of one of its maps (GameWorld_GetMap). It has no state: heights,
 * and what a level means.
 *
 * Tiles and fine units (128 to a tile) count from the map's corner. Up is less.
 *
 * A LEVEL is said in three ways where there is a bridge: the server says the one that is walked,
 * the cache has the bridge's locs one above that, and what is seen of the ground has the number
 * that the cache gave it.
 */
#include <stdbool.h>

struct World;
struct WorldEntity_ObjStack;
struct WorldEntity_Scenery;

int
Ground_GetHeight(
    struct World const* map,
    int x,
    int z,
    int level);
/* The ground under an npc that is `square` units wide: the highest of its corners and of the
 * tile corners below it. `square` 0: the height at the point. */
int
Ground_GetHeightUnderSquare(
    struct World const* map,
    int x,
    int z,
    int level,
    int square);
/* The highest ground within 9 x 9 tiles. Too near to the map's edge: the height at the point. */
int
Ground_GetHighestAround(
    struct World const* map,
    int x,
    int z,
    int level);
/* On a table: the table's height. */
int
Ground_GetItemHeight(
    struct World const* map,
    struct WorldEntity_ObjStack const* item);
/* The middle of all tiles that a loc covers, in fine units of the map. */
struct GroundPosition
{
    int x;
    int y;
    int z;
};
struct GroundPosition
Ground_GetLocPosition(
    struct World const* map,
    struct WorldEntity_Scenery const* loc);

/* Which level an actor walks on where level `seen` is drawn (bridges). */
int
Ground_GetWalkedLevel(
    struct World const* map,
    int x,
    int z,
    int seen);
/* The level under which the cache has a loc that is met on level `walked`; the next one: the
 * level with which it is painted. */
int
Ground_GetLocCacheLevel(
    struct World const* map,
    int x,
    int z,
    int walked);
int
Ground_GetLocPaintLevel(
    struct World const* map,
    int x,
    int z,
    int level);
/* Converts a script's coordinate to a tile of this map. False: it is not on this map. */
bool
Ground_FindTile(
    struct World const* map,
    int coord,
    int* x,
    int* z,
    int* level);

#endif
