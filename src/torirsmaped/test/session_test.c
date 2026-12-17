/*
 * Editor sessions (torirsmaped/torirs_maped_session.h): the session folder's
 * name, the lock one session per revconfig holds (and a dead holder's lock
 * taken over), allocated ports, two sessions side by side, and the state
 * files other tools read.
 *
 *   session_test <scratch dir>
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "editor/editor_host.h"
#include "torirsmaped/torirs_maped_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir_one(path) _mkdir(path)
#else
#include <unistd.h>
#define mkdir_one(path) mkdir(path, 0755)
#endif

static int g_failed;
static int g_checks;

static void
check(
    int ok,
    const char* what)
{
    g_checks++;
    if( !ok )
    {
        g_failed++;
        printf("FAIL %s\n", what);
    }
    else
        printf("ok   %s\n", what);
}

static int
file_contains(
    const char* path,
    const char* needle)
{
    static char text[65536];
    FILE* file = fopen(path, "rb");
    size_t got;
    if( !file )
        return 0;
    got = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[got] = '\0';
    return strstr(text, needle) != NULL;
}

static int
exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void
write_text(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");
    if( !file )
        return;
    fputs(text, file);
    fclose(file);
}

int
main(
    int argc,
    char** argv)
{
    char repo[1024];
    char own[1200];
    char other[1200];
    char dir_own[1024];
    char dir_other[1024];
    char dir_again[1024];
    char why[1024];
    char path[1400];

    if( argc != 2 )
    {
        fprintf(stderr, "usage: session_test <scratch dir>\n");
        return 2;
    }
    snprintf(repo, sizeof(repo), "%s", argv[1]);
    /* A repository with its own content tree, and a second tree elsewhere
     * (an agent's private copy). */
    snprintf(path, sizeof(path), "%s/OSRS-Content", repo);
    mkdir_one(path);
    snprintf(own, sizeof(own), "%s/OSRS-Content/osrs-content", repo);
    mkdir_one(own);
    snprintf(other, sizeof(other), "%s/private-content", repo);
    mkdir_one(other);

    /* ---- the folder's name ------------------------------------------- */
    check(ToriRSMapEdSession_DirFor(repo, own, "torirs", dir_own, sizeof(dir_own), why, sizeof(why)),
        "the repository's own tree has a session folder");
    check(strstr(dir_own, "/build/sessions/torirs") != NULL && strchr(strrchr(dir_own, '/'), '@') == NULL,
        "the repository's own tree: build/sessions/<world>");
    check(ToriRSMapEdSession_DirFor(repo, other, "torirs", dir_other, sizeof(dir_other), why, sizeof(why)),
        "another tree has a session folder");
    check(strstr(dir_other, "/build/sessions/torirs@") != NULL, "another tree: build/sessions/<world>@<hash>");
    check(strcmp(dir_own, dir_other) != 0, "two trees never share a session folder");
    snprintf(path, sizeof(path), "%s/./private-content/", repo);
    check(ToriRSMapEdSession_DirFor(repo, path, "torirs", dir_again, sizeof(dir_again), why, sizeof(why))
              && strcmp(dir_again, dir_other) == 0,
        "one tree spelled two ways is one folder");
    snprintf(path, sizeof(path), "%s/no-such-tree", repo);
    check(!ToriRSMapEdSession_DirFor(repo, path, "torirs", dir_again, sizeof(dir_again), why, sizeof(why))
              && strstr(why, "does not exist") != NULL,
        "a tree that does not exist is refused with the reason");

    /* ---- ports --------------------------------------------------------- */
    {
        int ports[TORIRSMAPED_SESSION_PORT_COUNT];
        int distinct = 1;
        check(ToriRSMapEdSession_AllocPorts(ports, TORIRSMAPED_SESSION_PORT_COUNT, why, sizeof(why)),
            "four free loopback ports are allocated");
        for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
        {
            if( ports[i] <= 0 || ports[i] > 65535 )
                distinct = 0;
            for( int j = 0; j < i; j++ )
                if( ports[i] == ports[j] )
                    distinct = 0;
        }
        check(distinct, "the allocated ports are real and all differ");
    }

    /* ---- two sessions side by side -------------------------------------- */
    {
        static struct ToriRSMapEdSessionInfo a;
        static struct ToriRSMapEdSessionInfo b;
        struct ToriRSMapEdSessionState state;
        int overlap = 0;

        check(ToriRSMapEdSession_Prepare(&a, repo, own, "torirs", 47401, 0, why, sizeof(why)),
            "session torirs is prepared");
        check(ToriRSMapEdSession_Prepare(&b, repo, own, "torirs_extras", 47402, 1, why, sizeof(why)),
            "session torirs_extras is prepared beside it");
        check(strcmp(a.dir, b.dir) != 0, "two revconfigs have two session folders");
        for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
            for( int j = 0; j < TORIRSMAPED_SESSION_PORT_COUNT; j++ )
                if( a.ports[i] == b.ports[j] )
                    overlap = 1;
        check(!overlap, "two sessions' ports do not collide");
        check(strlen(a.debug_token) == TORIRSMAPED_SESSION_TOKEN_LEN && strcmp(a.debug_token, b.debug_token) != 0,
            "each session has its own 64-character debug token");
        snprintf(path, sizeof(path), "%s/logs", a.dir);
        check(exists(path), "the session folder and its logs/ exist");

        memset(&state, 0, sizeof(state));
        state.maped_pid = 1234;
        state.server_pid = 5678;
        state.pair_generation = 3;
        state.server_state = "running";
        check(ToriRSMapEdSession_WriteState(&a, &state), "the state files are written");
        snprintf(path, sizeof(path), "%s/session.json", a.dir);
        {
            char game[64];
            snprintf(game, sizeof(game), "\"game\": %d", a.ports[TORIRSMAPED_SESSION_PORT_GAME]);
            check(file_contains(path, game), "session.json names the game port");
        }
        check(file_contains(path, a.debug_token), "session.json carries the debug token");
        check(file_contains(path, "\"world\": \"torirs\""), "session.json names the revconfig");
        check(file_contains(path, "\"pair_generation\": 3") && file_contains(path, "\"torirsserver\": 5678"),
            "session.json names the pair generation and the game server's pid");
        check(file_contains(path, "\"read_only\": false"), "session.json says whether it is read-only");
#ifndef _WIN32
        {
            struct stat st;
            check(stat(path, &st) == 0 && (st.st_mode & 077) == 0, "session.json is owner-only");
        }
#endif
        snprintf(path, sizeof(path), "%s/ports.ini", a.dir);
        {
            char line[64];
            snprintf(line, sizeof(line), "debug = %d", a.ports[TORIRSMAPED_SESSION_PORT_DEBUG]);
            check(file_contains(path, line), "ports.ini names the debug port");
        }
        ToriRSMapEdSession_Ended(&a);
        snprintf(path, sizeof(path), "%s/session.json", a.dir);
        check(!exists(path), "an ended session leaves no session.json for a tool to find");

        /* ---- the environment pins a port (a test's own range) ------------ */
        {
            static struct ToriRSMapEdSessionInfo pinned;
#ifdef _WIN32
            _putenv("TORIRSMAPED_LIVE_GAME_PORT=47410");
#else
            setenv("TORIRSMAPED_LIVE_GAME_PORT", "47410", 1);
#endif
            check(ToriRSMapEdSession_Prepare(&pinned, repo, own, "torirs", 47401, 0, why, sizeof(why))
                      && pinned.ports[TORIRSMAPED_SESSION_PORT_GAME] == 47410
                      && pinned.ports[TORIRSMAPED_SESSION_PORT_DEBUG] != 47410,
                "a port the environment pins is kept; the others are allocated");
#ifdef _WIN32
            _putenv("TORIRSMAPED_LIVE_GAME_PORT=");
#else
            unsetenv("TORIRSMAPED_LIVE_GAME_PORT");
#endif
        }

        /* ---- the lock: one session per revconfig per tree ---------------- */
        {
            struct EditorHost first = { NULL, NULL };
            struct EditorHost second = { NULL, NULL };
            struct EditorHost other_world = { NULL, NULL };
            char lock[1400];
            char lock_b[1400];

            ToriRSMapEdSession_LockPath(&a, lock, sizeof(lock));
            ToriRSMapEdSession_LockPath(&b, lock_b, sizeof(lock_b));
            remove(lock);
            remove(lock_b);
            check(Editor_HostOpenLocal(&first, own, repo) == 1, "a host opens the tree");
            Editor_HostLocalSetLockPath(&first, lock, "revconfig torirs on the tree");
            check(first.vtable->session(first.user_data, 1) == EDITOR_HOST_OK, "the first session takes the lock");
            check(exists(lock), "the lock is in the session folder");
            snprintf(path, sizeof(path), "%s/.editor-session.lock", own);
            check(!exists(path), "nothing is written into the content tree for the lock");

            check(Editor_HostOpenLocal(&second, own, repo) == 1, "a second host opens the tree");
            Editor_HostLocalSetLockPath(&second, lock, "revconfig torirs on the tree");
            check(second.vtable->session(second.user_data, 1) == EDITOR_HOST_LOCKED,
                "a second session on the same revconfig is refused");
            check(strstr(Editor_HostLocalLockHolder(&second), "revconfig torirs on the tree is held by pid") != NULL,
                "the refusal names the revconfig and who holds it");

            check(Editor_HostOpenLocal(&other_world, own, repo) == 1, "a host for another revconfig opens");
            Editor_HostLocalSetLockPath(&other_world, lock_b, "revconfig torirs_extras on the tree");
            check(other_world.vtable->session(other_world.user_data, 1) == EDITOR_HOST_OK,
                "another revconfig of the same tree opens at the same time");

            first.vtable->session(first.user_data, 0);
            check(!exists(lock), "closing the session releases its lock");
            check(second.vtable->session(second.user_data, 1) == EDITOR_HOST_OK,
                "once released, the revconfig opens in the other session");
            second.vtable->session(second.user_data, 0);

            /* A holder that died without releasing it. */
            write_text(lock, "pid 999999\nsince 1\ncmd torirsmaped (crashed)\n");
            check(first.vtable->session(first.user_data, 1) == EDITOR_HOST_OK,
                "a dead pid's lock is taken over");
            check(file_contains(lock, "cmd ") && !file_contains(lock, "pid 999999"),
                "the lock now names the live session");
            first.vtable->session(first.user_data, 0);
            other_world.vtable->session(other_world.user_data, 0);
            Editor_HostClose(&first);
            Editor_HostClose(&second);
            Editor_HostClose(&other_world);
        }
    }

    check(!ToriRSMapEdSession_PidAlive(0), "pid 0 is no process");

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
