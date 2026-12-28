/*
 * The script debugger end to end, over its real socket: a client speaks the
 * Debug Adapter Protocol to ToriRSServer_DebugPump the way VS Code does, and
 * the server runs real compiled RuneScript under it.
 *
 * No cache and no server pack: the world is a zeroed `struct ToriRSServer`
 * with a script pack compiled from a two-proc fixture by the `sscompile`
 * binary (argv[1]). The scripts are pure arithmetic, so no world op is ever
 * reached; what is under test is the adapter -- breakpoints by file and line,
 * two scripts halted at once and stepped independently, the stack, locals
 * read and written, zone and world pauses -- and the VM hook beneath it.
 *
 *   make -C src test-torirsserver-dap
 */
#include "torirs_server.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_debug.h"
#include "torirs_server_scene.h"
#include "torirs_server_zone.h"
#include "ssvm.h"
#include "ssvm_provider.h"
#include "ssvm_script.h"
#include "torirs_server_debug_halt.h"
#include "torirs_server_debug_json.h"
#include "net/torirs_control.h"
#include "torirs_pack_lock.h"
#include "torirs_server_control.h"
#include "ssc_hash.h"
#include "rscache_treehome.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The client's end of the socket: Winsock on Windows, POSIX elsewhere, as the
 * server's own (torirs_server_debug.c). Descriptors are ints on both. */
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
static void
sock_startup(void)
{
    WSADATA wsa;

    if( WSAStartup(MAKEWORD(2, 2), &wsa) != 0 )
    {
        fprintf(stderr, "WSAStartup failed\n");
        exit(1);
    }
}
static int
sock_read(int fd, char* buf, size_t cap)
{
    return recv((SOCKET)fd, buf, (int)cap, 0);
}
static int
sock_write(int fd, const char* buf, size_t len)
{
    return send((SOCKET)fd, buf, (int)len, 0);
}
static void
sock_close(int fd)
{
    closesocket((SOCKET)fd);
}
static void
sock_nonblocking(int fd)
{
    u_long on = 1;

    ioctlsocket((SOCKET)fd, FIONBIO, &on);
}
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
static void
sock_startup(void)
{
}
static int
sock_read(int fd, char* buf, size_t cap)
{
    return (int)read(fd, buf, cap);
}
static int
sock_write(int fd, const char* buf, size_t len)
{
    return (int)write(fd, buf, len);
}
static void
sock_close(int fd)
{
    close(fd);
}
static void
sock_nonblocking(int fd)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}
#endif

static int g_fail = 0;
static int g_checks = 0;

#define CHECK(cond, what)                                                                  \
    do                                                                                     \
    {                                                                                      \
        g_checks++;                                                                        \
        if( !(cond) )                                                                      \
        {                                                                                  \
            printf("  FAIL %s (%s:%d)\n", what, __FILE__, __LINE__);                       \
            g_fail++;                                                                      \
        }                                                                                  \
    } while( 0 )

/* The fixture. Line numbers below are this text's, one-based. */
static const char k_source[] = "[proc,dbg_inner](int $a)(int)\n" /* 1 */
                               "def_int $b = calc($a * 2);\n"    /* 2 */
                               "$b = calc($b + 1);\n"            /* 3 */
                               "return($b);\n"                   /* 4 */
                               "\n"                              /* 5 */
                               "[proc,dbg_outer]()(int)\n"       /* 6 */
                               "def_int $x = 20;\n"              /* 7 */
                               "def_int $y = ~dbg_inner($x);\n"  /* 8 */
                               "$x = calc($y + 1);\n"            /* 9 */
                               "return($x);\n"                   /* 10 */
                               "\n"                              /* 11 */
                               "[proc,dbg_fails]()(int)\n"       /* 12 */
                               "def_int $zero = 0;\n"            /* 13 */
                               "def_int $bad = calc(7 / $zero);\n" /* 14 */
                               "return($bad);\n"                 /* 15 */
                               "\n"                              /* 16 */
                               "[proc,dbg_args](int $n, string $s, coord $c, boolean $flag)(int)\n" /* 17 */
                               "def_int $m = calc($n + 1);\n"    /* 18 */
                               "return($m);\n"                   /* 19 */
                               "\n"                              /* 20 */
                               "[proc,hd_wait]()(int)\n"         /* 21 */
                               "p_delay(0);\n"                   /* 22 */
                               "npc_delay(1);\n"                 /* 23 */
                               "return(1);\n"                    /* 24 */
                               "\n"                              /* 25 */
                               "[proc,hd_npc_wait]()(int)\n"     /* 26 */
                               "npc_delay(1);\n"                 /* 27 */
                               "return(1);\n"                    /* 28 */
                               "\n"                              /* 29 */
                               "[proc,hd_loc_wait]()(coord)\n"   /* 30 */
                               "world_delay(0);\n"               /* 31 */
                               "return(loc_coord);\n"            /* 32 */
                               "\n"                              /* 33 */
                               /* Everything from here on is what the reload test
                                * changes (k_source_b_tail). */
                               "[proc,hd_callee](int $a)(int)\n" /* 34 */
                               "return(calc($a + 1));\n"         /* 35 */
                               "\n"                              /* 36 */
                               "[proc,hd_caller]()(int)\n"       /* 37 */
                               "def_int $r = ~hd_callee(41);\n"  /* 38 */
                               "return($r);\n";                  /* 39 */

/* The same pack after an edit that changes hd_callee's signature, and its one
 * caller with it: what a hot reload swaps in while an old caller is held. */
static const char k_source_b_tail[] = "[proc,hd_callee](int $a, int $b)(int)\n"
                                      "return(calc($a + $b + 100));\n"
                                      "\n"
                                      "[proc,hd_caller]()(int)\n"
                                      "def_int $r = ~hd_callee(41, 1);\n"
                                      "return($r);\n";

/* The fixture after an edit: one statement added at the top of dbg_inner, so
 * its body is new (its pcs move by that statement) and every line below
 * moves down one. dbg_outer's code is the same. */
static const char k_source_v2[] = "[proc,dbg_inner](int $a)(int)\n" /* 1 */
                                  "def_int $pad = 1;\n"              /* 2 */
                                  "def_int $b = calc($a * 2);\n"     /* 3 */
                                  "$b = calc($b + 1);\n"             /* 4 */
                                  "return($b);\n"                    /* 5 */
                                  "\n"                               /* 6 */
                                  "[proc,dbg_outer]()(int)\n"        /* 7 */
                                  "def_int $x = 20;\n"               /* 8 */
                                  "def_int $y = ~dbg_inner($x);\n"   /* 9 */
                                  "$x = calc($y + 1);\n"             /* 10 */
                                  "return($x);\n"                    /* 11 */
                                  "\n"                               /* 12 */
                                  "[proc,dbg_fails]()(int)\n"        /* 13 */
                                  "def_int $zero = 0;\n"             /* 14 */
                                  "def_int $bad = calc(7 / $zero);\n" /* 15 */
                                  "return($bad);\n"                  /* 16 */
                                  "\n"                               /* 17 */
                                  "[proc,dbg_args](int $n, string $s, coord $c, boolean $flag)(int)\n" /* 18 */
                                  "def_int $m = calc($n + 1);\n"     /* 19 */
                                  "return($m);\n"                    /* 20 */
                                  /* package D's procs, unchanged by this edit */
                                  "\n"
                                  "[proc,hd_wait]()(int)\n"
                                  "p_delay(0);\n"
                                  "npc_delay(1);\n"
                                  "return(1);\n"
                                  "\n"
                                  "[proc,hd_npc_wait]()(int)\n"
                                  "npc_delay(1);\n"
                                  "return(1);\n"
                                  "\n"
                                  "[proc,hd_loc_wait]()(coord)\n"
                                  "world_delay(0);\n"
                                  "return(loc_coord);\n"
                                  "\n"
                                  "[proc,hd_callee](int $a)(int)\n"
                                  "return(calc($a + 1));\n"
                                  "\n"
                                  "[proc,hd_caller]()(int)\n"
                                  "def_int $r = ~hd_callee(41);\n"
                                  "return($r);\n";

static struct ToriRSServer srv;
/* The fixture's tree and the compiler, to compile it again after an edit. */
static char g_fixture_dir[256];
static const char* g_sscompile;
static int g_fd = -1;
static int g_seq = 1;
static char g_src_path[512];
/* g_src_path relative to the compile's content root (the fixture's folder,
 * --content-root): what the pack records as the script's source path. */
static char g_src_rel[512];

/* What has arrived and not yet been taken: whole framed messages. */
static char g_in[1 << 20];
static size_t g_in_len;
static char g_msg[1 << 18];
static struct ToriRSServerDJson g_doc;

/* ------------------------------------------------------------------ */
/* Wire                                                                */
/* ------------------------------------------------------------------ */

static void
send_request(
    const char* command,
    const char* arguments_json)
{
    char body[4096];
    char frame[4200];
    int body_len;
    int frame_len;

    body_len = snprintf(body, sizeof(body), "{\"seq\":%d,\"type\":\"request\",\"command\":\"%s\"%s%s}",
                        g_seq++, command, arguments_json ? ",\"arguments\":" : "",
                        arguments_json ? arguments_json : "");
    assert(body_len > 0 && body_len < (int)sizeof(body));
    frame_len = snprintf(frame, sizeof(frame), "Content-Length: %d\r\n\r\n%s", body_len, body);
    assert(frame_len > 0 && frame_len < (int)sizeof(frame));
    for( int off = 0; off < frame_len; )
    {
        int n = sock_write(g_fd, frame + off, (size_t)(frame_len - off));

        assert(n > 0);
        off += (int)n;
    }
}

/* Take one whole message out of g_in into g_msg and parse it. */
static int
take_message(void)
{
    char* header_end = NULL;
    int length;

    for( size_t i = 0; i + 3 < g_in_len; i++ )
        if( memcmp(g_in + i, "\r\n\r\n", 4) == 0 )
        {
            header_end = g_in + i + 4;
            break;
        }
    if( !header_end )
        return 0;
    if( sscanf(g_in, "Content-Length: %d", &length) != 1 )
    {
        printf("  FAIL a frame without Content-Length\n");
        g_fail++;
        exit(1);
    }
    if( (size_t)(header_end - g_in) + (size_t)length > g_in_len )
        return 0;
    assert((size_t)length < sizeof(g_msg));
    memcpy(g_msg, header_end, (size_t)length);
    g_msg[length] = '\0';
    {
        size_t used = (size_t)(header_end - g_in) + (size_t)length;

        memmove(g_in, g_in + used, g_in_len - used);
        g_in_len -= used;
    }
    if( !ToriRSServer_DJsonParse(&g_doc, g_msg, (size_t)length) )
    {
        printf("  FAIL the server sent JSON it cannot parse back: %s\n", g_msg);
        g_fail++;
        exit(1);
    }
    return 1;
}

/* A millisecond for the system to carry what was sent, or a close, to the
 * other end of a loopback socket: pumping alone, however often, does not wait. */
static void
breathe(void)
{
    struct timespec ts = { 0, 1000000 };

    nanosleep(&ts, NULL);
}

/* The fake editor's end of the control link (below), -1 while none. */
static int g_ed_fd;

static void
pump_once(void)
{
    char buf[65536];
    int n;

    /* With an editor on the control link, its tick boundary runs too: its
     * answers reach the debugger as they would in the server's loop. */
    if( g_ed_fd >= 0 )
        ToriRSServer_ControlTick(&srv);
    ToriRSServer_DebugPump(&srv);
    while( (n = sock_read(g_fd, buf, sizeof(buf))) > 0 )
    {
        assert(g_in_len + (size_t)n < sizeof(g_in));
        memcpy(g_in + g_in_len, buf, (size_t)n);
        g_in_len += (size_t)n;
    }
}

static int
msg_is(
    const char* type,
    const char* name)
{
    char text[64];
    const char* key = strcmp(type, "event") == 0 ? "event" : "command";

    if( !ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "type"), text, sizeof(text)) ||
        strcmp(text, type) != 0 )
        return 0;
    return ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, key), text, sizeof(text)) &&
           strcmp(text, name) == 0;
}

/*
 * Messages that arrived while waiting for something else, oldest first. A
 * server may send an event before the response to the request that caused
 * it (`initialized` before `initialize`'s answer, `stopped` before
 * `runTrigger`'s), so nothing is dropped: each wait looks here first.
 */
enum
{
    BACKLOG_MAX = 64
};
static char* g_backlog[BACKLOG_MAX];
static int g_backlog_count;

static int
parse_into_doc(const char* text)
{
    size_t len = strlen(text);

    assert(len < sizeof(g_msg));
    memcpy(g_msg, text, len + 1);
    return ToriRSServer_DJsonParse(&g_doc, g_msg, len);
}

/*
 * Pump until a message of `type` ("response"/"event") named `name` arrives;
 * it is left parsed in g_doc. Others are kept in the backlog.
 */
static int
await(
    const char* type,
    const char* name)
{
    for( int i = 0; i < g_backlog_count; i++ )
    {
        parse_into_doc(g_backlog[i]);
        if( msg_is(type, name) )
        {
            free(g_backlog[i]);
            memmove(&g_backlog[i], &g_backlog[i + 1],
                    (size_t)(g_backlog_count - i - 1) * sizeof(g_backlog[0]));
            g_backlog_count--;
            return 1;
        }
    }
    for( int spins = 0; spins < 4000; spins++ )
    {
        while( take_message() )
        {
            char* kept;

            if( msg_is(type, name) )
                return 1;
            if( g_backlog_count == BACKLOG_MAX )
            {
                free(g_backlog[0]);
                memmove(&g_backlog[0], &g_backlog[1], (BACKLOG_MAX - 1) * sizeof(g_backlog[0]));
                g_backlog_count--;
            }
            kept = strdup(g_msg);
            assert(kept);
            g_backlog[g_backlog_count++] = kept;
        }
        pump_once();
        if( spins > 50 )
            breathe();
    }
    printf("  FAIL timed out waiting for %s %s\n", type, name);
    g_fail++;
    return 0;
}

/*
 * Pump until the server has seen that every client's socket closed.
 */
static void
pump_until_disconnected(void)
{
    for( int spins = 0; spins < 4000 && ToriRSServer_DebugClientConnected(&srv); spins++ )
    {
        ToriRSServer_DebugPump(&srv);
        if( spins > 50 )
            breathe();
    }
}

/* Forget everything not yet waited for (between independent steps). */
static void
backlog_clear(void)
{
    for( int i = 0; i < g_backlog_count; i++ )
        free(g_backlog[i]);
    g_backlog_count = 0;
}

/* Send `command` and wait for its response; 1 when it reports success. */
static int
call(
    const char* command,
    const char* arguments_json)
{
    send_request(command, arguments_json);
    if( !await("response", command) )
        return 0;
    return ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 0);
}

static int64_t
body_int(const char* path)
{
    char full[128];

    snprintf(full, sizeof(full), "body.%s", path);
    return ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, full), -9999);
}

