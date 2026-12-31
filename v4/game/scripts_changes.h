#ifndef V4_GAME_SCRIPTS_CHANGES_H
#define V4_GAME_SCRIPTS_CHANGES_H

/*
 * GameCore's work for client scripts. Included by game/ alone.
 *
 *   scripts_changes.c   running one, the due ones, and the changes that packets make to what
 *                       scripts read
 *   scripts_world.c     what they ask of the world, and what of it they are told
 *   listeners.c         who listens to what, and who is due
 *   script_host.c         HostExec: what a running script asks for
 *   script_outbox.c        ... and what of that goes to the server
 *
 * An op that changes what others must know calls the same function as the packet for it.
 */

#include "cs2vm2/cs2vm2_host.h"
#include "game/cs2_call.h"

#include <stdbool.h>
#include <stdint.h>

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

/* ---- who is due: listeners.c ----
 * Who changes something says so to v3's host (core->cs2): RS_CS2Host_NotifyVarChanged and the like
 * mark it, and so do its `..._transmit_dirty`. That only marks. The due ones run at one place in
 * GameCore_Step: ten changes of a varp in one server tick are one run.
 *
 *     GameCore_BeginListenerCycle(core)             20 ms are over: the clock, the timers
 *     while( GameCore_CollectDueListeners(core) )            and who listens to what has changed,
 *                                                            behind
 *                                                    them
 *     {
 *         while( GameCore_NextDueListener(core, &call) )    the next one
 *             GameCore_RunScript(core, &call)
 *         the layout
 *     }
 * The timers first, then the listeners, as the reference (rev-239 class415.method9505: its lists
 * field5085 and field5084), and both are chosen before any of them runs. */

void
GameCore_CreateListeners(struct GameCore* core);
void
GameCore_FreeListeners(struct GameCore* core);
void
GameCore_ClearDueListeners(struct GameCore* core); /* nobody is */

/* Once a step: all timers of visible components, in the reference's order, for a timer reads
 * what those before it wrote. */
void
GameCore_BeginListenerCycle(struct GameCore* core);
/* Turns v3's marks of what has changed into scripts that are due. False: none is. */
bool
GameCore_CollectDueListeners(struct GameCore* core);
/* The next script that is due; it is not due any more then. False: none. */
bool
GameCore_NextDueListener(
    struct GameCore* core,
    struct RS_CS2Call* out);
/* A script about an entity or a tile: an npc came into view, a tile is highlighted. */
void
GameCore_QueueSubjectScript(
    struct GameCore* core,
    int script,
    struct RS_ClientOpContext const* subject);
/* The call that a node's hook is, `kind` enum UITreeHookKind. False: it has none. The arguments are
 * good until the next GameCore_FindHook or GameCore_NextDueListener; the machine reads them before
 * the script begins. */
bool
GameCore_FindHook(
    struct GameCore* core,
    int32_t node,
    int kind,
    struct RS_CS2Call* out);

/* Two things that a script asks for are done at its end, as in the reference: the operations that
 * it picked (cc_triggerop), in their order, and then the close. */
struct TriggeredOperation
{
    int component;
    int reported_component; /* whom the server is told: a script's own node by its layer and its
                               place in it */
    int sub;
    int obj;
    int op;
    struct RS_CS2Call call; /* its onOp; script_id 0: none */
};
void
GameCore_QueueOperation(
    struct GameCore* core,
    int32_t node,
    int op); /* from inside a script */
bool
GameCore_TakeQueuedOperations(
    struct GameCore* core,
    struct TriggeredOperation* out);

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
    struct TriggeredOperation const* picked);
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
