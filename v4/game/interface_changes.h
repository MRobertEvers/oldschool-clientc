#ifndef V4_GAME_INTERFACE_CHANGES_H
#define V4_GAME_INTERFACE_CHANGES_H

/*
 * The interface (interface/interface.h) in the game: what a packet and a script do to it, the same
 * functions for both. Each is done on return: the next packet, or the next line of the script, may
 * count on it. Included by game/ alone.
 *
 * v3's op code writes what a script says of a node straight into the interface's tree: it is given
 * all of it (GameCore_InitScripts), and the tree marks what is changed. Through here goes what
 * others must know of: opening, closing, and whatever has an id in Scene.
 */

#include "modelbuilder/model_build_steps.h"
#include "scene/commands.h"
#include "scene/recipe.h"

#include <stdbool.h>
#include <stdint.h>

struct ComponentPlayer;
struct ActiveNpcHead;
struct GameCore;
struct RevPacket;
struct ToriRS_ComponentPack;
struct UITreeHostRequest;
struct WorldEntity_NPC;

/* Players whom the server dresses, on components of theirs (player_models_on_interface.c). */
struct ComponentPlayers
{
    struct ComponentPlayer* items;
    int count;
    int cap;
};
/* npc_heads_on_interface.c */
struct ActiveNpcHeads
{
    struct ActiveNpcHead* items;
    int count;
    int cap;
};

/* Once Configs has started and Scene is there. */
void
GameCore_CreateInterface(struct GameCore* core);
void
GameCore_FreeInterface(struct GameCore* core); /* before Scene */
/* The session has ended: nothing is open. */
void
GameCore_ResetInterface(struct GameCore* core);
/* The canvas has another size: laid out, and the onResize hooks run. */
void
GameCore_ResizeInterface(struct GameCore* core);

/* ---- open and close (interface_changes.c) ---- */

/* Opens the interface in the component `slot`, or as the top level (-1): unpacks it, lays it out
 * and runs its onLoad scripts. */
void
GameCore_OpenInterface(
    struct GameCore* core,
    int slot,
    int group,
    int type);
void
GameCore_CloseInterface(
    struct GameCore* core,
    int slot);
void
GameCore_MoveInterface(
    struct GameCore* core,
    int from_slot,
    int to_slot);

/* ---- what is put on a component ---- */

/* The component's node. If its interface was never opened, it is unpacked now, detached. -1:
 * there is none. */
int32_t
GameCore_FindComponent(
    struct GameCore* core,
    int component);
void
GameCore_SetComponentText(
    struct GameCore* core,
    int component,
    char const* text);
void
GameCore_SetComponentHide(
    struct GameCore* core,
    int component,
    bool hide);
void
GameCore_SetComponentColour(
    struct GameCore* core,
    int component,
    int rgb);
void
GameCore_SetComponentEvents(
    struct GameCore* core,
    int component,
    int from,
    int to,
    int events);
void
GameCore_SetComponentPosition(
    struct GameCore* core,
    int component,
    int x,
    int y);
void
GameCore_SetComponentScroll(
    struct GameCore* core,
    int component,
    int y);
void
GameCore_SetComponentAngle(
    struct GameCore* core,
    int component,
    int pitch,
    int yaw,
    int zoom);

/* What to write into a node for an asset of the cache, which is locked: the picture comes when it
 * is here.
 *     Interface_SetSprite(core->interface, node, GameCore_LockComponentSprite(core, graphic))
 *     Interface_SetFont(core->interface, node, GameCore_LockComponentFont(core, font))
 * A negative one: none, -1. The answer is good until the next picture, and from then on if a node
 * has it. */
int
GameCore_LockComponentSprite(
    struct GameCore* core,
    int graphic);
int
GameCore_LockComponentFont(
    struct GameCore* core,
    int font);

/* Shows an obj on a component: its icon, or its model if the component shows models. `node`:
 * GameCore_FindComponent's, or a script's own. A stack may look different. `obj` -1: none. */
void
GameCore_SetComponentObj(
    struct GameCore* core,
    int32_t node,
    int obj,
    int count,
    int num_mode);

enum ComponentModelKind
{
    COMPONENT_MODEL_CACHE,    /* `id`: a model */
    COMPONENT_MODEL_NPC_HEAD, /* an npc, or what a varp makes of it. One without a head: as it was
                               */
    COMPONENT_MODEL_LOC,
    COMPONENT_MODEL_PLAYER_HEAD, /* the player's */
};
/* On a component of the kind "model". `id` -1: nothing. */
void
GameCore_ShowModelOnComponent(
    struct GameCore* core,
    int32_t node,
    enum ComponentModelKind what,
    int id);
