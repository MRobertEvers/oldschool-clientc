#ifndef V4_GAME_SCRIPTS_CHANGES_H
#define V4_GAME_SCRIPTS_CHANGES_H

/*
 * GameCore's work for client scripts. Included by game/ alone.
 *
 *   scripts_changes.c   running one, the due ones, and the changes that packets make to what
 *                       scripts read
 *   scripts_world.c     what they ask of the world, and what of it they are told
 *   script_host.c         HostExec: what a running script asks for
 *   script_outbox.c        ... and what of that goes to the server
 *
 * An op that changes what others must know calls the same function as the packet for it.
 */

#include "cs2vm2/cs2vm2_host.h"
#include "game/cs2_call.h"

#include <stdbool.h>
#include <stdint.h>

struct DueOperation; /* duelisteners/due_listeners.h */
struct GameCore;
struct RevPacket;
struct RS_EntityNote;
struct RS_ClientOpContext;
struct ScriptsEvent;
struct TorirsControlFrame;
struct World;
struct WorldEntity_NPC;
struct WorldEntity_Scenery;

/* At the end of startup: the types are in memory, and the tree is there. */
void
GameCore_InitScripts(struct GameCore* core);
void
GameCore_FreeScripts(struct GameCore* core); /* before the tree that they read */

/* Now, to its end, with what it leaves for its end: the operations that it picked, and a close.
 * RS_CS2_CallMake(script, component) makes a call without arguments. Never from inside a script. */
void
GameCore_RunScript(
    struct GameCore* core,
    struct RS_CS2Call const* call);
/* GameCore_RunScript for something that the player did: mouse, key or drop. */
void
GameCore_RunScriptWithEvent(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event);

/* ---- the due ones: duelisteners/due_listeners.h, which core->due_listeners is ---- */

/* 20 ms are over: the scripts' clock, and the timers are due. */
void
GameCore_BeginListenerCycle(struct GameCore* core);
/* After a script: the operations that it triggered, each with its own scripts and its packet,
 * then its close of modals. */
void
GameCore_RunScriptAftermath(struct GameCore* core);

/* ---- of the interface ---- */

/* It is in its slot and laid out: who listens there, then each onLoad. */
void
GameCore_RunOpenedHooks(
    struct GameCore* core,
    int group);
/* Its nodes are gone. */
void
GameCore_RemoveClosedHooks(
    struct GameCore* core,
    int group);
/* A slot was filled, emptied or moved: the onSubChange scripts. */
void
GameCore_RunSubChangeHooks(struct GameCore* core);
/* A component is visible again: listeners that missed a change while hidden are due. */
void
GameCore_MarkComponentShown(struct GameCore* core);
/* The onResize scripts of these components. */
void
GameCore_QueueResizeHooks(
    struct GameCore* core,
    int const* components,
    int count);

/* ---- every 20 ms, after the packets ---- */

/* Puts onto the main strand: timers, then all scripts that are due, until none is. */
void
GameCore_PostScriptsStep(struct GameCore* core);
/* After the player's input, in the same frame: runs the scripts that listen to what has changed
 * until none is due, so that this picture shows the result. Not during a step. */
void
GameCore_RunDueScripts(struct GameCore* core);

/* ---- of the world: each told by who changes it ---- */

/* An npc stands there who was not there before; and one goes. */
void
GameCore_NotifyScriptsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
void
GameCore_NotifyScriptsNpcRemoved(
    struct GameCore* core,
    int slot);
/* The player himself, as the server writes him. */
void
GameCore_NotifyScriptsPlayerName(
    struct GameCore* core,
    char const* name);
/* The local player has another route or tile. */
void
GameCore_NotifyScriptsPlayerMoved(struct GameCore* core);
/* A packet put a loc there; a new map has all of its own, and what lies on it has moved. */
void
GameCore_NotifyScriptsLocAdded(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc);
void
GameCore_NotifyScriptsMapChanged(
    struct GameCore* core,
    int view);
/* What lies on this tile (absolute) of the map is another; every pile. */
void
GameCore_NotifyScriptsItemsChanged(
    struct GameCore* core,
    int x,
    int z,
    int level);

/* Every label of items on the ground is made again in the next step. */
void
GameCore_InvalidateGroundLabels(struct GameCore* core); /* asked for once a step */
void
GameCore_QueueAllGroundLabels(struct GameCore* core);
/* Of an npc, a player, a loc or an item, by its EntityId. False: it is gone. */
bool
GameCore_FindScriptSubject(
    struct GameCore* core,
    int kind,
    int entity,
    struct RS_ClientOpContext* out);
/* Before World's step: scripts compute where scripted projectiles are. */
void
GameCore_UpdateScriptedProjectiles(struct GameCore* core);

/* ---- packets ---- */

/* RUNCLIENTSCRIPT, TRIGGER_ONDIALOGABORT, and what scripts alone show: friends chat, clans, groups,
 * the exchange, what is unlocked. False: another's. */
bool
GameCore_HandleScriptPacket(
    struct GameCore* core,
    struct RevPacket const* packet);
/* What the player of a recording did: answered a prompt, changed the window mode. */
void
GameCore_ReplayPlayerAction(
    struct GameCore* core,
    struct TorirsControlFrame const* frame);
/* The session has ended. */
void
GameCore_ResetScripts(struct GameCore* core);

/* ---- */

/* A running script asks for or changes something outside of the VM (cs2vm2/cs2vm2_host.h). */
int
GameCore_HandleScriptRequest(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request);
/* After each instruction: carries out what v3's code wrote down to be sent, played or opened. */
void
GameCore_HandleScriptOutbox(struct GameCore* core);
/* A script or packet wants a web page opened: the platform gets it after the step. */
void
GameCore_QueuePageToOpen(struct GameCore* core);
/* IF_BUTTON<op> for a component's operation. */
void
GameCore_SendComponentOperation(
    struct GameCore* core,
    struct DueOperation const* picked);
/* v3's ops of the world ask through these fields of its host. */
void
GameCore_ConnectScriptsToWorld(struct GameCore* core);
void
GameCore_NotifyScriptsPointer(struct GameCore* core);
/* Before each script: player position, camera, canvas and pointer as v3's instructions read
 * them. */
void
GameCore_RefreshScriptInputs(struct GameCore* core);

#endif
