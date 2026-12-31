/*
 * The script debugger's DAP server. docs/SCRIPT_DEBUGGER.md is the design.
 *
 * THREADS
 *
 * A thread is one of:
 *   - SCRIPT: a held SSVM_State (it halted on a breakpoint, a step or an
 *     entry stop). Runnable: continue / next / stepIn / stepOut act on it
 *     alone, immediately, between ticks.
 *   - ZONE / INSTANCE / WORLD: a pause the user asked for. Not a script; its
 *     one frame's scopes list what is in the halted area. `continue` on it is
 *     "resume this pause".
 * Every thread holds zones in the halt registry (a pause holds its area; a
 * script holds the zones its entities stand in), and a zone runs again when
 * nothing holds it.
 *
 * CLIENTS
 *
 * Up to DBG_CLIENTS_MAX DAP connections at once. Each has its own line and
 * function breakpoints, exception filter, path roots, token check and message
 * sequence; the threads are the server's, so a stop is told to every
 * attached client and any of them may inspect, step or continue any thread.
 * A client that leaves takes only its own breakpoints with it; held scripts
 * run on only when the last attached client leaves.
 *
 * SCRIPT TABLES
 *
 * A reload swaps the script table while held and parked frames still run the
 * previous one. The VM keeps a breakpoint set per table (ssvm_debug.h); the
 * current one is bound from every client's breakpoints (bind_all), a retired
 * one stays as it was armed until no state runs its table (prune_tables).
 *
 * VARIABLE REFERENCES
 *
 * Encoded, not tabled: `kind << 20 | param`. Several threads are stopped at
 * once and another can run between two requests, so a table reset per
 * "continue" would invalidate the views of the threads that did NOT move.
 * An encoded reference re-reads live state every time it is expanded.
 */

#include "mem/torirs_mem.h"
#include "torirs_server_debug.h"

#include "torirs_server.h"
#include "net/torirs_control.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_boot.h"
#include "torirs_server_debug_json.h"
#include "torirs_server_mapinstance.h"
#include "torirs_server_scene.h"
#include "torirs_server_zone.h"
#include "ssvm.h"
#include "ssvm_debug.h"
#include "ssvm_provider.h"
#include "ssvm_script.h"
#include "ssvm_strpool.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Sockets: Winsock on Windows (the host has called WSAStartup), POSIX
 * elsewhere. The descriptors are kept as int on both, as the host's are. */
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int dbg_ssize;
static void
sock_close(int fd)
{
    closesocket((SOCKET)fd);
}
static int
sock_would_block(void)
{
    int e = WSAGetLastError();

    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}
static void
set_nonblocking(int fd)
{
    u_long on = 1;

    ioctlsocket((SOCKET)fd, FIONBIO, &on);
}
static const char*
sock_error(void)
{
    static char text[32];

    snprintf(text, sizeof(text), "winsock error %d", WSAGetLastError());
    return text;
}
#define DBG_SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef ssize_t dbg_ssize;
static void
sock_close(int fd)
{
    close(fd);
}
static int
sock_would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
static void
set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);

    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}
static const char*
sock_error(void)
{
    return strerror(errno);
}
/* A VS Code that went away mid-reply must not SIGPIPE the server. */
#if defined(MSG_NOSIGNAL)
#define DBG_SEND_FLAGS MSG_NOSIGNAL
#else
#define DBG_SEND_FLAGS 0
#endif
#endif

enum
{
    DBG_THREADS_MAX = 128,
    DBG_THREAD_ZONES_MAX = 8,
    DBG_SOURCES_MAX = 256,
    DBG_SOURCE_LINES_MAX = 64,
    DBG_FUNCTION_BPS_MAX = 32,
    /* Line breakpoints that carry a condition, a hit count or a log message;
     * a plain one needs no entry. */
    DBG_LINE_EXTRAS_MAX = 256,
    DBG_DEFERRED_HITS_MAX = 256,
    /* In-game "Debug-" rows (docs/SCRIPT_DEBUGGER.md §6). */
    DBG_GAME_REQS_MAX = 32,
    DBG_GAME_BPS_MAX = 32,
    DBG_LOG_MAX = 256,
    DBG_PATH_MAX = 512,
    DBG_INBUF_MAX = 1 << 20,
    /* DAP clients attached at once (two VS Code windows, VS Code and the
     * editor's web relay). A further connection waits in the listen backlog
     * until one leaves. */
    DBG_CLIENTS_MAX = 4,
    /* Names listed in a torirs/scriptsReloaded event; the count is always
     * whole. */
    DBG_RELOAD_NAMES_MAX = 64,
    /* Thread ids below this are never a script's; 1 is the world pause. */
    DBG_THREAD_WORLD_ID = 1,
    DBG_FIRST_SCRIPT_ID = 100,
};

enum DbgThreadKind
{
    DBG_THREAD_FREE = 0,
    DBG_THREAD_SCRIPT,
    DBG_THREAD_ZONE,
    DBG_THREAD_INSTANCE,
    DBG_THREAD_WORLD,
};

struct DbgThread
{
    enum DbgThreadKind kind;
    uint32_t id;
    struct SSVM_State* state;
    /* The active player when the state halted: the owner it resumes with. */
    int owner_pid;
    uint32_t owner_gen;
    /* ZONE: the zone; INSTANCE: the handle. */
    int area;
    int zones[DBG_THREAD_ZONES_MAX];
    int zone_count;
    /* A pause made by the game's Debug- rows: it belongs to the game, and
     * outlives the last DAP client (docs/SCRIPT_DEBUGGER.md §6). */
    uint8_t from_game;
};

/**
 * Which entities a breakpoint is for (docs/SCRIPT_DEBUGGER.md §3.1). Every
 * clause given must hold; a clause left at its "any" value is not asked.
 */
struct DbgScope
{
    int any_clause;
    int never; /* a refused condition: armed, but never matches */
    int npc_type; /* -1 any */
    int npc_slot; /* -1 any */
    char player[64];
    int loc_type; /* -1 any */
    int loc_x, loc_z, loc_level; /* loc_x -1 any; loc_level -1 any */
    int zone_x, zone_z, zone_level; /* zone_x -1 any */
    int inst_x, inst_z; /* inst_x -1 any */
};

/** What a breakpoint does beyond stopping: where, how often, or only log. */
struct DbgBpExtra
{
    uint16_t id; /* line breakpoints: the VM's id; 0 = free entry */
    /* The client that set it: a logpoint prints to that client only. */
    int client;
    struct DbgScope scope;
    /* hitCondition: '=' stop on the Nth hit, '>' after N, '%' every Nth.
     * 0 none. */
    char hit_op;
    uint32_t hit_n;
    uint32_t hits;
    /* logMessage: print this (with {$local} filled in) and do not stop. */
    char log[DBG_LOG_MAX];
};

/** One client's line breakpoints in one file, as it named the file. */
struct DbgSource
{
    char local[DBG_PATH_MAX];
    int32_t lines[DBG_SOURCE_LINES_MAX];
    uint16_t ids[DBG_SOURCE_LINES_MAX];
    int count;
    /* `source.checksums`' ssc64 entries: the build's hash of the file's
     * bytes as the client has them (the extension sends a second with CRLF
     * made LF). A file none of whose hashes is the running build's binds
     * nothing (bind_all). */
    int checksum_count;
    uint64_t checksums[2];
    /* The binding against the current table, redone by bind_all: the line
     * each breakpoint landed on (0 none), why it is not verified (NULL when
     * it is), and the file it bound in, as a hash of the scripts'
     * source_path (0 none): breakpoints of two clients in one file meet by
     * it. */
    int32_t landed[DBG_SOURCE_LINES_MAX];
    const char* why[DBG_SOURCE_LINES_MAX];
    uint64_t file_key;
    /* A condition the client gave that is not a scope (static text). */
    const char* refused[DBG_SOURCE_LINES_MAX];
    /* What the client was last told of each (line, reason), so a re-bind
     * sends a `breakpoint` event only for those that changed. */
    int32_t told_line[DBG_SOURCE_LINES_MAX];
    const char* told_why[DBG_SOURCE_LINES_MAX];
};

/**
 * One DAP connection. Each has its own breakpoints, exception filter, path
 * roots and message sequence, and passes the token check on its own; the
 * threads, pauses and in-game breaks belong to the server and every client
 * sees and drives them all (docs/SCRIPT_DEBUGGER.md §5).
 */
struct DbgClient
{
    int fd; /* -1: a free place */
    int attached;
    int authorised;
    int drop_after_send;
    char* inbuf;
    size_t inlen;
    char* outbuf;
    size_t outlen;
    size_t outcap;
    int seq;

    struct DbgSource sources[DBG_SOURCES_MAX];
    int source_count;

    char function_bps[DBG_FUNCTION_BPS_MAX][128];
    struct DbgBpExtra function_extra[DBG_FUNCTION_BPS_MAX];
    int function_bp_count;

    /* The "Script errors" exception filter. The VM holds on an error while
     * any attached client has it on. */
    int break_on_error;

    char local_root[DBG_PATH_MAX];
    char remote_root[DBG_PATH_MAX];
};

/* Variable reference kinds. */
enum
{
    REF_LOCALS = 1,   /* param: thread slot * 64 + frame */
    REF_IMPLIED,      /* param: thread slot */
    REF_STACK,        /* param: thread slot */
    REF_PLAYER,       /* param: pid */
    REF_PLAYER_VARPS, /* param: pid */
    REF_NPC,          /* param: npc slot */
    REF_NPC_VARN,     /* param: npc slot */
    REF_WORLD,
    REF_WORLD_VARS,
    REF_AREA,         /* param: thread slot (a pause thread's contents) */
};

#define REF(kind, param) (((kind) << 20) | (param))
#define REF_KIND(ref) ((ref) >> 20)
#define REF_PARAM(ref) ((ref) & 0xfffff)

struct ToriRSServerDebug
{
    struct ToriRSServer* srv;
    struct SSVM_Debug vm;
    struct ToriRSServerDebugHalt halt;

    int listen_fd;
    /* TORIRSSERVER_DEBUG_TOKEN / --debug-token: when set, a client must name
     * it in `attach` before any other request is answered. */
    char token[128];

    struct DbgClient clients[DBG_CLIENTS_MAX];
    /* The client whose request is being answered (responses go to it). */
    int cur;
    /* The client the message being built goes to. */
    int target;

    struct ToriRSServerDJson doc;
    struct ToriRSServerDJsonOut msg;

    struct DbgThread threads[DBG_THREADS_MAX];
    uint32_t next_script_id;
    uint32_t next_pause_id;

    /* Breakpoint ids are the server's, unique over every client: the VM keeps
     * one id per pc, and a hit is traced back to its owner by it. */
    uint16_t next_bp_id;
    struct DbgBpExtra line_extra[DBG_LINE_EXTRAS_MAX];

    /* Script tables seen: 1 for the one at open, one more per swap. A table
     * whose pack states no generation (a server cache's) is named by it. */
    uint32_t table_serial;
    /* The tick the retired breakpoint sets were last checked for states
     * still running their table (prune_tables). */
    int32_t tables_checked_tick;

    uint32_t reported_unhaltable;
    uint32_t reported_unhaltable_errors;

    /* Hits aimed into a halted zone from outside it, landing when it
     * resumes (ToriRSServer_DebugDeferHit*). */
    struct DbgDeferredHit
    {
        int is_player;
        int slot;           /* npc slot or player pid */
        uint16_t generation; /* npc */
        int64_t name37;      /* player */
        int type;
        int amount;
        int dealer_pid;      /* the player behind it, or -1 */
        int64_t dealer_name37;
    } hits[DBG_DEFERRED_HITS_MAX];
    int hit_count;
    int hits_overflowed;

    /* The game's "Debug-" rows: requests the tick queued, applied by the
     * pump; the breakpoints they armed ("the next script for this npc");
     * and what each staff client was last told is halted. */
    struct DbgGameReq
    {
        int pid;
        int64_t name37;
        int action, a, b, c;
    } game_reqs[DBG_GAME_REQS_MAX];
    int game_req_count;
    struct DbgGameBp
    {
        struct DbgScope scope;
        char label[96];
    } game_bps[DBG_GAME_BPS_MAX];
    int game_bp_count;
    uint32_t state_sig[TORIRSSERVER_PLAYER_MAX];
    int64_t state_name37[TORIRSSERVER_PLAYER_MAX];
    int32_t state_tick;
    int state_dirty;

    /* A `launch` / `attach` waiting for the repack it asked the editor for
     * (docs/SCRIPT_DEBUGGER.md §10), one per client: its response goes when
     * the editor answers (ToriRSServer_DebugRepackDone). request 0: none. */
    struct DbgRepackWait
    {
        uint32_t request;
        int64_t seq;
        char command[16];
    } repack[DBG_CLIENTS_MAX];
};

static void client_leave(struct ToriRSServerDebug* dbg, int c, const char* why);
static void client_flush(struct ToriRSServerDebug* dbg, int c);

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static struct ToriRSServerPlayer*
player_at(
    struct ToriRSServer* srv,
    int pid)
{
    if( pid < 0 || pid >= TORIRSSERVER_PLAYER_MAX || !srv->players[pid].active )
        return NULL;
    return &srv->players[pid];
}

static struct ToriRSServerNpc*
npc_at(
    struct ToriRSServer* srv,
    int slot)
{
    if( slot < 0 || slot >= TORIRSSERVER_NPC_MAX || !srv->npcs[slot].active )
        return NULL;
    return &srv->npcs[slot];
}

/** The logged-in player whose display name is `name`, any case; NULL when
 *  nobody by that name is on. */
static struct ToriRSServerPlayer*
player_named(
    struct ToriRSServer* srv,
    const char* name)
{
    for( int i = 0; i < TORIRSSERVER_PLAYER_MAX; i++ )
    {
        struct ToriRSServerPlayer* p = player_at(srv, i);

        if( p && strcasecmp(p->display_name, name) == 0 )
            return p;
    }
    return NULL;
}

/** A state's player slot as a pid, or -1: none, or (held or parked) the pid
 *  now belongs to another login (ToriRSServer_ScriptStatePlayer). */
static int
state_player_pid(
    struct ToriRSServer* srv,
    struct SSVM_State* state,
    int which)
{
    struct ToriRSServerPlayer* p = ToriRSServer_ScriptStatePlayer(srv, state, which);

    return p ? (int)(p - srv->players) : -1;
}

/** A state's npc slot, or -1: none, or (held or parked) the slot now holds
 *  another npc than the one it held (ToriRSServer_ScriptStateNpcSlot). */
static int
state_npc_slot(
    struct ToriRSServer* srv,
    struct SSVM_State* state,
    int which)
{
    return ToriRSServer_ScriptStateNpcSlot(srv, state, which);
}

static int
thread_slot_by_id(
    struct ToriRSServerDebug* dbg,
    int64_t id)
{
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind != DBG_THREAD_FREE && dbg->threads[i].id == (uint32_t)id )
            return i;
    return -1;
}

static int
thread_slot_by_state(
    struct ToriRSServerDebug* dbg,
    const struct SSVM_State* state)
{
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind == DBG_THREAD_SCRIPT && dbg->threads[i].state == state )
            return i;
    return -1;
}

static int
thread_alloc(struct ToriRSServerDebug* dbg)
{
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind == DBG_THREAD_FREE )
        {
            memset(&dbg->threads[i], 0, sizeof(dbg->threads[i]));
            dbg->threads[i].owner_pid = -1;
            return i;
        }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

/** A client that is attached: it is told of stops, threads and output. */
static int
client_attached(
    const struct ToriRSServerDebug* dbg,
    int c)
{
    return dbg->clients[c].fd >= 0 && dbg->clients[c].attached;
}

static int
attached_count(const struct ToriRSServerDebug* dbg)
{
    int n = 0;

    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        n += client_attached(dbg, c);
    return n;
}

static void
out_bytes(
    struct DbgClient* client,
    const char* bytes,
    size_t n)
{
    if( client->outlen + n > client->outcap )
    {
        size_t cap = client->outcap ? client->outcap : 4096;

        while( client->outlen + n > cap )
            cap *= 2;
        client->outbuf = (char*)ToriMem_Realloc(ToriMem_ServerNet(), client->outbuf, cap);
        assert(client->outbuf);
        client->outcap = cap;
    }
    memcpy(client->outbuf + client->outlen, bytes, n);
    client->outlen += n;
}

/** Frame and queue the message built in dbg->msg, to dbg->target. */
static void
send_msg(struct ToriRSServerDebug* dbg)
{
    struct DbgClient* client = &dbg->clients[dbg->target];
    char header[64];
    int n;

    if( client->fd < 0 )
    {
        ToriRSServer_DJsonOutReset(&dbg->msg);
        return;
    }
    n = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n", dbg->msg.len);
    out_bytes(client, header, (size_t)n);
    out_bytes(client, dbg->msg.data, dbg->msg.len);
    ToriRSServer_DJsonOutReset(&dbg->msg);
}

/** Opens `{seq, type:"response", request_seq, command, success, body:{` --
 *  the caller fills body and calls end_response. To the client that asked. */
static void
begin_response(
    struct ToriRSServerDebug* dbg,
    int64_t request_seq,
    const char* command,
    int success,
    const char* message)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;

    dbg->target = dbg->cur;
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonNum(m, "seq", ++dbg->clients[dbg->target].seq);
    ToriRSServer_DJsonStr(m, "type", "response");
    ToriRSServer_DJsonNum(m, "request_seq", request_seq);
    ToriRSServer_DJsonStr(m, "command", command);
    ToriRSServer_DJsonBoolOut(m, "success", success);
    if( message )
        ToriRSServer_DJsonStr(m, "message", message);
    ToriRSServer_DJsonObjBegin(m, "body");
}

static void
end_response(struct ToriRSServerDebug* dbg)
{
    ToriRSServer_DJsonObjEnd(&dbg->msg);
    ToriRSServer_DJsonObjEnd(&dbg->msg);
    send_msg(dbg);
}

static void
simple_response(
    struct ToriRSServerDebug* dbg,
    int64_t request_seq,
    const char* command,
    int success,
    const char* message)
{
    begin_response(dbg, request_seq, command, success, message);
    end_response(dbg);
}

/** Opens an event to client `c` (each client numbers its own messages); the
 *  caller fills body and calls end_response. An event every client hears is
 *  built once per attached client. */
static void
begin_event(
    struct ToriRSServerDebug* dbg,
    int c,
    const char* event)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;

    dbg->target = c;
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonNum(m, "seq", ++dbg->clients[c].seq);
    ToriRSServer_DJsonStr(m, "type", "event");
    ToriRSServer_DJsonStr(m, "event", event);
    ToriRSServer_DJsonObjBegin(m, "body");
}

/* A Debug Console line to client `only`, or to every attached client (-1). */
static void
console_v(
    struct ToriRSServerDebug* dbg,
    int only,
    const char* fmt,
    va_list args)
{
    char text[512];

    vsnprintf(text, sizeof(text) - 1, fmt, args);
    strcat(text, "\n");
    fprintf(stderr, "torirsserver: debug: %s", text);
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( !client_attached(dbg, c) || (only >= 0 && c != only) )
            continue;
        begin_event(dbg, c, "output");
        ToriRSServer_DJsonStr(&dbg->msg, "category", "console");
        ToriRSServer_DJsonStr(&dbg->msg, "output", text);
        end_response(dbg);
    }
}

static void
console(
    struct ToriRSServerDebug* dbg,
    const char* fmt,
    ...)
{
    va_list args;

    va_start(args, fmt);
    console_v(dbg, -1, fmt, args);
    va_end(args);
}

static void
console_to(
    struct ToriRSServerDebug* dbg,
    int c,
    const char* fmt,
    ...)
{
    va_list args;

    va_start(args, fmt);
    console_v(dbg, c, fmt, args);
    va_end(args);
}

static void
thread_event(
    struct ToriRSServerDebug* dbg,
    uint32_t id,
    const char* reason)
{
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( !client_attached(dbg, c) )
            continue;
        begin_event(dbg, c, "thread");
        ToriRSServer_DJsonStr(&dbg->msg, "reason", reason);
        ToriRSServer_DJsonNum(&dbg->msg, "threadId", id);
        end_response(dbg);
    }
}

/* A stop, to client `only` or to every attached client (-1): whoever set
 * the breakpoint, every client sees the thread stop and may drive it. */
static void
stopped_event(
    struct ToriRSServerDebug* dbg,
    int only,
    uint32_t id,
    const char* reason,
    uint16_t breakpoint,
    const char* description)
{
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( !client_attached(dbg, c) || (only >= 0 && c != only) )
            continue;
        begin_event(dbg, c, "stopped");
        ToriRSServer_DJsonStr(&dbg->msg, "reason", reason);
        ToriRSServer_DJsonNum(&dbg->msg, "threadId", id);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "allThreadsStopped", 0);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "preserveFocusHint", 0);
        if( description )
            ToriRSServer_DJsonStr(&dbg->msg, "description", description);
        if( breakpoint )
        {
            ToriRSServer_DJsonArrBegin(&dbg->msg, "hitBreakpointIds");
            ToriRSServer_DJsonNum(&dbg->msg, NULL, breakpoint);
            ToriRSServer_DJsonArrEnd(&dbg->msg);
        }
        end_response(dbg);
    }
}

/* ------------------------------------------------------------------ */
/* Holds                                                               */
/* ------------------------------------------------------------------ */

static void
thread_release_holds(
    struct ToriRSServerDebug* dbg,
    struct DbgThread* t)
{
    for( int i = 0; i < t->zone_count; i++ )
        ToriRSServer_DebugHaltReleaseZone(&dbg->halt, t->zones[i]);
    t->zone_count = 0;
    if( t->kind == DBG_THREAD_INSTANCE && t->area > 0 )
        ToriRSServer_DebugHaltReleaseInstance(&dbg->halt, t->area);
    if( t->kind == DBG_THREAD_WORLD )
        ToriRSServer_DebugHaltReleaseWorld(&dbg->halt);
}

static void
hold_tile(
    struct ToriRSServerDebug* dbg,
    struct DbgThread* t,
    int x,
    int z,
    int level)
{
    int zone = ToriRSServer_ZoneIndex(x, z, level);

    for( int i = 0; i < t->zone_count; i++ )
        if( t->zones[i] == zone )
            return;
    if( t->zone_count >= DBG_THREAD_ZONES_MAX )
        return;
    t->zones[t->zone_count++] = zone;
    ToriRSServer_DebugHaltHoldZone(&dbg->halt, zone, dbg->srv->tick);
}

/** A script thread holds the zones of its live players and npcs. Taken anew
 *  each time it halts (and after a debugger teleport), new holds first so
 *  a zone that stays held never blinks free in between. */
static void
script_thread_rehold(
    struct ToriRSServerDebug* dbg,
    struct DbgThread* t)
{
    struct ToriRSServer* srv = dbg->srv;
    struct DbgThread fresh;
    struct SSVM_State* state = t->state;

    memset(&fresh, 0, sizeof(fresh));
    for( int which = 0; which < 2; which++ )
    {
        struct ToriRSServerPlayer* p = player_at(srv, state_player_pid(srv, state, which));
        struct ToriRSServerNpc* n = npc_at(srv, state_npc_slot(srv, state, which));

        if( p )
            hold_tile(dbg, &fresh, p->x, p->z, p->level);
        if( n )
            hold_tile(dbg, &fresh, n->x, n->z, n->level);
    }
    /* A loc or a ground obj the script is working on: a script halted in
     * [oploc1,bank_booth] stops the booth's zone as well as the player's. */
    if( state->active[SSVM_ENT_LOC][SSVM_PRIMARY] )
    {
        /* By tile and type, not scene slot: a square rebuilt under the halt
         * does not move the hold onto another loc. */
        const struct ToriRSServerSceneLoc* loc = ToriRSServer_ScriptStateLoc(srv, state, SSVM_PRIMARY);

        if( loc )
            hold_tile(dbg, &fresh, loc->x, loc->z, loc->level);
    }
    if( state->active[SSVM_ENT_OBJ][SSVM_PRIMARY] )
    {
        int slot = ToriRSServer_WorldGroundSlot(srv, (intptr_t)state->active[SSVM_ENT_OBJ][SSVM_PRIMARY]);

        if( slot >= 0 )
            hold_tile(dbg, &fresh, srv->ground[slot].x, srv->ground[slot].z, srv->ground[slot].level);
    }
    for( int i = 0; i < t->zone_count; i++ )
        ToriRSServer_DebugHaltReleaseZone(&dbg->halt, t->zones[i]);
    memcpy(t->zones, fresh.zones, sizeof(t->zones));
    t->zone_count = fresh.zone_count;
}

static void
thread_free(
    struct ToriRSServerDebug* dbg,
    int slot,
    const char* reason)
{
    struct DbgThread* t = &dbg->threads[slot];
    uint32_t id = t->id;

    thread_release_holds(dbg, t);
    memset(t, 0, sizeof(*t));
    thread_event(dbg, id, reason);
}

/* ------------------------------------------------------------------ */
/* VM callbacks                                                        */
/* ------------------------------------------------------------------ */

static void
on_state_released(
    struct SSVM_State* state,
    void* user)
{
    struct ToriRSServerDebug* dbg = (struct ToriRSServerDebug*)user;
    int slot = thread_slot_by_state(dbg, state);

    if( slot >= 0 )
        thread_free(dbg, slot, "exited");
}

/** Glob with a trailing or embedded '*'. */
static int
glob_match(
    const char* pattern,
    const char* text)
{
    if( *pattern == '\0' )
        return *text == '\0';
    if( *pattern == '*' )
    {
        for( ;; )
        {
            if( glob_match(pattern + 1, text) )
                return 1;
            if( *text == '\0' )
                return 0;
            text++;
        }
    }
    if( *text == '\0' || tolower((unsigned char)*pattern) != tolower((unsigned char)*text) )
        return 0;
    return glob_match(pattern + 1, text + 1);
}

static int local_slot(const struct SSVM_Script* script, const char* label, int* is_string);

