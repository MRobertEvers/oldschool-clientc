#ifndef SRC_EDITOR_EDITOR_SERVER_CHILD_H
#define SRC_EDITOR_EDITOR_SERVER_CHILD_H

/*
 * The editor server as the desktop editor's own child process (design:
 * "Processes and channels" -- the editor server is always its own process, so
 * a save or a build never stalls the window).
 *
 * The editor starts `torirsmaped 0 --port-file <f> --parent-pid <editor>`
 * with the content dir, repo root, pack revconfig and lane it would have
 * served embedded. Port 0 lets the kernel pick a free loopback port; the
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
 * Which deployment an editor boot gets (app.c): TORIRS_MAPED_SERVER=embed
 * keeps the server in the editor's process, as before (the test suites' and
 * the web's mode); =child asks for this one. Unset, a desktop editor boot
 * with server=embed uses the child when a torirsmaped binary is found
 * (EditorServerChild_FindBinary) and stays embedded, saying so, when not.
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
};

/** The torirsmaped to start: $TORIRS_MAPED_BINARY, else `torirsmaped` (or
 *  `torirsmaped.exe`) beside the running binary. 0 when there is none. */
int
EditorServerChild_FindBinary(
    char* out,
    size_t out_size);

/** 1 when the editor boot should start its server as a child: see the
 *  header comment. `binary` receives the server to start. */
int
EditorServerChild_Wanted(
    char* binary,
    size_t binary_size);

/**
 * Start the child. `repo_root`, `pack_revconfig` and `lane` may be NULL or
 * "" (not passed). 1 when it was started; 0 when it could not be (logged).
 */
int
EditorServerChild_Start(
    struct EditorServerChild* child,
    const char* binary,
    const char* content_dir,
    const char* repo_root,
    const char* pack_revconfig,
    const char* lane);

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
