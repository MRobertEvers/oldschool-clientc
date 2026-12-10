#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_H

/*
 * The script debugger: a DAP server inside the game server.
 *
 * docs/SCRIPT_DEBUGGER.md is the design; this is the seam the rest of the
 * server sees.
 *
 *   - main opens it (`--debug-port N`), the host loop pumps it between ticks,
 *     main closes it before the scripts are freed;
 *   - run_or_park hands it a state that returned SSVM_DEBUG_HALTED
 *     (ToriRSServer_DebugHold) and the state becomes a DAP thread;
 *   - the tick asks TORIRSSERVER_DEBUG_HALTED(srv, x, z, level) before giving
 *     an entity its turn, letting it be found, or stepping something onto a
 *     tile. With no debugger, or nothing halted, that is one pointer test.
 */

#include "torirs_server_debug_halt.h"

struct ToriRSServer;
struct ToriRSServerDebug;
struct SSVM_State;
struct SSVM_Provider;

/** 1 when the tile is halted by the debugger. Cheap when nothing is. Use it
 *  to decide whether an entity takes its TURN. */
#define TORIRSSERVER_DEBUG_HALTED(srv, x, z, level)                                        \
    ((srv)->debug_halt && (srv)->debug_halt->any &&                                        \
     ToriRSServer_DebugHaltIs((srv)->debug_halt, (x), (z), (level)))

/** 1 when an entity on this tile must be invisible to whoever is asking: it
 *  is halted and the asker is the tick, not the debugger driving a script in
 *  the halted area. Use it in searches, aggression and target checks. */
#define TORIRSSERVER_DEBUG_HIDDEN(srv, x, z, level)                                        \
    ((srv)->debug_halt && (srv)->debug_halt->any && !(srv)->debug_halt->driving &&         \
     ToriRSServer_DebugHaltIs((srv)->debug_halt, (x), (z), (level)))

/**
 * Listen for one DAP client on 127.0.0.1:`port` and attach to the script VM.
 * The scripts must be loaded (srv->script_env). Returns 1 on success; 0
 * when the port cannot be bound (the server runs on, undebuggable, and says
 * why).
 */
int
ToriRSServer_DebugOpen(
    struct ToriRSServer* srv,
    int port);

/** Releases every held thread (they run on), detaches from the VM and closes
 *  the sockets. NULL-debugger ok. */
void
ToriRSServer_DebugClose(struct ToriRSServer* srv);

/** Accept, read and answer requests, write events. Call between ticks. */
void
ToriRSServer_DebugPump(struct ToriRSServer* srv);

/** 1 while a DAP client is connected: the host shortens its wait so a step
 *  answers in milliseconds rather than at the next tick. */
int
ToriRSServer_DebugClientConnected(const struct ToriRSServer* srv);

/**
 * The VM halted `state` (SSVM_DEBUG_HALTED). Make it a thread, hold the zones
 * its entities stand in, and tell the client. Returns 1 when held; 0 when the
 * thread table is full, in which case the caller lets it run on unhaltable.
 */
int
ToriRSServer_DebugHold(
    struct ToriRSServer* srv,
    struct SSVM_State* state);

/** The held states, for the script reload's "is the old table still in use"
 *  sweep. */
int
ToriRSServer_DebugHeldCount(const struct ToriRSServer* srv);
struct SSVM_State*
ToriRSServer_DebugHeldState(
    const struct ToriRSServer* srv,
    int index);

/** The script table changed (a live reload): re-arm every breakpoint against
 *  the new scripts. */
void
ToriRSServer_DebugScriptsChanged(struct ToriRSServer* srv);

/* ---- in torirs_server_scripts.c, which owns run_or_park ---------------- */

struct ToriRSServerPlayer;

/**
 * Run a held state on, as the tick's own resume would: `owner` bound as the
 * active player (NULL for none), its npc re-resolved from its slot, and the
 * result parked by run_or_park -- held again if it halts again. The caller
 * has already armed the step or cleared it (SSVM_DebugResume).
 */
void
ToriRSServer_ScriptsDebugRun(
    struct ToriRSServer* srv,
    struct SSVM_State* state,
    struct ToriRSServerPlayer* owner);

/**
 * Start the script named `name` ("[opnpc1,hans]") for the debugger:
 * `player` as the active player (may be NULL) and npc `npc_slot` (-1 for
 * none) as the active npc. With `stop_on_entry` it halts before its first
 * statement; without, it runs until a breakpoint or its end. Returns 1 when
 * it started.
 */
int
ToriRSServer_ScriptsDebugStart(
    struct ToriRSServer* srv,
    const char* name,
    struct ToriRSServerPlayer* player,
    int npc_slot,
    int stop_on_entry);

#endif
