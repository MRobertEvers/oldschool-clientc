#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_CONTROL_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_CONTROL_H

/*
 * The game server's control link, and the live reload it carries.
 *
 * docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 4 is the wire; docs/MAPED_DESIGN.html
 * #run is the behaviour. An editor (torirsmaped's LiveLink) connects to the
 * GAME port and says 0xED as its first byte -- 'G' is a WebSocket upgrade, 15
 * is JS5, the login opcodes are the game -- and from then on speaks frames
 * `[u32 type][u32 length][payload]`, little-endian, strings `u32 len, bytes`,
 * the same framing as ToriRSMapEd.
 *
 * Who may: behind the sign-in gate (TORIRSSERVER_GATE=1 / --gate) CTL_HELLO
 * must carry a ticket website_gate.c minted (ToriRSServer_GateTicketCheck) for a
 * STAFF login (ToriRSServer_AuthLoginIsStaff); with no
 * gate only a loopback peer is accepted, at the first byte. Nothing but
 * CTL_HELLO is answered before a HELLO was accepted.
 *
 * When: every request is read and answered at the world's tick boundary
 * (ToriRSServer_ControlTick, the first thing ToriRSServer_WorldTick does), so a
 * RELOAD has been applied by the time CTL_FACT_RELOAD_DONE is written and no
 * script is mid-instruction while tables are swapped.
 *
 * The reload itself (ToriRSServer_Reload) is callable without a socket: the
 * tests drive it directly.
 */

#include <stddef.h>
#include <stdint.h>

struct ToriRSServer;
struct ToriRSServerPlayer;
struct RSCache_ServerPack;

#define TORIRSSERVER_CTL_FIRST_BYTE 0xED
/* The newest control version this server speaks, and the oldest it still
 * takes. CTL_HELLO's answer echoes the version the editor asked for, so an
 * editor of either version reads every frame as it was written:
 *   1  CTL_RELOAD re-reads the folders the world runs from.
 *   2  CTL_RELOAD ends in `string server_cache_dir, string client_cache_dir`:
 *      the pair to switch to (both empty: the running pair's folders, as 1).
 *      A version-1 server refuses a version-2 HELLO, so a new editor never
 *      has its folders ignored by an old server.
 *   3  The debugger's frames (docs/SCRIPT_DEBUGGER.md §10): the server asks
 *      the editor for a scripts-only Submit when a debugger launches
 *      (CTL_FACT_REPACK_REQ, answered by CTL_REPACK_DONE), tells it the debug
 *      state (CTL_FACT_DEBUG_STATE), and takes CTL_DEBUG_REQ and
 *      CTL_APPLY_PENDING. A server asks only an editor whose HELLO said 3,
 *      so an older editor is never left owing an answer it cannot give. */
#define TORIRSSERVER_CTL_VERSION 3
#define TORIRSSERVER_CTL_VERSION_MIN 1

