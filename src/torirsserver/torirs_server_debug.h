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

#include <stddef.h>
#include <stdint.h>

struct ToriRSServer;
struct ToriRSServerDebug;
struct ToriRSServerNpc;
struct ToriRSServerPlayer;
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

/*
 * Clocks in a halted zone (docs/SCRIPT_DEBUGGER.md §4.4).
 *
 * Most of the world's waits are absolute deadlines ("swing again at tick
 * 1203"). A zone halted for 300 ticks would otherwise wake with every one of
 * them overdue: every timer firing on the first tick back, every drop gone,
 * every npc swinging at once. So each tick a thing is held, the tick calls
 * one of these on it, and each deadline still ahead of it (>= now) moves one
 * tick later. A deadline already behind is a sentinel or spent, and is left.
 *
 * Countdowns (queues, `frozen_ticks`, loc reverts) need nothing: the phase
 * that would have counted them down did not run.
 */
void
ToriRSServer_DebugFreezeClock(
    const struct ToriRSServer* srv,
    int* deadline);

/** Every pending deadline on one npc the tick skipped. */
void
ToriRSServer_DebugFreezeNpc(
    const struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc);

/** Every pending deadline on one player the tick skipped, timers included. */
void
ToriRSServer_DebugFreezePlayer(
    const struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/*
 * Hits aimed into a halted zone from outside it (a queued swing that was in
 * flight when the zone stopped, a poison tick, a script's npc_damage on an
 * npc it found earlier) wait, and land on the first tick the target is no
 * longer halted. Each returns 1 when it kept the hit: the caller then does
 * nothing more with it. A hit the debugger itself drives lands now.
 */
int
ToriRSServer_DebugDeferNpcHit(
    struct ToriRSServer* srv,
    int slot,
    int type,
    int amount);
/** `victim` is the player the hit is for (the combat code's active player),
 *  `dealer_slot` as ToriRSServer_CombatHitPlayerFrom's. */
int
ToriRSServer_DebugDeferPlayerHit(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* victim,
    int type,
    int amount,
    int dealer_slot);
/** Land the waiting hits whose targets have resumed. Once a tick. */
void
ToriRSServer_DebugDeliverHits(struct ToriRSServer* srv);

/**
 * A client connection has just taken player slot `pid`: a login, or a
 * reconnect to a player still in the world. Forgets what the last client
 * there was told (TORIRS_CONTROL_DEBUG_STATE), so this one is told afresh
 * even when nothing halted has changed. The caller tests `srv->debug`.
 */
void
ToriRSServer_DebugPlayerConnected(
    struct ToriRSServer* srv,
    int pid);

/**
 * A TORIRS_CONTROL_DEBUG_REQ from a client (net/torirs_control.h): one of the
 * game's "Debug-" menu rows. Refused with a game message unless the player
 * may (ToriRSServer_PlayerMayCheat) and a debugger is open; else queued and
 * applied by the next ToriRSServer_DebugPump, between ticks.
 */
void
ToriRSServer_DebugGameRequest(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len);

/**
 * Listen for DAP clients on 127.0.0.1:`port` (up to four at once, each with
 * its own breakpoints) and attach to the script VM. The scripts must be
 * loaded (srv->script_env). With a `token` (NULL or "" for none) each client
 * must give it in `attach` before anything else is answered, and a wrong one
 * is answered and disconnected. Returns 1 on
 * success; 0 when the port cannot be bound (the server runs on,
 * undebuggable, and says why).
 */
int
ToriRSServer_DebugOpen(
    struct ToriRSServer* srv,
    int port,
    const char* token);

/** Releases every held thread (they run on), detaches from the VM and closes
 *  the sockets. NULL-debugger ok. */
void
ToriRSServer_DebugClose(struct ToriRSServer* srv);

/** Accept, read and answer requests, write events. Call between ticks. */
void
ToriRSServer_DebugPump(struct ToriRSServer* srv);

/** 1 while any DAP client is connected: the host shortens its wait so a step
 *  answers in milliseconds rather than at the next tick. */
int
ToriRSServer_DebugClientConnected(const struct ToriRSServer* srv);

/**
 * The VM halted `state` (SSVM_DEBUG_HALTED). Make it a thread, hold the zones
 * its entities stand in, and tell every client. Returns 1 when held; 0 when the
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

/** The script table changed (a live reload; the previous table is still
 *  alive, retired): keep the previous table's breakpoints for the frames
 *  still running it, bind every client's breakpoints against the new
 *  scripts, and tell the clients (`breakpoint`, `invalidated`,
 *  `torirs/scriptsReloaded`; docs/SCRIPT_DEBUGGER.md section 3.1). */
void
ToriRSServer_DebugScriptsChanged(struct ToriRSServer* srv);

struct SSVM_Script;

/** The server is freeing the retired script table that starts at `base` (its
 *  retire sweep found no state on it): drop its breakpoint set. Safe with no
 *  debugger open. */
void
ToriRSServer_DebugTableFreed(
    struct ToriRSServer* srv,
    const struct SSVM_Script* base);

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

/** What a debugger run did, as the run request's response says it. */
enum ToriRSServerDebugRunOutcome
{
    /** Not started: no such script, or arguments it cannot take (`why`). */
    TORIRSSERVER_DEBUG_RUN_REFUSED = 0,
    /** Ran to its end. */
    TORIRSSERVER_DEBUG_RUN_FINISHED,
    /** Parked on its player or npc: a dialogue page, a delay, a count box. */
    TORIRSSERVER_DEBUG_RUN_WAITING,
    /** Held by the debugger: stopped on entry, or at a breakpoint. */
    TORIRSSERVER_DEBUG_RUN_HELD,
    /** Started and aborted (the error is on the server's console). */
    TORIRSSERVER_DEBUG_RUN_ABORTED,
    /** Suspended while another script already waited on the same player or
     * npc, and was dropped to keep that one slot (`why` names the other). */
    TORIRSSERVER_DEBUG_RUN_DROPPED,
};

/**
 * One debugger run: what the editor's Run and Debug links (and the Run
 * Trigger command) ask for. Every subject is optional; the script gets the
 * ones given, bound the way the engine binds them for a real trigger.
 */
struct ToriRSServerDebugStart
{
    /** "[opnpc1,hans]". */
    const char* name;
    /** The active player, or NULL. */
    struct ToriRSServerPlayer* player;
    /** The secondary player (`.`-ops: an `[opplayer]`'s target), or NULL. */
    struct ToriRSServerPlayer* player2;
    /** The active npc's slot, or -1. */
    int npc_slot;
    /** The active loc (ToriRSServer_ScriptZoneLocHandle), or NULL. */
    void* loc_handle;
    /** The active ground obj (ToriRSServer_WorldObjHandle), or 0. */
    intptr_t obj_handle;
    /** The script's own arguments, in declaration order per kind. */
    const int32_t* ints;
    int intc;
    const char* const* strs;
    int strc;
    /** Debug: halt before the first statement. */
    int stop_on_entry;
    /** Run: no breakpoint or step holds it (a runtime error does not either). */
    int run_only;
};

/**
 * Start `start->name` for the debugger. Returns what happened; on
 * TORIRSSERVER_DEBUG_RUN_REFUSED, `why` says why.
 */
enum ToriRSServerDebugRunOutcome
ToriRSServer_ScriptsDebugStart(
    struct ToriRSServer* srv,
    const struct ToriRSServerDebugStart* start,
    char* why,
    size_t why_size);

/* ---- what a held state still names (torirs_server_scripts.c) ---------- */

struct ToriRSServerSceneLoc;

/**
 * The npc slot a state names as `which` (SSVM_PRIMARY: `host_tag`;
 * SSVM_SECONDARY: its pointer), or -1 when none -- or when the state is
 * suspended and that slot now holds a different life of an npc than the one
 * it held (slot reused, or an npc respawned in place). The slot may be
 * inactive; the caller asks that. For thread names, holds and variables.
 */
int
ToriRSServer_ScriptStateNpcSlot(
    const struct ToriRSServer* srv,
    const struct SSVM_State* state,
    int which);

/** The logged-in player a state names as `which`, or NULL: none, logged
 *  out, or (suspended) the pid now belongs to another login. */
struct ToriRSServerPlayer*
ToriRSServer_ScriptStatePlayer(
    struct ToriRSServer* srv,
    const struct SSVM_State* state,
    int which);

/** The live loc a state names as `which`, or NULL. A suspended state's loc
 *  is looked up by tile, level, shape and type, never by a scene slot, so a
 *  square rebuilt under it answers the same loc or none. */
struct ToriRSServerSceneLoc*
ToriRSServer_ScriptStateLoc(
    struct ToriRSServer* srv,
    const struct SSVM_State* state,
    int which);

/**
 * Why a held thread can no longer run, or NULL: "subject removed: npc #12
 * (type 3105) was removed" when the entity it works on was freed under the
 * halt. Such a thread keeps its stack and variables; a step must be refused,
 * and Continue ends it with that reason (SSVM_DebugState.subject_removed).
 */
const char*
ToriRSServer_ScriptsSubjectRemoved(const struct SSVM_State* state);

/* ---- in torirs_server_debug.c: cleanup that needs no DAP client --------- */

/** `state`, a held thread, lost its subject: say so in the Debug Console and
 *  have every client refresh its threads. The caller marked the state. */
void
ToriRSServer_DebugSubjectRemoved(
    struct ToriRSServer* srv,
    struct SSVM_State* state);

/**
 * `player` is logging out (ToriRSServer_WorldRemovePlayer): release every
 * thread held for that login -- its owner, or its primary player -- whether
 * or not a DAP client is attached. An in-game Debug-break holds threads with
 * no VS Code at all, and the next login on the same pid must not inherit one.
 * The caller tests `srv->debug`.
 */
void
ToriRSServer_DebugPlayerGone(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player);

/* ---- the editor's side of the debugger (docs/SCRIPT_DEBUGGER.md §10) ----- */

/** What a repack the debugger asked for came to: torirsmaped's
 *  ToriRSMapEdSubmitOutcome values, and LOST for a link that closed first. */
enum ToriRSServerRepackOutcome
{
    TORIRSSERVER_REPACK_LIVE = 1,
    TORIRSSERVER_REPACK_RESTART_NEEDED = 2,
    TORIRSSERVER_REPACK_FAILED = 3,
    TORIRSSERVER_REPACK_NO_CHANGE = 4,
    TORIRSSERVER_REPACK_HANDED_BACK = 5,
    TORIRSSERVER_REPACK_RESTARTED = 6,
    TORIRSSERVER_REPACK_CANCELLED = 7,
    TORIRSSERVER_REPACK_LOST = 100,
};

/**
 * The editor answered repack `request` (CTL_REPACK_DONE), or its link closed
 * (LOST): the `launch` / `attach` that asked is answered now. `rows` are
 * `file:line: message` diagnostics or unsubmitted inputs. A request nobody
 * waits for any more (the client left) is dropped.
 */
void
ToriRSServer_DebugRepackDone(
    struct ToriRSServer* srv,
    uint32_t request,
    uint32_t outcome,
    uint32_t generation,
    const char* message,
    const char* const* rows,
    int row_count);

/** One held or parked thread, as the editor is told of it. */
struct ToriRSServerDebugThreadRow
{
    uint32_t id;
    uint32_t flags; /* TORIRSSERVER_DEBUG_THREAD_* */
    uint32_t generation;
    char name[160];
    char file[256];
    int line;
    int x, z, level;
};

/** The debug state for CTL_FACT_DEBUG_STATE. */
struct ToriRSServerDebugSummary
{
    int clients;
    uint32_t generation;
    int retired;
    int thread_count;
    struct ToriRSServerDebugThreadRow threads[64];
    int zone_count;
    int zones[64][3];
};

/**
 * Fill `out` (zeroed first) with the debug state; 0 when no debugger listens.
 * Also returns a signature of it in `*out_signature`, so the caller sends it
 * only when it changed.
 */
int
ToriRSServer_DebugSummarize(
    struct ToriRSServer* srv,
    struct ToriRSServerDebugSummary* out,
    uint32_t* out_signature);

/**
 * The editor's CTL_DEBUG_REQ: the game rows' actions (TORIRS_CONTROL_DEBUG_*)
 * with an npc by its world slot and a player by its pid, or
 * TORIRSSERVER_CTL_DEBUG_BREAK_SCOPE with `scope` (else ""). The sentence
 * that says what was done goes in `reply`. 0 when it was refused.
 */
int
ToriRSServer_DebugEditorRequest(
    struct ToriRSServer* srv,
    int action,
    int a,
    int b,
    int c,
    const char* scope,
    char* reply,
    size_t reply_cap);

#endif
