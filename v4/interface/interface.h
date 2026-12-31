#ifndef V4_INTERFACE_H
#define V4_INTERFACE_H

/*
 * The interface: its components, what is open and where, their layout, and its part of the picture.
 *
 * The components are v3's struct UITree. A value has one home, its component. Whoever names a
 * component of an interface that nobody has opened unpacks that interface
 * (Interface_StartUnpacking), hidden, as the real client does: so nothing is kept beside the tree
 * to be applied later. Closing an interface takes all its values with it.
 *
 * A component is named by a number, its interface << 16 | its place there; a node of the tree by
 * its index, which is good until something is closed or deleted.
 *
 * WHAT A NODE SHOWS. A sprite or an icon is the number that Scene has for it. A font or a model is
 * v3's name for it (the cache's id; for a head or a figure, UITREE_SCENE_..._BASE and which):
 * scripts read it back, and v3's drawing finds the model by it. A font gets its number as the list
 * is made.
 *
 * It has a lock on all that its nodes show, one on each, and lets go of what no node shows any
 * more. It loads nothing and locks nothing itself: it asks, and GameCore answers.
 *
 *     while( Interface_TakeRequest(ui, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 * after Interface_StartUnpacking, Interface_PrepareList and Interface_ReleaseAllAssets. Each is
 * quick, so all are answered there and then.
 *
 * For every picture:
 *
 *     Interface_SetAssetLoaded(ui, asset, true);      of all that Scene has filled since the last
 *                                                     one
 *     Interface_PrepareList(ui);                   then answer its requests
 *     Interface_BuildDrawList(ui, ...);                   the picture
 *
 * THE COMPONENTS ARE ITS OWN: nobody else reads or writes v3's tree, but v3's own code, which wants
 * all of it (Interface_GetTree). What there is to do with them is in files by topic:
 *
 *     nodes.h     which node a component is, and what a node is
 *     component_values.h    what a packet or a script puts on one
 *     hooks.h     which scripts they have, and who listens
 *     item_cells.h     what is in it at a place, for whoever clicks there
 *     widgets.h   what plugins make and change, and what they ask of a node
 *     component_roles.h     its parts by name
 *     client_nodes.h   the menu, the mark of a click, the settings windows, over all else
 *     drawn_values.h   what of them, and of the client's state, is drawn otherwise from now on
 *     pointer_input.h  text fields and drags, for the pointer
 *     keyboard_space.h  what a phone's keyboard covers
 *     gameframe.h     the frame round the game, where that is the client's own: 2004
 *     layers.h    the layers of scripts over the world
 */

#include "ui/uitree.h"
#include "ui/uitree_emit.h"

#include <stdbool.h>
#include <stdint.h>

enum
{
    INTERFACE_MAX_RESIZE_LISTENERS = 256 /* for onResize; a gameframe with all its tabs has 40 */
};

struct Interface;
struct ToriRS_ComponentPack;
struct UITreeHost;

/* ---- what it asks for ----
 *
 * One with an answer stays until it is answered; one without is given once. */

enum InterfaceAssetKind
{
    INTERFACE_SPRITE,
    INTERFACE_FONT,
    INTERFACE_MODEL,
    INTERFACE_ANIMATION
};

enum InterfaceRequestKind
{
    /* These have no answer. The models are in v3's scene, under the name that the nodes have. */
    INTERFACE_HIDE_MODEL,   /* name */
    INTERFACE_UNLOCK_ASSET, /* asset: one lock of it */
    INTERFACE_SHOW_MODEL,   /* name, asset, which is filled: in place of the one before */
    /* What an interface is made of. */
    INTERFACE_LOAD_COMPONENTS, /* group: Interface_SetComponents */
    INTERFACE_LOCK_ASSET,      /* what, name, the cache's: Interface_SetAsset */
};

struct InterfaceRequest
{
    enum InterfaceRequestKind kind;
    int group;
    enum InterfaceAssetKind asset_kind;
    int name;
    int asset; /* > 0: Scene's number for it */
};

