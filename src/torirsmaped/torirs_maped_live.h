#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_LIVE_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_LIVE_H

/*
 * The live link: the editor server's connection to a GAME server, and RUN's
 * last step (docs/MAPED_DESIGN.html #run; MAPED_IMPLEMENTATION.md sections 3
 * and 4, owner live-editor).
 *
 * The editor server attaches to one game server at a time, two ways:
 *
 *   launch  it starts the session's torirsserver, js5_server and io_server
 *           (struct ToriRSMapEdSessionSetup, torirs_maped_build.h) itself and owns
 *           their lifetime: LIVE_DETACH or the server's Close stops them.
 *   attach  it dials a running server by address ("host:port").
 *
 * Either way it speaks the game server's CONTROL protocol on the game port:
 * one 0xED byte selects the link, then frames `[u32 type][u32 length]
 * [payload]`, little-endian, strings `u32 len, bytes` (brief section 4):
 *
 *   CTL_HELLO 1       u32 version=2, string ticket  -> CTL_FACT_HELLO 129
 *                                                      u32 version, u32 ok,
 *                                                      string server_name,
 *                                                      u32 players
 *   CTL_STATUS 2                                    -> CTL_FACT_STATUS 130
 *                                                      u32 players, u32 tick,
 *                                                      string script_stamp,
 *                                                      string servpack_stamp,
 *                                                      u32 stale_count, rows
 *   CTL_RELOAD 3      string script_manifest_path,  -> CTL_FACT_LINE 131 (0+),
 *                     u32 n, n * (u32 index, u32 archive),   CTL_FACT_RELOAD_DONE 132
 *                     u32 m, m * (i32 map_x, i32 map_z),     u32 status, u32 scripts,
 *                     u32 k, k * string spawn_file,          u32 groups, u32 squares,
 *                     string server_cache_dir,               u32 spawns,
 *                     string client_cache_dir                u32 restart_count, rows
 *   CTL_CHEAT 4       string player, string line    -> CTL_FACT_LINE rows,
 *                                                      then CTL_FACT_STATUS
 *   CTL_SUBSCRIBE 5   string player, u32 n, n * varp -> CTL_FACT_VARS 133 on change
 *                                                      string player, u32 n,
 *                                                      n * (u32 varp, i32 value)
 *   CTL_BYE 6
 *   CTL_PLAYERS 7                                   -> CTL_FACT_PLAYERS 134
 *                                                      u32 logins, u32 active,
 *                                                      u32 rows, rows * (string
 *                                                      account, string display,
 *                                                      u32 slot, u32 generation,
 *                                                      i32 x, i32 z, i32 level)
 *
 * The server sends one CTL_FACT_PLAYERS right after an accepted HELLO; only
 * then does the editor send CTL_PLAYERS (with each CTL_STATUS, every second
 * while the play client is logging in), because a server older than the frame
 * closes the link on it. `logins` counts every login the process took (a relog
 * is a new (slot, generation) pair), which is how a test proves a RUN did not
 * relog the play client.
 *
 * RUN's reload names, from what this server saw and built since the last
 * successful reload: the session's script manifest (`<live_dir>/scripts/
 * pack.manifest`), the CLIENT-CACHE archives the client build wrote (the
 * clients' CACHE_INVALIDATE list), the squares saved, and the edited spawn
 * files saved (content-relative paths). A failed reload keeps them pending,
 * so the next RUN names them again. So does a world's reload that answered
 * RESTART_NEEDED (it applied nothing: RUN_DONE step RUN_STEP_RESTART), until
 * a launch of the session -- Restart world -- boots the server on that build:
 * at its HELLO what that build had leaves the pending lists.
 *
 * Control version 2 (the version-1 frames plus two strings at the end of
 * CTL_RELOAD): a WORLD's build writes every generation into folders of its
 * own (Windows cannot replace a cache a running server holds open), and the
 * reload names the folders to switch to; empty, the server re-reads the
 * folders it runs (a tree session). An editor session's generation is
 * `<live>/devstore/gen/<n>/{server,client}`, published by its build service
 * (src/devstore/devstore.h); a server over a bare tree with a --live-dir (the
 * web profiles' build/live/default, test-live-editor) builds
 * `<live>/pair/<n>/{server,client}` with make maped-world-pair. A
 * version-1 server refuses the version-2 HELLO -- the editor says "the game
 * server speaks control version 1" -- rather than reload the folder it
 * booted and ignore the one named.
 *
 * The generations of a world's session (jobs_pair_*, torirs_maped_build.c): in
 * an editor session the store numbers them (`<live>/devstore/current`, the
 * newest published) and prunes them itself; over a bare tree the editor
 * server keeps the last number it gave out in `<live>/pair/generations.ini`
 * with the newest that built, and deletes every other folder, a failed
 * build's included, once nothing holds it (retried while Windows says it is
 * in use). Either way a launch boots the newest that built and a reload that
 * applied makes the folder it named the running one. In a world's session no js5_server is
 * started: the game server's own JS5 store (on the game port) serves the
 * play client, so the client cache a client is served switches at the very
 * tick the world does, before the CACHE_INVALIDATE that tells it to ask.
 *
 * Editor frames (live-editor's requests 53..64 / facts 173..190):
 *
 *   LIVE_ATTACH    u32 mode (0 attach, 1 launch), string address ("host:port",
 *                  "" for launch), string ticket ("" when the server has no gate)
 *                  -> broadcast FACT_LIVE_STATUS (connecting, then attached
 *                     or failed)
 *   LIVE_DETACH    (empty) -> broadcast FACT_LIVE_STATUS (detached)
 *   LIVE_CHEAT     string player, string line
 *                  -> broadcast FACT_LIVE_LINE rows, then FACT_LIVE_STATUS
 *   LIVE_SUBSCRIBE string player, u32 n, n * u32 varp (n = 0 unsubscribes)
 *                  -> broadcast FACT_LIVE_VARS whenever a value changes
 *
 *   FACT_LIVE_STATUS  u32 state (enum ToriRSMapEdLiveState), u32 launched,
 *                     string address, string server_name, u32 players,
 *                     u32 tick, string script_stamp, string servpack_stamp,
 *                     u32 stale_count, stale_count * string, string message,
 *                     u32 run_step (enum ToriRSMapEdRunStep; IDLE when no RUN
 *                     is in flight), u32 pending_squares, u32 pending_spawns,
 *                     u32 pending_archives
 *   FACT_LIVE_LINE    string line
 *   FACT_LIVE_VARS    string player, u32 n, n * (u32 varp, i32 value)
 *
 *   LIVE_PLAY      u32 action (enum ToriRSMapEdPlayAction)
 *                  -> broadcast FACT_LIVE_PLAY (and FACT_LIVE_STATUS when it
 *                     launched the session)
 *
 *   FACT_LIVE_PLAY    u32 play_state (enum ToriRSMapEdPlayState), u32 browser,
 *                     string account, i32 pid, i32 exit_status, string message,
 *                     i32 x, i32 z, i32 level (-1 until seen), u32 starts,
 *                     string web_url ("" when the session serves no web page),
 *                     u32 players_known, u32 logins, u32 active,
 *                     u32 rows, rows * (string name, i32 x, i32 z, i32 level)
 *
 * A link that is not attached answers LIVE_CHEAT / LIVE_SUBSCRIBE with a
 * FACT_LIVE_STATUS whose message says so; a server with no link binding
 * (TORIRSMAPED_CAP_LIVE clear) answers every LIVE_* that way too.
 *
 * STATE_LIVE_FOCUS (40) is the followed player, shared across a Client so a
 * viewer can lock to them: values[0] name length (0 = nobody), values[1..4]
 * the name's bytes packed little-endian four to a value (16 bytes max),
 * values[5..7] absolute x, z, level (-1 while the link reports no position).
 *
 * BUILD NOTE: torirs_maped_live.c is compiled INTO torirs_maped.c, after
 * torirs_maped_build.c. Never link it on its own.
 */

