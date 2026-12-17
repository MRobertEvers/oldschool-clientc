/*
 * ToriRSMapEd's front door: a loopback TCP daemon serving one content tree.
 *
 *   src/build/torirsmaped [port] [--content-dir <dir>] [--repo-root <dir>]
 *                         [--revconfig <name> [--read-only]]
 *                         [--view-binary <torirs> --view-manifest <editor.ini>]
 *                         [--live-dir <dir>] [--port-file <path>]
 *                         [--parent-pid <pid>]
 *
 * --revconfig <name>: this server is an editor SESSION on the revconfig
 * `pack/<name>/` of the content tree (torirs_maped_session.h): it locks the
 * revconfig in its session folder (build/sessions/<name>/), allocates the
 * session's ports, writes session.json, and starts the revconfig's game
 * server with the script debugger on. A revconfig another live session holds
 * is refused: the sentence naming the holder goes to stderr and to
 * <port-file>.refused, and the server exits 3. --read-only: the session
 * refuses every save and Submit.
 *
 * --port-file: port 0 binds a free port; the port bound is written to <path>
 * (whole, by a rename) once the socket listens, which is how an editor that
 * started this server as its child finds it without waiting on it.
 * --parent-pid: leave (cleanly: ToriRSMapEd_Close stops the session's servers)
 * when that process is gone -- the editor's child dies with the editor even
 * when the editor crashed. On Windows the editor's job object also ends it.
 *
 * Defaults: port 43610 (TORIRSMAPED_DEFAULT_PORT), content dir
 * $TORIRSMAPED_CONTENT_DIR or OSRS-Content/osrs-content, repo root
 * $TORIRSMAPED_REPO_ROOT or "." (pass --repo-root '' to disable baking).
 *
 * Serves several connections at once — that is the point of the daemon. A
 * client is one stateful connection and a session may be spread across
 * many: a world-viewer process, a controller process with no world at all,
 * a late-joining second viewer. The server relays document facts and shared
 * state between them; the writer arbitration is the server's own (it holds
 * the tree lock and its document is the only one that matters), so
 * connections never contend with each other over files.
 *
 * SPAWN_VIEW (torirs_maped_view.h): with --view-binary and --view-manifest
 * (or $TORIRSMAPED_VIEW_BINARY / $TORIRSMAPED_VIEW_MANIFEST) the daemon binds
 * the launch service's `view` verb (platform/launch_sessions.h), so a client
 * can ask THIS host to open a viewer window joined to its Client:
 * `<torirs> --manifest <editor.ini> --editor-view --maped
 * tcp://127.0.0.1:<port> --maped-group <group> --camera <pose>`. Without
 * both, SPAWN_VIEW answers UNSUPPORTED and FACT_HELLO leaves the capability
 * bit clear. Views end with the daemon.
 *
 * The socket is bound BEFORE the tree is opened — ToriRSServer's rule, kept
 * even though this boot is fast today: a client launched beside the daemon
 * dials immediately, and a connection refused is terminal for it, while a
 * connection accepted late is just slow.
 */

/* realpath() for --view-binary; glibc hides it under a strict -std=c11. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "editor/editor_alloc.h"
#include "torirs_maped.h"
#include "torirs_maped_live.h"
#include "torirs_maped_accounts.h"
#include "torirs_maped_net.h"
#include "torirs_maped_session.h"
#include "torirs_maped_view.h"

#include "mem/torirs_mem.h"
#include "platform/launch_sessions.h"

#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef _WIN32
/* POSIX realpath over Win32: absent paths fail as there. */
static char*
realpath(
    const char* path,
    char* resolved)
{
    FILE* probe = fopen(path, "rb");
    if( !probe )
        return NULL;
    fclose(probe);
    return _fullpath(resolved, path, PATH_MAX);
}
#endif


/* ---- SPAWN_VIEW: the launch service's `view` verb ------------------------ */

/** The daemon's viewer launcher: one per process, like the server itself. */
struct daemon_views
{
    struct LaunchSessions* table;
    int port;
};
static struct daemon_views g_views;

