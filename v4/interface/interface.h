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
 * WHAT A NODE SHOWS. A sprite or an icon is Scene's id for it. A font or a model is v3's name for
 * it (the cache's id; for a head or a figure, UITREE_SCENE_..._BASE and which): scripts read it
 * back, and v3's drawing finds the model by it. A font gets its Scene id as the list is made.
 */

#include "ui/uitree.h"
#include "ui/uitree_emit.h"

#include <stdbool.h>
#include <stdint.h>

enum
{
    INTERFACE_LISTEN_MOST = 256 /* for onResize; a gameframe with all its tabs has 40 */
};

struct CacheProvider;
struct Interface;
struct ToriRS_ComponentPack;
struct UITreeHost;

/* `provider` (Configs_Provider) outlives it, and has every interface file in memory, packed, and
 * the widths of the letters (v3's Dat2ResidentLoad). So nothing here waits. */
struct Interface*
Interface_New(
    struct CacheProvider* provider,
    int width,
    int height);
void
Interface_Free(struct Interface* ui); /* NULL is fine */
void
Interface_Clear(struct Interface* ui); /* a logout: nothing is open, nothing is kept */

struct UITree*
Interface_Tree(struct Interface* ui);
/* As the cache has it, with its hooks: onLoad and what it listens for. NULL: the cache has it
 * not. */
struct ToriRS_ComponentPack const*
Interface_FindGroup(
    struct Interface* ui,
    int group);

/* ---- unpacked ---- */

/* The bake's two questions, while it runs: the number to write for a sprite and for a font of the
 * cache. */
struct InterfaceAssets
{
    int (*sprite)(
        void* user,
        int graphic);
    int (*font)(
        void* user,
        int font);
    void* user;
};
/* Its components are in the tree on return, hidden if it is not open. False: the cache has it
 * not. */
bool
Interface_Unpack(
    struct Interface* ui,
    int group,
    struct InterfaceAssets const* assets);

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

/* What is drawn, back to front: v3's list. The last one again, if the tree has not marked a change
 * since, nor an answer of `host` was said to be another one (UITree_HostInputsChanged). `*made`: it
 * is a new one. `hovered`: the component under the pointer, or -1. */
struct UITreeEmitBuffer*
Interface_List(
    struct Interface* ui,
    struct UITreeHost* host,
    int hovered,
    bool* made);

#endif
