#ifndef V4_GAME_PLAYER_INPUT_H
#define V4_GAME_PLAYER_INPUT_H

/*
 * GameCore's work for what the player does. Included by game/ alone.
 *
 *   click.c        a frame's clicks and keys: Interface is asked first, and if it was not for it,
 *                  the world. It stops where it is taken.
 *   pick.c         what is under the pointer in the world
 *   pointer_input.c  the pointer over the interface, and the item that is held
 *   menu.c         the menu: its rows, and what a row of the interface does
 *   menu_rules.c   what scripts and settings make of its rows, and what they are told of them
 *   menu_world.c   what a row of the world does
 *
 * UNDER THE POINTER is what the player saw there: the CommandList of the last picture is walked
 * once more, at the start of GameCore_Step, before a packet or a step changes anything. Then the
 * models still stand as they were drawn. What is found is kept by EntityId, which is never used
 * again: so what is gone by the time that the click has its turn is simply not found.
 */
#include "render/torirs_pick.h"
#include "world/world_pickset.h"

#include <stdbool.h>

struct GameCore;
struct RS_MinimenuBuildCtx;
struct UIMinimenu;
struct UIMinimenuOption;
struct UITreeHostRequest;
struct WorldEntity_Player;
struct WorldEntity_Scenery;

struct Picked
{
    /* From near the eye to far is from the last to the first. A loc is here by v3's number for it,
     * which has its place in World's pool; its EntityId is beside it. */
    struct World_PickSet set;
    int locs[WORLD_PICKSET_MAX];
    struct ToriRS_PickResult tile; /* the nearest ground */
    int told_coord;                /* that scripts were told of last. -1: none */
};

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
/* What v3's walk asks for them. False: not one of these. (The icon of an armed item, which is white
 * round its edge, is Scene's.) */
bool
GameCore_AnswerTreePointer(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer);
/* The item in the cell there, if there is one. */
void
GameCore_PickUpItem(
    struct GameCore* core,
    int x,
    int y);
/* The cell is there, and has that item still. */
bool
GameCore_StillHoldsItem(struct GameCore* core);
void
GameCore_DropHeldItem(struct GameCore* core);

/* A loc by its EntityId: those under the pointer are known by their place, any other is looked for.
 * `view`: whose it is. NULL: it is gone. */
struct WorldEntity_Scenery const*
GameCore_FindLoc(
    struct GameCore* core,
    int entity,
    int* view);
/* v3 finds a loc by the number of its place in the pool: for as long as v3 looks, those that were
 * picked, and are there still, have such a number. */
void
GameCore_BeginPickedLocs(struct GameCore* core);
void
GameCore_EndPickedLocs(struct GameCore* core);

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