#include "torirs_maped.h"
#include "torirs_maped_build.h"

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_REQ_LIVE_ATTACH = 55,
    TORIRSMAPED_REQ_LIVE_DETACH = 56,
    TORIRSMAPED_REQ_LIVE_CHEAT = 57,
    TORIRSMAPED_REQ_LIVE_SUBSCRIBE = 58,
    TORIRSMAPED_REQ_LIVE_PLAY = 59,
    /** Restart world: the controlled restart (below). u32 flags (0). */
    TORIRSMAPED_REQ_LIVE_RESTART = 62,
    /** The debugger from a window: `u32 what (0 a Debug- action, 1 Apply
     *  now), u32 action_or_scope, i32 a, i32 b, i32 c`, sent on as
     *  CTL_DEBUG_REQ / CTL_APPLY_PENDING; the server's sentence comes back as
     *  FACT_LIVE_LINE and the new state as FACT_LIVE_DEBUG. */
    TORIRSMAPED_REQ_LIVE_DEBUG = 63,

    TORIRSMAPED_FACT_LIVE_STATUS = 175,
    TORIRSMAPED_FACT_LIVE_LINE = 176,
    TORIRSMAPED_FACT_LIVE_VARS = 177,
    TORIRSMAPED_FACT_LIVE_PLAY = 179,
    /** The game server's CTL_FACT_DEBUG_STATE payload as it came (its layout
     *  is torirs_server_control.h's), to every window when it changes and to
     *  one that says HELLO: the Live panel's debugger line. */
    TORIRSMAPED_FACT_LIVE_DEBUG = 182,

    TORIRSMAPED_STATE_LIVE_FOCUS = 40,
};

