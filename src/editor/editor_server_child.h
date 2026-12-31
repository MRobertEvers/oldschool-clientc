#ifndef SRC_EDITOR_EDITOR_SERVER_CHILD_H
#define SRC_EDITOR_EDITOR_SERVER_CHILD_H

/*
 * The editor server as the desktop editor's own child process (design:
 * "Processes and channels" -- the editor server is always its own process, so
 * a save or a build never stalls the window).
 *
 * The editor starts `torirsmaped 0 --port-file <f> --parent-pid <editor>`
 * with the content dir and repo root, and `--revconfig <world>` for the
 * world its client revconfig names: the server is then an editor SESSION on
 * that revconfig (torirsmaped/torirs_maped_session.h) -- its folder, its
 * allocated ports, its game server with the debugger on. A revconfig another
 * editor holds is refused: the server writes the sentence to <f>.refused and
 * exits (EditorServerChild_Refusal), and the editor stays off and says it. Port 0 lets the kernel pick a free loopback port; the
 * child writes the port it bound to <f> before it opens its tree, the editor
 * polls for that file once a frame (never waiting), connects, and sends
 * HELLO, which the child answers once the tree is open
 * (Editor_HostOpenMapEdTcpBegin / Editor_HostMapEdConnectPoll).
 *
 * Its lifetime is the editor's: EditorServerChild_Stop ends it when the editor
 * closes; when the editor dies without closing, Windows ends it with the job
 * object the system spawner puts every child in (KILL_ON_JOB_CLOSE,
 * platform/launch_sessions.c), and on POSIX the child itself leaves once its
 * parent is gone (--parent-pid: it was reparented).
 *
 * Which deployment an editor boot gets (app.c): the child, wherever a
 * process can be spawned. TORIRS_MAPED_SERVER=embed keeps the server in the
 * editor's process (no session: no game server, no debugger, no session
 * folder) -- the unit tests' mode, and the web's, which cannot spawn. With no
 * torirsmaped found (EditorServerChild_FindBinary) the editor stays off and
 * says how to get one; it never falls back to embedding silently.
 *
 * File > Open revconfig (EditorServerChild_RequestSwap): the app closes this
 * session -- the child, and with it the game server and play clients it
 * started -- and starts the editor again on the chosen revconfig.
 */

#include <stddef.h>
#include <stdint.h>

struct EditorServerChild
{
    /** 0 when none runs. */
    int pid;
    int process_group;
    /** Where the child writes its port, and its stdout and stderr. */
    char port_file[1024];
    char log_path[1024];
    int64_t started_ms;
    /** The port it said, once read. */
    int port;
    /** The revconfig it was asked to open ("" none: a bare tree). */
    char world[64];
    /** 1: no child of ours runs: the revconfig's live session was joined
     *  (`port` is that session's editor server). */
    int joined;
};

/** The torirsmaped to start: $TORIRS_MAPED_BINARY, else
 *  EditorServerChild_FindBinaryBeside the running binary. 0 when there is
 *  none. */
int
EditorServerChild_FindBinary(
    char* out,
    size_t out_size);

/** The torirsmaped for the client at `own_path`: a dev build's own object
 *  folder first (`torirs_<stem>` finds `<stem>_opt/`), then beside the
 *  binary (a package), then `<stem>/`, `build_<stem>_opt/` and the default
 *  object folders (build_win64_opt/ on Windows, build_opt/). Only a regular,
 *  executable file counts: never a directory (`src/torirsmaped` beside
 *  `src/torirs` is the source folder). 1 found, 0 none. */
int
EditorServerChild_FindBinaryBeside(
    const char* own_path,
    char* out,
    size_t out_size);

/** 1 when the editor boot should start its server as a child (everywhere
 *  but TORIRS_MAPED_SERVER=embed and the web): see the header comment.
 *  `binary` receives the server to start, "" when none was found (then the
 *  editor stays off and says so). */
int
EditorServerChild_Wanted(
    char* binary,
    size_t binary_size);

/**
 * Start the child. `repo_root` and `pack_revconfig` may be NULL or "" (not
 * passed); a pack revconfig `pack_revconfig_<world>.ini` with a repo root
 * opens a session on <world>, `read_only` making it refuse every save and
 * Submit. 1 when it was started; 0 when it could not be (logged).
 */
int
EditorServerChild_Start(
    struct EditorServerChild* child,
    const char* binary,
    const char* content_dir,
    const char* repo_root,
    const char* pack_revconfig,
    int read_only);

/** This window closes (after its BYE): a server no other window uses ends
 *  itself, and is reaped; one that other windows joined is left running for
 *  them (on Windows taken out of the reach of this process's job). */
void
EditorServerChild_Leave(struct EditorServerChild* child);

/** 1 when the child refused to open (another editor holds its revconfig, or
 *  the revconfig does not exist), with the sentence in `out` (may be NULL). */
int
EditorServerChild_Refusal(
    const struct EditorServerChild* child,
    char* out,
    size_t out_size);

/** File > Open revconfig: ask the app to close this session and open the
 *  editor on `world` (a pack/<world>/ of the tree). Taken once a frame. */
void
EditorServerChild_RequestSwap(const char* world);

/** The revconfig a swap was asked for (and forgets it): 1 with `out` filled,
 *  0 when none was asked. */
int
EditorServerChild_TakeSwap(
    char* out,
    size_t out_size);

/** This process's arguments, kept (borrowed: main's) for a relaunch. */
void
EditorServerChild_SetArgv(
    int argc,
    char** argv);

/**
 * When this process exits (after its whole teardown: the editor server and
 * what it started are stopped, the agent port file is gone), start this
 * binary again with the same arguments and `--revconfig-cache
 * <client_revconfig>` in place of any given. 1 when it is arranged; 0 where
 * a process cannot start another (the web), or without SetArgv.
 */
int
EditorServerChild_RelaunchAtExit(const char* client_revconfig);

/** 1 when this window is driven through an agent port (--agent-port,
 *  --agent-port-file, TORIRS_AGENT_PORT[_FILE]); asked at boot, before the
 *  agent server takes the variables back. */
int
EditorServerChild_AgentDriven(void);

/** The port the child listens on, > 0, once it has said; 0 while it has not;
 *  -1 when it exited first or did not say within two minutes (the reason and
 *  its log are named in the log). Never waits. */
int
EditorServerChild_Port(struct EditorServerChild* child);

/** End the child and reap it (SIGTERM, then a kill after three seconds).
 *  A child that is not running is a no-op. */
void
EditorServerChild_Stop(struct EditorServerChild* child);

#endif