static enum EditorHost_Status
daemon_spawn_view(
    void* ctx,
    uint32_t group,
    const int32_t* camera,
    int* out_pid)
{
    struct daemon_views* views = ctx;
    char pose[96];
    char body[256];
    char* answer;
    char const* pid_line;
    int size = 0;
    enum EditorHost_Status status = EDITOR_HOST_OK;

    ToriRSMapEd_CameraFormat(camera, pose, sizeof(pose));
    snprintf(
        body,
        sizeof(body),
        "maped=tcp://127.0.0.1:%d\ngroup=%u\ncamera=%s\n",
        views->port,
        (unsigned)group,
        pose);
    answer = LaunchSessions_Answer(views->table, "view", body, (int)strlen(body), "local", &size);
    pid_line = strstr(answer, "\npid=");
    if( strncmp(answer, "ok\n", 3) != 0 || !pid_line )
    {
        fprintf(stderr, "torirsmaped: SPAWN_VIEW for Client %u: %s", (unsigned)group, answer);
        status = EDITOR_HOST_IO_ERROR;
    }
    else
        *out_pid = atoi(pid_line + 5);
    ToriMem_Free(ToriMem_Net(), answer); /* LaunchSessions_Answer's */
    return status;
}

static void
daemon_views_free(void)
{
    LaunchSessions_Free(g_views.table);
    g_views.table = NULL;
}

/** Binds SPAWN_VIEW when both paths are known; says why not otherwise. */
static void
daemon_views_bind(
    struct ToriRSMapEd* maped,
    const char* view_binary,
    const char* view_manifest,
    int port)
{
    static char binary[PATH_MAX];
    struct LaunchSessions_Config config;
    struct ToriRSMapEdViewSpawner spawner;
    char const* reason = LaunchSessions_UnsupportedReason();

    /* null-sentinel: not configured */
    if( !view_binary || !view_binary[0] || !view_manifest || !view_manifest[0] )
    {
        fprintf(stderr,
            "torirsmaped: no --view-binary/--view-manifest: SPAWN_VIEW is not offered\n");
        return;
    }
    if( reason || !LaunchSessions_SystemSpawner() )
    {
        fprintf(stderr, "torirsmaped: SPAWN_VIEW is not offered: %s\n",
            reason ? reason : "no spawner on this platform");
        return;
    }
    /* Absolute, because a view's working directory is the daemon's and the
     * flag may have been relative to the shell that started it. */
    if( !realpath(view_binary, binary) )
    {
        fprintf(stderr, "torirsmaped: --view-binary %s: %s — SPAWN_VIEW is not offered\n",
            view_binary, strerror(errno));
        return;
    }

    memset(&config, 0, sizeof(config));
    config.binary_path = binary;
    config.manifest_path = view_manifest;
    config.launch_directory = "build/launch";
    config.spawner = LaunchSessions_SystemSpawner();
    config.clock_ms = LaunchSessions_MonotonicMs;
    g_views.table = LaunchSessions_New(&config);
    g_views.port = port;
    atexit(daemon_views_free);

    spawner.ctx = &g_views;
    spawner.spawn = daemon_spawn_view;
    ToriRSMapEd_SetViewSpawner(maped, &spawner);
    fprintf(stderr, "torirsmaped: SPAWN_VIEW opens %s --manifest %s --editor-view\n",
        binary, view_manifest);
}

/** The reactor: accept up to TORIRSMAPED_SESSION_MAX connections and pump
 *  whichever have bytes. One thread — the sessions never block, so neither
 *  does this loop, and a broadcast provoked by one connection's intent is
 *  sent to the others from inside that connection's pump. */
/* SIGTERM / SIGINT: leave the loop so ToriRSMapEd_Close runs -- it stops a
 * session's game server (torirs_maped_live.h), which would otherwise outlive
 * the daemon as an orphan holding the session's ports. */
static volatile sig_atomic_t g_daemon_stop;

