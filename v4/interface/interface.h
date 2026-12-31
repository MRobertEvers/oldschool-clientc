#ifndef V4_INTERFACE_H
#define V4_INTERFACE_H

/*
 * The interface: its components, what is open and where, their layout, and its part of the picture.
 *
 * The components are v3's struct UITree. A value has one home, its component. Whoever names a
 * component of an interface that nobody has opened unpacks that interface (Interface_Unpack),
 * hidden, as the real client does: so nothing is kept beside the tree to be applied later. Closing
 * an interface takes all its values with it.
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
 *     while( Interface_NextRequest(ui, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 * after Interface_Unpack, Interface_BeginList and Interface_LetGoOfAll. Each is quick, so all are
 * answered there and then.
 *
 * For every picture:
 *
 *     Interface_SetFilled(ui, asset, true);      of all that Scene has filled since the last one
 *     Interface_BeginList(ui);                   then answer its requests
 *     Interface_List(ui, ...);                   the picture
 *
 * THE COMPONENTS ARE ITS OWN: nobody else reads or writes v3's tree, but v3's own code, which wants
 * all of it (Interface_Tree). What there is to do with them is in files by topic:
 *
 *     nodes.h     which node a component is, and what a node is
 *     values.h    what a packet or a script puts on one
 *     hooks.h     which scripts they have, and who listens
 *     cells.h     what is in it at a place, for whoever clicks there
 *     widgets.h   what plugins make and change, and what they ask of a node
 *     names.h     its parts by name
 *     frame.h     the frame round the game, where that is the client's own: 2004
 *     layers.h    the layers of scripts over the world
 */

#include "ui/uitree.h"
#include "ui/uitree_emit.h"

#include <stdbool.h>
#include <stdint.h>

enum
{
    INTERFACE_LISTEN_MOST = 256 /* for onResize; a gameframe with all its tabs has 40 */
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
    INTERFACE_HIDE_MODEL, /* name */
    INTERFACE_UNLOCK,     /* asset: one lock of it */
    INTERFACE_SHOW_MODEL, /* name, asset, which is filled: in place of the one before */
    /* What an interface is made of. */
    INTERFACE_FIND_COMPONENTS, /* group: Interface_SetComponents */
    INTERFACE_LOCK,            /* what, name, the cache's: Interface_SetAsset */
};

struct InterfaceRequest
{
    enum InterfaceRequestKind kind;
    int group;
    enum InterfaceAssetKind what;
    int name;
    int asset; /* > 0: Scene's number for it */
};

/* False: nothing is missing. */
bool
Interface_NextRequest(
    struct Interface* ui,
    struct InterfaceRequest* request);

/* As the cache has them. Good until the last request about them is answered. NULL: it has them
 * not. */
void
Interface_SetComponents(
    struct Interface* ui,
    struct InterfaceRequest const* asked,
    struct ToriRS_ComponentPack const* components);
/* `asset` is locked. `filled`: it is here already; or it is a sprite that is known to stay empty.
 * False: the interface has a lock on it already, and this one is to be let go. */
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
/* After Interface_LetGoOfAll. NULL is fine. */
void
Interface_Free(struct Interface* ui);
void
Interface_Clear(struct Interface* ui); /* a logout: nothing is open, nothing is kept */
/* Of all that it shows, by requests. */
void
Interface_LetGoOfAll(struct Interface* ui);

/* For v3's code, which takes the whole tree: the op code of scripts, the walk over what the pointer
 * is on, the builder of the menu, the animation of models, the digest. */
struct UITree*
Interface_Tree(struct Interface* ui);

/* ---- unpacked ---- */

/* Asks for what it is made of. With the last answer its components are in the tree, hidden. It is
 * not unpacked yet. */
