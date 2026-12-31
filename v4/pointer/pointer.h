#ifndef V4_POINTER_H
#define V4_POINTER_H

/*
 * THE POINTER, a mouse or a finger: what it does to the interface, the menu that is open, what is
 * armed ("Use ... with", a spell), the item that is held, the mark of a click. It says what was
 * done, as data. What follows of it, a script, a packet, a change of the world, is GameCore's
 * (game/pointer_changes.h).
 *
 *     Pointer_ReadInterface    v3's walk over what is under it: what was clicked, dragged, typed at
 *     Pointer_HoldItem         an item in a cell
 *     Pointer_TurnCamera       the middle button and the wheel, over the world
 *
 * AN ITEM IN A CELL is held from the press on. The release says what it was: moved far and long
 * enough, it is dropped on another cell; else it is a click on the cell that was pressed.
 *
 * It lies in a layer above the interface and the painter (tools/layers.py): what is under a point
 * both have to be asked.
 */
#include "interface/cells.h"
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
    struct UICross mark; /* of the last click */
    struct UIHoverText hover_text;
    struct Picked picked; /* what is under it in the world */
    bool turns_camera;    /* the middle button went down on the world */
};

/* In a new tree. `menu_font`: v3's name for it. */
void
Pointer_Reset(
    struct Pointer* p,
    int menu_font);
/* The nodes of the mark and of the menu, which is over all else. A finger's tap has another mark
 * than a click. */
void
Pointer_AddMarkNode(
    struct Interface* ui,
    bool by_finger);
void
Pointer_AddMenuNode(
    struct Pointer const* p,
    struct Interface* ui);
/* What v3's walk asks for them. False: not one of these. */
bool
Pointer_AnswerTree(
    struct Pointer* p,
    struct UITreeHostRequest* request,
    int* answer);

/* ---- over the interface ---- */

/* `by_finger`: it moves a list itself. `step`: of 20 ms. */
void
Pointer_ReadInterface(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    uint64_t step,
    bool by_finger,
    struct UIInteractOut* out);
/* A script that a press ran took hold of its component (cc_dragpickup). True: the drag begins, and
 * `out` has what that comes to. */
bool
Pointer_BeginDragOfScript(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out);
/* Is what it is about still there, and to be seen? A script that ran before it may have taken it
 * away. */
bool
Pointer_IntentStands(
    struct Interface* ui,
    struct UIIntent const* intent);
/* The clicks among them go: `component` -1: all; else those on that one, or on none. */
void
Pointer_LeaveOutClicks(
    struct UIInteractOut* out,
    int component);

/* What an intent comes to, as the interface is now. */
struct PointerDeed
{
    int op; /* 1..10 */
    int x;  /* in the component */
    int y;
    struct InterfaceCell from;
    struct InterfaceCell to; /* component -1: it was dragged over nothing */
    bool drops;              /* the server hears of `from` and `to` */
};
struct PointerDeed
Pointer_ReadIntent(
    struct Interface* ui,
    struct UIIntent const* intent);

/* The caret goes into the field that was clicked; any other click takes it away. True: a field was
 * clicked. `lost`: that has it no more, -1: none. */
bool
Pointer_MoveCaret(
    struct Interface* ui,
    struct UITreeHost* asks,
    struct UIInteractOut const* out,
    int* lost);

/* The component that is typed into. -1: none. */
int
Pointer_FieldWithCaret(struct Interface* ui);
/* Who has the script of a click on `node`: that one, or the nearest over it that has one. -1:
 * nobody. */
int32_t
Pointer_FindClickHook(
    struct Interface* ui,
    int32_t node);

/* ---- the item that is held ---- */

enum HeldItem
{
    HELD_NOTHING,
    HELD_STILL,
    HELD_IS_GONE, /* it was used up or taken, or its interface is gone */
    HELD_CLICKED, /* let go where it was: Pointer::held has the place of the press */
    HELD_DROPPED
};
/* `taken`: the press was the menu's. After the last three: Pointer_LetGo. */
enum HeldItem
Pointer_HoldItem(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    bool taken);
void
Pointer_LetGo(
    struct Pointer* p,
    struct Interface* ui);

struct HeldItemDrop
{
    struct InterfaceCell from;
    struct InterfaceCell to;     /* an empty cell is a place too */
    struct InterfaceCell target; /* the component there, as a script knows it */
    int32_t place;               /* the node that it was held from now. -1: none */
    int x;                       /* in that one */
    int y;
};
/* False: there is no cell, or it is the same one. */
bool
Pointer_ReadDrop(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    int x,
    int y,
    struct HeldItemDrop* drop);

/* ---- the camera ---- */

struct CameraHand
{
    bool turns;
    int yaw; /* by so much */
    int pitch;
    int wheel; /* notches */
};
/* `may_turn`: the revision or a finger does it so, and no script has the camera. `may_wheel`:
 * nobody else took the wheel. */
struct CameraHand
Pointer_TurnCamera(
    struct Pointer* p,
    struct LibToriRS_Input* input,
    bool over_world,
    bool may_turn,
    bool may_wheel);

/* ---- what it leaves behind ---- */

/* A step. True: the mark is another now. */
bool
Pointer_StepMark(struct Pointer* p);
/* What the pointer is on, in the corner of `world`. `menu` NULL: on nothing. True: it says
 * something else now. */
bool
Pointer_WriteHoverText(
    struct Pointer* p,
    struct UIMinimenu const* menu,
    struct UITreeEmitClip const* world);

#endif
