#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_SESSION_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_SESSION_H

/*
 * An editor SESSION: one revconfig (a world, `pack/<name>/`) opened from a
 * content tree, and everything built from it (design, "Processes and
 * channels"): this editor server, the game server it starts when the session
 * opens (with the script debugger listening), and the play clients it starts
 * on request.
 *
 * Saves go straight to the content tree's authored files; nothing a build
 * writes goes there. Everything generated lives in the SESSION FOLDER, outside
 * the content tree:
 *
 *   <repo>/build/sessions/<world>/            the repository's own content tree
 *   <repo>/build/sessions/<world>@<hash>/     any other content tree (an agent's
 *                                              private copy): <hash> is eight hex
 *                                              digits of its resolved path, so two
 *                                              trees never share a folder
 *
 *     session.lock     the single-writer lock: one session per world per tree
 *                      (pid, command, since; a dead pid's lock is taken over)
 *     session.json     how other tools find the session (the VS Code extension,
 *                      torirsmapedctl, the agent API): world, content root,
 *                      process ids, ports, the debug token, the pair generation
 *     ports.ini        the same ports as `name = port` lines
 *     debug.token      the debugger's token alone
 *     pair/<n>/        the pair generations the game server runs
 *     scripts/         sscompile output and its ssc.state
 *     saves/, logs/    player saves and process logs; play/ the play client's
 *
 * session.json and debug.token are written owner-only (mode 0600; on Windows
 * the folder's inherited ACL, which under the user's profile is the user's).
 *
 * Ports are ALLOCATED, never fixed: game, JS5, io and debug are bound from free
 * loopback ports when the session opens (ToriRSMapEdSession_AllocPorts), unless
 * the environment pins one (TORIRSMAPED_LIVE_GAME_PORT, _JS5_PORT, _IO_PORT,
 * _DEBUG_PORT: a test's fixed range). The game server runs in development mode
 * (`--dev`: no password checks), so it starts no account server on 8091 and no
 * hiscores link on 8093.
 *
 * This file is a plain unit: paths, ports, the token and the state files. The
 * server's half (boot the game server at open, keep session.json current) is
 * torirs_maped_session_wire.c, compiled into torirs_maped.c.
 */

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_SESSION_PATH = 1024,
    TORIRSMAPED_SESSION_WORLD_MAX = 40,
    /** 32 random bytes, hex. */
    TORIRSMAPED_SESSION_TOKEN_LEN = 64,
};

enum ToriRSMapEdSessionPort
{
    TORIRSMAPED_SESSION_PORT_GAME = 0,
    TORIRSMAPED_SESSION_PORT_JS5,
    TORIRSMAPED_SESSION_PORT_IO,
    TORIRSMAPED_SESSION_PORT_DEBUG,
    TORIRSMAPED_SESSION_PORT_COUNT,
};

struct ToriRSMapEdSessionInfo
{
    /** The revconfig, `pack/<world>/`. */
    char world[TORIRSMAPED_SESSION_WORLD_MAX + 8];
    char repo_root[TORIRSMAPED_SESSION_PATH];
    /** Resolved. */
    char content_root[TORIRSMAPED_SESSION_PATH];
    /** The session folder (above), resolved. */
    char dir[TORIRSMAPED_SESSION_PATH];
    /** 1: every save and Submit is refused (`--read-only`). */
    int read_only;
    /** This editor server's own port (the maped wire). */
    int maped_port;
    int ports[TORIRSMAPED_SESSION_PORT_COUNT];
    char debug_token[TORIRSMAPED_SESSION_TOKEN_LEN + 1];
};

/** What changes while a session runs, for session.json. */
struct ToriRSMapEdSessionState
{
    int maped_pid;
    /** 0 while no game server runs. */
    int server_pid;
    /** The pair generation the game server runs (0 none yet). */
    uint32_t pair_generation;
    /** "building", "booting", "running", "stopped", "failed". */
    const char* server_state;
};

/** The port names, as session.json and ports.ini spell them. */
const char*
ToriRSMapEdSession_PortName(enum ToriRSMapEdSessionPort port);

/**
 * The session folder for `world` on the content tree `content_root` under
 * `repo_root` (see the header). Both roots are resolved first. 1, or 0 with
 * the reason (a root that does not exist).
 */
int
ToriRSMapEdSession_DirFor(
    const char* repo_root,
    const char* content_root,
    const char* world,
    char* out,
    size_t out_size,
    char* why,
    size_t why_size);

/**
 * Bind `count` free loopback TCP ports at once (so they differ) and release
 * them: out[i] > 0. A port is free when this answers; a process that binds it
 * later in the session takes it. 1, or 0 with the reason.
 */