enum ToriRSServerCtlFrame
{
    TORIRSSERVER_CTL_HELLO = 1,
    TORIRSSERVER_CTL_STATUS = 2,
    TORIRSSERVER_CTL_RELOAD = 3,
    TORIRSSERVER_CTL_CHEAT = 4,
    TORIRSSERVER_CTL_SUBSCRIBE = 5,
    TORIRSSERVER_CTL_BYE = 6,
    /** Who is on: answered by CTL_FACT_PLAYERS. */
    TORIRSSERVER_CTL_PLAYERS = 7,
    /** `string player`: log that player out as the server's LOGOUT does
     *  (the client closes; the teardown saves them); asked again for the
     *  same login 10+ ticks later, the session is ended outright.
     *  CTL_FACT_LINE, then CTL_FACT_STATUS. */
    TORIRSSERVER_CTL_LOGOUT = 8,
    /** `string player`: write the logged-in player as a save, now, to
     *  `<saves>/snapshots/<account>.ini` (the checkpoint serialiser: every
     *  non-zero varp); CTL_FACT_LINE "snapshot: <path>", then
     *  CTL_FACT_STATUS. The live state, for the account site's editor. */
    TORIRSSERVER_CTL_SNAPSHOT = 9,
    /** `string message`: the controlled restart (torirsmaped's Restart world,
     *  and a Submit whose outcome is restart needed). The message goes to every
     *  player as a game message, then the server stops as a SIGTERM stops it:
     *  every player is logged out, which saves them, and the process exits.
     *  CTL_FACT_LINE "restart: ..." first. The editor then boots the session on
     *  the new build and its play client logs back in at its saved tile. */
    TORIRSSERVER_CTL_RESTART = 10,
    /** Version 3. `u32 action, i32 a, i32 b, i32 c`: what the game's Debug-
     *  rows do (net/torirs_control.h TORIRS_CONTROL_DEBUG_*), asked by the
     *  editor, with an npc named by its world slot and a player by its pid.
     *  CTL_FACT_LINE (what was done), then CTL_FACT_DEBUG_STATE. */
    TORIRSSERVER_CTL_DEBUG_REQ = 11,
    /** Version 3. `u32 scope (TORIRSSERVER_APPLY_*), i32 a, i32 b, i32 c`:
     *  apply map and spawn changes waiting on a halted zone NOW, under the
     *  halt (the design's Apply now). CTL_FACT_LINE, then CTL_FACT_DEBUG_STATE. */
    TORIRSSERVER_CTL_APPLY_PENDING = 12,
    /** Version 3, the answer to CTL_FACT_REPACK_REQ: `u32 request, u32
     *  outcome (torirsmaped's enum ToriRSMapEdSubmitOutcome), u32 generation
     *  (the pair the world runs now), string message, u32 rows, rows *
     *  string` (compile diagnostics `file:line: message`, or the unsubmitted
     *  inputs of a handed-back request). Unanswered. */
    TORIRSSERVER_CTL_REPACK_DONE = 13,

    TORIRSSERVER_CTL_FACT_HELLO = 129,
    TORIRSSERVER_CTL_FACT_STATUS = 130,
    TORIRSSERVER_CTL_FACT_LINE = 131,
    TORIRSSERVER_CTL_FACT_RELOAD_DONE = 132,
    TORIRSSERVER_CTL_FACT_VARS = 133,
    /**
     * u32 logins (every login this process took: the sum of the pool slots'
     * login generations), u32 active (players on now), u32 rows (at most
     * TORIRSSERVER_CTL_PLAYER_ROWS of them), rows * (string account_name,
     * string display_name, u32 slot, u32 login_generation, i32 x, i32 z,
     * i32 level). Sent once after an accepted CTL_HELLO -- which is how an
     * editor learns the server answers CTL_PLAYERS at all (an older server
     * closes the link on a frame it does not know; an older editor ignores a
     * fact it does not know) -- and then for every CTL_PLAYERS. A relog is a
     * new (slot, login_generation) pair.
     */
    TORIRSSERVER_CTL_FACT_PLAYERS = 134,
    /**
     * Version 3, sent when it changes while a debugger listener is open (and
     * once after HELLO): u32 clients (DAP clients attached), u32 generation
     * (the script table scripts start in), u32 retired (old tables a held or
     * parked frame still runs), u32 threads, threads * (u32 id, u32 flags
     * (TORIRSSERVER_DEBUG_THREAD_*), u32 generation, string name, string
     * file, u32 line, i32 x, i32 z, i32 level), u32 zones, zones * (i32 x,
     * i32 z, i32 level of the zone's south-west tile), u32 waiting, waiting *
     * (string what, i32 x, i32 z, i32 level, u32 age_ticks). Lists are cut at
     * TORIRSSERVER_CTL_DEBUG_ROWS; the counts stay whole.
     */
    TORIRSSERVER_CTL_FACT_DEBUG_STATE = 135,
    /**
     * Version 3: a debugger launched or attached and asks for its scripts to
     * be brought up to date (docs/SCRIPT_DEBUGGER.md §10). `u32 request, u32
     * scope (0 everything, 1 scripts only), string why`. The editor queues a
     * Submit with origin debugger and answers CTL_REPACK_DONE when it ends.
     */
    TORIRSSERVER_CTL_FACT_REPACK_REQ = 136,
};