/** STATE_LIVE_FOCUS's layout. */
enum
{
    TORIRSMAPED_LIVE_FOCUS_NAME_LEN = 0,
    TORIRSMAPED_LIVE_FOCUS_NAME = 1, /* 4 values */
    TORIRSMAPED_LIVE_FOCUS_X = 5,
    TORIRSMAPED_LIVE_FOCUS_Z = 6,
    TORIRSMAPED_LIVE_FOCUS_LEVEL = 7,
    TORIRSMAPED_LIVE_FOCUS_VALUES = 8,
    TORIRSMAPED_LIVE_FOCUS_NAME_MAX = 16,
};

_Static_assert(
    (int)TORIRSMAPED_LIVE_FOCUS_VALUES <= (int)TORIRSMAPED_STATE_VALUES_MAX,
    "the live focus is one state field");

/** Pack a player name (at most TORIRSMAPED_LIVE_FOCUS_NAME_MAX bytes; longer
 *  is cut) and a position into STATE_LIVE_FOCUS values. "" means nobody. */
void
ToriRSMapEd_LiveFocusPack(
    const char* name,
    int x,
    int z,
    int level,
    int32_t out[TORIRSMAPED_LIVE_FOCUS_VALUES]);

/** The name out of STATE_LIVE_FOCUS values; 0 when `count` is short or the
 *  length is out of range (a peer's bytes are data). */
int
ToriRSMapEd_LiveFocusName(
    const int32_t* values,
    int count,
    char* out,
    size_t out_size);

/** The game server's control protocol (brief section 4). */
enum
{
    TORIRSMAPED_CTL_SELECT_BYTE = 0xED,
    /* 2: CTL_RELOAD names the pair's folders (above). 3: the debugger's
     * frames below (docs/SCRIPT_DEBUGGER.md §10). */
    TORIRSMAPED_CTL_VERSION = 3,

