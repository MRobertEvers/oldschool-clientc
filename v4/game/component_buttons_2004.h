#ifndef V4_GAME_COMPONENT_BUTTONS_2004_H
#define V4_GAME_COMPONENT_BUTTONS_2004_H

/*
 * What a click on an interface of 2004 does. Its components have no scripts: the cache says of each
 * which sort of button it is, and with a number that the client itself does something for it (the
 * list of friends, the logout, the design of the player). A component of a newer cache is none of
 * these. Included by game/ alone.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct InterfaceCell;
struct UIMinimenu;
struct UIMinimenuOption;
struct UITreeHostRequest;

/* A menu option on a component. False: it is no button of 2004. */
bool
GameCore_PressButton2004(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int32_t node);
/* A menu option on an inventory item. False: another kind. */
bool
GameCore_RunItemOption2004(
    struct GameCore* core,
    struct UIMinimenuOption const* row);

/* An item was dropped on another slot of the same inventory. */
void
GameCore_MoveItem2004(
    struct GameCore* core,
    struct InterfaceCell const* from,
    struct InterfaceCell const* to);
/* A session begins: all settings that varps carry are 0. */
void
GameCore_ResetClientVarps(struct GameCore* core);
/* A varp that is a setting of the client itself in 2004: volume, mouse buttons, bank order. */
void
GameCore_ApplyClientVarp(
    struct GameCore* core,
    int varp);
/* What v3's walk asks of such components. False: not one of these. */
bool
GameCore_AnswerTreeRequest2004(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer);

/* Writes friends, welcome screen and report if they have changed
 * (interface/client_components.h). */
void
GameCore_StepClientComponents(struct GameCore* core);

#endif