/* ------------------------------------------------------------------ */
/* Breakpoint scopes, hit counts and logpoints                         */
/* ------------------------------------------------------------------ */

static void
scope_clear(struct DbgScope* scope)
{
    memset(scope, 0, sizeof(*scope));
    scope->npc_type = -1;
    scope->npc_slot = -1;
    scope->loc_type = -1;
    scope->loc_x = -1;
    scope->loc_level = -1;
    scope->zone_x = -1;
    scope->inst_x = -1;
}

/* "3222,3218" or "3222,3218,1": 2 or 3 numbers read, else 0. */
static int
parse_coord(
    const char* text,
    int* x,
    int* z,
    int* level)
{
    int n = sscanf(text, "%d,%d,%d", x, z, level);

    if( n == 2 )
        *level = -1;
    return n >= 2 ? n : 0;
}

/**
 * Parse one scope: clauses joined by `&` or spaces, each `kind:value`:
 *
 *   npc:hans  npc:3105  npc:#12     a type by name or id, or one npc slot
 *   player:bob                      a player by display name
 *   loc:bank_booth  loc:10583       a loc type
 *   loc:3222,3218[,0]               the loc at that tile
 *   zone:3222,3218[,0]              any subject standing in that 8x8 zone
 *   instance:3222,3218              any subject in the map instance there
 *
 * NULL on success, else what was wrong.
 */
static const char*
scope_parse(
    const char* text,
    struct DbgScope* scope)
{
    char buf[256];
    char* save = NULL;

    scope_clear(scope);
    snprintf(buf, sizeof(buf), "%s", text);
    for( char* clause = strtok_r(buf, "& \t", &save); clause; clause = strtok_r(NULL, "& \t", &save) )
    {
        char* value = strchr(clause, ':');
        int level = -1;

        if( !value || !value[1] )
            return "a scope is kind:value, e.g. npc:hans or player:bob";
        *value++ = '\0';
        scope->any_clause = 1;
        if( strcmp(clause, "npc") == 0 )
        {
            if( value[0] == '#' )
                scope->npc_slot = atoi(value + 1);
            else if( value[0] >= '0' && value[0] <= '9' )
                scope->npc_type = atoi(value);
            else if( (scope->npc_type = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, value)) < 0 )
                return "no npc type by that name";
        }
        else if( strcmp(clause, "player") == 0 )
            snprintf(scope->player, sizeof(scope->player), "%s", value);
        else if( strcmp(clause, "loc") == 0 )
        {
            if( strchr(value, ',') )
            {
                if( !parse_coord(value, &scope->loc_x, &scope->loc_z, &scope->loc_level) )
                    return "loc:x,z[,level]";
            }
            else if( value[0] >= '0' && value[0] <= '9' )
                scope->loc_type = atoi(value);
            else if( (scope->loc_type = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_LOC, value)) < 0 )
                return "no loc type by that name";
        }
        else if( strcmp(clause, "zone") == 0 )
        {
            if( !parse_coord(value, &scope->zone_x, &scope->zone_z, &level) )
                return "zone:x,z[,level]";
            scope->zone_level = level;
        }
        else if( strcmp(clause, "instance") == 0 )
        {
            if( !parse_coord(value, &scope->inst_x, &scope->inst_z, &level) )
                return "instance:x,z";
        }
        else
            return "scopes are npc:, player:, loc:, zone: and instance:";
    }
    return NULL;
}

/* The subjects a state runs for, for a scope to test. */
struct DbgSubjects
{
    struct ToriRSServerPlayer* players[2];
    struct ToriRSServerNpc* npcs[2];
    const struct ToriRSServerSceneLoc* loc;
    int loc_x, loc_z, loc_level, loc_type;
};

static void
subjects_of(
    struct ToriRSServerDebug* dbg,
    struct SSVM_State* state,
    struct DbgSubjects* out)
{
    memset(out, 0, sizeof(*out));
    for( int which = 0; which < 2; which++ )
    {
        out->players[which] = (struct ToriRSServerPlayer*)state->active[SSVM_ENT_PLAYER][which];
        out->npcs[which] = (struct ToriRSServerNpc*)state->active[SSVM_ENT_NPC][which];
    }
    if( state->active[SSVM_ENT_LOC][SSVM_PRIMARY] )
    {
        const struct ToriRSServerSceneLoc* loc =
            ToriRSServer_ScriptLocResolve(dbg->srv, state->active[SSVM_ENT_LOC][SSVM_PRIMARY]);

        if( loc )
        {
            /* Copied: the resolver's view of a zone loc lasts until the
             * next resolve. */
            out->loc = loc;
            out->loc_x = loc->x;
            out->loc_z = loc->z;
            out->loc_level = loc->level;
            out->loc_type = loc->loc_id;
        }
    }
}

static int
in_zone(
    int x,
    int z,
    int level,
    const struct DbgScope* scope)
{
    return (x >> 3) == (scope->zone_x >> 3) && (z >> 3) == (scope->zone_z >> 3) &&
           (scope->zone_level < 0 || level == scope->zone_level);
}

static int
in_instance(
    int x,
    int z,
    int handle)
{
    return handle > 0 && ToriRSServer_MapInstanceFind(x, z) == handle;
}

static int
scope_matches(
    struct ToriRSServerDebug* dbg,
    struct SSVM_State* state,
    const struct DbgScope* scope)
{
    struct DbgSubjects subj;
    int ok;

    if( !scope->any_clause )
        return 1;
    if( scope->never )
        return 0;
    subjects_of(dbg, state, &subj);
    if( scope->npc_type >= 0 || scope->npc_slot >= 0 )
    {
        ok = 0;
        for( int i = 0; i < 2; i++ )
        {
            const struct ToriRSServerNpc* n = subj.npcs[i];

            if( !n || !n->active )
                continue;
            if( (scope->npc_type < 0 || n->type == scope->npc_type) &&
                (scope->npc_slot < 0 || (int)(n - dbg->srv->npcs) == scope->npc_slot) )
                ok = 1;
        }
        if( !ok )
            return 0;
    }
    if( scope->player[0] )
    {
        ok = 0;
        for( int i = 0; i < 2; i++ )
            if( subj.players[i] && subj.players[i]->active &&
                strcasecmp(subj.players[i]->display_name, scope->player) == 0 )
                ok = 1;
        if( !ok )
            return 0;
    }
    if( scope->loc_type >= 0 && (!subj.loc || subj.loc_type != scope->loc_type) )
        return 0;
    if( scope->loc_x >= 0 &&
        (!subj.loc || subj.loc_x != scope->loc_x || subj.loc_z != scope->loc_z ||
         (scope->loc_level >= 0 && subj.loc_level != scope->loc_level)) )
        return 0;
    if( scope->zone_x >= 0 || scope->inst_x >= 0 )
    {
        int handle = scope->inst_x >= 0 ? ToriRSServer_MapInstanceFind(scope->inst_x, scope->inst_z) : 0;

        if( scope->inst_x >= 0 && handle <= 0 )
            return 0;
        ok = 0;
        for( int i = 0; i < 2; i++ )
        {
            const struct ToriRSServerPlayer* p = subj.players[i];
            const struct ToriRSServerNpc* n = subj.npcs[i];

            if( p && p->active &&
                (scope->zone_x < 0 || in_zone(p->x, p->z, p->level, scope)) &&
                (scope->inst_x < 0 || in_instance(p->x, p->z, handle)) )
                ok = 1;
            if( n && n->active &&
                (scope->zone_x < 0 || in_zone(n->x, n->z, n->level, scope)) &&
                (scope->inst_x < 0 || in_instance(n->x, n->z, handle)) )
                ok = 1;
        }
        if( subj.loc && (scope->zone_x < 0 || in_zone(subj.loc_x, subj.loc_z, subj.loc_level, scope)) &&
            (scope->inst_x < 0 || in_instance(subj.loc_x, subj.loc_z, handle)) )
            ok = 1;
        if( !ok )
            return 0;
    }
    return 1;
}

/** "3", "=3", ">3", "%3": NULL on success. An empty text is no condition. */
static const char*
hit_parse(
    const char* text,
    struct DbgBpExtra* extra)
{
    const char* digits = text;
    char* end = NULL;
    long n;

    extra->hit_op = 0;
    extra->hit_n = 0;
    while( *digits == ' ' )
        digits++;
    if( !*digits )
        return NULL;
    extra->hit_op = '=';
    if( *digits == '=' || *digits == '>' || *digits == '%' )
        extra->hit_op = *digits++;
    if( digits[0] == '=' && extra->hit_op == '>' )
        digits++; /* ">=" reads as ">" of one less */
    n = strtol(digits, &end, 10);
    if( end == digits || n <= 0 )
    {
        extra->hit_op = 0;
        return "a hit count is N, =N, >N or %N";
    }
    extra->hit_n = (uint32_t)n;
    if( text[0] == '>' && text[1] == '=' )
        extra->hit_n--;
    return NULL;
}

/* Count this hit; 1 when the count says stop. */
static int
hit_reached(struct DbgBpExtra* extra)
{
    extra->hits++;
    if( !extra->hit_op )
        return 1;
    if( extra->hit_op == '=' )
        return extra->hits == extra->hit_n;
    if( extra->hit_op == '>' )
        return extra->hits > extra->hit_n;
    return extra->hits % extra->hit_n == 0;
}

/**
 * A logpoint's message with each `{...}` filled in from the state about to
 * run the line: `{$name}` or `{$i0}` a local, `{last_int}`, `{script}`,
 * `{player}`, `{npc}` (its slot and type), `{loc}` (its type and tile).
 * Anything else in braces is printed as written.
 */
static void
log_format(
    struct ToriRSServerDebug* dbg,
    struct SSVM_State* state,
    const char* message,
    char* out,
    size_t cap)
{
    size_t o = 0;

    out[0] = '\0';
    for( const char* c = message; *c && o + 1 < cap; )
    {
        const char* close;
        char key[64];
        char value[160];
        size_t n;

        if( *c != '{' || !(close = strchr(c, '}')) || (size_t)(close - c - 1) >= sizeof(key) )
        {
            out[o++] = *c++;
            continue;
        }
        memcpy(key, c + 1, (size_t)(close - c - 1));
        key[close - c - 1] = '\0';
        value[0] = '\0';
        if( key[0] == '$' && state->script )
        {
            int is_string = 0;
            int slot = local_slot(state->script, key, &is_string);

            if( slot < 0 )
                snprintf(value, sizeof(value), "{%s?}", key);
            else if( is_string )
                snprintf(value, sizeof(value), "%s", state->str_locals[slot] ? state->str_locals[slot] : "");
            else
                snprintf(value, sizeof(value), "%d", (int)state->int_locals[slot]);
        }
        else if( strcmp(key, "last_int") == 0 )
            snprintf(value, sizeof(value), "%d", (int)state->last_int);
        else if( strcmp(key, "script") == 0 )
            snprintf(value, sizeof(value), "%s", state->script ? state->script->name : "?");
        else if( strcmp(key, "player") == 0 || strcmp(key, "npc") == 0 || strcmp(key, "loc") == 0 )
        {
            struct DbgSubjects subj;

            subjects_of(dbg, state, &subj);
            if( key[0] == 'p' )
                snprintf(value, sizeof(value), "%s",
                         subj.players[0] ? subj.players[0]->display_name : "null");
            else if( key[0] == 'n' )
            {
                if( subj.npcs[0] )
                    snprintf(value, sizeof(value), "npc #%d type %d",
                             (int)(subj.npcs[0] - dbg->srv->npcs), subj.npcs[0]->type);
                else
                    snprintf(value, sizeof(value), "null");
            }
            else if( subj.loc )
                snprintf(value, sizeof(value), "loc %d @ %d,%d,%d", subj.loc_type, subj.loc_x,
                         subj.loc_z, subj.loc_level);
            else
                snprintf(value, sizeof(value), "null");
        }
        else
            snprintf(value, sizeof(value), "{%s}", key);
        n = strlen(value);
        if( o + n >= cap )
            n = cap - o - 1;
        memcpy(out + o, value, n);
        o += n;
        c = close + 1;
    }
    out[o] = '\0';
}

/**
 * The common decision for a breakpoint that has an extra: does this state
 * match its scope, has the hit count come round, and is it only a logpoint?
 * 1 to stop.
 */
static int
extra_decides(
    struct ToriRSServerDebug* dbg,
    struct SSVM_State* state,
    struct DbgBpExtra* extra)
{
    if( !scope_matches(dbg, state, &extra->scope) )
        return 0;
    if( !hit_reached(extra) )
        return 0;
    if( extra->log[0] )
    {
        char text[512];

        log_format(dbg, state, extra->log, text, sizeof(text));
        /* To the client that set it: a logpoint is that person's print. */
        console_to(dbg, extra->client, "%s", text);
        return 0;
    }
    return 1;
}

/* One line breakpoint's say: its extra decides, a plain one stops. */
static int
line_bp_decides(
    struct ToriRSServerDebug* dbg,
    struct SSVM_State* state,
    uint16_t id)
{
    for( int i = 0; i < DBG_LINE_EXTRAS_MAX; i++ )
        if( dbg->line_extra[i].id == id )
            return extra_decides(dbg, state, &dbg->line_extra[i]);
    return 1;
}

/* The client and file holding line breakpoint `id`, or 0 when no client
 * holds it any more (cleared, or its client left). */
static int
line_bp_find(
    struct ToriRSServerDebug* dbg,
    uint16_t id,
    struct DbgSource** out_src,
    int* out_index)
{
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];

        if( client->fd < 0 )
            continue;
        for( int s = 0; s < client->source_count; s++ )
            for( int k = 0; k < client->sources[s].count; k++ )
                if( client->sources[s].ids[k] == id )
                {
                    *out_src = &client->sources[s];
                    *out_index = k;
                    return 1;
                }
    }
    return 0;
}

/**
 * VM callback: a line breakpoint was reached.
 *
 * The VM keeps one id per pc, but several clients may each have a breakpoint
 * on that line, each with its own condition, count or log message: the
 * effective set is their union. So in the current table every breakpoint
 * bound to the same file and line has its say (each logpoint prints, each
 * count counts) and the script stops if any says so. In a retired table
 * (an old frame) only the id armed there is asked, and only while a client
 * still holds it.
 */
static int
host_accept_breakpoint(
    struct SSVM_State* state,
    uint16_t breakpoint,
    void* user)
{
    struct ToriRSServerDebug* dbg = (struct ToriRSServerDebug*)user;
    struct DbgSource* hit_src = NULL;
    int hit_k = 0;
    int stop = 0;

    if( !line_bp_find(dbg, breakpoint, &hit_src, &hit_k) )
        return 0;
    if( SSVM_DebugTableOf(&dbg->vm, state->script) != &dbg->vm.breakpoints || !hit_src->file_key ||
        !hit_src->landed[hit_k] )
        return line_bp_decides(dbg, state, breakpoint);
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];

        if( client->fd < 0 )
            continue;
        for( int s = 0; s < client->source_count; s++ )
        {
            struct DbgSource* src = &client->sources[s];

            if( src->file_key != hit_src->file_key )
                continue;
            for( int k = 0; k < src->count; k++ )
                if( src->landed[k] == hit_src->landed[hit_k] && !src->why[k] &&
                    line_bp_decides(dbg, state, src->ids[k]) )
                    stop = 1;
        }
    }
    return stop;
}

/** Function breakpoints: halt at the entry (pc -1) of a script whose name
 *  matches (`opnpc1,hans`, `[proc,foo]`, `ai_queue*`) and whose scope,
 *  hit count and log message say so. */
static int
host_should_halt(
    struct SSVM_State* state,
    void* user)
{
    struct ToriRSServerDebug* dbg = (struct ToriRSServerDebug*)user;
    const char* name;
    char bare[128];
    size_t n;

    if( state->pc != -1 || !state->script || !state->script->name )
        return 0;
    name = state->script->name;
    if( name[0] == '[' )
        name++;
    snprintf(bare, sizeof(bare), "%s", name);
    n = strlen(bare);
    if( n && bare[n - 1] == ']' )
        bare[n - 1] = '\0';
    {
        int stop = 0;

        /* Every client's: each counts its hits and prints its logpoints. */
        for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        {
            struct DbgClient* client = &dbg->clients[c];

            if( client->fd < 0 )
                continue;
            for( int i = 0; i < client->function_bp_count; i++ )
                if( glob_match(client->function_bps[i], bare) &&
                    extra_decides(dbg, state, &client->function_extra[i]) )
                    stop = 1;
        }
        if( stop )
            return 1;
    }
    /* An in-game "Debug-break": any script that STARTS for that npc, player
     * or loc. Not the procs it calls or the labels it jumps to: those are the
     * same script going on, and a break that stopped at each would stop again
     * at every call after every Continue. */
    if( !state->dbg.at_start )
        return 0;
    for( int i = 0; i < dbg->game_bp_count; i++ )
        if( scope_matches(dbg, state, &dbg->game_bps[i].scope) )
        {
            console(dbg, "%s: stopped for the in-game break on %s", state->script->name,
                    dbg->game_bps[i].label);
            return 1;
        }
    return 0;
}

/* The VM's switches from every client's settings: the host predicate runs
 * while anyone has a function breakpoint (or the game a break), and errors
 * hold while any attached client asks. */
static void
rearm(struct ToriRSServerDebug* dbg)
{
    int functions = 0;
    int errors = 0;

    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( dbg->clients[c].fd < 0 )
            continue;
        functions += dbg->clients[c].function_bp_count;
        errors |= client_attached(dbg, c) && dbg->clients[c].break_on_error;
    }
    dbg->vm.host_armed = functions > 0 || dbg->game_bp_count > 0;
    dbg->vm.break_on_error = errors;
}

/* ------------------------------------------------------------------ */
/* Paths and breakpoints                                               */
/* ------------------------------------------------------------------ */

static void
normalise_path(
    const char* in,
    char* out,
    size_t cap)
{
    size_t o = 0;

    for( ; *in && o + 1 < cap; in++ )
        out[o++] = *in == '\\' ? '/' : *in;
    out[o] = '\0';
}

static int
has_prefix(
    const char* s,
    const char* prefix)
{
    size_t n = strlen(prefix);

    return n > 0 && strncmp(s, prefix, n) == 0;
}

/*
 * A script's source path, absolute. The pack build records it relative to the
 * content root (SSC_SetSourceSpelling: so two checkouts compile the same
 * bytes), which is joined here to this server's content directory; an
 * absolute one (a file outside the root, or a pack compiled before) is kept.
 * Everything below compares and maps this form, so a breakpoint set by an
 * absolute path and one set by the relative path both find the script.
 */
static void
source_absolute(
    const char* source,
    char* out,
    size_t cap)
{
    char norm[DBG_PATH_MAX];
    char root[DBG_PATH_MAX];
    const char* content;

    assert(source);
    normalise_path(source, norm, sizeof(norm));
    if( norm[0] == '/' || (norm[0] && norm[1] == ':') )
    {
        snprintf(out, cap, "%s", norm);
        return;
    }
    content = ToriRSServer_BootContentDir();
#if defined(_WIN32)
    if( !_fullpath(root, content, sizeof(root)) )
        snprintf(root, sizeof(root), "%s", content);
#else
    {
        char resolved[4096];

        if( realpath(content, resolved) )
            snprintf(root, sizeof(root), "%s", resolved);
        else
            snprintf(root, sizeof(root), "%s", content);
    }
#endif
    normalise_path(root, root, sizeof(root));
    snprintf(out, cap, "%s/%s", root, norm);
}

/** Local (VS Code) path -> the path the scripts were compiled from. */
static void
local_to_remote(
    const struct DbgClient* client,
    const char* local,
    char* out,
    size_t cap)
{
    char norm[DBG_PATH_MAX];

    normalise_path(local, norm, sizeof(norm));
    if( has_prefix(norm, client->local_root) && client->remote_root[0] )
        snprintf(out, cap, "%s%s", client->remote_root, norm + strlen(client->local_root));
    else
        snprintf(out, cap, "%s", norm);
}

static void
remote_to_local(
    const struct DbgClient* client,
    const char* remote,
    char* out,
    size_t cap)
{
    char norm[DBG_PATH_MAX];

    source_absolute(remote, norm, sizeof(norm));
    if( has_prefix(norm, client->remote_root) && client->local_root[0] )
        snprintf(out, cap, "%s%s", client->local_root, norm + strlen(client->remote_root));
    else
        snprintf(out, cap, "%s", norm);
}

/** How many trailing path components two paths share. */
static int
shared_tail(
    const char* a,
    const char* b)
{
    const char* pa = a + strlen(a);
    const char* pb = b + strlen(b);
    int components = 0;

    while( pa > a && pb > b )
    {
        pa--;
        pb--;
        if( *pa != *pb )
            return components;
        if( *pa == '/' )
            components++;
    }
    /* Ran off the start of one: the whole of it matched. */
    if( (pa == a && (pb == b || pb[-1] == '/')) || (pb == b && pa[-1] == '/') )
        components++;
    return components;
}

/** 1 when a script compiled from `source` is the file `remote`: exact, or
 *  the longest shared tail of at least `content/.../scripts/file.rs2`. */
static int
script_is_file(
    const char* source,
    const char* remote,
    int best_tail)
{
    char norm[DBG_PATH_MAX];

    if( !source )
        return 0;
    source_absolute(source, norm, sizeof(norm));
    if( strcmp(norm, remote) == 0 )
        return 1;
    return best_tail >= 2 && shared_tail(norm, remote) == best_tail;
}

static int
best_tail_for(
    struct ToriRSServerDebug* dbg,
    const char* remote)
{
    const struct SSVM_Provider* provider = dbg->srv->scripts;
    int best = 0;
    char norm[DBG_PATH_MAX];

    for( int i = 0; i < provider->count; i++ )
    {
        const struct SSVM_Script* s = &provider->scripts[i];
        int tail;

        if( s->op_count == 0 || !s->source_path )
            continue;
        source_absolute(s->source_path, norm, sizeof(norm));
        if( strcmp(norm, remote) == 0 )
            return 1 << 20;
        tail = shared_tail(norm, remote);
        if( tail > best )
            best = tail;
    }
    return best;
}

static int32_t
script_first_line(const struct SSVM_Script* s)
{
    int32_t best = 0;

    for( int i = 0; i < s->line_count; i++ )
        if( best == 0 || s->line_numbers[i] < best )
            best = s->line_numbers[i];
    return best;
}

static int32_t
script_last_line(const struct SSVM_Script* s)
{
    int32_t best = 0;

    for( int i = 0; i < s->line_count; i++ )
        if( s->line_numbers[i] > best )
            best = s->line_numbers[i];
    return best;
}

#define DBG_WHY_FILE_CHANGED "file changed since the running build; binds after the next repack"
#define DBG_WHY_NO_SCRIPT                                                                          \
    "no loaded script was compiled from this line (check localRoot / remoteRoot, or recompile)"

/* A file's name for meeting other clients' breakpoints in it: FNV-1a of the
 * scripts' source_path, never 0. */
static uint64_t
file_key_of(const char* source_path)
{
    uint64_t h = 1469598103934665603ull;

    for( const char* c = source_path; *c; c++ )
        h = (h ^ (uint8_t)*c) * 1099511628211ull;
    return h ? h : 1;
}

/* One breakpoint to arm in one script, gathered from every client before
 * any script's table is written: the VM replaces a script's breakpoints
 * whole, so all of a script's lines go in one call. */
struct DbgPending
{
    int32_t script;
    int32_t line;
    uint16_t id;
    int32_t* landed;
};

static int
pending_cmp(
    const void* a,
    const void* b)
{
    const struct DbgPending* pa = (const struct DbgPending*)a;
    const struct DbgPending* pb = (const struct DbgPending*)b;

    return pa->script < pb->script ? -1 : pa->script > pb->script;
}

/**
 * One source's lines against every script of the current table compiled from
 * it, appended to `*pending`. A line belongs to the script whose code spans
 * it, or failing that to the next script below it in the file (a breakpoint
 * on a header or a blank line before the body). A file whose checksum (the
 * client's) differs from the hash the running build recorded for it binds
 * nothing: its lines would land on whatever the old text had there.
 */
static void
source_gather(
    struct ToriRSServerDebug* dbg,
    const struct DbgClient* client,
    struct DbgSource* src,
    struct DbgPending** pending,
    int* count,
    int* cap)
{
    const struct SSVM_Provider* provider = dbg->srv->scripts;
    char remote[DBG_PATH_MAX];
    int best;
    int changed = 0;

    src->file_key = 0;
    for( int k = 0; k < src->count; k++ )
    {
        src->landed[k] = 0;
        src->why[k] = src->refused[k];
    }
    local_to_remote(client, src->local, remote, sizeof(remote));
    best = best_tail_for(dbg, remote);
    if( best == (1 << 20) )
        best = 0;

    for( int i = 0; i < provider->count; i++ )
    {
        const struct SSVM_Script* s = &provider->scripts[i];
        int32_t first;
        int32_t last;

        if( s->op_count == 0 || s->line_count == 0 )
            continue;
        if( !script_is_file(s->source_path, remote, best) )
            continue;
        if( !src->file_key )
        {
            uint64_t built;

            src->file_key = file_key_of(s->source_path);
            /* No checksum from the client, or no hash in the build (a pack
             * without its manifest): bound as it stands, as before. */
            if( src->checksum_count > 0 && SSVM_ProviderUnitHash(provider, s->source_path, &built) )
            {
                changed = 1;
                for( int k = 0; k < src->checksum_count; k++ )
                    if( src->checksums[k] == built )
                        changed = 0;
            }
        }
        if( changed )
            break;
        first = script_first_line(s);
        last = script_last_line(s);
        for( int k = 0; k < src->count; k++ )
        {
            int32_t want = src->lines[k];
            int mine = 0;

            if( want >= first && want <= last )
                mine = 1;
            else if( want < first )
            {
                /* Mine only if no other script from this file starts between
                 * the line and me. */
                mine = 1;
                for( int j = 0; j < provider->count && mine; j++ )
                {
                    const struct SSVM_Script* o = &provider->scripts[j];
                    int32_t of;

                    if( o == s || o->op_count == 0 || o->line_count == 0 ||
                        !script_is_file(o->source_path, remote, best) )
                        continue;
                    of = script_first_line(o);
                    if( (want >= of && want <= script_last_line(o)) || (of > want && of < first) )
                        mine = 0;
                }
            }
            if( !mine )
                continue;
            if( *count == *cap )
            {
                *cap = *cap ? *cap * 2 : 256;
                *pending = (struct DbgPending*)ToriMem_Realloc(
                    ToriMem_ServerNet(), *pending, (size_t)*cap * sizeof(**pending));
                assert(*pending);
            }
            (*pending)[*count].script = i;
            (*pending)[*count].line = want;
            (*pending)[*count].id = src->ids[k];
            (*pending)[*count].landed = &src->landed[k];
            (*count)++;
        }
    }
    if( changed )
        for( int k = 0; k < src->count; k++ )
            if( !src->why[k] )
                src->why[k] = DBG_WHY_FILE_CHANGED;
}

