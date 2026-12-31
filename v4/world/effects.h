#ifndef V4_WORLD_EFFECTS_H
#define V4_WORLD_EFFECTS_H

/*
 * A part of GameWorld: WHAT FLIES AND WHAT FLASHES, and the sound that a loc makes all the time.
 *
 * A projectile flies over the big map, also from deck to deck; an end of its way that is on a deck
 * goes with the boat.
 */
#include "world/game_world.h"

struct World_AreaSound;
struct World_ProjectileCurves;

/* A graphic on a tile. It plays for `length` cycles, of which `shown` are over already, or it
 * begins after `delay`. */
struct GroundGraphic
{
    int graphic;
    int height; /* over the ground */
    int delay;
    int length;
    int shown;
};
int
GameWorld_AddGroundGraphic(
    struct GameWorld* w,
    struct GameWorldTile at,
    struct GroundGraphic const* graphic);

/* From where to where a projectile flies. Tiles count from the world's corner, times are cycles
 * from now, heights are over the ground. */
struct ProjectilePath
{
    int graphic;
    int from_x;
    int from_z;
    int from_level;
    int from_height;
    int to_x;
    int to_z;
    int to_level;
    int to_height;
    int start;
    int end;
    int peak;
    int arc;
    int source; /* the server's number of who has shot, and of who is shot at */
    int target;
};
/* Returns its pool index. */
int
GameWorld_AddProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* shot);

/* A projectile whose path three scripts compute. There is at most one for each slot, until it
 * has ended. */
struct ProjectileScripts
{
    int slot;
    int along;
    int across;
    int up;
    int from_offset_x;
    int from_offset_z;
    int to_offset_x;
    int to_offset_z;
};
/* Returns its pool index. -1: the slot has one already. */
int
GameWorld_AddScriptedProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* shot,
    struct ProjectileScripts const* scripts);
/* A new target for a scripted projectile. Does nothing if it has ended. */
void
GameWorld_RetargetProjectile(
    struct GameWorld* w,
    int slot,
    struct ProjectilePath const* to, /* where it goes, and to whom */
    int offset_x,
    int offset_z);
void
GameWorld_FreezeProjectile(
    struct GameWorld* w,
    int slot,
    int cycles,
    bool then_gone);
/* Goes over the scripted projectiles: what their scripts have to compute for the next cycle.
 * `*at` is -1 for the first one. Hand the results to GameWorld_SetProjectileCurves. */
bool
GameWorld_NextScriptedProjectile(
    struct GameWorld* w,
    int* index,
    struct World_ProjectileCurves* out);
void
GameWorld_SetProjectileCurves(
    struct GameWorld* w,
    int index,
    struct World_ProjectileCurves const* path);

/* The sound that the loc on this tile of the root map makes. NULL: none. */
void
GameWorld_SetLocAreaSound(
    struct GameWorld* w,
    int x,
    int z,
    int level,
    struct World_AreaSound const* sound);

#endif
