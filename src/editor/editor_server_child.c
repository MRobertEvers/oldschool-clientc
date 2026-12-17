#include "editor_server_child.h"

#include "platform/launch_sessions.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define child_mkdir(path) _mkdir(path)
#define child_getpid() _getpid()
#define child_environ _environ
#ifndef SIGKILL
#define SIGKILL 9
#endif
#else
#include <unistd.h>
extern char** environ;
#define child_mkdir(path) mkdir(path, 0755)
#define child_getpid() getpid()
#define child_environ environ
#endif

/* This process's arguments (EditorServerChild_SetArgv, below). */
static int g_argc;
static char** g_argv;

/** How long a child has to say its port before the editor gives up on it. */
#define CHILD_PORT_TIMEOUT_MS (2 * 60 * 1000)

/** 1 when `path` is a file this process could start: a regular file (on
 *  POSIX, executable). Not a directory: `./src/torirs` run from the
 *  repository found `src/torirsmaped` -- the SOURCE folder -- beside itself,
 *  tried to start it ("Permission denied"), and left the editor off. */
static int
file_runnable(const char* path)
{
    struct stat st;
    if( stat(path, &st) != 0 || !S_ISREG(st.st_mode) )
        return 0;
#ifdef _WIN32
    return 1;
#else
    return access(path, X_OK) == 0;
#endif
}

int
EditorServerChild_FindBinaryBeside(
    const char* own_path,
    char* out,
    size_t out_size)
{
    char own[1024];
    char* slash;
    /* A dev build's own object folder first: `make PLATFORM_OBJ_BASE=bse
     * PLATFORM_TARGET=torirs_bse.exe` links src/torirs_bse.exe and
     * src/bse_opt/torirsmaped.exe, so the stem after "torirs_" names the
     * folder, and that build's server is the one that matches this client.
     * Then beside the binary (a package), then the default object folders. */
    char stem[256];
    char base[256];
    const char* folders[6];
    int folder_count = 0;
    char stem_opt[300];
    char stem_plain[300];
    char build_stem_opt[300];

    assert(own_path);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    snprintf(own, sizeof(own), "%s", own_path);
    slash = strrchr(own, '/');
#ifdef _WIN32
    {
        char* back = strrchr(own, '\\');
        if( !slash || (back && back > slash) )
            slash = back;
    }
#endif
    if( !slash )
        return 0;
    snprintf(base, sizeof(base), "%s", slash + 1);
    slash[1] = '\0';
    {
        size_t const length = strlen(base);
        if( length > 4 && strcmp(base + length - 4, ".exe") == 0 )
            base[length - 4] = '\0';
    }
    stem[0] = '\0';
    if( strncmp(base, "torirs_", 7) == 0 && base[7] )
        snprintf(stem, sizeof(stem), "%s", base + 7);
    if( stem[0] )
    {
        snprintf(stem_opt, sizeof(stem_opt), "%s_opt/", stem);
        snprintf(stem_plain, sizeof(stem_plain), "%s/", stem);
        snprintf(build_stem_opt, sizeof(build_stem_opt), "build_%s_opt/", stem);
        folders[folder_count++] = stem_opt;
    }
    folders[folder_count++] = "";
    if( stem[0] )
    {
        folders[folder_count++] = stem_plain;
        folders[folder_count++] = build_stem_opt;
    }
#ifdef _WIN32
    folders[folder_count++] = "build_win64_opt/";
#endif
    folders[folder_count++] = "build_opt/";
    for( int i = 0; i < folder_count; i++ )
    {
#ifdef _WIN32
        snprintf(out, out_size, "%s%storirsmaped.exe", own, folders[i]);
#else
        snprintf(out, out_size, "%s%storirsmaped", own, folders[i]);
#endif
        if( file_runnable(out) )
            return 1;
    }
    out[0] = '\0';
    return 0;
}

int
EditorServerChild_FindBinary(
    char* out,
    size_t out_size)
{
    const char* env = getenv("TORIRS_MAPED_BINARY");
    char own[1024];

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( env && env[0] )
    {
        if( !file_runnable(env) )
        {
            TORIRS_ERR("editor: TORIRS_MAPED_BINARY=%s is not an executable file\n", env);
            return 0;
        }
        snprintf(out, out_size, "%s", env);
        return 1;
    }
    if( LaunchSessions_OwnBinaryPath("torirs", own, (int)sizeof(own)) != 0 )
        return 0;
    return EditorServerChild_FindBinaryBeside(own, out, out_size);
}

