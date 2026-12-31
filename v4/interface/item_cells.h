#ifndef V4_INTERFACE_ITEM_CELLS_H
#define V4_INTERFACE_ITEM_CELLS_H

/*
 * A part of Interface: what is in it at a place, for whoever clicks there. Items in cells, and the
 * rows of a menu.
 *
 * A MENU MAY STAY OPEN while scripts make its components anew: each row keeps the very node, and
 * the events, that it was made with, and does nothing if they are another's by then.
 */
#include "ui/uitree_minimenu.h"

#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct UITreeEmitDesc;
struct UITreeHost;
struct UITreeObjCell;

/* A component as the server knows it: a script's own node by its layer and its place in it. */
struct InterfaceCell
{
    int component;
    int sub; /* -1: none */
    int obj; /* -1: none */
};

/* What the server allows for one slot of the component; `sub` -1: for the component itself. */
int
Interface_GetSlotEvents(
    struct Interface const* ui,
    int component,
    int sub);
struct InterfaceCell
Interface_FindItemCell(
    struct Interface const* ui,
    int component);
/* The component's node. -1: there is none, or it is hidden. */
int32_t
Interface_FindShownNode(
    struct Interface* ui,
    int component);
/* Converts a point of the canvas to the component's own coordinates, with its scroll position. */
void
Interface_ToComponentPosition(
    struct Interface const* ui,
    int32_t node,
    int* x,
    int* y);
/* What a spell may be used on, once it is armed. */
struct InterfaceTarget
{
    int target_mask;  /* TORIRS_TARGET_MASK_...: the cache's and the server's */
    char const* verb; /* "Cast". Good until the tree is changed */
    char const* name;
    bool name_in_verb; /* of 2004: the name goes into the verb, "Cast Wind Strike on" */
};
/* What the spell or button of this component can be used on. False: there is no such component. */
bool
Interface_GetSpellTarget(
    struct Interface const* ui,
    int component,
    struct InterfaceTarget* target);
/* Whether the world is on top at this point. `view`: the world's entry of the draw list. */
bool
Interface_IsWorldUncovered(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UITreeEmitDesc const* view,
    int x,
    int y);

/* ---- an item in a cell ---- */

/* The obj in slot `sub` of the component, -1 for none. `grid`: an inventory grid of 2004, whose
 * items GameCore has; in newer interfaces each cell is a component of its own. */
int
Interface_FindItemInSlot(
    struct Interface* ui,
    struct UITreeHost const* host,
    int component,
    int sub,
    int32_t* node,
    bool* grid);
/* The item under this point, and what the server allows to do with it. False: none. */
bool
Interface_FindItemAt(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct UITreeObjCell* out);
/* The cell where an item would be dropped, also an empty one. */
bool
Interface_FindDropTarget(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct InterfaceCell* out,
    int32_t* out_node);

/* ---- the menu ---- */

/* Remembers which node each option belongs to, so that Interface_IsMenuOptionValid can tell
 * whether it is still there. */
void
Interface_StampMenuOptions(
    struct Interface* ui,
    struct UIMinimenu* menu);
/* The node that a menu option belongs to. -1: it is no interface option, or the node is gone. */
int32_t
Interface_FindMenuOptionNode(
    struct Interface* ui,
    struct UIMinimenuPick const* pick);

/* Whether the option's component is still there and visible. */
bool
Interface_IsMenuOptionValid(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UIMinimenuPick const* pick);

#endif