/** CTL_DEBUG_REQ's action beyond the game rows': toggle a Debug break on a
 *  scope (docs/SCRIPT_DEBUGGER.md §3.1: `npc:hans`, `loc:3222,3218,0`,
 *  `zone:3222,3218,0`), named in a `string scope` after the three ints --
 *  the editor's Debug this names the selection by record and tile, not by a
 *  live slot it cannot know. */
#define TORIRSSERVER_CTL_DEBUG_BREAK_SCOPE 256

/** CTL_FACT_DEBUG_STATE rows of each list. */
#define TORIRSSERVER_CTL_DEBUG_ROWS 64

/** CTL_FACT_DEBUG_STATE thread flags. */
#define TORIRSSERVER_DEBUG_THREAD_PARKED 1u
#define TORIRSSERVER_DEBUG_THREAD_OLD_GENERATION 2u
#define TORIRSSERVER_DEBUG_THREAD_SUBJECT_REMOVED 4u
#define TORIRSSERVER_DEBUG_THREAD_PAUSE 8u

/** CTL_APPLY_PENDING scopes. */
enum
{
    /** Every waiting change. */
    TORIRSSERVER_APPLY_ALL = 0,
    /** Those aimed at the zone holding tile (a, b, level c). */
    TORIRSSERVER_APPLY_ZONE = 1,
    /** Those of map square (a, b). */
    TORIRSSERVER_APPLY_SQUARE = 2,
};

/**
 * Ask the attached editor for a Submit on a debugger's behalf
 * (CTL_FACT_REPACK_REQ). Returns the request's number (> 0), or 0 when no
 * editor that speaks version 3 is attached: the debugger then runs on the
 * scripts as built and says so.
 */
uint32_t
ToriRSServer_ControlRepackAsk(
    int everything,
    const char* why);

/** 1 while the link a repack was asked on is still open (an answer may come). */
int
ToriRSServer_ControlRepackPending(uint32_t request);

/** Rows CTL_FACT_PLAYERS lists; `active` still counts everyone. */
#define TORIRSSERVER_CTL_PLAYER_ROWS 256

/* CTL_FACT_RELOAD_DONE.status */
enum ToriRSServerReloadStatus
{
    /** Everything asked for was applied. */
    TORIRSSERVER_RELOAD_OK = 0,
    /** Applied what can be taken live; `restart` names what cannot. */
    TORIRSSERVER_RELOAD_RESTART_NEEDED = 1,
    /** A part that was asked for failed (a pack that does not load); what
     *  failed was not applied, and `lines` says why. */
    TORIRSSERVER_RELOAD_FAILED = 2,
};

/** One frame's payload cap: a RELOAD of a whole client pack's archive list
 *  fits many times over. */
#define TORIRSSERVER_CTL_FRAME_MAX (4 * 1024 * 1024)

#define TORIRSSERVER_RELOAD_GROUPS_MAX 8192
#define TORIRSSERVER_RELOAD_SQUARES_MAX 1024
#define TORIRSSERVER_RELOAD_SPAWNS_MAX 256
#define TORIRSSERVER_RELOAD_PATH_MAX 1024
#define TORIRSSERVER_RELOAD_LINES_MAX 64
#define TORIRSSERVER_RELOAD_LINE_MAX 256
#define TORIRSSERVER_RELOAD_RESTART_MAX 32

/**
 * CTL_RELOAD, decoded. `script_dir` empty: scripts unchanged; otherwise the
 * wire's script_manifest_path -- the pack's `pack.manifest`, whose directory
 * is the pack (a directory is taken as the pack itself). `groups` are
 * (index, archive) pairs of the CLIENT cache the build rewrote -- the server
 * pack's own archives are named by index 255 rows (`index ==
 * TORIRSSERVER_RELOAD_SERVPACK_INDEX`, archive = the server pack group) -- and
 * are forwarded to every client as CACHE_INVALIDATE. Heap-only: it is ~0.4 MB.
 */