int
EditorServerChild_Wanted(
    char* binary,
    size_t binary_size)
{
    const char* mode = getenv("TORIRS_MAPED_SERVER");

    assert(binary);
#if defined(__EMSCRIPTEN__)
    (void)mode;
    binary[0] = '\0';
    return 0;
#else
    if( mode && strcmp(mode, "embed") == 0 )
    {
        binary[0] = '\0';
        return 0;
    }
    if( EditorServerChild_FindBinary(binary, binary_size) )
        return 1;
    /* No silent fallback: an embedded server is not a session (no game
     * server, no debugger, no session folder), so the caller says so and
     * leaves the editor off unless TORIRS_MAPED_SERVER=embed asked for it. */
    binary[0] = '\0';
    return 1;
#endif
}

/** 1 when this window is driven through an agent port: --agent-port or
 *  --agent-port-file among its arguments, or TORIRS_AGENT_PORT[_FILE] in its
 *  environment (read before the agent server takes them back). The file, when
 *  one is named, in `out_file`. */
static int
child_agent_args(const char** out_file)
{
    const char* agent_port = getenv("TORIRS_AGENT_PORT");
    const char* agent_file = getenv("TORIRS_AGENT_PORT_FILE");

    assert(out_file);
    for( int i = 1; g_argv && i + 1 < g_argc; i++ )
    {
        if( strcmp(g_argv[i], "--agent-port") == 0 )
            agent_port = g_argv[i + 1];
        else if( strcmp(g_argv[i], "--agent-port-file") == 0 )
            agent_file = g_argv[i + 1];
    }
    *out_file = agent_file && agent_file[0] ? agent_file : NULL;
    return (agent_port && agent_port[0]) || (agent_file && agent_file[0]);
}

int
EditorServerChild_AgentDriven(void)
{
    const char* file;
    return child_agent_args(&file);
}

