#ifndef V4_GAME_SCRIPTS_CHANGES_H
#define V4_GAME_SCRIPTS_CHANGES_H

/*
 * GameCore's work for client scripts. Included by game/ alone.
 *
 *   scripts_changes.c   running one, the due ones, and the changes that packets make to what
 *                       scripts read
 *   scripts_world.c     what they ask of the world, and what of it they are told
 *   listeners.c         who listens to what, and who is due
 *   host_exec.c         HostExec: what a running script asks for
 *   host_sends.c        ... and what of that goes to the server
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
GameCore_OpenScripts(struct GameCore* core);
void
GameCore_CloseScripts(struct GameCore* core); /* before the tree that they read */

/* Now, to its end, with what it leaves for its end: the operations that it picked, and a close.
 * RS_CS2_CallMake(script, component) makes a call without arguments. Never from inside a script. */
void
GameCore_RunScript(
    struct GameCore* core,
    struct RS_CS2Call const* call);
/* The same, for what the player did: the mouse, a key, a drop. */
void
GameCore_RunEvent(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event);

/* ---- who is due: listeners.c ----
 * Who changes something says so to v3's host (core->cs2): RS_CS2Host_NotifyVarChanged and the like
 * mark it, and so do its `..._transmit_dirty`. That only marks. The due ones run at one place in
 * GameCore_Step: ten changes of a varp in one server tick are one run.
 *
 *     GameCore_BeginListenerCycle(core)             20 ms are over: the clock, the timers
 *     while( GameCore_AddListener(core) )            and who listens to what has changed, behind
 *                                                    them
 *     {
 *         while( GameCore_NextDueListener(core, &call) )    the next one
 *             GameCore_RunScript(core, &call)
 *         the layout
 *     }
 * The timers first, then the listeners, as the reference (rev-239 class415.method9505: its lists
 * field5085 and field5084), and both are chosen before any of them runs. */

void
GameCore_OpenListeners(struct GameCore* core);
void
GameCore_CloseListeners(struct GameCore* core);
void
GameCore_ClearDueListeners(struct GameCore* core); /* nobody is */
void
GameCore_BeginListenerCycle(struct GameCore* core);
/* Marks become calls. False: nobody is due. */
bool
GameCore_AddListener(struct GameCore* core);
/* The next one, and it is not due any more. False: none is left. */
bool
GameCore_NextDueListener(
    struct GameCore* core,
    struct RS_CS2Call* out);
/* A script about somebody or some place, which the client itself knows of: an npc came, a tile is
 * marked. */
void
GameCore_QueueScriptAbout(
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
struct ScriptsPicked
{
    int component;
    int target; /* whom the server is told: a script's own node by its layer and its place in it */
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
    struct ScriptsPicked* out);

/* What it left for its end: what it picked, that one's own scripts first, then the packet; and then
 * its close. */
void
GameCore_FinishScript(struct GameCore* core);

/* ---- of the interface ---- */

/* It is in its slot and laid out: who listens there, then each onLoad. */
void
GameCore_RunInterfaceOpened(
    struct GameCore* core,
    int group);
/* Its nodes are gone. */
void
GameCore_RunInterfaceClosed(
    struct GameCore* core,
    int group);
/* A slot was filled, emptied or moved: the onSubChange hooks. */
void
GameCore_RunSlotsChanged(struct GameCore* core);
/* One was hidden and is not now: those that slept through a change. */
void
GameCore_RunComponentShown(struct GameCore* core);
/* By a new canvas: their onResize hooks. */
void
GameCore_RunComponentsResized(
    struct GameCore* core,
    int const* components,
    int count);

/* ---- every 20 ms, after the packets ---- */

/* The timers, and whoever is due, until nobody is and the layout stands. Onto the main strand. */
void
GameCore_StepScripts(struct GameCore* core);
/* Behind what the player did, in the same frame: whoever listens to what his scripts changed, until
 * nobody is due. Without it a tab that he opens is in one picture with what it showed before. Not
 * in the middle of a step. */
void
GameCore_SettleScripts(struct GameCore* core);

/* ---- of the world: each told by who changes it ---- */

/* An npc stands there who was not there before; and one goes. */
void
GameCore_TellScriptsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc);
void
GameCore_TellScriptsNpcRemoved(
    struct GameCore* core,
    int slot);
/* The player himself, as the server writes him. */
void
GameCore_SetScriptsPlayerName(
    struct GameCore* core,
    char const* name);
/* The local player has another route or tile. */
void
GameCore_TellScriptsPlayerMoved(struct GameCore* core);
/* A packet put a loc there; a new map has all of its own, and what lies on it has moved. */
void
GameCore_TellScriptsLocChanged(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc);
void
GameCore_TellScriptsMapChanged(
    struct GameCore* core,
    int view);
/* What lies on this tile (absolute) of the map is another; every pile. */
void
GameCore_TellScriptsItemsChanged(
    struct GameCore* core,
    int x,
    int z,
    int level);
void
GameCore_TellScriptsAllItemsChanged(struct GameCore* core); /* asked for once a step */
void
GameCore_RequestAllItems(struct GameCore* core);
/* Of an npc, a player, a loc or an item, by its EntityId. False: it is gone. */
bool
GameCore_FindScriptSubject(
    struct GameCore* core,
    int kind,
    int entity,
    struct RS_ClientOpContext* out);
/* Before the world's step: where the scripted projectiles are in it. */
void
GameCore_UpdateScriptedPaths(struct GameCore* core);

/* ---- packets ---- */

/* RUNCLIENTSCRIPT, TRIGGER_ONDIALOGABORT, and what scripts alone show: friends chat, clans, groups,
 * the exchange, what is unlocked. False: another's. */
bool
GameCore_HandleScriptPacket(
    struct GameCore* core,
    struct RevPacket const* packet);
/* What a recording's player did himself: he answered a prompt, his window has another class. */
void
GameCore_ReplayPlayerAction(
    struct GameCore* core,
    struct TorirsControlFrame const* frame);
/* The session has ended. */
void
GameCore_ForgetScripts(struct GameCore* core);

/* ---- */

/* The VM's one way out (cs2vm2/cs2vm2_host.h). */
int
GameCore_HostExec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request);
/* What v3's op code wrote down in this op. */
void
GameCore_ApplyScriptRequest(struct GameCore* core);
/* v3's `client.pending_open_url`: a script's, or a packet's. The platform takes it after the
 * step. */
void
GameCore_OpenPage(struct GameCore* core);
/* IF_BUTTON<op>, for an operation that a script picked. */
void
GameCore_SendOperation(
    struct GameCore* core,
    struct ScriptsPicked const* picked);
/* v3's ops of the world ask through these fields of its host. */
void
GameCore_SetScriptWorldFields(struct GameCore* core);
void
GameCore_TellScriptsPointer(struct GameCore* core);
/* Before each script: where the player stands, where the camera looks, the canvas, the pointer. */
void
GameCore_RefreshScriptInputs(struct GameCore* core);

#endif