/**
 * Arm every client's line breakpoints against the current table, afresh:
 * the effective set is their union. Each breakpoint's `landed` and `why` say
 * what came of it; tell_changes reports the difference to its client.
 */
static void
bind_all(struct ToriRSServerDebug* dbg)
{
    struct DbgPending* pending = NULL;
    int count = 0;
    int cap = 0;

    SSVM_DebugClearBreakpoints(&dbg->vm);
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];

        if( client->fd < 0 )
            continue;
        for( int s = 0; s < client->source_count; s++ )
            source_gather(dbg, client, &client->sources[s], &pending, &count, &cap);
    }
    if( count > 1 )
        qsort(pending, (size_t)count, sizeof(*pending), pending_cmp);
    for( int at = 0; at < count; )
    {
        int n = 1;
        int32_t* lines;
        uint16_t* ids;
        int32_t* landed;

        while( at + n < count && pending[at + n].script == pending[at].script )
            n++;
        lines = (int32_t*)ToriMem_Alloc(ToriMem_ServerNet(), (size_t)n * sizeof(*lines));
        ids = (uint16_t*)ToriMem_Alloc(ToriMem_ServerNet(), (size_t)n * sizeof(*ids));
        landed = (int32_t*)ToriMem_Alloc(ToriMem_ServerNet(), (size_t)n * sizeof(*landed));
        assert(lines);
        assert(ids);
        assert(landed);
        for( int k = 0; k < n; k++ )
        {
            lines[k] = pending[at + k].line;
            ids[k] = pending[at + k].id;
        }
        SSVM_DebugSetLineBreakpoints(&dbg->vm, &dbg->srv->scripts->scripts[pending[at].script], lines, ids,
                                     n, landed);
        /* Aliases share a body: a line that landed in any of them landed. */
        for( int k = 0; k < n; k++ )
            if( landed[k] )
                *pending[at + k].landed = landed[k];
        ToriMem_Free(ToriMem_ServerNet(), lines);
        ToriMem_Free(ToriMem_ServerNet(), ids);
        ToriMem_Free(ToriMem_ServerNet(), landed);
        at += n;
    }
    ToriMem_Free(ToriMem_ServerNet(), pending);
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];

        if( client->fd < 0 )
            continue;
        for( int s = 0; s < client->source_count; s++ )
        {
            struct DbgSource* src = &client->sources[s];

            for( int k = 0; k < src->count; k++ )
                if( !src->why[k] && !src->landed[k] )
                    src->why[k] = DBG_WHY_NO_SCRIPT;
        }
    }
}

/* One breakpoint as DAP has it: {id, verified, line, message}. */
static void
breakpoint_json(
    struct ToriRSServerDebug* dbg,
    const struct DbgSource* src,
    int k)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;

    ToriRSServer_DJsonNum(m, "id", src->ids[k]);
    ToriRSServer_DJsonBoolOut(m, "verified", src->why[k] == NULL);
    ToriRSServer_DJsonNum(m, "line", src->landed[k] ? src->landed[k] : src->lines[k]);
    if( src->why[k] )
        ToriRSServer_DJsonStr(m, "message", src->why[k]);
}

static void
breakpoint_told(
    struct DbgSource* src,
    int k)
{
    src->told_line[k] = src->landed[k] ? src->landed[k] : src->lines[k];
    src->told_why[k] = src->why[k];
}

/**
 * After a bind: a `breakpoint` event (reason `changed`) to its own client for
 * every breakpoint whose verified state, line or message is not what that
 * client was last told. `except` (a source whose answer is being sent as a
 * response) is skipped.
 */
static int
tell_changes(
    struct ToriRSServerDebug* dbg,
    const struct DbgSource* except)
{
    int sent = 0;

    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];

        if( !client_attached(dbg, c) )
            continue;
        for( int s = 0; s < client->source_count; s++ )
        {
            struct DbgSource* src = &client->sources[s];

            if( src == except )
                continue;
            for( int k = 0; k < src->count; k++ )
            {
                int32_t line = src->landed[k] ? src->landed[k] : src->lines[k];

                if( line == src->told_line[k] && src->why[k] == src->told_why[k] )
                    continue;
                begin_event(dbg, c, "breakpoint");
                ToriRSServer_DJsonStr(&dbg->msg, "reason", "changed");
                ToriRSServer_DJsonObjBegin(&dbg->msg, "breakpoint");
                breakpoint_json(dbg, src, k);
                ToriRSServer_DJsonObjEnd(&dbg->msg);
                end_response(dbg);
                breakpoint_told(src, k);
                sent++;
            }
        }
    }
    return sent;
}

/* ------------------------------------------------------------------ */
/* Script tables (generations)                                         */
/* ------------------------------------------------------------------ */

static int
in_table(
    const struct SSVM_Script* script,
    const struct SSVM_Script* base,
    int32_t count)
{
    return script && base && script >= base && script < base + count;
}

/**
 * Whether any state still runs, or started under, a table: the script table's
 * owner answers (ToriRSServer_ScriptsTablePins), from the same seats its
 * retire sweep reads, so a set is kept exactly while its table is.
 */
static int
table_has_states(
    struct ToriRSServerDebug* dbg,
    const struct SSVM_Script* base,
    int32_t count)
{
    (void)count;
    return base && ToriRSServer_ScriptsTablePins(dbg->srv, base) > 0;
}

/* Retired breakpoint sets no state can reach any more go. A table no state
 * runs is never run again (scripts start in the current one), and the
 * server frees it at its next sweep; one whose memory the current table now
 * sits in is gone already. */
static void
prune_tables(struct ToriRSServerDebug* dbg)
{
    const struct SSVM_Breakpoints* now = &dbg->vm.breakpoints;

    for( int i = dbg->vm.retired_count - 1; i >= 0; i-- )
    {
        const struct SSVM_Breakpoints* old = &dbg->vm.retired[i];
        int overlaps = now->base && old->base < now->base + now->base_count &&
                       now->base < old->base + old->base_count;

        if( overlaps || !table_has_states(dbg, old->base, old->base_count) )
            SSVM_DebugDropTable(&dbg->vm, i);
    }
}

/* The current table is the server's: bound at open, rebound at each swap,
 * and rebound here if the server replaced it some other way (a restart of
 * the world's scripts), so nothing is armed against memory that went. */
static void
table_current(struct ToriRSServerDebug* dbg)
{
    const struct SSVM_Provider* provider = dbg->srv->scripts;

    if( !provider || dbg->vm.breakpoints.base == provider->scripts || !provider->scripts )
        return;
    dbg->table_serial++;
    SSVM_DebugBindTable(&dbg->vm, provider->scripts, provider->count,
                        provider->generation ? provider->generation : dbg->table_serial, 0);
}

/* 1 when the state runs, or returns into, a table other than the current
 * one; `*out_generation` is that table's (0 when its set is gone). */
static int
state_on_old_table(
    struct ToriRSServerDebug* dbg,
    const struct SSVM_State* state,
    uint32_t* out_generation)
{
    const struct SSVM_Breakpoints* set;

    *out_generation = 0;
    /* A state runs, and calls into, the table it started under
     * (SSVM_State.provider) and no other, so that table is the one to ask
     * about -- the same one the retired-table pins count. */
    if( !state->provider || state->provider == dbg->srv->scripts || !state->provider->scripts )
        return 0;
    set = SSVM_DebugTableOf(&dbg->vm, state->provider->scripts);
    if( set && set != &dbg->vm.breakpoints )
        *out_generation = set->generation;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Thread naming                                                       */
/* ------------------------------------------------------------------ */

static void
thread_name(
    struct ToriRSServerDebug* dbg,
    const struct DbgThread* t,
    char* out,
    size_t cap)
{
    struct ToriRSServer* srv = dbg->srv;

    switch( t->kind )
    {
    case DBG_THREAD_SCRIPT:
    {
        struct SSVM_State* s = t->state;
        struct ToriRSServerPlayer* p = player_at(srv, state_player_pid(srv, s, SSVM_PRIMARY));
        struct ToriRSServerNpc* n = npc_at(srv, state_npc_slot(srv, s, SSVM_PRIMARY));
        const char* entry = s->frames[0].script && s->fp > 0 ? s->frames[0].script->name
                                                             : (s->script ? s->script->name : "?");
        const char* parked = ToriRSServer_ScriptsSubjectRemoved(s) ? " (subject removed)"
                             : s->execution == SSVM_DEBUG_HALTED ? ""
                                                                 : " (parked)";
        char old[64] = "";
        uint32_t generation;

        /* A thread still on a table a reload replaced says so, and which:
         * its source file may no longer be what it runs. */
        if( state_on_old_table(dbg, s, &generation) )
            snprintf(old, sizeof(old), " · generation %u (previous build)", generation);
        if( n )
            snprintf(out, cap, "%s · npc #%d @ %d,%d,%d%s%s", entry, (int)(n - srv->npcs), n->x, n->z,
                     n->level, parked, old);
        else if( p )
            snprintf(out, cap, "%s · %s @ %d,%d,%d%s%s", entry, p->display_name, p->x, p->z,
                     p->level, parked, old);
        else
            snprintf(out, cap, "%s · world%s%s", entry, parked, old);
        return;
    }
    case DBG_THREAD_ZONE:
        snprintf(out, cap, "zone %d,%d,%d (paused)", (t->area & 0x7ff) << 3,
                 ((t->area >> 11) & 0x7ff) << 3, (t->area >> 22) & 3);
        return;
    case DBG_THREAD_INSTANCE:
        snprintf(out, cap, "instance %d (paused)", t->area);
        return;
    case DBG_THREAD_WORLD:
        snprintf(out, cap, "world (paused)");
        return;
    default:
        snprintf(out, cap, "?");
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Holding a halted script                                             */
/* ------------------------------------------------------------------ */

int
ToriRSServer_DebugHold(
    struct ToriRSServer* srv,
    struct SSVM_State* state)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    struct DbgThread* t;
    int slot;
    int fresh = 0;
    const char* reason;
    char where[160];

    assert(dbg);
    assert(state);
    assert(state->execution == SSVM_DEBUG_HALTED);

    slot = thread_slot_by_state(dbg, state);
    if( slot < 0 )
    {
        slot = thread_alloc(dbg);
        if( slot < 0 )
        {
            console(dbg, "%d threads held already; %s runs on", DBG_THREADS_MAX,
                    state->script ? state->script->name : "?");
            return 0;
        }
        fresh = 1;
        t = &dbg->threads[slot];
        t->kind = DBG_THREAD_SCRIPT;
        t->state = state;
        if( !state->dbg.serial )
            state->dbg.serial = dbg->next_script_id++;
        t->id = state->dbg.serial;
    }
    t = &dbg->threads[slot];
    if( srv->active_player )
    {
        t->owner_pid = (int)(srv->active_player - srv->players);
        t->owner_gen = srv->active_player->login_generation;
    }
    else
    {
        t->owner_pid = -1;
    }
    script_thread_rehold(dbg, t);

    switch( state->dbg.halt_reason )
    {
    case SSVM_HALT_BREAKPOINT: reason = "breakpoint"; break;
    case SSVM_HALT_STEP: reason = "step"; break;
    case SSVM_HALT_ENTRY: reason = "entry"; break;
    case SSVM_HALT_ERROR: reason = "exception"; break;
    default: reason = "function breakpoint"; break;
    }
    if( fresh )
        thread_event(dbg, t->id, "started");
    if( state->dbg.halt_reason == SSVM_HALT_ERROR )
        snprintf(where, sizeof(where), "%s", state->err.message);
    else
        snprintf(where, sizeof(where), "%s line %d", state->script ? state->script->name : "?",
                 state->script ? SSVM_ScriptLineNumber(state->script, state->pc + 1) : 0);
    stopped_event(dbg, -1, t->id, reason, state->dbg.breakpoint, where);
    return 1;
}

int
ToriRSServer_DebugHeldCount(const struct ToriRSServer* srv)
{
    (void)srv;
    return DBG_THREADS_MAX;
}

struct SSVM_State*
ToriRSServer_DebugHeldState(
    const struct ToriRSServer* srv,
    int index)
{
    if( !srv->debug || index < 0 || index >= DBG_THREADS_MAX )
        return NULL;
    if( srv->debug->threads[index].kind != DBG_THREAD_SCRIPT )
        return NULL;
    return srv->debug->threads[index].state;
}

/* Same compiled body: what a client is told changed. Source lines are not
 * the body; a script that only moved in its file is unchanged. */
static int
script_body_same(
    const struct SSVM_Script* a,
    const struct SSVM_Script* b)
{
    if( a->op_count != b->op_count )
        return 0;
    if( a->op_count == 0 )
        return 1;
    if( (a->name == NULL) != (b->name == NULL) || (a->name && strcmp(a->name, b->name) != 0) )
        return 0;
    if( memcmp(a->opcodes, b->opcodes, (size_t)a->op_count * sizeof(*a->opcodes)) != 0 ||
        memcmp(a->int_operands, b->int_operands, (size_t)a->op_count * sizeof(*a->int_operands)) != 0 )
        return 0;
    for( int op = 0; op < a->op_count; op++ )
    {
        const char* sa = a->string_operands ? a->string_operands[op] : NULL;
        const char* sb = b->string_operands ? b->string_operands[op] : NULL;

        if( (sa == NULL) != (sb == NULL) || (sa && strcmp(sa, sb) != 0) )
            return 0;
    }
    return 1;
}

/**
 * The script table was swapped (torirs_server_scripts.c, scripts_swap: the
 * previous table is still alive, retired, when this runs).
 *
 * The previous table's breakpoint set is kept, as it was armed, while any
 * state still runs that table: a held or parked frame on old code stops at
 * its own statements and nowhere else. Every client's breakpoints are bound
 * afresh against the new table; each client gets a `breakpoint` event for
 * each of its breakpoints whose verified state, line or message moved, every
 * client gets `invalidated` for the held threads (their stacks read the
 * other table's lines now, or still read theirs), and `torirs/scriptsReloaded`
 * with both generations, the scripts that changed and the threads still on
 * the previous table, and the same in words on the Debug Console.
 */
void
ToriRSServer_DebugScriptsChanged(struct ToriRSServer* srv)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    const struct SSVM_Provider* now;
    const struct SSVM_Script* old_base;
    int32_t old_count;
    uint32_t from;
    uint32_t to;
    int changed = 0;
    int listed = 0;
    int32_t changed_ids[DBG_RELOAD_NAMES_MAX];
    uint32_t held_old[DBG_THREADS_MAX];
    int held_old_count = 0;

    if( !dbg )
        return;
    now = srv->scripts;
    assert(now);
    old_base = dbg->vm.breakpoints.base;
    old_count = dbg->vm.breakpoints.base_count;
    from = dbg->vm.breakpoints.generation;
    if( old_base == now->scripts )
        return; /* nothing was swapped */

    /* What changed, by id: an id names one script in both tables (the swap
     * refuses a renumbered pack). */
    for( int32_t id = 0; old_base && (id < old_count || id < now->count); id++ )
    {
        static const struct SSVM_Script none;
        const struct SSVM_Script* before = id < old_count ? &old_base[id] : &none;
        const struct SSVM_Script* after = id < now->count ? &now->scripts[id] : &none;

        if( script_body_same(before, after) )
            continue;
        if( listed < DBG_RELOAD_NAMES_MAX )
            changed_ids[listed++] = id;
        changed++;
    }

    dbg->table_serial++;
    to = now->generation ? now->generation : dbg->table_serial;
    SSVM_DebugBindTable(&dbg->vm, now->scripts, now->count, to,
                        old_base && table_has_states(dbg, old_base, old_count));
    prune_tables(dbg);
    bind_all(dbg);
    tell_changes(dbg, NULL);

    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        uint32_t generation;

        if( dbg->threads[i].kind == DBG_THREAD_SCRIPT &&
            state_on_old_table(dbg, dbg->threads[i].state, &generation) )
            held_old[held_old_count++] = dbg->threads[i].id;
    }
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( !client_attached(dbg, c) )
            continue;
        for( int i = 0; i < DBG_THREADS_MAX; i++ )
        {
            if( dbg->threads[i].kind != DBG_THREAD_SCRIPT )
                continue;
            begin_event(dbg, c, "invalidated");
            ToriRSServer_DJsonArrBegin(&dbg->msg, "areas");
            ToriRSServer_DJsonStr(&dbg->msg, NULL, "stacks");
            ToriRSServer_DJsonStr(&dbg->msg, NULL, "variables");
            ToriRSServer_DJsonArrEnd(&dbg->msg);
            ToriRSServer_DJsonNum(&dbg->msg, "threadId", dbg->threads[i].id);
            end_response(dbg);
        }
        begin_event(dbg, c, "torirs/scriptsReloaded");
        ToriRSServer_DJsonNum(&dbg->msg, "fromGeneration", from);
        ToriRSServer_DJsonNum(&dbg->msg, "toGeneration", to);
        ToriRSServer_DJsonNum(&dbg->msg, "changedCount", changed);
        ToriRSServer_DJsonArrBegin(&dbg->msg, "changedScripts");
        for( int k = 0; k < listed; k++ )
        {
            const char* name = changed_ids[k] < now->count && now->scripts[changed_ids[k]].name
                                   ? now->scripts[changed_ids[k]].name
                                   : (changed_ids[k] < old_count && old_base[changed_ids[k]].name
                                          ? old_base[changed_ids[k]].name
                                          : "?");

            ToriRSServer_DJsonStr(&dbg->msg, NULL, name);
        }
        ToriRSServer_DJsonArrEnd(&dbg->msg);
        ToriRSServer_DJsonArrBegin(&dbg->msg, "heldOnOld");
        for( int k = 0; k < held_old_count; k++ )
            ToriRSServer_DJsonNum(&dbg->msg, NULL, held_old[k]);
        ToriRSServer_DJsonArrEnd(&dbg->msg);
        end_response(dbg);
    }
    console(dbg,
            "scripts reloaded: generation %u -> %u, %d script(s) changed, %d thread(s) still on "
            "generation %u; breakpoints re-bound",
            from, to, changed, held_old_count, from);
}

/* ------------------------------------------------------------------ */
/* Running a thread on                                                 */
/* ------------------------------------------------------------------ */

static struct ToriRSServerPlayer*
thread_owner(
    struct ToriRSServerDebug* dbg,
    const struct DbgThread* t)
{
    struct ToriRSServerPlayer* p = player_at(dbg->srv, t->owner_pid);

    if( !p || p->login_generation != t->owner_gen )
        return NULL;
    return p;
}

/** Run a held script on with `mode` (SSVM_STEP_NONE = continue). */
static void
run_thread(
    struct ToriRSServerDebug* dbg,
    int slot,
    enum SSVM_StepMode mode)
{
    struct DbgThread* t = &dbg->threads[slot];
    struct SSVM_State* state = t->state;
    uint32_t id = t->id;

    assert(t->kind == DBG_THREAD_SCRIPT);
    SSVM_DebugResume(&dbg->vm, state);
    if( mode != SSVM_STEP_NONE )
        SSVM_DebugStep(&dbg->vm, state, mode);

    dbg->halt.driving++;
    ToriRSServer_ScriptsDebugRun(dbg->srv, state, thread_owner(dbg, t));
    dbg->halt.driving--;

    /* Released (finished, aborted): on_state_released freed the thread. Halted
     * again: ToriRSServer_DebugHold re-held it and said so. Anything else (it
     * parked on a delay or a dialogue): it is the tick's again. */
    slot = thread_slot_by_id(dbg, id);
    if( slot >= 0 && dbg->threads[slot].state->execution != SSVM_DEBUG_HALTED )
        thread_free(dbg, slot, "exited");
    else if( slot < 0 && mode != SSVM_STEP_NONE )
        console(dbg, "thread %u ran to its end", id);
}

static void
continue_all_but(
    struct ToriRSServerDebug* dbg,
    int keep_game_pauses)
{
    /* Script threads first, oldest first, then the pauses. */
    for( ;; )
    {
        int pick = -1;

        for( int i = 0; i < DBG_THREADS_MAX; i++ )
        {
            struct DbgThread* t = &dbg->threads[i];

            if( t->kind != DBG_THREAD_SCRIPT || t->state->execution != SSVM_DEBUG_HALTED )
                continue;
            if( pick < 0 || t->id < dbg->threads[pick].id )
                pick = i;
        }
        if( pick < 0 )
            break;
        /* A breakpoint met again on the way stops it again; it is not re-run
         * here, because "continue all" means "let go", not "run past
         * everything". The id check stops the loop on a re-held thread. */
        {
            uint32_t id = dbg->threads[pick].id;

            run_thread(dbg, pick, SSVM_STEP_NONE);
            pick = thread_slot_by_id(dbg, id);
            if( pick >= 0 )
                break;
        }
    }
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind >= DBG_THREAD_ZONE && !(keep_game_pauses && dbg->threads[i].from_game) )
            thread_free(dbg, i, "exited");
}

static void
continue_all(struct ToriRSServerDebug* dbg)
{
    continue_all_but(dbg, 0);
}

/* Mark pause `id` (0: none was made) as the game's. */
static void
pause_from_game(
    struct ToriRSServerDebug* dbg,
    int id)
{
    int slot = id > 0 ? thread_slot_by_id(dbg, id) : -1;

    if( slot >= 0 )
        dbg->threads[slot].from_game = 1;
}

/* ------------------------------------------------------------------ */
/* Pauses                                                              */
/* ------------------------------------------------------------------ */

static int
pause_zone(
    struct ToriRSServerDebug* dbg,
    int x,
    int z,
    int level)
{
    int zone = ToriRSServer_ZoneIndex(x, z, level);
    int slot;

    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind == DBG_THREAD_ZONE && dbg->threads[i].area == zone )
            return (int)dbg->threads[i].id;
    slot = thread_alloc(dbg);
    if( slot < 0 )
        return 0;
    dbg->threads[slot].kind = DBG_THREAD_ZONE;
    dbg->threads[slot].id = dbg->next_pause_id++;
    dbg->threads[slot].area = zone;
    hold_tile(dbg, &dbg->threads[slot], x, z, level);
    thread_event(dbg, dbg->threads[slot].id, "started");
    stopped_event(dbg, -1, dbg->threads[slot].id, "pause", 0, "zone paused");
    return (int)dbg->threads[slot].id;
}

static int
pause_instance(
    struct ToriRSServerDebug* dbg,
    int handle)
{
    int slot;

    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind == DBG_THREAD_INSTANCE && dbg->threads[i].area == handle )
            return (int)dbg->threads[i].id;
    slot = thread_alloc(dbg);
    if( slot < 0 || !ToriRSServer_DebugHaltHoldInstance(&dbg->halt, handle) )
    {
        if( slot >= 0 )
            dbg->threads[slot].kind = DBG_THREAD_FREE;
        return 0;
    }
    dbg->threads[slot].kind = DBG_THREAD_INSTANCE;
    dbg->threads[slot].id = dbg->next_pause_id++;
    dbg->threads[slot].area = handle;
    thread_event(dbg, dbg->threads[slot].id, "started");
    stopped_event(dbg, -1, dbg->threads[slot].id, "pause", 0, "instance paused");
    return (int)dbg->threads[slot].id;
}

static int
pause_world(struct ToriRSServerDebug* dbg)
{
    int slot = thread_slot_by_id(dbg, DBG_THREAD_WORLD_ID);

    if( slot >= 0 )
        return DBG_THREAD_WORLD_ID;
    slot = thread_alloc(dbg);
    if( slot < 0 )
        return 0;
    dbg->threads[slot].kind = DBG_THREAD_WORLD;
    dbg->threads[slot].id = DBG_THREAD_WORLD_ID;
    ToriRSServer_DebugHaltHoldWorld(&dbg->halt);
    thread_event(dbg, DBG_THREAD_WORLD_ID, "started");
    stopped_event(dbg, -1, DBG_THREAD_WORLD_ID, "pause", 0, "world paused");
    return DBG_THREAD_WORLD_ID;
}

/* ------------------------------------------------------------------ */
/* Variables                                                           */
/* ------------------------------------------------------------------ */

/** A local's label: `$name` from script.dbg, else `$i3` / `$s0`. */
static void
local_label(
    const struct SSVM_Script* script,
    int is_string,
    int slot,
    char* out,
    size_t cap)
{
    const char* name = SSVM_ScriptLocalName(script, is_string, slot);

    if( name && name[0] )
        snprintf(out, cap, "$%s", name);
    else
        snprintf(out, cap, "$%c%d", is_string ? 's' : 'i', slot);
}

/**
 * The slot a label names in `script`: `$name` (from script.dbg) or the
 * positional `$i3` / `$s0`, which always work. Sets `*is_string`. -1 when
 * nothing matches.
 */
