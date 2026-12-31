#ifndef V4_INTERFACE_POINTER_INPUT_H
#define V4_INTERFACE_POINTER_INPUT_H

/*
 * A part of Interface: what the pointer asks and changes of the components (pointer/pointer.h). The
 * walk over what lies under it is v3's own, and gets the whole tree (Interface_GetTree).
 *
 * Interface_FindTextFieldAt walks over what lies at the point, once for each click. The others know
 * their node, or ask v3's index.
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct UITreeHost;

/* Whether the point is in its box, whatever lies over it. */
bool
Interface_IsPointInNode(
    struct Interface const* ui,
    int32_t node,
    int x,
    int y);

/* ---- text fields: the one that is typed into has the focus. A component; -1: none ---- */

/* The field at this point, if nothing lies over it. */
int
Interface_FindTextFieldAt(
    struct Interface const* ui,
    struct UITreeHost const* asks,
    int x,
    int y);
int
Interface_GetFocusedTextField(struct Interface const* ui);
/* `field` -1: none has it. Returns the one that has lost it, or -1. */
int
Interface_FocusTextField(
    struct Interface* ui,
    int field);

/* ---- dragging ---- */

/* A script has asked for its component to be dragged from now on (cc_dragpickup), and that one can
 * be seen. If it cannot, the script's request is dropped. */
bool
Interface_HasScriptDragRequest(struct Interface* ui);
/* While an item is held by its cell, no component under it takes the same press for a drag of its
 * own. */
void
Interface_SetComponentDragBlocked(
    struct Interface* ui,
    bool blocked);

/* What a press has to exceed to be a drag. */
struct DragThreshold
{
    int distance; /* pixels */
    int time;     /* steps of 20 ms */
};
struct DragThreshold
Interface_GetDragThreshold(
    struct Interface const* ui,
    int32_t node);

#endif
