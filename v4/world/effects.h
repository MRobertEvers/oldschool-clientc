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

/* On a tile. `length`: for so many cycles. It is on already for `shown` of them, or begins after
 * `delay`. Its place on its map. */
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

/* Tiles are absolute, whatever view they are in; times are in cycles from now; heights are over the
 * ground. */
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
/* Its place. */
int
GameWorld_AddProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* shot);

/* One that flies as three scripts say. There is one for each slot, and it stays until it has
 * ended. */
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
/* -1: one is there in this slot. */
int
GameWorld_AddScriptedProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* shot,
    struct ProjectileScripts const* scripts);
/* One that has ended is fine. */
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
/* What its scripts are asked for the next cycle, one projectile after another, `*index` -1 for the
 * first; and what they have answered. */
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

/* What the loc on this tile of the big map sounds like. NULL: like nothing. */
void
GameWorld_SetLocAreaSound(
    struct GameWorld* w,
    int x,
    int z,
    int level,
    struct World_AreaSound const* sound);

#endif