static int
local_slot(
    const struct SSVM_Script* script,
    const char* label,
    int* is_string)
{
    int index;
    char tail;

    if( label[0] != '$' )
        return -1;
    for( int kind = 0; kind < 2; kind++ )
    {
        int count = kind ? script->string_local_count : script->int_local_count;

        for( int i = 0; i < count; i++ )
        {
            const char* name = SSVM_ScriptLocalName(script, kind, i);

            if( name && strcmp(name, label + 1) == 0 )
            {
                *is_string = kind;
                return i;
            }
        }
    }
    if( sscanf(label, "$i%d%c", &index, &tail) == 1 && index >= 0 &&
        index < script->int_local_count )
    {
        *is_string = 0;
        return index;
    }
    if( sscanf(label, "$s%d%c", &index, &tail) == 1 && index >= 0 &&
        index < script->string_local_count )
    {
        *is_string = 1;
        return index;
    }
    return -1;
}

static void
var_int(
    struct ToriRSServerDJsonOut* m,
    const char* name,
    int64_t value,
    int ref)
{
    char text[32];

    snprintf(text, sizeof(text), "%lld", (long long)value);
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonStr(m, "name", name);
    ToriRSServer_DJsonStr(m, "value", text);
    ToriRSServer_DJsonStr(m, "type", "int");
    ToriRSServer_DJsonNum(m, "variablesReference", ref);
    ToriRSServer_DJsonObjEnd(m);
}

static void
var_text(
    struct ToriRSServerDJsonOut* m,
    const char* name,
    const char* value,
    int ref)
{
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonStr(m, "name", name);
    ToriRSServer_DJsonStr(m, "value", value ? value : "");
    ToriRSServer_DJsonNum(m, "variablesReference", ref);
    ToriRSServer_DJsonObjEnd(m);
}

static void
var_string(
    struct ToriRSServerDJsonOut* m,
    const char* name,
    const char* value)
{
    char quoted[512];

    snprintf(quoted, sizeof(quoted), "\"%s\"", value ? value : "");
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonStr(m, "name", name);
    ToriRSServer_DJsonStr(m, "value", quoted);
    ToriRSServer_DJsonStr(m, "type", "string");
    ToriRSServer_DJsonNum(m, "variablesReference", 0);
    ToriRSServer_DJsonObjEnd(m);
}

static void
var_player(
    struct ToriRSServerDebug* dbg,
    const char* name,
    int pid)
{
    struct ToriRSServerPlayer* p = player_at(dbg->srv, pid);
    char text[96];

    if( !p )
    {
        var_text(&dbg->msg, name, "null", 0);
        return;
    }
    snprintf(text, sizeof(text), "%s (pid %d) @ %d,%d,%d", p->display_name, pid, p->x, p->z,
             p->level);
    var_text(&dbg->msg, name, text, REF(REF_PLAYER, pid));
}

static void
var_npc(
    struct ToriRSServerDebug* dbg,
    const char* name,
    int slot)
{
    struct ToriRSServerNpc* n = npc_at(dbg->srv, slot);
    char text[96];

    if( !n )
    {
        var_text(&dbg->msg, name, "null", 0);
        return;
    }
    snprintf(text, sizeof(text), "npc #%d type %d @ %d,%d,%d", slot, n->type, n->x, n->z,
             n->level);
    var_text(&dbg->msg, name, text, REF(REF_NPC, slot));
}

/** One row naming the script an entity in a paused area has in flight: the
 *  trigger it is part way through, and why it is not running. */
static void
area_trigger(
    struct ToriRSServerDebug* dbg,
    const char* kind,
    int index,
    const struct SSVM_State* s)
{
    char name[64];
    char text[160];

    if( !s || !s->script )
        return;
    snprintf(name, sizeof(name), "trigger %s %d", kind, index);
    snprintf(text, sizeof(text), "%s (%s)", s->script->name,
             s->execution == SSVM_DEBUG_HALTED ? "held by the debugger" : "suspended");
    var_text(&dbg->msg, name, text, 0);
}

/** The frame `frame` (0 = top) of a state: script, pc, locals. */
static void
state_frame(
    struct SSVM_State* s,
    int frame,
    const struct SSVM_Script** script,
    int32_t* pc,
    int32_t** ints,
    char*** strs)
{
    if( frame == 0 )
    {
        *script = s->script;
        /* Halted before its next instruction -- or, held on an error, AT the
         * instruction that failed. */
        *pc = s->dbg.error_pending ? s->pc : s->pc + 1;
        *ints = s->int_locals;
        *strs = s->str_locals;
        return;
    }
    *script = s->frames[s->fp - frame].script;
    *pc = s->frames[s->fp - frame].pc;
    /* The frame record holds the CALLER's locals, saved at the gosub. */
    *ints = s->frames[s->fp - frame].int_locals;
    *strs = s->frames[s->fp - frame].str_locals;
}

static int
cmp_int(
    const void* a,
    const void* b)
{
    int x = *(const int*)a;
    int y = *(const int*)b;

    return (x > y) - (x < y);
}

static void
list_variables(
    struct ToriRSServerDebug* dbg,
    int ref)
{
    struct ToriRSServer* srv = dbg->srv;
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    int param = REF_PARAM(ref);
    char name[64];

    switch( REF_KIND(ref) )
    {
    case REF_LOCALS:
    {
        int slot = param / 64;
        int frame = param % 64;
        struct SSVM_State* s;
        const struct SSVM_Script* script;
        int32_t pc;
        int32_t* ints;
        char** strs;

        if( slot >= DBG_THREADS_MAX || dbg->threads[slot].kind != DBG_THREAD_SCRIPT )
            return;
        s = dbg->threads[slot].state;
        if( frame > s->fp )
            return;
        state_frame(s, frame, &script, &pc, &ints, &strs);
        /* Arguments are the first slots of each kind; they are named like
         * any other local and listed first. */
        for( int i = 0; i < script->int_local_count; i++ )
        {
            local_label(script, 0, i, name, sizeof(name));
            var_int(m, name, ints[i], 0);
        }
        for( int i = 0; i < script->string_local_count; i++ )
        {
            local_label(script, 1, i, name, sizeof(name));
            var_string(m, name, strs[i]);
        }
        return;
    }
    case REF_IMPLIED:
    {
        struct SSVM_State* s;
        char text[64];

        if( param >= DBG_THREADS_MAX || dbg->threads[param].kind != DBG_THREAD_SCRIPT )
            return;
        s = dbg->threads[param].state;
        var_player(dbg, "active_player", state_player_pid(srv, s, SSVM_PRIMARY));
        var_player(dbg, ".active_player", state_player_pid(srv, s, SSVM_SECONDARY));
        var_npc(dbg, "active_npc", state_npc_slot(srv, s, SSVM_PRIMARY));
        var_npc(dbg, ".active_npc", state_npc_slot(srv, s, SSVM_SECONDARY));
        snprintf(text, sizeof(text), "%p", s->active[SSVM_ENT_LOC][SSVM_PRIMARY]);
        var_text(m, "active_loc (handle)", s->active[SSVM_ENT_LOC][SSVM_PRIMARY] ? text : "null", 0);
        snprintf(text, sizeof(text), "0x%llx",
                 (unsigned long long)(uintptr_t)s->active[SSVM_ENT_OBJ][SSVM_PRIMARY]);
        var_text(m, "active_obj (handle)", s->active[SSVM_ENT_OBJ][SSVM_PRIMARY] ? text : "null", 0);
        var_int(m, "last_int", s->last_int, 0);
        var_string(m, "last_string", s->last_string);
        {
            struct ToriRSServerPlayer* p = player_at(srv, state_player_pid(srv, s, SSVM_PRIMARY));

            if( p )
            {
                var_int(m, "last_com", p->last_com, 0);
                var_int(m, "last_slot", p->last_slot, 0);
                var_int(m, "last_item", p->last_item, 0);
                var_int(m, "last_useitem", p->last_useitem, 0);
                var_int(m, "last_useslot", p->last_useslot, 0);
                var_int(m, "last_targetslot", p->last_targetslot, 0);
            }
        }
        snprintf(text, sizeof(text), "0x%08x", s->pointers);
        var_text(m, "pointers", text, 0);
        var_int(m, "trigger", s->trigger, 0);
        var_int(m, "opcount", s->opcount, 0);
        return;
    }
    case REF_STACK:
    {
        struct SSVM_State* s;

        if( param >= DBG_THREADS_MAX || dbg->threads[param].kind != DBG_THREAD_SCRIPT )
            return;
        s = dbg->threads[param].state;
        for( int i = 0; i < s->isp; i++ )
        {
            snprintf(name, sizeof(name), "int[%d]", i);
            var_int(m, name, s->int_stack[i], 0);
        }
        for( int i = 0; i < s->ssp; i++ )
        {
            snprintf(name, sizeof(name), "string[%d]", i);
            var_string(m, name, s->str_stack[i]);
        }
        return;
    }
    case REF_PLAYER:
    {
        struct ToriRSServerPlayer* p = player_at(srv, param);

        if( !p )
            return;
        var_text(m, "name", p->display_name, 0);
        var_int(m, "x", p->x, 0);
        var_int(m, "z", p->z, 0);
        var_int(m, "level", p->level, 0);
        var_int(m, "delayed_until", p->delayed_until, 0);
        var_int(m, "last_int", p->last_int, 0);
        var_text(m, "parked script",
                 p->active_script && p->active_script->script ? p->active_script->script->name
                                                              : "none",
                 0);
        snprintf(name, sizeof(name), "%u set", p->varps.count);
        var_text(m, "varps", name, REF(REF_PLAYER_VARPS, param));
        var_text(m, "halted", TORIRSSERVER_DEBUG_HALTED(srv, p->x, p->z, p->level) ? "yes" : "no",
                 0);
        return;
    }
    case REF_PLAYER_VARPS:
    {
        struct ToriRSServerPlayer* p = player_at(srv, param);
        int* ids;
        int n = 0;

        if( !p || !p->varps.ids )
            return;
        ids = (int*)ToriMem_Alloc(ToriMem_ServerNet(), sizeof(int) * (p->varps.mask + 1));
        assert(ids);
        for( uint32_t i = 0; i <= p->varps.mask; i++ )
            if( p->varps.ids[i] != TORIRSSERVER_VARPS_EMPTY )
                ids[n++] = p->varps.ids[i];
        qsort(ids, (size_t)n, sizeof(int), cmp_int);
        for( int i = 0; i < n; i++ )
        {
            snprintf(name, sizeof(name), "varp %d", ids[i]);
            var_int(m, name, ToriRSServer_Varp(p, ids[i]), 0);
        }
        ToriMem_Free(ToriMem_ServerNet(), ids);
        return;
    }
    case REF_NPC:
    {
        struct ToriRSServerNpc* n = npc_at(srv, param);

        if( !n )
            return;
        var_int(m, "type", n->type, 0);
        var_int(m, "x", n->x, 0);
        var_int(m, "z", n->z, 0);
        var_int(m, "level", n->level, 0);
        var_int(m, "hitpoints", n->hitpoints, 0);
        var_int(m, "delayed_until", n->delayed_until, 0);
        var_text(m, "parked script",
                 n->active_script && n->active_script->script ? n->active_script->script->name
                                                              : "none",
                 0);
        var_text(m, "varn", "[96]", REF(REF_NPC_VARN, param));
        var_text(m, "halted", TORIRSSERVER_DEBUG_HALTED(srv, n->x, n->z, n->level) ? "yes" : "no",
                 0);
        return;
    }
    case REF_NPC_VARN:
    {
        struct ToriRSServerNpc* n = npc_at(srv, param);

        if( !n )
            return;
        /* script_vars is indexed by slot; name each by its varn id. */
        for( int i = 0; i < TORIRSSERVER_NPC_VAR_MAX; i++ )
        {
            int varn = ToriRSServer_VarnAtSlot(i);

            if( varn < 0 )
                continue;
            snprintf(name, sizeof(name), "varn %d", varn);
            var_int(m, name, n->script_vars[i], 0);
        }
        return;
    }
    case REF_WORLD:
        var_int(m, "tick", srv->tick, 0);
        var_int(m, "halted zones", dbg->halt.live, 0);
        var_text(m, "world paused", dbg->halt.world_holds ? "yes" : "no", 0);
        var_text(m, "vars", "[256]", REF(REF_WORLD_VARS, 0));
        return;
    case REF_WORLD_VARS:
        /* vars is indexed by slot; name each by its vars id. */
        for( int i = 0; i < TORIRSSERVER_VARS_COUNT; i++ )
        {
            int vars = ToriRSServer_VarsAtSlot(i);

            if( vars < 0 || !srv->vars[i] )
                continue;
            snprintf(name, sizeof(name), "vars %d", vars);
            var_int(m, name, srv->vars[i], 0);
        }
        return;
    case REF_AREA:
    {
        struct DbgThread* t;

        if( param >= DBG_THREADS_MAX )
            return;
        t = &dbg->threads[param];
        for( int i = 0; i < TORIRSSERVER_PLAYER_MAX; i++ )
        {
            struct ToriRSServerPlayer* p = player_at(srv, i);
            int in;

            if( !p )
                continue;
            in = t->kind == DBG_THREAD_WORLD ||
                 (t->kind == DBG_THREAD_ZONE &&
                  ToriRSServer_ZoneIndex(p->x, p->z, p->level) == t->area) ||
                 (t->kind == DBG_THREAD_INSTANCE && ToriRSServer_MapInstanceFind(p->x, p->z) == t->area);
            if( !in )
                continue;
            snprintf(name, sizeof(name), "player %d", i);
            var_player(dbg, name, i);
            area_trigger(dbg, "player", i, p->active_script);
        }
        if( t->kind == DBG_THREAD_WORLD )
            return; /* every npc in the world is not a list anyone can read */
        for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
        {
            struct ToriRSServerNpc* n = npc_at(srv, i);
            int in;

            if( !n )
                continue;
            in = (t->kind == DBG_THREAD_ZONE &&
                  ToriRSServer_ZoneIndex(n->x, n->z, n->level) == t->area) ||
                 (t->kind == DBG_THREAD_INSTANCE && ToriRSServer_MapInstanceFind(n->x, n->z) == t->area);
            if( !in )
                continue;
            snprintf(name, sizeof(name), "npc %d", i);
            var_npc(dbg, name, i);
            area_trigger(dbg, "npc", i, n->active_script);
        }
        return;
    }
    default:
        return;
    }
}

/** Recompute every script thread's holds: an entity a debugger moved now
 *  stands somewhere else. */
static void
rehold_all(struct ToriRSServerDebug* dbg)
{
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
        if( dbg->threads[i].kind == DBG_THREAD_SCRIPT )
            script_thread_rehold(dbg, &dbg->threads[i]);
}

static int
parse_int(
    const char* text,
    int32_t* out)
{
    char* end;
    long v;

    while( isspace((unsigned char)*text) )
        text++;
    errno = 0;
    v = strtol(text, &end, 0);
    if( end == text || errno )
        return 0;
    while( isspace((unsigned char)*end) )
        end++;
    if( *end )
        return 0;
    *out = (int32_t)v;
    return 1;
}

/** "\"text\"" or text -> text, in place. */
static char*
unquote(char* text)
{
    size_t n = strlen(text);

    if( n >= 2 && text[0] == '"' && text[n - 1] == '"' )
    {
        text[n - 1] = '\0';
        return text + 1;
    }
    return text;
}

/**
 * Write one variable. Returns NULL on success, else why not. World writes go
 * through the engine's own entry points so clients are told (§3.4).
 */
static const char*
set_variable(
    struct ToriRSServerDebug* dbg,
    int ref,
    const char* name,
    char* value)
{
    struct ToriRSServer* srv = dbg->srv;
    int param = REF_PARAM(ref);
    int32_t v = 0;
    int is_int = parse_int(value, &v);
    int index;

    switch( REF_KIND(ref) )
    {
    case REF_LOCALS:
    {
        int slot = param / 64;
        int frame = param % 64;
        struct SSVM_State* s;
        const struct SSVM_Script* script;
        int32_t pc;
        int32_t* ints;
        char** strs;

        if( slot >= DBG_THREADS_MAX || dbg->threads[slot].kind != DBG_THREAD_SCRIPT )
            return "no such thread";
        s = dbg->threads[slot].state;
        if( frame > s->fp )
            return "no such frame";
        state_frame(s, frame, &script, &pc, &ints, &strs);
        {
            int is_string = 0;

            index = local_slot(script, name, &is_string);
            if( index < 0 )
                return "no such local";
            if( !is_string )
            {
                if( !is_int )
                    return "an int local takes a number";
                ints[index] = v;
                return NULL;
            }
            {
                char* copy = SSVM_StrPoolDup(&s->pool, unquote(value));

                assert(copy);
                strs[index] = copy;
            }
            return NULL;
        }
    }
    case REF_STACK:
    {
        struct SSVM_State* s;

        if( param >= DBG_THREADS_MAX || dbg->threads[param].kind != DBG_THREAD_SCRIPT )
            return "no such thread";
        s = dbg->threads[param].state;
        if( sscanf(name, "int[%d]", &index) == 1 && index >= 0 && index < s->isp )
        {
            if( !is_int )
                return "takes a number";
            s->int_stack[index] = v;
            return NULL;
        }
        if( sscanf(name, "string[%d]", &index) == 1 && index >= 0 && index < s->ssp )
        {
            char* copy = SSVM_StrPoolDup(&s->pool, unquote(value));

            assert(copy);
            s->str_stack[index] = copy;
            return NULL;
        }
        return "no such stack entry";
    }
    case REF_IMPLIED:
    {
        struct SSVM_State* s;

        if( param >= DBG_THREADS_MAX || dbg->threads[param].kind != DBG_THREAD_SCRIPT )
            return "no such thread";
        s = dbg->threads[param].state;
        if( strcmp(name, "last_int") == 0 && is_int )
        {
            s->last_int = v;
            return NULL;
        }
        return "only last_int is writable here (expand the player for the rest)";
    }
    case REF_PLAYER:
    {
        struct ToriRSServerPlayer* p = player_at(srv, param);
        struct ToriRSServerPlayer* saved = srv->active_player;
        int x, z, level;

        if( !p )
            return "the player is gone";
        if( !is_int )
            return "takes a number";
        x = p->x;
        z = p->z;
        level = p->level;
        if( strcmp(name, "x") == 0 )
            x = v;
        else if( strcmp(name, "z") == 0 )
            z = v;
        else if( strcmp(name, "level") == 0 )
            level = v;
        else if( strcmp(name, "delayed_until") == 0 )
        {
            p->delayed_until = v;
            return NULL;
        }
        else if( strcmp(name, "last_int") == 0 )
        {
            p->last_int = v;
            return NULL;
        }
        else
            return "not writable";
        if( level < 0 || level > 3 )
            return "level is 0..3";
        /* The engine's own teleport: absolute PLAYER_INFO placement, a
         * rebuild when the scene origin moves, observers re-add. The level
         * change also resets what the client tracks, as p_telejump does. */
        ToriRSServer_WorldSetActive(srv, p);
        if( level != p->level )
        {
            ToriRSServer_WorldTeleport(srv, level, x, z);
            ToriRSServer_WorldPlayerLevelChanged(p);
        }
        else
        {
            ToriRSServer_WorldTeleport(srv, level, x, z);
        }
        ToriRSServer_WorldSetActive(srv, saved);
        rehold_all(dbg);
        return NULL;
    }
    case REF_PLAYER_VARPS:
    {
        struct ToriRSServerPlayer* p = player_at(srv, param);

        if( !p )
            return "the player is gone";
        if( sscanf(name, "varp %d", &index) != 1 || !is_int )
            return "takes a number";
        ToriRSServer_WorldSetVarpOn(srv, p, index, v);
        return NULL;
    }
    case REF_NPC:
    {
        struct ToriRSServerNpc* n = npc_at(srv, param);
        int x, z, level;

        if( !n )
            return "the npc is gone";
        if( !is_int )
            return "takes a number";
        if( strcmp(name, "hitpoints") == 0 )
        {
            n->hitpoints = v;
            return NULL;
        }
        if( strcmp(name, "delayed_until") == 0 )
        {
            n->delayed_until = v;
            return NULL;
        }
        x = n->x;
        z = n->z;
        level = n->level;
        if( strcmp(name, "x") == 0 )
            x = v;
        else if( strcmp(name, "z") == 0 )
            z = v;
        else if( strcmp(name, "level") == 0 )
            level = v;
        else
            return "not writable";
        if( level < 0 || level > 3 )
            return "level is 0..3";
        ToriRSServer_WorldNpcTeleport(n, x, z, level);
        rehold_all(dbg);
        return NULL;
    }
    case REF_NPC_VARN:
    {
        struct ToriRSServerNpc* n = npc_at(srv, param);

        if( !n )
            return "the npc is gone";
        if( sscanf(name, "varn %d", &index) != 1 || !is_int )
            return "takes a number";
        index = ToriRSServer_VarnSlot(index);
        if( index < 0 )
            return "no such varn";
        n->script_vars[index] = v;
        return NULL;
    }
    case REF_WORLD_VARS:
        if( sscanf(name, "vars %d", &index) != 1 || !is_int )
            return "takes a number";
        index = ToriRSServer_VarsSlot(index);
        if( index < 0 )
            return "no such vars";
        srv->vars[index] = v;
        return NULL;
    default:
        return "not writable";
    }
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */
/* ------------------------------------------------------------------ */

static int
arg_node(
    struct ToriRSServerDebug* dbg,
    const char* path)
{
    char full[96];

    snprintf(full, sizeof(full), "arguments.%s", path);
    return ToriRSServer_DJsonPath(&dbg->doc, 0, full);
}

static int64_t
arg_int(
    struct ToriRSServerDebug* dbg,
    const char* path,
    int64_t fallback)
{
    return ToriRSServer_DJsonInt(&dbg->doc, arg_node(dbg, path), fallback);
}

static void
handle_initialize(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;

    begin_response(dbg, seq, "initialize", 1, NULL);
    ToriRSServer_DJsonBoolOut(m, "supportsConfigurationDoneRequest", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsFunctionBreakpoints", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsSetVariable", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsEvaluateForHovers", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsConditionalBreakpoints", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsHitConditionalBreakpoints", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsLogPoints", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsExceptionInfoRequest", 1);
    ToriRSServer_DJsonArrBegin(m, "exceptionBreakpointFilters");
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonStr(m, "filter", "errors");
    ToriRSServer_DJsonStr(m, "label", "Script errors");
    ToriRSServer_DJsonStr(m, "description",
                          "Hold a script that aborts, at the failing line, instead of ending it");
    ToriRSServer_DJsonBoolOut(m, "default", 1);
    ToriRSServer_DJsonObjEnd(m);
    ToriRSServer_DJsonArrEnd(m);
    ToriRSServer_DJsonBoolOut(m, "supportsSingleThreadExecutionRequests", 1);
    ToriRSServer_DJsonBoolOut(m, "supportsTerminateRequest", 0);
    /* A client may send each file's ssc64 hash with its breakpoints
     * (`source.checksums`); a file that differs from the build binds
     * nothing. */
    ToriRSServer_DJsonArrBegin(m, "supportedChecksumAlgorithms");
    ToriRSServer_DJsonStr(m, NULL, "ssc64");
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
}

static void
handle_attach(
    struct ToriRSServerDebug* dbg,
    int64_t seq,
    const char* command)
{
    struct DbgClient* client = &dbg->clients[dbg->cur];
    char root[DBG_PATH_MAX];

    if( dbg->token[0] )
    {
        char given[sizeof(dbg->token)] = "";
        unsigned diff;
        size_t n = strlen(dbg->token);

        ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "token"), given, sizeof(given));
        /* The whole length every time: how long the compare took says
         * nothing about how much of a guess was right. */
        diff = (unsigned)(strlen(given) ^ n);
        for( size_t i = 0; i < n; i++ )
            diff |= (unsigned)(given[i] ^ dbg->token[i]);
        if( diff )
        {
            simple_response(dbg, seq, "attach", 0,
                            "this server wants a token: set \"token\" in launch.json to its "
                            "TORIRSSERVER_DEBUG_TOKEN");
            client->drop_after_send = 1;
            return;
        }
        client->authorised = 1;
    }
    if( ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "localRoot"), root, sizeof(root)) )
        normalise_path(root, client->local_root, sizeof(client->local_root));
    if( ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "remoteRoot"), root, sizeof(root)) )
        normalise_path(root, client->remote_root, sizeof(client->remote_root));
    client->attached = 1;
    /* Repack on launch (docs/SCRIPT_DEBUGGER.md §10): the scripts are brought
     * up to date before the session runs. The debugger never compiles: it
     * asks the editor attached on the control link for a Submit with origin
     * debugger, and answers this request when that Submit ends. `initialized`
     * goes first, so the client sends its breakpoints now (attach first):
     * those in a file newer than the build wait for the reload, which binds
     * them. `"repack": false` skips it; `"repack": "everything"` asks for a
     * Submit of everything (the choice a handed-back repack offers). */
    {
        char mode[32] = "";
        int node = arg_node(dbg, "repack");
        int want = 1;
        int everything = 0;
        uint32_t request = 0;

        if( ToriRSServer_DJsonString(&dbg->doc, node, mode, sizeof(mode)) )
            everything = strcmp(mode, "everything") == 0;
        else
            want = ToriRSServer_DJsonBool(&dbg->doc, node, 1);
        if( want )
            request = ToriRSServer_ControlRepackAsk(everything, command);
        begin_event(dbg, dbg->cur, "initialized");
        end_response(dbg);
        console_to(dbg, dbg->cur, "attached to tick %d; %d scripts loaded; %d debugger(s) attached",
                   dbg->srv->tick, dbg->srv->scripts->loaded, attached_count(dbg));
        if( request )
        {
            struct DbgRepackWait* wait = &dbg->repack[dbg->cur];

            wait->request = request;
            wait->seq = seq;
            snprintf(wait->command, sizeof(wait->command), "%s", command);
            console_to(dbg, dbg->cur,
                       "repack: asked the editor for a %s Submit (request %u); the session starts when it ends",
                       everything ? "full" : "scripts-only", request);
            return;
        }
        begin_response(dbg, seq, command, 1, NULL);
        ToriRSServer_DJsonObjBegin(&dbg->msg, "repack");
        ToriRSServer_DJsonStr(&dbg->msg, "outcome", want ? "noEditor" : "off");
        ToriRSServer_DJsonObjEnd(&dbg->msg);
        end_response(dbg);
        if( want )
            console_to(dbg, dbg->cur,
                       "repack: no editor is attached to this server, so nothing was repacked; debugging the "
                       "scripts as built (generation %u)",
                       dbg->vm.breakpoints.generation);
        else
            console_to(dbg, dbg->cur, "repack: off (\"repack\": false); debugging the scripts as built (generation %u)",
                       dbg->vm.breakpoints.generation);
    }
}

