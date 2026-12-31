#ifndef V4_DUELISTENERS_DUE_LISTENERS_H
#define V4_DUELISTENERS_DUE_LISTENERS_H

/*
 * Which client scripts are due, and in which order: the timers of components, those that listen for
 * a change, and those that the client itself queues about an npc, a player or a tile. It runs none.
 *
 * Whoever changes something says so to v3's host: RS_CS2Host_NotifyVarChanged and the like mark it,
 * and so do its `..._transmit_dirty`. That only marks, so ten changes of a varp in one server tick
 * are one run. Every 20 ms:
 *
 *     DueListeners_AddTimers(d)
 *     while( DueListeners_AddChanged(d) )
 *     {
 *         while( DueListeners_TakeCall(d, &call) )
 *             run that script
 *         the layout
 *     }
 *
 * The timers first, then the listeners, as the reference (rev-239 class415.method9505: its lists
 * field5085 and field5084), and both are chosen before any of them runs.
 */
#include "game/cs2_call.h"

#include <stdbool.h>
#include <stdint.h>

struct DueListeners;
struct Interface;
struct RS_ClientOpContext;
struct RS_CS2Host;

/* Both must stay until DueListeners_Free. */
struct DueListeners*
DueListeners_New(
    struct Interface* interface,
    struct RS_CS2Host* host);
void
DueListeners_Free(struct DueListeners* d); /* NULL is fine */
/* No script is due any more. */
void
DueListeners_Clear(struct DueListeners* d);

/* The timers of all components that are shown. */
void
DueListeners_AddTimers(struct DueListeners* d);
/* The listeners for what was marked since the last call. False: no script is due. */
bool
DueListeners_AddChanged(struct DueListeners* d);
/* A script about somebody or some place, which the client itself knows of: an npc came, a tile is
 * marked. About a tile it is due once, however often it is added. */
void
DueListeners_AddScript(
    struct DueListeners* d,
    int script,
    struct RS_ClientOpContext const* subject);
/* The next one, which is not due any more. False: there are no more. */
bool
DueListeners_TakeCall(
    struct DueListeners* d,
    struct RS_CS2Call* call);

/* The call that a node's hook is, `kind` enum UITreeHookKind. False: it has none. The arguments are
 * good until the next DueListeners_FindHook or DueListeners_TakeCall; the machine reads them before
 * the script begins. */
bool
DueListeners_FindHook(
    struct DueListeners* d,
    int32_t node,
    int kind,
    struct RS_CS2Call* call);

/* ---- operations that a script chooses (cc_triggerop) ----
 * They are done at its end, in their order, as in the reference. */

struct DueOperation
{
    int component;
    int target; /* what the server is told: a script's own node by its layer and its index in it */
    int sub;
    int obj;
    int op;
    struct RS_CS2Call call; /* its onOp; script_id 0: none */
};
void
DueListeners_AddOperation(
    struct DueListeners* d,
    int32_t node,
    int op);
/* False: there are no more. */
bool
DueListeners_TakeOperation(
    struct DueListeners* d,
    struct DueOperation* operation);

#endif
