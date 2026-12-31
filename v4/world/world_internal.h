#ifndef V4_WORLD_WORLD_INTERNAL_H
#define V4_WORLD_WORLD_INTERNAL_H

/* world/ alone. */
#include "world/game_world.h"

/* The World_Events of `world` were handled: clears them, and drops the models of the entities
 * that were removed. */
void
GameWorld_ClearEvents(
    struct GameWorld* w,
    struct World* world);
/* Frees a view's current and requested map and the loc changes kept for it. */
void
GameWorld_FreeView(
    struct GameWorld* w,
    int view);
/* The map of `world` is being replaced: drops the models of all its locs. */
void
GameWorld_DropLocModels(
    struct GameWorld* w,
    struct World const* world);
/* The view has another map, or none: those of the old one do not wait any more. */
void
GameWorld_ClearPendingLocs(
    struct GameWorld* w,
    int view);
void
PendingModels_Free(struct PendingModels* p);
/* A new map was requested: locs that are hidden for some time are not hidden in it. */
void
GameWorld_ClearHiddenLocs(
    struct GameWorld* w,
    int view);

#endif