/* "path/to/file.rs2:12: message" -> file, line, message. 0 when the row has
 * no `:<line>:` after a file name. A drive letter's colon is not a line. */
static int
diagnostic_split(
    const char* row,
    char* file,
    size_t file_cap,
    int* line,
    const char** message)
{
    for( const char* p = strchr(row, ':'); p; p = strchr(p + 1, ':') )
    {
        const char* q = p + 1;
        int n = 0;

        if( *q < '0' || *q > '9' )
            continue;
        while( *q >= '0' && *q <= '9' )
            n = n * 10 + (*q++ - '0');
        if( *q != ':' )
            continue;
        snprintf(file, file_cap, "%.*s", (int)(p - row), row);
        *line = n;
        q++;
        while( *q == ' ' )
            q++;
        *message = q;
        return 1;
    }
    return 0;
}

void
ToriRSServer_DebugRepackDone(
    struct ToriRSServer* srv,
    uint32_t request,
    uint32_t outcome,
    uint32_t generation,
    const char* message,
    const char* const* rows,
    int row_count)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    int c = -1;
    int ok;
    const char* word;
    char text[640];

    assert(message);
    if( !dbg )
        return;
    for( int i = 0; i < DBG_CLIENTS_MAX && c < 0; i++ )
        if( dbg->repack[i].request == request && dbg->clients[i].fd >= 0 )
            c = i;
    if( c < 0 )
    {
        fprintf(stderr, "torirsserver: debug: repack %u answered (%u); nobody waits for it any more\n", request,
                outcome);
        return;
    }
    word = outcome == TORIRSSERVER_REPACK_LIVE || outcome == TORIRSSERVER_REPACK_RESTARTED ? "applied"
           : outcome == TORIRSSERVER_REPACK_NO_CHANGE                                       ? "nothingToDo"
           : outcome == TORIRSSERVER_REPACK_FAILED                                          ? "failed"
           : outcome == TORIRSSERVER_REPACK_HANDED_BACK                                     ? "handedBack"
           : outcome == TORIRSSERVER_REPACK_RESTART_NEEDED                                  ? "restartNeeded"
           : outcome == TORIRSSERVER_REPACK_CANCELLED                                       ? "cancelled"
                                                                                            : "editorGone";
    /* The session starts on a repack that applied or had nothing to do, and
     * on one the editor could not finish because it went (the scripts as
     * built, said so). Every other outcome refuses the launch: it does not
     * start on stale scripts silently. The client offers the choices. */
    ok = outcome == TORIRSSERVER_REPACK_LIVE || outcome == TORIRSSERVER_REPACK_RESTARTED ||
         outcome == TORIRSSERVER_REPACK_NO_CHANGE || outcome == TORIRSSERVER_REPACK_LOST;
    if( outcome == TORIRSSERVER_REPACK_FAILED )
        snprintf(text, sizeof(text), "the scripts repack failed, so the session did not start: %s", message);
    else if( outcome == TORIRSSERVER_REPACK_HANDED_BACK )
        snprintf(text, sizeof(text),
                 "other edits are saved but not submitted, so a scripts-only repack would leave them out (%s). "
                 "Submit everything (\"repack\": \"everything\"), or debug without repacking (\"repack\": false)",
                 row_count > 0 ? rows[0] : message);
    else if( outcome == TORIRSSERVER_REPACK_RESTART_NEEDED )
        snprintf(text, sizeof(text), "the repack built a pair the world takes only at boot: %s", message);
    else if( outcome == TORIRSSERVER_REPACK_CANCELLED )
        snprintf(text, sizeof(text), "the repack was cancelled in the editor: %s", message);
    else
        snprintf(text, sizeof(text), "%s", message);
    dbg->repack[c].request = 0;
    dbg->cur = c;
    for( int i = 0; i < row_count; i++ )
    {
        begin_event(dbg, c, "output");
        ToriRSServer_DJsonStr(&dbg->msg, "category", ok ? "console" : "stderr");
        {
            char line[300];

            snprintf(line, sizeof(line), "%s\n", rows[i]);
            ToriRSServer_DJsonStr(&dbg->msg, "output", line);
        }
        end_response(dbg);
    }
    console_to(dbg, c, "repack: %s: %s", word, text);
    begin_response(dbg, dbg->repack[c].seq, dbg->repack[c].command, ok, ok ? NULL : text);
    ToriRSServer_DJsonObjBegin(&dbg->msg, "repack");
    ToriRSServer_DJsonStr(&dbg->msg, "outcome", word);
    ToriRSServer_DJsonNum(&dbg->msg, "generation", generation);
    ToriRSServer_DJsonStr(&dbg->msg, "message", message);
    ToriRSServer_DJsonArrBegin(&dbg->msg, outcome == TORIRSSERVER_REPACK_HANDED_BACK ? "pending" : "diagnostics");
    for( int i = 0; i < row_count; i++ )
    {
        char file[256];
        int line = 0;
        const char* said = rows[i];

        if( outcome == TORIRSSERVER_REPACK_HANDED_BACK )
        {
            ToriRSServer_DJsonStr(&dbg->msg, NULL, rows[i]);
            continue;
        }
        if( !diagnostic_split(rows[i], file, sizeof(file), &line, &said) )
            continue;
        ToriRSServer_DJsonObjBegin(&dbg->msg, NULL);
        ToriRSServer_DJsonStr(&dbg->msg, "file", file);
        ToriRSServer_DJsonNum(&dbg->msg, "line", line);
        ToriRSServer_DJsonStr(&dbg->msg, "message", said);
        ToriRSServer_DJsonObjEnd(&dbg->msg);
    }
    ToriRSServer_DJsonArrEnd(&dbg->msg);
    ToriRSServer_DJsonObjEnd(&dbg->msg);
    if( !ok )
    {
        /* DAP's error shape, so a client that knows no "repack" still shows it. */
        ToriRSServer_DJsonObjBegin(&dbg->msg, "error");
        ToriRSServer_DJsonNum(&dbg->msg, "id", 4100 + (int)outcome);
        ToriRSServer_DJsonStr(&dbg->msg, "format", text);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "showUser", 1);
        ToriRSServer_DJsonObjEnd(&dbg->msg);
    }
    end_response(dbg);
    client_flush(dbg, c);
}

/* `configurationDone`: a client that attaches while scripts are already
 * held is told of each, so its Call Stack shows them stopped. */
static void
handle_configuration_done(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    simple_response(dbg, seq, "configurationDone", 1, NULL);
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        const struct DbgThread* t = &dbg->threads[i];

        if( t->kind == DBG_THREAD_SCRIPT && t->state->execution == SSVM_DEBUG_HALTED )
            stopped_event(dbg, dbg->cur, t->id, "pause", 0, "held before this debugger attached");
    }
}

static void
line_extra_drop(
    struct ToriRSServerDebug* dbg,
    uint16_t id)
{
    for( int i = 0; i < DBG_LINE_EXTRAS_MAX; i++ )
        if( dbg->line_extra[i].id == id )
            dbg->line_extra[i].id = 0;
}

/**
 * Read one DAP breakpoint's `condition` (a scope, §3.1), `hitCondition` and
 * `logMessage` into `extra`, on top of whatever scope it already has. NULL,
 * or what was wrong with them.
 */
static const char*
breakpoint_extra_fill(
    struct ToriRSServerDebug* dbg,
    int bp,
    struct DbgBpExtra* extra)
{
    char text[DBG_LOG_MAX];
    const char* refused;

    if( ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, bp, "condition"), text,
                                 sizeof(text)) &&
        text[0] )
    {
        struct DbgScope more;

        if( (refused = scope_parse(text, &more)) )
            return refused;
        if( extra->scope.any_clause )
            return "give the scope after @ or as the condition, not both";
        extra->scope = more;
    }
    if( ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, bp, "hitCondition"), text,
                                 sizeof(text)) &&
        (refused = hit_parse(text, extra)) )
        return refused;
    if( ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, bp, "logMessage"), text,
                                 sizeof(text)) )
        snprintf(extra->log, sizeof(extra->log), "%s", text);
    return NULL;
}

/* A line breakpoint's extra, when it has one. NULL or the refusal. A
 * refused breakpoint is still armed with an extra that never matches, so it
 * cannot stop everything while it shows unverified. */
static const char*
breakpoint_extra_read(
    struct ToriRSServerDebug* dbg,
    int bp,
    uint16_t id)
{
    struct DbgBpExtra extra;
    const char* refused;
    int slot = -1;

    memset(&extra, 0, sizeof(extra));
    scope_clear(&extra.scope);
    refused = breakpoint_extra_fill(dbg, bp, &extra);
    if( refused )
    {
        scope_clear(&extra.scope);
        extra.scope.any_clause = 1;
        extra.scope.never = 1;
    }
    else if( !extra.scope.any_clause && !extra.hit_op && !extra.log[0] )
        return NULL; /* a plain breakpoint */
    for( int i = 0; i < DBG_LINE_EXTRAS_MAX && slot < 0; i++ )
        if( dbg->line_extra[i].id == 0 )
            slot = i;
    if( slot < 0 )
        return "too many conditional breakpoints";
    extra.id = id;
    extra.client = dbg->cur;
    dbg->line_extra[slot] = extra;
    return refused;
}

/* `source.checksums`: its ssc64 entries (the build's own hash, 16 hex
 * digits), at most two, into `src`. */
static void
source_checksums(
    struct ToriRSServerDebug* dbg,
    struct DbgSource* src)
{
    int list = arg_node(dbg, "source.checksums");

    src->checksum_count = 0;
    for( int i = 0; i < ToriRSServer_DJsonLength(&dbg->doc, list) && src->checksum_count < 2; i++ )
    {
        int entry = ToriRSServer_DJsonAt(&dbg->doc, list, i);
        char algorithm[32];
        char text[40];
        char* end = NULL;
        uint64_t value;

        if( !ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, entry, "algorithm"), algorithm,
                                      sizeof(algorithm)) ||
            strcasecmp(algorithm, "ssc64") != 0 ||
            !ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, entry, "checksum"), text,
                                      sizeof(text)) )
            continue;
        value = (uint64_t)strtoull(text, &end, 16);
        if( end != text && *end == '\0' )
            src->checksums[src->checksum_count++] = value;
    }
}

static void
handle_set_breakpoints(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct DbgClient* client = &dbg->clients[dbg->cur];
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    char path[DBG_PATH_MAX];
    struct DbgSource* src = NULL;
    int bps = arg_node(dbg, "breakpoints");
    int count = ToriRSServer_DJsonLength(&dbg->doc, bps);
    int32_t old_lines[DBG_SOURCE_LINES_MAX];
    uint16_t old_ids[DBG_SOURCE_LINES_MAX];
    int old_count;

    if( !ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "source.path"), path, sizeof(path)) )
    {
        simple_response(dbg, seq, "setBreakpoints", 0, "no source path");
        return;
    }
    for( int i = 0; i < client->source_count; i++ )
        if( strcmp(client->sources[i].local, path) == 0 )
            src = &client->sources[i];
    if( !src )
    {
        if( client->source_count >= DBG_SOURCES_MAX )
        {
            simple_response(dbg, seq, "setBreakpoints", 0, "too many files with breakpoints");
            return;
        }
        src = &client->sources[client->source_count++];
        memset(src, 0, sizeof(*src));
        snprintf(src->local, sizeof(src->local), "%s", path);
    }
    if( count > DBG_SOURCE_LINES_MAX )
        count = DBG_SOURCE_LINES_MAX;
    source_checksums(dbg, src);
    /* This file's previous breakpoints, and their counts, are gone. A line
     * that keeps its breakpoint keeps its id: a retired table armed with it
     * still stops there (host_accept_breakpoint asks whether a client holds
     * the id). */
    old_count = src->count;
    memcpy(old_lines, src->lines, sizeof(old_lines));
    memcpy(old_ids, src->ids, sizeof(old_ids));
    for( int i = 0; i < src->count; i++ )
        line_extra_drop(dbg, src->ids[i]);
    src->count = count;
    for( int i = 0; i < count; i++ )
    {
        int bp = ToriRSServer_DJsonAt(&dbg->doc, bps, i);

        src->lines[i] = (int32_t)ToriRSServer_DJsonInt(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, bp, "line"), 0);
        src->ids[i] = 0;
        for( int k = 0; k < old_count && !src->ids[i]; k++ )
            if( old_lines[k] == src->lines[i] )
                src->ids[i] = old_ids[k];
        if( !src->ids[i] )
        {
            if( ++dbg->next_bp_id == 0 )
                dbg->next_bp_id = 1;
            src->ids[i] = dbg->next_bp_id;
        }
        src->refused[i] = breakpoint_extra_read(dbg, bp, src->ids[i]);
    }
    /* Re-arm everything: this file's old ids must go, and the VM replaces a
     * script's breakpoints whole, so every client's are armed together. */
    table_current(dbg);
    bind_all(dbg);

    begin_response(dbg, seq, "setBreakpoints", 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "breakpoints");
    for( int i = 0; i < count; i++ )
    {
        ToriRSServer_DJsonObjBegin(m, NULL);
        breakpoint_json(dbg, src, i);
        ToriRSServer_DJsonObjEnd(m);
        breakpoint_told(src, i);
    }
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
    /* Anything else that moved with the re-arm, said to whoever set it. */
    tell_changes(dbg, src);
}

static void
handle_set_function_breakpoints(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct DbgClient* client = &dbg->clients[dbg->cur];
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    int bps = arg_node(dbg, "breakpoints");
    int count = ToriRSServer_DJsonLength(&dbg->doc, bps);

    if( count > DBG_FUNCTION_BPS_MAX )
        count = DBG_FUNCTION_BPS_MAX;
    client->function_bp_count = 0;
    begin_response(dbg, seq, "setFunctionBreakpoints", 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "breakpoints");
    for( int i = 0; i < count; i++ )
    {
        char raw[256];
        char* name = raw;
        char* at;
        int bp = ToriRSServer_DJsonAt(&dbg->doc, bps, i);
        struct DbgBpExtra* extra = &client->function_extra[client->function_bp_count];
        const char* refused = NULL;
        size_t n;

        ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, bp, "name"), raw, sizeof(raw));
        memset(extra, 0, sizeof(*extra));
        extra->client = dbg->cur;
        scope_clear(&extra->scope);
        /* `opnpc1,*@npc:hans`: the scope after `@`, then the DAP condition
         * (also a scope), the hit count and the log message. */
        at = strchr(raw, '@');
        if( at )
        {
            *at = '\0';
            refused = scope_parse(at + 1, &extra->scope);
        }
        if( !refused )
            refused = breakpoint_extra_fill(dbg, bp, extra);
        /* `[opnpc1,hans]`, `opnpc1,hans` and `opnpc1:hans` all mean one thing. */
        if( name[0] == '[' )
            name++;
        n = strlen(name);
        if( n && name[n - 1] == ']' )
            name[n - 1] = '\0';
        for( char* c = name; *c; c++ )
            if( *c == ':' )
                *c = ',';
        snprintf(client->function_bps[client->function_bp_count++], sizeof(client->function_bps[0]), "%s",
                 name);
        ToriRSServer_DJsonObjBegin(m, NULL);
        ToriRSServer_DJsonBoolOut(m, "verified", name[0] != '\0' && !refused);
        if( refused )
            ToriRSServer_DJsonStr(m, "message", refused);
        ToriRSServer_DJsonObjEnd(m);
        if( refused )
            client->function_bp_count--; /* reported, never armed */
    }
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
    rearm(dbg);
}

static void
handle_threads(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    char name[256];

    begin_response(dbg, seq, "threads", 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "threads");
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        if( dbg->threads[i].kind == DBG_THREAD_FREE )
            continue;
        thread_name(dbg, &dbg->threads[i], name, sizeof(name));
        ToriRSServer_DJsonObjBegin(m, NULL);
        ToriRSServer_DJsonNum(m, "id", dbg->threads[i].id);
        ToriRSServer_DJsonStr(m, "name", name);
        ToriRSServer_DJsonObjEnd(m);
    }
    /* DAP wants a thread to exist before anything stops; an idle server says
     * so rather than answering with nothing. */
    if( thread_slot_by_id(dbg, DBG_THREAD_WORLD_ID) < 0 )
    {
        ToriRSServer_DJsonObjBegin(m, NULL);
        ToriRSServer_DJsonNum(m, "id", DBG_THREAD_WORLD_ID);
        ToriRSServer_DJsonStr(m, "name", "world (running)");
        ToriRSServer_DJsonObjEnd(m);
    }
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
}

static void
handle_stack_trace(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    int slot = thread_slot_by_id(dbg, arg_int(dbg, "threadId", -1));
    char path[DBG_PATH_MAX];
    char name[256];
    int frames = 0;

    begin_response(dbg, seq, "stackTrace", 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "stackFrames");
    if( slot >= 0 && dbg->threads[slot].kind == DBG_THREAD_SCRIPT )
    {
        struct SSVM_State* s = dbg->threads[slot].state;

        for( int f = 0; f <= s->fp; f++ )
        {
            const struct SSVM_Script* script;
            int32_t pc;
            int32_t* ints;
            char** strs;

            const struct SSVM_Breakpoints* now = &dbg->vm.breakpoints;

            state_frame(s, f, &script, &pc, &ints, &strs);
            ToriRSServer_DJsonObjBegin(m, NULL);
            ToriRSServer_DJsonNum(m, "id", slot * 64 + f);
            /* A frame on a table a reload replaced runs the code that was
             * compiled then: its line is that build's, and the file on disk
             * may say something else now. */
            if( now->base && !in_table(script, now->base, now->base_count) )
            {
                const struct SSVM_Breakpoints* set = SSVM_DebugTableOf(&dbg->vm, script);

                snprintf(name, sizeof(name), "%s (generation %u, previous build)",
                         script->name ? script->name : "?", set ? set->generation : 0u);
                ToriRSServer_DJsonStr(m, "name", name);
                ToriRSServer_DJsonStr(m, "presentationHint", "subtle");
            }
            else
                ToriRSServer_DJsonStr(m, "name", script->name ? script->name : "?");
            ToriRSServer_DJsonNum(m, "line", SSVM_ScriptLineNumber(script, pc < 0 ? 0 : pc));
            ToriRSServer_DJsonNum(m, "column", 1);
            if( script->source_path )
            {
                remote_to_local(&dbg->clients[dbg->cur], script->source_path, path, sizeof(path));
                ToriRSServer_DJsonObjBegin(m, "source");
                ToriRSServer_DJsonStr(m, "name", SSVM_ScriptFileName(script));
                ToriRSServer_DJsonStr(m, "path", path);
                ToriRSServer_DJsonObjEnd(m);
            }
            ToriRSServer_DJsonObjEnd(m);
            frames++;
        }
    }
    else if( slot >= 0 )
    {
        thread_name(dbg, &dbg->threads[slot], name, sizeof(name));
        ToriRSServer_DJsonObjBegin(m, NULL);
        ToriRSServer_DJsonNum(m, "id", slot * 64);
        ToriRSServer_DJsonStr(m, "name", name);
        ToriRSServer_DJsonNum(m, "line", 0);
        ToriRSServer_DJsonNum(m, "column", 0);
        ToriRSServer_DJsonStr(m, "presentationHint", "label");
        ToriRSServer_DJsonObjEnd(m);
        frames = 1;
    }
    ToriRSServer_DJsonArrEnd(m);
    ToriRSServer_DJsonNum(m, "totalFrames", frames);
    end_response(dbg);
}

static void
scope(
    struct ToriRSServerDJsonOut* m,
    const char* name,
    int ref,
    int expensive)
{
    ToriRSServer_DJsonObjBegin(m, NULL);
    ToriRSServer_DJsonStr(m, "name", name);
    ToriRSServer_DJsonNum(m, "variablesReference", ref);
    ToriRSServer_DJsonBoolOut(m, "expensive", expensive);
    ToriRSServer_DJsonObjEnd(m);
}

static void
handle_scopes(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    int frame_id = (int)arg_int(dbg, "frameId", -1);
    int slot = frame_id / 64;
    int frame = frame_id % 64;

    begin_response(dbg, seq, "scopes", 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "scopes");
    if( frame_id >= 0 && slot < DBG_THREADS_MAX )
    {
        if( dbg->threads[slot].kind == DBG_THREAD_SCRIPT )
        {
            scope(m, "Locals", REF(REF_LOCALS, slot * 64 + frame), 0);
            scope(m, "Implied", REF(REF_IMPLIED, slot), 0);
            scope(m, "Stack", REF(REF_STACK, slot), 0);
        }
        else if( dbg->threads[slot].kind != DBG_THREAD_FREE )
        {
            scope(m, "Entities", REF(REF_AREA, slot), 1);
        }
        scope(m, "World", REF(REF_WORLD, 0), 0);
    }
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
}

static void
handle_variables(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    begin_response(dbg, seq, "variables", 1, NULL);
    ToriRSServer_DJsonArrBegin(&dbg->msg, "variables");
    list_variables(dbg, (int)arg_int(dbg, "variablesReference", 0));
    ToriRSServer_DJsonArrEnd(&dbg->msg);
    end_response(dbg);
}

static void
handle_set_variable(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    char name[64];
    char value[256];
    const char* why;

    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "name"), name, sizeof(name));
    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "value"), value, sizeof(value));
    why = set_variable(dbg, (int)arg_int(dbg, "variablesReference", 0), name, value);
    if( why )
    {
        simple_response(dbg, seq, "setVariable", 0, why);
        return;
    }
    begin_response(dbg, seq, "setVariable", 1, NULL);
    ToriRSServer_DJsonStr(&dbg->msg, "value", value);
    end_response(dbg);
}

/** `setExceptionBreakpoints`: the one filter, "errors". */
static void
handle_set_exception_breakpoints(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    int filters = arg_node(dbg, "filters");
    int on = 0;

    for( int i = 0; i < ToriRSServer_DJsonLength(&dbg->doc, filters); i++ )
    {
        char name[32];

        if( ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonAt(&dbg->doc, filters, i), name,
                                     sizeof(name)) &&
            strcmp(name, "errors") == 0 )
            on = 1;
    }
    dbg->clients[dbg->cur].break_on_error = on;
    rearm(dbg);
    begin_response(dbg, seq, "setExceptionBreakpoints", 1, NULL);
    ToriRSServer_DJsonArrBegin(&dbg->msg, "breakpoints");
    if( on )
    {
        ToriRSServer_DJsonObjBegin(&dbg->msg, NULL);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "verified", 1);
        ToriRSServer_DJsonObjEnd(&dbg->msg);
    }
    ToriRSServer_DJsonArrEnd(&dbg->msg);
    end_response(dbg);
}

/** `exceptionInfo`: what a thread held on an error died of, and where. */
static void
handle_exception_info(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    int slot = thread_slot_by_id(dbg, arg_int(dbg, "threadId", -1));
    struct SSVM_State* s;

    if( slot < 0 || dbg->threads[slot].kind != DBG_THREAD_SCRIPT ||
        !dbg->threads[slot].state->dbg.error_pending )
    {
        simple_response(dbg, seq, "exceptionInfo", 0, "that thread is not held on an error");
        return;
    }
    s = dbg->threads[slot].state;
    begin_response(dbg, seq, "exceptionInfo", 1, NULL);
    ToriRSServer_DJsonStr(&dbg->msg, "exceptionId", "script error");
    ToriRSServer_DJsonStr(&dbg->msg, "description", s->err.message);
    ToriRSServer_DJsonStr(&dbg->msg, "breakMode", "always");
    ToriRSServer_DJsonObjBegin(&dbg->msg, "details");
    ToriRSServer_DJsonStr(&dbg->msg, "message", s->err.message);
    ToriRSServer_DJsonStr(&dbg->msg, "typeName", s->script ? s->script->name : "?");
    ToriRSServer_DJsonObjEnd(&dbg->msg);
    end_response(dbg);
}

/**
 * `evaluate`: a hover or a Watch expression. A local of the frame by its
 * label (`$name`, `$i3`), or `last_int`. Nothing is executed: an
 * expression is looked up, never run.
 */
static void
handle_evaluate(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    char expr[128];
    char text[512];
    int64_t frame_id = arg_int(dbg, "frameId", -1);
    int slot = frame_id >= 0 ? (int)(frame_id / 64) : -1;
    int frame = frame_id >= 0 ? (int)(frame_id % 64) : 0;
    struct SSVM_State* s;
    const struct SSVM_Script* script;
    int32_t pc;
    int32_t* ints;
    char** strs;
    int is_string = 0;
    int index;
    char* trimmed = expr;

    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "expression"), expr, sizeof(expr));
    while( *trimmed == ' ' )
        trimmed++;
    for( size_t n = strlen(trimmed); n > 0 && trimmed[n - 1] == ' '; n-- )
        trimmed[n - 1] = '\0';
    if( slot < 0 || slot >= DBG_THREADS_MAX || dbg->threads[slot].kind != DBG_THREAD_SCRIPT )
    {
        simple_response(dbg, seq, "evaluate", 0, "select a halted script's frame");
        return;
    }
    s = dbg->threads[slot].state;
    if( frame > s->fp )
    {
        simple_response(dbg, seq, "evaluate", 0, "no such frame");
        return;
    }
    state_frame(s, frame, &script, &pc, &ints, &strs);
    if( strcmp(trimmed, "last_int") == 0 )
        snprintf(text, sizeof(text), "%d", (int)s->last_int);
    else
    {
        index = local_slot(script, trimmed, &is_string);
        if( index < 0 )
        {
            simple_response(dbg, seq, "evaluate", 0, "not a local of this frame");
            return;
        }
        if( is_string )
            snprintf(text, sizeof(text), "\"%s\"", strs[index] ? strs[index] : "");
        else
            snprintf(text, sizeof(text), "%d", (int)ints[index]);
    }
    begin_response(dbg, seq, "evaluate", 1, NULL);
    ToriRSServer_DJsonStr(&dbg->msg, "result", text);
    ToriRSServer_DJsonNum(&dbg->msg, "variablesReference", 0);
    end_response(dbg);
}