int
EditorServerChild_Start(
    struct EditorServerChild* child,
    const char* binary,
    const char* content_dir,
    const char* repo_root,
    const char* pack_revconfig,
    int read_only)
{
    struct LaunchSessions_Spawner const* spawner = LaunchSessions_SystemSpawner();
    char parent[32];
    char* argv[20];
    int argc = 0;
    int result;

    assert(child);
    assert(binary);
    assert(content_dir);
    memset(child, 0, sizeof(*child));
    if( !spawner )
    {
        TORIRS_ERR("editor: this platform cannot start the editor server as a child\n");
        return 0;
    }

    /* In the build folder the editor already writes (the session folders
     * are its siblings). */
    child_mkdir("build");
    child_mkdir("build/maped_server");
    /* A window's later servers (File > Open revconfig in place) get names of
     * their own: the server it left may still be writing the first log. */
    {
        static int started;
        char suffix[16] = "";
        if( started > 0 )
            snprintf(suffix, sizeof(suffix), "_%d", started);
        started++;
        snprintf(child->port_file, sizeof(child->port_file), "build/maped_server/editor_%d%s.port",
            (int)child_getpid(), suffix);
        snprintf(child->log_path, sizeof(child->log_path), "build/maped_server/editor_%d%s.log", (int)child_getpid(),
            suffix);
    }
    remove(child->port_file);
    {
        char refused[1100];
        snprintf(refused, sizeof(refused), "%s.refused", child->port_file);
        remove(refused);
    }
    snprintf(parent, sizeof(parent), "%d", (int)child_getpid());

    argv[argc++] = (char*)binary;
    argv[argc++] = (char*)"0";
    argv[argc++] = (char*)"--port-file";
    argv[argc++] = child->port_file;
    argv[argc++] = (char*)"--parent-pid";
    argv[argc++] = parent;
    argv[argc++] = (char*)"--content-dir";
    argv[argc++] = (char*)content_dir;
    /* '' disables baking in the daemon, which is what NULL meant embedded. */
    argv[argc++] = (char*)"--repo-root";
    argv[argc++] = (char*)(repo_root ? repo_root : "");
    /* A revconfig's pack (pack_revconfig_<world>.ini) opens a SESSION on that
     * world (torirsmaped/torirs_maped_session.h): its folder, its ports, its
     * game server. Any other pack revconfig is served as before. */
    if( pack_revconfig && pack_revconfig[0] )
    {
        size_t const length = strlen(pack_revconfig);
        if( strncmp(pack_revconfig, "pack_revconfig_", 15) == 0 && length > 15 + 4
            && strcmp(pack_revconfig + length - 4, ".ini") == 0 && length - 19 < sizeof(child->world)
            && repo_root && repo_root[0] )
        {
            snprintf(child->world, sizeof(child->world), "%.*s", (int)(length - 19), pack_revconfig + 15);
            argv[argc++] = (char*)"--revconfig";
            argv[argc++] = child->world;
            if( read_only )
                argv[argc++] = (char*)"--read-only";
        }
        else
        {
            argv[argc++] = (char*)"--pack-revconfig";
            argv[argc++] = (char*)pack_revconfig;
        }
    }
    argv[argc] = NULL;

    /* The play clients the session starts are this editor's own binary (the
     * server's default would be its own executable, torirsmaped): said once
     * in the environment the child inherits, unless the user said another. */
    if( !getenv("TORIRSMAPED_LIVE_PLAY_BIN") )
    {
        char own[1024];
        if( LaunchSessions_OwnBinaryPath(g_argv ? g_argv[0] : "torirs", own, (int)sizeof(own)) == 0 )
        {
#ifdef _WIN32
            char assignment[1100];
            snprintf(assignment, sizeof(assignment), "TORIRSMAPED_LIVE_PLAY_BIN=%s", own);
            _putenv(assignment);
#else
            setenv("TORIRSMAPED_LIVE_PLAY_BIN", own, 1);
#endif
        }
    }

    /* This window is driven through an agent port (--agent-port, or
     * TORIRS_AGENT_PORT): so are the play clients the session starts. The
     * agent server listens only after the boot that starts this child, so
     * the window's own arguments say it (torirs_maped_live.h
     * TORIRSMAPED_PLAY_AGENT_ENV; "-" is a port without a file). */
    {
        const char* agent_file = NULL;
        if( child_agent_args(&agent_file) )
        {
            char assignment[1100];
            snprintf(assignment, sizeof(assignment), "TORIRSMAPED_PLAY_AGENT_FILE=%s",
                agent_file && agent_file[0] ? agent_file : "-");
#ifdef _WIN32
            _putenv(assignment);
#else
            setenv("TORIRSMAPED_PLAY_AGENT_FILE", assignment + strlen("TORIRSMAPED_PLAY_AGENT_FILE="), 1);
#endif
        }
    }

    result = spawner->spawn(spawner->context, argv, child_environ, child->log_path, 0, &child->pid,
        &child->process_group);
    if( result != 0 )
    {
        TORIRS_ERR("editor: could not start the editor server %s: %s\n", binary, strerror(result));
        memset(child, 0, sizeof(*child));
        return 0;
    }
    child->started_ms = LaunchSessions_MonotonicMs(NULL);
    TORIRS_REPORT("editor: started the editor server %s as pid %d (log %s)\n", binary, child->pid, child->log_path);
    return 1;
}

int
EditorServerChild_Port(struct EditorServerChild* child)
{
    struct LaunchSessions_Spawner const* spawner = LaunchSessions_SystemSpawner();
    FILE* in;
    int exit_code = 0;
    int signal_number = 0;

    assert(child);
    if( child->port > 0 )
        return child->port;
    assert(child->pid > 0);
    in = fopen(child->port_file, "rb");
    if( in )
    {
        int port = 0;
        if( fscanf(in, "%d", &port) == 1 && port > 0 )
            child->port = port;
        fclose(in);
        if( child->port > 0 )
        {
            remove(child->port_file);
            return child->port;
        }
    }
    if( spawner->reap_child(spawner->context, child->pid, 0, &exit_code, &signal_number) )
    {
        char refusal[1400];
        /* Its revconfig has a live session: this window joins it (one
         * editor server, one game server, several windows). */
        if( EditorServerChild_Refusal(child, refusal, sizeof(refusal)) && strncmp(refusal, "join=", 5) == 0
            && atoi(refusal + 5) > 0 )
        {
            child->port = atoi(refusal + 5);
            child->joined = 1;
            TORIRS_REPORT("editor: revconfig %s is open in another window: this window joins its session (editor "
                          "server on 127.0.0.1:%d)\n",
                child->world, child->port);
            child->pid = 0;
            return child->port;
        }
        if( !EditorServerChild_Refusal(child, NULL, 0) )
            TORIRS_ERR("editor: the editor server (pid %d) exited (code %d, signal %d) before it listened; see %s\n",
                child->pid, exit_code, signal_number, child->log_path);
        child->pid = 0;
        return -1;
    }
    if( LaunchSessions_MonotonicMs(NULL) - child->started_ms > CHILD_PORT_TIMEOUT_MS )
    {
        TORIRS_ERR("editor: the editor server (pid %d) did not listen within %d s; see %s\n", child->pid,
            CHILD_PORT_TIMEOUT_MS / 1000, child->log_path);
        EditorServerChild_Stop(child);
        return -1;
    }
    return 0;
}

