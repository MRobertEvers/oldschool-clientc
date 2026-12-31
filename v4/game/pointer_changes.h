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
#include <stdint.h>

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
GameCore_PickUnderPointer(struct GameCore* core);
/* Once a frame, after the steps: clicks, keys and the camera, for the title or the game. */
void
GameCore_HandleInput(struct GameCore* core);
/* 20 ms: the mark of a click fades. */
void
GameCore_StepInput(struct GameCore* core);
/* In every new component tree: the nodes of the click mark and of the menu, above everything
 * else. */
void
GameCore_AddPointerNodes(struct GameCore* core);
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
GameCore_RunShownMenuOption(
    struct GameCore* core,
    int row,
    int x,
    int y);
/* The same, of a row that is in no menu that is shown. */
void
GameCore_RunMenuOption(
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
/* A left click. False: there is nothing to do. */
bool
GameCore_RunDefaultOption(
    struct GameCore* core,
    int x,
    int y,
    bool in_world);
/* The text about what is under the pointer. */
void
GameCore_BuildHoverText(
    struct GameCore* core,
    int x,
    int y,
    bool points);
/* No item or spell is selected any more. */
void
GameCore_ClearSelectedTarget(struct GameCore* core);

/* ---- its own files' ---- */

void
GameCore_FilterMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool opening);
/* The tile under the pointer is another: they mark it. */
void
GameCore_NotifyScriptsHoveredTile(
    struct GameCore* core,
    bool over_world);
/* NULL: the pointer is on nothing. */
void
GameCore_NotifyScriptsMenuEntry(
    struct GameCore* core,
    struct UIMinimenu const* menu);
void
GameCore_RunScriptMenuOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
void
GameCore_RunWorldMenuOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y);
/* On the line that a look at something gives: `words` "": the cache has none for it. */
void
GameCore_AddExamineText(
    struct GameCore* core,
    char const* words,
    char const* name);
/* Where the client finds the way. */
void
GameCore_WalkToPlayer2004(
    struct GameCore* core,
    struct WorldEntity_Player const* player);
void
GameCore_ClickMiniMap(
    struct GameCore* core,
    int x,
    int y);

#endif
