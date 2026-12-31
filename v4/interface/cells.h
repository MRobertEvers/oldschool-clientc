#ifndef V4_INTERFACE_CELLS_H
#define V4_INTERFACE_CELLS_H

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

/* Of a range, as a menu asks; `sub` -1: of the component itself. */
int
Interface_FindEvents(
    struct Interface const* ui,
    int component,
    int sub);
struct InterfaceCell
Interface_FindItemCell(
    struct Interface const* ui,
    int component);
/* -1: there is none, or it is hidden. */
int32_t
Interface_FindShownNode(
    struct Interface* ui,
    int component);
/* Where a point of the canvas is in it, by what it is scrolled. */
void
Interface_FindPlaceIn(
    struct Interface const* ui,
    int32_t node,
    int* x,
    int* y);
/* What a spell may be used on, once it is armed. */
struct InterfaceTarget
{
    int kinds;        /* TORIRS_TARGET_MASK_...: the cache's and the server's */
    char const* verb; /* "Cast". Good until the tree is changed */
    char const* name;
    bool is_old; /* of 2004: the name goes into the verb, "Cast Wind Strike on" */
};
/* False: there is no such component. */
bool
Interface_FindTarget(
    struct Interface const* ui,
    int component,
    struct InterfaceTarget* target);
/* Nothing of the interface is over the world there. `view`: the world's entry of the list. */
bool
Interface_IsWorldUncovered(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UITreeEmitDesc const* view,
    int x,
    int y);

/* ---- an item in a cell ---- */

/* What a cell of an interface has, by its place. In an old cache's grid (`grid`) the item is the
 * game's own, by the grid's component; in a newer one each cell is a component. -1: nothing. */
int
Interface_FindItemIn(
    struct Interface* ui,
    struct UITreeHost const* host,
    int component,
    int sub,
    int32_t* node,
    bool* grid);
/* The server says what may be done with it. False: no item is there. */
bool
Interface_FindItemAt(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct UITreeObjCell* out);
/* Where it would be dropped; an empty cell is a place too. */
bool
Interface_FindDropTarget(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct InterfaceCell* out,
    int32_t* out_node);

/* ---- the menu ---- */

void
Interface_StampMenuRows(
    struct Interface* ui,
    struct UIMinimenu* menu);
/* The node of an interface's row; -1: another kind of row, or it is gone. */
int32_t
Interface_MenuRowNode(
    struct Interface* ui,
    struct UIMinimenuPick const* pick);
bool
Interface_IsMenuRowValid(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UIMinimenuPick const* pick);

#endif