    TORIRSMAPED_CTL_HELLO = 1,
    TORIRSMAPED_CTL_STATUS = 2,
    TORIRSMAPED_CTL_RELOAD = 3,
    TORIRSMAPED_CTL_CHEAT = 4,
    TORIRSMAPED_CTL_SUBSCRIBE = 5,
    TORIRSMAPED_CTL_BYE = 6,
    TORIRSMAPED_CTL_PLAYERS = 7,
    /* 8 CTL_LOGOUT, 9 CTL_SNAPSHOT: the account site's (torirs_server_control.h). */
    /** `string message`: say it to every player, save them all (the logout
     *  every stop runs) and exit: the controlled restart's first step. */
    TORIRSMAPED_CTL_RESTART = 10,
    /** Version 3 (torirs_server_control.h has each layout): a Debug- row's
     *  action from a window (pause or resume a zone or the world, a Debug
     *  break on an npc, player or loc); Apply now on waiting changes; and the
     *  answer to the server's CTL_FACT_REPACK_REQ. */
    TORIRSMAPED_CTL_DEBUG_REQ = 11,
    TORIRSMAPED_CTL_APPLY_PENDING = 12,
    TORIRSMAPED_CTL_REPACK_DONE = 13,
    /** CTL_DEBUG_REQ's scope break (Debug this): `string scope` follows. */
    TORIRSMAPED_CTL_DEBUG_BREAK_SCOPE = 256,

    TORIRSMAPED_CTL_FACT_HELLO = 129,
    TORIRSMAPED_CTL_FACT_STATUS = 130,
    TORIRSMAPED_CTL_FACT_LINE = 131,
    TORIRSMAPED_CTL_FACT_RELOAD_DONE = 132,
    TORIRSMAPED_CTL_FACT_VARS = 133,
    TORIRSMAPED_CTL_FACT_PLAYERS = 134,
    /** Version 3: the debug state (clients, generation, threads, halted
     *  zones, waiting changes), on change; and a debugger's launch asking
     *  for a Submit (`u32 request, u32 scope (0 everything, 1 scripts),
     *  string why`), which the editor queues with origin debugger and
     *  answers with CTL_REPACK_DONE (`u32 request, u32 outcome, u32
     *  generation, string message, u32 rows, rows * string`). */
    TORIRSMAPED_CTL_FACT_DEBUG_STATE = 135,
    TORIRSMAPED_CTL_FACT_REPACK_REQ = 136,
};

enum ToriRSMapEdLiveState
{
    TORIRSMAPED_LIVE_DETACHED = 0,
    /** Launched or dialled; waiting for the connection and CTL_FACT_HELLO. */
    TORIRSMAPED_LIVE_CONNECTING = 1,
    TORIRSMAPED_LIVE_ATTACHED = 2,
    /** The last attach failed or the link dropped; `message` says why. */
    TORIRSMAPED_LIVE_FAILED = 3,
};

const char*
ToriRSMapEd_LiveStateName(uint32_t state);

/** What LIVE_ATTACH asks for. */
struct ToriRSMapEdLiveTarget
{
    /** 1: start the session's servers and dial the game port on loopback. */
    int launch;
    char host[256];
    int port;
    /** A launch: the generation's server and client caches the game server
     *  boots (TORIRSSERVER_SERVER_CACHE, TORIRSSERVER_CACHE); a launch that
     *  names none is refused. */
    char server_cache[TORIRSMAPED_SETUP_PATH_MAX + 64];
    char client_cache[TORIRSMAPED_SETUP_PATH_MAX + 64];
};

/**
 * The seam under the link: a byte stream to one game server, opened by
 * launching or dialling. The server core speaks the protocol on top; the
 * binding only connects, carries bytes and stops what it started. Nothing
 * blocks.
 */
struct ToriRSMapEdLiveLink
{
    void* ctx;
    /** Begin: launch the session's servers (target->launch) or dial. OK, or why
     *  not (`why` filled). The connection comes up in `poll`. */
    enum EditorHost_Status (*open)(
        void* ctx,
        const struct ToriRSMapEdLiveTarget* target,
        char* why,
        size_t why_size);
    /** Advance the connection: 1 connected, 0 still coming up, -1 failed
     *  (`why` filled). */
    int (*poll)(void* ctx, char* why, size_t why_size);
    /** As ToriRSMapEdTransport: > 0 taken, 0 nothing yet, < 0 gone. */
    int (*recv)(void* ctx, uint8_t* dst, int max);
    /** len on success (buffering internally), -1 once dead. */
    int (*send)(void* ctx, const uint8_t* src, int len);
    /** Drop the connection and stop every process `open` launched. */
    void (*close)(void* ctx);
    /** Release ctx (after close). May be NULL for a host-owned binding. */
    void (*free_)(void* ctx);
};