#define TORIRSSERVER_RELOAD_SERVPACK_INDEX 255

struct ToriRSServerReloadRequest
{
    char script_dir[TORIRSSERVER_RELOAD_PATH_MAX];
    int group_count;
    struct
    {
        int index;
        int archive;
    } groups[TORIRSSERVER_RELOAD_GROUPS_MAX];
    int square_count;
    struct
    {
        int map_x;
        int map_z;
    } squares[TORIRSSERVER_RELOAD_SQUARES_MAX];
    int spawn_count;
    char spawn_files[TORIRSSERVER_RELOAD_SPAWNS_MAX][TORIRSSERVER_RELOAD_PATH_MAX];
    /** Control version 2: the server cache and the client cache to switch to
     *  (an editor builds each pair into a folder of its own). Both empty: the
     *  running pair's folders, re-read in place. A server that did not boot
     *  from a server cache refuses a named folder. */
    char server_cache_dir[TORIRSSERVER_RELOAD_PATH_MAX];
    char client_cache_dir[TORIRSSERVER_RELOAD_PATH_MAX];
};

struct ToriRSServerReloadResult
{
    enum ToriRSServerReloadStatus status;
    int scripts_swapped;
    int groups_replaced;
    int squares_reloaded;
    int spawns_changed;
    /** Players sent a CACHE_INVALIDATE. */
    int clients_invalidated;
    int restart_count;
    char restart[TORIRSSERVER_RELOAD_RESTART_MAX][TORIRSSERVER_RELOAD_LINE_MAX];
    int line_count;
    char lines[TORIRSSERVER_RELOAD_LINES_MAX][TORIRSSERVER_RELOAD_LINE_MAX];
};

/**
 * Apply a reload NOW. Call only at a tick boundary (ToriRSServer_ControlTick
 * does; a test between ticks may). In order, as the contract has it: scripts
 * (shadow, then swap), server-pack config groups, map squares (re-read, then
 * a REBUILD for every player whose window covers one), the edited spawn
 * files, and last the client cache's archive list sent to every logged-in
 * client as CACHE_INVALIDATE.
 */
void
ToriRSServer_Reload(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    struct ToriRSServerReloadResult* result);

/** A line for the reload's answer (also printed). */
void
ToriRSServer_ReloadLine(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...);

/** A part that cannot be taken live: the restart-needed list. */
void
ToriRSServer_ReloadRestart(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...);

/* ------------------------------------------------------------------ */
/* The link                                                            */
/* ------------------------------------------------------------------ */

/**
 * A connection whose first byte was 0xED. Called from the connection layer's
 * first-byte select (ToriRSServer_ConnOpenStep), which then lets its own copy
 * go: the link keeps a duplicate of the descriptor and owns it from here on.
 * `gated`: the server is behind the sign-in gate, and CTL_HELLO must carry a
 * ticket. Without the gate a peer that is not loopback is refused here.
 * Returns 1 when adopted.
 */
int
ToriRSServer_ControlAdopt(
    int fd,
    int gated);

/**
 * Read, apply and answer every control request that arrived, then retire
 * script tables nothing runs on any more. The world tick's first step. A
 * world with no control connection pays one branch.
 */
void
ToriRSServer_ControlTick(struct ToriRSServer* srv);

/**
 * Between two ticks (the host's loop pass): what the control links sent is
 * read and answered now, and a reload prepared since applies now, rather than
 * at the next tick -- a world's tick is 600 ms, and a Submit waited up to
 * that twice (for its CTL_RELOAD to be read, then for the prepared reload to
 * be applied). Between ticks is a tick boundary: nothing runs a phase. What
 * the apply sends (CACHE_INVALIDATE) goes out with the host's next flush; the
 * REBUILD it owes, with the next tick, after it. A world with no control link
 * pays one branch.
 */
void
ToriRSServer_ControlBetweenTicks(struct ToriRSServer* srv);

/** How long the host may wait before its next pass at most, in ms, while
 *  control links are open (a request is read within it), shorter while a
 *  reload prepares; -1 when no link is open (wait for the tick). */