static void
daemon_on_stop(int signal_number)
{
    (void)signal_number;
    g_daemon_stop = 1;
}

/* How long a stopping server may take to close (its game server stopped,
 * session.json removed) before it ends anyway. A clean close takes seconds. */
#define TORIRSMAPED_STOP_LIMIT_S 30

#ifdef _WIN32
static DWORD WINAPI
stop_watchdog(LPVOID seconds)
{
    Sleep((DWORD)(uintptr_t)seconds * 1000u);
    fprintf(stderr, "torirsmaped: stopping took more than %u s; ending now\n", (unsigned)(uintptr_t)seconds);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}

static void
stop_watchdog_arm(unsigned seconds)
{
    HANDLE thread = CreateThread(NULL, 0, stop_watchdog, (LPVOID)(uintptr_t)seconds, 0, NULL);
    if( thread )
        CloseHandle(thread);
}
#else
static void
stop_watchdog_fired(int signal_number)
{
    static const char line[] = "torirsmaped: stopping took too long; ending now\n";
    (void)signal_number;
    (void)!write(2, line, sizeof(line) - 1);
    _exit(3);
}

static void
stop_watchdog_arm(unsigned seconds)
{
    signal(SIGALRM, stop_watchdog_fired);
    alarm(seconds);
}
#endif

/** --parent-pid's process (0 = none). */
static int g_parent_pid;

#ifdef _WIN32
/* The parent's handle, opened once: a pid asked of again after the parent
 * ended can name a new process (Windows reuses pids soon), which would keep
 * this server up for good. */
static HANDLE g_parent_handle;
#endif

/** 1 while --parent-pid's process still runs. */
static int
parent_alive(void)
{
    if( g_parent_pid <= 0 )
        return 1;
#ifdef _WIN32
    {
        if( !g_parent_handle )
            g_parent_handle = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)g_parent_pid);
        if( !g_parent_handle )
            return 0;
        return WaitForSingleObject(g_parent_handle, 0) == WAIT_TIMEOUT;
    }
#else
    /* Reparented (to init or a subreaper) once the parent is gone. */
    return getppid() == (pid_t)g_parent_pid;
#endif
}

/** --port-file: the bound port, written whole (a rename) so a reader that
 *  polls for the file never sees half of it. */
static int
write_port_file(
    const char* path,
    int port)
{
    char temporary[PATH_MAX];
    FILE* out;

    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    out = fopen(temporary, "wb");
    if( !out )
        return 0;
    fprintf(out, "%d\n", port);
    fclose(out);
#ifdef _WIN32
    remove(path);
#endif
    return rename(temporary, path) == 0;
}

/** A session's tools are the ones beside this server: the game server and
 *  js5_server in its own folder (a dev build's <obj>_opt/, a package's bin),
 *  and builds in that object folder (PLATFORM_OBJ_BASE), unless the
 *  environment names others (TORIRSMAPED_LIVE_*). Without this a session
 *  looked in build_win64_opt/ whatever the editor was built as. In a dev
 *  build's <obj>_opt/ the game server is named there even before it is
 *  built: the session's first build makes it (build_native_server_missing). */