/**
 * Bind (or clear) the live link; sets TORIRSMAPED_CAP_LIVE. Owned as the
 * BuildRunner is. Attaching needs no session; launching and RUN's reload do
 * (ToriRSMapEd_BindSetup).
 */
void
ToriRSMapEd_SetLiveLink(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdLiveLink* link);

/**
 * The native link: TCP to the game port (non-blocking connect, retried every
 * 250 ms for up to 60 s while a launched server boots) and, for launch,
 * posix_spawn of the session's binaries:
 *
 *   <server_bin> <game_port> --rev <rev>   env TORIRSSERVER_CONTENT=<content>,
 *       TORIRSSERVER_CACHE=<generation>/client,
 *       TORIRSSERVER_SERVER_CACHE=<generation>/server,
 *       TORIRSSERVER_SERVER_REVCONFIG=<content>/pack/<pair>/server_revconfig_<pair>.ini,
 *       TORIRSSERVER_SCRIPTS_DIR=<live>/scripts (a store's generation names
 *       no scripts dir: its server half holds them)
 *   (<generation>: <live>/devstore/gen/<n> in an editor session,
 *   <live>/pair/<n> over a bare tree)
 *   (<rev>: ToriRSMapEd_SetupLaunchRev, the pair's pack revconfig; a launch
 *   it refuses starts nothing). No js5_server: the game server's own JS5
 *   store serves the generation's client cache.
 *   <io_bin> --root <io_root> --port <io_port> --boot-root <live>/play/web
 *       (only when io_manifest is set: it switches io_server on; the page's
 *       manifest is the session's web play tree's, ToriRSMapEd_SetupWebPlayUrl)
 *
 * Close sends SIGTERM to each, waits up to two seconds, then SIGKILL.
 * Returns 0 where processes and sockets are unavailable (web, Windows).
 * `setup` may be NULL for attach-only.
 */
int
ToriRSMapEd_LiveLinkNative(
    struct ToriRSMapEdLiveLink* out,
    const struct ToriRSMapEdSessionSetup* setup);

/** What a launch tells the session's servers about its revision. */
struct ToriRSMapEdLaunchRev
{
    /** The game server's --rev: the world's [sources] rev, else setup->rev. */
    char rev[32];
    /** js5_server's --revision: the world's [pack] revision, else the
     *  number in setup->rev. */
    char revision[16];
    /** TORIRSSERVER_SERVER_REVCONFIG: the world's server revconfig (it
     *  states the wire); "" off a world. */
    char server_revconfig[TORIRSMAPED_SETUP_PATH_MAX + 128];
};

/**
 * The revision a launch of `setup` states. On a world (Editor_AllocActiveWorld:
 * RUN builds its pair) from <content>/pack/<name>/pack_revconfig_<name>.ini
 * (<name> the pack revconfig the editor runs on), and its server revconfig
 * beside it, which must exist: a server on a pair without it boots on its
 * default wire. Otherwise from setup->rev. 0 with `why` when the revision is
 * not known -- the session is then not launched, never launched on a guess.
 */
int
ToriRSMapEd_SetupLaunchRev(
    const struct ToriRSMapEdSessionSetup* setup,
    struct ToriRSMapEdLaunchRev* out,
    char* why,
    size_t why_size);

/** The pids a native link launched (0 for one it did not start), for a test
 *  to see the lifetime. `link` must be a native binding. */
void
ToriRSMapEd_LiveLinkNativePids(
    const struct ToriRSMapEdLiveLink* link,
    int out_pids[3]);