int
ToriRSServer_ControlWaitMs(void);

/**
 * A loopback listener that takes ONLY the control link, for a process with no
 * game port of its own (torirsserver --scriptrun --control-port). Open
 * returns the listening descriptor, or -1 (the reason printed). Pump accepts
 * what waits and adopts every connection whose first byte is 0xED
 * (ToriRSServer_ControlAdopt, loopback, no gate); call it before each world
 * tick, whose first step pumps the adopted links. Close closes the listener
 * and every connection still waiting for its first byte. Not supported on
 * win32 or the browser (Open answers -1).
 */
int
ToriRSServer_ControlListenOpen(int port);

void
ToriRSServer_ControlListenPump(int listen_fd);

void
ToriRSServer_ControlListenClose(int listen_fd);

/** How CTL_RESTART stops this process (torirs_server_main.c sets the host's
 *  shutdown request). Unset, CTL_RESTART answers that it cannot. */
void
ToriRSServer_ControlSetStop(void (*stop)(void));

/** Close every control connection (shutdown, tests). */
void
ToriRSServer_ControlCloseAll(void);

/** Open control connections (tests). */
int
ToriRSServer_ControlCount(void);

/* ------------------------------------------------------------------ */
/* Reload parts, one per owning file                                   */
/* ------------------------------------------------------------------ */

/* torirs_server_scripts.c */

/**
 * Load the pack at `dir` into a shadow table and swap it in, keeping the
 * running table alive while any parked or queued instance still runs on it.
 * Refused (the running table untouched, `why` filled) when the pack does not
 * load, uses opcodes this binary lacks, binds npc_del to queue 1, or was
 * renumbered. `out_changed`: scripts whose code differs, plus added and
 * retired ids. Returns 1 when swapped.
 */
int
ToriRSServer_ScriptsReload(
    struct ToriRSServer* srv,
    const char* dir,
    int* out_changed,
    char* why,
    size_t why_cap);

struct SSVM_Provider;
struct ToriRSServerCache;

/**
 * The server-cache reload's script half, in two steps so nothing is swapped
 * before every other part of the reload has been checked. Prepare loads the
 * rebuilt cache's scripts into a shadow table (from `cache`'s open disk) and
 * runs ToriRSServer_ScriptsReload's checks against the running table
 * (opcodes, the reserved queue, renumbering) and its per-script diff;
 * `*out_shadow` is NULL when nothing changed or no table runs yet. 1, or 0
 * with `why` (nothing is touched).
 */
int
ToriRSServer_ScriptsReloadPrepare(
    struct ToriRSServer* srv,
    const struct ToriRSServerCache* cache,
    struct SSVM_Provider** out_shadow,
    int* out_changed,
    char* why,
    size_t why_cap);

/** The same from a delta's script list (`ids` ascending, `removed[i]` 1 for
 *  a deleted script): only those are read from `cache`; the rest of the
 *  shadow is the running table's (ToriRSServer_ServCacheScriptsLoadDelta). */
int
ToriRSServer_ScriptsReloadPrepareDelta(
    struct ToriRSServer* srv,
    const struct ToriRSServerCache* cache,
    const int32_t* ids,
    const char* removed,
    int count,
    struct SSVM_Provider** out_shadow,
    int* out_changed,
    char* why,
    size_t why_cap);

/** The same as ToriRSServer_ScriptsReloadCommit for a delta's shadow: the
 *  boot's reports (missing opcodes, script-id arguments) walk only the
 *  scripts `ids` lists. */
void
ToriRSServer_ScriptsReloadCommitDelta(
    struct ToriRSServer* srv,
    struct SSVM_Provider* shadow,
    int changed,
    const char* from,
    const int32_t* ids,
    int count);

/** Swap a prepared shadow in, at this tick boundary, the old table retired
 *  as ToriRSServer_ScriptsReload retires it. */
void
ToriRSServer_ScriptsReloadCommit(
    struct ToriRSServer* srv,
    struct SSVM_Provider* shadow,
    int changed,
    const char* from);