static int
body_str(
    const char* path,
    char* out,
    size_t cap)
{
    char full[128];

    snprintf(full, sizeof(full), "body.%s", path);
    return ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, full), out, cap);
}

/* ------------------------------------------------------------------ */
/* Helpers on the protocol                                             */
/* ------------------------------------------------------------------ */

/* The "stopped" event: its thread, and that its reason is `reason`. */
static int
await_stopped(const char* reason)
{
    char text[64] = "";

    if( !await("event", "stopped") )
        return -1;
    body_str("reason", text, sizeof(text));
    if( strcmp(text, reason) != 0 )
    {
        printf("  FAIL stopped for '%s', expected '%s'\n", text, reason);
        g_fail++;
    }
    return (int)body_int("threadId");
}

/* Top frame of `thread`: its name, line and frame id; returns frame count. */
static int
top_frame(
    int thread,
    char* name,
    size_t cap,
    int* line,
    int* frame_id)
{
    char args[64];
    int frames;
    int top;

    snprintf(args, sizeof(args), "{\"threadId\":%d}", thread);
    if( !call("stackTrace", args) )
        return 0;
    frames = ToriRSServer_DJsonLength(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.stackFrames"));
    if( frames <= 0 )
        return 0;
    top = ToriRSServer_DJsonAt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.stackFrames"), 0);
    ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "name"), name, cap);
    *line = (int)ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "line"), -1);
    *frame_id = (int)ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "id"), -1);
    return frames;
}

/* The Locals scope's reference for a frame. */
static int
locals_ref(int frame_id)
{
    char args[64];
    int scopes;

    snprintf(args, sizeof(args), "{\"frameId\":%d}", frame_id);
    if( !call("scopes", args) )
        return 0;
    scopes = ToriRSServer_DJsonPath(&g_doc, 0, "body.scopes");
    for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, scopes); i++ )
    {
        int s = ToriRSServer_DJsonAt(&g_doc, scopes, i);
        char name[32];

        if( ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, s, "name"), name, sizeof(name)) &&
            strcmp(name, "Locals") == 0 )
            return (int)ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, s, "variablesReference"), 0);
    }
    return 0;
}

/* The value shown for variable `name` under `ref`, as an int; -9999 if absent. */
static int
variable(
    int ref,
    const char* name)
{
    char args[64];
    int vars;

    snprintf(args, sizeof(args), "{\"variablesReference\":%d}", ref);
    if( !call("variables", args) )
        return -9999;
    vars = ToriRSServer_DJsonPath(&g_doc, 0, "body.variables");
    for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, vars); i++ )
    {
        int v = ToriRSServer_DJsonAt(&g_doc, vars, i);
        char text[64];

        if( ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, v, "name"), text, sizeof(text)) &&
            strcmp(text, name) == 0 &&
            ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, v, "value"), text, sizeof(text)) )
            return atoi(text);
    }
    return -9999;
}

/* Scripts the debugger holds right now. */
static int
held_count(void)
{
    int held = 0;

    for( int i = 0; i < ToriRSServer_DebugHeldCount(&srv); i++ )
        held += ToriRSServer_DebugHeldState(&srv, i) != NULL;
    return held;
}

/* The game's "Debug-" row as the client sends it, from `player`. */
static void
game_request(
    struct ToriRSServerPlayer* player,
    int action,
    int a,
    int b,
    int c)
{
    uint8_t payload[TORIRS_CONTROL_DEBUG_REQ_BYTES];

    torirs_control_put_u32(payload, (uint32_t)action);
    torirs_control_put_u32(payload + 4, (uint32_t)a);
    torirs_control_put_u32(payload + 8, (uint32_t)b);
    torirs_control_put_u32(payload + 12, (uint32_t)c);
    ToriRSServer_DebugGameRequest(&srv, player, payload, (int)sizeof(payload));
    pump_once();
}

static int
thread_listed(int id)
{
    int threads;

    if( !call("threads", NULL) )
        return 0;
    threads = ToriRSServer_DJsonPath(&g_doc, 0, "body.threads");
    for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, threads); i++ )
        if( ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, ToriRSServer_DJsonAt(&g_doc, threads, i), "id"), -1) == id )
            return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Setup                                                               */
/* ------------------------------------------------------------------ */

static void
make_dir(const char* path)
{
    if( mkdir(path, 0755) != 0 )
    {
        printf("  FAIL cannot make %s: %s\n", path, strerror(errno));
        exit(1);
    }
}

/* mkdir -p of the folders of `rel` (a file) under `root`. */
static void
make_parents(
    const char* root,
    const char* rel)
{
    char path[700];
    size_t root_length = strlen(root);

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    for( char* p = path + root_length + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
        if( mkdir(path, 0755) != 0 && errno != EEXIST )
        {
            printf("  FAIL cannot make %s: %s\n", path, strerror(errno));
            exit(1);
        }
        *p = '/';
    }
}

/* The fixture world's lists (a world's pack/<world>/ holds the same four):
 * its script and `extra_rel` when not NULL, and no dbtable, varp or varbit
 * file. A file is compiled when the list names it, and only then. */
static void
write_fixture_lists(
    const char* dir,
    const char* extra_rel)
{
    static const char* const k_empty[] = { "dbtable", "varp", "varbit" };
    char path[600];
    FILE* f;

    snprintf(path, sizeof(path), "%s/lists", dir);
    if( mkdir(path, 0755) != 0 && errno != EEXIST )
    {
        printf("  FAIL cannot make %s: %s\n", path, strerror(errno));
        exit(1);
    }
    snprintf(path, sizeof(path), "%s/lists/script.packsources", dir);
    f = fopen(path, "wb");
    assert(f);
    fprintf(f, "// the debugger fixture's scripts\n%s\n", g_src_rel);
    if( extra_rel )
        fprintf(f, "%s\n", extra_rel);
    fclose(f);
    for( int i = 0; i < 3; i++ )
    {
        snprintf(path, sizeof(path), "%s/lists/%s.packsources", dir, k_empty[i]);
        f = fopen(path, "wb");
        assert(f);
        fclose(f);
    }
}

static void
compile_fixture(
    const char* sscompile,
    char* out_dir,
    size_t cap)
{
    const char* tmp = getenv("TMPDIR");
    char dir[256];
    char sub[300];
    char command[1400];
    FILE* f;

    /* TEMP: Windows has no /tmp. Spelled with '/', because the path goes
     * into the requests' JSON, where a '\' would be an escape. */
    if( !tmp || !tmp[0] )
        tmp = getenv("TEMP");
    if( !tmp || !tmp[0] )
        tmp = "/tmp";
    snprintf(dir, sizeof(dir), "%s/torirs_dap_test_%d", tmp, (int)getpid());
    for( char* p = dir; *p; p++ )
    {
        if( *p == '\\' )
            *p = '/';
    }
    snprintf(g_fixture_dir, sizeof(g_fixture_dir), "%s", dir);
    g_sscompile = sscompile;
    snprintf(out_dir, cap, "%s/out", dir);
    ToriRSServer_PackRemoveTree(dir);
    make_dir(dir);
    /* The fixture is its own content tree: the script where a feature's
     * file of a world goes, the world's lists naming it (lists/), and an
     * empty name folder, pack/, for --pack (the scripts name no config).
     * sscompile has no default root for a tree without meta.ini. */
    RSCache_TreeHome("debugger", "fixture", "dbg.rs2", g_src_rel, sizeof(g_src_rel));
    make_parents(dir, g_src_rel);
    snprintf(sub, sizeof(sub), "%s/pack", dir);
    make_dir(sub);
    make_dir(out_dir);
    write_fixture_lists(dir, NULL);
    snprintf(g_src_path, sizeof(g_src_path), "%s/%s", dir, g_src_rel);
    f = fopen(g_src_path, "wb");
    assert(f);
    fputs(k_source, f);
    fclose(f);
    /* The pack records the source relative to the content root; the server
     * joins it to its own content dir, which is that root here. */
    setenv("TORIRSSERVER_CONTENT", dir, 1);
    snprintf(command, sizeof(command),
             "%s --sources %s/lists/script.packsources --content-root %s --pack %s/pack --out %s > "
             "%s/sscompile.log 2>&1",
             sscompile, dir, dir, dir, out_dir, dir);
    if( system(command) != 0 )
    {
        printf("  FAIL sscompile failed; see %s/sscompile.log\n", dir);
        exit(1);
    }
}

/* Compile the fixture again into the same out folder, with the hot-reload
 * edit applied (`edited`) or as it was: its ssc.state keeps every script id
 * where it was. */
static void
recompile_fixture_b(
    const char* sscompile,
    const char* out_dir,
    int edited)
{
    char dir[300];
    char command[1400];
    const char* cut = strstr(k_source, "[proc,hd_callee]");
    FILE* f;

    assert(cut);
    snprintf(dir, sizeof(dir), "%.*s", (int)(strlen(out_dir) - 4), out_dir);
    f = fopen(g_src_path, "wb");
    assert(f);
    if( edited )
    {
        fwrite(k_source, 1, (size_t)(cut - k_source), f);
        fputs(k_source_b_tail, f);
    }
    else
        fputs(k_source, f);
    fclose(f);
    snprintf(command, sizeof(command),
             "%s --sources %s/lists/script.packsources --content-root %s --pack %s/pack --out %s > "
             "%s/sscompile_b.log 2>&1",
             sscompile, dir, dir, dir, out_dir, dir);
    if( system(command) != 0 )
    {
        printf("  FAIL sscompile of the edited fixture failed; see %s/sscompile_b.log\n", dir);
        exit(1);
    }
}

/* The state behind thread `id`, or NULL. */
static struct SSVM_State*
held_state(int id)
{
    for( int i = 0; i < ToriRSServer_DebugHeldCount(&srv); i++ )
    {
        struct SSVM_State* s = ToriRSServer_DebugHeldState(&srv, i);

        if( s && (int)s->dbg.serial == id )
            return s;
    }
    return NULL;
}

/* Thread `id`'s name as `threads` lists it; 0 when it is not listed. */
static int
thread_name_of(
    int id,
    char* out,
    size_t cap)
{
    int threads;

    out[0] = '\0';
    if( !call("threads", NULL) )
        return 0;
    threads = ToriRSServer_DJsonPath(&g_doc, 0, "body.threads");
    for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, threads); i++ )
    {
        int t = ToriRSServer_DJsonAt(&g_doc, threads, i);

        if( ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, t, "id"), -1) == id )
            return ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, t, "name"), out, cap);
    }
    return 0;
}

static int
connect_to(int port)
{
    struct sockaddr_in addr;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    assert(fd >= 0);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if( connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
    {
        printf("  FAIL connect to 127.0.0.1:%d: %s\n", port, strerror(errno));
        exit(1);
    }
    sock_nonblocking(fd);
    return fd;
}

/* ------------------------------------------------------------------ */
/* Several clients                                                     */
/* ------------------------------------------------------------------ */

/*
 * One DAP client of several. The wire helpers above speak for the client in
 * use (g_fd, g_in, g_backlog, g_seq); client_use parks the one in use and
 * takes another. What the server sends a parked client waits in its socket.
 */
struct TestClient
{
    int fd;
    int seq;
    char* in;
    size_t in_len;
    char* backlog[BACKLOG_MAX];
    int backlog_count;
};

static struct TestClient* g_current;

static void
client_park(void)
{
    struct TestClient* c = g_current;

    if( !c )
        return;
    c->fd = g_fd;
    c->seq = g_seq;
    memcpy(c->in, g_in, g_in_len);
    c->in_len = g_in_len;
    memcpy(c->backlog, g_backlog, sizeof(g_backlog));
    c->backlog_count = g_backlog_count;
    g_backlog_count = 0;
    g_in_len = 0;
    g_fd = -1;
    g_current = NULL;
}

static void
client_use(struct TestClient* c)
{
    if( g_current == c )
        return;
    client_park();
    g_fd = c->fd;
    g_seq = c->seq;
    memcpy(g_in, c->in, c->in_len);
    g_in_len = c->in_len;
    memcpy(g_backlog, c->backlog, sizeof(g_backlog));
    g_backlog_count = c->backlog_count;
    g_current = c;
}

/* Connect, initialize and attach (`attach_args`), and take it into use. */
static int
client_open(
    struct TestClient* c,
    int port,
    const char* attach_args)
{
    int ok;

    memset(c, 0, sizeof(*c));
    c->in = malloc(sizeof(g_in));
    assert(c->in);
    c->fd = connect_to(port);
    c->seq = 1;
    client_use(c);
    ok = call("initialize", "{\"adapterID\":\"torirs\",\"linesStartAt1\":true}");
    ok = ok && call("attach", attach_args);
    ok = ok && await("event", "initialized");
    ok = ok && call("configurationDone", NULL);
    return ok;
}

/* Close the socket without a word (a dropped link). */
static void
client_close(struct TestClient* c)
{
    if( g_current == c )
        client_park();
    sock_close(c->fd);
    c->fd = -1;
    for( int i = 0; i < c->backlog_count; i++ )
        free(c->backlog[i]);
    c->backlog_count = 0;
    free(c->in);
    c->in = NULL;
}

static void
pump_some(void)
{
    for( int i = 0; i < 20; i++ )
    {
        pump_once();
        breathe();
    }
}

/* The first id in the stopped event's hitBreakpointIds, or -1. */
static int
stopped_hit_id(void)
{
    return (int)ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.hitBreakpointIds.0"), -1);
}

/* setBreakpoints on `path` at `lines`, with an ssc64 checksum of `text`
 * when it is not NULL; the answer stays in g_doc. */
static int
set_lines(
    const char* path,
    const int* lines,
    int count,
    const char* text)
{
    char args[1024];
    size_t o;

    o = (size_t)snprintf(args, sizeof(args), "{\"source\":{\"path\":\"%s\"", path);
    if( text )
        o += (size_t)snprintf(args + o, sizeof(args) - o,
                              ",\"checksums\":[{\"algorithm\":\"ssc64\",\"checksum\":\"%016llx\"}]",
                              (unsigned long long)ssc_hash_bytes(text, strlen(text), SSC_HASH_SEED));
    o += (size_t)snprintf(args + o, sizeof(args) - o, "},\"breakpoints\":[");
    for( int i = 0; i < count; i++ )
        o += (size_t)snprintf(args + o, sizeof(args) - o, "%s{\"line\":%d}", i ? "," : "", lines[i]);
    snprintf(args + o, sizeof(args) - o, "]}");
    return call("setBreakpoints", args);
}

static int
answer_verified(int i)
{
    char path[64];

    snprintf(path, sizeof(path), "body.breakpoints.%d.verified", i);
    return ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, path), 0);
}

static int
answer_int(
    int i,
    const char* key)
{
    char path[64];

    snprintf(path, sizeof(path), "body.breakpoints.%d.%s", i, key);
    return (int)ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, path), -1);
}

static void
write_fixture(const char* text)
{
    FILE* f = fopen(g_src_path, "wb");

    assert(f);
    fputs(text, f);
    fclose(f);
}