/**
 * Bind the native runner and link from the environment, for hosts with no
 * flags of their own (the embedded server): $TORIRSMAPED_LIVE_DIR names the
 * session's live dir under `repo_root`/`content_dir`; unset binds nothing.
 * Returns 1 when bound. The daemon calls the same with its own flags.
 */
int
ToriRSMapEd_BindLiveFromEnv(
    struct ToriRSMapEd* maped,
    const char* repo_root,
    const char* content_dir);

/** The file name of the procs an editor-made instance trigger calls
 *  (~map_instance_from_square_block, ~map_instance_release_here): a session's
 *  world has them when its script list names a file of this name. */
#define TORIRSMAPED_MAP_INSTANCE_PROCS "map_instance_procs.rs2"

/**
 * 1 when a script in this session can stamp a runtime map instance
 * (TORIRSMAPED_CAP_MAP_INSTANCE): the session starts its own game server (this
 * tree's torirsserver, which has the map_instance_* commands) and its
 * world's script list names a TORIRSMAPED_MAP_INSTANCE_PROCS file.
 * ToriRSMapEd_BindLiveFromEnv sets the capability from it.
 */
int
ToriRSMapEd_SetupTakesMapInstances(const struct ToriRSMapEdSessionSetup* setup);

/**
 * Advance the build and the live link: poll the running build, read the
 * control connection, send the periodic CTL_STATUS, time out a reload. Never
 * blocks. ToriRSMapEd_SessionPump calls it, so an embed that pumps every
 * frame needs nothing more; a host whose loop can sit idle (the daemon's
 * select) calls it each pass, and while ToriRSMapEd_Busy answers 1 should
 * not sleep longer than ~50 ms.
 */
void
ToriRSMapEd_Service(struct ToriRSMapEd* maped);

/** 1 while a build, a RUN, a connecting link, the catalog's warm build or a
 *  session walk wants servicing soon. */
int
ToriRSMapEd_Busy(const struct ToriRSMapEd* maped);

/**
 * The session as it is, to one session that just said HELLO: FACT_LIVE_STATUS
 * and FACT_LIVE_PLAY, which are otherwise broadcast only when they change.
 * A window opened mid-session (a popped-out panel is a second process on
 * the desktop) showed "play: not started" beside a play client that was
 * logged in, until the next change (2026-11-06). Nothing for a v1 peer.
 */
void
ToriRSMapEd_LiveWelcome(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session);

/* ---- the play client --------------------------------------------------------
 *
 * Each session has one PLAY CLIENT: a game client (the session's play_bin, by
 * default src/torirs) logged into the session's game server through the session's
 * JS5, as a dev account the session owns (ToriRSMapEd_SetupPlayAccount; its first
 * save is the session's play_fixture, so it does not start on Tutorial Island).
 * The editor server starts and tracks it the way it starts and tracks the
 * session's servers, so a RUN from a window, the Live panel's Play and
 * `torirsmapedctl play` all reach the same one, with or without a window.
 *
 * Liveness is two facts: the process (reaped by the service pass; EXITED with
 * its status) and the server's player list (CTL_FACT_PLAYERS: ONLINE when the
 * account is on, LOGGED_OUT when it was and is not any more).
 *
 * RUN, after the reload (RUN_STEP_PLAY):
 *   - no play client yet           -> start it; it logs in on the new content
 *   - alive and on the server      -> it took the reload live (CACHE_INVALIDATE
 *                                     and the REBUILD); "reloaded in the
 *                                     running client"
 *   - exited, or logged out        -> start it again
 *   - still logging in             -> left alone; it boots on the new content
 * and when the session is not up at the reload: a session that can launch is
 * launched (on the packs and cache the RUN just built, so no reload is owed)
 * and the play client started. The server answers the control link as soon
 * as it listens, before anyone logs in (maped-live-e2e's Restart world checks
 * it), so the link attaches then. A session that cannot launch keeps the old
 * failure, plus "Launch the session first".
 *
 * A browser window (LIVE_PLAY browser) plays in a tab of its own: the editor
 * server then never spawns a native client, and RUN's play step answers with
 * the session's web play URL (FACT_LIVE_PLAY web_url) for the window to open
 * when the account is not on the server.
 */

