#ifndef V4_GAME_ENTITY_LOOKS_H
#define V4_GAME_ENTITY_LOOKS_H

/*
 * What each entity looks like: its type and what the server said of it make a recipe
 * (game/recipes.h), Scene has an id for that, and World's Looks keep it. Whoever changes something
 * that is seen of an entity calls its function here, there and then. (A loc's look goes with its
 * place: world_changes.c.) Included by game/ alone.
 */

struct GameCore;
struct RsprotInfoOp;
struct WorldEntityFacet_EntitySpotanims;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Player;
struct WorldEntity_Projectile;
struct WorldEntity_Spotanim;

/* He is new, or dressed anew. `npc`: what he is drawn as, by the varps; -1: as himself, or, when
 * the server said that he is an npc, as nothing. */
void
GameCore_UpdatePlayerModel(
    struct GameCore* core,
    struct WorldEntity_Player* player,
    int npc);
/* A sequence was given to him (server's number `pid`). Some put something in his hands, as long as
 * they play: those few are asked in every step whether they do. */
void
GameCore_SetHeldItemsOfSequence(
    struct GameCore* core,
    int pid,
    int sequence);
void
GameCore_StepHeldItems(struct GameCore* core);

/* It is new, or of another type, or the server changed its body. */
void
GameCore_UpdateNpcModel(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
/* After an NPC_INFO: those whose body it changed. World does not say it. */
void
GameCore_UpdateChangedNpcModels(
    struct GameCore* core,
    int view,
    struct RsprotInfoOp const* ops,
    int count);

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
GameCore_UpdateGraphicModel(
    struct GameCore* core,
    struct WorldEntity_Spotanim const* graphic);
/* A graphic was put on an actor: each that is new gets an EntityId, for it is drawn as a thing of
 * its own. */
void
GameCore_UpdateActorGraphicModels(
    struct GameCore* core,
    struct WorldEntityFacet_EntitySpotanims* worn);

#endif
