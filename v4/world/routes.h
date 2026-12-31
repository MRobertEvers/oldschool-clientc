#ifndef V4_WORLD_ROUTES_H
#define V4_WORLD_ROUTES_H

/*
 * A part of GameWorld: THE WAY of the player to a tile, for a server of 2004: there the client
 * finds it, and sends the corners. A server of today finds it itself.
 *
 *     struct WorldGoal goal = GameWorld_LocGoal(loc, x, z);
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
    bool is_near; /* it ends beside the tile, which cannot be reached */
};

struct WorldGoal
{
    int x;
    int z;
    bool is_ground; /* the tile itself, or one near it */
    struct CollisionApproach approach;
};

struct WorldGoal
GameWorld_GroundGoal(
    int x,
    int z);
/* The tile itself: an item can lie on a table, and then it is one beside it. */
struct WorldGoal
GameWorld_ItemGoal(
    int x,
    int z,
    bool beside);
/* The side from which it is used. */
struct WorldGoal
GameWorld_LocGoal(
    struct WorldEntity_Scenery const* loc,
    int x,
    int z);
struct WorldGoal
GameWorld_NpcGoal(struct WorldEntity_NPC const* npc);
struct WorldGoal
GameWorld_PlayerGoal(struct WorldEntity_Player const* player);

/* False: there is no way, or the player is not here. */
bool
GameWorld_FindRoute(
    struct GameWorld* w,
    struct WorldGoal const* goal,
    struct WorldRoute* route);

#endif
