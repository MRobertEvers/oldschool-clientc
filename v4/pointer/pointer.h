#ifndef V4_POINTER_H
#define V4_POINTER_H

/*
 * THE POINTER, a mouse or a finger: what it does to the interface, the menu that is open, what is
 * armed ("Use ... with", a spell), the item that is held, the mark of a click. It says what was
 * done, as data. What follows of it, a script, a packet, a change of the world, is GameCore's
 * (game/pointer_changes.h).
 *
 *     Pointer_UpdateInterface    v3's walk over what is under it: what was clicked, dragged, typed
 *                                at
 *     Pointer_UpdateHeldItem         an item in a cell
 *     Pointer_ReadCameraDrag       the middle button and the wheel, over the world
 *
 * AN ITEM IN A CELL is held from the press on. The release says what it was: moved far and long
 * enough, it is dropped on another cell; else it is a click on the cell that was pressed.
 *
 * It lies in a layer above the interface and the painter (tools/layers.py): what is under a point
 * both have to be asked.
 */
#include "interface/item_cells.h"
#include "pointer/pick.h"
#include "ui/inv_drag.h"
#include "ui/target_select.h"
#include "ui/uitree_cross.h"
#include "ui/uitree_hovertext.h"
#include "ui/uitree_interact.h"
#include "ui/uitree_minimenu.h"

#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct LibToriRS_Input;
struct UITreeEmitClip;
struct UITreeHost;
struct UITreeHostRequest;

struct Pointer
{
    struct UIInteraction interaction; /* v3's, over the interface; its minimenu is the one shown */
    struct UIMinimenu left_click;     /* the menu that is not shown: its default row is what a left
                                         click runs */
    struct UITargetSelect armed;      /* an item to be used, or a spell */
    struct UIInvDrag held;
    struct UICross click_mark; /* of the last click */
    struct UIHoverText hover_text;
    struct PointerPicks picked; /* what is under it in the world */
    bool turns_camera;          /* the middle button went down on the world */
};

/* After a new component tree was made. `menu_font`: v3's id of the menu's font. */
void
Pointer_Reset(
    struct Pointer* p,
    int menu_font);
/* Adds the component that shows the mark of the last click; for a finger it is another mark.
 * Call Pointer_AddMenuNode after it: the menu is above everything. */
void
Pointer_AddMarkNode(
    struct Interface* ui,
    bool by_finger);
void
Pointer_AddMenuNode(
    struct Pointer const* p,
    struct Interface* ui);
/* Answers v3's component tree when it asks about the mark, the menu, the held item or the hover
 * text. False: the request is about something else. */
bool
Pointer_AnswerTree(
    struct Pointer* p,
    struct UITreeHostRequest* request,
    int* answer);

/* ---- over the interface ---- */

/* Hands the frame's input to v3's component tree; `out`: what the player has done with it.
 * `by_finger`: dragging scrolls a list. `step`: the number of the 20 ms step. */
void
Pointer_UpdateInterface(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    uint64_t step,
    bool by_finger,
    struct UIInteractOut* out);
/* A script that ran for a press has started to drag its component (cc_dragpickup). True: the
 * drag has begun, and `out` has what follows from it. */
bool
Pointer_BeginScriptDrag(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out);
/* Whether the component that the intent is about still exists and is visible. A script that ran
 * before may have removed it. */
bool
Pointer_IsIntentValid(
    struct Interface* ui,
    struct UIIntent const* intent);
/* Removes click intents: all of them for `component` -1, else those on that component or on
 * none. */
void
Pointer_RemoveClickIntents(
    struct UIInteractOut* out,
    int component);

/* What an intent means for the components as they are now. */
struct ResolvedIntent
{
    int op; /* 1..10 */
    int x;  /* in the component */
    int y;
    struct InterfaceCell from;
    struct InterfaceCell to; /* component -1: it was dragged over nothing */
    bool drops;              /* the server hears of `from` and `to` */
};
struct ResolvedIntent
Pointer_ResolveIntent(
    struct Interface* ui,
    struct UIIntent const* intent);

/* Moves the text cursor to the field that was clicked, or takes it away if the click was
 * elsewhere. True: a field was clicked. `lost`: the field that had the cursor before, or -1. */
bool
Pointer_FocusClickedField(
    struct Interface* ui,
    struct UITreeHost* asks,
    struct UIInteractOut const* out,
    int* lost);

/* The text field that has the cursor. -1: none. */
int
Pointer_FindFocusedField(struct Interface* ui);
/* The component whose click script runs for a click on `node`: that one, or its nearest parent
 * with such a script. -1: none. */
int32_t
Pointer_FindClickHook(
    struct Interface* ui,
    int32_t node);

/* ---- the item that is held ---- */

enum HeldItem
{
    HELD_ITEM_NONE,
    HELD_ITEM_DRAGGING,
    HELD_ITEM_GONE,    /* it was used up or taken, or its interface is gone */
    HELD_ITEM_CLICKED, /* let go where it was: Pointer::held has the place of the press */
    HELD_ITEM_DROPPED
};
/* Follows an item that is held with the mouse button. `taken`: the menu has used this press.
 * After HELD_ITEM_GONE, _CLICKED or _DROPPED call Pointer_ReleaseHeldItem. */
enum HeldItem
Pointer_UpdateHeldItem(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    bool taken);
void
Pointer_ReleaseHeldItem(
    struct Pointer* p,
    struct Interface* ui);

struct ItemDrop
{
    struct InterfaceCell from;
    struct InterfaceCell to;     /* an empty cell is a place too */
    struct InterfaceCell target; /* the component there, as a script knows it */
    int32_t place;               /* the node that it was held from now. -1: none */
    int x;                       /* in that one */
    int y;
};
/* Where the held item would be dropped at this point. False: no slot is there, or it is the slot
 * that it came from. */
bool
Pointer_FindItemDrop(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    int x,
    int y,
    struct ItemDrop* drop);

/* ---- the camera ---- */

struct CameraDrag
{
    bool turns;
    int yaw; /* by so much */
    int pitch;
    int wheel; /* notches */
};
/* How the player turns the camera with the mouse or a finger. `may_turn`: this revision allows
 * it and no script controls the camera. `may_wheel`: nobody else has used the wheel. */
struct CameraDrag
Pointer_ReadCameraDrag(
    struct Pointer* p,
    struct LibToriRS_Input* input,
    bool over_world,
    bool may_turn,
    bool may_wheel);

/* ---- what it leaves behind ---- */

/* One step of 20 ms. True: the mark has changed. */
bool
Pointer_AdvanceClickMark(struct Pointer* p);
/* Writes what the pointer is on into the corner of the world's view. `menu` NULL: nothing is
 * under it. True: the text has changed. */
bool
Pointer_WriteHoverText(
    struct Pointer* p,
    struct UIMinimenu const* menu,
    struct UITreeEmitClip const* world);

#endif