/** continue / next / stepIn / stepOut. */
static void
handle_run(
    struct ToriRSServerDebug* dbg,
    int64_t seq,
    const char* command,
    enum SSVM_StepMode mode)
{
    int64_t id = arg_int(dbg, "threadId", -1);
    int single = ToriRSServer_DJsonBool(&dbg->doc, arg_node(dbg, "singleThread"), 1);
    int slot = thread_slot_by_id(dbg, id);

    if( mode == SSVM_STEP_NONE && (slot < 0 || !single) )
    {
        begin_response(dbg, seq, command, 1, NULL);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "allThreadsContinued", 1);
        end_response(dbg);
        continue_all(dbg);
        return;
    }
    if( slot < 0 )
    {
        simple_response(dbg, seq, command, 0, "no such thread");
        return;
    }
    if( dbg->threads[slot].kind != DBG_THREAD_SCRIPT )
    {
        /* Continuing a pause resumes its area. Stepping one has no meaning. */
        if( mode != SSVM_STEP_NONE )
        {
            simple_response(dbg, seq, command, 0, "a paused zone has no statements to step");
            return;
        }
        begin_response(dbg, seq, command, 1, NULL);
        ToriRSServer_DJsonBoolOut(&dbg->msg, "allThreadsContinued", 0);
        end_response(dbg);
        thread_free(dbg, slot, "exited");
        return;
    }
    if( dbg->threads[slot].state->execution != SSVM_DEBUG_HALTED )
    {
        simple_response(dbg, seq, command, 0,
                        "this script is parked on a delay or a dialogue: it runs when its zone does");
        return;
    }
    /* Its subject was freed under the halt: a step would run its next
     * statement against nothing. Continue ends it with the reason. */
    if( mode != SSVM_STEP_NONE && ToriRSServer_ScriptsSubjectRemoved(dbg->threads[slot].state) )
    {
        char why[320];

        snprintf(why, sizeof(why), "%s: stepping is refused; Continue ends the script",
                 ToriRSServer_ScriptsSubjectRemoved(dbg->threads[slot].state));
        simple_response(dbg, seq, command, 0, why);
        return;
    }
    begin_response(dbg, seq, command, 1, NULL);
    if( mode == SSVM_STEP_NONE )
        ToriRSServer_DJsonBoolOut(&dbg->msg, "allThreadsContinued", 0);
    end_response(dbg);
    run_thread(dbg, slot, mode);
}

static void
handle_pause(
    struct ToriRSServerDebug* dbg,
    int64_t seq)
{
    /* Nothing is "running" to interrupt: scripts finish inside a tick. Pause
     * means stop the world, and the world thread shows what is in it. */
    simple_response(dbg, seq, "pause", 1, NULL);
    pause_world(dbg);
}

/* ------------------------------------------------------------------ */
/* Run and Debug from the editor: who or what a script runs on         */
/* ------------------------------------------------------------------ */

enum
{
    DBG_CANDIDATES_MAX = 200,
    DBG_CANDIDATE_LOC_RADIUS = 24,
    DBG_RUN_ARGS_MAX = 32,
};

/*
 * A trigger's subject as the editor read it off the script header: `hans`
 * (one type), `_goblin` (a category, with or without its underscore in the
 * pack), `_` or empty (any). `kind` is the pack the type is named in.
 */
struct DbgSubject
{
    int any;
    int type;
    int category;
};

static struct DbgSubject
subject_parse(
    enum ToriRSServerPackKind kind,
    const char* text)
{
    struct DbgSubject subject = { 1, -1, -1 };

    assert(text);
    if( !text[0] || strcmp(text, "_") == 0 )
        return subject;
    subject.any = 0;
    if( text[0] == '_' )
    {
        subject.category = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, text + 1);
        if( subject.category < 0 )
            subject.category = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_CATEGORY, text);
        return subject;
    }
    subject.type = ToriRSServer_ContentSymbol(kind, text);
    return subject;
}

/* A runtime type answers a subject: its id, or its category. */
static int
subject_matches(
    const struct DbgSubject* subject,
    int type,
    int category)
{
    if( subject->any )
        return 1;
    if( subject->type >= 0 )
        return type == subject->type;
    return subject->category >= 0 && category == subject->category;
}

/* Chebyshev distance, a level away being further than anything on one. */
static int
tile_distance(
    int ax,
    int az,
    int alevel,
    int bx,
    int bz,
    int blevel)
{
    int dx = ax > bx ? ax - bx : bx - ax;
    int dz = az > bz ? az - bz : bz - az;

    return (dx > dz ? dx : dz) + (alevel != blevel ? 100000 : 0);
}

struct DbgCandidate
{
    int distance;
    /* npc slot, ground slot, inventory slot, pid or scene loc slot. */
    int handle;
};

static int
candidate_cmp(
    const void* a,
    const void* b)
{
    const struct DbgCandidate* ca = a;
    const struct DbgCandidate* cb = b;

    if( ca->distance != cb->distance )
        return ca->distance < cb->distance ? -1 : 1;
    return ca->handle < cb->handle ? -1 : ca->handle > cb->handle;
}

static const char*
symbol_or(
    enum ToriRSServerPackKind kind,
    int id,
    const char* fallback)
{
    const char* name = id >= 0 ? ToriRSServer_ContentSymbolName(kind, id) : NULL;

    return name ? name : fallback;
}

static void
where_detail(
    char* out,
    size_t cap,
    const char* symbol,
    int x,
    int z,
    int level,
    int distance)
{
    if( distance >= 0 && distance < 100000 )
        snprintf(out, cap, "%s  %d,%d,%d  %d tile%s away", symbol, x, z, level, distance,
                 distance == 1 ? "" : "s");
    else
        snprintf(out, cap, "%s  %d,%d,%d", symbol, x, z, level);
}

/*
 * `torirs/candidates`: who or what a script could run on, for the editor's
 * pickers. Arguments: `kind` (player, npc, loc, obj, held), `subject` (the
 * header's second half: a type, `_category` or `_`), and where to look from:
 * `near` (a player's name) or x/z/level. Nearest first, at most `limit`.
 * `held` lists `near`'s backpack.
 */
static void
handle_candidates(
    struct ToriRSServerDebug* dbg,
    int64_t seq,
    const char* command)
{
    static struct DbgCandidate found[TORIRSSERVER_GROUND_MAX + TORIRSSERVER_NPC_MAX];
    struct ToriRSServer* srv = dbg->srv;
    struct ToriRSServerDJsonOut* m = &dbg->msg;
    struct ToriRSServerPlayer* near_player = NULL;
    char kind[16] = "";
    char subject_text[96] = "";
    char near_name[64] = "";
    char label[160];
    char detail[256];
    int limit = (int)arg_int(dbg, "limit", 50);
    int rx = (int)arg_int(dbg, "x", -1);
    int rz = (int)arg_int(dbg, "z", -1);
    int rlevel = (int)arg_int(dbg, "level", 0);
    int has_ref;
    int n = 0;

    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "kind"), kind, sizeof(kind));
    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "subject"), subject_text, sizeof(subject_text));
    if( ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "near"), near_name, sizeof(near_name)) &&
        near_name[0] )
    {
        near_player = player_named(srv, near_name);
        if( !near_player )
        {
            simple_response(dbg, seq, command, 0, "no player by that name is logged in");
            return;
        }
        rx = near_player->x;
        rz = near_player->z;
        rlevel = near_player->level;
    }
    has_ref = rx >= 0 && rz >= 0;
    if( limit <= 0 || limit > DBG_CANDIDATES_MAX )
        limit = DBG_CANDIDATES_MAX;

    if( strcmp(kind, "player") == 0 )
    {
        for( int i = 0; i < TORIRSSERVER_PLAYER_MAX; i++ )
        {
            const struct ToriRSServerPlayer* p = player_at(srv, i);

            if( !p || !p->display_name[0] )
                continue;
            found[n].handle = i;
            found[n].distance = has_ref ? tile_distance(rx, rz, rlevel, p->x, p->z, p->level) : i;
            n++;
        }
    }
    else if( strcmp(kind, "npc") == 0 )
    {
        struct DbgSubject subject = subject_parse(TORIRSSERVER_PACK_NPC, subject_text);

        for( int i = 0; i < TORIRSSERVER_NPC_MAX; i++ )
        {
            const struct ToriRSServerNpc* npc = npc_at(srv, i);

            if( !npc || !subject_matches(&subject, npc->type, ToriRSServer_NpcCategory(npc->type)) )
                continue;
            found[n].handle = i;
            found[n].distance =
                has_ref ? tile_distance(rx, rz, rlevel, npc->x, npc->z, npc->level) : i;
            n++;
        }
    }
    else if( strcmp(kind, "obj") == 0 )
    {
        struct DbgSubject subject = subject_parse(TORIRSSERVER_PACK_OBJ, subject_text);

        for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
        {
            const struct ToriRSServerGroundObj* g = &srv->ground[i];
            const struct ToriRSServerObjInfo* info;

            if( !g->active )
                continue;
            info = ToriRSServer_ObjInfo(g->obj_id);
            if( !subject_matches(&subject, g->obj_id, info ? info->category : -1) )
                continue;
            found[n].handle = i;
            found[n].distance = has_ref ? tile_distance(rx, rz, rlevel, g->x, g->z, g->level) : i;
            n++;
        }
    }
    else if( strcmp(kind, "held") == 0 )
    {
        struct DbgSubject subject = subject_parse(TORIRSSERVER_PACK_OBJ, subject_text);

        if( !near_player )
        {
            simple_response(dbg, seq, command, 0, "held items need `near`: whose backpack");
            return;
        }
        for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        {
            const struct ToriRSServerObjInfo* info;

            if( near_player->inv[i].obj_id < 0 )
                continue;
            info = ToriRSServer_ObjInfo(near_player->inv[i].obj_id);
            if( !subject_matches(&subject, near_player->inv[i].obj_id, info ? info->category : -1) )
                continue;
            found[n].handle = i;
            found[n].distance = i;
            n++;
        }
    }
    else if( strcmp(kind, "loc") == 0 )
    {
        static int slots[TORIRSSERVER_GROUND_MAX + TORIRSSERVER_NPC_MAX];
        struct DbgSubject subject = subject_parse(TORIRSSERVER_PACK_LOC, subject_text);
        int radius = (int)arg_int(dbg, "radius", DBG_CANDIDATE_LOC_RADIUS);
        int count;

        /* The scene is the whole world's loaded squares; without somewhere to
         * look from, "every door" is thousands of rows nobody can choose
         * between. */
        if( !has_ref )
        {
            simple_response(dbg, seq, command, 0,
                            "locs need somewhere to look from: `near` a player, or x/z/level");
            return;
        }
        count = ToriRSServer_SceneLocsInRect(rx - radius, rz - radius, rx + radius, rz + radius,
                                            rlevel & 3, slots, (int)(sizeof(slots) / sizeof(slots[0])));
        for( int i = 0; i < count; i++ )
        {
            const struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slots[i]);

            if( !loc || !subject_matches(&subject, loc->loc_id, ToriRSServer_LocCategory(loc->loc_id)) )
                continue;
            found[n].handle = slots[i];
            found[n].distance = tile_distance(rx, rz, rlevel, loc->x, loc->z, loc->level);
            n++;
        }
    }
    else
    {
        simple_response(dbg, seq, command, 0, "kind is one of player, npc, loc, obj, held");
        return;
    }

    qsort(found, (size_t)n, sizeof(found[0]), candidate_cmp);
    if( n > limit )
        n = limit;

    begin_response(dbg, seq, command, 1, NULL);
    ToriRSServer_DJsonArrBegin(m, "items");
    for( int i = 0; i < n; i++ )
    {
        int h = found[i].handle;
        int d = has_ref ? found[i].distance : -1;

        ToriRSServer_DJsonObjBegin(m, NULL);
        if( strcmp(kind, "player") == 0 )
        {
            const struct ToriRSServerPlayer* p = &srv->players[h];

            snprintf(label, sizeof(label), "%s", p->display_name);
            where_detail(detail, sizeof(detail), "player", p->x, p->z, p->level, d);
            ToriRSServer_DJsonStr(m, "player", p->display_name);
        }
        else if( strcmp(kind, "npc") == 0 )
        {
            const struct ToriRSServerNpc* npc = &srv->npcs[h];
            char what[96];

            snprintf(label, sizeof(label), "%s", ToriRSServer_NpcInfo(npc->type)->name);
            snprintf(what, sizeof(what), "%s  slot %d",
                     symbol_or(TORIRSSERVER_PACK_NPC, npc->type, "npc"), h);
            where_detail(detail, sizeof(detail), what, npc->x, npc->z, npc->level, d);
            ToriRSServer_DJsonNum(m, "npc", h);
            /* Where it stands, so the editor can look for a loc or a
             * ground item around it (an ai_oploc has no player to be
             * near). */
            ToriRSServer_DJsonObjBegin(m, "at");
            ToriRSServer_DJsonNum(m, "x", npc->x);
            ToriRSServer_DJsonNum(m, "z", npc->z);
            ToriRSServer_DJsonNum(m, "level", npc->level);
            ToriRSServer_DJsonObjEnd(m);
        }
        else if( strcmp(kind, "obj") == 0 )
        {
            const struct ToriRSServerGroundObj* g = &srv->ground[h];
            const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(g->obj_id);

            snprintf(label, sizeof(label), "%s%s", info && info->name ? info->name : "obj",
                     g->count > 1 ? " (stack)" : "");
            where_detail(detail, sizeof(detail), symbol_or(TORIRSSERVER_PACK_OBJ, g->obj_id, "obj"),
                         g->x, g->z, g->level, d);
            ToriRSServer_DJsonNum(m, "obj", h);
            ToriRSServer_DJsonNum(m, "count", g->count);
        }
        else if( strcmp(kind, "held") == 0 )
        {
            const struct ToriRSServerItem* item = &near_player->inv[h];
            const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo(item->obj_id);

            snprintf(label, sizeof(label), "%s", info && info->name ? info->name : "obj");
            snprintf(detail, sizeof(detail), "%s  backpack slot %d  x%d",
                     symbol_or(TORIRSSERVER_PACK_OBJ, item->obj_id, "obj"), h, item->count);
            ToriRSServer_DJsonNum(m, "held", h);
        }
        else
        {
            const struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(h);
            const char* name = ToriRSServer_LocName(loc->loc_id);

            /* A loc with no name ("null" in its config) is still told
             * apart by its symbol: castlewall, not "(unnamed loc)". */
            if( !name || name[0] == '\0' || strcmp(name, "null") == 0 )
                name = symbol_or(TORIRSSERVER_PACK_LOC, loc->loc_id, "loc");
            snprintf(label, sizeof(label), "%s", name);
            where_detail(detail, sizeof(detail), symbol_or(TORIRSSERVER_PACK_LOC, loc->loc_id, "loc"),
                         loc->x, loc->z, loc->level, d);
            ToriRSServer_DJsonObjBegin(m, "loc");
            ToriRSServer_DJsonNum(m, "x", loc->x);
            ToriRSServer_DJsonNum(m, "z", loc->z);
            ToriRSServer_DJsonNum(m, "level", loc->level);
            ToriRSServer_DJsonNum(m, "id", loc->loc_id);
            ToriRSServer_DJsonObjEnd(m);
        }
        ToriRSServer_DJsonStr(m, "label", label);
        ToriRSServer_DJsonStr(m, "detail", detail);
        ToriRSServer_DJsonObjEnd(m);
    }
    ToriRSServer_DJsonArrEnd(m);
    end_response(dbg);
}

/* The pack a script argument's type names its values in, or -1 for a type
 * whose values are plain numbers (int, and anything this does not know). */
static int
arg_type_pack(const char* type)
{
    static const struct
    {
        const char* type;
        enum ToriRSServerPackKind kind;
    } k_types[] = {
        { "npc", TORIRSSERVER_PACK_NPC },       { "obj", TORIRSSERVER_PACK_OBJ },
        { "namedobj", TORIRSSERVER_PACK_OBJ },  { "loc", TORIRSSERVER_PACK_LOC },
        { "seq", TORIRSSERVER_PACK_SEQ },       { "spotanim", TORIRSSERVER_PACK_SPOTANIM },
        { "inv", TORIRSSERVER_PACK_INV },       { "varp", TORIRSSERVER_PACK_VARP },
        { "stat", TORIRSSERVER_PACK_STAT },     { "param", TORIRSSERVER_PACK_PARAM },
        { "interface", TORIRSSERVER_PACK_INTERFACE },
        { "component", TORIRSSERVER_PACK_COMPONENT },
        { "enum", TORIRSSERVER_PACK_ENUM },     { "struct", TORIRSSERVER_PACK_STRUCT },
        { "dbrow", TORIRSSERVER_PACK_DBROW },   { "dbtable", TORIRSSERVER_PACK_DBTABLE },
        { "category", TORIRSSERVER_PACK_CATEGORY },
        { "synth", TORIRSSERVER_PACK_SYNTH },   { "hitsplat", TORIRSSERVER_PACK_HITSPLAT },
        { "idkit", TORIRSSERVER_PACK_IDK },
    };

    for( size_t i = 0; i < sizeof(k_types) / sizeof(k_types[0]); i++ )
        if( strcmp(type, k_types[i].type) == 0 )
            return (int)k_types[i].kind;
    return -1;
}

/* A whole decimal integer, nothing after it. */
static int
parse_whole_int(
    const char* text,
    int32_t* out)
{
    char* end;
    long value;

    errno = 0;
    value = strtol(text, &end, 10);
    if( end == text || *end != '\0' || errno != 0 )
        return 0;
    *out = (int32_t)value;
    return 1;
}

/*
 * One int-stack argument as the editor typed it, read by the type the
 * script's header gives it: a number always works; `true`/`false` for a
 * boolean; `x z [level]`, `x,z,level` or `0_50_50_10_10` for a coord; a
 * symbol name (`hans`, `bones`) for a config type; `null` for none.
 */
static int
arg_value(
    const char* type,
    const char* text,
    int32_t* out,
    char* why,
    size_t why_size)
{
    int pack;

    if( strcmp(text, "null") == 0 )
    {
        *out = -1;
        return 1;
    }
    if( strcmp(type, "boolean") == 0 )
    {
        if( strcmp(text, "true") == 0 || strcmp(text, "1") == 0 )
            *out = 1;
        else if( strcmp(text, "false") == 0 || strcmp(text, "0") == 0 )
            *out = 0;
        else
        {
            snprintf(why, why_size, "a boolean is true or false, not \"%s\"", text);
            return 0;
        }
        return 1;
    }
    if( strcmp(type, "coord") == 0 )
    {
        int level = 0;
        int mx;
        int mz;
        int lx;
        int lz;
        int x;
        int z;

        if( sscanf(text, "%d_%d_%d_%d_%d", &level, &mx, &mz, &lx, &lz) == 5 && strchr(text, '_') )
        {
            *out = ToriRSServer_CoordPack(level, mx * 64 + lx, mz * 64 + lz);
            return 1;
        }
        level = 0;
        if( sscanf(text, "%d%*[ ,]%d%*[ ,]%d", &x, &z, &level) >= 2 )
        {
            *out = ToriRSServer_CoordPack(level, x, z);
            return 1;
        }
        if( parse_whole_int(text, out) )
            return 1;
        snprintf(why, why_size, "a coord is \"x z level\" or 0_50_50_10_10, not \"%s\"", text);
        return 0;
    }
    if( parse_whole_int(text, out) )
        return 1;
    pack = arg_type_pack(type);
    if( pack >= 0 )
    {
        *out = ToriRSServer_ContentSymbol((enum ToriRSServerPackKind)pack, text);
        if( *out >= 0 )
            return 1;
        snprintf(why, why_size, "no %s named \"%s\"", type, text);
        return 0;
    }
    snprintf(why, why_size, "%s argument \"%s\" is not a number", type, text);
    return 0;
}

static const char*
run_outcome_name(enum ToriRSServerDebugRunOutcome outcome)
{
    if( outcome == TORIRSSERVER_DEBUG_RUN_FINISHED )
        return "finished";
    if( outcome == TORIRSSERVER_DEBUG_RUN_WAITING )
        return "waiting";
    if( outcome == TORIRSSERVER_DEBUG_RUN_HELD )
        return "held";
    if( outcome == TORIRSSERVER_DEBUG_RUN_ABORTED )
        return "aborted";
    if( outcome == TORIRSSERVER_DEBUG_RUN_DROPPED )
        return "dropped";
    return "refused";
}

/*
 * `torirs/runTrigger`: start a script for the debugger. `script` is
 * `[opnpc1,hans]` (brackets optional); every subject is optional:
 * `player` and `player2` (names), `npc` (slot), `loc` ({x,z,level,id}),
 * `obj` (ground slot), `held` (a backpack slot of `player`, which becomes
 * last_slot/last_item), `useHeld` (the slot of the item used on the target,
 * which becomes last_useslot/last_useitem), `args` ([{type, value}] in the
 * header's order).
 * `stopOnEntry` (Debug) halts before the first line; `noStop` (Run) lets no
 * breakpoint hold it. The response's body says what happened: `outcome` is
 * finished, waiting, held, aborted or dropped, and `why` says why it was
 * dropped. Started as a player, it first closes that player's open dialogue,
 * as their click would; a player in a p_delay or held by the debugger is
 * refused.
 */
static void
handle_run_trigger(
    struct ToriRSServerDebug* dbg,
    int64_t seq,
    const char* command)
{
    static char str_store[DBG_RUN_ARGS_MAX][256];
    struct ToriRSServer* srv = dbg->srv;
    struct ToriRSServerDebugStart start;
    const char* strs[DBG_RUN_ARGS_MAX];
    int32_t ints[DBG_RUN_ARGS_MAX];
    char script[128];
    char who[64];
    char why[256];
    int args_node;
    int held = (int)arg_int(dbg, "held", -1);
    int use_held = (int)arg_int(dbg, "useHeld", -1);
    int ground = (int)arg_int(dbg, "obj", -1);
    enum ToriRSServerDebugRunOutcome outcome;

    memset(&start, 0, sizeof(start));
    start.npc_slot = (int)arg_int(dbg, "npc", -1);
    script[0] = '\0';
    ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "script"), script, sizeof(script));
    /* `opnpc1,hans` means `[opnpc1,hans]`: scripts are named bracketed. */
    if( script[0] && script[0] != '[' )
    {
        char bare[sizeof(script)];

        snprintf(bare, sizeof(bare), "%s", script);
        snprintf(script, sizeof(script), "[%.*s]", (int)sizeof(script) - 3, bare);
    }
    if( !script[0] )
    {
        simple_response(dbg, seq, command, 0, "give the script to run, e.g. [proc,my_proc]");
        return;
    }
    start.name = script;
    if( ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "player"), who, sizeof(who)) && who[0] )
    {
        start.player = player_named(srv, who);
        if( !start.player )
        {
            simple_response(dbg, seq, command, 0, "no player by that name is logged in");
            return;
        }
    }
    if( ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "player2"), who, sizeof(who)) && who[0] )
    {
        start.player2 = player_named(srv, who);
        if( !start.player2 )
        {
            simple_response(dbg, seq, command, 0, "no player by the second name is logged in");
            return;
        }
    }
    if( start.npc_slot >= 0 && !npc_at(srv, start.npc_slot) )
    {
        simple_response(dbg, seq, command, 0, "no npc in that slot");
        return;
    }
    if( arg_node(dbg, "loc") >= 0 )
    {
        int lx = (int)arg_int(dbg, "loc.x", -1);
        int lz = (int)arg_int(dbg, "loc.z", -1);
        int llevel = (int)arg_int(dbg, "loc.level", 0);
        int lid = (int)arg_int(dbg, "loc.id", -1);
        int slot = lx >= 0 && lz >= 0 ? ToriRSServer_SceneFindLocId(lx, lz, llevel, lid) : -1;
        const struct ToriRSServerSceneLoc* loc = slot >= 0 ? ToriRSServer_SceneLoc(slot) : NULL;

        if( !loc || !loc->active )
        {
            simple_response(dbg, seq, command, 0, "that loc is no longer there");
            return;
        }
        start.loc_handle = ToriRSServer_ScriptZoneLocHandle(loc->x, loc->z, loc->level, loc->shape);
    }
    if( ground >= 0 )
    {
        if( ground >= TORIRSSERVER_GROUND_MAX || !srv->ground[ground].active )
        {
            simple_response(dbg, seq, command, 0, "that ground item is no longer there");
            return;
        }
        start.obj_handle = ToriRSServer_WorldObjHandle(srv, ground);
    }
    if( held >= 0 )
    {
        if( !start.player || held >= TORIRSSERVER_INV_SLOTS || start.player->inv[held].obj_id < 0 )
        {
            simple_response(dbg, seq, command, 0, "that backpack slot is empty (or no player was given)");
            return;
        }
        start.player->last_slot = held;
        start.player->last_item = start.player->inv[held].obj_id;
    }
    /* The item used ON something: what a use-on trigger (oplocu, opnpcu,
     * opobju, opplayeru, opheldu) reads, as the engine's use-on sets it. */
    if( use_held >= 0 )
    {
        if( !start.player || use_held >= TORIRSSERVER_INV_SLOTS || start.player->inv[use_held].obj_id < 0 )
        {
            simple_response(dbg, seq, command, 0, "the backpack slot to use is empty (or no player was given)");
            return;
        }
        start.player->last_useslot = use_held;
        start.player->last_useitem = start.player->inv[use_held].obj_id;
    }

    args_node = arg_node(dbg, "args");
    if( args_node >= 0 )
    {
        int count = ToriRSServer_DJsonLength(&dbg->doc, args_node);

        if( count > DBG_RUN_ARGS_MAX )
        {
            simple_response(dbg, seq, command, 0, "too many arguments");
            return;
        }
        for( int i = 0; i < count; i++ )
        {
            int node = ToriRSServer_DJsonAt(&dbg->doc, args_node, i);
            char type[32] = "int";
            char value[256] = "";

            ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, node, "type"), type,
                                     sizeof(type));
            ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, node, "value"), value,
                                     sizeof(value));
            if( strcmp(type, "string") == 0 )
            {
                snprintf(str_store[start.strc], sizeof(str_store[0]), "%s", value);
                strs[start.strc] = str_store[start.strc];
                start.strc++;
                continue;
            }
            if( !arg_value(type, value, &ints[start.intc], why, sizeof(why)) )
            {
                simple_response(dbg, seq, command, 0, why);
                return;
            }
            start.intc++;
        }
    }
    start.ints = ints;
    start.strs = strs;
    start.stop_on_entry = ToriRSServer_DJsonBool(&dbg->doc, arg_node(dbg, "stopOnEntry"), 1);
    start.run_only = ToriRSServer_DJsonBool(&dbg->doc, arg_node(dbg, "noStop"), 0);

    dbg->halt.driving++;
    outcome = ToriRSServer_ScriptsDebugStart(srv, &start, why, sizeof(why));
    dbg->halt.driving--;
    if( outcome == TORIRSSERVER_DEBUG_RUN_REFUSED )
    {
        simple_response(dbg, seq, command, 0, why);
        return;
    }
    if( why[0] )
        console(dbg, "%s: %s: %s", script, run_outcome_name(outcome), why);
    else
        console(dbg, "%s: %s", script, run_outcome_name(outcome));
    begin_response(dbg, seq, command, 1, NULL);
    ToriRSServer_DJsonStr(&dbg->msg, "outcome", run_outcome_name(outcome));
    if( why[0] )
        ToriRSServer_DJsonStr(&dbg->msg, "why", why);
    end_response(dbg);
}

