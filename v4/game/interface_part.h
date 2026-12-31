#ifndef V4_GAME_INTERFACE_PART_H
#define V4_GAME_INTERFACE_PART_H

/*
 * GameCore's part for the Interface: what a packet and a script do to it, the same functions for
 * both. Each is done on return: the next packet, or the next line of the script, may count on it.
 * Included by game/ alone.
 *
 * A script writes its own nodes straight into v3's tree, Interface_Tree(core->interface): the tree
 * marks what is changed. Through here goes what others must know of: opening, closing, and whatever
 * has an id in Scene.
 */

#include "scene/recipe.h"
#include "scene/scene_host.h"

#include <stdbool.h>
#include <stdint.h>

struct ComponentFigure;
struct GameCore;
struct RevPacket;
struct UITreeHostRequest;

/* What Scene has of what the interface shows. Each id is locked once, by GameCore, however many
 * nodes have it; and let go when a look over the tree finds no node with it
 * (GameCore_LetGoUnshown). */
struct InterfaceShows
{
    uint8_t* held; /* by SceneId: enum HeldAs (interface_list.c) */
    int held_cap;
    int held_count;
    int looked_at; /* held_count after the last look */
    bool closed;   /* something was, since then: a look is worth it */
    /* A node has v3's name for these, not the id. A model is in v3's scene (Scene_ToriDraw) under
     * that name, from when it is filled: v3's frame and v3's animation of components look there. */
    struct ShownByName
    {
        enum SceneKind kind; /* SCENE_FONT, SCENE_MODEL, SCENE_ANIMATION */
        int name;
        SceneId id;
        SceneId there; /* a model: what v3's scene has, until `id` is filled the one before it. 0:
                          nothing yet */
    }* named;
    int named_count;
    int named_cap;
    /* The picture that each node had in the last list, by its place in the tree: until another one
     * is filled, it keeps that. An icon is new with each count and border, so this is seen
     * often. */
    struct ShownOnNode
    {
        uint64_t incarnation; /* of the node: its place may be another one's by now */
        uint32_t list;        /* `lists` when it was in one */
        SceneId id;
    }* on_nodes;
    int on_nodes_cap;
    uint32_t lists; /* made so far */
    /* Entries of the list as it is that wait for a picture. Scene tells nobody when it is there, so
     * these few are asked for before each picture. */
    struct ShownLate
    {
        int at;
        int32_t node; /* whose picture it is then. -1: one of many on it */
        SceneId id;
    }* late;
    int late_count;
    int late_cap;
    struct ComponentFigure* figures; /* interface_figures.c */
    int figure_count;
    int figure_cap;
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
 *     UITree_SetGraphicAt(tree, node, GameCore_SpriteForComponent(core, graphic), 0)
 *     UITree_ApplyTextFont(tree, component, GameCore_FontForComponent(core, font))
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

/* ---- its own files' ---- */

/* The node's number for it, `name`, stands for `id` from now on. Returns `name`. */
int
GameCore_NameNodePicture(
    struct GameCore* core,
    enum SceneKind kind,
    int name,
    SceneId id);
/* The one lock that is taken for it. Returns `id`. */
SceneId
GameCore_LockNodePicture(
    struct GameCore* core,
    SceneId id);
/* A picture that a plugin puts on a node, and holds itself: no look over the tree lets it go.
 * `lent` false: it is the plugin's alone again. */
void
GameCore_LendPluginPicture(
    struct GameCore* core,
    SceneId id,
    bool lent);
void
GameCore_HideComponentModels(struct GameCore* core); /* at the end, before Scene frees them */
/* A made model, under v3's name for it. Returns `name`. */
int
GameCore_SetComponentBody(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe);
int
GameCore_LockNpcHead(
    struct GameCore* core,
    int npc);
/* Turned and moved as in its icon. */
void
GameCore_PoseComponentAsItem(
    struct GameCore* core,
    int32_t node,
    int obj);
void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence);

/* interface_figures.c: players on components. */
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

/* ---- what this needs of Scripts (scripts_part.h) ----
 *
 *     void GameCore_RunInterfaceOpened(core, group)   it is in its slot and laid out: arm what its
 *                                                  file says it listens for, then run each onLoad
 *                                                  in the file's order
 *                                                  (Interface_FindGroup(core->interface, group))
 *     void GameCore_RunInterfaceClosed(core, group)   its nodes are gone: forget who listened there
 *     void GameCore_RunSlotsChanged(core)             a slot was filled, emptied or moved: the
 *                                                  onSubChange hooks
 *     void GameCore_RunComponentShown(core)           one was hidden and is not now: those who
 *                                                     slept
 *                                                  through a change
 *     void GameCore_RunComponentsResized(core, components, count)     by a new canvas: their
 *                                                                     onResize
 *                                                                  hooks
 */

#endif