enum ToriRSMapEdPlayState
{
    /** Not started (or stopped). */
    TORIRSMAPED_PLAY_NONE = 0,
    /** Spawned; not on the server yet. */
    TORIRSMAPED_PLAY_STARTING = 1,
    /** On the server (CTL_FACT_PLAYERS names the account). */
    TORIRSMAPED_PLAY_ONLINE = 2,
    /** The process runs but the account left the server. */
    TORIRSMAPED_PLAY_LOGGED_OUT = 3,
    /** The process is gone; FACT_LIVE_PLAY exit_status says how. */
    TORIRSMAPED_PLAY_EXITED = 4,
};

enum ToriRSMapEdPlayAction
{
    /** Start it unless it runs and is on the server (a logged-out or exited
     *  one is started again); launches the session first when it is down. */
    TORIRSMAPED_PLAY_START = 0,
    /** Stop it and start it again. */
    TORIRSMAPED_PLAY_RESTART = 1,
    TORIRSMAPED_PLAY_STOP = 2,
    /** This window plays in a browser tab: never spawn a native client;
     *  answer with the web play URL. */
    TORIRSMAPED_PLAY_BROWSER = 3,
};

const char*
ToriRSMapEd_PlayStateName(uint32_t state);

/** The play account of `setup`: its play_user/play_pass, else "maped<game
 *  port>" and "lane<game port>run" (names are 1..12 characters; passwords
 *  8..20 with a letter and a digit and not containing the name). */
void
ToriRSMapEd_SetupPlayAccount(
    const struct ToriRSMapEdSessionSetup* setup,
    char* out_user,
    size_t user_size,
    char* out_pass,
    size_t pass_size);

/** The URL a browser plays the session at ("" when the session launches no
 *  io_server, i.e. has no io_manifest): io_server's page with the session's game
 *  port as both the connect target and the WebSocket, its JS5 as js5_url. */
void
ToriRSMapEd_SetupWebPlayUrl(
    const struct ToriRSMapEdSessionSetup* setup,
    char* out,
    size_t out_size);

/** What the play launcher starts. */
struct ToriRSMapEdPlaySpec
{
    char user[16];
    char pass[24];
};

/**
 * The seam under the play client, as the live link is under the control
 * connection: start a process, say whether it still runs, stop it. Nothing
 * blocks except `stop` (bounded: SIGTERM, a grace, SIGKILL).
 */
struct ToriRSMapEdPlayLauncher
{
    void* ctx;
    /** 1 when the session's game port (and JS5 port, when the session has a JS5)
     *  accept a connection: a client started before that fails its boot. */
    int (*ready)(void* ctx);
    /** Prepare (manifest, save, directories) and start. The pid in
     *  `out_pid`; why not in `why`. */
    enum EditorHost_Status (*start)(
        void* ctx,
        const struct ToriRSMapEdPlaySpec* spec,
        int* out_pid,
        char* why,
        size_t why_size);
    /** 1 while it runs; 0 once it exited (status in `out_status`: the exit
     *  code, or -signal); 0 too when nothing was started (status 0). */
    int (*alive)(void* ctx, int* out_status);
    /** Stop what `start` started (nothing when nothing runs). */
    void (*stop)(void* ctx);
    void (*free_)(void* ctx);
};

/** Bind (or, with NULL, clear) the play launcher. Owned as the live link is. */
void
ToriRSMapEd_SetPlayLauncher(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdPlayLauncher* launcher);

