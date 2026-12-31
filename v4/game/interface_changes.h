#ifndef V4_GAME_INTERFACE_CHANGES_H
#define V4_GAME_INTERFACE_CHANGES_H

/*
 * The interface (interface/interface.h) in the game: what a packet and a script do to it, the same
 * functions for both. Each is done on return: the next packet, or the next line of the script, may
 * count on it. Included by game/ alone.
 *
 * v3's op code writes what a script says of a node straight into the interface's tree: it is given
 * all of it (GameCore_OpenScripts), and the tree marks what is changed. Through here goes what
 * others must know of: opening, closing, and whatever has an id in Scene.
 */

#include "bodies/steps.h"
#include "scene/commands.h"
#include "scene/recipe.h"

#include <stdbool.h>
#include <stdint.h>

struct ComponentFigure;
struct FollowedHead;
struct GameCore;
struct RevPacket;
struct ToriRS_ComponentPack;
struct UITreeHostRequest;
struct WorldEntity_NPC;

/* Players whom the server dresses, on components of theirs (interface_figures.c). */
struct ComponentFigures
{
    struct ComponentFigure* items;
    int count;
    int cap;
};
/* interface_heads.c */
struct FollowedHeads
{
    struct FollowedHead* items;
    int count;
    int cap;
};

/* Once Configs has started and Scene is there. */
void
GameCore_StartInterface(struct GameCore* core);
void
GameCore_FreeInterface(struct GameCore* core); /* before Scene */
/* The session has ended: nothing is open. */
void
GameCore_ForgetInterface(struct GameCore* core);
/* The canvas has another size: laid out, and the onResize hooks run. */
void
GameCore_ResizeInterface(struct GameCore* core);

/* ---- open and close (interface_changes.c) ---- */

/* Into the component `slot`; -1: as the top. Mount, lock ids, layout, its onLoad scripts, layout
 * again. */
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

/* The node of a component. If nobody has opened its interface, that is unpacked now, hidden. -1:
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
 *     Interface_SetSprite(core->interface, node, GameCore_SpriteForComponent(core, graphic))
 *     Interface_SetFont(core->interface, node, GameCore_FontForComponent(core, font))
 * A negative one: none, -1. The answer is good until the next picture, and from then on if a node
 * has it. */
int
GameCore_SpriteForComponent(
    struct GameCore* core,
    int graphic);
int
GameCore_FontForComponent(
    struct GameCore* core,
    int font);

/* `node`: GameCore_FindComponent's, or one that a script made. The obj, and what is seen of it: its
 * icon, or on a component of the kind "model" the obj itself, turned as its type says. Of many it
 * may be another one that is seen, a pile. `obj` -1: none. */
void
GameCore_SetComponentObj(
    struct GameCore* core,
    int32_t node,
    int obj,
    int count,
    int num_mode);

enum ComponentShows
{
    COMPONENT_SHOWS_MODEL,    /* `id`: a model */
    COMPONENT_SHOWS_NPC_HEAD, /* an npc, or what a varp makes of it. One without a head: as it was
                               */
    COMPONENT_SHOWS_LOC,
    COMPONENT_SHOWS_OWN_HEAD, /* the player's */
};
/* On a component of the kind "model". `id` -1: nothing. */
void
GameCore_ShowModelOnComponent(
    struct GameCore* core,
    int32_t node,
    enum ComponentShows what,
    int id);
void
GameCore_SetComponentAnim(
    struct GameCore* core,
    int32_t node,
    int sequence);
/* Turned and moved as in its icon. */
void
GameCore_PoseComponentAsItem(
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

/* A button of the screen on which a player of 2004 is designed (enum RS_ClientCodeId); and the last
 * one. */
void
GameCore_ChangeDesign(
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
GameCore_ListInterface(struct GameCore* core);
/* v3's walk over the tree asks this for what is not in the tree: UITreeHost.request. Whoever
 * changes an answer says so with UITree_HostInputsChanged(&core->tree_asks,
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
/* All of them, here and now. */
void
GameCore_AnswerInterface(struct GameCore* core);
/* What Scene has filled since the last picture. */
void
GameCore_ShowFilledOnInterface(struct GameCore* core);
/* The renderer has lost everything: much of what was filled is not any more. */
void
GameCore_RecheckInterfaceAssets(struct GameCore* core);
/* These hand over the lock that the caller has taken: the interface has one on each, and a second
 * one is let go here. */
SceneId
GameCore_GiveComponentSprite(
    struct GameCore* core,
    SceneId id);
/* What to write into the node. `id` -1: none. */
int
GameCore_ModelForComponent(
    struct GameCore* core,
    int id);
/* A made model, under v3's name for it. Returns `name`. */
int
GameCore_BodyForComponent(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe);
void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence);
/* A picture that a plugin puts on a node, and holds itself. `lent` false: it is the plugin's alone
 * again. */
void
GameCore_LendPicture(
    struct GameCore* core,
    SceneId id,
    bool lent);

/* ---- interface_changes.c, for interface_figures.c ---- */

int
GameCore_LockNpcHead(
    struct GameCore* core,
    int npc);

/* ---- interface_heads.c: npcs that are there ---- */

/* Nobody of that number is here: the component stays as it is. */
void
GameCore_ShowActiveNpcHead(
    struct GameCore* core,
    int32_t node,
    int slot);
/* He is of another type, or the server gave him another head, or took his. */
void
GameCore_UpdateActiveNpcHeads(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);

/* ---- interface_figures.c: players on components ---- */

int
GameCore_LockPlayerHead(struct GameCore* core);
/* A group is unpacked: its figures of the player are somebody, until he is there (client codes 327,
 * 328). */
void
GameCore_InitPlayerFigures(
    struct GameCore* core,
    int group);
void
GameCore_ResetFigureAnimations(
    struct GameCore* core); /* that somebody, whatever an onLoad has set */
void
GameCore_FreePlayerFigures(
    struct GameCore* core,
    int group);
/* IF_SETPLAYERMODEL_*: the component's own player, who begins as this one. */
bool
GameCore_HandlePlayerModelPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

#endif