static void
session_tools_beside_self(void)
{
    char own[PATH_MAX];
    char path[PATH_MAX + 64];
    char* slash;
    ssize_t length = -1;

#ifdef _WIN32
    length = (ssize_t)GetModuleFileNameA(NULL, own, sizeof(own));
    for( char* c = own; length > 0 && *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
#elif defined(__linux__)
    length = readlink("/proc/self/exe", own, sizeof(own) - 1);
#endif
    if( length <= 0 || length >= (ssize_t)sizeof(own) )
        return;
    own[length] = '\0';
    slash = strrchr(own, '/');
    if( !slash )
        return;
    *slash = '\0';
    {
        static const char* const tools[][2] = {
            { "TORIRSMAPED_LIVE_SERVER_BIN", "torirsserver" },
            { "TORIRSMAPED_LIVE_JS5_BIN", "js5_server" },
        };
        for( size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); i++ )
        {
            FILE* probe;
            if( getenv(tools[i][0]) )
                continue;
#ifdef _WIN32
            snprintf(path, sizeof(path), "%s/%s.exe", own, tools[i][1]);
#else
            snprintf(path, sizeof(path), "%s/%s", own, tools[i][1]);
#endif
            probe = fopen(path, "rb");
            if( probe )
                fclose(probe);
            else
            {
                size_t const n = strlen(own);
                if( i != 0 || n < 4 || strcmp(own + n - 4, "_opt") != 0 )
                    continue;
            }
            setenv(tools[i][0], path, 1);
        }
    }
    {
        const char* folder = strrchr(own, '/');
        size_t n;
        folder = folder ? folder + 1 : own;
        n = strlen(folder);
        if( !getenv("TORIRSMAPED_LIVE_OBJ_BASE") && n > 4 && strcmp(folder + n - 4, "_opt") == 0 && n - 4 < 60 )
        {
            char base[64];
            snprintf(base, sizeof(base), "%.*s", (int)(n - 4), folder);
            setenv("TORIRSMAPED_LIVE_OBJ_BASE", base, 1);
        }
    }
}

/** A session that cannot open says why where the editor that started it
 *  looks: <port-file>.refused, so it shows the sentence instead of serving
 *  the tree itself (editor_server_child.h). */
static void
write_refusal(
    const char* port_file,
    const char* why)
{
    char path[PATH_MAX];
    FILE* out;

    /* null-sentinel: a daemon started by hand has no port file */
    if( !port_file )
        return;
    snprintf(path, sizeof(path), "%s.refused", port_file);
    out = fopen(path, "wb");
    if( !out )
        return;
    fprintf(out, "%s\n", why);
    fclose(out);
}

/** How many connections the server has now. */
static int
daemon_connections(const struct ToriRSMapEd* maped)
{
    int count = 0;
    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        if( maped->sessions[i] )
            count++;
    }
    return count;
}

static void
serve_forever(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdListener* listener)
{
    int had_editor = 0;
    int parent_said = 0;

    while( !g_daemon_stop )
    {
        /* The editor that started it is gone: stop, unless other windows
         * joined the session (docs/MAPED_SESSIONS.md "Joining"): it is
         * theirs now, and it stops when the last of them closes. */
        if( !parent_alive() )
        {
            if( daemon_connections(maped) == 0 )
            {
                fprintf(stderr, "torirsmaped: the editor that started this server (pid %d) is gone; stopping\n",
                    g_parent_pid);
                return;
            }
            if( !parent_said )
            {
                fprintf(stderr, "torirsmaped: the editor that started this server (pid %d) is gone; the %d window(s) "
                                "that joined keep the session\n",
                    g_parent_pid, daemon_connections(maped));
                parent_said = 1;
            }
        }
        /* An editor's own server (--parent-pid) leaves when the editor's
         * connections have all closed: the editor closing says BYE, and the
         * session then ends cleanly -- its game server stopped, its lock
         * released, session.json removed -- before the editor would have to
         * end it by force (on Windows a terminate runs no cleanup). */
        if( g_parent_pid > 0 )
        {
            int const connections = daemon_connections(maped);
            if( connections > 0 )
                had_editor = 1;
            else if( had_editor )
            {
                fprintf(stderr, "torirsmaped: the editor closed its connection; stopping\n");
                return;
            }
        }
        /* A build, a RUN or a connecting live link is advanced by the
         * service pass below: wake often while one is in flight. */
        if( ToriRSMapEd_ListenerPoll(listener, ToriRSMapEd_Busy(maped) ? 20 : 500) < 0 )
            return;
        /* At most every half second (the poll timeout): views that exited. */
        if( g_views.table )
            (void)LaunchSessions_Reap(g_views.table);
        /* Builds, RUN and the live link (torirs_maped_live.h): the sessions
         * only pump when their sockets are readable, so a build streaming
         * lines while every client is idle is advanced here. */
        ToriRSMapEd_Service(maped);
        /* The session's game server boot and session.json
         * (torirs_maped_session.h). */
        ToriRSMapEd_SessionService(maped);
        /* Logins (queued account cheats), checkpoints landing
         * (torirs_maped_accounts.h). */
        ToriRSMapEd_AccountsService(maped);
    }
}

