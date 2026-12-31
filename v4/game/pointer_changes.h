#ifndef V4_GAME_POINTER_CHANGES_H
#define V4_GAME_POINTER_CHANGES_H

/*
 * GameCore's work for what the player does: what Pointer says was done becomes scripts, packets and
 * changes. Included by game/ alone.
 *
 *   click.c        a frame's clicks and keys: the interface is asked first, and if it was not for
 *                  it, the world. It stops where it is taken.
 *   pick.c         what is under the pointer in the world
 *   menu.c         the menu: its rows, and what a row of the interface does
 *   menu_scripts.c what scripts have to do with it: rows of their own, and what they are told
 *   menu_world.c   what a row of the world does
 */
#include <stdbool.h>

struct GameCore;
struct RS_MinimenuBuildCtx;
struct UIMinimenu;
struct UIMinimenuOption;
struct UITreeHostRequest;
struct WorldEntity_Player;
struct WorldEntity_Scenery;

/* At the start of GameCore_Step: what is where the pointer is, or where the right button went down
 * in this step. */
void
GameCore_Pick(struct GameCore* core);
/* After the steps. */
void
GameCore_Input(struct GameCore* core);
/* 20 ms: the mark of a click fades. */
void
GameCore_StepInput(struct GameCore* core);
/* The nodes of the menu and of the mark, in a new tree. */
void
GameCore_InitPointerInput(struct GameCore* core);
/* A loc by its EntityId (pointer/pick.h). `view`: whose it is. NULL: it is gone. */
struct WorldEntity_Scenery const*
GameCore_FindLoc(
    struct GameCore* core,
    int entity,
    int* view);
/* ---- the menu ---- */

/* The pointer is over the world, and nothing of the interface. */
bool
GameCore_IsPointerOverWorld(
    struct GameCore* core,
    int x,
    int y);
void
GameCore_OpenMenu(
    struct GameCore* core,
    int x,
    int y);
void
GameCore_CloseMenu(struct GameCore* core);
/* If a row of it is about a component or an item that is gone, or may not do that any more. */
void
GameCore_CloseStaleMenu(struct GameCore* core);
void
GameCore_RunShownMenuRow(
    struct GameCore* core,
    int row,
    int x,
    int y);
/* The same, of a row that is in no menu that is shown. */
void
GameCore_RunMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y);
/* The rows of one component, as the menu would have them. */
void
GameCore_BuildComponentMenu(
    struct GameCore* core,
    int32_t node,
    struct UIMinimenu* menu);
/* What a left click does. False: there is nothing to do there. */
bool
GameCore_RunDefaultRow(
    struct GameCore* core,
    int x,
    int y,
    bool in_world);
/* For the line that says what the pointer is on. */
void
GameCore_BuildHoverText(
    struct GameCore* core,
    int x,
    int y,
    bool points);
/* Nothing is to be used on anything any more. */
void
GameCore_ClearTarget(struct GameCore* core);

/* ---- its own files' ---- */

void
GameCore_FilterMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool opening);
/* The tile under the pointer is another: they mark it. */
void
GameCore_TellScriptsHoveredTile(
    struct GameCore* core,
    bool over_world);
/* NULL: the pointer is on nothing. */
void
GameCore_TellScriptsMenuEntry(
    struct GameCore* core,
    struct UIMinimenu const* menu);
void
GameCore_RunScriptMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
void
GameCore_RunWorldMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y);
/* On the line that a look at something gives: `words` "": the cache has none for it. */
void
GameCore_SayExamined(
    struct GameCore* core,
    char const* words,
    char const* name);
/* Where the client finds the way. */
void
GameCore_WalkToPlayer(
    struct GameCore* core,
    struct WorldEntity_Player const* player);
void
GameCore_ClickMiniMap(
    struct GameCore* core,
    int x,
    int y);

#endif