void
GameCore_SetComponentAnim(
    struct GameCore* core,
    int32_t node,
    int sequence);
/* Position and rotation of the model as in the obj's icon. */
void
GameCore_SetItemModelPose(
    struct GameCore* core,
    int32_t node,
    int obj);
/* For the host's questions, too. -1: it has none. */
SceneId
GameCore_LockItemIcon(
    struct GameCore* core,
    int obj,
    int count,
    enum SceneIconBorder border);

/* ---- */

/* Every if_* packet (packets_interface.c). False: not one of them. */
bool
GameCore_HandleInterfacePacket(
    struct GameCore* core,
    struct RevPacket* packet);

/* A button of the 2004 character design screen (enum RS_ClientCodeId). */
void
GameCore_HandleDesignButton(
    struct GameCore* core,
    int button);
void
GameCore_SendDesign(struct GameCore* core);

/* 20 ms: its models play and turn, and the player's figure is as he is. */
void
GameCore_StepInterface(struct GameCore* core);

/* ---- its list (interface_list.c) ---- */

/* Into core->picture: the interface's part of the CommandList, in which the world is one entry.
 * Before the loads are asked for, or what it shows for the first time comes a picture later. */
void
GameCore_BuildInterfaceList(struct GameCore* core);
/* v3's walk over the tree asks this for what is not in the tree: UITreeHost.request. Whoever
 * changes an answer says so with UITree_HostInputsChanged(&core->tree_host,
 * UITREE_HOST_INPUT_BIT(its domain)). */
int
GameCore_AnswerTreeRequest(
    void* core,
    struct UITreeHostRequest* request);

/* ---- what it asks for, and what is handed to it (interface_requests.c) ---- */

/* As the cache has it, with its hooks: onLoad and what it listens for. NULL: the cache has it
 * not. */
struct ToriRS_ComponentPack const*
GameCore_FindComponentPack(
    struct GameCore* core,
    int group);
/* Everything that the interface has asked for. */
void
GameCore_HandleInterfaceRequests(struct GameCore* core);
/* Assets that became ready since the last frame. */
void
GameCore_UpdateReadyInterfaceAssets(struct GameCore* core);
/* The renderer has lost everything: finds out which assets of the interface are ready. */
void
GameCore_RecheckInterfaceAssets(struct GameCore* core);
/* The interface takes over the caller's lock on the sprite. Returns `id`. */
SceneId
GameCore_HandOverSprite(
    struct GameCore* core,
    SceneId id);
/* What to write into the node. `id` -1: none. */
int
GameCore_LockComponentModel(
    struct GameCore* core,
    int id);
/* A made model, under v3's name for it. Returns `name`. */
int
GameCore_LockComponentRecipe(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe);
void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence);
/* A plugin's sprite on a component. `lent` false: the plugin takes it back. */
void
GameCore_SetSpriteBorrowed(
    struct GameCore* core,
    SceneId id,
    bool lent);

/* ---- interface_changes.c, for player_models_on_interface.c ---- */

int
GameCore_LockNpcHeadModel(
    struct GameCore* core,
    int npc);

/* ---- npc_heads_on_interface.c: npcs that are there ---- */

/* IF_SETNPCHEAD_ACTIVE: the head of the npc with this server number. If it is not in view, the
 * component stays as it is. */
void
GameCore_ShowActiveNpcHead(
    struct GameCore* core,
    int32_t node,
    int slot);
/* The npc has another type or head now: components that show it follow. */
void
GameCore_UpdateActiveNpcHeads(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);

/* ---- player_models_on_interface.c: players on components ---- */

int
GameCore_LockPlayerHeadModel(struct GameCore* core);
/* An interface was unpacked: its player components show somebody until the player is there. */
void
GameCore_InitPlayerModels(
    struct GameCore* core,
    int group);

/* They stand still again. */
void
GameCore_ResetPlayerModelAnimations(
    struct GameCore* core); /* that somebody, whatever an onLoad has set */
void
GameCore_FreePlayerModels(
    struct GameCore* core,
    int group);
/* IF_SETPLAYERMODEL_*: the component's own player, who begins as this one. */
bool
GameCore_HandlePlayerModelPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

#endif