void
Interface_Unpack(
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

bool
Interface_TakeSprite(
    struct Interface* ui,
    int asset,
    bool filled);
/* The nodes' name for it stands for `asset` from now on. What was seen under it is seen until that
 * is filled. */
bool
Interface_TakeNamed(
    struct Interface* ui,
    enum InterfaceAssetKind what,
    int name,
    int asset,
    bool filled);
/* A sprite that somebody else puts on a node and holds himself: it is never let go here, until it
 * is taken back. */
void
Interface_LendSprite(
    struct Interface* ui,
    int asset,
    bool filled);
void
Interface_TakeBackSprite(
    struct Interface* ui,
    int asset);
/* It is filled now, or not any more. One that is not shown here is fine. */
void
Interface_SetFilled(
    struct Interface* ui,
    int asset,
    bool filled);
/* All that it shows, one after the other: the one behind `asset` (0: the first). 0: no more. */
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
    } of[UITREE_INTERFACE_PARENT_MAX];
    int count;
};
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
/* The group is unpacked. In the slot (-1: as the top) it takes the place of what was there. A slot
 * that is not there yet: it is unseen until then. */
void
Interface_Open(
    struct Interface* ui,
    int slot,
    int group,
    int type,
    struct InterfaceClosed* closed);
/* False: the slot was empty. */
bool
Interface_Close(
    struct Interface* ui,
    int slot,
    struct InterfaceClosed* closed);
/* Those that listen for it (onResize) and whose size is another now: their hooks are due, in this
 * order. */
struct InterfaceResized
{
    int components[INTERFACE_LISTEN_MOST];
    int count;
};
/* As it is, and laid out there. An empty one empties the other. False: nothing has changed. */
bool
Interface_Move(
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
/* The server's, or what the cache says. */
unsigned
Interface_Events(
    struct Interface const* ui,
    int component);

void
Interface_ForgetEvents(struct Interface* ui); /* all of them: IF_RESYNC says them anew */

/* ---- layout and the list ---- */

/* Sizes and places. Quick when nothing has changed. */
void
Interface_Layout(struct Interface* ui);
/* Lays it out in a window of this size. */
void
Interface_Resize(
    struct Interface* ui,
    int width,
    int height,
    struct InterfaceResized* resized);

/* Something that the layout asks for is another one: the edges that are not to be used. */
void
Interface_LayOutAnew(struct Interface* ui);
/* How wide the strip is that scripts lay at the right edge, beside the frame. 0: nothing is in
 * it. */
int
Interface_MeasureRightStrip(struct Interface const* ui);
/* Where the text is that is typed into, from the upper edge of what is laid out. False: there is
 * none, or it is not seen. */
bool
Interface_FindCaretRows(
    struct Interface const* ui,
    int* top,
    int* bottom);
/* v3's meter of the walks over all nodes: a frame has ended. True: too many of those in which
 * nothing had changed walked. */
bool
Interface_EndMeterFrame(
    struct Interface const* ui,
    struct UITreeScanMeterReport* report);

/* Looks for what no node shows any more, if that is worth it, and for models that are filled now.
 * Then answer the requests. */
void
Interface_BeginList(struct Interface* ui);
enum InterfaceListChange
{
    INTERFACE_LIST_SAME,
    INTERFACE_LIST_FILLED, /* the same entries, and the sprites of some are here now */
    INTERFACE_LIST_NEW
};
/* What is drawn, back to front: v3's list. The last one again, if the tree has not marked a change
 * since, nor an answer of `host` was said to be another one (UITree_HostInputsChanged). A sprite
 * that is not filled yet: its node has the one that it had in the list before, or nothing.
 * `hovered`: the component under the pointer, or -1. */
struct UITreeEmitBuffer*
Interface_List(
    struct Interface* ui,
    struct UITreeHost* host,
    int hovered,
    enum InterfaceListChange* change);
/* Its entry in which the world is seen, good until another list is made. NULL: it is not seen. */
struct UITreeEmitDesc const*
Interface_WorldEntry(struct Interface const* ui);
/* A picture without it. */
void
Interface_ListNothing(struct Interface* ui);

#endif
