#ifndef V4_WORLD_ROUTES_H
#define V4_WORLD_ROUTES_H

/*
 * A part of GameWorld: THE WAY of the player to a tile, for a server of 2004: there the client
 * finds it, and sends the corners. A server of today finds it itself.
 *
 *     struct WorldGoal goal = GameWorld_MakeLocGoal(loc, x, z);
 *     if( GameWorld_FindRoute(w, &goal, &route) ) ...
 *
 * Whoever asks sends it, and puts the flag at its end. Nobody is moved here: the server says where
 * each goes.
 */
#include "world/map/collision_map.h"

#include <stdbool.h>

struct GameWorld;
struct WorldEntity_NPC;
struct WorldEntity_Player;
struct WorldEntity_Scenery;

/* Tiles of the map in use, the nearest to the player last. Good until the next one is looked
 * for. */
struct WorldRoute
{
    int const* x;
    int const* z;
    int count;
    bool ends_beside; /* it ends beside the tile, which cannot be reached */
};

struct WorldGoal
{
    int x;
    int z;
    bool is_ground; /* the tile itself, or one near it */
    struct CollisionApproach approach;
};

/* To walk to this tile, or to the nearest one that can be reached. */
struct WorldGoal
GameWorld_MakeGroundGoal(
    int x,
    int z);
/* To walk to an item. `beside`: to a tile next to it, if the item's own cannot be reached (it
 * lies on a table). */
struct WorldGoal
GameWorld_MakeItemGoal(
    int x,
    int z,
    bool beside);
/* To walk to the side from which the loc is used. */
struct WorldGoal
GameWorld_MakeLocGoal(
    struct WorldEntity_Scenery const* loc,
    int x,
    int z);
struct WorldGoal
GameWorld_MakeNpcGoal(struct WorldEntity_NPC const* npc);
struct WorldGoal
GameWorld_MakePlayerGoal(struct WorldEntity_Player const* player);

/* The way from the player to the goal. False: there is none, or the player is not on the map. */
bool
GameWorld_FindRoute(
    struct GameWorld* w,
    struct WorldGoal const* goal,
    struct WorldRoute* route);

#endif
