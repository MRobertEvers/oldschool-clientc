#ifndef V4_WORLD_ENTITIES_H
#define V4_WORLD_ENTITIES_H

/*
 * A part of GameWorld: WHO AND WHAT IS THERE. To read: what changes one of them is a function of
 * World, too.
 *
 * All of a kind, in World's order (`map`: GameWorld_GetMap; players, npcs and projectiles are the
 * big map's):
 *
 *     for( int index = -1; (npc = GameWorld_NextNpc(w, &index)); )
 *
 * `index` is its place in World's pool of its kind. It stays the same as long as the entity is
 * there; the place of a loc, of an item and of a graphic is good until its map changes. Looks
 * (entity_models.h) name entities by it.
 */
#include <stdbool.h>

struct GameWorld;
struct World;
struct WorldEntityFacet_Animation;
struct WorldEntityFacet_Chat;
struct WorldEntityFacet_EntitySpotanim;
struct WorldEntityFreeze;
struct WorldEntityTransparency;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Player;
struct WorldEntity_Projectile;
struct WorldEntity_Scenery;
struct WorldEntity_Spotanim;
struct WorldNpcOverride;

/* The map of a view with everything on it. NULL: there is no such view. */
struct World const*
GameWorld_GetMap(
    struct GameWorld const* w,
    int view);
/* The map of view 0: the world, not a boat's deck. */
struct World const*
GameWorld_GetRootMap(struct GameWorld const* w);

/* ---- by the server's number, -1: nobody ---- */

struct WorldEntity_Player const*
GameWorld_FindPlayer(
    struct GameWorld const* w,
    int pid);
struct WorldEntity_NPC const*
GameWorld_FindNpc(
    struct GameWorld const* w,
    int slot);
/* The pool index of a player or npc by the server's number. -1: not here. */
int
GameWorld_FindPlayerIndex(
    struct GameWorld const* w,
    int pid);
int
GameWorld_FindNpcIndex(
    struct GameWorld const* w,
    int slot);
/* The slot of the npc at position `index` in the server's list for this view: NPC_INFO names
 * npcs that it has sent before by that position. -1: none. */
int
GameWorld_GetTrackedNpcSlot(
    struct GameWorld const* w,
    int view,
    int index);
/* Any player but the local one. */
struct WorldEntity_Player const*
GameWorld_FindPlayerByName(
    struct GameWorld const* w,
    char const* name);

/* ---- by EntityId. NULL: it is gone ---- */

struct WorldEntity_Player const*
GameWorld_FindPlayerByEntityId(
    struct GameWorld const* w,
    int entity);
struct WorldEntity_NPC const*
GameWorld_FindNpcByEntityId(
    struct GameWorld const* w,
    int entity);
/* On all maps; `*view` says on which one it was found. */
struct WorldEntity_ObjStack const*
GameWorld_FindItemByEntityId(
    struct GameWorld const* w,
    int entity,
    int* view);
struct WorldEntity_Scenery const*
GameWorld_FindLocByEntityId(
    struct GameWorld const* w,
    int entity,
    int* view);

/* ---- by its place, where one is ---- */

/* All that are in view, the local player too. */
int
GameWorld_CountPlayers(struct GameWorld const* w);
struct WorldEntity_Player const*
GameWorld_GetPlayer(
    struct GameWorld const* w,
    int index);
struct WorldEntity_NPC const*
GameWorld_GetNpc(
    struct GameWorld const* w,
    int index);
struct WorldEntity_Projectile const*
GameWorld_GetProjectile(
    struct GameWorld const* w,
    int index);
struct WorldEntity_ObjStack const*
GameWorld_GetItem(
    struct World const* map,
    int index);
struct WorldEntity_Spotanim const*
GameWorld_GetGraphic(
    struct World const* map,
    int index);
/* NULL: nothing is at this pool index now. */
struct WorldEntity_Scenery const*
GameWorld_GetLoc(
    struct World const* map,
    int index);

/* How many tiles wide the player is, because it is drawn as an npc of that size. Used from its
 * next step on. */
void
GameWorld_SetPlayerFootprint(
    struct GameWorld* w,
    int entity,
    int tiles);
/* v3's picking and its menu know a loc by its pool index, as if that were its EntityId. While
 * they run, the loc has that number instead: the caller replaces it before and puts it back
 * afterwards. Does nothing if the loc is gone. */
void
GameWorld_ReplaceLocEntityId(
    struct GameWorld* w,
    int view,
    int index,
    int entity,
    int name);

/* ---- all of them, `*index` -1 for the first. NULL: there is no more ---- */

struct WorldEntity_Player const*
GameWorld_NextPlayer(
    struct GameWorld const* w,
    int* index);
struct WorldEntity_NPC const*
GameWorld_NextNpc(
    struct GameWorld const* w,
    int* index);
struct WorldEntity_Projectile const*
GameWorld_NextProjectile(
    struct GameWorld const* w,
    int* index);
struct WorldEntity_Scenery const*
GameWorld_NextLoc(
    struct World const* map,
    int* index);
struct WorldEntity_ObjStack const*
GameWorld_NextItem(
    struct World const* map,
    int* index);
struct WorldEntity_Spotanim const*
GameWorld_NextGraphic(
    struct World const* map,
    int* index);

/* ---- what is said of them ---- */

/* "": the server has not sent it yet. */
char const*
GameWorld_GetPlayerName(
    struct GameWorld const* w,
    struct WorldEntity_Player const* player);
/* An action (an animation of an actor that a packet began) plays now, and does not wait for its
 * delay. */
bool
GameWorld_IsActionPlaying(struct WorldEntityFacet_Animation const* animation);
/* A graphic that an actor wears has begun by this cycle, and has not ended. */
bool
GameWorld_IsWornGraphicPlaying(
    struct WorldEntityFacet_EntitySpotanim const* graphic,
    int cycle);
/* The animation to draw now: a frozen actor stays at its frame. */
struct WorldEntityFacet_Animation const*
GameWorld_GetDrawnAnimation(
    struct WorldEntityFacet_Animation const* animation,
    struct WorldEntityFreeze const* freeze);
/* The transparency in this cycle, 0 to 255 (invisible). World remembers it, so that the next
 * fade starts from there. */
int
GameWorld_UpdateTransparency(
    struct GameWorld* w,
    struct WorldEntityTransparency const* fade);
/* The text over an actor's head. */
char const*
GameWorld_GetOverheadText(
    struct GameWorld const* w,
    struct WorldEntityFacet_Chat const* chat);
/* The models and colours that the server has given this npc in place of its type's. Not
 * `active`: it looks like its type. */
struct WorldNpcOverride const*
GameWorld_GetNpcBodyOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc);
struct WorldNpcOverride const*
GameWorld_GetNpcHeadOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc);

/* ---- what is on a tile of the map in use ---- */

/* How many piles are on the tile. `*out`: the pile at position `index`; unchanged if there are
 * not so many. */
int
GameWorld_CountItemsOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int index,
    struct WorldEntity_ObjStack const** out);
/* The pool index of the loc in the layer of `shape` on this tile; -1: none. `level` is the
 * cache's. */
int
GameWorld_FindLocIndex(
    struct World const* map,
    int x,
    int z,
    int level,
    int shape);
/* In any layer. NULL: the tile has no loc of this type. */
struct WorldEntity_Scenery const*
GameWorld_FindLocByTypeOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int type);

#endif