/** A prepared shadow the reload did not swap in. NULL is fine. */
void
ToriRSServer_ScriptsReloadDiscard(struct SSVM_Provider* shadow);

/** Free every retired table no holder runs on. Returns how many remain. */
int
ToriRSServer_ScriptsRetireSweep(struct ToriRSServer* srv);

/** Retired tables still alive for `srv` (tests). */
int
ToriRSServer_ScriptsRetiredCount(const struct ToriRSServer* srv);

/** The running pack's stamp for CTL_FACT_STATUS: "" when none is loaded. */
void
ToriRSServer_ScriptsStampText(
    const struct ToriRSServer* srv,
    char* out,
    size_t cap);

/* torirs_server_servpack.c */

/**
 * Re-load one config kind's table from an open server pack. Returns 1 when
 * replaced, 0 when that kind cannot be replaced live (its records are copied
 * into, or pointed at by, state the world holds), -1 when the pack refused it
 * (the running table is kept). `why` says which, or carries a note on a 1.
 */
typedef int (*ToriRSServerServPackKindReload)(
    void* context,
    struct RSCache_ServerPack* pack,
    int config_kind,
    char* why,
    size_t why_size);

/**
 * The game server's answer (`context` is the ToriRSServer): seq, healthbar,
 * struct, loc, npc and obj are replaced; underlay, overlay and mapelement have
 * no server table and are taken as they are (a floor change owes every player a
 * REBUILD); the rest answer 0 with the reason
 * (torirs_server_control.c). Public for the tests, which hand it a pack of
 * their own.
 */
int
ToriRSServer_ReloadConfigKind(
    void* context,
    struct RSCache_ServerPack* pack,
    int config_kind,
    char* why,
    size_t why_size);

/**
 * Re-read the server pack at `pack_dir` (under its shared lock) for the
 * changed server-pack groups, and hand every config kind they hold to
 * `reload` once. One line per kind goes into `result` ("config: loc 2 of 2
 * group(s) replaced"); a group that names no config kind (a name table) is
 * added to `result`'s restart list, as is every kind `reload` answers 0 for.
 * `*out_refused` counts the kinds `reload` refused (-1). Returns the number of
 * groups whose kind was replaced, or -1 when the pack does not open.
 */
int
ToriRSServer_ServPackReloadGroups(
    const char* pack_dir,
    const int* groups,
    int group_count,
    ToriRSServerServPackKindReload reload,
    void* context,
    struct ToriRSServerReloadResult* result,
    int* out_refused);

/**
 * 1 when a reload replaces config kind `config_kind` live (seq, healthbar,
 * struct, loc, obj, npc, underlay, overlay, mapelement:
 * ToriRSServer_ReloadConfigKind); 0 with the reason a
 * restart is needed for any other.
 */
int
ToriRSServer_ReloadConfigKindLive(
    int config_kind,
    char* why,
    size_t why_size);

/* torirs_server_servcache_reload.c */

/**
 * ToriRSServer_Reload when the server booted from a server cache
 * (TORIRSSERVER_SERVER_CACHE): re-read the rebuilt pair whole, under its
 * locks, check it, and swap in what changed, all or nothing. The request's
 * rows are not read (the pair is the unit). docs/PACK_REVCONFIG.md, "Live
 * reload from the server cache".
 */
void
ToriRSServer_ServCacheReload(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    struct ToriRSServerReloadResult* result);

/**
 * The same reload with its steps 1-4 (locks, checks, diffs, the shadow script
 * table, the client diff) on a worker thread, the control link's way
 * (torirs_server_servcache_reload.c states the locking rule). Begin, at a tick
 * boundary, copies what the worker reads of the running world and starts it;
 * a refusal that needs no preparing is a job already done. One job at a
 * time: the caller queues the rest.
 */
struct ToriRSServerReloadJob;

struct ToriRSServerReloadJob*
ToriRSServer_ServCacheReloadBegin(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request);

/** Once a tick: 1 when the job is prepared and may be finished. Never waits. */
int
ToriRSServer_ServCacheReloadReady(struct ToriRSServerReloadJob* job);

