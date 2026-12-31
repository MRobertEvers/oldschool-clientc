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
/* What an npc stands on who is `square` wide: the highest ground of its corners and of those of the
 * tiles in it. 0: as HeightAt. */
int
Ground_GetHeightUnderSquare(
    struct World const* map,
    int x,
    int z,
    int level,
    int square);
/* The highest in the 9 x 9 tiles round it; so near the map's edge that they are not all there: its
 * own. */
int
Ground_GetHighestAround(
    struct World const* map,
    int x,
    int z,
    int level);
/* On a table, the table. */
int
Ground_GetItemHeight(
    struct World const* map,
    struct WorldEntity_ObjStack const* item);
/* In the middle of all its tiles: fine units of the map. */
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

/* The level that is walked, of the one that is seen. */
int
Ground_GetWalkedLevel(
    struct World const* map,
    int x,
    int z,
    int seen);
/* The cache's level of a loc, of the one that is walked; and of that the one it is painted with. */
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
/* The tile of a script's coordinate. False: it is not on this map. */
bool
Ground_FindTile(
    struct World const* map,
    int coord,
    int* x,
    int* z,
    int* level);

#endif