/* Compile the fixture into the same pack directory (its ssc.state keeps the
 * script ids), as a scripts-only repack does. */
static int
recompile_fixture(const char* out_dir)
{
    char command[1400];

    snprintf(command, sizeof(command),
             "%s --sources %s/lists/script.packsources --content-root %s --pack %s/pack --out %s > "
             "%s/sscompile2.log 2>&1",
             g_sscompile, g_fixture_dir, g_fixture_dir, g_fixture_dir, out_dir, g_fixture_dir);
    return system(command) == 0;
}

static int
open_debugger(const char* token)
{
    for( int attempt = 0; attempt < 40; attempt++ )
    {
        /* This package's port range. */
        int candidate = 45200 + (int)((getpid() * 13 + attempt * 7) % 100);

        if( ToriRSServer_DebugOpen(&srv, candidate, token) )
            return candidate;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* A fake editor on the control link (docs/SCRIPT_DEBUGGER.md §10)     */
/* ------------------------------------------------------------------ */

static int g_ed_fd = -1;
static uint8_t g_ed_in[1 << 18];
static size_t g_ed_len;

struct EdBuf
{
    uint8_t data[4096];
    uint32_t len;
};

static void
ed_u32(
    struct EdBuf* b,
    uint32_t v)
{
    assert(b->len + 4 <= sizeof(b->data));
    b->data[b->len++] = (uint8_t)(v & 0xff);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xff);
    b->data[b->len++] = (uint8_t)((v >> 16) & 0xff);
    b->data[b->len++] = (uint8_t)((v >> 24) & 0xff);
}

static void
ed_str(
    struct EdBuf* b,
    const char* s)
{
    uint32_t n = (uint32_t)strlen(s);

    ed_u32(b, n);
    assert(b->len + n <= sizeof(b->data));
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static uint32_t
ed_get_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
ed_send(
    uint32_t type,
    const struct EdBuf* payload)
{
    /* One write: a header and a payload sent apart can wait out a delayed
     * ACK (Nagle), and the server would see half a frame for 40 ms. */
    uint8_t frame[8 + sizeof(payload->data)];
    uint32_t len = payload ? payload->len : 0;

    frame[0] = (uint8_t)type;
    frame[1] = (uint8_t)(type >> 8);
    frame[2] = (uint8_t)(type >> 16);
    frame[3] = (uint8_t)(type >> 24);
    frame[4] = (uint8_t)len;
    frame[5] = (uint8_t)(len >> 8);
    frame[6] = (uint8_t)(len >> 16);
    frame[7] = (uint8_t)(len >> 24);
    if( len )
        memcpy(frame + 8, payload->data, len);
    assert(sock_write(g_ed_fd, (const char*)frame, 8 + len) == (int)(8 + len));
}

/* One pass of the server's loop: its control link at the tick boundary,
 * then the DAP sockets; and what the editor's socket got. */
static void
ed_pump(void)
{
    char buf[65536];
    int n;

    ToriRSServer_ControlTick(&srv);
    ToriRSServer_DebugPump(&srv);
    while( (n = sock_read(g_ed_fd, buf, sizeof(buf))) > 0 )
    {
        assert(g_ed_len + (size_t)n < sizeof(g_ed_in));
        memcpy(g_ed_in + g_ed_len, buf, (size_t)n);
        g_ed_len += (size_t)n;
    }
}

/* Take the first frame of `type` the editor got (others stay), its payload
 * into `out`; pumping until it comes. 0 when it never does. */
static int
ed_await(
    uint32_t type,
    uint8_t* out,
    uint32_t cap,
    uint32_t* out_len)
{
    for( int spins = 0; spins < 3000; spins++ )
    {
        size_t at = 0;

        while( at + 8 <= g_ed_len )
        {
            uint32_t t = ed_get_u32(g_ed_in + at);
            uint32_t len = ed_get_u32(g_ed_in + at + 4);

            if( at + 8 + len > g_ed_len )
                break;
            if( t == type )
            {
                assert(len <= cap);
                memcpy(out, g_ed_in + at + 8, len);
                *out_len = len;
                memmove(g_ed_in + at, g_ed_in + at + 8 + len, g_ed_len - at - 8 - len);
                g_ed_len -= 8 + len;
                return 1;
            }
            at += 8 + len;
        }
        ed_pump();
        if( spins > 50 )
            breathe();
    }
    return 0;
}

/* CTL_FACT_DEBUG_STATE's counts: clients, generation, threads, zones, waiting. */
static void
ed_debug_counts(
    const uint8_t* p,
    uint32_t len,
    uint32_t out[5])
{
    uint32_t at = 0;
    uint32_t rows;

#define ED_U32() (at + 4 <= len ? (at += 4, ed_get_u32(p + at - 4)) : 0)
#define ED_STR() (at + 4 <= len ? (at += 4 + ed_get_u32(p + at)) : 0)
    out[0] = ED_U32();
    out[1] = ED_U32();
    (void)ED_U32();
    out[2] = ED_U32();
    rows = out[2] < TORIRSSERVER_CTL_DEBUG_ROWS ? out[2] : TORIRSSERVER_CTL_DEBUG_ROWS;
    for( uint32_t i = 0; i < rows; i++ )
    {
        (void)ED_U32();
        (void)ED_U32();
        (void)ED_U32();
        (void)ED_STR();
        (void)ED_STR();
        (void)ED_U32();
        (void)ED_U32();
        (void)ED_U32();
        (void)ED_U32();
    }
    out[3] = ED_U32();
    rows = out[3] < TORIRSSERVER_CTL_DEBUG_ROWS ? out[3] : TORIRSSERVER_CTL_DEBUG_ROWS;
    for( uint32_t i = 0; i < 3 * rows; i++ )
        (void)ED_U32();
    out[4] = ED_U32();
#undef ED_U32
#undef ED_STR
}

/* The newest debug state the editor holds (after a few pumps). */
static int
ed_latest_counts(uint32_t out[5])
{
    uint8_t p[1 << 16];
    uint32_t len = 0;
    int got = 0;

    for( int i = 0; i < 5; i++ )
    {
        ed_pump();
        breathe();
    }
    while( ed_await(TORIRSSERVER_CTL_FACT_DEBUG_STATE, p, sizeof(p), &len) )
    {
        got = 1;
        ed_debug_counts(p, len, out);
        /* the rest, if any, without waiting long */
        {
            size_t at = 0;
            int more = 0;

            while( at + 8 <= g_ed_len )
            {
                uint32_t n = ed_get_u32(g_ed_in + at + 4);

                more |= ed_get_u32(g_ed_in + at) == TORIRSSERVER_CTL_FACT_DEBUG_STATE;
                at += 8 + n;
            }
            if( !more )
                break;
        }
    }
    return got;
}

/* Whether the editor is told a state whose count `at` is `least` to `most`:
 * the newest it holds may be the one before, with the one meant still on its
 * way. Each round takes a state, and ends at the wait for one that never comes. */
static int
ed_told_count(
    int at,
    uint32_t least,
    uint32_t most)
{
    uint32_t counts[5];

    while( ed_latest_counts(counts) )
        if( counts[at] >= least && counts[at] <= most )
            return 1;
    return 0;
}

/* Connect the fake editor to the control link and say HELLO version 3. */
static int
ed_connect(int port_base)
{
    struct sockaddr_in addr;
    int lfd = (int)socket(AF_INET, SOCK_STREAM, 0);
    int sfd;
    int port = 0;
    struct EdBuf hello;
    uint8_t answer[256];
    uint32_t len = 0;

    assert(lfd >= 0);
    for( int attempt = 0; attempt < 50 && !port; attempt++ )
    {
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons((uint16_t)(port_base + attempt));
        if( bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) == 0 && listen(lfd, 1) == 0 )
            port = port_base + attempt;
    }
    if( !port )
        return 0;
    g_ed_fd = connect_to(port);
    sfd = (int)accept(lfd, NULL, NULL);
    sock_close(lfd);
    if( sfd < 0 )
        return 0;
    /* The first byte (0xED) is the connection layer's; the link starts after
     * it. The link keeps its own copy of the descriptor. */
    if( !ToriRSServer_ControlAdopt(sfd, 0) )
        return 0;
    sock_close(sfd);
    g_ed_len = 0;
    memset(&hello, 0, sizeof(hello));
    ed_u32(&hello, 3);
    ed_str(&hello, "");
    ed_send(TORIRSSERVER_CTL_HELLO, &hello);
    if( !ed_await(TORIRSSERVER_CTL_FACT_HELLO, answer, sizeof(answer), &len) || len < 8 )
        return 0;
    return ed_get_u32(answer) == 3 && ed_get_u32(answer + 4) == 1;
}

/* The editor answers repack `request`. */
static void
ed_repack_done(
    uint32_t request,
    uint32_t outcome,
    const char* message,
    const char* row)
{
    struct EdBuf b;

    memset(&b, 0, sizeof(b));
    ed_u32(&b, request);
    ed_u32(&b, outcome);
    ed_u32(&b, 7);
    ed_str(&b, message);
    ed_u32(&b, row ? 1u : 0u);
    if( row )
        ed_str(&b, row);
    ed_send(TORIRSSERVER_CTL_REPACK_DONE, &b);
}

/* The editor's next repack request: its number and scope; 0 when none came. */
static uint32_t
ed_repack_request(uint32_t* out_scope)
{
    uint8_t p[512];
    uint32_t len = 0;

    if( !ed_await(TORIRSSERVER_CTL_FACT_REPACK_REQ, p, sizeof(p), &len) || len < 8 )
        return 0;
    *out_scope = ed_get_u32(p + 4);
    return ed_get_u32(p);
}

/* Send `attach` with `args` and wait for the `initialized` event only (the
 * response may be held for a repack). */
static int
attach_begin(const char* args)
{
    send_request("attach", args);
    return await("event", "initialized");
}

/* k_source_v2 with dbg_inner's first statement giving $pad `value`: the same
 * lines, another body. */
static void
fixture_pad(
    int value,
    char* out,
    size_t cap)
{
    const char* at = strstr(k_source_v2, "def_int $pad = 1;");

    assert(at);
    snprintf(out, cap, "%.*sdef_int $pad = %d;%s", (int)(at - k_source_v2), k_source_v2, value,
             at + strlen("def_int $pad = 1;"));
}

/* Connect and initialize a client; it is the one in use. */
static int
client_start(
    struct TestClient* c,
    int port)
{
    memset(c, 0, sizeof(*c));
    c->in = malloc(sizeof(g_in));
    assert(c->in);
    c->fd = connect_to(port);
    c->seq = 1;
    client_use(c);
    return call("initialize", "{\"adapterID\":\"torirs\",\"linesStartAt1\":true}");
}

/* The attach response's body.repack.outcome. */
static int
repack_outcome_is(const char* word)
{
    char text[64] = "";

    body_str("repack.outcome", text, sizeof(text));
    if( strcmp(text, word) != 0 )
        printf("  (repack outcome '%s', expected '%s': %s)\n", text, word, g_msg);
    return strcmp(text, word) == 0;
}

/* An `output` event whose text holds `needle`, from what came or comes. */
static int
await_output(const char* needle)
{
    char text[512];

    while( await("event", "output") )
    {
        body_str("output", text, sizeof(text));
        if( strstr(text, needle) )
            return 1;
    }
    return 0;
}

/* The script table as it is in `out_dir` after the fixture was written. */
static int
reload_fixture(const char* out_dir)
{
    char why[512] = "";
    int changed = 0;

    if( !recompile_fixture(out_dir) )
        return 0;
    if( !ToriRSServer_ScriptsReload(&srv, out_dir, &changed, why, sizeof(why)) )
    {
        printf("  (reload refused: %s)\n", why);
        return 0;
    }
    return 1;
}

/*
 * The design's step 4, "Debugger integration": a repack on launch through an
 * editor on the control link (applied, failed with its compile error, handed
 * back, a full Submit, nothing to do, the editor gone, no editor), the debug
 * state reaching the editor, two clients told of the reload, a Submit while
 * stepping, a spawn removed under a held npc (frozen zones, Apply now and on
 * resume), and a script file deleted under a paused thread.
 */
static void
debugger_and_editor(const char* out_dir)
{
    struct TestClient a;
    struct TestClient b;
    char args[1024];
    char text[640];
    char v3[4096];
    char v4[4096];
    int dport;
    int bp_line = 3; /* v2..v4 dbg_inner: def_int $b = calc($a * 2); after $pad */
    uint32_t scope = 9;
    uint32_t request;

    printf("repack on launch, through an editor on the control link\n");
    backlog_clear();
    g_in_len = 0;
    dport = open_debugger(NULL);
    CHECK(dport != 0, "a debugger listens");
    if( !dport )
        return;

    /* No editor attached: the session starts on the scripts as built. */
    CHECK(client_start(&a, dport), "client A initializes");
    CHECK(call("attach", "{}"), "with no editor attached, attach answers at once");
    CHECK(repack_outcome_is("noEditor"), "and says nothing was repacked");
    CHECK(await_output("nothing was repacked"), "in the Debug Console too");
    CHECK(call("attach", "{\"repack\":false}") && repack_outcome_is("off"), "\"repack\": false skips it");
    CHECK(call("configurationDone", NULL), "configurationDone");

    CHECK(ed_connect(47650), "an editor attaches on the control link, version 3");
    CHECK(ed_told_count(0, 1, 1), "the debug state reaches the editor: one DAP client");

    /* Applied: B launches; its breakpoint is in a file newer than the build. */
    /* Each edit a different length: sscompile recompiles a file whose size or
     * mtime moved, and on Windows the mtime is whole seconds. */
    fixture_pad(55, v3, sizeof(v3));
    CHECK(client_start(&b, dport), "client B initializes");
    CHECK(attach_begin("{}"), "B attaches: `initialized` comes before the answer");
    request = ed_repack_request(&scope);
    CHECK(request > 0 && scope == 1, "the editor is asked for a scripts-only Submit");
    CHECK(set_lines(g_src_path, &bp_line, 1, v3) && !answer_verified(0),
          "B's breakpoint in the edited file waits for the repack");
    write_fixture(v3);
    CHECK(reload_fixture(out_dir), "the editor builds and reloads the edit");
    ed_repack_done(request, TORIRSSERVER_REPACK_LIVE, "Submit #1 (scripts only) applied live", NULL);
    CHECK(await("event", "breakpoint") &&
              ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoint.verified"), 0),
          "B's breakpoint binds with the reload");
    CHECK(await("event", "torirs/scriptsReloaded"), "B is told the scripts reloaded");
    CHECK(await("response", "attach") &&
              ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 0) &&
              repack_outcome_is("applied"),
          "then B's attach answers: applied");
    client_use(&a);
    CHECK(await("event", "torirs/scriptsReloaded"), "client A, attached beside it, is told of the reload too");
    client_use(&b);
    CHECK(call("configurationDone", NULL), "B's configurationDone");
    CHECK(ed_told_count(0, 2, 2), "the editor hears two DAP clients");

    printf("a Submit while stepping\n");
    backlog_clear();
    CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "B runs the script");
    {
        int t = await_stopped("breakpoint");
        int line = 0;
        int frame_id = 0;
        char nm[160];

        top_frame(t, nm, sizeof(nm), &line, &frame_id);
        CHECK(line == bp_line && variable(locals_ref(frame_id), "$pad") == 55,
              "the launch's repack is what runs: the edited text");
        CHECK(ed_told_count(2, 1, UINT32_MAX), "the editor hears of the held thread");
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
        CHECK(call("next", args) && await_stopped("step") == t, "step");
        fixture_pad(999, v4, sizeof(v4));
        write_fixture(v4);
        CHECK(reload_fixture(out_dir), "a Submit from the editor while the thread is stepping");
        CHECK(held_count() == 1, "the stepping thread is still held, on its own generation");
        CHECK(call("next", args) && await_stopped("step") == t, "it steps on");
        top_frame(t, nm, sizeof(nm), &line, &frame_id);
        CHECK(strstr(nm, "previous build") != NULL, "its frame says it runs the previous build");
        CHECK(variable(locals_ref(frame_id), "$pad") == 55, "and it still runs the text it started in");
        CHECK(call("continue", args), "continue");
        pump_some();
        CHECK(held_count() == 0, "it finishes on its generation");
        /* B's breakpoint was set against v3's text: unverified on v4 until
         * its client sends the file's new checksum, which the extension's
         * relay does on torirs/scriptsReloaded. */
        CHECK(set_lines(g_src_path, &bp_line, 1, v4) && answer_verified(0),
              "the breakpoint, re-sent with the file's new checksum, binds in the new build");
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "the next trigger");
        t = await_stopped("breakpoint");
        top_frame(t, nm, sizeof(nm), &line, &frame_id);
        CHECK(line == bp_line && variable(locals_ref(frame_id), "$pad") == 999,
              "runs the new text and stops at the re-bound breakpoint");
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
        CHECK(call("continue", args), "continue");
        pump_some();
    }

    printf("a repack that fails, is handed back, or finds nothing to do\n");
    client_close(&a);
    pump_some();
    {
        struct TestClient c;

        CHECK(client_start(&c, dport), "client C initializes");
        CHECK(attach_begin("{}"), "C attaches");
        request = ed_repack_request(&scope);
        CHECK(request > 0, "the editor is asked");
        ed_repack_done(request, TORIRSSERVER_REPACK_FAILED,
                       "Submit #2 (scripts only) failed at the build step after 0.4 s: src/dbg.rs2:3: unknown command",
                       "src/dbg.rs2:3: unknown command 'frob'");
        CHECK(await("response", "attach"), "C's attach is answered");
        CHECK(!ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 1),
              "a failed repack refuses the launch: no silent start on stale scripts");
        CHECK(repack_outcome_is("failed"), "outcome failed");
        body_str("repack.diagnostics.0.file", text, sizeof(text));
        CHECK(strcmp(text, "src/dbg.rs2") == 0 && body_int("repack.diagnostics.0.line") == 3,
              "the compile error's file and line, for Open file");
        ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "message"), text, sizeof(text));
        CHECK(strstr(text, "repack failed") != NULL, "the message says the session did not start");
        CHECK(await_output("unknown command 'frob'"), "the diagnostic is in the Debug Console");
        client_close(&c);
        pump_some();

        CHECK(client_start(&c, dport), "client C again");
        CHECK(attach_begin("{}"), "C attaches");
        request = ed_repack_request(&scope);
        ed_repack_done(request, TORIRSSERVER_REPACK_HANDED_BACK, "Submit #3 (scripts only) did not run",
                       "square m50_50 saved since the last Submit");
        CHECK(await("response", "attach") &&
                  !ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 1) &&
                  repack_outcome_is("handedBack"),
              "a handed-back repack refuses the launch with the choice");
        body_str("repack.pending.0", text, sizeof(text));
        CHECK(strcmp(text, "square m50_50 saved since the last Submit") == 0, "naming what is pending");
        ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "message"), text, sizeof(text));
        CHECK(strstr(text, "\"repack\": \"everything\"") != NULL && strstr(text, "\"repack\": false") != NULL,
              "and the two ways on");
        client_close(&c);
        pump_some();

        CHECK(client_start(&c, dport), "client C again");
        CHECK(attach_begin("{\"repack\":\"everything\"}"), "C chooses Submit everything");
        request = ed_repack_request(&scope);
        CHECK(request > 0 && scope == 0, "the editor is asked for a full Submit");
        ed_repack_done(request, TORIRSSERVER_REPACK_NO_CHANGE, "Submit #4 (everything) changed nothing", NULL);
        CHECK(await("response", "attach") &&
                  ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 0) &&
                  repack_outcome_is("nothingToDo"),
              "nothing to do: the session starts");
        client_close(&c);
        pump_some();

        CHECK(client_start(&c, dport), "client C again");
        CHECK(attach_begin("{}"), "C attaches");
        request = ed_repack_request(&scope);
        CHECK(request > 0, "the editor is asked");
        sock_close(g_ed_fd);
        g_ed_fd = -1;
        for( int i = 0; i < 20; i++ )
        {
            ToriRSServer_ControlTick(&srv);
            breathe();
        }
        CHECK(await("response", "attach") &&
                  ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "success"), 0) &&
                  repack_outcome_is("editorGone"),
              "the editor's link closing answers it: the scripts as built, said so");
        client_close(&c);
        pump_some();
    }

    printf("frozen zones: a spawn removed under a held npc\n");
    CHECK(ed_connect(47670), "the editor attaches again");
    {
        /* Debug this from the editor: a Debug break on a scope, and off. */
        struct EdBuf req;
        uint8_t line[512];
        uint32_t len = 0;

        for( int round = 0; round < 2; round++ )
        {
            memset(&req, 0, sizeof(req));
            ed_u32(&req, TORIRSSERVER_CTL_DEBUG_BREAK_SCOPE);
            ed_u32(&req, 0);
            ed_u32(&req, 0);
            ed_u32(&req, 0);
            ed_str(&req, "zone:3501,3501,0");
            ed_send(TORIRSSERVER_CTL_DEBUG_REQ, &req);
            CHECK(ed_await(TORIRSSERVER_CTL_FACT_LINE, line, sizeof(line) - 1, &len), "Debug this is answered");
            line[len < sizeof(line) - 1 ? len : sizeof(line) - 1] = '\0';
            CHECK(strstr((const char*)line + 4, round == 0 ? "stops at its first line" : "no longer stops") != NULL,
                  round == 0 ? "a Debug break on the zone is set" : "and the same request clears it");
        }
    }
    client_use(&b);
    backlog_clear();
    {
        char spawn_dir[300];
        char spawn_path[400];
        char spawn_rel[300];
        const char* files[1] = { spawn_rel };
        struct ToriRSServerNpc* npc = &srv.npcs[20];
        FILE* f;
        int t;

        if( srv.npc_slot_max < 64 )
            srv.npc_slot_max = 64;
        snprintf(spawn_dir, sizeof(spawn_dir), "%s/spawns", g_fixture_dir);
        mkdir(spawn_dir, 0755);
        /* Named from the content root, as a world's spawn.packsources does. */
        RSCache_TreeHome("areas/edited", "fixture", "m54_54.spawn", spawn_rel, sizeof(spawn_rel));
        make_parents(spawn_dir, spawn_rel);
        snprintf(spawn_path, sizeof(spawn_path), "%s/%s", spawn_dir, files[0]);
        for( int round = 0; round < 2; round++ )
        {
            int count = 0;

            f = fopen(spawn_path, "wb");
            assert(f);
            fputs("==== NPC ====\n#42 3501 3501 0\n", f);
            fclose(f);
            ToriRSServer_WorldReloadSpawns(&srv, spawn_dir, files, 1);
            ToriRSServer_ContentNpcSpawns(&count);
            CHECK(count == 1, "the spawn is in the roster");
            /* The npc that stands for it (no player window here to stand it
             * up): adopted by hand, as the roster sync would. */
            memset(npc, 0, sizeof(*npc));
            npc->active = 1;
            npc->x = 3501;
            npc->z = 3501;
            npc->type = 42;
            npc->hitpoints = 10;
            npc->death_tick = -1;
            npc->generation = (uint16_t)(30 + round);
            npc->static_spawn = 0;
            CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_npc_wait\",\"npc\":20}"), "Debug a script on it");
            t = await_stopped("entry");
            CHECK(TORIRSSERVER_DEBUG_HALTED(&srv, 3501, 3501, 0), "its zone is halted");
            f = fopen(spawn_path, "wb");
            assert(f);
            fputs("==== NPC ====\n", f);
            fclose(f);
            ToriRSServer_WorldReloadSpawns(&srv, spawn_dir, files, 1);
            CHECK(npc->active && held_state(t) && !ToriRSServer_ScriptsSubjectRemoved(held_state(t)),
                  "the spawn's removal waits: the npc stands, its held script keeps its subject");
            CHECK(ToriRSServer_WorldWaitingCount() == 1, "one change waits on the halted zone");
            CHECK(ed_told_count(4, 1, 1), "the editor is told one change waits");
            if( round == 0 )
            {
                struct EdBuf apply;

                memset(&apply, 0, sizeof(apply));
                ed_u32(&apply, TORIRSSERVER_APPLY_ALL);
                ed_u32(&apply, 0);
                ed_u32(&apply, 0);
                ed_u32(&apply, 0);
                ed_send(TORIRSSERVER_CTL_APPLY_PENDING, &apply);
                for( int spins = 0; spins < 4000 && ToriRSServer_WorldWaitingCount() != 0; spins++ )
                {
                    ed_pump();
                    if( spins > 50 )
                        breathe();
                }
                CHECK(ToriRSServer_WorldWaitingCount() == 0, "Apply now applies the removal under the halt");
                CHECK(held_state(t) && ToriRSServer_ScriptsSubjectRemoved(held_state(t)),
                      "and its held thread is marked subject removed");
                snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
                CHECK(!call("next", args), "a step on it is refused");
                CHECK(call("continue", args), "Continue ends it");
                pump_some();
                CHECK(held_count() == 0, "with nothing held");
            }
            else
            {
                snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
                CHECK(call("continue", args), "continue the held script");
                pump_some();
                CHECK(held_count() == 0 && !TORIRSSERVER_DEBUG_HALTED(&srv, 3501, 3501, 0),
                      "its hold is let go (the script parks on its npc_delay)");
                for( int i = 0; i < 3; i++ )
                {
                    ed_pump();
                    breathe();
                }
                ToriRSServer_WorldNpcReap(&srv);
                CHECK(!npc->active, "once its zone resumes, the waiting removal applies at the tick boundary");
                CHECK(npc->active_script == NULL, "and the script parked on the npc goes with it");
                CHECK(ToriRSServer_WorldWaitingCount() == 0, "the waiting set is empty");
                CHECK(ed_told_count(4, 0, 0), "and the editor is told so");
            }
            ToriRSServer_WorldNpcReap(&srv);
        }
        memset(npc, 0, sizeof(*npc));
    }

    printf("a script file deleted under a paused thread\n");
    backlog_clear();
    {
        char extra[400];
        char extra_rel[300];
        FILE* f;
        int t;

        RSCache_TreeHome("debugger", "fixture", "extra.rs2", extra_rel, sizeof(extra_rel));
        snprintf(extra, sizeof(extra), "%s/%s", g_fixture_dir, extra_rel);
        f = fopen(extra, "wb");
        assert(f);
        fputs("[proc,dbg_extra]()(int)\ndef_int $e = 5;\nreturn($e);\n", f);
        fclose(f);
        write_fixture_lists(g_fixture_dir, extra_rel);
        CHECK(reload_fixture(out_dir), "a new file's script is submitted");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_extra\"}"), "Debug it");
        t = await_stopped("entry");
        remove(extra);
        write_fixture_lists(g_fixture_dir, NULL);
        CHECK(reload_fixture(out_dir), "the file is deleted and the scripts submitted again");
        CHECK(held_count() == 1, "the paused thread is still held");
        CHECK(thread_name_of(t, text, sizeof(text)) && strstr(text, "previous build") != NULL,
              "on the generation it started in");
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
        CHECK(call("next", args) && await_stopped("step") == t, "it steps in its retired table");
        CHECK(call("continue", args), "and continues");
        pump_some();
        CHECK(held_count() == 0, "to its end");
        CHECK(!call("torirs/runTrigger", "{\"script\":\"proc,dbg_extra\"}"), "a new run of the deleted script is refused");
    }

    client_close(&b);
    if( g_ed_fd >= 0 )
        sock_close(g_ed_fd);
    g_ed_fd = -1;
    for( int i = 0; i < 5; i++ )
        ToriRSServer_ControlTick(&srv);
    pump_some();
    ToriRSServer_DebugClose(&srv);
}