int
main(
    int argc,
    char** argv)
{
    const char* content_dir = getenv("TORIRSMAPED_CONTENT_DIR");
    const char* repo_root = getenv("TORIRSMAPED_REPO_ROOT");
    const char* view_binary = getenv("TORIRSMAPED_VIEW_BINARY");
    const char* view_manifest = getenv("TORIRSMAPED_VIEW_MANIFEST");
    const char* live_dir = NULL;
    const char* revconfig = NULL;
    int read_only = 0;
    const char* port_file = NULL;
    int port = TORIRSMAPED_DEFAULT_PORT;
    struct ToriRSMapEdListener* listener;
    static struct ToriRSMapEd maped;

    if( !content_dir )
        content_dir = "OSRS-Content/osrs-content";
    if( !repo_root )
        repo_root = ".";

    for( int i = 1; i < argc; i++ )
    {
        if( strcmp(argv[i], "--content-dir") == 0 && i + 1 < argc )
            content_dir = argv[++i];
        else if( strcmp(argv[i], "--repo-root") == 0 && i + 1 < argc )
            repo_root = argv[++i];
        else if( strcmp(argv[i], "--view-binary") == 0 && i + 1 < argc )
            view_binary = argv[++i];
        else if( strcmp(argv[i], "--view-manifest") == 0 && i + 1 < argc )
            view_manifest = argv[++i];
        else if( strcmp(argv[i], "--live-dir") == 0 && i + 1 < argc )
            live_dir = argv[++i];
        else if( strcmp(argv[i], "--pack-revconfig") == 0 && i + 1 < argc )
            /* The world new records are made in (editor_alloc.h): a labelled
             * revision's (pack_revconfig_osrs243.ini) client takes none. */
            Editor_AllocSetPackRevconfig(argv[++i]);
        else if( strcmp(argv[i], "--revconfig") == 0 && i + 1 < argc )
            revconfig = argv[++i];
        else if( strcmp(argv[i], "--read-only") == 0 )
            read_only = 1;
        else if( strcmp(argv[i], "--verify-catalog") == 0 )
            /* Debug: once the session's saved catalog index is validated,
             * build one from nothing beside it and log every difference
             * (torirs_maped_catalog.h, TORIRSMAPED_CATALOG_PERSIST_VERIFY). */
            setenv("TORIRSMAPED_VERIFY_CATALOG", "1", 1);
        else if( strcmp(argv[i], "--lane") == 0 )
        {
            fprintf(stderr, "torirsmaped: --lane is gone: editor lanes were replaced by sessions -- open the "
                            "revconfig with --revconfig <name> (saves go to the content tree; build output to "
                            "build/sessions/<name>/)\n");
            return 1;
        }
        else if( strcmp(argv[i], "--port-file") == 0 && i + 1 < argc )
            port_file = argv[++i];
        else if( strcmp(argv[i], "--parent-pid") == 0 && i + 1 < argc )
            g_parent_pid = atoi(argv[++i]);
        else if( argv[i][0] >= '0' && argv[i][0] <= '9' )
            port = atoi(argv[i]);
        else
        {
            fprintf(
                stderr,
                "usage: torirsmaped [port] [--content-dir <dir>] [--repo-root <dir>] "
                "[--revconfig <name> [--read-only]] [--verify-catalog] "
                "[--view-binary <torirs> --view-manifest <editor.ini>] [--live-dir <dir>] "
                "[--pack-revconfig <pack_revconfig_<world>.ini>] [--port-file <path>] "
                "[--parent-pid <pid>]\n");
            return 1;
        }
    }
    if( repo_root[0] == '\0' )
        repo_root = NULL;
    if( revconfig )
    {
        /* The session's world is the revconfig's own pack revconfig. */
        static char pack_revconfig[256];
        if( !revconfig[0] || strlen(revconfig) > TORIRSMAPED_SESSION_WORLD_MAX || strchr(revconfig, '/')
            || strchr(revconfig, '\\') )
        {
            fprintf(stderr, "torirsmaped: --revconfig %s: not a revconfig name\n", revconfig);
            return 1;
        }
        snprintf(pack_revconfig, sizeof(pack_revconfig), "pack_revconfig_%s.ini", revconfig);
        Editor_AllocSetPackRevconfig(pack_revconfig);
    }
    else if( read_only )
    {
        fprintf(stderr, "torirsmaped: --read-only is a session's: give --revconfig <name> too\n");
        return 1;
    }
    /* The world --pack-revconfig names, read from the tree,
     * said on every start: which world, whether it takes client saves, and
     * where saves go. Without the flag that is NO world -- the tree's own
     * files -- and the line says so rather than leaving it to be found from
     * where the saves landed. A world not made yet is refused, not served
     * into the tree. */
    {
        char world_line[1400];

        if( Editor_AllocWorldDescribe(content_dir, world_line, sizeof(world_line)) == EDITOR_ALLOC_WORLD_UNMADE )
        {
            fprintf(stderr, "torirsmaped: %s\n", world_line);
            write_refusal(port_file, world_line);
            return 1;
        }
        fprintf(stderr, "torirsmaped: %s\n", world_line);
    }
    Editor_AllocSetActiveWorld(content_dir);

#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN); /* Windows has no SIGPIPE: a send to a gone peer fails */
#endif
    signal(SIGTERM, daemon_on_stop);
    signal(SIGINT, daemon_on_stop);
#ifdef SIGHUP
    /* The terminal or the shell that started it went away: close as for
     * SIGTERM, or the session's game server outlives it as an orphan. */
    signal(SIGHUP, daemon_on_stop);
#endif

    /* Bound before the tree is opened (the header's rule); the listener
     * touches the server only from its first poll. */
    listener = ToriRSMapEd_ListenerOpen(&maped, port, "torirsmaped");
    if( !listener )
        return 1;
    /* Port 0 asked the kernel for one: everything below says the real one. */
    port = ToriRSMapEd_ListenerPort(listener);
    /* A session's port is said once the session is open: a window must not
     * dial a server that is about to refuse its revconfig and leave (it joins
     * the live session the refusal names instead). */
    if( port_file && !revconfig && !write_port_file(port_file, port) )
    {
        fprintf(stderr, "torirsmaped: --port-file %s: %s\n", port_file, strerror(errno));
        return 1;
    }

    /* Builds, the session's servers and the play client start through this
     * platform's spawner (posix_spawn, or CreateProcess in a job object), and
     * end with this process however it ends: a SIGKILLed editor server's
     * game server must not hold the session's ports with nobody to stop it. */
    LaunchSessions_EndChildrenWithParent(1);
    ToriRSMapEd_SetSpawner(LaunchSessions_SystemSpawner());
    /* The window that started this server is driven by an agent: so are the
     * play clients this server starts ("-": it listens without a port file). */
    {
        const char* play_agent = getenv(TORIRSMAPED_PLAY_AGENT_ENV);
        if( play_agent && play_agent[0] )
            ToriRSMapEd_PlayAgentFollow(strcmp(play_agent, "-") == 0 ? "" : play_agent);
    }
    if( revconfig && repo_root )
    {
        /* An editor session (torirs_maped_session.h): its folder is the live
         * dir every build writes and every server it starts runs from, its
         * ports are allocated, and its revconfig is locked to this server. */
        static struct ToriRSMapEdSessionInfo session;
        char why[1400];
        char number[16];

        if( live_dir )
        {
            fprintf(stderr, "torirsmaped: --live-dir with --revconfig: a session's live dir is its session folder\n");
            return 1;
        }
        if( !ToriRSMapEdSession_Prepare(&session, repo_root, content_dir, revconfig, port, read_only, why,
                sizeof(why)) )
        {
            fprintf(stderr, "torirsmaped: revconfig %s: %s\n", revconfig, why);
            write_refusal(port_file, why);
            return 3;
        }
        setenv("TORIRSMAPED_LIVE_DIR", session.dir, 1);
        session_tools_beside_self();
        snprintf(number, sizeof(number), "%d", session.ports[TORIRSMAPED_SESSION_PORT_GAME]);
        setenv("TORIRSMAPED_LIVE_GAME_PORT", number, 1);
        snprintf(number, sizeof(number), "%d", session.ports[TORIRSMAPED_SESSION_PORT_JS5]);
        setenv("TORIRSMAPED_LIVE_JS5_PORT", number, 1);
        snprintf(number, sizeof(number), "%d", session.ports[TORIRSMAPED_SESSION_PORT_IO]);
        setenv("TORIRSMAPED_LIVE_IO_PORT", number, 1);
        snprintf(number, sizeof(number), "%d", session.ports[TORIRSMAPED_SESSION_PORT_DEBUG]);
        setenv("TORIRSMAPED_LIVE_DEBUG_PORT", number, 1);
        setenv("TORIRSMAPED_LIVE_DEBUG_TOKEN", session.debug_token, 1);
        if( !ToriRSMapEd_OpenSession(&maped, &session, why, sizeof(why)) )
        {
            /* The revconfig has a live session already: a second editor
             * SERVER on it is refused, but the window that started this one
             * joins that session instead (its port in the refusal file). */
            int const join = ToriRSMapEdSession_LivePort(&session);
            char said[1500];
            fprintf(stderr, "torirsmaped: %s\n", why);
            if( join > 0 )
            {
                snprintf(said, sizeof(said), "join=%d\n%s", join, why);
                fprintf(stderr, "torirsmaped: the window joins that session (its editor server on 127.0.0.1:%d)\n",
                    join);
            }
            else
                snprintf(said, sizeof(said), "%s", why);
            write_refusal(port_file, said);
            return 3;
        }
        if( port_file && !write_port_file(port_file, port) )
        {
            fprintf(stderr, "torirsmaped: --port-file %s: %s\n", port_file, strerror(errno));
            return 1;
        }
        fprintf(stderr,
            "torirsmaped: session %s%s: folder %s, ports game %d js5 %d io %d debug %d (ports.ini, session.json)\n",
            session.world, session.read_only ? " (read-only)" : "", session.dir,
            session.ports[TORIRSMAPED_SESSION_PORT_GAME], session.ports[TORIRSMAPED_SESSION_PORT_JS5],
            session.ports[TORIRSMAPED_SESSION_PORT_IO], session.ports[TORIRSMAPED_SESSION_PORT_DEBUG]);
    }
    else
    {
        /* A server over a bare tree (no revconfig): --live-dir beats
         * $TORIRSMAPED_LIVE_DIR (which Open reads) for BUILD, RUN and the
         * live link. */
        if( live_dir )
            setenv("TORIRSMAPED_LIVE_DIR", live_dir, 1);
        ToriRSMapEd_Open(&maped, content_dir, repo_root);
    }
    daemon_views_bind(&maped, view_binary, view_manifest, port);

    fprintf(
        stderr,
        "torirsmaped: serving %s on 127.0.0.1:%d%s\n",
        content_dir,
        port,
        repo_root ? "" : " (baking disabled)");

    serve_forever(&maped, listener);

    /* The editor is gone (or a stop was asked): end cleanly, but end. The
     * window that started this server waits 3 s for it and then lets it go
     * (EditorServerChild_Leave: it may serve windows that joined), so from
     * here nothing else would ever stop a close that hangs; on Windows a
     * server outlived its editor after `quit` (2026-12-13) and had to be
     * stopped by pid. Its children are in jobs that end with it. */
    stop_watchdog_arm(TORIRSMAPED_STOP_LIMIT_S);
    ToriRSMapEd_ListenerClose(listener);
    ToriRSMapEd_Close(&maped);
    return 0;
}
