#ifndef V4_GAME_OLD_BUTTONS_H
#define V4_GAME_OLD_BUTTONS_H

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

/* A row on a component. False: it is no such button. */
bool
GameCore_PressOldButton(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int32_t node);
/* A row on an item in a cell. False: it is another kind of row. */
bool
GameCore_RunOldItemRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row);

/* An item was dropped on another place of the same grid, or of another. */
void
GameCore_MoveOldItem(
    struct GameCore* core,
    struct InterfaceCell const* from,
    struct InterfaceCell const* to);
/* A session begins, with all of them 0. */
void
GameCore_BeginClientVarps(struct GameCore* core);
/* A varp is another: some are the client's own, how a bank is put in order. */
void
GameCore_HandleClientVarp(
    struct GameCore* core,
    int varp);
/* What v3's walk asks of such components. False: not one of these. */
bool
GameCore_AnswerTreeOld(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer);

/* What the client writes into interfaces itself, when it is another (interface/client_rows.h). */
void
GameCore_StepClientRows(struct GameCore* core);

#endif