/** At a tick boundary, once Ready: apply what was prepared (nothing after a
 *  refusal), fill `result` as ToriRSServer_ServCacheReload does, with a line
 *  giving the timings and ToriRSServer_ReloadTickLockWaits; frees the job. */
void
ToriRSServer_ServCacheReloadFinish(
    struct ToriRSServer* srv,
    struct ToriRSServerReloadJob* job,
    struct ToriRSServerReloadResult* result);

/** Shutdown: wait for the preparation if it still runs, apply nothing, free.
 *  NULL is fine. */
void
ToriRSServer_ServCacheReloadAbandon(struct ToriRSServerReloadJob* job);

/** How many times a thread other than a reload's worker waited on a reload's
 *  lock or preparation (the synchronous ToriRSServer_ServCacheReload counts
 *  one each; a shutdown that drains a preparing job one). 0 on a world whose
 *  reloads all came over the control link. */
long
ToriRSServer_ReloadTickLockWaits(void);

/** torirs_server_control.c: before the running script table and the content
 *  tables are freed (ToriRSServer_ScriptsFree): wait for a reload preparing
 *  against them, and drop the queued ones, none applied. */
void
ToriRSServer_ReloadDrain(void);

/** The pack's fingerprint as text, for CTL_FACT_STATUS. */
void
ToriRSServer_ServPackStampText(
    const char* pack_dir,
    char* out,
    size_t cap);

/* torirs_server_world.c */

/**
 * Re-read map squares from the cache (ToriRSServer_SceneReloadSquares) and owe
 * a REBUILD to every player whose scene window covers one of them; a player
 * in an instance gets REBUILD_REGION with reload=1. Returns squares reloaded.
 */
int
ToriRSServer_WorldReloadSquares(
    struct ToriRSServer* srv,
    const int* map_x,
    const int* map_z,
    int count);

/**
 * The loc records were replaced (ToriRSServer_ContentReloadLocs): owe every
 * logged-in player one REBUILD, through the same barrier a square reload uses,
 * so a client re-places its scenery and re-reads each placed loc's record --
 * its menu ops, name and footprint come from the record at placement, and the
 * CACHE_INVALIDATE sent before the REBUILD has dropped its copies. Returns the
 * players owed.
 */
int
ToriRSServer_WorldReloadOweRebuild(struct ToriRSServer* srv);

/**
 * Spawn files changed: re-read them (`files` relative to `content_dir`, as the
 * world's spawn.packsources spells them, or absolute under it), diff the
 * roster, take the removed spawns out of the world and let the added ones
 * stand up through the ordinary roster sync. Returns spawns added plus
 * removed.
 */
int
ToriRSServer_WorldReloadSpawns(
    struct ToriRSServer* srv,
    const char* content_dir,
    const char* const* files,
    int file_count);

/**
 * The server-cache reload's spawn half: install `staged` (the rebuilt cache's
 * mapspawns index, checked by ToriRSServer_ContentSpawnsStage; consumed) as
 * the spawn tables and diff the roster and the ground spawns against the old
 * ones exactly as ToriRSServer_WorldReloadSpawns does. Returns spawns added
 * plus removed.
 */
struct ToriRSServerSpawnsStaged;

int
ToriRSServer_WorldReloadSpawnsStaged(
    struct ToriRSServer* srv,
    struct ToriRSServerSpawnsStaged* staged);

/**
 * The squares a server-cache reload found changed in the client cache, with
 * the world's cache handle already the rebuilt one (ToriRSServer_CacheAdopt):
 * ToriRSServer_WorldReloadSquares without opening the cache again.
 */
int
ToriRSServer_WorldReloadSquaresHeld(
    struct ToriRSServer* srv,
    const int* map_x,
    const int* map_z,
    int count);

/**
 * Frozen zones (the design's "Hot reload while zones are halted"): the
 * squares among these that have a halted zone wait in the world's waiting
 * set; the rest reload now (ToriRSServer_WorldReloadSquaresHeld). The spawn
 * reload does the same for spawn rows on halted tiles. Returns squares
 * reloaded now.
 */