int
ToriRSMapEdSession_AllocPorts(
    int* out,
    int count,
    char* why,
    size_t why_size);

/** A fresh random token, TORIRSMAPED_SESSION_TOKEN_LEN hex characters. */
void
ToriRSMapEdSession_NewToken(char out[TORIRSMAPED_SESSION_TOKEN_LEN + 1]);

/**
 * Fill `info` for a session of `world`: the folder made (and its logs/), the
 * ports allocated (a port the environment pins is kept), a debug token made.
 * The lock is not taken here: the server's tree host takes it
 * (Editor_HostLocalSetLockPath on ToriRSMapEdSession_LockPath). 1, or 0 with
 * the reason.
 */
int
ToriRSMapEdSession_Prepare(
    struct ToriRSMapEdSessionInfo* info,
    const char* repo_root,
    const char* content_root,
    const char* world,
    int maped_port,
    int read_only,
    char* why,
    size_t why_size);

/** `<dir>/session.lock`. */
void
ToriRSMapEdSession_LockPath(
    const struct ToriRSMapEdSessionInfo* info,
    char* out,
    size_t out_size);

/** Write session.json, ports.ini and debug.token (each whole, by a rename).
 *  1, or 0 with errno set. */
int
ToriRSMapEdSession_WriteState(
    const struct ToriRSMapEdSessionInfo* info,
    const struct ToriRSMapEdSessionState* state);

/** The session ended: session.json is removed, so no tool finds a session
 *  that is gone (ports.ini stays, for the logs it explains). */
void
ToriRSMapEdSession_Ended(const struct ToriRSMapEdSessionInfo* info);

/**
 * The repository's build lock, `<repo>/build/sessions/.build.lock`: the
 * sessions of one repository share its build tools (sscompile, torirspack in
 * the object folder), and two first builds at once relink a tool while the
 * other runs it ("Text file busy"). A session's boot build waits for it.
 * 1 taken (or already ours), 0 held by another live process (`holder` its
 * pid); a dead holder's lock is taken over.
 */
int
ToriRSMapEdSession_BuildLockTry(
    const struct ToriRSMapEdSessionInfo* info,
    int* holder);

/** Release the build lock if this process holds it. */
void
ToriRSMapEdSession_BuildLockRelease(const struct ToriRSMapEdSessionInfo* info);

/** 1 while process `pid` runs (a pid we cannot ask about counts as running). */
int
ToriRSMapEdSession_PidAlive(int pid);

/** `link_path` made a link to the directory `target`: a symbolic link, or on
 *  Windows where the account may not make one (Developer Mode off) a
 *  directory junction. 1 on success, 0 with errno. (The web play tree links
 *  its cache this way, torirs_maped_live.c.) */
int
ToriRSMapEdSession_LinkDirectory(
    const char* target,
    const char* link_path);

/* ---- the server's half (torirs_maped_session_wire.c) ------------------- */

struct ToriRSMapEd;

/**
 * Open `maped` as the session `info` describes: ToriRSMapEd_Open over
 * info->content_root with the lock in the session folder, then
 * ToriRSMapEd_SessionAttach. 0 when another live session holds the lock:
 * `why` is the sentence that names it ("revconfig torirs on <tree> is held by
 * pid N (...)") and nothing is open. A dead holder's lock is taken over.
 */
int
ToriRSMapEd_OpenSession(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionInfo* info,
    char* why,
    size_t why_size);

/**
 * Make `maped` the session `info` describes (copied): FACT_WORLD reports its
 * folder and ports, a `read_only` session refuses saves and Submit, and
 * ToriRSMapEd_SessionService boots its game server. Call after
 * ToriRSMapEd_Open, with the live binding already made from the environment
 * the session set (TORIRSMAPED_LIVE_DIR and the ports).
 */
void
ToriRSMapEd_SessionAttach(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionInfo* info);

/** The attached session, or NULL. */
const struct ToriRSMapEdSessionInfo*
ToriRSMapEd_SessionInfo(const struct ToriRSMapEd* maped);

/**
 * Once per server pass: boot the game server when the session opens (on the
 * pair already built, else after a pair build whose progress every window
 * sees), and keep session.json current (pids, pair generation, state).
 * A no-op without an attached session.
 */
void
ToriRSMapEd_SessionService(struct ToriRSMapEd* maped);

/** The session closes: session.json goes (the lock goes with the host). */
void
ToriRSMapEd_SessionDetach(struct ToriRSMapEd* maped);

#endif