static void
handle_custom(
    struct ToriRSServerDebug* dbg,
    int64_t seq,
    const char* command)
{
    struct ToriRSServer* srv = dbg->srv;
    int x = (int)arg_int(dbg, "x", -1);
    int z = (int)arg_int(dbg, "z", -1);
    int level = (int)arg_int(dbg, "level", 0);
    char where[64];

    /* `player: "name"` stands in for x/z/level: the zone they stand in. */
    if( strcmp(command, "torirs/runTrigger") != 0 &&
        ToriRSServer_DJsonString(&dbg->doc, arg_node(dbg, "player"), where, sizeof(where)) &&
        where[0] )
    {
        struct ToriRSServerPlayer* at = player_named(srv, where);

        if( !at )
        {
            simple_response(dbg, seq, command, 0, "no player by that name is logged in");
            return;
        }
        x = at->x;
        z = at->z;
        level = at->level;
    }

    if( strcmp(command, "torirs/pauseZone") == 0 )
    {
        int id = x >= 0 && z >= 0 ? pause_zone(dbg, x, z, level & 3) : 0;

        if( !id )
        {
            simple_response(dbg, seq, command, 0, "give x, z and level of a tile in the zone");
            return;
        }
        begin_response(dbg, seq, command, 1, NULL);
        ToriRSServer_DJsonNum(&dbg->msg, "threadId", id);
        end_response(dbg);
        return;
    }
    if( strcmp(command, "torirs/resumeZone") == 0 )
    {
        int zone = ToriRSServer_ZoneIndex(x, z, level & 3);

        for( int i = 0; i < DBG_THREADS_MAX; i++ )
            if( dbg->threads[i].kind == DBG_THREAD_ZONE && dbg->threads[i].area == zone )
            {
                thread_free(dbg, i, "exited");
                simple_response(dbg, seq, command, 1, NULL);
                return;
            }
        simple_response(dbg, seq, command, 0, "that zone is not paused by hand");
        return;
    }
    if( strcmp(command, "torirs/pauseInstance") == 0 )
    {
        int handle = x >= 0 && z >= 0 ? ToriRSServer_MapInstanceFind(x, z) : 0;
        int id = handle > 0 ? pause_instance(dbg, handle) : 0;

        if( !id )
        {
            simple_response(dbg, seq, command, 0, "that tile is not in a map instance");
            return;
        }
        begin_response(dbg, seq, command, 1, NULL);
        ToriRSServer_DJsonNum(&dbg->msg, "threadId", id);
        end_response(dbg);
        return;
    }
    if( strcmp(command, "torirs/pauseWorld") == 0 )
    {
        simple_response(dbg, seq, command, 1, NULL);
        pause_world(dbg);
        return;
    }
    if( strcmp(command, "torirs/runTrigger") == 0 )
    {
        handle_run_trigger(dbg, seq, command);
        return;
    }
    if( strcmp(command, "torirs/candidates") == 0 )
    {
        handle_candidates(dbg, seq, command);
        return;
    }
    simple_response(dbg, seq, command, 0, "unknown request");
}

static void
handle_message(
    struct ToriRSServerDebug* dbg,
    const char* body,
    size_t len)
{
    char command[64];
    int64_t seq;

    if( !ToriRSServer_DJsonParse(&dbg->doc, body, len) )
    {
        console(dbg, "a message that is not JSON; ignored");
        return;
    }
    seq = ToriRSServer_DJsonInt(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, 0, "seq"), 0);
    if( !ToriRSServer_DJsonString(&dbg->doc, ToriRSServer_DJsonGet(&dbg->doc, 0, "command"), command,
                                  sizeof(command)) )
        return;

    if( dbg->token[0] && !dbg->clients[dbg->cur].authorised && strcmp(command, "initialize") != 0 &&
        strcmp(command, "attach") != 0 && strcmp(command, "launch") != 0 &&
        strcmp(command, "disconnect") != 0 )
    {
        simple_response(dbg, seq, command, 0, "attach with the server's token first");
        return;
    }
    if( strcmp(command, "initialize") == 0 )
        handle_initialize(dbg, seq);
    else if( strcmp(command, "attach") == 0 || strcmp(command, "launch") == 0 )
        handle_attach(dbg, seq, command);
    else if( strcmp(command, "configurationDone") == 0 )
        handle_configuration_done(dbg, seq);
    else if( strcmp(command, "setBreakpoints") == 0 )
        handle_set_breakpoints(dbg, seq);
    else if( strcmp(command, "setFunctionBreakpoints") == 0 )
        handle_set_function_breakpoints(dbg, seq);
    else if( strcmp(command, "setExceptionBreakpoints") == 0 )
        handle_set_exception_breakpoints(dbg, seq);
    else if( strcmp(command, "exceptionInfo") == 0 )
        handle_exception_info(dbg, seq);
    else if( strcmp(command, "threads") == 0 )
        handle_threads(dbg, seq);
    else if( strcmp(command, "stackTrace") == 0 )
        handle_stack_trace(dbg, seq);
    else if( strcmp(command, "scopes") == 0 )
        handle_scopes(dbg, seq);
    else if( strcmp(command, "variables") == 0 )
        handle_variables(dbg, seq);
    else if( strcmp(command, "evaluate") == 0 )
        handle_evaluate(dbg, seq);
    else if( strcmp(command, "setVariable") == 0 )
        handle_set_variable(dbg, seq);
    else if( strcmp(command, "continue") == 0 )
        handle_run(dbg, seq, command, SSVM_STEP_NONE);
    else if( strcmp(command, "next") == 0 )
        handle_run(dbg, seq, command, SSVM_STEP_OVER);
    else if( strcmp(command, "stepIn") == 0 )
        handle_run(dbg, seq, command, SSVM_STEP_IN);
    else if( strcmp(command, "stepOut") == 0 )
        handle_run(dbg, seq, command, SSVM_STEP_OUT);
    else if( strcmp(command, "pause") == 0 )
        handle_pause(dbg, seq);
    else if( strcmp(command, "disconnect") == 0 )
    {
        simple_response(dbg, seq, command, 1, NULL);
        client_leave(dbg, dbg->cur, "disconnected");
    }
    else if( strncmp(command, "torirs/", 7) == 0 )
        handle_custom(dbg, seq, command);
    else
        simple_response(dbg, seq, command, 0, "not supported by the ToriRS debugger");
}

/* ------------------------------------------------------------------ */
/* Framing                                                             */
/* ------------------------------------------------------------------ */

/**
 * Client `c` leaves (a `disconnect`, or its link dropped). Its own
 * breakpoints, function breakpoints and exception filter go, and the rest
 * are armed again without them. Held scripts run on only when it was the
 * last attached client: while another debugger is attached, every thread
 * stays as it is -- one that this client's breakpoint stopped included --
 * and any client may continue it. The in-game breaks are the game's, and
 * stay. Calling it again for the same client (a disconnect, then the
 * close) changes nothing more.
 */
static void
client_leave(
    struct ToriRSServerDebug* dbg,
    int c,
    const char* why)
{
    struct DbgClient* client = &dbg->clients[c];
    int was_attached = client->attached;

    for( int s = 0; s < client->source_count; s++ )
        for( int k = 0; k < client->sources[s].count; k++ )
            line_extra_drop(dbg, client->sources[s].ids[k]);
    client->source_count = 0;
    client->function_bp_count = 0;
    client->break_on_error = 0;
    client->attached = 0;
    table_current(dbg);
    bind_all(dbg);
    rearm(dbg);
    if( !was_attached )
        return;
    if( attached_count(dbg) == 0 )
    {
        fprintf(stderr, "torirsserver: debug client %d %s, the last one; letting every held script go\n",
                c, why);
        /* Its own pauses go with it; the game's Debug- pauses stay. */
        continue_all_but(dbg, 1);
        return;
    }
    fprintf(stderr, "torirsserver: debug client %d %s; %d still attached, held scripts stay held\n", c,
            why, attached_count(dbg));
    console(dbg, "a debugger %s; its breakpoints are gone, held threads stay held", why);
}

/** The link is over: the client leaves (client_leave), and its place is
 *  free for the next connection. */
static void
client_drop(
    struct ToriRSServerDebug* dbg,
    int c,
    const char* why)
{
    struct DbgClient* client = &dbg->clients[c];

    client_leave(dbg, c, why);
    /* A repack it asked for still runs in the editor; its answer finds
     * nobody waiting and is dropped (ToriRSServer_DebugRepackDone). */
    dbg->repack[c].request = 0;
    sock_close(client->fd);
    client->fd = -1;
    client->inlen = 0;
    client->outlen = 0;
    client->authorised = 0;
    client->drop_after_send = 0;
    client->local_root[0] = '\0';
    client->remote_root[0] = '\0';
}

/** Take every complete `Content-Length` message off client `c`'s input. */
static void
drain_input(
    struct ToriRSServerDebug* dbg,
    int c)
{
    struct DbgClient* client = &dbg->clients[c];

    for( ;; )
    {
        char* end;
        char* cl;
        size_t header_len;
        long body_len;

        if( client->inlen == 0 )
            return;
        end = NULL;
        for( size_t i = 0; i + 3 < client->inlen; i++ )
            if( memcmp(client->inbuf + i, "\r\n\r\n", 4) == 0 )
            {
                end = client->inbuf + i;
                break;
            }
        if( !end )
            return;
        header_len = (size_t)(end - client->inbuf) + 4;
        *end = '\0';
        cl = strstr(client->inbuf, "Content-Length:");
        body_len = cl ? strtol(cl + 15, NULL, 10) : -1;
        *end = '\r';
        if( body_len < 0 || body_len > DBG_INBUF_MAX )
        {
            console_to(dbg, c, "a message with no usable Content-Length; dropping the link");
            client_drop(dbg, c, "sent a frame with no usable Content-Length");
            return;
        }
        if( client->inlen < header_len + (size_t)body_len )
            return;
        dbg->cur = c;
        handle_message(dbg, client->inbuf + header_len, (size_t)body_len);
        memmove(client->inbuf, client->inbuf + header_len + body_len,
                client->inlen - header_len - (size_t)body_len);
        client->inlen -= header_len + (size_t)body_len;
        if( client->fd < 0 )
            return;
    }
}

/* ------------------------------------------------------------------ */
/* The game's "Debug-" menu rows (docs/SCRIPT_DEBUGGER.md §6)          */
/* ------------------------------------------------------------------ */

void
ToriRSServer_DebugGameRequest(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len)
{
    struct ToriRSServerDebug* dbg;
    struct DbgGameReq* req;

    assert(srv);
    assert(player);
    assert(payload);
    assert(len == TORIRS_CONTROL_DEBUG_REQ_BYTES);
    (void)len;
    if( !ToriRSServer_PlayerMayCheat(srv, player) )
    {
        ToriRSServer_SendMessage(player, "Only an admin may use the script debugger.");
        return;
    }
    dbg = srv->debug;
    if( !dbg )
    {
        ToriRSServer_SendMessage(player, "No script debugger is running here: start the server "
                                         "with --debug-port.");
        return;
    }
    if( dbg->game_req_count >= DBG_GAME_REQS_MAX )
        return; /* a client clicking faster than the pump runs; the next lands */
    req = &dbg->game_reqs[dbg->game_req_count++];
    req->pid = player->pid;
    req->name37 = player->name37;
    req->action = (int)torirs_control_get_u32(payload);
    req->a = (int)torirs_control_get_u32(payload + 4);
    req->b = (int)torirs_control_get_u32(payload + 8);
    req->c = (int)torirs_control_get_u32(payload + 12);
    /* The client names npcs and players as the wire does: an npc by the
     * index this player's npc info gave it, a player by its player-info
     * index. Translated now, while this player's slot map is the one the
     * click was made against; -1 (no such npc or player) reads as gone. */
    if( req->action == TORIRS_CONTROL_DEBUG_BREAK_NPC || req->action == TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE )
        req->a = ToriRSServer_SlotMapWorld(player, req->a);
    else if( req->action == TORIRS_CONTROL_DEBUG_BREAK_PLAYER ||
             req->action == TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE )
        req->a = ToriRSServer_WirePlayerPid(req->a);
}

/* Say it in the game and in VS Code's Debug Console. */
static void
game_say(
    struct ToriRSServerDebug* dbg,
    struct ToriRSServerPlayer* player,
    const char* fmt,
    ...)
{
    char text[160];
    va_list args;

    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    ToriRSServer_SendMessage(player, text);
    console(dbg, "in game, %s: %s", player->display_name, text);
}

/* Toggle one in-game break. 1 when it is now armed. */
static int
game_break_toggle(
    struct ToriRSServerDebug* dbg,
    const struct DbgScope* scope,
    const char* label)
{
    for( int i = 0; i < dbg->game_bp_count; i++ )
        if( memcmp(&dbg->game_bps[i].scope, scope, sizeof(*scope)) == 0 )
        {
            dbg->game_bps[i] = dbg->game_bps[--dbg->game_bp_count];
            rearm(dbg);
            return 0;
        }
    if( dbg->game_bp_count >= DBG_GAME_BPS_MAX )
        return -1;
    dbg->game_bps[dbg->game_bp_count].scope = *scope;
    snprintf(dbg->game_bps[dbg->game_bp_count].label, sizeof(dbg->game_bps[0].label), "%s", label);
    dbg->game_bp_count++;
    rearm(dbg);
    return 1;
}

/* Everything stopped on one tile runs again: its zone pause, the instance and
 * world pauses over it, and every script held there. Returns what it let go. */
static int
resume_at(
    struct ToriRSServerDebug* dbg,
    int x,
    int z,
    int level)
{
    int zone = ToriRSServer_ZoneIndex(x, z, level);
    int handle = ToriRSServer_MapInstanceFind(x, z);
    int released = 0;

    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        struct DbgThread* t = &dbg->threads[i];

        if( (t->kind == DBG_THREAD_ZONE && t->area == zone) ||
            (t->kind == DBG_THREAD_INSTANCE && handle > 0 && t->area == handle) ||
            t->kind == DBG_THREAD_WORLD )
        {
            thread_free(dbg, i, "exited");
            released++;
        }
    }
    /* Scripts last, oldest first, each once: one that stops again (another
     * breakpoint on its way) stays stopped. */
    for( ;; )
    {
        int pick = -1;

        for( int i = 0; i < DBG_THREADS_MAX; i++ )
        {
            struct DbgThread* t = &dbg->threads[i];
            int here = 0;

            if( t->kind != DBG_THREAD_SCRIPT || t->state->execution != SSVM_DEBUG_HALTED )
                continue;
            for( int k = 0; k < t->zone_count; k++ )
                here |= t->zones[k] == zone;
            if( here && (pick < 0 || t->id < dbg->threads[pick].id) )
                pick = i;
        }
        if( pick < 0 )
            break;
        {
            uint32_t id = dbg->threads[pick].id;

            run_thread(dbg, pick, SSVM_STEP_NONE);
            released++;
            if( thread_slot_by_id(dbg, id) >= 0 )
                break;
        }
    }
    return released;
}

static void
game_apply(
    struct ToriRSServerDebug* dbg,
    struct ToriRSServerPlayer* player,
    const struct DbgGameReq* req)
{
    struct ToriRSServer* srv = dbg->srv;
    int level = player->level & 3;
    struct DbgScope scope;
    char label[96];
    int armed;

    scope_clear(&scope);
    scope.any_clause = 1;
    if( req->action == TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE || req->action == TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE )
    {
        const struct ToriRSServerNpc* n =
            req->action == TORIRS_CONTROL_DEBUG_PAUSE_NPC_ZONE ? npc_at(srv, req->a) : NULL;
        const struct ToriRSServerPlayer* p =
            req->action == TORIRS_CONTROL_DEBUG_PAUSE_PLAYER_ZONE ? player_at(srv, req->a) : NULL;

        if( !n && !p )
        {
            game_say(dbg, player, "Debug: they are gone.");
            return;
        }
        pause_from_game(dbg, pause_zone(dbg, n ? n->x : p->x, n ? n->z : p->z, (n ? n->level : p->level) & 3));
        game_say(dbg, player, "Debug: the zone at %d,%d is paused.", n ? n->x : p->x, n ? n->z : p->z);
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_PAUSE_ZONE )
    {
        int id = pause_zone(dbg, req->a, req->b, level);

        pause_from_game(dbg, id);
        if( id )
            game_say(dbg, player, "Debug: the zone at %d,%d is paused.", req->a, req->b);
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_RESUME_AT )
    {
        int released = resume_at(dbg, req->a, req->b, level);

        if( released )
            game_say(dbg, player, "Debug: %d pause(s) and script(s) at %d,%d let go.", released, req->a,
                     req->b);
        else
            game_say(dbg, player, "Debug: nothing the debugger stopped is at %d,%d.", req->a, req->b);
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_PAUSE_INSTANCE )
    {
        int handle = ToriRSServer_MapInstanceFind(req->a, req->b);

        if( handle <= 0 )
            game_say(dbg, player, "Debug: %d,%d is not in a map instance.", req->a, req->b);
        else
        {
            int id = pause_instance(dbg, handle);

            pause_from_game(dbg, id);
            if( id )
                game_say(dbg, player, "Debug: the instance at %d,%d is paused.", req->a, req->b);
        }
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_PAUSE_WORLD )
    {
        pause_from_game(dbg, pause_world(dbg));
        game_say(dbg, player, "Debug: the world is paused.");
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_RESUME_WORLD )
    {
        int slot = thread_slot_by_id(dbg, DBG_THREAD_WORLD_ID);

        if( slot >= 0 )
            thread_free(dbg, slot, "exited");
        game_say(dbg, player, "Debug: the world runs.");
        return;
    }
    if( req->action == TORIRS_CONTROL_DEBUG_BREAK_NPC )
    {
        const struct ToriRSServerNpc* n = npc_at(srv, req->a);

        if( !n )
            return;
        scope.npc_slot = req->a;
        snprintf(label, sizeof(label), "npc #%d (type %d)", req->a, n->type);
    }
    else if( req->action == TORIRS_CONTROL_DEBUG_BREAK_PLAYER )
    {
        const struct ToriRSServerPlayer* p = player_at(srv, req->a);

        if( !p )
            return;
        snprintf(scope.player, sizeof(scope.player), "%s", p->display_name);
        snprintf(label, sizeof(label), "player %s", p->display_name);
    }
    else if( req->action == TORIRS_CONTROL_DEBUG_BREAK_LOC )
    {
        scope.loc_x = req->a;
        scope.loc_z = req->b;
        scope.loc_level = level;
        scope.loc_type = req->c;
        snprintf(label, sizeof(label), "loc %d at %d,%d,%d", req->c, req->a, req->b, level);
    }
    else
    {
        game_say(dbg, player, "Debug: request %d is not one this server knows.", req->action);
        return;
    }
    armed = game_break_toggle(dbg, &scope, label);
    if( armed < 0 )
        game_say(dbg, player, "Debug: %d in-game breaks are set already; clear one first.", DBG_GAME_BPS_MAX);
    else
        game_say(dbg, player, armed ? "Debug: the next script for %s stops." : "Debug: %s no longer stops.",
                 label);
}

/* What a staff client is told is halted around it (TORIRS_CONTROL_DEBUG_STATE):
 * the zones in a 13 x 13 view on every level. */
static void
game_state_send(
    struct ToriRSServerDebug* dbg,
    struct ToriRSServerPlayer* player,
    int force)
{
    uint8_t payload[8 + 4 * TORIRS_CONTROL_DEBUG_ZONES_MAX];
    uint32_t flags = TORIRS_CONTROL_DEBUG_AVAILABLE;
    uint32_t n = 0;
    uint32_t sig = 2166136261u;

    if( dbg->halt.world_holds > 0 )
        flags |= TORIRS_CONTROL_DEBUG_WORLD_HALTED;
    if( ToriRSServer_DebugClientConnected(dbg->srv) )
        flags |= TORIRS_CONTROL_DEBUG_ATTACHED;
    /* The world pause halts every zone: the flag says it once. */
    if( dbg->halt.any && !(flags & TORIRS_CONTROL_DEBUG_WORLD_HALTED) )
        for( int level = 0; level < 4; level++ )
            for( int dz = -6; dz <= 6; dz++ )
                for( int dx = -6; dx <= 6; dx++ )
                {
                    int x = ((player->x >> 3) + dx) << 3;
                    int z = ((player->z >> 3) + dz) << 3;

                    if( x < 0 || z < 0 || !ToriRSServer_DebugHaltIs(&dbg->halt, x, z, level) )
                        continue;
                    torirs_control_put_u32(payload + 8 + 4 * n, torirs_control_debug_zone_pack(x, z, level));
                    n++;
                }
    torirs_control_put_u32(payload, flags);
    torirs_control_put_u32(payload + 4, n);
    for( uint32_t i = 0; i < 8 + 4 * n; i++ )
        sig = (sig ^ payload[i]) * 16777619u;
    if( !force && dbg->state_sig[player->pid] == sig && dbg->state_name37[player->pid] == player->name37 )
        return;
    dbg->state_sig[player->pid] = sig;
    dbg->state_name37[player->pid] = player->name37;
    ToriRSServer_SendControl(player, TORIRS_CONTROL_DEBUG_STATE, payload, (int)(8 + 4 * n));
}

void
ToriRSServer_DebugPlayerConnected(
    struct ToriRSServer* srv,
    int pid)
{
    struct ToriRSServerDebug* dbg;

    assert(srv);
    assert(srv->debug);
    assert(pid >= 0);
    assert(pid < TORIRSSERVER_PLAYER_MAX);
    dbg = srv->debug;
    /* No name37 is 0, so the next pump's comparison fails and it sends. */
    dbg->state_name37[pid] = 0;
    dbg->state_sig[pid] = 0;
    dbg->state_dirty = 1;
}