void
EditorServerChild_Stop(struct EditorServerChild* child)
{
    struct LaunchSessions_Spawner const* spawner = LaunchSessions_SystemSpawner();
    int exit_code = 0;
    int signal_number = 0;
    int64_t until;

    /* null-sentinel: a teardown, like free(NULL) */
    if( !child || child->pid <= 0 )
        return;
    /* SIGTERM: the daemon leaves its loop and closes the tree, stopping the
     * session's servers it started (on Windows the spawner terminates it, and
     * its own job objects end what it started). */
    (void)spawner->signal_process(spawner->context, child->pid, SIGTERM);
    until = LaunchSessions_MonotonicMs(NULL) + 3000;
    while( !spawner->reap_child(spawner->context, child->pid, 0, &exit_code, &signal_number) )
    {
        if( LaunchSessions_MonotonicMs(NULL) > until )
        {
            (void)spawner->signal_process(spawner->context, child->pid, SIGKILL);
            (void)spawner->reap_child(spawner->context, child->pid, 1, &exit_code, &signal_number);
            break;
        }
#ifdef _WIN32
        Sleep(20);
#else
        usleep(20 * 1000);
#endif
    }
    TORIRS_REPORT("editor: the editor server (pid %d) stopped\n", child->pid);
    remove(child->port_file);
    child->pid = 0;
}

void
EditorServerChild_Leave(struct EditorServerChild* child)
{
    struct LaunchSessions_Spawner const* spawner = LaunchSessions_SystemSpawner();
    int exit_code = 0;
    int signal_number = 0;
    int64_t const until = LaunchSessions_MonotonicMs(NULL) + 3000;

    /* null-sentinel: a teardown, like free(NULL) */
    if( !child || child->pid <= 0 )
        return;
    /* This window said BYE: a server with no other window ends itself
     * (cleanly: the game server stopped, session.json removed). */
    while( !spawner->reap_child(spawner->context, child->pid, 0, &exit_code, &signal_number) )
    {
        if( LaunchSessions_MonotonicMs(NULL) > until )
        {
            /* Still up: other windows joined it. It is theirs now; it ends
             * when the last of them closes (its own rule). */
            (void)LaunchSessions_DetachChild(child->pid);
            TORIRS_REPORT("editor: the editor server (pid %d) is left running: it stays for any other window in its "
                          "session and ends itself when none is left\n",
                child->pid);
            child->pid = 0;
            return;
        }
#ifdef _WIN32
        Sleep(20);
#else
        usleep(20 * 1000);
#endif
    }
    TORIRS_REPORT("editor: the editor server (pid %d) stopped with this window, the last in its session\n",
        child->pid);
    remove(child->port_file);
    child->pid = 0;
}

int
EditorServerChild_Refusal(
    const struct EditorServerChild* child,
    char* out,
    size_t out_size)
{
    char path[1100];
    char text[1400];
    FILE* in;
    size_t got;

    assert(child);
    if( !child->port_file[0] )
        return 0;
    snprintf(path, sizeof(path), "%s.refused", child->port_file);
    in = fopen(path, "rb");
    if( !in )
        return 0;
    got = fread(text, 1, sizeof(text) - 1, in);
    fclose(in);
    text[got] = '\0';
    while( got > 0 && (text[got - 1] == '\n' || text[got - 1] == '\r') )
        text[--got] = '\0';
    if( out )
        snprintf(out, out_size, "%s", text);
    return 1;
}

/* File > Open revconfig's request (EditorServerChild_RequestSwap), taken by
 * the app once a frame. One process, one editor: a plain static. */
static char g_swap_world[64];

void
EditorServerChild_RequestSwap(const char* world)
{
    assert(world);
    assert(world[0]);
    snprintf(g_swap_world, sizeof(g_swap_world), "%s", world);
}

int
EditorServerChild_TakeSwap(
    char* out,
    size_t out_size)
{
    assert(out);
    if( !g_swap_world[0] )
        return 0;
    snprintf(out, out_size, "%s", g_swap_world);
    g_swap_world[0] = '\0';
    return 1;
}