/* The next thing GameCore has to load or change for the interface. False: none. */
bool
Interface_TakeRequest(
    struct Interface* ui,
    struct InterfaceRequest* request);

/* The components as the cache has them; valid until the last request about them is answered.
 * NULL: there is no such interface. */
void
Interface_SetComponents(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    struct ToriRS_ComponentPack const* components);
/* The requested asset, locked. `filled`: it is loaded, or is a sprite that does not exist.
 * False: the interface has a lock on it already, and the caller unlocks this one. */
bool
Interface_SetAsset(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    int asset,
    bool filled);

/* ---- it comes and goes ---- */

struct Interface*
Interface_New(
    int width,
    int height);
/* After Interface_ReleaseAllAssets. NULL is fine. */
void
Interface_Free(struct Interface* ui);
void
Interface_Clear(struct Interface* ui); /* a logout: nothing is open, nothing is kept */
/* Frees what the tree has allocated for more components than are open now. It moves them, so until
 * the next Interface_BuildDrawList nobody may read the last list. */
void
Interface_FreeUnusedMemory(struct Interface* ui);
/* Of all that it shows, by requests. */
void
Interface_ReleaseAllAssets(struct Interface* ui);

/* v3's component tree. Only for v3's own code that takes the whole tree: script instructions,
 * the walk under the pointer, the menu builder, model animation, the digest. Who hands it on is
 * listed in tools/boundaries.py (V3_TREE_USERS). */
struct UITree*
Interface_GetTree(struct Interface* ui);

/* ---- unpacked ---- */

/* Asks for everything that the interface needs. After the last answer its components are in the
 * tree, detached. */
void
Interface_StartUnpacking(
    struct Interface* ui,
    int group);
bool
Interface_IsUnpacked(
    struct Interface const* ui,
    int group);

/* ---- what is put on a node ----
 *
 * GameCore locks it and hands it over before the node has it. The answer is
 * Interface_SetAsset's. What no node has at the next picture is let go. */

/* The interface takes over the caller's lock on this sprite. False: it has one already, and the
 * caller unlocks its own. */
bool
Interface_AddSpriteLock(
    struct Interface* ui,
    int asset,
    bool filled);
/* Components that use this name show `asset` from now on. The old one is shown until the new one
 * is loaded. Takes over the lock; false as in Interface_AddSpriteLock. */
bool
Interface_SetNamedAsset(
    struct Interface* ui,
    enum InterfaceAssetKind what,
    int name,
    int asset,
    bool filled);
/* A sprite that somebody else has locked and puts on a component: the interface does not unlock
 * it, until Interface_ReturnSprite. */
void
Interface_BorrowSprite(
    struct Interface* ui,
    int asset,
    bool filled);

/* The owner of a borrowed sprite unlocks it: no component shows it any more. */
void
Interface_ReturnSprite(
    struct Interface* ui,
    int asset);
/* The asset was loaded, or has to be loaded again. Does nothing if the interface does not use
 * it. */
void
Interface_SetAssetLoaded(
    struct Interface* ui,
    int asset,
    bool filled);
/* Goes over all assets that the interface has locked: the one after `asset` (0: the first). 0:
 * no more. */
int
Interface_NextAsset(
    struct Interface const* ui,
    int asset);

/* ---- what is open, and where ----
 * The outer one, the top, and in its components, the slots, others. When the top changes they stay
 * open, with all that is in them, and unseen while their slot is not there: IF_MOVESUB puts them
 * into the new top. */

int
Interface_TopGroup(struct Interface const* ui); /* -1: none */
/* Of the slot; -1: it is empty. */
int
Interface_GroupInSlot(
    struct Interface const* ui,
    int slot);
/* Every slot that something is in. */
struct InterfaceSlots
{
    struct
    {
        int component;
        int group;
        int type; /* 0: a modal, 1: an overlay, 3: a modal at the side */
    } slots[UITREE_INTERFACE_PARENT_MAX];
    int count;
};

/* Every slot in which an interface is open. */
void
Interface_ListSlots(
    struct Interface const* ui,
    struct InterfaceSlots* slots);
