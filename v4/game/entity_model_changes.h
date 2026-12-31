#ifndef V4_GAME_ENTITY_MODEL_CHANGES_H
#define V4_GAME_ENTITY_MODEL_CHANGES_H

/*
 * What each entity looks like: its type and what the server said of it make a recipe
 * (recipes/recipes.h), Scene has an id for that, and World's Looks keep it. Whoever changes
 * something that is seen of an entity calls its function here, there and then. (A loc's look goes
 * with its place: world_changes.c.) Included by game/ alone.
 */

#include <stdbool.h>

struct GameCore;
struct RsprotInfoOp;
struct WorldEntityFacet_EntitySpotanims;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Player;
struct WorldEntity_Projectile;
struct WorldEntity_Spotanim;

/* A new player, or new equipment. `npc`: the npc that the player looks like, by varps; -1: none.
 */
void
GameCore_UpdatePlayerModel(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    int npc);
/* This player got an animation. If it puts items into the hands, GameCore_StepSequenceItems
 * watches it. */
void
GameCore_AddSequenceItems(
    struct GameCore* core,
    int pid,
    int sequence);

/* World starts and ends an action without saying so: updates the model of players whose hands
 * change by it. */
void
GameCore_StepSequenceItems(struct GameCore* core);

/* It is new, or of another type, or the server changed its body. */
void
GameCore_UpdateNpcModel(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);

/* How many colours this revision offers for hair, torso, legs, feet and skin. */
void
GameCore_GetDesignColourCounts(
    struct GameCore const* core,
    int counts[5]);

/* New, or so many of it now, or changed by the server. */
void
GameCore_UpdateItemModel(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item);
void
GameCore_UpdateProjectileModel(
    struct GameCore* core,
    struct WorldEntity_Projectile const* projectile);
void
GameCore_UpdateSpotanimModel(
    struct GameCore* core,
    struct WorldEntity_Spotanim const* graphic);
/* A spotanim was put on an actor: each new one becomes an entity of its own. */
void
GameCore_UpdateActorSpotanimModels(
    struct GameCore* core,
    bool npc,
    int at);
/* World asks which animation a new spotanim on an actor plays. Its time starts with the answer:
 * so the answer waits until the files are here, or a short one would end unseen. False: not yet.
 * `*sequence` -1: nothing will be seen of it. */
bool
GameCore_FindSpotanimSequence(
    struct GameCore* core,
    int graphic,
    int* sequence);
/* The world that asked is gone. */
void
GameCore_ClearPendingSpotanims(struct GameCore* core);

#endif