/* ---- the relaunch (File > Open revconfig) --------------------------------- */

/* The arguments of the process to start at exit: built when it is asked. */
static char* g_relaunch_argv[128];
static int g_relaunch_argc;
static char g_relaunch_revconfig[1400];
static char g_relaunch_binary[1024];

void
EditorServerChild_SetArgv(
    int argc,
    char** argv)
{
    assert(argc >= 1);
    assert(argv);
    g_argc = argc;
    g_argv = argv;
}

#if !defined(__EMSCRIPTEN__)
static void
relaunch_now(void)
{
#ifdef _WIN32
    static char command[32768];
    size_t used = 0;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;

    /* One command line, each argument quoted (the MSVC rules: backslashes
     * before a quote doubled, the quote escaped). */
    for( int i = 0; i < g_relaunch_argc; i++ )
    {
        const char* arg = i == 0 ? g_relaunch_binary : g_relaunch_argv[i];
        int backslashes = 0;
        if( used + strlen(arg) * 2 + 4 >= sizeof(command) )
            return;
        if( i )
            command[used++] = ' ';
        command[used++] = '"';
        for( const char* c = arg; *c; c++ )
        {
            if( *c == '\\' )
            {
                backslashes++;
                command[used++] = '\\';
                continue;
            }
            if( *c == '"' )
            {
                for( int b = 0; b < backslashes + 1; b++ )
                    command[used++] = '\\';
            }
            backslashes = 0;
            command[used++] = *c;
        }
        for( int b = 0; b < backslashes; b++ )
            command[used++] = '\\';
        command[used++] = '"';
    }
    command[used] = '\0';
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    memset(&process, 0, sizeof(process));
    /* Out of any job this editor runs in (a job that kills its members when
     * its owner goes would take the new editor with the old one); a job that
     * refuses breakaway keeps it. Handles inherited: its output goes where
     * this one's went. */
    if( !CreateProcessA(NULL, command, NULL, NULL, TRUE, CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &startup, &process)
        && !CreateProcessA(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process) )
    {
        fprintf(stderr, "editor: the editor did not start again on %s (error %lu)\n", g_relaunch_revconfig,
            (unsigned long)GetLastError());
        return;
    }
    fprintf(stderr, "editor: started again as pid %lu on %s\n", (unsigned long)process.dwProcessId,
        g_relaunch_revconfig);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
#else
    pid_t const pid = fork();
    if( pid == 0 )
    {
        /* Its own session: nothing that ends this process's group ends it. */
        (void)setsid();
        g_relaunch_argv[0] = g_relaunch_binary;
        execv(g_relaunch_binary, g_relaunch_argv);
        _exit(127);
    }
    if( pid < 0 )
        fprintf(stderr, "editor: the editor did not start again on %s: %s\n", g_relaunch_revconfig, strerror(errno));
    else
        fprintf(stderr, "editor: started again as pid %d on %s\n", (int)pid, g_relaunch_revconfig);
#endif
}
#endif

int
EditorServerChild_RelaunchAtExit(const char* client_revconfig)
{
    assert(client_revconfig);
#if defined(__EMSCRIPTEN__)
    (void)client_revconfig;
    return 0;
#else
    if( !g_argv )
        return 0;
    if( LaunchSessions_OwnBinaryPath(g_argv[0], g_relaunch_binary, (int)sizeof(g_relaunch_binary)) != 0 )
        return 0;
    snprintf(g_relaunch_revconfig, sizeof(g_relaunch_revconfig), "%s", client_revconfig);
    g_relaunch_argc = 0;
    for( int i = 0; i < g_argc && g_relaunch_argc < (int)(sizeof(g_relaunch_argv) / sizeof(g_relaunch_argv[0])) - 3;
         i++ )
    {
        /* The revconfig given before is the one being closed. */
        if( strcmp(g_argv[i], "--revconfig-cache") == 0 && i + 1 < g_argc )
        {
            i++;
            continue;
        }
        g_relaunch_argv[g_relaunch_argc++] = g_argv[i];
    }
    g_relaunch_argv[g_relaunch_argc++] = (char*)"--revconfig-cache";
    g_relaunch_argv[g_relaunch_argc++] = g_relaunch_revconfig;
    g_relaunch_argv[g_relaunch_argc] = NULL;
    {
        static int registered;
        if( !registered && atexit(relaunch_now) != 0 )
            return 0;
        registered = 1;
    }
    return 1;
#endif
}
