#ifndef V4_WORLD_WORLD_OWN_H
#define V4_WORLD_WORLD_OWN_H

/* world/ alone. */
#include "world/game_world.h"

/* The World_Events of `world` were read. Who has gone by them has no look any more. */
void
GameWorld_EventsRead(
    struct GameWorld* w,
    struct World* world);
/* Its maps, wanted and in use, and what waits for one. */
void
GameWorld_EndView(
    struct GameWorld* w,
    int view);
/* The map of `world` goes: its locs look like nothing any more. */
void
GameWorld_EndLocLooks(
    struct GameWorld* w,
    struct World const* world);
/* A window is wanted: locs that are away are so in the old map alone. */
void
GameWorld_DropTimedLocs(
    struct GameWorld* w,
    int view);

#endif
