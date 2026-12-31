#ifndef V4_WORLD_PENDING_MODELS_H
#define V4_WORLD_PENDING_MODELS_H

/*
 * A part of GameWorld: what still waits for a model or a sequence, or for the cycle in which one
 * begins. World keeps the lists; it has no models and does not know when one is loaded. GameCore
 * goes over them, says what is ready, and draws the consequences.
 */
#include "world/entity_facets.h"

#include <stdbool.h>

struct GameWorld;
struct WorldEntity_Player;

/* ---- locs that are still drawn although another one stands there ---- */

/* A changed loc whose place in the grid is still that of the map's own, or of the one before it. */
struct PendingLoc
{
    int view;
    int replaced_pool_index; /* that one's place in the pool, as the map was made */
    struct WorldEntityFacet_GridPosition tile;
    int entity;       /* of the new one */
    bool is_same_loc; /* it is the map's own one, that is to move */
};
void
GameWorld_AddPendingLoc(
    struct GameWorld* w,
    struct PendingLoc const* loc);
/* Another change came before the model of `from` was there: now they wait for that of `to`. */
void
GameWorld_SetPendingLocEntity(
    struct GameWorld* w,
    int from,
    int to);
/* Goes over them, in the order in which they came. NULL: there are not so many. Valid until one is
 * added or removed. (When a view gets another map, World itself forgets those of the old one.) */
struct PendingLoc const*
GameWorld_GetPendingLoc(
    struct GameWorld const* w,
    int index);
/* The ones behind it move up. */
void
GameWorld_RemovePendingLoc(
    struct GameWorld* w,
    int index);

/* ---- players whose sequence puts items into their hands ---- */

/* This player got a sequence that puts items into the hands. */
void
GameWorld_WatchHandItems(
    struct GameWorld* w,
    int pid,
    int sequence);
/* After a step: v3's World begins an action after its delay, and ends it, and says neither. The
 * next player whose hands hold something else since then. `*at`: -1 for the first. NULL: no
 * more. */
struct WorldEntity_Player const*
GameWorld_NextHandItemsChange(
    struct GameWorld* w,
    int* at);

/* ---- graphics whose sequence World has asked for (WORLD_NEEDS_GRAPHIC) ---- */

/* The answer waits until both are loaded. They are locked as long as they are here, by whoever has
 * added it. */
struct PendingGraphic
{
    int graphic;
    int model;
    int sequence;
};
void
GameWorld_AddPendingGraphic(
    struct GameWorld* w,
    struct PendingGraphic const* pending);
/* NULL: it is not here. Valid until one is added or removed. */
struct PendingGraphic const*
GameWorld_FindPendingGraphic(
    struct GameWorld const* w,
    int graphic);
/* It is here. */
void
GameWorld_RemovePendingGraphic(
    struct GameWorld* w,
    int graphic);
/* Before GameWorld_Reset: any one, which is removed, for its two locks to be undone. False: there
 * is none. */
bool
GameWorld_TakePendingGraphic(
    struct GameWorld* w,
    struct PendingGraphic* out);

#endif