int
ToriRSServer_WorldReloadSquaresOrWait(
    struct ToriRSServer* srv,
    const int* map_x,
    const int* map_z,
    int count);

/**
 * Apply waiting changes: `force` 0, those whose zones nobody holds any more
 * (the tick boundary's step, before any phase); `force` 1, those `scope`
 * names (TORIRSSERVER_APPLY_*: all, the zone of tile a,b,level c, or square
 * a,b) under the halt -- Apply now. Returns how many applied.
 */
int
ToriRSServer_WorldWaitingApply(
    struct ToriRSServer* srv,
    int scope,
    int a,
    int b,
    int c,
    int force);

/** Changes waiting on halted zones now. */
int
ToriRSServer_WorldWaitingCount(void);

/** Waiting change `index`: what it is in words, its tile (a square's
 *  south-west corner) and its age in ticks. 0 past the end. */
int
ToriRSServer_WorldWaitingRow(
    const struct ToriRSServer* srv,
    int index,
    char* what,
    size_t what_cap,
    int* out_x,
    int* out_z,
    int* out_level,
    int* out_age);

/**
 * 1 once, and cleared, when `player`'s next REBUILD_REGION should say
 * reload=1 (a reloaded square is in its window). For the encoder.
 */
int
ToriRSServer_WorldTakeRebuildReload(struct ToriRSServerPlayer* player);

/* torirs_server_control.c */

/**
 * The control frame CACHE_INVALIDATE (net/torirs_control.h) to `player`:
 * forget `count` archives of cache index `index`, as many frames as the list
 * needs. Returns 0 when the player cannot be sent control frames (a stock
 * client, or a revision without pSmart1Or2 opcodes): it sees the change at its
 * next login, as an old client would.
 */
int
ToriRSServer_SendCacheInvalidate(
    struct ToriRSServerPlayer* player,
    int index,
    const int* archives,
    int count);

/* torirs_server_content.c */

/**
 * Re-read `files` (paths relative to `content_dir`, as the world's
 * spawn.packsources spells them, or absolute under it) into the spawn tables:
 * their old rows and suppression rows are dropped and the files parsed again
 * where they still exist; suppressions are then re-applied over the merged
 * rows. Every file alike, the generated world files too. Refused whole (0, nothing read)
 * while the tables are a server cache's mapspawns index
 * (ToriRSServer_ContentLoadSpawnsFromCache): those reload from the rebuilt
 * cache (ToriRSServer_WorldReloadSpawnsStaged). Returns 1 when the tables were
 * rebuilt. Call ToriRSServer_ContentNpcSpawns / ObjSpawns again after: the
 * arrays move.
 */
int
ToriRSServer_ContentReloadSpawnFiles(
    const char* content_dir,
    const char* const* files,
    int file_count);

struct ToriRSServerCache;

/**
 * The server-cache reload's check of a rebuilt cache's mapspawns index: it
 * decodes. Returns the decoded index, ready for
 * ToriRSServer_WorldReloadSpawnsStaged, or NULL after a report into `why`;
 * the running tables are not touched either way.
 */
struct ToriRSServerSpawnsStaged*
ToriRSServer_ContentSpawnsStage(
    struct ToriRSServerCache* cache,
    char* why,
    size_t why_cap);

/** Replace the spawn tables with `staged` (consumed). */
void
ToriRSServer_ContentSpawnsInstall(struct ToriRSServerSpawnsStaged* staged);

/** A staged index the reload did not install. NULL is fine. */
void
ToriRSServer_ContentSpawnsStagedFree(struct ToriRSServerSpawnsStaged* staged);

/**
 * The check ToriRSServer_ContentReload{Locs,Npcs,Objs} run before they touch
 * anything, on its own: 1 when `config_kind` (loc, npc or obj) in `pack`
 * would be taken, 0 with `why` when the reload would refuse it. The
 * server-cache reload runs it for every changed kind before it applies any.
 */
int
ToriRSServer_ContentReloadCheck(
    struct RSCache_ServerPack* pack,
    int config_kind,
    char* why,
    size_t why_size);

#endif