/* The game's half of the pump: requests first, then what changed is told. */
static void
game_pump(struct ToriRSServerDebug* dbg)
{
    struct ToriRSServer* srv = dbg->srv;
    int count = dbg->game_req_count;

    dbg->game_req_count = 0;
    for( int i = 0; i < count; i++ )
    {
        struct DbgGameReq req = dbg->game_reqs[i];
        struct ToriRSServerPlayer* player = player_at(srv, req.pid);

        if( !player || player->name37 != req.name37 )
            continue;
        game_apply(dbg, player, &req);
        dbg->state_dirty = 1;
    }
    /* Once a tick unless something here changed: a held thread, a pause or a
     * step moves the halted set between ticks. */
    if( dbg->state_tick == srv->tick && !dbg->state_dirty )
        return;
    dbg->state_tick = srv->tick;
    dbg->state_dirty = 0;
    for( int pid = 0; pid < TORIRSSERVER_PLAYER_MAX; pid++ )
    {
        struct ToriRSServerPlayer* p = &srv->players[pid];

        if( p->active && ToriRSServer_PlayerMayCheat(srv, p) )
            game_state_send(dbg, p, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

int
ToriRSServer_DebugOpen(
    struct ToriRSServer* srv,
    int port,
    const char* token)
{
    struct ToriRSServerDebug* dbg;
    struct sockaddr_in addr;
    int reuse = 1;
    int fd;

    assert(srv);
    assert(srv->script_env);
    assert(!srv->debug);
    assert(port > 0 && port < 65536);

    fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if( fd < 0 )
    {
        perror("torirsserver: debug listener: socket");
        return 0;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    /* Loopback only, always: a debugger can rewrite any player's state. Reach
     * a remote server through an SSH tunnel (docs/SCRIPT_DEBUGGER.md §5). */
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if( bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(fd, DBG_CLIENTS_MAX) < 0 )
    {
        fprintf(stderr, "torirsserver: debug listener on 127.0.0.1:%d: %s\n", port, sock_error());
        sock_close(fd);
        return 0;
    }
    set_nonblocking(fd);

    dbg = (struct ToriRSServerDebug*)ToriMem_Calloc(ToriMem_ServerNet(), 1, sizeof(*dbg));
    assert(dbg);
    dbg->srv = srv;
    dbg->listen_fd = fd;
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        dbg->clients[c].fd = -1;
    if( token && token[0] )
    {
        assert(strlen(token) < sizeof(dbg->token));
        snprintf(dbg->token, sizeof(dbg->token), "%s", token);
    }
    dbg->next_script_id = DBG_FIRST_SCRIPT_ID;
    dbg->next_pause_id = 2;
    dbg->tables_checked_tick = -1;
    ToriRSServer_DJsonOutInit(&dbg->msg);
    SSVM_DebugInit(&dbg->vm);
    dbg->vm.host_should_halt = host_should_halt;
    dbg->vm.host_accept_breakpoint = host_accept_breakpoint;
    dbg->vm.host_user = dbg;
    dbg->vm.host_released = on_state_released;
    ToriRSServer_DebugHaltInit(&dbg->halt, ToriRSServer_MapInstanceFind);

    srv->debug = dbg;
    srv->debug_halt = &dbg->halt;
    ToriRSServer_DebugHaltSetActive(&dbg->halt);
    srv->script_env->debug = &dbg->vm;
    /* The table running now is generation 1 unless its pack names one. */
    table_current(dbg);
    fprintf(stderr, "torirsserver: script debugger (DAP) on 127.0.0.1:%d%s, up to %d clients\n", port,
            dbg->token[0] ? ", token required" : "", DBG_CLIENTS_MAX);
    return 1;
}

/* A new connection into a free place, while there is one. */
static void
clients_accept(struct ToriRSServerDebug* dbg)
{
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        struct DbgClient* client = &dbg->clients[c];
        int one = 1;
        int fd;

        if( client->fd >= 0 )
            continue;
        fd = (int)accept(dbg->listen_fd, NULL, NULL);
        if( fd < 0 )
            return;
        set_nonblocking(fd);
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one));
        if( !client->inbuf )
        {
            client->inbuf = (char*)ToriMem_Alloc(ToriMem_ServerNet(), DBG_INBUF_MAX + 4096);
            assert(client->inbuf);
        }
        client->fd = fd;
        client->inlen = 0;
        client->outlen = 0;
        client->seq = 0;
        client->attached = 0;
        client->authorised = 0;
        client->drop_after_send = 0;
        client->source_count = 0;
        client->function_bp_count = 0;
        client->break_on_error = 0;
        client->local_root[0] = '\0';
        client->remote_root[0] = '\0';
        fprintf(stderr, "torirsserver: debug client %d connected\n", c);
    }
}

/* Read what client `c` sent and answer it. 0 when its link went. */
static int
client_read(
    struct ToriRSServerDebug* dbg,
    int c)
{
    struct DbgClient* client = &dbg->clients[c];

    for( ;; )
    {
        dbg_ssize got;

        if( client->inlen >= DBG_INBUF_MAX + 4096 )
            break;
        got = recv(client->fd, client->inbuf + client->inlen,
                   (int)(DBG_INBUF_MAX + 4096 - client->inlen), 0);
        if( got > 0 )
        {
            client->inlen += (size_t)got;
            continue;
        }
        if( got == 0 || !sock_would_block() )
        {
            client_drop(dbg, c, "gone");
            return 0;
        }
        break;
    }
    drain_input(dbg, c);
    return client->fd >= 0;
}

static void
client_flush(
    struct ToriRSServerDebug* dbg,
    int c)
{
    struct DbgClient* client = &dbg->clients[c];

    while( client->fd >= 0 && client->outlen > 0 )
    {
        dbg_ssize sent = send(client->fd, client->outbuf, (int)client->outlen, DBG_SEND_FLAGS);

        if( sent <= 0 )
            break;
        memmove(client->outbuf, client->outbuf + sent, client->outlen - (size_t)sent);
        client->outlen -= (size_t)sent;
    }
    /* A refused attach: its answer is out (or as out as it will get). */
    if( client->drop_after_send && client->fd >= 0 )
        client_drop(dbg, c, "gave the wrong token");
}

void
ToriRSServer_DebugPump(struct ToriRSServer* srv)
{
    struct ToriRSServerDebug* dbg = srv->debug;

    if( !dbg )
        return;

    clients_accept(dbg);
    game_pump(dbg);
    /* Once a tick: the sets of retired tables nothing runs any more go. */
    if( dbg->vm.retired_count > 0 && dbg->tables_checked_tick != srv->tick )
    {
        dbg->tables_checked_tick = srv->tick;
        prune_tables(dbg);
    }
    if( !ToriRSServer_DebugClientConnected(srv) )
        return;

    /* Requests are answered between ticks, each client's in arrival order,
     * one client after another: still one thread, so a step never runs in
     * the middle of another client's request. */
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        if( dbg->clients[c].fd >= 0 )
            client_read(dbg, c);

    /* Threads whose owner logged out cannot run on with them. */
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        struct DbgThread* t = &dbg->threads[i];

        if( t->kind != DBG_THREAD_SCRIPT || t->owner_pid < 0 || thread_owner(dbg, t) )
            continue;
        console(dbg, "%s: its player logged out; released",
                t->state->script ? t->state->script->name : "?");
        /* It may still be an npc's parked script (an npc trigger that halted
         * on a resume): that seat must not keep a released state. */
        for( int n = 0; n < TORIRSSERVER_NPC_MAX; n++ )
            if( srv->npcs[n].active_script == t->state )
                srv->npcs[n].active_script = NULL;
        SSVM_StateRelease(t->state); /* frees the thread through on_state_released */
    }

    if( dbg->vm.unhaltable_hits != dbg->reported_unhaltable )
    {
        console(dbg,
                "breakpoint %u hit %u time(s) where a script cannot be held (a value proc C waits "
                "on, or a script run from inside another's command)",
                dbg->vm.last_unhaltable_breakpoint,
                dbg->vm.unhaltable_hits - dbg->reported_unhaltable);
        dbg->reported_unhaltable = dbg->vm.unhaltable_hits;
    }
    if( dbg->vm.unhaltable_errors != dbg->reported_unhaltable_errors )
    {
        console(dbg,
                "%u script error(s) where a script cannot be held; see the server log for the "
                "backtrace",
                dbg->vm.unhaltable_errors - dbg->reported_unhaltable_errors);
        dbg->reported_unhaltable_errors = dbg->vm.unhaltable_errors;
    }

    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        client_flush(dbg, c);
}

void
ToriRSServer_DebugTableFreed(
    struct ToriRSServer* srv,
    const struct SSVM_Script* base)
{
    struct ToriRSServerDebug* dbg = srv->debug;

    assert(base);
    if( !dbg )
        return;
    for( int i = dbg->vm.retired_count - 1; i >= 0; i-- )
        if( dbg->vm.retired[i].base == base )
            SSVM_DebugDropTable(&dbg->vm, i);
}

void
ToriRSServer_DebugSubjectRemoved(
    struct ToriRSServer* srv,
    struct SSVM_State* state)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    int slot;

    assert(state);
    assert(state->dbg.subject_removed);
    if( !dbg )
        return;
    slot = thread_slot_by_state(dbg, state);
    if( slot < 0 )
        return;
    console(dbg, "thread %u (%s): %s; stepping is refused and Continue ends it", dbg->threads[slot].id,
            state->script ? state->script->name : "?", ToriRSServer_ScriptsSubjectRemoved(state));
    dbg->state_dirty = 1;
}

void
ToriRSServer_DebugPlayerGone(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    int pid;

    assert(dbg);
    assert(player);
    pid = (int)(player - srv->players);
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        struct DbgThread* t = &dbg->threads[i];

        if( t->kind != DBG_THREAD_SCRIPT || t->state->host_running )
            continue;
        if( !(t->owner_pid == pid && t->owner_gen == player->login_generation) &&
            ToriRSServer_ScriptStatePlayer(srv, t->state, SSVM_PRIMARY) != player )
            continue;
        console(dbg, "%s: its player %s logged out; released",
                t->state->script ? t->state->script->name : "?", player->display_name);
        /* Out of every seat it may still be parked in (its npc's, the
         * player's), then released: on_state_released frees the thread. */
        ToriRSServer_ScriptsDiscardState(srv, t->state);
    }
}

int
ToriRSServer_DebugClientConnected(const struct ToriRSServer* srv)
{
    if( !srv->debug )
        return 0;
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        if( srv->debug->clients[c].fd >= 0 )
            return 1;
    return 0;
}

void
ToriRSServer_DebugClose(struct ToriRSServer* srv)
{
    struct ToriRSServerDebug* dbg = srv->debug;

    if( !dbg )
        return;
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
        dbg->clients[c].attached = 0;
    continue_all(dbg);
    if( srv->script_env )
        srv->script_env->debug = NULL;
    srv->debug_halt = NULL;
    ToriRSServer_DebugHaltSetActive(NULL);
    srv->debug = NULL;
    for( int c = 0; c < DBG_CLIENTS_MAX; c++ )
    {
        if( dbg->clients[c].fd >= 0 )
            sock_close(dbg->clients[c].fd);
        ToriMem_Free(ToriMem_ServerNet(), dbg->clients[c].inbuf);
        ToriMem_Free(ToriMem_ServerNet(), dbg->clients[c].outbuf);
    }
    if( dbg->listen_fd >= 0 )
        sock_close(dbg->listen_fd);
    SSVM_DebugFree(&dbg->vm);
    ToriRSServer_DebugHaltFree(&dbg->halt);
    ToriRSServer_DJsonOutFree(&dbg->msg);
    ToriMem_Free(ToriMem_ServerNet(), dbg);
}

/* ------------------------------------------------------------------ */
/* The editor's side (docs/SCRIPT_DEBUGGER.md §10)                     */
/* ------------------------------------------------------------------ */

static uint32_t
sig_mix(
    uint32_t sig,
    const void* bytes,
    size_t n)
{
    const uint8_t* p = (const uint8_t*)bytes;

    for( size_t i = 0; i < n; i++ )
        sig = (sig ^ p[i]) * 16777619u;
    return sig;
}

int
ToriRSServer_DebugSummarize(
    struct ToriRSServer* srv,
    struct ToriRSServerDebugSummary* out,
    uint32_t* out_signature)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    uint32_t sig = 2166136261u;

    assert(out);
    assert(out_signature);
    memset(out, 0, sizeof(*out));
    *out_signature = 0;
    if( !dbg )
        return 0;
    out->clients = attached_count(dbg);
    out->generation = dbg->vm.breakpoints.generation;
    out->retired = ToriRSServer_ScriptsRetiredCount(srv);
    for( int i = 0; i < DBG_THREADS_MAX; i++ )
    {
        const struct DbgThread* t = &dbg->threads[i];
        struct ToriRSServerDebugThreadRow* row;
        int maxrows = (int)(sizeof(out->threads) / sizeof(out->threads[0]));

        if( t->kind == DBG_THREAD_FREE )
            continue;
        out->thread_count++;
        if( out->thread_count > maxrows )
            continue;
        row = &out->threads[out->thread_count - 1];
        row->id = t->id;
        row->generation = out->generation;
        row->x = row->z = row->level = -1;
        thread_name(dbg, t, row->name, sizeof(row->name));
        if( t->kind != DBG_THREAD_SCRIPT )
        {
            row->flags |= TORIRSSERVER_DEBUG_THREAD_PAUSE;
            if( t->kind == DBG_THREAD_ZONE )
            {
                row->x = (t->area & 0x7ff) << 3;
                row->z = ((t->area >> 11) & 0x7ff) << 3;
                row->level = (t->area >> 22) & 3;
            }
        }
        else
        {
            struct SSVM_State* s = t->state;
            uint32_t old_generation = 0;
            struct ToriRSServerPlayer* p = player_at(srv, state_player_pid(srv, s, SSVM_PRIMARY));
            struct ToriRSServerNpc* n = npc_at(srv, state_npc_slot(srv, s, SSVM_PRIMARY));

            if( s->execution != SSVM_DEBUG_HALTED )
                row->flags |= TORIRSSERVER_DEBUG_THREAD_PARKED;
            if( ToriRSServer_ScriptsSubjectRemoved(s) )
                row->flags |= TORIRSSERVER_DEBUG_THREAD_SUBJECT_REMOVED;
            if( state_on_old_table(dbg, s, &old_generation) )
            {
                row->flags |= TORIRSSERVER_DEBUG_THREAD_OLD_GENERATION;
                row->generation = old_generation;
            }
            if( s->script )
            {
                snprintf(row->file, sizeof(row->file), "%s", s->script->source_path ? s->script->source_path : "");
                row->line = SSVM_ScriptLineNumber(s->script, s->pc + 1);
            }
            if( n )
            {
                row->x = n->x;
                row->z = n->z;
                row->level = n->level;
            }
            else if( p )
            {
                row->x = p->x;
                row->z = p->z;
                row->level = p->level;
            }
        }
        sig = sig_mix(sig, row, offsetof(struct ToriRSServerDebugThreadRow, name));
        sig = sig_mix(sig, row->name, strlen(row->name));
        sig = sig_mix(sig, &row->line, sizeof(row->line));
    }
    if( dbg->halt.world_holds > 0 )
    {
        out->zones[0][0] = out->zones[0][1] = out->zones[0][2] = -1;
        out->zone_count = 1;
    }
    for( int i = 0; i < dbg->halt.capacity; i++ )
    {
        const struct ToriRSServerDebugHaltZone* z = &dbg->halt.zones[i];
        int maxrows = (int)(sizeof(out->zones) / sizeof(out->zones[0]));
        int idx;

        if( z->key <= 0 || z->holds <= 0 )
            continue;
        out->zone_count++;
        if( out->zone_count > maxrows )
            continue;
        idx = z->key - 1;
        out->zones[out->zone_count - 1][0] = (idx & 0x7ff) << 3;
        out->zones[out->zone_count - 1][1] = ((idx >> 11) & 0x7ff) << 3;
        out->zones[out->zone_count - 1][2] = (idx >> 22) & 3;
        sig = sig_mix(sig, out->zones[out->zone_count - 1], sizeof(out->zones[0]));
    }
    sig = sig_mix(sig, &out->clients, sizeof(out->clients));
    sig = sig_mix(sig, &out->generation, sizeof(out->generation));
    sig = sig_mix(sig, &out->retired, sizeof(out->retired));
    sig = sig_mix(sig, &out->thread_count, sizeof(out->thread_count));
    sig = sig_mix(sig, &out->zone_count, sizeof(out->zone_count));
    {
        int waiting = ToriRSServer_WorldWaitingCount();

        sig = sig_mix(sig, &waiting, sizeof(waiting));
    }
    *out_signature = sig ? sig : 1;
    return 1;
}

int
ToriRSServer_DebugEditorRequest(
    struct ToriRSServer* srv,
    int action,
    int a,
    int b,
    int c,
    const char* scope_text,
    char* reply,
    size_t reply_cap)
{
    struct ToriRSServerDebug* dbg = srv->debug;
    struct DbgScope scope;
    char label[96];
    int armed;

    assert(dbg);
    assert(scope_text);
    assert(reply);
    /* Pauses the editor makes belong to the game side, as the in-game rows'
     * do: they outlive the last DAP client (docs/SCRIPT_DEBUGGER.md §6). */
    if( action == TORIRS_CONTROL_DEBUG_PAUSE_ZONE )
    {
        int id = pause_zone(dbg, a, b, c & 3);

        pause_from_game(dbg, id);
        snprintf(reply, reply_cap, id ? "debug: the zone at %d,%d,%d is paused (thread %d)"
                                      : "debug: the zone at %d,%d,%d could not be paused",
                 a, b, c & 3, id);
        return id != 0;
    }
    if( action == TORIRS_CONTROL_DEBUG_RESUME_AT )
    {
        int released = resume_at(dbg, a, b, c & 3);

        if( released )
            snprintf(reply, reply_cap, "debug: %d pause(s) and script(s) at %d,%d,%d let go", released, a, b,
                     c & 3);
        else
            snprintf(reply, reply_cap, "debug: nothing the debugger stopped is at %d,%d,%d", a, b, c & 3);
        return released > 0;
    }
    if( action == TORIRS_CONTROL_DEBUG_PAUSE_WORLD )
    {
        pause_from_game(dbg, pause_world(dbg));
        snprintf(reply, reply_cap, "debug: the world is paused");
        return 1;
    }
    if( action == TORIRS_CONTROL_DEBUG_RESUME_WORLD )
    {
        int slot = thread_slot_by_id(dbg, DBG_THREAD_WORLD_ID);

        if( slot >= 0 )
            thread_free(dbg, slot, "exited");
        snprintf(reply, reply_cap, "debug: the world runs");
        return 1;
    }
    scope_clear(&scope);
    scope.any_clause = 1;
    if( action == TORIRSSERVER_CTL_DEBUG_BREAK_SCOPE )
    {
        const char* bad = scope_parse(scope_text, &scope);

        if( bad )
        {
            snprintf(reply, reply_cap, "debug: Debug this on '%.80s' was refused: %s", scope_text, bad);
            return 0;
        }
        snprintf(label, sizeof(label), "%.90s", scope_text);
    }
    else if( action == TORIRS_CONTROL_DEBUG_BREAK_NPC )
    {
        const struct ToriRSServerNpc* n = npc_at(srv, a);

        if( !n )
        {
            snprintf(reply, reply_cap, "debug: no npc stands in slot %d", a);
            return 0;
        }
        scope.npc_slot = a;
        snprintf(label, sizeof(label), "npc #%d (type %d)", a, n->type);
    }
    else if( action == TORIRS_CONTROL_DEBUG_BREAK_PLAYER )
    {
        const struct ToriRSServerPlayer* p = player_at(srv, a);

        if( !p )
        {
            snprintf(reply, reply_cap, "debug: no player has pid %d", a);
            return 0;
        }
        snprintf(scope.player, sizeof(scope.player), "%s", p->display_name);
        snprintf(label, sizeof(label), "player %s", p->display_name);
    }
    else if( action == TORIRS_CONTROL_DEBUG_BREAK_LOC )
    {
        /* b carries the level in bits 16..17 (the row has one value fewer
         * than a loc needs). */
        scope.loc_x = a;
        scope.loc_z = b & 0xffff;
        scope.loc_level = (b >> 16) & 3;
        scope.loc_type = c;
        snprintf(label, sizeof(label), "loc %d at %d,%d,%d", c, a, b & 0xffff, (b >> 16) & 3);
    }
    else
    {
        snprintf(reply, reply_cap, "debug: request %d is not one this server knows", action);
        return 0;
    }
    armed = game_break_toggle(dbg, &scope, label);
    if( armed < 0 )
        snprintf(reply, reply_cap, "debug: %d Debug breaks are set already; clear one first", DBG_GAME_BPS_MAX);
    else
        snprintf(reply, reply_cap, armed ? "debug: the next script for %s stops at its first line"
                                         : "debug: %s no longer stops",
                 label);
    console(dbg, "from the editor: %s", reply + 7);
    return armed >= 0;
}

/* ------------------------------------------------------------------ */
/* Clocks in a halted zone                                             */
/* ------------------------------------------------------------------ */

void
ToriRSServer_DebugFreezeClock(
    const struct ToriRSServer* srv,
    int* deadline)
{
    assert(srv);
    assert(deadline);
    if( *deadline >= srv->tick )
        (*deadline)++;
}

void
ToriRSServer_DebugFreezeNpc(
    const struct ToriRSServer* srv,
    struct ToriRSServerNpc* npc)
{
    assert(npc);
    ToriRSServer_DebugFreezeClock(srv, &npc->delayed_until);
    ToriRSServer_DebugFreezeClock(srv, &npc->despawn_tick);
    ToriRSServer_DebugFreezeClock(srv, &npc->attack_clock);
    ToriRSServer_DebugFreezeClock(srv, &npc->next_roam_tick);
    ToriRSServer_DebugFreezeClock(srv, &npc->poison_clock);
    ToriRSServer_DebugFreezeClock(srv, &npc->death_tick);
}

void
ToriRSServer_DebugFreezePlayer(
    const struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    assert(player);
    ToriRSServer_DebugFreezeClock(srv, &player->delayed_until);
    ToriRSServer_DebugFreezeClock(srv, &player->run_block_until);
    ToriRSServer_DebugFreezeClock(srv, &player->remote_view_until);
    {
        int until = (int)player->prevent_logout_until;

        ToriRSServer_DebugFreezeClock(srv, &until);
        player->prevent_logout_until = until;
    }
    /* A timer fires at clock + interval; `gettimer` reads the clock, so it
     * moves as the deadline does. */
    for( int i = 0; i < TORIRSSERVER_TIMER_MAX; i++ )
    {
        struct ToriRSServerTimer* timer = &player->timers[i];

        if( timer->active && timer->clock + timer->interval >= srv->tick )
            timer->clock++;
    }
}

/* ------------------------------------------------------------------ */
/* Hits aimed into a halted zone                                       */
/* ------------------------------------------------------------------ */

static struct DbgDeferredHit*
hit_slot(struct ToriRSServerDebug* dbg)
{
    if( dbg->hit_count >= DBG_DEFERRED_HITS_MAX )
    {
        /* Lands now instead: losing a hit silently is worse than landing it
         * early, and 256 hits into one stopped zone is a loop, not a fight. */
        if( !dbg->hits_overflowed++ )
            console(dbg, "more than %d hits are waiting on halted zones; the rest land now",
                    DBG_DEFERRED_HITS_MAX);
        return NULL;
    }
    return &dbg->hits[dbg->hit_count++];
}

static void
hit_dealer(
    struct ToriRSServer* srv,
    struct DbgDeferredHit* hit)
{
    hit->dealer_pid = srv->active_player ? srv->active_player->pid : -1;
    hit->dealer_name37 = srv->active_player ? srv->active_player->name37 : 0;
}

int
ToriRSServer_DebugDeferNpcHit(
    struct ToriRSServer* srv,
    int slot,
    int type,
    int amount)
{
    const struct ToriRSServerNpc* npc;
    struct DbgDeferredHit* hit;

    assert(srv);
    assert(slot >= 0);
    assert(slot < TORIRSSERVER_NPC_MAX);
    npc = &srv->npcs[slot];
    if( !srv->debug || !TORIRSSERVER_DEBUG_HIDDEN(srv, npc->x, npc->z, npc->level) )
        return 0;
    if( !(hit = hit_slot(srv->debug)) )
        return 0;
    memset(hit, 0, sizeof(*hit));
    hit->slot = slot;
    hit->generation = npc->generation;
    hit->type = type;
    hit->amount = amount;
    hit_dealer(srv, hit);
    return 1;
}

int
ToriRSServer_DebugDeferPlayerHit(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* victim,
    int type,
    int amount,
    int dealer_slot)
{
    struct DbgDeferredHit* hit;

    assert(srv);
    assert(victim);
    if( !srv->debug || !TORIRSSERVER_DEBUG_HIDDEN(srv, victim->x, victim->z, victim->level) )
        return 0;
    if( !(hit = hit_slot(srv->debug)) )
        return 0;
    memset(hit, 0, sizeof(*hit));
    hit->is_player = 1;
    hit->slot = victim->pid;
    hit->name37 = victim->name37;
    hit->type = type;
    hit->amount = amount;
    hit->dealer_pid = dealer_slot;
    hit->dealer_name37 =
        dealer_slot >= 0 && dealer_slot < TORIRSSERVER_PLAYER_MAX ? srv->players[dealer_slot].name37 : 0;
    return 1;
}

void
ToriRSServer_DebugDeliverHits(struct ToriRSServer* srv)
{
    struct ToriRSServerDebug* dbg;
    struct ToriRSServerPlayer* saved;
    int kept = 0;

    assert(srv);
    dbg = srv->debug;
    if( !dbg || dbg->hit_count == 0 )
        return;
    saved = srv->active_player;
    for( int i = 0; i < dbg->hit_count; i++ )
    {
        struct DbgDeferredHit hit = dbg->hits[i];
        struct ToriRSServerPlayer* dealer = player_at(srv, hit.dealer_pid);

        if( dealer && dealer->name37 != hit.dealer_name37 )
            dealer = NULL; /* the slot is someone else now */
        if( hit.is_player )
        {
            struct ToriRSServerPlayer* victim = player_at(srv, hit.slot);

            if( !victim || victim->name37 != hit.name37 )
                continue; /* logged out: the hit has no one to land on */
            if( TORIRSSERVER_DEBUG_HALTED(srv, victim->x, victim->z, victim->level) )
            {
                dbg->hits[kept++] = hit;
                continue;
            }
            ToriRSServer_WorldSetActive(srv, victim);
            {
                /* The hit lands now, but what it means (the logout delay, the
                 * sound, the death) is content's `~player_damage_landed`,
                 * which the script that dealt it ran when nothing had landed.
                 * The player's own turn runs it again for the hit as dealt. */
                int32_t landed[3] = { hit.type, hit.amount, victim->hitpoints };

                ToriRSServer_CombatHitPlayerFrom(srv, hit.type, hit.amount,
                                                 dealer ? dealer->pid : -1);
                ToriRSServer_ScriptsQueueEngineProc(srv, victim, "[proc,player_damage_landed]",
                                                    landed, 3);
            }
        }
        else
        {
            struct ToriRSServerNpc* npc = npc_at(srv, hit.slot);

            if( !npc || npc->generation != hit.generation )
                continue; /* gone, or a new npc in the slot */
            if( TORIRSSERVER_DEBUG_HALTED(srv, npc->x, npc->z, npc->level) )
            {
                dbg->hits[kept++] = hit;
                continue;
            }
            ToriRSServer_WorldSetActive(srv, dealer);
            ToriRSServer_CombatHitNpc(srv, hit.slot, hit.type, hit.amount);
        }
    }
    dbg->hit_count = kept;
    if( kept == 0 )
        dbg->hits_overflowed = 0;
    ToriRSServer_WorldSetActive(srv, saved);
}
