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
struct WorldEntityFreeze;
struct WorldEntityTransparency;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Player;
struct WorldEntity_Projectile;
struct WorldEntity_Scenery;
struct WorldEntity_Spotanim;
struct WorldNpcOverride;

/* The map of a view, with what lies and stands on it. NULL: there is no such view. */
struct World const*
GameWorld_GetMap(
    struct GameWorld const* w,
    int view);
/* That of view 0. */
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
/* Their place; -1: he is not here. */
int
GameWorld_FindPlayerIndex(
    struct GameWorld const* w,
    int pid);
int
GameWorld_FindNpcIndex(
    struct GameWorld const* w,
    int slot);
/* The slot of the one whom the server's list of this view has there; -1: of nobody. A packet names
 * those whom it has named before by that. */
int
GameWorld_GetTrackedNpcSlot(
    struct GameWorld const* w,
    int view,
    int index);
/* Somebody else than the local player. */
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
/* On any map: `*view` says on which. */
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
/* NULL: the place is empty now. */
struct WorldEntity_Scenery const*
GameWorld_GetLoc(
    struct World const* map,
    int index);

/* The tiles that he stands on are so many each way: he is drawn as an npc of that size. From his
 * next step on. */
void
GameWorld_SetPlayerFootprint(
    struct GameWorld* w,
    int entity,
    int tiles);
/* v3's picking and its menu know a loc by its place, as if that were its EntityId. While they run
 * it has that name; whoever gives it one gives it its own back. The place may be empty now. */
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

/* "": he has none yet. */
char const*
GameWorld_GetPlayerName(
    struct GameWorld const* w,
    struct WorldEntity_Player const* player);
/* What he does as it is drawn: one who is frozen does not go on. */
struct WorldEntityFacet_Animation const*
GameWorld_GetDrawnAnimation(
    struct WorldEntityFacet_Animation const* animation,
    struct WorldEntityFreeze const* freeze);
/* How transparent he is in this cycle: 0 to 255, which is gone. World keeps it: the next fade
 * begins from there. */
int
GameWorld_UpdateTransparency(
    struct GameWorld* w,
    struct WorldEntityTransparency const* fade);
/* What is over somebody's head. */
char const*
GameWorld_GetOverheadText(
    struct GameWorld const* w,
    struct WorldEntityFacet_Chat const* chat);
/* How the server wants this one to look; not `active`: as its type. */
struct WorldNpcOverride const*
GameWorld_GetNpcBodyOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc);
struct WorldNpcOverride const*
GameWorld_GetNpcHeadOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc);

/* ---- what is on a tile of the map in use ---- */

/* How many piles, and the one after `index` others. `*out` is left alone where there are not so
 * many. */
int
GameWorld_CountItemsOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int index,
    struct WorldEntity_ObjStack const** out);
/* The place of the one in the layer of `shape`; -1: none is there. The level is the cache's. */
int
GameWorld_FindLocIndex(
    struct World const* map,
    int x,
    int z,
    int level,
    int shape);
/* In whatever layer. NULL: there is none of that type. */
struct WorldEntity_Scenery const*
GameWorld_FindLocByTypeOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int type);

#endif