/**
 * The native play launcher. `start` makes <live>/play, <live>/saves and
 * <live>/logs, writes <live>/play/manifest.ini from setup->play_manifest (the
 * [cache:boot] dir becomes <live>/play/cache, [net:boot] host/port the session's
 * game port on 127.0.0.1, every "../" or "./" value absolute against the
 * source manifest's directory), copies setup->play_fixture to
 * <live>/saves/<account>.ini when that save does not exist yet (its `name =`
 * the account), and spawns
 *
 *   <play_bin> --manifest <live>/play/manifest.ini --js5 --js5-host 127.0.0.1
 *       --js5-port <js5_port> --js5-fallback-port 0 --user <user> --pass <pass>
 *
 * with output to <live>/logs/play.log and this process's environment minus
 * the capture and editor keys (TORIRS_SIM_HOTKEY, TORIRS_EXIT_BMP,
 * TORIRS_MAX_FRAMES, TORIRS_BMP_SERIES, TORIRS_PRESENT_BMP*, TORIRS_SCREENSHOT*,
 * TORIRS_EDITOR_*, TORIRSMAPED_*), TORIRS_PREFS=<live>/play/preferences.ini,
 * and every TORIRSMAPED_PLAY_ENV_<NAME>=<value> as NAME=<value> (how a
 * headless run gives the play client its own capture keys); and, in a
 * process driven through an agent port, `--agent-port 0 --agent-port-file
 * <file>` (ToriRSMapEd_PlayAgentFollow below). Returns 0 where processes
 * are unavailable (the web) or the session has no play_bin.
 */
int
ToriRSMapEd_PlayLauncherNative(
    struct ToriRSMapEdPlayLauncher* out,
    const struct ToriRSMapEdSessionSetup* setup);

/**
 * RUN's play client, drivable: when this process is itself driven through an
 * agent port (agent/agent_server.h, docs/AGENT_API.md), the native launcher
 * also passes the play client
 *
 *   --agent-port 0 --agent-port-file <agent_port_file>.play
 *
 * so the agent that pressed RUN can go on to play what it built. The agent
 * server calls this once it listens, with its own port file ("" when it
 * listens without one: the play client's file is then
 * <live>/play/agent.port); NULL turns it off again. Process-wide: there is
 * one agent server per process.
 *
 * TORIRSMAPED_PLAY_ENV_TORIRS_AGENT_PORT (with ..._AGENT_PORT_FILE) set in
 * the environment is the override: the play client then takes its port from
 * those, as before this existed, and no flag is added.
 */
void
ToriRSMapEd_PlayAgentFollow(const char* agent_port_file);

/* What ToriRSMapEd_PlayAgentFollow was told, in the environment
 * (TORIRSMAPED_PLAY_AGENT_FILE, unset when off): an editor server started as
 * the window's child process (editor_server_child.h) starts the session's
 * play clients, and calls ToriRSMapEd_PlayAgentFollow with it at start
 * (torirs_maped_main.c), so a window driven by an agent gets play clients it
 * can drive too. The play client's port is in the session's session.json
 * ("play"). */
#define TORIRSMAPED_PLAY_AGENT_ENV "TORIRSMAPED_PLAY_AGENT_FILE"

/** The agent port file of the play client last started here ("" when it was
 *  started without one, or none was started). */
const char*
ToriRSMapEd_PlayAgentPortFile(void);

/** The port in that file, or 0: no play client, none with an agent port, or
 *  it is not listening (not yet, or no longer). */
int
ToriRSMapEd_PlayAgentPort(void);

/** The bound session's game, JS5 and io ports. 0 (all three 0) with no session. */
int
ToriRSMapEd_BoundPorts(
    const struct ToriRSMapEd* maped,
    int out_ports[3]);

/** Write the play manifest (as the native launcher's `start` does) to
 *  `out_path`. 1 written; 0 with `why` (the source cannot be read, the
 *  destination cannot be written). Exported for the tests. */
int
ToriRSMapEd_PlayManifestWrite(
    const struct ToriRSMapEdSessionSetup* setup,
    const char* out_path,
    char* why,
    size_t why_size);

/* ---- the control protocol, for a peer --------------------------------------
 *
 * The encoders the editor server sends with, exported so a test's mock peer
 * and the client's decoders read the same layouts. */

/** A control frame `[type][len][payload]` appended to `out`. */
void
ToriRSMapEd_CtlFrame(
    struct ToriRSMapEdBuf* out,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload);

#endif
