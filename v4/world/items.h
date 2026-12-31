#ifndef V4_WORLD_ITEMS_H
#define V4_WORLD_ITEMS_H

/*
 * A part of GameWorld: WHAT LIES ON THE GROUND. The level is the one that is walked. An item is
 * named by its place on its map (add_entities.h: GameWorld_GetItem).
 */
#include "world/game_world.h"

/* A pile of items on the ground. `name` and `actions` come from its type. */
struct GroundItem
{
    int obj;
    int count;
    char const* name;
    char const (*actions)[32]; /* five */
    int public_at;             /* a cycle: others see it from then on. -1: nothing is said */
    int removed_at;            /* a cycle. -1: nothing is said */
    int owner;                 /* the server's word for whose it is */
    bool stays_private;
};

/* Returns its pool index. */
int
GameWorld_AddItem(
    struct GameWorld* w,
    struct GameWorldTile at,
    struct GroundItem const* item);
/* The pool index of the oldest pile of this item on the tile; `count` -1: of any size. -1: none.
 */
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
/* `ops`: one bit for each option that the menu shows. */
void
GameWorld_SetItemOps(
    struct GameWorld* w,
    int view,
    int item,
    int ops,
    char const* name,
    char const actions[5][32]);
/* The model and colours that the server wants for this pile. NULL: those of its type. */
void
GameWorld_SetItemAppearance(
    struct GameWorld* w,
    int view,
    int item,
    struct WorldEntity_ObjCustomise const* as);

#endif