/* Those that went, with what was open in them. */
struct InterfaceClosed
{
    int groups[UITREE_INTERFACE_PARENT_MAX + 1];
    int count;
};
/* Opens an interface that is unpacked: in the slot, or as the top level (-1). What was there is
 * closed. If the slot does not exist yet, the interface is invisible until it does. */
void
Interface_Open(
    struct Interface* ui,
    int slot,
    int group,
    int type,
    struct InterfaceClosed* closed);
/* Closes what is open in the slot. False: it was empty. */
bool
Interface_Close(
    struct Interface* ui,
    int slot,
    struct InterfaceClosed* closed);
/* Those that listen for it (onResize) and whose size is another now: their hooks are due, in this
 * order. */
struct InterfaceResized
{
    int components[INTERFACE_MAX_RESIZE_LISTENERS];
    int count;
};
/* Moves an open interface to another slot and lays it out there. An empty `from_slot` empties
 * the other. False: nothing changed. */
bool
Interface_MoveToSlot(
    struct Interface* ui,
    int from_slot,
    int to_slot,
    struct InterfaceClosed* closed,
    struct InterfaceResized* resized);

/* ---- what the server lets the player do with it (IF_SETEVENTS) ----
 * A range of a component's children, which scripts may still have to make: so it is not in a
 * node. */

void
Interface_SetEvents(
    struct Interface* ui,
    int component,
    int from,
    int to,
    int events);
/* What the player may do with the component: the server's word, or the cache's. */
unsigned
Interface_GetEvents(
    struct Interface const* ui,
    int component);

void
Interface_ClearEvents(struct Interface* ui); /* all of them: IF_RESYNC says them anew */

/* ---- layout and the list ---- */

/* Sizes and places. Quick when nothing has changed. */
void
Interface_UpdateLayout(struct Interface* ui);
/* Lays it out in a window of this size. */
void
Interface_SetCanvasSize(
    struct Interface* ui,
    int width,
    int height,
    struct InterfaceResized* resized);

/* The next layout computes everything again: something changed that the tree does not know of,
 * such as the safe area. */
void
Interface_InvalidateLayout(struct Interface* ui);
/* Width of the strip that scripts put at the right edge beside the gameframe. 0: none, or what
 * is in it is hidden. (v3's UITree_MeasureRightChromeStripWidth ignores that, and its window grew
 * by 300 pixels at a login.) */
int
Interface_MeasureRightStrip(struct Interface const* ui);
/* The rows of the canvas that the focused text field covers. False: none is focused, or it is
 * hidden. */
bool
Interface_FindFocusedTextRows(
    struct Interface const* ui,
    int* top,
    int* bottom);
/* For v3's meter that counts walks over the whole tree. True: too many unchanged frames had one.
 */
bool
Interface_EndScanMeterFrame(
    struct Interface const* ui,
    struct UITreeScanMeterReport* report);

/* Before Interface_BuildDrawList: releases assets that no component uses, if a search is due,
 * and shows models that were loaded. Afterwards answer the requests. */
void
Interface_PrepareList(struct Interface* ui);
enum InterfaceListChange
{
    INTERFACE_LIST_SAME,
    INTERFACE_LIST_SPRITES_CHANGED, /* the same entries, and the sprites of some are here now */
    INTERFACE_LIST_NEW
};
/* The draw list, back to front. The last one is kept if neither the tree nor an answer of `host`
 * has changed (drawn_values.h). A component whose sprite is not loaded shows the one of
 * the last list, or nothing. `hovered`: the component under the pointer, or -1. */
struct UITreeEmitBuffer*
Interface_BuildDrawList(
    struct Interface* ui,
    struct UITreeHost* host,
    int hovered,
    enum InterfaceListChange* change);
/* The entry of the draw list where the world is drawn; valid until the next list. NULL: the
 * world is not visible. */
struct UITreeEmitDesc const*
Interface_GetWorldEntry(struct Interface const* ui);
/* This frame does not show the interface. */
void
Interface_SkipList(struct Interface* ui);

#endif
