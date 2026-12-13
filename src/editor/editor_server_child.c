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

/** How long a child has to say its port before the editor gives up on it. */
#define CHILD_PORT_TIMEOUT_MS (2 * 60 * 1000)

static int
file_exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

int
EditorServerChild_FindBinary(
    char* out,
    size_t out_size)
{
    const char* env = getenv("TORIRS_MAPED_BINARY");
    char own[1024];
    char* slash;

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( env && env[0] )
    {
        if( !file_exists(env) )
        {
            TORIRS_ERR("editor: TORIRS_MAPED_BINARY=%s does not exist\n", env);
            return 0;
        }
        snprintf(out, out_size, "%s", env);
        return 1;
    }
    if( LaunchSessions_OwnBinaryPath("torirs", own, (int)sizeof(own)) != 0 )
        return 0;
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
    slash[1] = '\0';
#ifdef _WIN32
    snprintf(out, out_size, "%storirsmaped.exe", own);
#else
    snprintf(out, out_size, "%storirsmaped", own);
#endif
    if( !file_exists(out) )
    {
        out[0] = '\0';
        return 0;
    }
    return 1;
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
    if( mode && strcmp(mode, "child") == 0 )
        TORIRS_ERR("editor: TORIRS_MAPED_SERVER=child, but no torirsmaped was found (set TORIRS_MAPED_BINARY); "
                   "the editor server runs inside the editor this session\n");
    else
        TORIRS_LOG("editor: no torirsmaped beside this binary (or TORIRS_MAPED_BINARY): the editor server runs "
                   "inside the editor this session, and a save or a build stalls the window\n");
    return 0;
#endif
}

int
EditorServerChild_Start(
    struct EditorServerChild* child,
    const char* binary,
    const char* content_dir,
    const char* repo_root,
    const char* pack_revconfig,
    const char* lane)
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

    /* Beside the lanes, in the build folder the editor already writes. */
    child_mkdir("build");
    child_mkdir("build/maped_server");
    snprintf(child->port_file, sizeof(child->port_file), "build/maped_server/editor_%d.port", (int)child_getpid());
    snprintf(child->log_path, sizeof(child->log_path), "build/maped_server/editor_%d.log", (int)child_getpid());
    remove(child->port_file);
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
    if( pack_revconfig && pack_revconfig[0] )
    {
        argv[argc++] = (char*)"--pack-revconfig";
        argv[argc++] = (char*)pack_revconfig;
    }
    if( lane && lane[0] )
    {
        argv[argc++] = (char*)"--lane";
        argv[argc++] = (char*)lane;
    }
    argv[argc] = NULL;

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
    assert(child->pid > 0);
    if( child->port > 0 )
        return child->port;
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
    /* SIGTERM: the daemon leaves its loop and closes the tree, stopping a
     * lane's servers it started (on Windows the spawner terminates it, and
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
