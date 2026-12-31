#ifndef V4_WORLD_ITEMS_H
#define V4_WORLD_ITEMS_H

/*
 * A part of GameWorld: WHAT LIES ON THE GROUND. The level is the one that is walked. An item is
 * named by its place on its map (add_entities.h: GameWorld_GetItem).
 */
#include "world/game_world.h"

/* `name` and `actions` are its type's. */
struct GroundItem
{
    int obj;
    int count;
    char const* name;
    char const (*actions)[32]; /* five */
    int public_at;             /* a cycle: others see it from then on. -1: nothing is said */
    int gone_at;               /* a cycle. -1: nothing is said */
    int owner;                 /* the server's word for whose it is */
    bool stays_private;
};

/* Its place. */
int
GameWorld_AddItem(
    struct GameWorld* w,
    struct GameWorldTile at,
    struct GroundItem const* item);
/* The place of the oldest of that kind; `count` -1: however many. -1: there is none. */
int
GameWorld_FindItemIndex(
    struct GameWorld const* w,
    struct GameWorldTile at,
    int obj,
    int count);
void
GameWorld_RemoveItem(
    struct GameWorld* w,
    int view,
    int item);
void
GameWorld_SetItemCount(
    struct GameWorld* w,
    int view,
    int item,
    int count);
/* `ops`: a bit for each of its actions that is shown. */
void
GameWorld_SetItemOps(
    struct GameWorld* w,
    int view,
    int item,
    int ops,
    char const* name,
    char const actions[5][32]);
/* How the server wants this one to look. NULL: as its type. */
void
GameWorld_SetItemAppearance(
    struct GameWorld* w,
    int view,
    int item,
    struct WorldEntity_ObjCustomise const* as);

#endif