/* ------------------------------------------------------------------ */
/* The session                                                         */
/* ------------------------------------------------------------------ */

int
main(
    int argc,
    char** argv)
{
    char out_dir[300];
    char args[1024];
    char name[128];
    int port = 0;
    int line;
    int frame_id;
    int frames;
    int t1;
    int t2;
    int ref;

    if( argc < 2 )
    {
        fprintf(stderr, "usage: %s <sscompile>\n", argv[0]);
        return 2;
    }
    sock_startup();
    compile_fixture(argv[1], out_dir, sizeof(out_dir));
    if( !ToriRSServer_ScriptsLoad(&srv, out_dir) )
    {
        printf("  FAIL the fixture pack does not load\n");
        return 1;
    }
    for( int attempt = 0; attempt < 20 && !port; attempt++ )
    {
        int candidate = 41000 + (int)((getpid() * 7 + attempt * 131) % 20000);

        if( ToriRSServer_DebugOpen(&srv, candidate, NULL) )
            port = candidate;
    }
    CHECK(port != 0, "the debugger listens");
    if( !port )
        return 1;
    g_fd = connect_to(port);

    printf("handshake\n");
    CHECK(call("initialize", "{\"adapterID\":\"torirs\",\"linesStartAt1\":true}"), "initialize");
    CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.supportsSetVariable"), 0),
          "the adapter says it can set variables");
    /* `initialized` follows attach, not initialize: breakpoints are mapped
     * through attach's localRoot/remoteRoot, so they must not come first. */
    CHECK(call("attach", "{}"), "attach");
    CHECK(await("event", "initialized"), "initialized event");

    printf("breakpoints\n");
    snprintf(args, sizeof(args),
             "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3},{\"line\":5}]}", g_src_path);
    CHECK(call("setBreakpoints", args), "setBreakpoints");
    {
        int bps = ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints");
        int b0 = ToriRSServer_DJsonAt(&g_doc, bps, 0);
        int b1 = ToriRSServer_DJsonAt(&g_doc, bps, 1);

        CHECK(ToriRSServer_DJsonLength(&g_doc, bps) == 2, "one answer per breakpoint");
        CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, b0, "verified"), 0),
              "a breakpoint on a statement line is verified");
        CHECK(ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, b0, "line"), 0) == 3,
              "and stays on its line");
        /* Line 5 is blank, between the procs: it moves to the next statement,
         * which is in the next script down -- not to the header (6), and not
         * onto the first script's implicit return. */
        if( ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, b1, "line"), 0) != 7 )
            printf("  (blank-line breakpoint answered: %s)\n", g_msg);
        CHECK(ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, b1, "line"), 0) == 7,
              "a breakpoint on a blank line moves to the next statement");
    }
    /* The pack records the source relative to the content root; a client
     * that names the file by that relative path finds it as well as one that
     * names it absolutely (source_absolute). */
    {
        const struct SSVM_Script* first = NULL;

        for( int i = 0; i < srv.scripts->count && !first; i++ )
            if( srv.scripts->scripts[i].source_path && srv.scripts->scripts[i].op_count )
                first = &srv.scripts->scripts[i];
        if( first && strcmp(first->source_path, g_src_rel) != 0 )
            printf("  (recorded source path: %s)\n", first->source_path);
        CHECK(first && strcmp(first->source_path, g_src_rel) == 0,
              "the pack records the source relative to the content root");
    }
    snprintf(args, sizeof(args), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3}]}",
             g_src_rel);
    CHECK(call("setBreakpoints", args), "setBreakpoints by the relative path");
    {
        int b0 = ToriRSServer_DJsonAt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints"), 0);

        CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonGet(&g_doc, b0, "verified"), 0),
              "a breakpoint set by the relative path is verified");
    }
    /* A client keeps its breakpoints per path as it named the file: clear the
     * relative set, or it stays beside the absolute one the rest sets. */
    snprintf(args, sizeof(args), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[]}", g_src_rel);
    CHECK(call("setBreakpoints", args), "clear the relative path's set");
    /* Keep only line 3 for the rest (set by the absolute path again). */
    snprintf(args, sizeof(args), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3}]}",
             g_src_path);
    CHECK(call("setBreakpoints", args), "setBreakpoints again replaces the set");
    CHECK(call("configurationDone", NULL), "configurationDone");

    printf("a forced trigger stops on entry\n");
    CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\"}"), "runTrigger");
    t1 = await_stopped("entry");
    CHECK(t1 > 1, "the script is a thread of its own");
    CHECK(thread_listed(t1), "listed in threads");
    CHECK(thread_listed(1), "beside the world thread");
    frames = top_frame(t1, name, sizeof(name), &line, &frame_id);
    CHECK(frames == 1, "one frame on entry");
    CHECK(strcmp(name, "[proc,dbg_outer]") == 0, "the frame is the script started");
    CHECK(line == 7, "stopped on its first statement");

    printf("continue to a breakpoint in a callee\n");
    snprintf(args, sizeof(args), "{\"threadId\":%d}", t1);
    CHECK(call("continue", args), "continue");
    CHECK(await_stopped("breakpoint") == t1, "the same thread stops at the breakpoint");
    frames = top_frame(t1, name, sizeof(name), &line, &frame_id);
    CHECK(frames == 2, "caller and callee on the stack");
    CHECK(strcmp(name, "[proc,dbg_inner]") == 0, "top frame is the callee");
    CHECK(line == 3, "at the breakpoint's line");
    ref = locals_ref(frame_id);
    CHECK(ref != 0, "the frame has locals");
    CHECK(variable(ref, "$a") == 20, "the argument reads back under its source name");
    CHECK(variable(ref, "$b") == 40, "a local reads back under its source name");
    snprintf(args, sizeof(args), "{\"expression\":\"$b\",\"frameId\":%d,\"context\":\"hover\"}",
             frame_id);
    CHECK(call("evaluate", args), "evaluate a local");
    {
        char result[32] = "";

        body_str("result", result, sizeof(result));
        CHECK(strcmp(result, "40") == 0, "a hover shows the local's value");
    }

    printf("set a local\n");
    snprintf(args, sizeof(args), "{\"variablesReference\":%d,\"name\":\"$b\",\"value\":\"99\"}", ref);
    CHECK(call("setVariable", args), "setVariable by name");
    CHECK(variable(ref, "$b") == 99, "the new value reads back");
    /* The positional label always works, named or not. */
    snprintf(args, sizeof(args), "{\"variablesReference\":%d,\"name\":\"$i1\",\"value\":\"100\"}", ref);
    CHECK(call("setVariable", args), "setVariable by slot");
    CHECK(variable(ref, "$b") == 100, "the slot is the same local");

    printf("a second script halts beside the first\n");
    CHECK(call("torirs/runTrigger", "{\"script\":\"[proc,dbg_outer]\"}"), "runTrigger again");
    t2 = await_stopped("entry");
    CHECK(t2 > 1 && t2 != t1, "a second thread");
    CHECK(thread_listed(t1) && thread_listed(t2), "both are listed");
    snprintf(args, sizeof(args), "{\"threadId\":%d}", t2);
    CHECK(call("continue", args), "continue the second");
    CHECK(await_stopped("breakpoint") == t2, "the second stops at the same breakpoint");
    frames = top_frame(t1, name, sizeof(name), &line, &frame_id);
    CHECK(frames == 2 && line == 3, "the first has not moved");

    printf("step one thread while the other waits\n");
    snprintf(args, sizeof(args), "{\"threadId\":%d}", t1);
    CHECK(call("next", args), "next");
    CHECK(await_stopped("step") == t1, "the first steps");
    frames = top_frame(t1, name, sizeof(name), &line, &frame_id);
    CHECK(line == 4, "onto the next line");
    ref = locals_ref(frame_id);
    CHECK(variable(ref, "$b") == 101, "the line ran on the value the debugger wrote");
    frames = top_frame(t2, name, sizeof(name), &line, &frame_id);
    CHECK(frames == 2 && line == 3, "the second is still at its breakpoint");

    snprintf(args, sizeof(args), "{\"threadId\":%d}", t2);
    CHECK(call("stepOut", args), "stepOut");
    CHECK(await_stopped("step") == t2, "the second steps out");
    frames = top_frame(t2, name, sizeof(name), &line, &frame_id);
    CHECK(frames == 1, "back to one frame");
    CHECK(strcmp(name, "[proc,dbg_outer]") == 0, "in the caller");
    CHECK(line == 9, "on the statement after the call");
    ref = locals_ref(frame_id);
    CHECK(variable(ref, "$y") == 41, "the callee's answer was stored (20*2+1)");

    printf("a thread that runs to the end exits\n");
    snprintf(args, sizeof(args), "{\"threadId\":%d}", t1);
    CHECK(call("continue", args), "continue the first to its end");
    {
        char reason[32] = "";
        int exited = 0;

        /* The backlog still holds both threads' "started" events. */
        while( !exited && await("event", "thread") )
        {
            body_str("reason", reason, sizeof(reason));
            exited = strcmp(reason, "exited") == 0;
        }
        CHECK(exited && body_int("threadId") == t1, "the first exited");
    }
    CHECK(!thread_listed(t1), "and is gone from threads");
    CHECK(thread_listed(t2), "while the second is still held");

    printf("a script error is held, then delivered\n");
    CHECK(call("setExceptionBreakpoints", "{\"filters\":[\"errors\"]}"), "setExceptionBreakpoints");
    CHECK(call("torirs/runTrigger", "{\"script\":\"[proc,dbg_fails]\"}"), "runTrigger a failing script");
    {
        int t3 = await_stopped("entry");
        int ref3;
        char description[160] = "";

        snprintf(args, sizeof(args), "{\"threadId\":%d}", t3);
        CHECK(call("continue", args), "continue into the error");
        CHECK(await_stopped("exception") == t3, "the error holds the script instead of ending it");
        frames = top_frame(t3, name, sizeof(name), &line, &frame_id);
        CHECK(line == 14, "the top frame is the failing line");
        ref3 = locals_ref(frame_id);
        CHECK(variable(ref3, "$zero") == 0, "the locals at the failure read back");
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t3);
        CHECK(call("exceptionInfo", args), "exceptionInfo");
        body_str("description", description, sizeof(description));
        CHECK(strstr(description, "by zero") != NULL, "it says what went wrong");
        CHECK(call("continue", args), "continue past the error");
        {
            char reason[32] = "";
            int exited = 0;

            while( !exited && await("event", "thread") )
            {
                body_str("reason", reason, sizeof(reason));
                exited = strcmp(reason, "exited") == 0 && body_int("threadId") == t3;
            }
            CHECK(exited, "the error is delivered and the script ends");
        }
        CHECK(!thread_listed(t3), "it is gone");
    }
    CHECK(call("setExceptionBreakpoints", "{\"filters\":[]}"), "errors off");
    CHECK(call("torirs/runTrigger", "{\"script\":\"[proc,dbg_fails]\"}"), "run it again");
    {
        int t4 = await_stopped("entry");

        snprintf(args, sizeof(args), "{\"threadId\":%d}", t4);
        CHECK(call("continue", args), "continue");
        for( int i = 0; i < 20; i++ )
            pump_once();
        CHECK(!thread_listed(t4), "with errors off the script just ends");
    }

    printf("conditions, hit counts and logpoints\n");
    {
        int held_before = held_count();
        char text[256] = "";

        /* A condition is a scope: this one names a player the forced run
         * does not have, so it never stops. */
        snprintf(args, sizeof(args),
                 "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3,\"condition\":\"player:nobody\"}]}",
                 g_src_path);
        CHECK(call("setBreakpoints", args), "a conditional breakpoint");
        CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.0.verified"), 0),
              "is verified");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it");
        CHECK(held_count() == held_before, "a scope that does not match does not stop");

        snprintf(args, sizeof(args),
                 "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3,\"condition\":\"frog:1\"}]}",
                 g_src_path);
        CHECK(call("setBreakpoints", args), "a condition that is not a scope");
        CHECK(!ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.0.verified"), 1),
              "is shown unverified");
        CHECK(ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.0.message"), text,
                                       sizeof(text)) && strstr(text, "scopes are") != NULL,
              "with the reason");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it");
        CHECK(held_count() == held_before, "and never stops");

        snprintf(args, sizeof(args),
                 "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3,\"hitCondition\":\"2\"}]}",
                 g_src_path);
        CHECK(call("setBreakpoints", args), "a hit count of 2");
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "first run");
        CHECK(held_count() == held_before, "the first hit passes");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "second run");
        {
            int t5 = await_stopped("breakpoint");

            CHECK(held_count() == held_before + 1, "the second hit stops");
            snprintf(args, sizeof(args), "{\"threadId\":%d}", t5);
            CHECK(call("continue", args), "continue it");
            CHECK(held_count() == held_before, "and it ends");
        }

        snprintf(args, sizeof(args),
                 "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3,\"logMessage\":\"b={$b} a={$a} in {script} {nope}\"}]}",
                 g_src_path);
        CHECK(call("setBreakpoints", args), "a logpoint");
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it");
        CHECK(await("event", "output"), "it prints");
        body_str("output", text, sizeof(text));
        CHECK(strstr(text, "b=40 a=20 in [proc,dbg_inner] {nope}") != NULL, "the locals and the script, filled in");
        CHECK(held_count() == held_before, "and does not stop");

        snprintf(args, sizeof(args), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[]}", g_src_path);
        CHECK(call("setBreakpoints", args), "clear the line breakpoints");

        CHECK(call("setFunctionBreakpoints",
                   "{\"breakpoints\":[{\"name\":\"proc:dbg_inner@zone:3200,3200\"},{\"name\":\"proc,x@npc:\"}]}"),
              "scoped function breakpoints");
        CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.0.verified"), 0),
              "a zone scope is accepted");
        CHECK(!ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.1.verified"), 1),
              "an empty scope is refused");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it");
        CHECK(held_count() == held_before, "nothing of the run stands in that zone, so it does not stop");
        CHECK(call("setFunctionBreakpoints", "{\"breakpoints\":[{\"name\":\"[proc,dbg_inner]\"}]}"),
              "the same, unscoped");
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it");
        {
            int t6 = await_stopped("function breakpoint");

            frames = top_frame(t6, name, sizeof(name), &line, &frame_id);
            CHECK(strcmp(name, "[proc,dbg_inner]") == 0, "stops on entry to the callee");
            CHECK(call("setFunctionBreakpoints", "{\"breakpoints\":[]}"), "clear");
            snprintf(args, sizeof(args), "{\"threadId\":%d}", t6);
            CHECK(call("continue", args), "continue");
            CHECK(held_count() == held_before, "and it ends");
        }
    }

    printf("zone and world pauses\n");
    backlog_clear();
    CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3203, 3205, 0), "nothing halted at first");
    CHECK(call("torirs/pauseZone", "{\"x\":3203,\"z\":3205,\"level\":0}"), "pauseZone");
    {
        int zone_thread = (int)body_int("threadId");

        CHECK(zone_thread > 1, "the zone is a thread");
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3200, 3200, 0), "its whole zone is halted");
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3207, 3207, 0), "to the far corner");
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3208, 3200, 0), "but not the next zone");
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3203, 3205, 1), "nor another level");
        CHECK(ToriRSServer_DebugHaltRefusesStep(3208, 3203, 3207, 3203, 0),
              "a walker outside cannot step in");
        CHECK(!ToriRSServer_DebugHaltRefusesStep(3209, 3203, 3208, 3203, 0),
              "a walker outside walks on elsewhere");
        {
            struct ToriRSServerNpc* npc = &srv.npcs[5];
            struct ToriRSServerPlayer* victim = &srv.players[3];
            int hp_before;

            memset(npc, 0, sizeof(*npc));
            npc->active = 1;
            npc->x = 3204;
            npc->z = 3204;
            npc->hitpoints = 10;
            npc->death_tick = -1;
            npc->generation = 7;
            hp_before = npc->hitpoints;
            ToriRSServer_CombatHitNpc(&srv, 5, 0, 3);
            CHECK(npc->hitpoints == hp_before, "a hit on an npc in a halted zone does not land");
            memset(victim, 0, sizeof(*victim));
            victim->active = 1;
            victim->pid = 3;
            victim->name37 = 12345;
            victim->x = 3202;
            victim->z = 3203;
            CHECK(ToriRSServer_DebugDeferPlayerHit(&srv, victim, 0, 4, -1), "nor one on a player there");
            victim->x = 3300;
            CHECK(!ToriRSServer_DebugDeferPlayerHit(&srv, victim, 0, 4, -1), "outside the zone a hit is not kept");
            victim->x = 3202;
            /* The npc dies elsewhere and the player logs out: both waiting hits
             * are dropped rather than landing on whatever takes the slots. */
            npc->active = 0;
            victim->active = 0;
            ToriRSServer_DebugDeliverHits(&srv);
            ToriRSServer_DebugDeliverHits(&srv);
            CHECK(npc->hitpoints == hp_before, "a hit whose npc went is dropped");
            memset(npc, 0, sizeof(*npc));
            memset(victim, 0, sizeof(*victim));
        }
        CHECK(call("torirs/resumeZone", "{\"x\":3201,\"z\":3201,\"level\":0}"), "resumeZone");
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3203, 3205, 0), "the zone runs again");
    }
    backlog_clear(); /* the zone's own "stopped" */
    CHECK(call("pause", "{\"threadId\":1}"), "pause (the world)");
    CHECK(await_stopped("pause") == 1, "the world thread stops");
    CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 1234, 2345, 2), "everywhere is halted");
    CHECK(call("continue", "{\"threadId\":1}"), "continue the world");
    CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 1234, 2345, 2), "the world runs again");
    CHECK(thread_listed(t2), "a held script outlives a world resume");

    printf("the game's Debug- rows\n");
    {
        struct ToriRSServerPlayer* admin = &srv.players[2];
        struct ToriRSServerNpc* npc = &srv.npcs[9];
        int held_before = held_count();
        int npc_index; /* npc 9 as the admin's client names it */

        memset(admin, 0, sizeof(*admin));
        admin->active = 1;
        admin->pid = 2;
        admin->name37 = 777;
        admin->x = 3100;
        admin->z = 3100;
        snprintf(admin->display_name, sizeof(admin->display_name), "admin");
        memset(npc, 0, sizeof(*npc));
        npc->active = 1;
        npc->x = 3150;
        npc->z = 3150;
        npc->death_tick = -1;
        npc->type = 42;
        /* The client names an npc by its npc-info index, which the server
         * maps per player: give npc 9 a name in the admin's map that is not
         * 9, so a request read as a world slot would miss. */
        ToriRSServer_SlotMapReset(admin);
        ToriRSServer_SlotMapAcquire(admin, 0);
        npc_index = ToriRSServer_SlotMapAcquire(admin, 9);
        CHECK(npc_index >= 0 && npc_index != 9, "the admin's client has its own index for npc 9");

        backlog_clear();
        game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_ZONE, 3101, 3102, 0);
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3100, 3100, 0), "Debug-pause zone halts it");
        CHECK(await("event", "stopped"), "and VS Code is told");
        game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE, npc_index, 0, 0);
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3150, 3150, 0), "pausing an npc's zone");
        game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3100, 3100, 0);
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3100, 3100, 0), "Debug-resume lets the zone go");
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3150, 3150, 0), "and only that one");
        game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3150, 3150, 0);
        CHECK(!srv.debug_halt->any, "both are running");
        /* A player by its player-info index (pid 2 is index 3). */
        game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE, ToriRSServer_WirePlayerIndex(2), 0, 0);
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3100, 3100, 0), "pausing a player's zone");
        game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3100, 3100, 0);
        CHECK(!srv.debug_halt->any, "and letting it go");
        /* On a world that checks passwords only an admin account may: the
         * rows are not offered to anyone else, and a request sent anyway is
         * refused, not queued. */
        {
            int checked = srv.check_passwords;

            srv.check_passwords = 1;
            game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_ZONE, 3101, 3102, 0);
            CHECK(!srv.debug_halt->any, "a player who is not an admin is refused");
            admin->account_admin = 1;
            game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_ZONE, 3101, 3102, 0);
            CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3100, 3100, 0), "an admin account is not");
            game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3100, 3100, 0);
            CHECK(!srv.debug_halt->any, "and lets it go");
            admin->account_admin = 0;
            srv.check_passwords = checked;
        }
        game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_WORLD, 0, 0, 0);
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 1, 1, 3), "Debug-pause world");
        /* The admin stands in the halted world: their request is still read. */
        game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_WORLD, 0, 0, 0);
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 1, 1, 3), "Debug-resume world");

        /* A break on the npc: the next script run for it stops, any script. */
        game_request(admin, TORIRS_CONTROL_DEBUG_BREAK_NPC, npc_index, 0, 0);
        /* Read up to now (the pauses' own events land in the backlog). */
        CHECK(thread_listed(1), "threads");
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"),
              "a script with no npc");
        CHECK(held_count() == held_before, "does not stop for the npc's break");
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"npc\":9,\"stopOnEntry\":false}"),
              "the same script for the npc");
        {
            int t7 = await_stopped("function breakpoint");

            char cont[64];

            CHECK(held_count() == held_before + 1, "stops");
            CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3150, 3150, 0), "and halts the npc's zone");
            /* The break is still on. The proc dbg_outer calls (dbg_inner) is
             * the same script going on, not a new one for the npc: Continue
             * runs it to its end instead of stopping at every call. */
            snprintf(cont, sizeof(cont), "{\"threadId\":%d}", t7);
            CHECK(call("continue", cont), "continue with the break still on");
            CHECK(held_count() == held_before, "does not stop again in the proc it calls");
            CHECK(!thread_listed(t7), "it ran to its end");
        }
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"npc\":9,\"stopOnEntry\":false}"),
              "a new script for the npc");
        {
            int t8 = await_stopped("function breakpoint");

            CHECK(held_count() == held_before + 1, "stops again: it is a new start");
            game_request(admin, TORIRS_CONTROL_DEBUG_BREAK_NPC, npc_index, 0, 0); /* toggled off */
            game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3150, 3150, 0);
            CHECK(held_count() == held_before, "Debug-resume at the npc runs its script on");
            CHECK(!thread_listed(t8), "to its end");
        }
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"npc\":9,\"stopOnEntry\":false}"),
              "after the break is toggled off");
        CHECK(held_count() == held_before, "it runs through");
        memset(npc, 0, sizeof(*npc));
        memset(admin, 0, sizeof(*admin));
    }

    printf("clocks in a halted zone wait\n");
    {
        struct ToriRSServerNpc npc;
        struct ToriRSServerPlayer* player = calloc(1, sizeof(*player));
        int saved_tick = srv.tick;

        assert(player);
        memset(&npc, 0, sizeof(npc));
        srv.tick = 100;
        npc.delayed_until = 103;   /* ahead: waits */
        npc.attack_clock = 100;    /* due this tick, which it did not get */
        npc.despawn_tick = -1;     /* none */
        npc.next_roam_tick = 90;   /* spent */
        npc.death_tick = -1;
        npc.poison_clock = 0;
        ToriRSServer_DebugFreezeNpc(&srv, &npc);
        CHECK(npc.delayed_until == 104, "a deadline ahead moves a tick later");
        CHECK(npc.attack_clock == 101, "a deadline due this tick moves too");
        CHECK(npc.despawn_tick == -1 && npc.death_tick == -1 && npc.poison_clock == 0,
              "sentinels stay");
        CHECK(npc.next_roam_tick == 90, "a spent deadline stays");

        player->timers[0].active = 1;
        player->timers[0].interval = 10;
        player->timers[0].clock = 95;  /* fires at 105 */
        player->timers[1].active = 1;
        player->timers[1].interval = 5;
        player->timers[1].clock = 80;  /* overdue already: leave it */
        player->delayed_until = 0;
        player->prevent_logout_until = 116;
        for( int i = 0; i < 30; i++ )
        {
            ToriRSServer_DebugFreezePlayer(&srv, player);
            srv.tick++;
        }
        CHECK(player->timers[0].clock == 125, "a timer 5 ticks off is 5 ticks off after a 30 tick halt");
        CHECK(player->timers[1].clock == 80, "an overdue timer is not pushed back");
        CHECK(player->prevent_logout_until == 146, "the logout guard waits as well");
        CHECK(player->delayed_until == 0, "no delay stays no delay");
        free(player);
        srv.tick = saved_tick;
    }

    printf("Run and Debug from the editor: who to run on\n");
    {
        struct ToriRSServerPlayer* runner = &srv.players[2];
        struct ToriRSServerNpc* target = &srv.npcs[9];
        char text[256];
        int items;

        memset(runner, 0, sizeof(*runner));
        runner->active = 1;
        runner->pid = 2;
        runner->x = 3100;
        runner->z = 3100;
        snprintf(runner->display_name, sizeof(runner->display_name), "admin");
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
            runner->inv[i].obj_id = -1;
        memset(target, 0, sizeof(*target));
        target->active = 1;
        target->x = 3170;
        target->z = 3120;
        target->death_tick = -1;
        target->type = 42;

        CHECK(call("torirs/candidates", "{\"kind\":\"player\"}"), "players are listed");
        items = ToriRSServer_DJsonPath(&g_doc, 0, "body.items");
        {
            int admin_listed = 0;

            for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, items); i++ )
            {
                int item = ToriRSServer_DJsonAt(&g_doc, items, i);

                if( ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, item, "player"), text,
                                             sizeof(text)) &&
                    strcmp(text, "admin") == 0 )
                    admin_listed = 1;
            }
            CHECK(admin_listed, "the logged-in admin is one of them");
        }
        CHECK(call("torirs/candidates", "{\"kind\":\"npc\",\"subject\":\"_\",\"near\":\"admin\"}"),
              "any npc, nearest the admin first");
        CHECK(body_int("items.0.npc") == 9, "npc 9 is the nearest");
        body_str("items.0.detail", text, sizeof(text));
        CHECK(strstr(text, "70 tiles away") != NULL, "and the row says how far, 70 tiles");
        CHECK(body_int("items.0.at.x") == 3170, "and where it stands, for a loc search around it");
        CHECK(body_int("items.0.at.z") == 3120, "z too");
        CHECK(!call("torirs/candidates", "{\"kind\":\"loc\",\"subject\":\"_\"}"),
              "locs with nowhere to look from are refused");
        CHECK(call("torirs/candidates", "{\"kind\":\"loc\",\"subject\":\"_\",\"near\":\"admin\"}"),
              "locs near the admin answer (none are loaded here)");
        CHECK(ToriRSServer_DJsonLength(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.items")) == 0,
              "an empty list, not an error");
        CHECK(!call("torirs/candidates", "{\"kind\":\"spaceship\"}"), "an unknown kind is refused");

        printf("Run and Debug from the editor: a script's own arguments\n");
        backlog_clear();
        CHECK(call("torirs/runTrigger",
                   "{\"script\":\"proc,dbg_args\",\"args\":["
                   "{\"type\":\"int\",\"value\":\"41\"},"
                   "{\"type\":\"string\",\"value\":\"hello\"},"
                   "{\"type\":\"coord\",\"value\":\"3200 3201 1\"},"
                   "{\"type\":\"boolean\",\"value\":\"true\"}]}"),
              "Debug with typed arguments");
        {
            int t9 = await_stopped("entry");
            char nm[128];
            int ln = 0;
            int fid = 0;
            int r;

            CHECK(t9 > 1, "stops on entry");
            top_frame(t9, nm, sizeof(nm), &ln, &fid);
            r = locals_ref(fid);
            CHECK(variable(r, "$n") == 41, "the int argument is bound");
            CHECK(variable(r, "$flag") == 1, "the boolean is bound from `true`");
            snprintf(text, sizeof(text), "{\"threadId\":%d}", t9);
            CHECK(call("continue", text), "and runs on");
        }
        CHECK(!call("torirs/runTrigger",
                    "{\"script\":\"proc,dbg_args\",\"args\":[{\"type\":\"int\",\"value\":\"1\"}]}"),
              "too few arguments are refused");
        ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "message"), text, sizeof(text));
        CHECK(strstr(text, "takes 3 int-stack and 1 string") != NULL, "naming what it takes");
        CHECK(!call("torirs/runTrigger",
                    "{\"script\":\"proc,dbg_args\",\"args\":["
                    "{\"type\":\"int\",\"value\":\"x\"},{\"type\":\"string\",\"value\":\"\"},"
                    "{\"type\":\"coord\",\"value\":\"0 0\"},{\"type\":\"boolean\",\"value\":\"no\"}]}"),
              "an int that is not a number is refused");

        printf("Run and Debug from the editor: Run does not stop\n");
        /* A breakpoint on line 3, which dbg_outer calls through. */
        snprintf(text, sizeof(text), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[{\"line\":3}]}",
                 g_src_path);
        CHECK(call("setBreakpoints", text), "a breakpoint in the callee");
        backlog_clear();
        {
            int held_before = held_count();

            CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"noStop\":true}"), "Run");
            body_str("outcome", text, sizeof(text));
            CHECK(strcmp(text, "finished") == 0, "runs to its end past the breakpoint");
            CHECK(held_count() == held_before, "and nothing is held");
            CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"),
                  "the same script under Debug");
            body_str("outcome", text, sizeof(text));
            CHECK(strcmp(text, "held") == 0, "is held at the breakpoint");
            {
                int t10 = await_stopped("breakpoint");

                snprintf(text, sizeof(text), "{\"threadId\":%d}", t10);
                CHECK(call("continue", text), "and goes on when continued");
            }
            CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_fails\",\"noStop\":true}"),
                  "Run a script that errors");
            body_str("outcome", text, sizeof(text));
            CHECK(strcmp(text, "aborted") == 0, "it aborts rather than being held on its error");
            CHECK(held_count() == held_before, "nothing is held");
        }
        CHECK(!call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"held\":0}"),
              "a backpack slot with no player is refused");
        CHECK(!call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"obj\":7}"),
              "a ground slot with nothing in it is refused");
        CHECK(!call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"player\":\"admin\",\"held\":0}"),
              "an empty backpack slot is refused");

        printf("Run and Debug from the editor: the item used on the target\n");
        runner->inv[3].obj_id = 1925;
        runner->inv[3].count = 1;
        runner->last_useitem = -1;
        runner->last_useslot = -1;
        CHECK(call("torirs/runTrigger",
                   "{\"script\":\"proc,dbg_outer\",\"player\":\"admin\",\"useHeld\":3,\"noStop\":true}"),
              "a use-on run names the backpack slot used");
        CHECK(runner->last_useitem == 1925, "it becomes last_useitem, what a ...u trigger reads");
        CHECK(runner->last_useslot == 3, "and last_useslot");
        CHECK(!call("torirs/runTrigger",
                    "{\"script\":\"proc,dbg_outer\",\"player\":\"admin\",\"useHeld\":4}"),
              "an empty slot to use is refused");

        snprintf(text, sizeof(text), "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[]}", g_src_path);
        CHECK(call("setBreakpoints", text), "clear it");
        memset(target, 0, sizeof(*target));
        memset(runner, 0, sizeof(*runner));
    }

    printf("a held or parked script keeps its own entities and its own code\n");
    {
        struct ToriRSServerPlayer* runner = &srv.players[4];
        struct ToriRSServerNpc* npc = &srv.npcs[12];
        int held_before = held_count();
        int live_before;
        int th;
        int frame_id;
        char text[512];
        char why[256];
        int changed = 0;

        memset(runner, 0, sizeof(*runner));
        runner->active = 1;
        runner->pid = 4;
        runner->name37 = 4444;
        runner->login_generation = 3;
        runner->x = 3300;
        runner->z = 3300;
        snprintf(runner->display_name, sizeof(runner->display_name), "runner4");
        memset(npc, 0, sizeof(*npc));
        npc->active = 1;
        npc->x = 3301;
        npc->z = 3300;
        npc->hitpoints = 10;
        npc->death_tick = -1;
        npc->type = 42;
        npc->generation = 7;

        /* A dialogue-like wait on the player that names the npc; the npc is
         * freed and its slot taken by another npc before the wait ends. */
        live_before = srv.script_env->live_states;
        CHECK(call("torirs/runTrigger",
                   "{\"script\":\"proc,hd_wait\",\"player\":\"runner4\",\"npc\":12,\"noStop\":true}"),
              "a script that p_delays with an npc");
        body_str("outcome", text, sizeof(text));
        CHECK(strcmp(text, "waiting") == 0, "parks on its player");
        ToriRSServer_WorldNpcFree(&srv, 12);
        ToriRSServer_WorldNpcReap(&srv);
        npc->generation = 8;
        npc->active = 1;
        srv.tick += 5;
        ToriRSServer_WorldSetActive(&srv, runner);
        ToriRSServer_ScriptsResumePlayer(&srv);
        ToriRSServer_WorldSetActive(&srv, NULL);
        CHECK(npc->active_script == NULL, "resumed, it does not npc_delay on the npc that took the slot");
        CHECK(runner->active_script == NULL, "it ended, finding no npc");
        CHECK(srv.script_env->live_states == live_before, "and was released");

        /* Its own parked script goes with a freed npc. */
        live_before = srv.script_env->live_states;
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_npc_wait\",\"npc\":12,\"noStop\":true}"),
              "a script that npc_delays");
        CHECK(npc->active_script != NULL, "parks on its npc");
        CHECK(srv.script_env->live_states == live_before + 1, "one state more is live");
        ToriRSServer_WorldNpcFree(&srv, 12);
        CHECK(npc->active_script == NULL, "freeing the npc empties its seat");
        CHECK(srv.script_env->live_states == live_before, "and releases the script, no leak");
        ToriRSServer_WorldNpcReap(&srv);
        npc->generation = 9;
        npc->active = 1;

        /* Held by the debugger when its npc is freed. */
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_npc_wait\",\"npc\":12}"),
              "Debug a script on the npc");
        th = await_stopped("entry");
        CHECK(held_state(th) != NULL, "it is held");
        live_before = srv.script_env->live_states;
        CHECK(thread_name_of(th, text, sizeof(text)) && strstr(text, "npc #12") != NULL,
              "its thread names the npc");
        ToriRSServer_WorldNpcFree(&srv, 12);
        CHECK(held_state(th) && ToriRSServer_ScriptsSubjectRemoved(held_state(th)) &&
                  strstr(ToriRSServer_ScriptsSubjectRemoved(held_state(th)), "subject removed") != NULL,
              "the thread is marked subject removed");
        ToriRSServer_WorldNpcReap(&srv);
        npc->generation = 10;
        npc->active = 1;
        CHECK(thread_name_of(th, text, sizeof(text)) && strstr(text, "subject removed") != NULL &&
                  strstr(text, "npc #12") == NULL,
              "it is still listed, says so, and does not name the npc now in the slot");
        CHECK(top_frame(th, text, sizeof(text), &changed, &frame_id) == 1 &&
                  strcmp(text, "[proc,hd_npc_wait]") == 0,
              "its stack is still readable");
        snprintf(text, sizeof(text), "{\"threadId\":%d}", th);
        CHECK(!call("next", text), "a step is refused");
        {
            char message[320] = "";

            ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, 0, "message"), message,
                                     sizeof(message));
            CHECK(strstr(message, "subject removed") != NULL, "with the reason");
        }
        CHECK(call("continue", text), "Continue is taken");
        CHECK(!thread_listed(th), "and ends the script");
        CHECK(npc->active_script == NULL, "which never reached the new npc");
        CHECK(srv.script_env->live_states == live_before - 1, "it was released");
        CHECK(held_count() == held_before, "nothing else is held");

        /* A login that takes a held thread's pid is not its player. */
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"player\":\"runner4\"}"),
              "Debug a script as a player");
        th = await_stopped("entry");
        CHECK(held_state(th) && ToriRSServer_ScriptStatePlayer(&srv, held_state(th), 0) == runner,
              "the held state names its player");
        runner->login_generation = 4;
        CHECK(held_state(th) && ToriRSServer_ScriptStatePlayer(&srv, held_state(th), 0) == NULL,
              "the next login on that pid is not that player");
        runner->login_generation = 3;
        snprintf(text, sizeof(text), "{\"threadId\":%d}", th);
        CHECK(call("continue", text), "continue it");

        /* A loc: keyed by tile, level, shape and type across a wait, never by
         * its slot. A rebuild that puts another loc on the tile is not it. */
        {
            struct ToriRSServerLocOps ops;

            ToriRSServer_LocOpsDefault(&ops);
            for( int pass = 0; pass < 2; pass++ )
            {
                struct ToriRSServerDebugStart start;
                enum ToriRSServerDebugRunOutcome outcome;

                ToriRSServer_ZoneLocChanged(&srv, 3400, 3400, 0, 10, 1530, 0, -1, 0, 0, &ops);
                memset(&start, 0, sizeof(start));
                start.name = "[proc,hd_loc_wait]";
                start.npc_slot = -1;
                start.loc_handle = ToriRSServer_ScriptZoneLocHandle(3400, 3400, 0, 10);
                live_before = srv.script_env->live_states;
                outcome = ToriRSServer_ScriptsDebugStart(&srv, &start, why, sizeof(why));
                CHECK(outcome != TORIRSSERVER_DEBUG_RUN_REFUSED && outcome != TORIRSSERVER_DEBUG_RUN_ABORTED,
                      "a script that waits on the world queue holding a loc");
                if( pass == 1 )
                    ToriRSServer_ZoneLocChanged(&srv, 3400, 3400, 0, 10, 1531, 0, -1, 0, 0, &ops);
                CHECK(call("setExceptionBreakpoints", "{\"filters\":[\"errors\"]}"), "errors on");
                backlog_clear();
                ToriRSServer_ScriptsResumeWorld(&srv);
                if( pass == 0 )
                {
                    CHECK(held_count() == held_before, "the same loc: it reads its coord and ends");
                    CHECK(srv.script_env->live_states == live_before, "and is released");
                }
                else
                {
                    th = await_stopped("exception");
                    CHECK(th > 1, "another loc on its tile: it has no active loc, and stops on that");
                    snprintf(text, sizeof(text), "{\"threadId\":%d}", th);
                    CHECK(call("exceptionInfo", text), "exceptionInfo");
                    CHECK(call("continue", text), "continue delivers the error");
                    CHECK(held_count() == held_before, "and nothing is held");
                }
                CHECK(call("setExceptionBreakpoints", "{\"filters\":[]}"), "errors off");
            }
        }

        /* Script generations: a held caller keeps calling into its own table
         * after a reload changed its callee's signature; a new start runs the
         * new pair. */
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_caller\"}"), "Debug the caller");
        {
            int old_thread = await_stopped("entry");
            int new_thread;
            int line;

            recompile_fixture_b(argv[1], out_dir, 1);
            CHECK(ToriRSServer_ScriptsReload(&srv, out_dir, &changed, why, sizeof(why)),
                  "the edited pack swaps in");
            if( why[0] )
                printf("  (reload: %s)\n", why);
            CHECK(changed >= 2, "the callee and its caller changed");
            CHECK(ToriRSServer_ScriptsRetiredCount(&srv) == 1, "the old table is retired, not freed");
            CHECK(ToriRSServer_ScriptsRetiredCount(&srv) == 1 && ToriRSServer_ScriptsRetiredPins(&srv, 0) >= 1,
                  "the held caller pins it");
            CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_caller\"}"), "Debug the new caller");
            new_thread = await_stopped("entry");
            snprintf(text, sizeof(text), "{\"threadId\":%d}", old_thread);
            CHECK(call("next", text), "step the old caller over its call");
            CHECK(await_stopped("step") == old_thread, "it steps (its call did not underflow)");
            top_frame(old_thread, text, sizeof(text), &line, &frame_id);
            CHECK(variable(locals_ref(frame_id), "$r") == 42, "the old caller called the old callee");
            snprintf(text, sizeof(text), "{\"threadId\":%d}", new_thread);
            CHECK(call("next", text), "step the new caller");
            CHECK(await_stopped("step") == new_thread, "it steps");
            top_frame(new_thread, text, sizeof(text), &line, &frame_id);
            CHECK(variable(locals_ref(frame_id), "$r") == 142, "the new caller called the new callee");
            snprintf(text, sizeof(text), "{\"threadId\":%d}", old_thread);
            CHECK(call("continue", text), "continue the old caller");
            snprintf(text, sizeof(text), "{\"threadId\":%d}", new_thread);
            CHECK(call("continue", text), "continue the new caller");
            CHECK(held_count() == held_before, "both ran to their end");
            /* The threads held since the earlier stanzas started under that
             * same table and still pin it; nothing else does. */
            ToriRSServer_ScriptsRetireSweep(&srv);
            CHECK(ToriRSServer_ScriptsRetiredCount(&srv) == (held_before > 0 ? 1 : 0),
                  "the old table is freed once nothing pins it");
        }

        /* Twenty reloads, each table pinned by a held thread: none refused. */
        {
            int refused = 0;
            int callers[20];
            int retired_before = ToriRSServer_ScriptsRetiredCount(&srv);

            for( int i = 0; i < 20; i++ )
            {
                CHECK(call("torirs/runTrigger", "{\"script\":\"proc,hd_caller\"}"), "Debug a caller");
                callers[i] = await_stopped("entry");
                if( !ToriRSServer_ScriptsReload(&srv, out_dir, &changed, why, sizeof(why)) )
                {
                    printf("  (reload %d refused: %s)\n", i, why);
                    refused++;
                }
            }
            CHECK(refused == 0, "twenty reloads with every old table pinned are all taken");
            CHECK(ToriRSServer_ScriptsRetiredCount(&srv) == retired_before + 20, "twenty tables are retired");
            for( int i = 0; i < retired_before + 20; i++ )
                CHECK(ToriRSServer_ScriptsRetiredPins(&srv, i) >= 1, "each pinned by a thread");
            for( int i = 0; i < 20; i++ )
            {
                snprintf(text, sizeof(text), "{\"threadId\":%d}", callers[i]);
                CHECK(call("continue", text), "continue a caller");
            }
            CHECK(held_count() == held_before, "every caller ran to its end");
            ToriRSServer_ScriptsRetireSweep(&srv);
            CHECK(ToriRSServer_ScriptsRetiredCount(&srv) == retired_before, "and every one of them is freed");
        }
        /* The fixture as the later stanzas know it: its text and its build. */
        recompile_fixture_b(argv[1], out_dir, 0);
        CHECK(ToriRSServer_ScriptsReload(&srv, out_dir, &changed, why, sizeof(why)), "the fixture is put back");
        memset(npc, 0, sizeof(*npc));
        memset(runner, 0, sizeof(*runner));
    }

    printf("disconnect releases everything\n");
    CHECK(call("disconnect", NULL), "disconnect");
    for( int i = 0; i < 10; i++ )
        pump_once();
    {
        int held = 0;

        for( int i = 0; i < ToriRSServer_DebugHeldCount(&srv); i++ )
            held += ToriRSServer_DebugHeldState(&srv, i) != NULL;
        CHECK(held == 0, "no script is held after the client goes");
    }
    CHECK(!srv.debug_halt->any, "and nothing is halted");

    printf("a logout releases a held thread with no DAP client attached\n");
    {
        struct ToriRSServerPlayer* admin = &srv.players[2];
        struct ToriRSServerNpc* npc = &srv.npcs[9];
        int npc_index;
        int live_before;

        memset(admin, 0, sizeof(*admin));
        admin->active = 1;
        admin->pid = 2;
        admin->name37 = 777;
        admin->login_generation = 5;
        admin->x = 3100;
        admin->z = 3100;
        snprintf(admin->display_name, sizeof(admin->display_name), "admin");
        memset(npc, 0, sizeof(*npc));
        npc->active = 1;
        npc->x = 3150;
        npc->z = 3150;
        npc->hitpoints = 10;
        npc->death_tick = -1;
        npc->type = 42;
        ToriRSServer_SlotMapReset(admin);
        ToriRSServer_SlotMapAcquire(admin, 0);
        npc_index = ToriRSServer_SlotMapAcquire(admin, 9);
        /* VS Code is gone, not only detached: its socket is closed. */
        sock_close(g_fd);
        g_fd = -1;
        pump_until_disconnected();
        CHECK(!ToriRSServer_DebugClientConnected(&srv), "no DAP client is attached");
        game_request(admin, TORIRS_CONTROL_DEBUG_BREAK_NPC, npc_index, 0, 0);
        live_before = srv.script_env->live_states;
        ToriRSServer_WorldSetActive(&srv, admin);
        ToriRSServer_ScriptsRunProcOnNpc(&srv, "[proc,dbg_outer]", 9);
        ToriRSServer_WorldSetActive(&srv, NULL);
        CHECK(held_count() == 1, "an in-game Debug-break holds the npc's script for the admin");
        ToriRSServer_DebugPlayerGone(&srv, admin);
        CHECK(held_count() == 0, "the admin's logout releases it");
        CHECK(srv.script_env->live_states == live_before, "and frees it");
        CHECK(!srv.debug_halt->any, "and nothing is halted");

        /* A pause the game made outlives the last DAP client; one the
         * client made goes with it. */
        g_fd = connect_to(port);
        g_in_len = 0;
        backlog_clear();
        CHECK(call("initialize", "{\"adapterID\":\"torirs\"}"), "a client attaches again");
        CHECK(call("attach", "{}"), "attach");
        game_request(admin, TORIRS_CONTROL_DEBUG_PAUSE_ZONE, 3101, 3102, 0);
        CHECK(call("torirs/pauseZone", "{\"x\":3400,\"z\":3400,\"level\":0}"), "and pauses a zone itself");
        sock_close(g_fd);
        g_fd = -1;
        pump_until_disconnected();
        CHECK(!ToriRSServer_DebugClientConnected(&srv), "the last client is gone");
        CHECK(ToriRSServer_DebugHaltIs(srv.debug_halt, 3100, 3100, 0), "the game's Debug-pause stays");
        CHECK(!ToriRSServer_DebugHaltIs(srv.debug_halt, 3400, 3400, 0), "the client's own pause went with it");
        game_request(admin, TORIRS_CONTROL_DEBUG_RESUME_AT, 3100, 3100, 0);
        CHECK(!srv.debug_halt->any, "Debug-resume lets it go");
        game_request(admin, TORIRS_CONTROL_DEBUG_BREAK_NPC, npc_index, 0, 0); /* toggled off */
        memset(npc, 0, sizeof(*npc));
        memset(admin, 0, sizeof(*admin));
    }

    sock_close(g_fd);
    ToriRSServer_DebugClose(&srv);

    printf("a server with a token\n");
    {
        int tport = 0;

        for( int attempt = 0; attempt < 20 && !tport; attempt++ )
        {
            int candidate = 41000 + (int)((getpid() * 11 + attempt * 173 + 7) % 20000);

            if( ToriRSServer_DebugOpen(&srv, candidate, "s3cret") )
                tport = candidate;
        }
        CHECK(tport != 0, "listens");
        g_fd = connect_to(tport);
        g_in_len = 0;
        backlog_clear();
        CHECK(call("initialize", "{\"adapterID\":\"torirs\"}"), "initialize needs no token");
        CHECK(!call("threads", NULL), "nothing else is answered before attach");
        CHECK(!call("attach", "{\"token\":\"guess\"}"), "a wrong token is refused");
        for( int i = 0; i < 5; i++ )
            pump_once();
        CHECK(!ToriRSServer_DebugClientConnected(&srv), "and the link is dropped");
        sock_close(g_fd);

        g_fd = connect_to(tport);
        g_in_len = 0;
        backlog_clear();
        CHECK(call("initialize", "{\"adapterID\":\"torirs\"}"), "initialize again");
        CHECK(call("attach", "{\"token\":\"s3cret\"}"), "the right token attaches");
        CHECK(call("threads", NULL), "and the session is open");

        printf("the token is asked of each client\n");
        {
            struct TestClient first;
            struct TestClient second;

            /* The connection above becomes the first client. */
            memset(&first, 0, sizeof(first));
            first.in = malloc(sizeof(g_in));
            assert(first.in);
            g_current = &first;
            client_park();
            memset(&second, 0, sizeof(second));
            second.in = malloc(sizeof(g_in));
            assert(second.in);
            second.fd = connect_to(tport);
            second.seq = 1;
            client_use(&second);
            CHECK(call("initialize", "{\"adapterID\":\"torirs\"}"), "a second client initializes");
            CHECK(!call("threads", NULL), "and is answered nothing else, though the first is in");
            CHECK(!call("attach", "{\"token\":\"guess\"}"), "its wrong token is refused");
            pump_some();
            client_close(&second);
            client_use(&first);
            CHECK(ToriRSServer_DebugClientConnected(&srv), "the first is still connected");
            CHECK(call("threads", NULL), "and still answered");
            client_close(&first);
        }
        ToriRSServer_DebugClose(&srv);
    }

    printf("two clients at once\n");
    backlog_clear();
    g_in_len = 0;
    {
        int mport = open_debugger(NULL);
        struct TestClient a;
        struct TestClient b;
        int line_a = 3; /* dbg_inner: $b = calc($b + 1); */
        int line_b = 9; /* dbg_outer: $x = calc($y + 1); */
        int id_a;
        int id_b;
        int t;

        CHECK(mport != 0, "a debugger listens in this package's ports");
        if( !mport )
            return 1;
        CHECK(client_open(&a, mport, "{}"), "client A attaches");
        CHECK(client_open(&b, mport, "{}"), "client B attaches beside it");
        client_use(&a);
        CHECK(set_lines(g_src_path, &line_a, 1, NULL) && answer_verified(0), "A sets a breakpoint");
        id_a = answer_int(0, "id");
        client_use(&b);
        CHECK(set_lines(g_src_path, &line_b, 1, NULL) && answer_verified(0), "B sets another");
        id_b = answer_int(0, "id");
        CHECK(id_a != id_b, "each breakpoint has its own id");

        client_use(&a);
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"),
              "A runs a script through both");
        t = await_stopped("breakpoint");
        CHECK(t > 1 && stopped_hit_id() == id_a, "A's breakpoint stops it, and A is told");
        client_use(&b);
        CHECK(await_stopped("breakpoint") == t, "B is told of the same stop");
        {
            int ln = 0;
            int fid = 0;
            char nm[128];

            CHECK(top_frame(t, nm, sizeof(nm), &ln, &fid) == 2 && ln == line_a,
                  "B reads the stack of a thread A's breakpoint stopped");
        }
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t);
        CHECK(call("continue", args), "B continues it");
        CHECK(await_stopped("breakpoint") == t && stopped_hit_id() == id_b, "B's breakpoint stops it next");
        client_use(&a);
        CHECK(await_stopped("breakpoint") == t, "and A is told");

        CHECK(call("disconnect", NULL), "A disconnects");
        client_close(&a);
        client_use(&b);
        pump_some();
        CHECK(held_count() == 1, "the thread stays held while B is attached");
        CHECK(thread_listed(t), "B still lists it");
        CHECK(call("continue", args), "and B continues it");
        pump_some();
        CHECK(held_count() == 0, "to its end");

        printf("a dropped client takes only its own breakpoints\n");
        CHECK(client_open(&a, mport, "{}"), "A attaches again");
        CHECK(set_lines(g_src_path, &line_a, 1, NULL) && answer_verified(0), "A sets its breakpoint again");
        id_a = answer_int(0, "id");
        client_close(&a); /* no disconnect: the link just goes */
        client_use(&b);
        pump_some();
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "run it again");
        t = await_stopped("breakpoint");
        CHECK(stopped_hit_id() == id_b, "only B's breakpoint is left to stop it");
        {
            int ln = 0;
            int fid = 0;
            char nm[128];

            top_frame(t, nm, sizeof(nm), &ln, &fid);
            CHECK(ln == line_b, "at B's line");
        }
        printf("the last client leaving lets everything go\n");
        client_close(&b);
        pump_some();
        CHECK(held_count() == 0, "with no client left, the held script runs on");
        CHECK(!srv.debug_halt->any, "and nothing is halted");
    }

    printf("a reload: events, generations, and old frames\n");
    {
        int rport = 0;
        struct TestClient c;
        struct TestClient d;
        int c_lines[2] = { 2, 4 }; /* v1 dbg_inner: def_int $b = ..., return($b) */
        int d_line = 4;            /* v2 dbg_inner: $b = calc($b + 1); */
        int id_c2;
        int id_c4;
        int id_d;
        int t_old;
        int changed = 0;
        char why[512] = "";
        char text[256];
        uint32_t g0;
        char gen_old[32];
        char gen_said[64];
        char gen_frame[64];

        ToriRSServer_DebugClose(&srv);
        rport = open_debugger(NULL);
        CHECK(rport != 0, "a fresh debugger listens");
        if( !rport )
            return 1;
        CHECK(client_open(&c, rport, "{}"), "client C attaches");
        CHECK(set_lines(g_src_path, c_lines, 2, k_source), "C sets breakpoints with the file's checksum");
        CHECK(answer_verified(0) && answer_verified(1), "the file matches the running build: verified");
        id_c2 = answer_int(0, "id");
        id_c4 = answer_int(1, "id");
        CHECK(set_lines(g_src_path, c_lines, 2, "something else\n"), "the same with a checksum that differs");
        CHECK(!answer_verified(0) && !answer_verified(1), "a file that differs from the build binds nothing");
        ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoints.0.message"), text,
                                 sizeof(text));
        CHECK(strstr(text, "file changed since the running build") != NULL, "and says why");
        /* The extension sends the bytes as they are and with CRLF made LF:
         * either matching is a match. */
        snprintf(args, sizeof(args),
                 "{\"source\":{\"path\":\"%s\",\"checksums\":[{\"algorithm\":\"ssc64\",\"checksum\":"
                 "\"0123456789abcdef\"},{\"algorithm\":\"ssc64\",\"checksum\":\"%016llx\"}]},"
                 "\"breakpoints\":[{\"line\":2}]}",
                 g_src_path, (unsigned long long)ssc_hash_bytes(k_source, strlen(k_source), SSC_HASH_SEED));
        CHECK(call("setBreakpoints", args) && answer_verified(0), "a second checksum that matches binds");
        CHECK(answer_int(0, "id") == id_c2, "a line that keeps its breakpoint keeps its id");
        CHECK(set_lines(g_src_path, c_lines, 2, k_source) && answer_verified(0) && answer_verified(1),
              "the matching checksum again");
        id_c4 = answer_int(1, "id");

        CHECK(client_open(&d, rport, "{}"), "client D attaches");
        /* D has the edited file saved, not yet repacked: its breakpoint
         * waits for the build that has it. */
        CHECK(set_lines(g_src_path, &d_line, 1, k_source_v2), "D sets a breakpoint in the edited file");
        CHECK(!answer_verified(0), "unverified until the repack");
        id_d = answer_int(0, "id");

        client_use(&c);
        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"), "C runs the script");
        t_old = await_stopped("breakpoint");
        CHECK(stopped_hit_id() == id_c2, "held at C's first breakpoint, on the running build");
        backlog_clear();

        /* The pack's generation before this edit: earlier stanzas may have
         * rebuilt the fixture already (package D's reload checks). */
        g0 = srv.scripts->generation;
        snprintf(gen_old, sizeof(gen_old), "generation %u", g0);
        snprintf(gen_said, sizeof(gen_said), "scripts reloaded: generation %u -> %u", g0, g0 + 1);
        snprintf(gen_frame, sizeof(gen_frame), "(generation %u, previous build)", g0);
        write_fixture(k_source_v2);
        CHECK(recompile_fixture(out_dir), "the edited fixture compiles into the same pack");
        CHECK(ToriRSServer_ScriptsReload(&srv, out_dir, &changed, why, sizeof(why)), "the server swaps it in");
        if( why[0] )
            printf("  (reload: %s)\n", why);
        CHECK(held_count() == 1, "the held thread is still held, on the old table");

        CHECK(await("event", "breakpoint"), "C is told its breakpoints changed");
        body_str("reason", text, sizeof(text));
        CHECK(strcmp(text, "changed") == 0, "reason changed");
        CHECK(!ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoint.verified"), 1),
              "C's file no longer matches the build: unverified");
        CHECK(await("event", "invalidated"), "C is told the held stacks are invalid");
        CHECK(body_int("threadId") == t_old, "for the held thread");
        CHECK(await("event", "torirs/scriptsReloaded"), "C gets torirs/scriptsReloaded");
        CHECK(body_int("fromGeneration") == (int64_t)g0 && body_int("toGeneration") == (int64_t)g0 + 1,
              "with both generations, from the pack");
        if( body_int("changedCount") != 1 )
            printf("  (scriptsReloaded: %s)\n", g_msg);
        CHECK(body_int("changedCount") == 1, "one script changed");
        body_str("changedScripts.0", text, sizeof(text));
        CHECK(strcmp(text, "[proc,dbg_inner]") == 0, "and it is named");
        CHECK(body_int("heldOnOld.0") == t_old, "the held thread is on the old table");
        {
            int said = 0;

            while( !said && await("event", "output") )
            {
                body_str("output", text, sizeof(text));
                said = strstr(text, gen_said) != NULL;
            }
            CHECK(said, "and the Debug Console says so in words");
        }

        client_use(&d);
        CHECK(await("event", "breakpoint"), "D is told its breakpoint now binds");
        CHECK(ToriRSServer_DJsonBool(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.breakpoint.verified"), 0) &&
                  body_int("breakpoint.id") == id_d && body_int("breakpoint.line") == d_line,
              "verified, on its line");
        CHECK(await("event", "torirs/scriptsReloaded"), "D gets torirs/scriptsReloaded too");

        client_use(&c);
        {
            int frames_n;
            int top;
            char nm[160] = "";
            char hint[32] = "";

            snprintf(args, sizeof(args), "{\"threadId\":%d}", t_old);
            CHECK(call("stackTrace", args), "the old thread's stack");
            frames_n = ToriRSServer_DJsonLength(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.stackFrames"));
            top = ToriRSServer_DJsonAt(&g_doc, ToriRSServer_DJsonPath(&g_doc, 0, "body.stackFrames"), 0);
            ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "name"), nm, sizeof(nm));
            ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "presentationHint"), hint,
                                     sizeof(hint));
            CHECK(frames_n == 2, "has both frames");
            CHECK(strstr(nm, gen_frame) != NULL, "a frame on the old table says so");
            CHECK(strcmp(hint, "subtle") == 0, "and is shown subtle");
            CHECK(ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, top, "line"), 0) == 2,
                  "its line is the old build's");
        }
        {
            int threads = 0;
            int named = 0;

            CHECK(call("threads", NULL), "threads");
            threads = ToriRSServer_DJsonPath(&g_doc, 0, "body.threads");
            for( int i = 0; i < ToriRSServer_DJsonLength(&g_doc, threads); i++ )
            {
                int th = ToriRSServer_DJsonAt(&g_doc, threads, i);

                if( ToriRSServer_DJsonInt(&g_doc, ToriRSServer_DJsonGet(&g_doc, th, "id"), 0) == t_old &&
                    ToriRSServer_DJsonString(&g_doc, ToriRSServer_DJsonGet(&g_doc, th, "name"), text, sizeof(text)) )
                    named = strstr(text, gen_old) != NULL;
            }
            CHECK(named, "the thread's name carries its generation");
        }

        /* The old frame runs on: D's breakpoint is armed for the new table
         * only, so whatever pc it has there means nothing to the old body;
         * the old frame stops at its own next breakpoint (C's line 4, as it
         * was bound when that table ran). */
        snprintf(args, sizeof(args), "{\"threadId\":%d}", t_old);
        backlog_clear();
        CHECK(call("continue", args), "continue the old frame");
        CHECK(await_stopped("breakpoint") == t_old, "it stops again");
        if( stopped_hit_id() != id_c4 )
            printf("  (old frame stopped by %d; C's line 4 is %d, D's is %d)\n", stopped_hit_id(), id_c4, id_d);
        CHECK(stopped_hit_id() == id_c4, "at its own breakpoint, not at D's");
        {
            int ln = 0;
            int fid = 0;
            char nm[160];

            top_frame(t_old, nm, sizeof(nm), &ln, &fid);
            CHECK(ln == 4, "on the old build's line 4");
        }
        CHECK(call("continue", args), "and on to its end");
        pump_some();
        CHECK(held_count() == 0, "the old frame is done");

        backlog_clear();
        CHECK(call("torirs/runTrigger", "{\"script\":\"proc,dbg_outer\",\"stopOnEntry\":false}"),
              "a new run, on the new table");
        {
            int t_new = await_stopped("breakpoint");
            int ln = 0;
            int fid = 0;
            char nm[160];

            CHECK(stopped_hit_id() == id_d, "stops at D's breakpoint");
            top_frame(t_new, nm, sizeof(nm), &ln, &fid);
            CHECK(ln == d_line, "on the new build's line");
            CHECK(strstr(nm, "previous build") == NULL, "a frame on the current table is not labelled");
            snprintf(args, sizeof(args), "{\"threadId\":%d}", t_new);
            CHECK(call("continue", args), "continue");
            pump_some();
            CHECK(held_count() == 0, "and it ends: C's stale breakpoints did not stop it");
        }
        client_close(&c);
        client_close(&d);
        pump_some();
        ToriRSServer_DebugClose(&srv);
    }
    debugger_and_editor(out_dir);
    {
        char dir[300];

        snprintf(dir, sizeof(dir), "%.*s", (int)(strlen(out_dir) - 4), out_dir);
        ToriRSServer_PackRemoveTree(dir);
    }

    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
