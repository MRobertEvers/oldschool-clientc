/**
 * BUILD, RUN and the live link, end to end on a real ToriRSMapEd:
 *
 *   - BUILD streams FACT_BUILD_LINE then FACT_BUILD_DONE to every
 *     connection, and the runner was asked for exactly the make line the
 *     session names (the TEST runner records it; nothing is built);
 *   - RUN's sequencing against a MOCK CONTROL-LINK PEER (a python game
 *     server speaking brief section 4 over real TCP): save -> packs -> client
 *     cache -> CTL_RELOAD naming the saved square, the saved spawn file, the
 *     client build's archives and the session's script manifest ->
 *     FACT_RUN_DONE -> FACT_LIVE_STATUS, in that order on the wire;
 *   - RUN stops at the FIRST failure: a failed pack build starts no client
 *     build and sends no reload; a failed client build sends no reload; a
 *     failed reload keeps everything pending for the next RUN; a link that
 *     drops mid-reload stops RUN;
 *   - the live link: attach, a gate ticket refused, cheat lines, var
 *     subscriptions, detach, and LAUNCH (the peer started as the session's
 *     torirsserver with the session's environment, a fake js5_server beside it,
 *     both stopped on detach);
 *   - the session refusing a live dir inside the content tree, the command
 *     formatter, the client.changed parser, the map list, STATE_LIVE_FOCUS;
 *   - the client model (editor/live/live_client.h) folding every fact;
 *   - the PLAY CLIENT (torirs_maped_live.h): the native launcher on a fake
 *     client binary (its manifest, the fixture save, its environment), and
 *     RUN's play step as a state machine against the mock peer's player list:
 *     session down -> launched and started; online -> "reloaded in the running
 *     client", no restart; logged out -> restarted; died -> restarted; Play /
 *     Stop; a browser window; detach stops it; a session that cannot launch says
 *     "Launch the session first"; a server that does not report players.
 *
 *   live_editor_test <scratch-dir> <peer-script> <fake-server-script> <repo-root> <fake-play-script>
 *
 * The scratch dir holds a content tree with one square; everything written
 * lands under it.
 */

#include "editor/editor_alloc.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/live/live_client.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_build.h"
#include "torirsmaped/torirs_maped_live.h"
#include "torirsmaped/torirs_maped_session.h"
#include "platform/launch_sessions.h"
#include "torirsmaped/torirs_maped_build.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

/* ---- one raw connection on the server ---------------------------------------- */

struct fact
{
    uint32_t type;
    uint32_t length;
    uint8_t* data;
};

struct conn
{
    struct ToriRSMapEdBuf to_server;
    struct ToriRSMapEdBuf to_client;
    struct ToriRSMapEdSession session;
    struct fact facts[4096];
    int fact_count;
    /** Facts before this index were looked at already. */
    int mark;
    struct Editor_LiveModel model;
};

static int
conn_recv(
    void* ctx,
    uint8_t* dst,
    int max)
{
    struct conn* conn = ctx;
    return ToriRSMapEd_BufRead(&conn->to_server, dst, max);
}

static int
conn_server_send(
    void* ctx,
    const uint8_t* src,
    int len)
{
    struct conn* conn = ctx;
    return ToriRSMapEd_BufWrite(&conn->to_client, src, len);
}

static void
conn_open(
    struct conn* conn,
    struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdTransport transport;
    memset(conn, 0, sizeof(*conn));
    transport.ctx = conn;
    transport.recv = conn_recv;
    transport.send = conn_server_send;
    ToriRSMapEd_SessionInit(&conn->session, maped, &transport);
    Editor_LiveModelInit(&conn->model);
}

static void
conn_send(
    struct conn* conn,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload)
{
    uint8_t header[8];
    int const length = payload ? ToriRSMapEd_BufAvailable(payload) : 0;
    ToriRSMapEd_WriteU32(header, type);
    ToriRSMapEd_WriteU32(header + 4, (uint32_t)length);
    ToriRSMapEd_BufWrite(&conn->to_server, header, 8);
    if( length > 0 )
        ToriRSMapEd_BufWrite(&conn->to_server, ToriRSMapEd_BufPeek(payload), length);
}

static void
conn_parse(struct conn* conn)
{
    while( ToriRSMapEd_BufAvailable(&conn->to_client) >= 8 )
    {
        const uint8_t* head = ToriRSMapEd_BufPeek(&conn->to_client);
        uint32_t type = ToriRSMapEd_ReadU32(head);
        uint32_t length = ToriRSMapEd_ReadU32(head + 4);
        struct fact* fact;
        if( ToriRSMapEd_BufAvailable(&conn->to_client) < 8 + (int)length )
            break;
        assert(conn->fact_count < 4096);
        fact = &conn->facts[conn->fact_count++];
        fact->type = type;
        fact->length = length;
        fact->data = malloc(length ? length : 1);
        assert(fact->data);
        memcpy(fact->data, head + 8, length);
        ToriRSMapEd_BufConsume(&conn->to_client, 8 + (int)length);
        if( Editor_LiveIsFact(type) )
            (void)Editor_LiveModelApply(&conn->model, type, fact->data, length);
    }
}

static struct conn* g_conns[4];
static int g_conn_count;

static void
pump(void)
{
    for( int i = 0; i < g_conn_count; i++ )
    {
        ToriRSMapEd_SessionPump(&g_conns[i]->session);
        conn_parse(g_conns[i]);
    }
}

/** The first fact of `type` at or after conn->mark, or -1. */
static int
find_fact(
    struct conn* conn,
    uint32_t type,
    int from)
{
    for( int i = from; i < conn->fact_count; i++ )
        if( conn->facts[i].type == type )
            return i;
    return -1;
}

static int64_t
now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/** Pump until `conn` holds a fact of `type` after its mark (or time out). */
static int
wait_fact(
    struct conn* conn,
    uint32_t type,
    int timeout_ms)
{
    int64_t const deadline = now_ms() + timeout_ms;
    for( ;; )
    {
        int at;
        pump();
        at = find_fact(conn, type, conn->mark);
        if( at >= 0 )
            return at;
        if( now_ms() > deadline )
            return -1;
        usleep(2000);
    }
}

static void
pump_for(int ms)
{
    int64_t const deadline = now_ms() + ms;
    while( now_ms() < deadline )
    {
        pump();
        usleep(2000);
    }
}

static void
hello(struct conn* conn)
{
    struct ToriRSMapEdBuf payload;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_PROTO_VERSION);
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_ROLE_CONTROLLER);
    ToriRSMapEd_PutU32(&payload, 0);
    conn_send(conn, TORIRSMAPED_REQ_HELLO, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
send_live(
    struct conn* conn,
    uint32_t type,
    struct ToriRSMapEdBuf* payload)
{
    conn_send(conn, type, payload);
    ToriRSMapEd_BufFree(payload);
    memset(payload, 0, sizeof(*payload));
}

/* ---- the mock peer's log ---------------------------------------------------------- */

static char g_peer_log[1024];

static char*
slurp(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;
    *out_size = 0;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    *out_size = (size_t)size;
    return data;
}

/** How many log lines contain `needle`. */
static int
peer_count(const char* needle)
{
    size_t size;
    char* text = slurp(g_peer_log, &size);
    int count = 0;
    if( !text )
        return 0;
    for( char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n") )
        if( strstr(line, needle) )
            count++;
    free(text);
    return count;
}

/** The last log line containing `needle`, copied into `out` (empty when none). */
static void
peer_last(
    const char* needle,
    char* out,
    size_t out_size)
{
    size_t size;
    char* text = slurp(g_peer_log, &size);
    out[0] = '\0';
    if( !text )
        return;
    for( char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n") )
        if( strstr(line, needle) )
            snprintf(out, out_size, "%s", line);
    free(text);
}

static int
wait_peer(
    const char* needle,
    int at_least,
    int timeout_ms)
{
    int64_t const deadline = now_ms() + timeout_ms;
    while( now_ms() < deadline )
    {
        pump();
        if( peer_count(needle) >= at_least )
            return 1;
        usleep(5000);
    }
    return 0;
}

/** A socket bound to 127.0.0.1:`port` (0: any), not listening: -1 when it
 *  is taken. While it is held nobody else can listen there, and a connect to
 *  it is refused at once. */
static int
port_hold(
    int port,
    int* out_port)
{
    struct sockaddr_in addr;
    socklen_t length = sizeof(addr);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if( bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
    {
        close(fd);
        return -1;
    }
    getsockname(fd, (struct sockaddr*)&addr, &length);
    *out_port = ntohs(addr.sin_port);
    return fd;
}

/**
 * A free port and the next one, for a server started later. Not port 0's
 * pick: that comes from the ephemeral range (Linux 32768-60999), which every
 * other test's port-0 bind and outgoing connection draws from, so a port
 * released here could be another test's by the time the server binds it
 * (check-maped runs ~100 targets at once). Below every platform's ephemeral
 * range nothing allocates implicitly (tools/free_ports.py, the same rule).
 */
static int
free_port(void)
{
    static unsigned seed;
    if( !seed )
        seed = (unsigned)getpid() * 2654435761u;
    for( int attempt = 0; attempt < 2000; attempt++ )
    {
        int got;
        int a;
        int b;
        seed = seed * 1103515245u + 12345u;
        got = 20000 + (int)((seed >> 8) % 11998u);
        a = port_hold(got, &got);
        if( a < 0 )
            continue;
        b = port_hold(got + 1, &got);
        close(a);
        if( b < 0 )
            continue;
        close(b);
        return got - 1;
    }
    return 0;
}

static pid_t
spawn_peer(
    const char* script,
    int port)
{
    char port_text[16];
    char* argv[] = { (char*)"python3", (char*)script, port_text, NULL };
    pid_t pid;
    snprintf(port_text, sizeof(port_text), "%d", port);
    if( posix_spawnp(&pid, "python3", NULL, NULL, argv, environ) != 0 )
        return -1;
    return pid;
}

static void
stop_pid(pid_t pid)
{
    int status;
    if( pid <= 0 )
        return;
    kill(pid, SIGTERM);
    waitpid(pid, &status, 0);
}

static int
pid_alive(int pid)
{
    if( pid <= 0 )
        return 0;
    /* A reaped child is gone; an unreaped zombie would still answer kill. */
    return kill((pid_t)pid, 0) == 0;
}

/* ---- the documents RUN saves --------------------------------------------------------- */

static void
create_square(
    struct conn* conn,
    const char* key)
{
    struct ToriRSMapEdBuf payload;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, EDITOR_DOC_SQUARE);
    ToriRSMapEd_PutString(&payload, key);
    ToriRSMapEd_PutString(&payload, "");
    ToriRSMapEd_PutU32(&payload, EDITOR_DOC_TEMPLATE_EMPTY);
    ToriRSMapEd_PutString(&payload, "");
    ToriRSMapEd_PutU32(&payload, 0);
    ToriRSMapEd_PutU32(&payload, 0);
    conn_send(conn, TORIRSMAPED_REQ_DOC_CREATE, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
add_spawn(
    struct conn* conn,
    int abs_x)
{
    struct ToriRSMapEdBuf payload;
    struct Editor_Cmd command;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, EDITOR_DOC_SPAWN);
    ToriRSMapEd_PutString(&payload, "m50_50");
    conn_send(conn, TORIRSMAPED_REQ_DOC_OPEN, &payload);
    ToriRSMapEd_BufFree(&payload);

    memset(&command, 0, sizeof(command));
    command.doc_kind = EDITOR_DOC_SPAWN;
    snprintf(command.doc_key, sizeof(command.doc_key), "m50_50");
    command.kind = EDITOR_CMD_SPAWN;
    command.has_after = 1;
    snprintf(command.u.spawn.name, sizeof(command.u.spawn.name), "man");
    command.u.spawn.abs_x = abs_x;
    command.u.spawn.abs_z = 3205;
    command.u.spawn.level = 0;
    command.u.spawn.count = 1;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_CmdEncode(&command, &payload);
    conn_send(conn, TORIRSMAPED_REQ_CMD, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/* ---- facts ---------------------------------------------------------------------------- */

static uint32_t
fact_u32(
    const struct fact* fact,
    int index)
{
    return ToriRSMapEd_ReadU32(fact->data + 4 * index);
}

/** FACT_RUN_DONE's status and step. */
static void
run_done(
    const struct fact* fact,
    uint32_t* status,
    uint32_t* step)
{
    *status = fact_u32(fact, 0);
    *step = fact_u32(fact, 1);
}

static int
wait_run_done(
    struct conn* conn,
    uint32_t* status,
    uint32_t* step)
{
    int at = wait_fact(conn, TORIRSMAPED_FACT_RUN_DONE, 20000);
    *status = 0xffffffffu;
    *step = 0xffffffffu;
    if( at < 0 )
        return -1;
    run_done(&conn->facts[at], status, step);
    return at;
}

static void
mark(struct conn* conn)
{
    pump();
    conn->mark = conn->fact_count;
}

/* ---- the Submit queue (FACT_SUBMIT: u32 id, nonce, scope, origin, flags,
 * state, outcome, superseded_by, generation, elapsed_ms, build_ms, waiting,
 * string message, rows) ---- */

/** The newest FACT_SUBMIT since the mark for job `id` (0: any) in `state`
 *  (0: any): its index, or -1. */
static int
submit_find(
    struct conn* conn,
    uint32_t id,
    uint32_t state)
{
    for( int i = conn->fact_count - 1; i >= conn->mark; i-- )
    {
        const struct fact* f = &conn->facts[i];
        if( f->type != TORIRSMAPED_FACT_SUBMIT )
            continue;
        if( (id == 0 || fact_u32(f, 0) == id) && (state == 0 || fact_u32(f, 5) == state) )
            return i;
    }
    return -1;
}

static int
submit_wait(
    struct conn* conn,
    uint32_t id,
    uint32_t state,
    int timeout_ms)
{
    int64_t const deadline = now_ms() + timeout_ms;
    int at;
    while( (at = submit_find(conn, id, state)) < 0 && now_ms() < deadline )
    {
        pump();
        usleep(2000);
    }
    return at;
}

/** FACT_SUBMIT's message (it follows the twelve u32s). */
static void
submit_message(
    const struct fact* fact,
    char* out,
    size_t out_size)
{
    uint32_t const length = fact_u32(fact, 12);
    snprintf(out, out_size, "%.*s", (int)length, (const char*)fact->data + 52);
}

/** Facts of `type` since the mark. */
static int
count_facts(
    struct conn* conn,
    uint32_t type)
{
    int n = 0;
    for( int i = conn->mark; i < conn->fact_count; i++ )
        n += conn->facts[i].type == type;
    return n;
}

static void
send_submit(
    struct conn* conn,
    uint32_t scope,
    uint32_t origin,
    uint32_t flags,
    uint32_t nonce)
{
    struct ToriRSMapEdBuf payload;
    memset(&payload, 0, sizeof(payload));
    Editor_LiveEncodeSubmit(&payload, scope, origin, flags, nonce);
    send_live(conn, TORIRSMAPED_REQ_SUBMIT, &payload);
}

static void
send_cancel(
    struct conn* conn,
    uint32_t id)
{
    struct ToriRSMapEdBuf payload;
    memset(&payload, 0, sizeof(payload));
    Editor_LiveEncodeSubmitCancel(&payload, id);
    send_live(conn, TORIRSMAPED_REQ_SUBMIT_CANCEL, &payload);
}

static uint32_t g_changed[16];
static int g_changed_count;

static void
changed_archive(
    void* user,
    uint32_t index,
    uint32_t archive)
{
    (void)user;
    if( g_changed_count < 8 )
    {
        g_changed[2 * g_changed_count] = index;
        g_changed[2 * g_changed_count + 1] = archive;
        g_changed_count++;
    }
}

static void
write_text(
    const char* path,
    const char* text)
{
    FILE* f = fopen(path, "wb");
    assert(f);
    fputs(text, f);
    fclose(f);
}

/** What a world's pair build writes, <live>/pair/<n>/{client,server} with a
 *  file in each (the mock runner writes nothing): the sweeps keep or delete
 *  it. */
static void
make_generation(
    const char* live,
    int generation)
{
    char path[1300];
    snprintf(path, sizeof(path), "%s/pair/%d", live, generation);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair/%d/client", live, generation);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair/%d/client/main_file_cache.dat2", live, generation);
    write_text(path, "client\n");
    snprintf(path, sizeof(path), "%s/pair/%d/server", live, generation);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair/%d/server/main_file_cache.dat2", live, generation);
    write_text(path, "server\n");
}

static int
wait_state(
    struct conn* conn,
    uint32_t state,
    int timeout_ms)
{
    int64_t const deadline = now_ms() + timeout_ms;
    while( conn->model.state != state && now_ms() < deadline )
    {
        pump();
        usleep(5000);
    }
    return conn->model.state == state;
}

/**
 * A WORLD's session (Editor_AllocActiveWorld): RUN builds its pair and the
 * launched game server boots it, whose reload is all-or-nothing. On a tree
 * of its own (world "tw"), with its own editor server, the mock peer as the
 * session's torirsserver and the fake play client:
 *   - the launch states the world's revision and wire (its pack and server
 *     revconfigs) and refuses when either is missing, starting nothing;
 *   - RESTART_NEEDED ends the RUN RUN_STEP_RESTART, not done: the pending set
 *     is kept, the reasons reach the client, the sentence says nothing was
 *     applied and names Restart world;
 *   - Restart world (Detach, Launch, Play, as Editor_Live_RestartWorld sends)
 *     boots the server on that build, the pending set clears at its HELLO,
 *     and the play client comes back.
 */
static void
world_pair_checks(
    const char* scratch,
    const char* peer_script,
    const char* fake_script,
    const char* play_script,
    const char* repo_root)
{
    char root[1024];
    char content[1100];
    char live[1100];
    char fake_repo[1100];
    char path[2400];
    char line[4096];
    char why[2048];
    char server_revconfig[1300];
    char user[16];
    char pass[24];
    struct ToriRSMapEd* maped;
    struct ToriRSMapEdSessionSetup setup;
    struct ToriRSMapEdBuildMock* mock;
    struct ToriRSMapEdBuildRunner runner;
    struct ToriRSMapEdLiveLink link;
    struct ToriRSMapEdPlayLauncher launcher;
    struct ToriRSMapEdBuf payload;
    static struct conn w;
    static const char* const run_lines[] = { "== world pair tw -> live/pair", "== pair: ok" };
    static const uint32_t run_archives[] = { 2, 16 };
    uint32_t status;
    uint32_t step;
    int port;
    int at;
    int first_pid;

    memset(&payload, 0, sizeof(payload));
    snprintf(root, sizeof(root), "%s/world", scratch);
    snprintf(content, sizeof(content), "%s/content", root);
    snprintf(live, sizeof(live), "%s/live", root);
    snprintf(fake_repo, sizeof(fake_repo), "%s/repo", root);
    mkdir(root, 0755);
    mkdir(content, 0755);
    snprintf(path, sizeof(path), "%s/maps", content);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/configs", content);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/configs/tw", content);
    mkdir(path, 0755);
    /* tw is a world: meta.ini's [worlds] list names it. */
    snprintf(path, sizeof(path), "%s/meta.ini", content);
    write_text(path, "[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243 tw\n");
    snprintf(path, sizeof(path), "%s/pack", content);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pack/tw", content);
    mkdir(path, 0755);
    /* First without its revision: the launch must not guess one. */
    snprintf(path, sizeof(path), "%s/pack/tw/pack_revconfig_tw.ini", content);
    write_text(path, "[pack]\nepoch = dat2\n\n[sources]\nrev = osrs243\nconfigs = configs/osrs243 configs/tw\n");
    /* The play client boots the world's client revconfig (play_manifest_write). */
    mkdir(fake_repo, 0755);
    snprintf(path, sizeof(path), "%s/revconfig", fake_repo);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/revconfig/tw", fake_repo);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/revconfig/tw/client_revconfig_tw.ini", fake_repo);
    write_text(path, "; test\n");
    snprintf(path, sizeof(path), "%s/revconfig/tw/client_revconfig_tw_ui.ini", fake_repo);
    write_text(path, "; test\n");

    Editor_AllocSetPackRevconfig("pack_revconfig_tw.ini");
    Editor_AllocSetActiveWorld(content);
    check(Editor_AllocActiveWorld() && strcmp(Editor_AllocActiveWorld(), "tw") == 0, "world: tw is the active world");

    unsetenv("MOCK_PEER_TICKET");
    unsetenv("MOCK_PEER_NO_PLAYERS");
    unlink(g_peer_log);
    snprintf(path, sizeof(path), "%s.js5", g_peer_log);
    unlink(path);
    port = free_port();
    ToriRSMapEd_SetupDefaults(&setup, fake_repo, content, live);
    snprintf(setup.server_bin, sizeof(setup.server_bin), "%s", peer_script);
    snprintf(setup.js5_bin, sizeof(setup.js5_bin), "%s", fake_script);
    setup.io_bin[0] = '\0';
    setup.game_port = port;
    /* A world's session starts no js5_server: its play client fetches the
     * client cache from the game port (the game server's own JS5 store), so
     * the js5 port is one nothing listens on and nobody may be told. */
    setup.js5_port = port + 1;
    snprintf(setup.play_bin, sizeof(setup.play_bin), "%s", play_script);
    snprintf(setup.play_manifest, sizeof(setup.play_manifest), "%s/play_src/manifest_test.ini", scratch);
    snprintf(setup.play_fixture, sizeof(setup.play_fixture), "%s/play_src/fixture.ini", scratch);
    ToriRSMapEd_SetupPlayAccount(&setup, user, sizeof(user), pass, sizeof(pass));
    {
        /* Check on a world compiles the world's script.packsources: its make
         * line names the world, as RUN's does (records.mk MAPED_WORLD). */
        struct ToriRSMapEdBuildJob job;
        struct ToriRSMapEdBuildCommand command;
        char line[4096];
        memset(&job, 0, sizeof(job));
        job.what = TORIRSMAPED_BUILD_CHECK;
        check(ToriRSMapEd_BuildCommand(&setup, &job, &command), "world: Check has a command");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        check(strstr(line, " maped-script-check ") && strstr(line, " MAPED_PACK_REVCONFIG=tw "),
            "world: Check's make line names the world");
        if( !strstr(line, " MAPED_PACK_REVCONFIG=tw ") )
            fprintf(stderr, "  got %s\n", line);
    }
    {
        /* A world's pair build is `make maped-world-pair` until the session's
         * tools are built, then the Submit driver itself, from the session's
         * object folder, with the same folders (torirspack_submit.h). */
        struct ToriRSMapEdSessionSetup own = setup;
        struct ToriRSMapEdBuildJob job;
        struct ToriRSMapEdBuildCommand command;
        char line[4096];
        char want[1024];
        snprintf(own.obj_base, sizeof(own.obj_base), "build_t");
        memset(&job, 0, sizeof(job));
        job.what = TORIRSMAPED_BUILD_RUN;
        job.pair_generation = 3;
        job.pair_previous = 2;
        check(ToriRSMapEd_BuildCommand(&own, &job, &command), "world: RUN has a command");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        check(strstr(line, " maped-world-pair ") == NULL && strstr(line, " maped-run-build ") != NULL,
            "world: the session's first pair build is make's (its tools step)");
        job.tools_built = 1;
        check(ToriRSMapEd_BuildCommand(&own, &job, &command), "world: a later RUN has a command");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        snprintf(want, sizeof(want), "%s/src/build_t_opt/torirspack", own.repo_root);
        check(strncmp(line, want, strlen(want)) == 0 && strstr(line, " submit --content "),
            "world: a later pair build runs torirspack submit, no make");
        snprintf(want, sizeof(want), " --world tw --pair-out %s/pair/3 --pair-previous %s/pair/2 ", own.live_dir,
            own.live_dir);
        check(strstr(line, want) != NULL, "world: it names the world, the generation and the one it follows");
        snprintf(want, sizeof(want), " --sscompile %s/src/build_t_opt/sscompile", own.repo_root);
        check(strstr(line, want) != NULL, "world: and the session's own sscompile");
        if( !strstr(line, " submit --content ") || !strstr(line, want) )
            fprintf(stderr, "  got %s\n", line);
        own.obj_base[0] = '\0';
        check(ToriRSMapEd_BuildCommand(&own, &job, &command), "world: RUN without an object folder");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        check(strstr(line, " maped-run-build ") != NULL, "world: with no object folder named, make finds the tools");
    }

    maped = calloc(1, sizeof(*maped));
    assert(maped);
    ToriRSMapEd_Open(maped, content, repo_root);
    mock = calloc(1, sizeof(*mock));
    assert(mock);
    mock->setup = setup;
    mock->scripts[TORIRSMAPED_BUILD_RUN].lines = run_lines;
    mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 2;
    mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_OK;
    mock->scripts[TORIRSMAPED_BUILD_RUN].archives = run_archives;
    mock->scripts[TORIRSMAPED_BUILD_RUN].archive_count = 1;
    ToriRSMapEd_BuildRunnerMock(&runner, mock);
    check(ToriRSMapEd_BindSetup(maped, &setup), "world: session bound");
    ToriRSMapEd_SetBuildRunner(maped, &runner);
    check(ToriRSMapEd_LiveLinkNative(&link, &setup), "world: native link");
    ToriRSMapEd_SetLiveLink(maped, &link);
    check(ToriRSMapEd_PlayLauncherNative(&launcher, &setup), "world: native play launcher");
    ToriRSMapEd_SetPlayLauncher(maped, &launcher);
    conn_open(&w, maped);
    g_conns[g_conn_count++] = &w;
    hello(&w);
    check(wait_fact(&w, TORIRSMAPED_FACT_HELLO, 2000) >= 0, "world: HELLO");

    /* A live dir of the layout before generations: one pair, <live>/pair/
     * server beside <live>/cache. Nothing boots it any more: a launch needs a
     * generation a build made, and the old server cache is deleted (the
     * cache, which a tree session's live dir uses as its own, is left). */
    snprintf(path, sizeof(path), "%s", live);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair", live);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair/server", live);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pair/server/main_file_cache.dat2", live);
    write_text(path, "old\n");
    snprintf(path, sizeof(path), "%s/cache", live);
    mkdir(path, 0755);
    mark(&w);
    Editor_LiveEncodeAttach(&payload, 1, "", "");
    send_live(&w, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
    pump_for(200);
    check(w.model.state != TORIRSMAPED_LIVE_ATTACHED && strstr(w.model.message, "not launched")
              && strstr(w.model.message, "has not been built") && peer_count("\"start\"") == 0,
        "world: an old-layout live dir (pair/server, cache) is not launched on: press RUN");
    if( !strstr(w.model.message, "has not been built") )
        fprintf(stderr, "  status: %s\n", w.model.message);

    /* ---- the launch's revision, or no launch ---- */
    {
        struct ToriRSMapEdLaunchRev rev;
        check(!ToriRSMapEd_SetupLaunchRev(&setup, &rev, why, sizeof(why)) && strstr(why, "no [pack] revision"),
            "world launch rev: a pack revconfig without its revision is refused");
        /* RUN with the session down builds generation 1, and its launch is
         * refused: nothing is started on a guessed revision. */
        mark(&w);
        mock->command_count = 0;
        send_live(&w, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&w, &status, &step);
        check(at >= 0 && status != EDITOR_HOST_OK && strstr(w.model.run_message, "no [pack] revision")
                  && peer_count("\"start\"") == 0,
            "world launch: no revision, nothing started, the RUN says why");
        if( !strstr(w.model.run_message, "no [pack] revision") )
            fprintf(stderr, "  run: %s\n", w.model.run_message);
        snprintf(path, sizeof(path), "MAPED_PAIR_OUT=%s/pair/1 ", live);
        check(mock->command_count == 1 && strstr(mock->commands[0], path) && !strstr(mock->commands[0], "MAPED_LIVE_")
                  && !strstr(mock->commands[0], "MAPED_PAIR_PREVIOUS"),
            "world: the first build writes generation 1, from nothing (no generation before it)");
        if( mock->command_count != 1 || !strstr(mock->commands[0], path) )
            fprintf(stderr, "  command: %s\n", mock->command_count ? mock->commands[0] : "(none)");
        snprintf(path, sizeof(path), "%s/pair/server", live);
        check(access(path, F_OK) != 0, "world: the old layout's pair/server is deleted");
        snprintf(path, sizeof(path), "%s/cache", live);
        check(access(path, F_OK) == 0, "world: and <live>/cache, a tree session's name, is left");
        snprintf(path, sizeof(path), "%s/pair/generations.ini", live);
        {
            size_t size;
            char* text = slurp(path, &size);
            check(text && strstr(text, "last = 1\n") && strstr(text, "built = 1\n"),
                "world: generations.ini: last 1, built 1");
            free(text);
        }
        /* What the build would have written, so the sweeps have something
         * to keep or delete. */
        make_generation(live, 1);

        snprintf(path, sizeof(path), "%s/pack/tw/pack_revconfig_tw.ini", content);
        write_text(path, "[pack]\nrevision = 243\nepoch = dat2\n\n[sources]\nrev = osrs243 ; the profile\n"
                         "configs = configs/osrs243 configs/tw\n");
        snprintf(server_revconfig, sizeof(server_revconfig), "%s/pack/tw/server_revconfig_tw.ini", content);
        check(!ToriRSMapEd_SetupLaunchRev(&setup, &rev, why, sizeof(why)) && strstr(why, "no server revconfig")
                  && strstr(why, server_revconfig),
            "world launch rev: a world without its server revconfig is refused");
        mark(&w);
        Editor_LiveEncodeAttach(&payload, 1, "", "");
        send_live(&w, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
        pump_for(200);
        check(w.model.state == TORIRSMAPED_LIVE_FAILED && strstr(w.model.message, "no server revconfig")
                  && peer_count("\"start\"") == 0,
            "world launch: no server revconfig, nothing started (it would boot on the wrong wire)");

        write_text(server_revconfig, "[server]\npack_revconfig = pack_revconfig_tw.ini\nwire = osrs243\n");
        check(ToriRSMapEd_SetupLaunchRev(&setup, &rev, why, sizeof(why)) && strcmp(rev.rev, "osrs243") == 0
                  && strcmp(rev.revision, "243") == 0 && strcmp(rev.server_revconfig, server_revconfig) == 0,
            "world launch rev: [sources] rev, [pack] revision and the server revconfig beside them");
    }

    /* ---- RUN with the session down: launched on the world's revconfigs ---- */
    mark(&w);
    mock->command_count = 0;
    send_live(&w, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&w, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE
              && strstr(w.model.run_message, "the session was not up: launched it"),
        "world: RUN with the session down builds and launches it");
    if( at < 0 || status != EDITOR_HOST_OK )
        fprintf(stderr, "  run: %s\n", w.model.run_message);
    snprintf(path, sizeof(path), "MAPED_PAIR_OUT=%s/pair/2 MAPED_PAIR_PREVIOUS=%s/pair/1 ", live, live);
    check(mock->command_count == 1 && strstr(mock->commands[0], path),
        "world: RUN's build is the world's pair, into a new generation (2) following the last good one (1)");
    if( mock->command_count != 1 || !strstr(mock->commands[0], path) )
        fprintf(stderr, "  command: %s\n", mock->command_count ? mock->commands[0] : "(none)");
    check(wait_state(&w, TORIRSMAPED_LIVE_ATTACHED, 15000) && w.model.launched, "world: the launched session attached");
    make_generation(live, 2);
    peer_last("\"start\"", line, sizeof(line));
    snprintf(path, sizeof(path), "\"argv\": [\"%d\", \"--rev\", \"osrs243\"]", port);
    check(strstr(line, path) != NULL, "world launch: torirsserver <port> --rev <the world's [sources] rev>");
    snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_REVCONFIG\": \"%s\"", server_revconfig);
    check(strstr(line, path) != NULL, "world launch: TORIRSSERVER_SERVER_REVCONFIG is the world's server revconfig");
    if( !strstr(line, path) )
        fprintf(stderr, "  start: %s\n", line);
    snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_CACHE\": \"%s/pair/2/server\"", live);
    snprintf(why, sizeof(why), "\"TORIRSSERVER_CACHE\": \"%s/pair/2/client\"", live);
    check(strstr(line, path) != NULL && strstr(line, why) != NULL && strstr(line, "TORIRSSERVER_PACK_DIR") == NULL,
        "world launch: the server boots generation 2's server and client caches, not a server pack");
    if( !strstr(line, path) || !strstr(line, why) )
        fprintf(stderr, "  start: %s\n", line);
    check(strstr(w.model.message, "running generation 2") != NULL, "world launch: the status names the generation");
    snprintf(path, sizeof(path), "%s/pair/1", live);
    check(access(path, F_OK) != 0, "world: generation 1 (built, never run, not the newest) is deleted");
    pump_for(300);
    snprintf(path, sizeof(path), "%s.js5", g_peer_log);
    check(access(path, F_OK) != 0, "world launch: no js5_server (the game server's own JS5 serves the generation)");

    /* The play client logs in. */
    snprintf(line, sizeof(line), "join %s", user);
    Editor_LiveEncodeCheat(&payload, "", line);
    send_live(&w, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    {
        int64_t const deadline = now_ms() + 8000;
        while( w.model.play_state != TORIRSMAPED_PLAY_ONLINE && now_ms() < deadline )
        {
            pump();
            usleep(5000);
        }
    }
    check(w.model.play_state == TORIRSMAPED_PLAY_ONLINE && w.model.play_starts == 1, "world: the play client is on");
    if( w.model.play_state != TORIRSMAPED_PLAY_ONLINE || w.model.play_starts != 1 )
        fprintf(stderr, "  play: state %u, %u start(s): %s\n", w.model.play_state, w.model.play_starts,
            w.model.play_message);
    first_pid = w.model.play_pid;
    {
        size_t size;
        char* recorded;
        snprintf(path, sizeof(path), "%s.play", g_peer_log);
        recorded = slurp(path, &size);
        snprintf(line, sizeof(line), "--js5-port %d ", port);
        check(recorded && strstr(recorded, line),
            "world play: the play client's JS5 is the game port (the generation the world runs)");
        free(recorded);
    }

    /* ---- RESTART_NEEDED from a world's server: nothing applied ---- */
    Editor_LiveEncodeCheat(&payload, "", "restartpairnext");
    send_live(&w, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    check(wait_peer("\"line\": \"restartpairnext\"", 1, 3000), "world: the peer will ask for a restart");
    mark(&w);
    send_live(&w, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&w, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_REFUSED && step == TORIRSMAPED_RUN_STEP_RESTART,
        "world restart: the RUN ends RUN_STEP_RESTART, not done");
    if( step != TORIRSMAPED_RUN_STEP_RESTART )
        fprintf(stderr, "  run: status %u step %u: %s\n", status, step, w.model.run_message);
    check(peer_count("\"reload\"") == 1, "world restart: the reload was sent");
    peer_last("\"reload\"", line, sizeof(line));
    snprintf(path, sizeof(path), "\"server_dir\": \"%s/pair/3/server\", \"client_dir\": \"%s/pair/3/client\"", live,
        live);
    check(strstr(line, path) != NULL && strstr(line, "\"well_formed\": true") != NULL,
        "world restart: the reload names generation 3's folders (control version 2)");
    if( !strstr(line, path) )
        fprintf(stderr, "  reload: %s\n", line);
    make_generation(live, 3);
    pump_for(100);
    snprintf(path, sizeof(path), "%s/pair/2", live);
    check(access(path, F_OK) == 0, "world restart: generation 2, which the server still runs, is kept");
    check(w.model.pending_archives == 1, "world restart: the pending set is kept (the build's archive)");
    check(w.model.restart_count == 2 && strstr(w.model.restart[0], "the field registers (`fields`) changed: ")
              && strstr(w.model.restart[1], "config kind 9 changed"),
        "world restart: the server's reasons reach the client, every one");
    check(strstr(w.model.run_message, "nothing applied") && strstr(w.model.run_message, "Restart world"),
        "world restart: the RUN message says nothing was applied and names Restart world");
    {
        char said[EDITOR_LIVE_OUTCOME_MAX];
        int found = 0;
        check(Editor_LiveRunOutcomeLine(&w.model, 9, NULL, said, sizeof(said)) == EDITOR_LIVE_RUN_NOT_APPLIED
                  && strncmp(said, "Submit applied nothing: ", 24) == 0
                  && strstr(said, "must restart on the new build for: the field registers (`fields`) changed (+1 "
                                  "more). Press Restart world.")
                         != NULL,
            "outcome: a world's RUN that applied nothing says so, its reason and Restart world");
        if( !strstr(said, "Press Restart world") )
            fprintf(stderr, "  said: %s\n", said);
        for( int i = 0; i < w.model.log_count && i < 8; i++ )
        {
            const char* text = Editor_LiveLogLine(&w.model, i);
            if( text && strstr(text, "restart needed: config kind 9 changed") )
                found++;
            if( text && strstr(text, "restart needed: the field registers") )
                found++;
        }
        check(found == 2, "world restart: every reason is a log row");
    }
    check(w.model.play_starts == 1 && w.model.play_pid == first_pid && pid_alive(first_pid),
        "world restart: the play client is left alone (nothing changed on the server)");
    {
        /* A dialled server's sentence is the user's restart to make. */
        static struct Editor_LiveModel copy;
        char said[EDITOR_LIVE_OUTCOME_MAX];
        copy = w.model;
        copy.launched = 0;
        snprintf(copy.restart[0], sizeof(copy.restart[0]), "%s", "the `stat` name table changed: read at boot");
        copy.restart_count = 3;
        check(Editor_LiveRunOutcomeLine(&copy, 9, NULL, said, sizeof(said)) == EDITOR_LIVE_RUN_NOT_APPLIED
                  && strstr(said, "for: the `stat` name table changed (+2 more). Restart it, then Attach again.")
                         != NULL,
            "outcome: a dialled world server: the first reason whole, how many more, restart it there");
        if( !strstr(said, "Attach again.") )
            fprintf(stderr, "  said: %s\n", said);
    }

    /* ---- Restart world: the controlled restart (Editor_Live_RestartWorld) ----
     * A player on the server first: it is announced to, saved, and seen back
     * at the tile it left (the peer "saves" it across its restart). */
    Editor_LiveEncodeCheat(&payload, "Zezima", "join Zezima");
    send_live(&w, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    pump_for(1500);
    mark(&w);
    Editor_LiveEncodeRestartWorld(&payload);
    send_live(&w, TORIRSMAPED_REQ_LIVE_RESTART, &payload);
    check(wait_peer("\"req\": \"restart\"", 1, 5000), "world restart: the server is asked to restart (CTL_RESTART)");
    {
        int64_t const deadline = now_ms() + 30000;
        char said[EDITOR_LIVE_OUTCOME_MAX + 64];
        while( !Editor_LiveRestartOutcomeLine(&w.model, 1, said, sizeof(said)) && now_ms() < deadline )
        {
            pump();
            usleep(5000);
        }
        check(strncmp(said, "Restart world: done in ", 23) == 0 && strstr(said, "1 of 1 player(s) back, 1 at the tile")
                  && strstr(said, " at 3222,3218,0)"),
            "world restart: its outcome: the player is back at the tile it left, with the time it took");
        fprintf(stderr, "  restart: %s\n", said);
    }
    check(w.model.state == TORIRSMAPED_LIVE_ATTACHED && w.model.launched,
        "world restart session: the server came back on the session's build");
    check(!pid_alive(first_pid), "world restart session: the old play client stopped with the session");
    pump_for(200);
    check(peer_count("\"start\"") == 2, "world restart session: the game server was started again");
    peer_last("\"start\"", line, sizeof(line));
    snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_REVCONFIG\": \"%s\"", server_revconfig);
    snprintf(why, sizeof(why), "\"TORIRSSERVER_SERVER_CACHE\": \"%s/pair/3/server\"", live);
    check(strstr(line, path) != NULL && strstr(line, why),
        "world restart session: it boots the RUN's generation (3), with the world's server revconfig");
    snprintf(path, sizeof(path), "%s/pair/2", live);
    check(access(path, F_OK) != 0 && strstr(w.model.message, "generation 3 runs"),
        "world restart session: generation 3 runs; generation 2 (its server stopped) is deleted");
    check(w.model.pending_squares == 0 && w.model.pending_spawns == 0 && w.model.pending_archives == 0,
        "world restart session: its boot applied the build: nothing pending");
    {
        int found = 0;
        for( int i = 0; i < w.model.log_count && i < 16; i++ )
        {
            const char* text = Editor_LiveLogLine(&w.model, i);
            if( text && strstr(text, "booted on the RUN's new build") )
                found = 1;
        }
        check(found, "world restart session: the log says the restart applied what the reload could not");
    }
    {
        int64_t const deadline = now_ms() + 8000;
        while( (w.model.play_pid <= 0 || w.model.play_pid == first_pid) && now_ms() < deadline )
        {
            pump();
            usleep(5000);
        }
    }
    check(w.model.play_starts == 2 && w.model.play_pid > 0 && w.model.play_pid != first_pid
              && pid_alive(w.model.play_pid),
        "world restart session: the play client comes back");

    /* The next RUN reloads what it built since, and is done. */
    mark(&w);
    send_live(&w, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&w, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE && w.model.pending_archives == 0,
        "world: a RUN after the restart reloads and is done");
    check(strstr(w.model.run_message, "the game server runs generation 4") != NULL,
        "world: the RUN switched the server to its generation (4) and says so");
    if( !strstr(w.model.run_message, "generation 4") )
        fprintf(stderr, "  run: %s\n", w.model.run_message);
    make_generation(live, 4);
    snprintf(path, sizeof(path), "%s/pair/3", live);
    check(access(path, F_OK) != 0, "world: after the reload applied, the generation before it (3) is deleted");

    /* ---- a failed build: the session keeps generation 4 ---- */
    {
        static const char* const failed_lines[] = { "== world pair tw -> live/pair",
            "torirspack: /x/pair/5/client: already holds a cache: a build writes a fresh one",
            "mingw32-make[1]: *** [C:/repo/src/maped/live-editor.mk:160: maped-world-pair] Error 1",
            "mingw32-make: *** [makefile:1: maped-run-build] Error 2" };
        char said[EDITOR_LIVE_OUTCOME_MAX + 64];
        mock->scripts[TORIRSMAPED_BUILD_RUN].lines = failed_lines;
        mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 4;
        mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_BAKE_FAILED;
        mark(&w);
        send_live(&w, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&w, &status, &step);
        check(at >= 0 && status != EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_BUILD,
            "world failed build: the RUN stops at the build");
        check(strstr(w.model.run_message, "torirspack: /x/pair/5/client: already holds a cache") != NULL
                  && strstr(w.model.run_message, "generation 5") != NULL
                  && strstr(w.model.run_message, "keeps generation 4") != NULL
                  && strstr(w.model.run_message, "Error 1") == NULL,
            "world failed build: the message is torirspack's reason, not make's Error tail, and names what runs");
        if( !strstr(w.model.run_message, "already holds") || strstr(w.model.run_message, "Error 1") )
            fprintf(stderr, "  run: %s\n", w.model.run_message);
        snprintf(path, sizeof(path), "%s/pair/5", live);
        check(access(path, F_OK) != 0, "world failed build: its generation's folder is gone");
        snprintf(path, sizeof(path), "%s/pair/4", live);
        check(access(path, F_OK) == 0 && w.model.state == TORIRSMAPED_LIVE_ATTACHED,
            "world failed build: generation 4 is kept and the session runs on");
        /* Restart world after it: relaunched on the last good generation. */
        mark(&w);
        send_live(&w, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
        Editor_LiveEncodeAttach(&payload, 1, "", "");
        send_live(&w, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
        pump();
        check(strstr(w.model.message, "launched on generation 4, the last good build") != NULL,
            "world failed build: Restart world relaunches on generation 4 and says it is the last good build");
        if( !strstr(w.model.message, "the last good build") )
            fprintf(stderr, "  status: %s\n", w.model.message);
        (void)said;
        check(wait_state(&w, TORIRSMAPED_LIVE_ATTACHED, 15000), "world failed build: the relaunch settles (attached)");
        peer_last("\"start\"", line, sizeof(line));
        snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_CACHE\": \"%s/pair/4/server\"", live);
        check(strstr(line, path) != NULL, "world failed build: the restarted server boots generation 4");
        mock->scripts[TORIRSMAPED_BUILD_RUN].lines = run_lines;
        mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 2;
        mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_OK;
    }

    /* ---- the scopes and outcomes on a world ---- */
    {
        char text[512];
        uint32_t id;
        /* Scripts only with nothing else pending: the same pair build, the
         * rs2 documents saved, applied live. */
        mark(&w);
        send_submit(&w, TORIRSMAPED_SUBMIT_SCRIPTS, TORIRSMAPED_SUBMIT_FROM_DEBUGGER, 0, 41);
        at = submit_wait(&w, 0, TORIRSMAPED_SUBMIT_DONE, 20000);
        if( at >= 0 )
            submit_message(&w.facts[at], text, sizeof(text));
        check(at >= 0 && fact_u32(&w.facts[at], 6) == TORIRSMAPED_SUBMIT_LIVE && strstr(text, "(scripts only) applied live")
                  && fact_u32(&w.facts[at], 3) == TORIRSMAPED_SUBMIT_FROM_DEBUGGER,
            "world scripts only: built and applied live, from the debugger");
        fprintf(stderr, "  submit: %s\n", at >= 0 ? text : "(none)");
        /* A spawn saved and not submitted: scripts only would leave it out. */
        add_spawn(&w, 3211);
        conn_send(&w, TORIRSMAPED_REQ_SAVE_ALL, NULL);
        pump_for(200);
        mark(&w);
        send_submit(&w, TORIRSMAPED_SUBMIT_SCRIPTS, TORIRSMAPED_SUBMIT_FROM_DEBUGGER, 0, 42);
        at = submit_wait(&w, 0, TORIRSMAPED_SUBMIT_DONE, 5000);
        if( at >= 0 )
            submit_message(&w.facts[at], text, sizeof(text));
        check(at >= 0 && fact_u32(&w.facts[at], 6) == TORIRSMAPED_SUBMIT_HANDED_BACK && strstr(text, "spawns ")
                  && strstr(text, "saved since the last Submit") && count_facts(&w, TORIRSMAPED_FACT_RUN_DONE) == 0,
            "world scripts only: a saved spawn not yet submitted hands the request back, naming it; no step ran");
        fprintf(stderr, "  submit: %s\n", at >= 0 ? text : "(none)");
        /* Restart needed, with the restart asked for: the world restarts on
         * the build and the Submit ends applied by it. */
        Editor_LiveEncodeCheat(&payload, "Zezima", "restartpairnext");
        send_live(&w, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
        pump_for(200);
        mark(&w);
        send_submit(&w, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_AGENT, TORIRSMAPED_SUBMIT_FLAG_AUTO_RESTART, 43);
        at = submit_wait(&w, 0, TORIRSMAPED_SUBMIT_APPLYING, 20000);
        id = at >= 0 ? fact_u32(&w.facts[at], 0) : 0;
        at = submit_wait(&w, id, TORIRSMAPED_SUBMIT_DONE, 40000);
        if( at >= 0 )
            submit_message(&w.facts[at], text, sizeof(text));
        check(at >= 0 && fact_u32(&w.facts[at], 6) == TORIRSMAPED_SUBMIT_RESTARTED && strstr(text, "applied by a restart")
                  && strstr(text, "restart: done in "),
            "world restart needed + restart: the world restarted on the build, players back; applied by the restart");
        fprintf(stderr, "  submit: %s\n", at >= 0 ? text : "(none)");
        check(w.model.pending_spawns == 0 && w.model.state == TORIRSMAPED_LIVE_ATTACHED,
            "world restart needed + restart: its boot applied the build (the saved spawn too): nothing pending");
        /* Restart needed, no restart asked: it says so and keeps the set. */
        Editor_LiveEncodeCheat(&payload, "Zezima", "restartpairnext");
        send_live(&w, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
        pump_for(200);
        add_spawn(&w, 3212);
        mark(&w);
        send_submit(&w, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_AGENT, 0, 44);
        at = submit_wait(&w, 0, TORIRSMAPED_SUBMIT_DONE, 20000);
        if( at >= 0 )
            submit_message(&w.facts[at], text, sizeof(text));
        check(at >= 0 && fact_u32(&w.facts[at], 6) == TORIRSMAPED_SUBMIT_RESTART_NEEDED && strstr(text, "applied NOTHING")
                  && strstr(text, "the field registers") && w.model.pending_spawns == 1,
            "world restart needed: nothing applied, it names what forced it, and the set stays pending");
        fprintf(stderr, "  submit: %s\n", at >= 0 ? text : "(none)");
        /* A scripts-only request now: the build is not what runs. */
        mark(&w);
        send_submit(&w, TORIRSMAPED_SUBMIT_SCRIPTS, TORIRSMAPED_SUBMIT_FROM_COMMAND_LINE, 0, 45);
        at = submit_wait(&w, 0, TORIRSMAPED_SUBMIT_DONE, 5000);
        if( at >= 0 )
            submit_message(&w.facts[at], text, sizeof(text));
        check(at >= 0 && fact_u32(&w.facts[at], 6) == TORIRSMAPED_SUBMIT_FAILED,
            "world scripts only after a restart-needed build: refused to the command line with the list");
        /* Restart world settles it. */
        mark(&w);
        Editor_LiveEncodeRestartWorld(&payload);
        send_live(&w, TORIRSMAPED_REQ_LIVE_RESTART, &payload);
        {
            int64_t const deadline = now_ms() + 30000;
            char said[EDITOR_LIVE_OUTCOME_MAX + 64];
            said[0] = '\0';
            /* The last restart's sentence is still the status message until
             * this one's first step replaces it. */
            while( !strstr(w.model.message, "announces") && now_ms() < deadline )
            {
                pump();
                usleep(2000);
            }
            while( !Editor_LiveRestartOutcomeLine(&w.model, 1, said, sizeof(said)) && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
            check(strncmp(said, "Restart world: done", 19) == 0 && w.model.pending_spawns == 0,
                "world: Restart world boots the build; nothing pending");
        }
    }

    /* ---- a game server older than the pair folders: refused, loudly ---- */
    {
        char said[EDITOR_LIVE_OUTCOME_MAX + 64];
        setenv("MOCK_PEER_CTL_MAX", "1", 1);
        mark(&w);
        send_live(&w, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
        Editor_LiveEncodeAttach(&payload, 1, "", "");
        send_live(&w, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
        check(wait_state(&w, TORIRSMAPED_LIVE_FAILED, 15000)
                  && strstr(w.model.message, "speaks control version 1, this editor 3") != NULL,
            "world: a version-1 game server is refused, saying so (it would reload the folder it booted)");
        if( !strstr(w.model.message, "control version 1") )
            fprintf(stderr, "  status: %s\n", w.model.message);
        (void)said;
        unsetenv("MOCK_PEER_CTL_MAX");
    }

    mark(&w);
    send_live(&w, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
    pump();
    g_conn_count--;
    ToriRSMapEd_SessionFree(&w.session);
    ToriRSMapEd_Close(maped);
    free(maped);

    /* ---- another editor server on the same live dir goes on numbering ---- */
    {
        static struct conn again;
        unsigned last = 0;
        unsigned built = 0;
        char want[1400];
        /* Where the numbering stands (the Submit tests above built several):
         * the newest built one's folder as a real build leaves it. */
        snprintf(path, sizeof(path), "%s/pair/generations.ini", live);
        {
            FILE* file = fopen(path, "rb");
            char row[128];
            while( file && fgets(row, sizeof(row), file) )
            {
                (void)sscanf(row, " last = %u", &last);
                (void)sscanf(row, " built = %u", &built);
            }
            if( file )
                fclose(file);
        }
        make_generation(live, (int)built);
        maped = calloc(1, sizeof(*maped));
        assert(maped);
        ToriRSMapEd_Open(maped, content, repo_root);
        mock->command_count = 0;
        ToriRSMapEd_BuildRunnerMock(&runner, mock);
        check(ToriRSMapEd_BindSetup(maped, &setup), "world again: session bound");
        ToriRSMapEd_SetBuildRunner(maped, &runner);
        conn_open(&again, maped);
        g_conns[g_conn_count++] = &again;
        hello(&again);
        check(wait_fact(&again, TORIRSMAPED_FACT_HELLO, 2000) >= 0, "world again: HELLO");
        pump_for(100);
        snprintf(path, sizeof(path), "%s/pair/%u", live, built);
        check(built > 0 && access(path, F_OK) == 0, "world again: the newest built generation is kept at start");
        mark(&again);
        Editor_LiveEncodeBuild(&payload, TORIRSMAPED_BUILD_PACKS);
        send_live(&again, TORIRSMAPED_REQ_BUILD, &payload);
        check(wait_fact(&again, TORIRSMAPED_FACT_BUILD_DONE, 3000) >= 0, "world again: BUILD packs done");
        snprintf(want, sizeof(want), "MAPED_PAIR_OUT=%s/pair/%u MAPED_PAIR_PREVIOUS=%s/pair/%u ", live, last + 1, live,
            built);
        check(mock->command_count == 1 && strstr(mock->commands[0], want),
            "world again: a restarted editor server's next build is the next number, following the newest built");
        if( mock->command_count != 1 || !strstr(mock->commands[0], want) )
            fprintf(stderr, "  command: %s\n", mock->command_count ? mock->commands[0] : "(none)");
        g_conn_count--;
        ToriRSMapEd_SessionFree(&again.session);
        ToriRSMapEd_Close(maped);
        free(maped);
    }
    free(mock);
    Editor_AllocSetPackRevconfig(NULL);
    Editor_AllocSetActiveWorld(NULL);
}

/**
 * A Submit that arrives while something else holds the steps waits, says
 * what for, and starts by itself when that ends -- never silently "queued"
 * (seen on Windows: the first Submit of a session sat at "queued" through
 * the session's first pair build, which takes many minutes there):
 *   - a session's own first pair build: the job waits for it AND for the
 *     boot step after it (the session starts its game server first; the two
 *     never launch it at once), says "waiting for the first build ...", and
 *     starts once the boot step is done, without another press;
 *   - a manual BUILD: "waiting for the packs build in flight", then it runs.
 * The mock's RUN fails at its build, so nothing is launched.
 */
static void
session_boot_submit_checks(
    const char* scratch,
    const char* fake_script,
    const char* repo_root)
{
    char root[1024];
    char content[1100];
    char live[1100];
    char path[1200];
    char message[600];
    struct ToriRSMapEd* maped;
    struct ToriRSMapEdSessionSetup setup;
    struct ToriRSMapEdBuildMock* mock;
    struct ToriRSMapEdBuildRunner runner;
    struct ToriRSMapEdLiveLink link;
    struct ToriRSMapEdSessionInfo info;
    struct ToriRSMapEdBuf payload;
    static struct conn s;
    static const char* const lines[] = { "== packs: ok" };
    int at;
    int first_run = -1;
    int packs_at = -1;

    memset(&payload, 0, sizeof(payload));
    snprintf(root, sizeof(root), "%s/session_boot", scratch);
    snprintf(content, sizeof(content), "%s/content", root);
    snprintf(live, sizeof(live), "%s/live", root);
    mkdir(root, 0755);
    mkdir(content, 0755);
    snprintf(path, sizeof(path), "%s/maps", content);
    mkdir(path, 0755);
    mkdir(live, 0755);

    maped = calloc(1, sizeof(*maped));
    assert(maped);
    ToriRSMapEd_Open(maped, content, repo_root);
    ToriRSMapEd_SetupDefaults(&setup, repo_root, content, live);
    /* Launchable (a server binary named), so the session's boot step builds
     * its first pair; it never gets as far as starting it. */
    snprintf(setup.server_bin, sizeof(setup.server_bin), "%s", fake_script);
    setup.js5_bin[0] = '\0';
    setup.io_bin[0] = '\0';
    setup.play_bin[0] = '\0';
    setup.game_port = free_port();
    setup.js5_port = setup.game_port + 1;
    mock = calloc(1, sizeof(*mock));
    assert(mock);
    mock->setup = setup;
    /* The first pair build: slow (a poll per pump), as a world build is. */
    mock->scripts[TORIRSMAPED_BUILD_PACKS].lines = lines;
    mock->scripts[TORIRSMAPED_BUILD_PACKS].line_count = 1;
    mock->scripts[TORIRSMAPED_BUILD_PACKS].status = EDITOR_HOST_OK;
    mock->scripts[TORIRSMAPED_BUILD_PACKS].idle_polls = 60;
    mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_IO_ERROR;
    ToriRSMapEd_BuildRunnerMock(&runner, mock);
    check(ToriRSMapEd_BindSetup(maped, &setup), "session boot: session bound");
    ToriRSMapEd_SetBuildRunner(maped, &runner);
    check(ToriRSMapEd_LiveLinkNative(&link, &setup), "session boot: native link");
    ToriRSMapEd_SetLiveLink(maped, &link);

    memset(&info, 0, sizeof(info));
    snprintf(info.world, sizeof(info.world), "sb");
    snprintf(info.repo_root, sizeof(info.repo_root), "%s", repo_root);
    snprintf(info.content_root, sizeof(info.content_root), "%s", content);
    snprintf(info.dir, sizeof(info.dir), "%s/session", root);
    mkdir(info.dir, 0755);
    ToriRSMapEd_SessionAttach(maped, &info);

    conn_open(&s, maped);
    g_conns[g_conn_count++] = &s;
    hello(&s);
    pump();

    /* The session's boot step starts the first pair build. */
    ToriRSMapEd_SessionService(maped);
    check(mock->command_count == 1 && mock->command_whats[0] == TORIRSMAPED_BUILD_PACKS,
        "session boot: the first pair builds when the session opens");

    mark(&s);
    send_submit(&s, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_WINDOW, 0, 0);
    pump();
    ToriRSMapEd_SessionService(maped);
    pump();
    at = submit_find(&s, 0, TORIRSMAPED_SUBMIT_QUEUED);
    message[0] = '\0';
    if( at >= 0 )
        submit_message(&s.facts[at], message, sizeof(message));
    check(at >= 0 && strstr(message, "is queued: waiting for the first build of this revconfig's pair"),
        "session boot: a Submit during the first pair build says it waits for that build");
    if( !strstr(message, "waiting for the first build") )
        fprintf(stderr, "  got: %s\n", message);
    check(s.model.submit_state == TORIRSMAPED_SUBMIT_QUEUED && submit_find(&s, 0, TORIRSMAPED_SUBMIT_BUILDING) < 0,
        "session boot: and does not start beside it");

    /* Nobody presses anything again: the build ends, the boot step runs,
     * and the job starts by itself. */
    {
        int64_t const deadline = now_ms() + 30000;
        while( submit_find(&s, 0, TORIRSMAPED_SUBMIT_BUILDING) < 0 && now_ms() < deadline )
        {
            pump();
            ToriRSMapEd_SessionService(maped);
            usleep(1000);
        }
    }
    for( int i = 0; i < mock->command_count; i++ )
    {
        if( mock->command_whats[i] == TORIRSMAPED_BUILD_PACKS && packs_at < 0 )
            packs_at = i;
        if( mock->command_whats[i] == TORIRSMAPED_BUILD_RUN && first_run < 0 )
            first_run = i;
    }
    check(submit_find(&s, 0, TORIRSMAPED_SUBMIT_BUILDING) >= 0 && packs_at == 0 && first_run == 1,
        "session boot: the waiting Submit starts by itself once the first pair is built, after it");
    (void)submit_wait(&s, 0, TORIRSMAPED_SUBMIT_DONE, 10000);

    /* A manual BUILD holds it too, and says so. */
    mark(&s);
    mock->scripts[TORIRSMAPED_BUILD_PACKS].idle_polls = 30;
    Editor_LiveEncodeBuild(&payload, TORIRSMAPED_BUILD_PACKS);
    send_live(&s, TORIRSMAPED_REQ_BUILD, &payload);
    pump();
    send_submit(&s, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_COMMAND_LINE, 0, 0);
    pump();
    at = submit_find(&s, 0, TORIRSMAPED_SUBMIT_QUEUED);
    message[0] = '\0';
    if( at >= 0 )
        submit_message(&s.facts[at], message, sizeof(message));
    check(at >= 0 && strstr(message, "waiting for the packs build in flight"),
        "queue: a Submit beside a manual BUILD says it waits for that build");
    if( !strstr(message, "waiting for the packs build in flight") )
        fprintf(stderr, "  got: %s\n", message);
    check(submit_wait(&s, 0, TORIRSMAPED_SUBMIT_BUILDING, 30000) >= 0,
        "queue: and starts by itself when that build ends");
    (void)submit_wait(&s, 0, TORIRSMAPED_SUBMIT_DONE, 10000);

    ToriRSMapEd_SessionFree(&s.session);
    g_conn_count = 0;
    ToriRSMapEd_Close(maped);
    free(maped);
    free(mock);
}

int
main(
    int argc,
    char** argv)
{
    const char* scratch;
    const char* peer_script;
    const char* fake_script;
    const char* repo_root;
    const char* play_script;
    char content[1024];
    char live[1024];
    char path[2048];
    char line[4096];
    struct ToriRSMapEd* maped;
    struct ToriRSMapEdSessionSetup setup;
    struct ToriRSMapEdBuildMock* mock;
    struct ToriRSMapEdBuildRunner runner;
    struct ToriRSMapEdLiveLink link;
    static struct conn a;
    static struct conn b;
    static struct conn ro;
    struct ToriRSMapEdBuf payload;
    int port;
    pid_t peer = -1;
    uint32_t status;
    uint32_t step;
    int at;

    if( argc != 6 )
    {
        fprintf(stderr, "usage: live_editor_test <scratch> <peer-script> <fake-server> <repo-root> <fake-play>\n");
        return 2;
    }
    scratch = argv[1];
    peer_script = argv[2];
    fake_script = argv[3];
    repo_root = argv[4];
    play_script = argv[5];
    signal(SIGPIPE, SIG_IGN);
    ToriMem_Init();
    /* The editor server starts its children through the host's spawner, as
     * the client and torirsmaped hand it theirs (torirs_maped_build.h). */
    ToriRSMapEd_SetSpawner(LaunchSessions_SystemSpawner());
    snprintf(content, sizeof(content), "%s/content", scratch);
    snprintf(live, sizeof(live), "%s/live", scratch);
    snprintf(g_peer_log, sizeof(g_peer_log), "%s/peer.log", scratch);
    setenv("MOCK_PEER_LOG", g_peer_log, 1);
    unsetenv("MOCK_PEER_TICKET");
    /* Open must not bind the native runner from the caller's environment:
     * empty is "no session" (unset means the repo's build/live/default). */
    setenv("TORIRSMAPED_LIVE_DIR", "", 1);
    memset(&payload, 0, sizeof(payload));

    /* ---- pure pieces ---------------------------------------------------- */
    {
        char why[4096];
        struct ToriRSMapEdSessionSetup inside;
        struct ToriRSMapEdBuildJob job;
        struct ToriRSMapEdBuildCommand command;
        char unit[256];
        int32_t focus[TORIRSMAPED_LIVE_FOCUS_VALUES];
        char name[32];
        int32_t squares[4] = { 50, 50, 51, 49 };

        ToriRSMapEd_SetupDefaults(&inside, repo_root, content, content);
        check(!ToriRSMapEd_SetupValid(&inside, why, sizeof(why)), "session: live dir == content dir refused");
        snprintf(inside.live_dir, sizeof(inside.live_dir), "%s/maps/live", content);
        check(!ToriRSMapEd_SetupValid(&inside, why, sizeof(why)), "session: live dir under the content dir refused");
        check(strstr(why, "inside the content tree") != NULL, "session: the refusal says why");
        ToriRSMapEd_SetupDefaults(&setup, repo_root, content, live);
        check(ToriRSMapEd_SetupValid(&setup, why, sizeof(why)), "session: a live dir beside the content tree is valid");
        {
            char user[16];
            char pass[24];
            char url[1024];
            snprintf(path, sizeof(path), "%s/src/torirs", repo_root);
            check(strcmp(setup.play_bin, path) == 0, "session: the play client defaults to src/torirs");
            check(strstr(setup.play_fixture, "fresh_lumbridge.ini") != NULL, "session: the play fixture is fresh_lumbridge");
            ToriRSMapEd_SetupPlayAccount(&setup, user, sizeof(user), pass, sizeof(pass));
            check(strcmp(user, "maped43620") == 0 && strcmp(pass, "lane43620run") == 0,
                "session: the play account is derived from the game port");
            ToriRSMapEd_SetupWebPlayUrl(&setup, url, sizeof(url));
            check(url[0] == '\0', "session: no web play URL without an io_server");
            snprintf(inside.io_manifest, sizeof(inside.io_manifest), "x.ini");
            ToriRSMapEd_SetupWebPlayUrl(&inside, url, sizeof(url));
            /* The page's manifest is the session's revision's (SetupDefaults). */
            snprintf(path, sizeof(path),
                "http://127.0.0.1:43622/?args=--manifest,manifests/manifest_%s.ini,"
                "--connect,127.0.0.1:43620,--user,maped43620,--pass,lane43620run",
                inside.rev);
            check(strstr(url, path) && strstr(url, "&ws=ws://127.0.0.1:43620/&js5_url=ws://127.0.0.1:43620/"),
                "session: the web play URL names io_server and the game port, whose JS5 serves the pair");
        }
        {
            /* What a launch states for a session that named no pack revconfig:
             * the pair of the tree's own revision (ToriRSMapEd_PairName), its
             * pack revconfig's revision and wire and its server revconfig;
             * nothing for a revision whose pack folder states none (it used to
             * guess 242), and nothing without a server revconfig. */
            struct ToriRSMapEdLaunchRev rev;
            struct ToriRSMapEdSessionSetup bare = setup;
            char dir[1300];
            snprintf(dir, sizeof(dir), "%s/pack", content);
            mkdir(content, 0755);
            mkdir(dir, 0755);
            snprintf(dir, sizeof(dir), "%s/pack/%s", content, setup.rev);
            mkdir(dir, 0755);
            snprintf(path, sizeof(path), "%s/pack_revconfig_%s.ini", dir, setup.rev);
            write_text(path, "[pack]\nrevision = 243\n[sources]\nrev = osrs243\n");
            check(strcmp(ToriRSMapEd_PairName(&setup), setup.rev) == 0,
                "pair name: a session that named no pack revconfig builds its revision's pair");
            check(!ToriRSMapEd_SetupLaunchRev(&setup, &rev, why, sizeof(why)) && strstr(why, "no server revconfig"),
                "launch rev: refused without the pair's server revconfig");
            snprintf(path, sizeof(path), "%s/server_revconfig_%s.ini", dir, setup.rev);
            write_text(path, "[wire]\n");
            check(ToriRSMapEd_SetupLaunchRev(&setup, &rev, why, sizeof(why)) && strcmp(rev.rev, "osrs243") == 0
                      && strcmp(rev.revision, "243") == 0 && strcmp(rev.server_revconfig, path) == 0,
                "launch rev: the pair's revision, its number and its server revconfig");
            snprintf(bare.rev, sizeof(bare.rev), "dev");
            check(!ToriRSMapEd_SetupLaunchRev(&bare, &rev, why, sizeof(why)) && strstr(why, "dev"),
                "launch rev: a revision with no pack folder is refused, not guessed");
        }
        /* This session must never start the real server or client: RUN with it
         * unattached is the "cannot launch" case. */
        setup.server_bin[0] = '\0';
        setup.play_bin[0] = '\0';

        /* Every session builds its pair (maped-world-pair): BUILD packs,
         * BUILD client cache and RUN name the same make target's outputs. */
        memset(&job, 0, sizeof(job));
        job.what = TORIRSMAPED_BUILD_PACKS;
        job.pair_generation = 1;
        check(ToriRSMapEd_BuildCommand(&setup, &job, &command), "command: packs");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        snprintf(path, sizeof(path),
            "make -C %s/src --no-print-directory maped-live-packs TORIRSSERVER_CONTENT_DIR=%s "
            "MAPED_PACK_REVCONFIG=%s TORIRSSERVER_CACHE_BASE=%s/cache.%s MAPED_PAIR_OUT=%s/pair/1 OBJVERIFY_SKIP=1",
            repo_root, content, setup.rev, repo_root, setup.rev, live);
        check(strcmp(line, path) == 0, "command: the packs make line is the pair's");
        if( strcmp(line, path) != 0 )
            fprintf(stderr, "  got  %s\n  want %s\n", line, path);
        job.what = TORIRSMAPED_BUILD_CLIENT_CACHE;
        job.squares = squares;
        job.square_count = 2;
        check(ToriRSMapEd_BuildCommand(&setup, &job, &command), "command: client cache");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        snprintf(path, sizeof(path), "MAPED_PAIR_OUT=%s/pair/1", live);
        check(strstr(line, " maped-client-cache ") && strstr(line, path) && !strstr(line, "MAPED_LIVE_CACHE")
                  && !strstr(line, "MAPED_MAP_ARCHIVES"),
            "command: the client cache is the pair's (no live cache, no map list)");
        job.what = TORIRSMAPED_BUILD_RUN;
        job.pair_generation = 2;
        job.pair_previous = 1;
        check(ToriRSMapEd_BuildCommand(&setup, &job, &command), "command: RUN's build");
        ToriRSMapEd_BuildCommandFormat(&command, line, sizeof(line));
        snprintf(path, sizeof(path), "MAPED_PAIR_OUT=%s/pair/2 MAPED_PAIR_PREVIOUS=%s/pair/1 ", live, live);
        check(strstr(line, " maped-run-build ") && strstr(line, path) && !strstr(line, "SERVPACK_OUT")
                  && strstr(line, " OBJVERIFY_SKIP=1"),
            "command: RUN's build follows the last generation and skips the object verifier");
        job.pair_previous = 0;
        /* 4 is reserved (the interface editor's CS2 compile until
         * 2026-11-09): no command exists for it, with or without the script
         * name an older window sends, so no runner ever starts one. */
        job.what = (enum ToriRSMapEdBuildWhat)4;
        check(!ToriRSMapEd_BuildCommand(&setup, &job, &command) && command.argc == 0,
            "command: the retired kind 4 has none");
        snprintf(job.quest, sizeof(job.quest), "%s", "bank_sort");
        check(!ToriRSMapEd_BuildCommand(&setup, &job, &command) && command.argc == 0,
            "command: nor with the script name it used to carry");
        job.quest[0] = '\0';

        mkdir(live, 0755);
        check(ToriRSMapEd_BuildLineUnit("compiled  server/scripts/a/b.rs2 — edited", unit, sizeof(unit))
                  && strcmp(unit, "server/scripts/a/b.rs2") == 0,
            "unit: an sscompile line");
        check(ToriRSMapEd_BuildLineUnit("cachepack: repacked varp — its files changed", unit, sizeof(unit))
                  && strcmp(unit, "varp") == 0,
            "unit: a cachepack line");
        check(!ToriRSMapEd_BuildLineUnit("Server pack: 1 type(s) repacked", unit, sizeof(unit)),
            "unit: a summary is not a unit");
        {
            static const char* const failed[] = { "== script pack (base) -> live/scripts",
                "compiled  server/scripts/a.rs2 — edited",
                "sscompile: quests/quest_wanted/configs/wanted.varp:4: varp9514 lacks clientcode",
                "build_packs: script pack failed", "make[1]: *** [torirsserver-packs] Error 1",
                "make: *** [torirsserver-packs] Error 2" };
            static const char* const quiet[] = { "== packs", "progress 50%", "make: *** [x] Error 2" };
            /* A Windows world RUN (2026-12-13): make's lines are mingw32-make's,
             * and one names a makefile line, read as a diagnostic before. */
            static const char* const windows[] = { "maped-world-pair: pack/torirs regenerated",
                "torirspack: C:/l/pair/server: already holds a cache: a build writes a fresh one",
                "mingw32-make[1]: *** [C:/r/src/maped/live-editor.mk:145: maped-world-pair] Error 1",
                "C:\\r\\toolchains\\mingw64\\bin\\mingw32-make.exe: *** [makefile:2: maped-run-build] Error 2" };
            static const char* const compiled[] = { "sscompile: compiling 3438 scripts",
                "server/scripts/torirs/q/q.rs2:12: error: unknown command mes2",
                "server/scripts/torirs/q/q.rs2:13: error: expected ';'", "sscompile: 2 error(s)",
                "make[1]: *** [torirsserver-scripts-torirs] Error 1" };
            char why[256];
            check(ToriRSMapEd_BuildFailureLine(failed, 6, why, sizeof(why))
                      && strcmp(why, "sscompile: quests/quest_wanted/configs/wanted.varp:4: varp9514 lacks clientcode")
                             == 0,
                "failure line: the failing tool's own line (sscompile), not a wrapper's summary or make's");
            check(ToriRSMapEd_BuildFailureLine(windows, 4, why, sizeof(why))
                      && strncmp(why, "torirspack: C:/l/pair/server: already holds a cache", 51) == 0,
                "failure line: torirspack's reason, not mingw32-make's Error tail");
            check(ToriRSMapEd_BuildFailureLine(compiled, 5, why, sizeof(why))
                      && strcmp(why, "server/scripts/torirs/q/q.rs2:12: error: unknown command mes2") == 0,
                "failure line: a compiler's first diagnostic");
            check(ToriRSMapEd_BuildFailureLine(failed, 3, why, sizeof(why)) && strstr(why, "wanted.varp"),
                "failure line: the compiler's line when it is the newest error");
            check(ToriRSMapEd_BuildFailureLine(quiet, 3, why, sizeof(why)) && strcmp(why, "progress 50%") == 0,
                "failure line: no error word, the newest real line");
            check(!ToriRSMapEd_BuildFailureLine(quiet, 1, why, sizeof(why)) && why[0] == '\0',
                "failure line: only banners, none");
        }
        {
            struct ToriRSMapEdBuildSink sink;
            memset(&sink, 0, sizeof(sink));
            sink.archive = changed_archive;
            g_changed_count = 0;
            check(ToriRSMapEd_BuildParseChanged("archive 2 16 varp\narchive 2 6 loc\n", 34, &sink) == 2
                      && g_changed_count == 2 && g_changed[0] == 2 && g_changed[1] == 16 && g_changed[3] == 6,
                "client.changed: two rows, (2,16) and (2,6)");
            check(ToriRSMapEd_BuildParseChanged("garbage\n", 8, &sink) == -1, "client.changed: refused");
        }
        ToriRSMapEd_LiveFocusPack("Zezima", -1, -1, -1, focus);
        check(ToriRSMapEd_LiveFocusName(focus, TORIRSMAPED_LIVE_FOCUS_VALUES, name, sizeof(name))
                  && strcmp(name, "Zezima") == 0,
            "live focus: the name round-trips");
        check(!ToriRSMapEd_LiveFocusName(focus, 3, name, sizeof(name)), "live focus: a short field refused");
        {
            uint32_t varps[8];
            check(Editor_LiveParseVarps("281, 1048,7", varps, 8) == 3 && varps[1] == 1048, "varps: parsed");
            check(Editor_LiveParseVarps("281 x", varps, 8) == -1, "varps: refused");
            Editor_LiveTeleCoord(3222, 3218, 0, name, sizeof(name));
            check(strcmp(name, "0_50_50_22_18") == 0, "tele coord: level_mx_mz_lx_lz");
        }
    }

    /* ---- the server, a test runner, the native link ------------------------- */
    /* ---- the content-tree lock: a dead holder's is taken, a live one named ---- */
    {
        pid_t dead = fork();
        FILE* lock;
        int status_dead = 0;
        assert(dead >= 0);
        if( dead == 0 )
            _exit(0);
        waitpid(dead, &status_dead, 0);
        snprintf(path, sizeof(path), "%s/.editor-session.lock", content);
        lock = fopen(path, "wb");
        assert(lock);
        fprintf(lock, "pid %ld\nsince %lld\ncmd /x/src/torirs --manifest crashed.ini\n", (long)dead,
            (long long)time(NULL) - 3600);
        fclose(lock);
    }
    maped = calloc(1, sizeof(*maped));
    assert(maped);
    ToriRSMapEd_Open(maped, content, repo_root);
    check(maped->writable, "lock: a lockfile whose pid no longer runs is taken (stale)");
    {
        FILE* lock = fopen(path, "rb");
        char text[512] = "";
        char want[64];
        if( lock )
        {
            size_t got = fread(text, 1, sizeof(text) - 1, lock);
            text[got] = '\0';
            fclose(lock);
        }
        snprintf(want, sizeof(want), "pid %ld\nsince ", (long)getpid());
        check(strncmp(text, want, strlen(want)) == 0 && strstr(text, "\ncmd ") != NULL,
            "lock: the new lockfile names this pid, a start time and a command line");
        check(maped->read_only_reason[0] == '\0', "lock: a writable server has no read-only reason");
    }
    check(!(maped->capabilities & TORIRSMAPED_CAP_BUILD), "no runner until one is bound");
    {
        /* A second server on the same tree: the holder (this process) is live,
         * so it serves read-only and names it -- in its HELLO and in RUN. */
        struct ToriRSMapEd* second = calloc(1, sizeof(*second));
        char want[160];
        assert(second);
        ToriRSMapEd_Open(second, content, repo_root);
        snprintf(want, sizeof(want), "is held by pid %ld (", (long)getpid());
        check(!second->writable && strstr(second->read_only_reason, want) && strstr(second->read_only_reason, content)
                  && strstr(second->read_only_reason, "since "),
            "lock: a live holder is reported by pid, command and start");
        if( !strstr(second->read_only_reason, want) )
            fprintf(stderr, "  reason: %s\n", second->read_only_reason);
        conn_open(&ro, second);
        g_conns[g_conn_count++] = &ro;
        hello(&ro);
        at = wait_fact(&ro, TORIRSMAPED_FACT_HELLO, 2000);
        check(at >= 0 && ro.facts[at].length > 16 && fact_u32(&ro.facts[at], 1) == 0, "lock: HELLO says read-only");
        if( at >= 0 && ro.facts[at].length > 16 )
        {
            struct ToriRSMapEdReader reader;
            char reason[1024];
            ToriRSMapEd_ReaderInit(&reader, ro.facts[at].data + 16, ro.facts[at].length - 16);
            ToriRSMapEd_GetString(&reader, reason, sizeof(reason));
            check(ToriRSMapEd_ReaderDone(&reader) && strstr(reason, want), "lock: HELLO carries who holds the tree");
        }
        mark(&ro);
        send_live(&ro, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&ro, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_LOCKED && step == TORIRSMAPED_RUN_STEP_SAVE
                  && strstr(ro.model.run_message, "read-only: ") && strstr(ro.model.run_message, want)
                  && strstr(ro.model.run_message, "run this window against the daemon"),
            "lock: a read-only RUN names the holder and what to do");
        if( !strstr(ro.model.run_message, want) )
            fprintf(stderr, "  run: %s\n", ro.model.run_message);
        g_conn_count--;
        ToriRSMapEd_SessionFree(&ro.session);
        ToriRSMapEd_Close(second);
        free(second);
        check(access(path, F_OK) == 0, "lock: the read-only server leaves the holder's lock alone");
    }
    mock = calloc(1, sizeof(*mock));
    assert(mock);
    mock->setup = setup;
    {
        static const char* const pack_lines[] = { "== script pack (base) -> live/scripts",
            "compiled  server/scripts/osrs243/areas/edited/scripts/live_test.rs2 — edited",
            "cachepack: repacked npc — its files changed", "== packs: ok" };
        static const char* const client_lines[] = { "Packing client configs from content",
            "cachepack: repacked varp — its files changed; archive 2/16 changed",
            "Client pack: 1 type(s) repacked, 19 reused" };
        static const uint32_t client_archives[] = { 2, 16 };
        mock->scripts[TORIRSMAPED_BUILD_PACKS].lines = pack_lines;
        mock->scripts[TORIRSMAPED_BUILD_PACKS].line_count = 4;
        mock->scripts[TORIRSMAPED_BUILD_PACKS].status = EDITOR_HOST_OK;
        mock->scripts[TORIRSMAPED_BUILD_CLIENT_CACHE].lines = client_lines;
        mock->scripts[TORIRSMAPED_BUILD_CLIENT_CACHE].line_count = 3;
        mock->scripts[TORIRSMAPED_BUILD_CLIENT_CACHE].status = EDITOR_HOST_OK;
        mock->scripts[TORIRSMAPED_BUILD_CLIENT_CACHE].archives = client_archives;
        mock->scripts[TORIRSMAPED_BUILD_CLIENT_CACHE].archive_count = 1;
        /* RUN's build: both halves in one job (-j2 interleaves their lines). */
        static const char* const run_lines[] = { "== script pack (base) -> live/scripts",
            "Packing client configs from content",
            "compiled  server/scripts/osrs243/areas/edited/scripts/live_test.rs2 — edited",
            "cachepack: repacked varp — its files changed; archive 2/16 changed",
            "cachepack: repacked npc — its files changed", "Client pack: 1 type(s) repacked, 19 reused",
            "== packs: ok" };
        mock->scripts[TORIRSMAPED_BUILD_RUN].lines = run_lines;
        mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 7;
        mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_OK;
        mock->scripts[TORIRSMAPED_BUILD_RUN].archives = client_archives;
        mock->scripts[TORIRSMAPED_BUILD_RUN].archive_count = 1;
    }
    ToriRSMapEd_BuildRunnerMock(&runner, mock);
    check(ToriRSMapEd_BindSetup(maped, &setup), "session bound");
    ToriRSMapEd_SetBuildRunner(maped, &runner);
    check(ToriRSMapEd_LiveLinkNative(&link, &setup), "native link available");
    ToriRSMapEd_SetLiveLink(maped, &link);
    check((maped->capabilities & TORIRSMAPED_CAP_BUILD) && (maped->capabilities & TORIRSMAPED_CAP_LIVE),
        "capabilities: build and live");

    conn_open(&a, maped);
    conn_open(&b, maped);
    g_conns[g_conn_count++] = &a;
    g_conns[g_conn_count++] = &b;
    hello(&a);
    hello(&b);
    at = wait_fact(&a, TORIRSMAPED_FACT_HELLO, 2000);
    check(at >= 0 && a.facts[at].length == 16
              && (fact_u32(&a.facts[at], 3) & (TORIRSMAPED_CAP_BUILD | TORIRSMAPED_CAP_LIVE))
                     == (TORIRSMAPED_CAP_BUILD | TORIRSMAPED_CAP_LIVE),
        "FACT_HELLO reports build and live");

    /* ---- BUILD alone ---------------------------------------------------------- */
    mark(&a);
    mark(&b);
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_BUILD_PACKS);
    send_live(&a, TORIRSMAPED_REQ_BUILD, &payload);
    at = wait_fact(&b, TORIRSMAPED_FACT_BUILD_DONE, 2000);
    check(at >= 0, "BUILD: the OTHER connection hears FACT_BUILD_DONE too");
    if( at >= 0 )
    {
        int lines = 0;
        for( int i = b.mark; i < at; i++ )
            lines += b.facts[i].type == TORIRSMAPED_FACT_BUILD_LINE;
        check(lines == 4, "BUILD: four FACT_BUILD_LINEs before the done");
        check(fact_u32(&b.facts[at], 0) == TORIRSMAPED_BUILD_PACKS && fact_u32(&b.facts[at], 1) == EDITOR_HOST_OK
                  && fact_u32(&b.facts[at], 2) == 2,
            "BUILD: done OK with two units (compiled + repacked)");
    }
    check(mock->command_count == 1 && mock->command_whats[0] == TORIRSMAPED_BUILD_PACKS,
        "BUILD: the runner was asked once, for packs");
    check(strstr(mock->commands[0], "maped-live-packs") && strstr(mock->commands[0], "MAPED_PAIR_OUT=")
              && strstr(mock->commands[0], live),
        "BUILD: the recorded command builds the session's pair into the live dir");
    check(b.model.last_build_status == 0 && b.model.last_build_units == 2 && b.model.log_count >= 5,
        "model: the build folded into the other window's model");

    /* BUILD while one runs: REFUSED, the running one unharmed. */
    mark(&a);
    mock->scripts[TORIRSMAPED_BUILD_PACKS].idle_polls = 30;
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_BUILD_PACKS);
    send_live(&a, TORIRSMAPED_REQ_BUILD, &payload);
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_BUILD_CLIENT_CACHE);
    send_live(&a, TORIRSMAPED_REQ_BUILD, &payload);
    pump();
    at = find_fact(&a, TORIRSMAPED_FACT_BUILD_DONE, a.mark);
    check(at >= 0 && fact_u32(&a.facts[at], 0) == TORIRSMAPED_BUILD_CLIENT_CACHE
              && fact_u32(&a.facts[at], 1) == EDITOR_HOST_REFUSED,
        "BUILD: a second build while one runs is REFUSED");
    {
        int64_t const deadline = now_ms() + 5000;
        at = -1;
        while( at < 0 && now_ms() < deadline )
        {
            pump();
            for( int i = a.mark; i < a.fact_count; i++ )
            {
                if( a.facts[i].type == TORIRSMAPED_FACT_BUILD_DONE
                    && fact_u32(&a.facts[i], 0) == TORIRSMAPED_BUILD_PACKS )
                    at = i;
            }
            usleep(2000);
        }
    }
    check(at >= 0 && fact_u32(&a.facts[at], 1) == EDITOR_HOST_OK, "BUILD: the slow build still finishes OK");
    mock->scripts[TORIRSMAPED_BUILD_PACKS].idle_polls = 0;
    ToriRSMapEd_PutU32(&payload, 99);
    mark(&a);
    send_live(&a, TORIRSMAPED_REQ_BUILD, &payload);
    at = wait_fact(&a, TORIRSMAPED_FACT_BUILD_DONE, 2000);
    check(at >= 0 && fact_u32(&a.facts[at], 1) == EDITOR_HOST_UNSUPPORTED, "BUILD: an unknown what is UNSUPPORTED");

    /* ---- RUN with no live server: builds, then stops at the reload ------------- */
    create_square(&a, "m60_60");
    add_spawn(&a, 3201);
    pump();
    mark(&a);
    mock->command_count = 0;
    send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&a, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_UNSUPPORTED && step == TORIRSMAPED_RUN_STEP_RELOAD,
        "RUN unattached: stops at the reload, UNSUPPORTED");
    check(strstr(a.model.run_message, "Launch the session first") != NULL,
        "RUN unattached, a session that cannot launch: \"Launch the session first\"");
    check(find_fact(&a, TORIRSMAPED_FACT_SAVED, a.mark) >= 0, "RUN unattached: it saved first");
    check(mock->command_count == 1 && mock->command_whats[0] == TORIRSMAPED_BUILD_RUN,
        "RUN unattached: one build, packs and client cache at once");
    check(strcmp(mock->command_squares[0], "60_60") == 0, "RUN unattached: the build names the saved square");
    snprintf(path, sizeof(path), "%s/maps/m60_60.jm2", content);
    check(access(path, F_OK) == 0, "RUN unattached: the new square is on disk");
    check(a.model.pending_squares == 1 && a.model.pending_spawns == 1 && a.model.pending_archives == 1,
        "RUN unattached: square, spawn file and archive stay pending");
    /* The squares no client build has had are kept on disk for the next
     * session (torirs_maped_build.c, jobs_unbuilt_*): RUN saved m60_60 (the
     * file was written then) and its good build had it, so none is owed. */
    {
        size_t size = 0;
        char* text;
        snprintf(path, sizeof(path), "%s/maps_unbuilt.txt", live);
        text = slurp(path, &size);
        check(text != NULL, "RUN unattached: the session keeps its unbuilt squares in maps_unbuilt.txt");
        check(text == NULL || strstr(text, "maps=") == NULL,
            "RUN unattached: the square the good build had is not owed to the next session");
        free(text);
    }

    /* ---- attach to the mock peer --------------------------------------------- */
    port = free_port();
    check(port > 0, "a free port for the peer");
    /* gated: HELLO must carry this ticket */
    setenv("MOCK_PEER_TICKET", "letmein", 1);
    peer = spawn_peer(peer_script, port);
    check(peer > 0, "the mock peer started");
    check(wait_peer("\"listening\"", 1, 10000), "the mock peer listens");

    mark(&a);
    snprintf(line, sizeof(line), "127.0.0.1:%d", port);
    Editor_LiveEncodeAttach(&payload, 0, line, "wrong");
    send_live(&a, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
    {
        int64_t const deadline = now_ms() + 10000;
        while( a.model.state != TORIRSMAPED_LIVE_FAILED && now_ms() < deadline )
        {
            pump();
            usleep(2000);
        }
    }
    check(a.model.state == TORIRSMAPED_LIVE_FAILED && strstr(a.model.message, "refused"),
        "attach: a wrong gate ticket fails, and says so");
    mark(&a);
    Editor_LiveEncodeAttach(&payload, 0, line, "letmein");
    send_live(&a, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
    {
        int64_t const deadline = now_ms() + 10000;
        while( a.model.state != TORIRSMAPED_LIVE_ATTACHED && now_ms() < deadline )
        {
            pump();
            usleep(2000);
        }
    }
    check(a.model.state == TORIRSMAPED_LIVE_ATTACHED, "attach: attached with the right ticket");
    check(strcmp(a.model.server_name, "mockworld") == 0 && a.model.players == 0, "attach: server name and players");
    check(a.model.players_known && a.model.player_row_count == 0,
        "attach: the server's player list (CTL_FACT_PLAYERS after HELLO) reached the model");
    check(b.model.state == TORIRSMAPED_LIVE_ATTACHED, "attach: the other window sees it too");
    peer_last("\"hello\"", line, sizeof(line));
    check(strstr(line, "\"ticket\": \"letmein\"") != NULL, "attach: HELLO carried the ticket after 0xED");
    {
        int64_t const deadline = now_ms() + 5000;
        while( a.model.stale_count == 0 && now_ms() < deadline )
        {
            pump();
            usleep(2000);
        }
    }
    check(a.model.stale_count == 1 && strstr(a.model.stale[0], "stale_example"), "status: the stale list arrived");

    /* ---- cheat and subscribe ----------------------------------------------------- */
    mark(&a);
    Editor_LiveEncodeCheat(&payload, "Zezima", "::tele 0_50_50_22_18");
    send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    at = wait_fact(&a, TORIRSMAPED_FACT_LIVE_LINE, 5000);
    check(at >= 0, "cheat: a FACT_LIVE_LINE came back");
    check(wait_peer("\"line\": \"tele 0_50_50_22_18\"", 1, 3000), "cheat: the peer ran it without the ::");
    {
        uint32_t varps[2] = { 281, 1048 };
        mark(&b);
        Editor_LiveEncodeSubscribe(&payload, "Zezima", varps, 2);
        send_live(&a, TORIRSMAPED_REQ_LIVE_SUBSCRIBE, &payload);
        at = wait_fact(&b, TORIRSMAPED_FACT_LIVE_VARS, 5000);
        check(at >= 0, "subscribe: FACT_LIVE_VARS reaches every window");
        {
            int32_t value = 0;
            check(Editor_LiveVarValue(&b.model, 1048, &value) && value == 10480
                      && strcmp(b.model.vars_player, "Zezima") == 0,
                "subscribe: the model holds varp 1048 = 10480 for Zezima");
        }
    }

    /* ---- RUN: the whole sequence ---------------------------------------------------- */
    add_spawn(&a, 3202);
    pump();
    mark(&a);
    mark(&b);
    mock->command_count = 0;
    send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&b, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE, "RUN: done OK");
    if( at >= 0 )
    {
        /* The order on the wire, as the OTHER window heard it. */
        int saved = find_fact(&b, TORIRSMAPED_FACT_SAVED, b.mark);
        int build_done = -1;
        int live_line = -1;
        int progress_build = -1;
        int progress_reload = -1;
        int progress_play = -1;
        int status_after = find_fact(&b, TORIRSMAPED_FACT_LIVE_STATUS, at);
        for( int i = b.mark; i < at; i++ )
        {
            if( b.facts[i].type == TORIRSMAPED_FACT_BUILD_DONE && fact_u32(&b.facts[i], 0) == TORIRSMAPED_BUILD_RUN )
                build_done = i;
            if( b.facts[i].type == TORIRSMAPED_FACT_LIVE_LINE && live_line < 0 )
                live_line = i;
            if( b.facts[i].type == TORIRSMAPED_FACT_RUN_PROGRESS )
            {
                uint32_t const step = fact_u32(&b.facts[i], 0);
                if( step == TORIRSMAPED_RUN_STEP_BUILD && progress_build < 0 )
                    progress_build = i;
                if( step == TORIRSMAPED_RUN_STEP_RELOAD && progress_reload < 0 )
                    progress_reload = i;
                if( step == TORIRSMAPED_RUN_STEP_PLAY && progress_play < 0 )
                    progress_play = i;
            }
        }
        check(saved >= 0 && build_done > saved && live_line > build_done && at > live_line && status_after > at,
            "RUN: SAVED < build done < reload line < RUN_DONE < LIVE_STATUS");
        check(progress_build > saved && progress_build < build_done && progress_reload > build_done
                  && progress_play > progress_reload && progress_play < at,
            "RUN: progress rows for build, reload and play in order");
        if( progress_build >= 0 )
            check(fact_u32(&b.facts[progress_build], 1) == 2 && fact_u32(&b.facts[progress_build], 2) == 4
                      && fact_u32(&b.facts[progress_build], 3) < 100,
                "RUN: the build is step 2 of 4, under 100 %");
        check(fact_u32(&b.facts[at], 2) + 0 > 0, "RUN: the done carries a message");
    }
    check(mock->command_count == 1, "RUN: one build asked for");
    check(b.model.progress_serial > 0 && b.model.progress_count == 4, "model: the progress rows reached the model");
    peer_last("\"reload\"", line, sizeof(line));
    snprintf(path, sizeof(path), "\"manifest\": \"%s/scripts/pack.manifest\"", live);
    check(strstr(line, path) != NULL, "RELOAD: the session's script manifest");
    check(strstr(line, "\"archives\": [[2, 16]]") != NULL, "RELOAD: the client build's archive");
    check(strstr(line, "\"squares\": [[60, 60]]") != NULL, "RELOAD: the square saved in the earlier RUN");
    check(strstr(line, "server/scripts/osrs243/areas/edited/configs/m50_50.spawn") != NULL, "RELOAD: the spawn file");
    check(strstr(line, "\"well_formed\": true") != NULL, "RELOAD: the payload parses to its end");
    check(b.model.pending_squares == 0 && b.model.pending_spawns == 0 && b.model.pending_archives == 0,
        "RUN: nothing pending after a good reload");
    check(b.model.run_counts[0] == 3 && b.model.run_counts[1] == 1 && b.model.run_counts[2] == 1,
        "RUN: the reload's counts reached the model");
    {
        /* The one sentence the Output console and the status bar get. */
        static const char want[] = "Submit applied in 31 s: 3 scripts, 1 config group, 1 square";
        char said[EDITOR_LIVE_OUTCOME_MAX];
        check(Editor_LiveRunOutcomeLine(&b.model, 31, NULL, said, sizeof(said)) == EDITOR_LIVE_RUN_DONE
                  && strncmp(said, want, sizeof(want) - 1) == 0 && strstr(said, " reloaded") != NULL,
            "outcome: a finished RUN is one sentence: its time and what the reload swapped in");
        if( strncmp(said, want, sizeof(want) - 1) != 0 )
            fprintf(stderr, "  said: %s\n", said);
    }

    /* ---- RUN stops at the first failure ------------------------------------------------ */
    add_spawn(&a, 3203);
    pump();
    {
        int const reloads_before = peer_count("\"reload\"");
        mark(&a);
        mock->command_count = 0;
        static const char* const failing_lines[] = { "== script pack (base) -> live/scripts",
            "sscompile: quests/quest_wanted/configs/wanted.varp:4: varp9514 lacks clientcode",
            "make[1]: *** [torirsserver-packs] Error 1", "make: *** [torirsserver-packs] Error 2" };
        const char* const* const ok_lines = mock->scripts[TORIRSMAPED_BUILD_RUN].lines;
        int const ok_count = mock->scripts[TORIRSMAPED_BUILD_RUN].line_count;
        mock->scripts[TORIRSMAPED_BUILD_RUN].lines = failing_lines;
        mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 4;
        mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_BAKE_FAILED;
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_BAKE_FAILED && step == TORIRSMAPED_RUN_STEP_BUILD,
            "fail packs: RUN stops at the build");
        check(strstr(a.model.run_message, "the pair build (generation ")
                  && strstr(a.model.run_message, "wanted.varp:4: varp9514 lacks clientcode")
                  && strstr(a.model.run_message, "nothing was"),
            "fail packs: the RUN message names the pair build and the failing line, not make's");
        if( !strstr(a.model.run_message, "wanted.varp") )
            fprintf(stderr, "  run: %s\n", a.model.run_message);
        {
            /* The sentence for the console and the status bar: what failed,
             * then the diagnostic the panel hands it (the build's first). */
            char said[EDITOR_LIVE_OUTCOME_MAX];
            check(Editor_LiveRunOutcomeLine(&a.model, -1, "wanted.varp:4: varp9514 lacks clientcode", said,
                      sizeof(said))
                          == EDITOR_LIVE_RUN_STOPPED
                      && strncmp(said, "Submit failed: the pair build (generation ", 42) == 0
                      && strstr(said, "failed: wanted.varp:4: varp9514 lacks clientcode"),
                "outcome: a stopped RUN says what failed and the build's first diagnostic");
            if( !strstr(said, "failed: wanted.varp") )
                fprintf(stderr, "  said: %s\n", said);
        }
        {
            int found = 0;
            for( int i = 0; i < a.model.log_count && i < 12; i++ )
            {
                const char* text = Editor_LiveLogLine(&a.model, i);
                if( text && strstr(text, "> ") == text && strstr(text, "  sscompile: quests/quest_wanted") )
                    found = 1;
            }
            check(found, "fail packs: the build's last lines are repeated at the end of the log");
        }
        check(mock->command_count == 1, "fail packs: the one build, nothing after it");
        pump_for(200);
        check(peer_count("\"reload\"") == reloads_before, "fail packs: no RELOAD sent");
        check(a.model.pending_spawns == 1, "fail packs: the spawn file stays pending");

        {
            static const char* const client_failing[] = { "Packing configs from content",
                "cachepack: refused: osrs243 is a labelled revision and its client is Jagex's cache: loc blueflower "
                "(id 1187) states `name` = `Timing flower` where Jagex's cache says `Flower` (1 record(s) of client "
                "config group 6 (loc) differ); make this change in a world",
                "maped-world-pair: the pair did not build: live/pair/7 removed",
                "make: *** [maped-world-pair] Error 1" };
            mark(&a);
            mock->command_count = 0;
            mock->scripts[TORIRSMAPED_BUILD_RUN].lines = client_failing;
            mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = 4;
            send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
            at = wait_run_done(&a, &status, &step);
            check(at >= 0 && status == EDITOR_HOST_BAKE_FAILED && step == TORIRSMAPED_RUN_STEP_BUILD,
                "fail client cache: RUN stops at the build");
            check(strstr(a.model.run_message, "the pair build (generation ") != NULL
                      && strstr(a.model.run_message, "loc blueflower (id 1187) states `name` = `Timing flower`")
                      && strstr(a.model.run_message, "make this change in a world"),
                "fail client cache: a labelled revision's refused client group reaches the RUN message, its record "
                "and key named");
            if( !strstr(a.model.run_message, "blueflower") )
                fprintf(stderr, "  run: %s\n", a.model.run_message);
            check(mock->command_count == 1, "fail client cache: the one build");
            pump_for(200);
            check(peer_count("\"reload\"") == reloads_before, "fail client cache: no RELOAD sent");
        }
        mock->scripts[TORIRSMAPED_BUILD_RUN].lines = ok_lines;
        mock->scripts[TORIRSMAPED_BUILD_RUN].line_count = ok_count;
        mock->scripts[TORIRSMAPED_BUILD_RUN].status = EDITOR_HOST_OK;
    }

    /* a reload the game server refuses: pending stays, the next RUN names it again */
    mark(&a);
    Editor_LiveEncodeCheat(&payload, "Zezima", "failnext");
    send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    check(wait_peer("\"line\": \"failnext\"", 1, 3000), "the peer will fail the next reload");
    mark(&a);
    send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&a, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_REFUSED && step == TORIRSMAPED_RUN_STEP_RELOAD,
        "fail reload: RUN stops at the reload, REFUSED");
    check(a.model.pending_spawns == 1, "fail reload: still pending");
    mark(&a);
    Editor_LiveEncodeCheat(&payload, "Zezima", "restartnext");
    send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    check(wait_peer("\"line\": \"restartnext\"", 1, 3000), "the peer will ask for a restart");
    mark(&a);
    send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&a, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_OK, "after the failure: RUN succeeds");
    peer_last("\"reload\"", line, sizeof(line));
    check(strstr(line, "m50_50.spawn") != NULL, "after the failure: the reload names the spawn file again");
    check(a.model.restart_count == 1 && strstr(a.model.restart[0], "fields/npc.ini"),
        "restart-needed rows reach the model");
    /* A script-pack server took live what it could: that RUN is done, and
     * nothing is owed a reload (the rest waits on a restart, not a RUN). */
    check(a.model.run_last_step == TORIRSMAPED_RUN_STEP_DONE && a.model.pending_squares == 0
              && a.model.pending_spawns == 0 && a.model.pending_archives == 0,
        "restart (script packs): a done RUN, nothing left pending");
    check(strstr(a.model.run_message, "taken live; the rest runs only once the game server restarts") != NULL,
        "restart (script packs): the RUN says what was taken live and what waits on the restart");
    if( !strstr(a.model.run_message, "taken live") )
        fprintf(stderr, "  run: %s\n", a.model.run_message);
    {
        /* "RUN done" alone was wrong for this one: the new content does not
         * run until the session's server starts again. */
        static const char want[] = "Submit applied, but the ";
        char said[EDITOR_LIVE_OUTCOME_MAX];
        /* What to do differs with who started the server (a launched session:
         * Detach, then RUN again; a dialled one: restart it yourself). */
        check(Editor_LiveRunOutcomeLine(&a.model, 12, NULL, said, sizeof(said)) == EDITOR_LIVE_RUN_RESTART
                  && strncmp(said, want, sizeof(want) - 1) == 0
                  && strstr(said, "server must restart for: fields/npc.ini changed. ") != NULL,
            "outcome: a RUN the reload could not finish live says the restart and what to do");
        if( !strstr(said, "must restart for") )
            fprintf(stderr, "  said: %s\n", said);
    }
    {
        /* The server's row for a new var is "<what>: <why>": the sentence
         * names the what, whole, and the one press that restarts a session this
         * editor launched (it read "...content symbols (. Detach in the Live
         * panel, then RUN again." on 2026-11-11). */
        static struct Editor_LiveModel copy;
        char said[EDITOR_LIVE_OUTCOME_MAX];
        copy = a.model;
        snprintf(copy.restart[0], sizeof(copy.restart[0]), "%s",
            "config varp records: read at boot with the content symbols (varp.names)");
        copy.launched = 1;
        check(Editor_LiveRunOutcomeLine(&copy, 12, NULL, said, sizeof(said)) == EDITOR_LIVE_RUN_RESTART
                  && strstr(said, "must restart for: config varp records. Press Restart world") != NULL,
            "outcome: a launched session's restart names the what and the Restart world press");
        if( !strstr(said, "Press Restart world") )
            fprintf(stderr, "  said: %s\n", said);
    }

    /* a link that drops mid-reload stops RUN */
    add_spawn(&a, 3204);
    pump();
    mark(&a);
    Editor_LiveEncodeCheat(&payload, "Zezima", "dropnext");
    send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
    check(wait_peer("\"line\": \"dropnext\"", 1, 3000), "the peer will drop on the next reload");
    mark(&a);
    send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
    at = wait_run_done(&a, &status, &step);
    check(at >= 0 && status == EDITOR_HOST_IO_ERROR && step == TORIRSMAPED_RUN_STEP_RELOAD,
        "dropped link: RUN stops at the reload");
    pump_for(100);
    check(a.model.state == TORIRSMAPED_LIVE_FAILED, "dropped link: the link reads failed");

    /* ---- the queue: a Submit during a Submit is queued, never refused, and
     * any number of presses while one builds give exactly ONE more build ---- */
    {
        int const commands_before = mock->command_count;
        uint32_t first;
        char text[512];
        int at_first;
        mark(&a);
        mock->scripts[TORIRSMAPED_BUILD_RUN].idle_polls = 50;
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        send_submit(&a, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_COMMAND_LINE, 0, 77);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        pump();
        at_first = submit_find(&a, 0, TORIRSMAPED_SUBMIT_BUILDING);
        first = at_first >= 0 ? fact_u32(&a.facts[at_first], 0) : 0;
        check(first != 0, "queue: the first Submit builds at once");
        check(submit_find(&a, first + 1, TORIRSMAPED_SUBMIT_SUPERSEDED) >= 0
                  && fact_u32(&a.facts[submit_find(&a, first + 1, TORIRSMAPED_SUBMIT_SUPERSEDED)], 7) == first + 2
                  && submit_find(&a, first + 2, TORIRSMAPED_SUBMIT_SUPERSEDED) >= 0
                  && submit_find(&a, first + 3, TORIRSMAPED_SUBMIT_QUEUED) >= 0,
            "queue: presses during a build collapse into ONE waiting Submit (each superseded by the next)");
        at = submit_find(&a, first + 2, TORIRSMAPED_SUBMIT_QUEUED);
        check(at >= 0 && fact_u32(&a.facts[at], 1) == 77 && fact_u32(&a.facts[at], 3) == TORIRSMAPED_SUBMIT_FROM_COMMAND_LINE,
            "queue: a Submit carries the asker's nonce and origin");
        check(a.model.submit_waiting == 1 && a.model.submit_running_id == first,
            "queue: the window's model knows what runs and that one waits");
        check(count_facts(&a, TORIRSMAPED_FACT_RUN_DONE) == 0, "queue: nothing was refused");
        at = submit_wait(&a, first + 3, TORIRSMAPED_SUBMIT_DONE, 20000);
        check(at >= 0, "queue: the collapsed Submit runs after the first and ends");
        check(submit_find(&a, first, TORIRSMAPED_SUBMIT_DONE) >= 0 && submit_find(&a, first + 3, TORIRSMAPED_SUBMIT_BUILDING) >= 0,
            "queue: the first ended before the second started");
        pump_for(100);
        check(mock->command_count - commands_before == 2 && count_facts(&a, TORIRSMAPED_FACT_RUN_DONE) == 2,
            "queue: four presses during one build gave exactly two builds");
        if( at >= 0 )
        {
            submit_message(&a.facts[at], text, sizeof(text));
            check(strncmp(text, "Submit #", 8) == 0, "queue: the ended job's one sentence");
            fprintf(stderr, "  submit: %s\n", text);
        }
    }

    /* ---- cancel: a waiting job, then the running one during its build ---- */
    {
        int const cancelled_before = mock->cancelled;
        uint32_t running;
        mark(&a);
        mock->scripts[TORIRSMAPED_BUILD_RUN].idle_polls = 1000000;
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        pump();
        at = submit_find(&a, 0, TORIRSMAPED_SUBMIT_BUILDING);
        running = at >= 0 ? fact_u32(&a.facts[at], 0) : 0;
        send_cancel(&a, running + 1);
        pump();
        check(submit_find(&a, running + 1, TORIRSMAPED_SUBMIT_CANCELLED) >= 0 && a.model.submit_waiting == 0,
            "cancel: a waiting Submit is cancelled before it starts");
        send_cancel(&a, running);
        at = submit_wait(&a, running, TORIRSMAPED_SUBMIT_CANCELLED, 3000);
        check(at >= 0 && mock->cancelled == cancelled_before + 1 && !mock->running,
            "cancel: the running Submit is cancelled during its build (the build is stopped)");
        at = find_fact(&a, TORIRSMAPED_FACT_RUN_DONE, a.mark);
        check(at >= 0 && fact_u32(&a.facts[at], 0) == EDITOR_HOST_REFUSED && fact_u32(&a.facts[at], 1) == TORIRSMAPED_RUN_STEP_BUILD,
            "cancel: its steps end at the build");
        check(a.model.submit_running_id == 0 && a.model.run_step == TORIRSMAPED_RUN_STEP_IDLE,
            "cancel: nothing runs after it");
        mark(&a);
        send_cancel(&a, running);
        pump();
        at = find_fact(&a, TORIRSMAPED_FACT_LIVE_LINE, a.mark);
        check(at >= 0 && memmem(a.facts[at].data, a.facts[at].length, "cancel refused", 14) != NULL,
            "cancel: a job that is over answers why not");
        mock->scripts[TORIRSMAPED_BUILD_RUN].idle_polls = 0;
    }

    /* ---- scripts only, with no generation running (attached to a server
     * the session did not launch): handed back to a window, failed to the
     * command line (nobody to ask) ---- */
    {
        char text[512];
        mark(&a);
        send_submit(&a, TORIRSMAPED_SUBMIT_SCRIPTS, TORIRSMAPED_SUBMIT_FROM_WINDOW, 0, 5);
        at = submit_wait(&a, 0, TORIRSMAPED_SUBMIT_DONE, 3000);
        check(at >= 0 && fact_u32(&a.facts[at], 6) == TORIRSMAPED_SUBMIT_HANDED_BACK,
            "scripts only off a world: a window's request is handed back");
        if( at >= 0 )
            submit_message(&a.facts[at], text, sizeof(text));
        check(at >= 0 && strstr(text, "no game server runs a generation") && strstr(text, "Submit everything"),
            "scripts only off a world: it says why and what to do instead");
        if( !strstr(text, "no game server runs a generation") )
            fprintf(stderr, "  said: %s\n", text);
        mark(&a);
        send_submit(&a, TORIRSMAPED_SUBMIT_SCRIPTS, TORIRSMAPED_SUBMIT_FROM_AGENT, 0, 6);
        at = submit_wait(&a, 0, TORIRSMAPED_SUBMIT_DONE, 3000);
        check(at >= 0 && fact_u32(&a.facts[at], 6) == TORIRSMAPED_SUBMIT_FAILED,
            "scripts only off a world: an agent's request fails (nobody to ask)");
        check(count_facts(&a, TORIRSMAPED_FACT_RUN_DONE) == 0, "scripts only off a world: no step ran");
    }

    /* detach */
    mark(&a);
    send_live(&a, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
    pump();
    check(a.model.state == TORIRSMAPED_LIVE_DETACHED, "detach: detached");
    stop_pid(peer);
    peer = -1;

    /* ---- launch: the peer as the session's torirsserver --------------------------------- */
    {
        struct ToriRSMapEdSessionSetup launch_setup = setup;
        struct ToriRSMapEdLiveLink launch_link;
        int pids[3];
        FILE* f;
        port = free_port();
        unsetenv("MOCK_PEER_TICKET");
        unlink(g_peer_log);
        snprintf(launch_setup.server_bin, sizeof(launch_setup.server_bin), "%s", peer_script);
        snprintf(launch_setup.js5_bin, sizeof(launch_setup.js5_bin), "%s", fake_script);
        launch_setup.io_bin[0] = '\0';
        launch_setup.game_port = port;
        launch_setup.js5_port = port + 1;
        check(ToriRSMapEd_BindSetup(maped, &launch_setup), "launch: session rebound");
        check(ToriRSMapEd_LiveLinkNative(&launch_link, &launch_setup), "launch: native link");
        ToriRSMapEd_SetLiveLink(maped, &launch_link);

        /* A session whose pair never built (the mock runner writes no
         * generation folder) is not launched: the server would die at once
         * on a missing server cache. */
        mark(&a);
        Editor_LiveEncodeAttach(&payload, 1, "", "");
        send_live(&a, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
        pump_for(300);
        check(a.model.state != TORIRSMAPED_LIVE_ATTACHED && a.model.state != TORIRSMAPED_LIVE_CONNECTING
                  && strstr(a.model.message, "pair has not been built") && strstr(a.model.message, "press RUN"),
            "launch: a session whose pair never built is refused with what to do");
        if( !strstr(a.model.message, "pair has not been built") )
            fprintf(stderr, "  status: %s\n", a.model.message);
        /* Its first generation, as RUN's build leaves it; read when the
         * session is bound again. */
        snprintf(path, sizeof(path), "%s/pair", live);
        mkdir(path, 0755);
        make_generation(live, 1);
        snprintf(path, sizeof(path), "%s/pair/generations.ini", live);
        write_text(path, "last = 1\nbuilt = 1\n");
        (void)f;

        /* A launched server that exits before it answers: its log's last
         * lines reach the panel, and the status says why. */
        {
            struct ToriRSMapEdSessionSetup dying_setup = launch_setup;
            struct ToriRSMapEdLiveLink dying_link;
            /* Its game port is held, bound and not listening, for the whole
             * case: the link is refused there until the script's exit is
             * seen. On a released port another test's server could answer
             * the link first, and the exit was never looked at (a flake of
             * both checks below under check-maped, 2026-12-13). */
            int dying_port = 0;
            int const dying_hold = port_hold(0, &dying_port);
            assert(dying_hold >= 0);
            dying_setup.game_port = dying_port;
            snprintf(path, sizeof(path), "%s/dying_server.sh", scratch);
            f = fopen(path, "wb");
            assert(f);
            fputs("#!/bin/sh\necho \"torirsserver: booting on port $1\"\n"
                  "echo \"torirsserver: no server cache at $TORIRSSERVER_SERVER_CACHE -- run the pair build\"\nexit 1\n",
                f);
            fclose(f);
            chmod(path, 0755);
            snprintf(dying_setup.server_bin, sizeof(dying_setup.server_bin), "%s", path);
            dying_setup.js5_bin[0] = '\0';
            check(ToriRSMapEd_BindSetup(maped, &dying_setup), "dying: session rebound");
            check(ToriRSMapEd_LiveLinkNative(&dying_link, &dying_setup), "dying: native link");
            ToriRSMapEd_SetLiveLink(maped, &dying_link);
            mark(&a);
            Editor_LiveEncodeAttach(&payload, 1, "", "");
            send_live(&a, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
            {
                /* A minute at most: the table runs a hundred targets at once,
                 * and the script's start and exit wait for the machine. */
                int64_t const deadline = now_ms() + 60000;
                while( a.model.state != TORIRSMAPED_LIVE_FAILED && now_ms() < deadline )
                {
                    pump();
                    usleep(5000);
                }
            }
            check(a.model.state == TORIRSMAPED_LIVE_FAILED && strstr(a.model.message, "exited (status 1)")
                      && strstr(a.model.message, "no server cache at"),
                "dying: the status names the exit and the server's own last line");
            if( !strstr(a.model.message, "no server cache at") )
                fprintf(stderr, "  status: %s\n", a.model.message);
            {
                int found = 0;
                for( int i = 0; i < a.model.log_count && i < 8; i++ )
                {
                    const char* text = Editor_LiveLogLine(&a.model, i);
                    if( text && strstr(text, "torirsserver: booting on port") )
                        found = 1;
                }
                check(found, "dying: the server log's last lines are in the panel's log");
            }
            close(dying_hold);
            /* SetLiveLink freed launch_link's binding when dying_link
             * replaced it: make a new one. */
            ToriRSMapEd_BindSetup(maped, &launch_setup);
            check(ToriRSMapEd_LiveLinkNative(&launch_link, &launch_setup), "launch: native link again");
            ToriRSMapEd_SetLiveLink(maped, &launch_link);
        }

        mark(&a);
        Editor_LiveEncodeAttach(&payload, 1, "", "");
        send_live(&a, TORIRSMAPED_REQ_LIVE_ATTACH, &payload);
        {
            int64_t const deadline = now_ms() + 15000;
            while( a.model.state != TORIRSMAPED_LIVE_ATTACHED && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        check(a.model.state == TORIRSMAPED_LIVE_ATTACHED && a.model.launched, "launch: attached to what it launched");
        peer_last("\"start\"", line, sizeof(line));
        snprintf(path, sizeof(path), "\"argv\": [\"%d\", \"--rev\", \"%s\"]", port, launch_setup.rev);
        check(strstr(line, path) != NULL, "launch: torirsserver <port> --rev <rev>");
        /* The session's pair, as a world's: the generation's server cache,
         * its client beside it, the pair's server revconfig, the session's
         * scripts; no server pack, and no js5_server (the game server's own
         * JS5 serves the generation). */
        snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_CACHE\": \"%s/pair/1/server\"", live);
        check(strstr(line, path) != NULL, "launch: TORIRSSERVER_SERVER_CACHE is the generation's server cache");
        snprintf(path, sizeof(path), "\"TORIRSSERVER_CACHE\": \"%s/pair/1/client\"", live);
        check(strstr(line, path) != NULL, "launch: TORIRSSERVER_CACHE is the generation's client cache");
        snprintf(path, sizeof(path), "\"TORIRSSERVER_SERVER_REVCONFIG\": \"%s/pack/%s/server_revconfig_%s.ini\"",
            content, launch_setup.rev, launch_setup.rev);
        check(strstr(line, path) != NULL, "launch: the pair's server revconfig");
        snprintf(path, sizeof(path), "\"TORIRSSERVER_SCRIPTS_DIR\": \"%s/scripts\"", live);
        check(strstr(line, path) != NULL && strstr(line, "TORIRSSERVER_PACK_DIR") == NULL,
            "launch: the session's scripts, and no server pack");
        if( !strstr(line, "pair/1/server") )
            fprintf(stderr, "  start: %s\n", line);
        snprintf(path, sizeof(path), "%s.js5", g_peer_log);
        check(access(path, F_OK) != 0, "launch: no js5_server (the game server's own JS5 serves the generation)");
        ToriRSMapEd_LiveLinkNativePids(&launch_link, pids);
        check(pid_alive(pids[0]) && pids[1] == 0 && pids[2] == 0,
            "launch: the game server running, no js5_server, no io_server without a manifest");
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
        pump();
        check(!pid_alive(pids[0]), "launch: detach stops what it launched");
        check(a.model.state == TORIRSMAPED_LIVE_DETACHED, "launch: detached");
    }

    /* ---- the play client: the native launcher and RUN's play step -------------------- */
    {
        struct ToriRSMapEdSessionSetup play_setup = setup;
        struct ToriRSMapEdLiveLink play_link;
        struct ToriRSMapEdPlayLauncher launcher;
        char user[16];
        char pass[24];
        char play_log[1100];
        char text[1024];
        int first_pid;
        int pid_before;
        FILE* f;

        port = free_port();
        unsetenv("MOCK_PEER_TICKET");
        unsetenv("MOCK_PEER_NO_PLAYERS");
        unlink(g_peer_log);
        snprintf(play_log, sizeof(play_log), "%s.play", g_peer_log);
        unlink(play_log);
        snprintf(play_setup.server_bin, sizeof(play_setup.server_bin), "%s", peer_script);
        play_setup.js5_bin[0] = '\0';
        play_setup.io_bin[0] = '\0';
        play_setup.game_port = port;
        play_setup.js5_port = port + 1;
        snprintf(play_setup.play_bin, sizeof(play_setup.play_bin), "%s", play_script);
        snprintf(path, sizeof(path), "%s/play_src", scratch);
        mkdir(path, 0755);
        snprintf(play_setup.play_manifest, sizeof(play_setup.play_manifest), "%s/play_src/manifest_test.ini", scratch);
        f = fopen(play_setup.play_manifest, "wb");
        assert(f);
        fputs("[cache:boot]\ndir=../cache.sparse\n\n[net:boot]\ntransport=embed\nhost=localhost\nport=1\n\n"
              "[ui:boot]\nclient_revconfig_ui=../revconfig/client_revconfig_x_ui.ini\nfont_dir=../fonts\nkeep=plain\n",
            f);
        fclose(f);
        snprintf(play_setup.play_fixture, sizeof(play_setup.play_fixture), "%s/play_src/fixture.ini", scratch);
        f = fopen(play_setup.play_fixture, "wb");
        assert(f);
        fputs("[player]\nversion = 1\nname = fresh_lumbridge\nx = 3206\n", f);
        fclose(f);
        /* The editor's own capture keys must not reach the play client; its
         * TORIRSMAPED_PLAY_ENV_ keys must. */
        setenv("TORIRS_SIM_HOTKEY", "10,ctrl+return", 1);
        setenv("TORIRSMAPED_PLAY_ENV_TORIRS_TEST_MARK", "yes", 1);
        check(ToriRSMapEd_BindSetup(maped, &play_setup), "play: session rebound");
        check(ToriRSMapEd_LiveLinkNative(&play_link, &play_setup), "play: native link");
        ToriRSMapEd_SetLiveLink(maped, &play_link);
        check(ToriRSMapEd_PlayLauncherNative(&launcher, &play_setup), "play: native launcher");
        ToriRSMapEd_SetPlayLauncher(maped, &launcher);
        ToriRSMapEd_SetupPlayAccount(&play_setup, user, sizeof(user), pass, sizeof(pass));

        /* (1) the session is down: RUN builds, launches it, starts the client */
        add_spawn(&a, 3205);
        pump();
        mark(&a);
        mock->command_count = 0;
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE,
            "play: RUN with the session down finishes OK");
        check(strstr(a.model.run_message, "the session was not up: launched it") != NULL
                  && strstr(a.model.run_message, "play client started") != NULL,
            "play: RUN says it launched the session and started the play client");
        if( !strstr(a.model.run_message, "play client started") )
            fprintf(stderr, "  RUN said: %s\n", a.model.run_message);
        check(mock->command_count == 1, "play: the RUN built packs and the client cache first, in one build");
        check(a.model.pending_squares == 0 && a.model.pending_spawns == 0 && a.model.pending_archives == 0,
            "play: a launch on the new build owes no reload");
        {
            int64_t const deadline = now_ms() + 15000;
            while( (a.model.play_pid <= 0 || a.model.state != TORIRSMAPED_LIVE_ATTACHED) && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        check(a.model.play_state == TORIRSMAPED_PLAY_STARTING && a.model.play_pid > 0,
            "play: the client was spawned once the session's port answered");
        check(a.model.state == TORIRSMAPED_LIVE_ATTACHED && a.model.launched, "play: the launched session attached");
        check(strcmp(a.model.play_account, user) == 0, "play: the model names the play account");
        first_pid = a.model.play_pid;
        peer_last("\"start\"", line, sizeof(line));
        snprintf(path, sizeof(path), "\"TORIRSSERVER_SAVES\": \"%s/saves\"", live);
        check(strstr(line, path) != NULL, "play: the launched server keeps its saves in the session");
        check(strstr(line, "\"TORIRSSERVER_SKIP_WELCOME\": \"1\"") != NULL,
            "play: the launched server skips the welcome screen");
        {
            int64_t const deadline = now_ms() + 5000;
            size_t size = 0;
            char* recorded = NULL;
            while( now_ms() < deadline )
            {
                free(recorded);
                recorded = slurp(play_log, &size);
                if( recorded && strstr(recorded, "TORIRS_TEST_MARK") )
                    break;
                usleep(5000);
            }
            snprintf(text, sizeof(text), "--manifest %s/play/manifest.ini --js5 --js5-host 127.0.0.1 --js5-port %d "
                                         "--js5-fallback-port 0 --user %s --pass %s",
                live, port, user, pass);
            check(recorded && strstr(recorded, text), "play: the client's command line (manifest, js5, account)");
            if( !(recorded && strstr(recorded, text)) )
                fprintf(stderr, "  want %s\n  got  %s\n", text, recorded ? recorded : "(nothing)");
            snprintf(text, sizeof(text), "env TORIRS_PREFS=%s/play/preferences.ini", live);
            check(recorded && strstr(recorded, text), "play: TORIRS_PREFS is the session's own");
            check(recorded && strstr(recorded, "env TORIRS_SIM_HOTKEY=<unset>")
                      && strstr(recorded, "env TORIRSMAPED_LIVE_DIR=<unset>"),
                "play: the editor's capture and session keys are stripped");
            check(recorded && strstr(recorded, "env TORIRS_TEST_MARK=yes"),
                "play: TORIRSMAPED_PLAY_ENV_<NAME> reaches the client as <NAME>");
            free(recorded);
        }
        {
            size_t size;
            char* manifest;
            snprintf(path, sizeof(path), "%s/play/manifest.ini", live);
            manifest = slurp(path, &size);
            snprintf(text, sizeof(text), "dir=%s/play/cache\n", live);
            check(manifest && strstr(manifest, text), "play manifest: the cache is the session's play cache");
            snprintf(text, sizeof(text), "port=%d\n", port);
            check(manifest && strstr(manifest, text) && strstr(manifest, "host=127.0.0.1\n")
                      && strstr(manifest, "transport=tcp\n"),
                "play manifest: tcp to the session's game port");
            snprintf(text, sizeof(text), "font_dir=%s/play_src/../fonts\n", scratch);
            check(manifest && strstr(manifest, text) && strstr(manifest, "keep=plain\n"),
                "play manifest: relative paths made absolute, the rest kept");
            /* The client revconfig is the pair's own: the server refuses a
             * client whose revconfig is not its stamp's. */
            snprintf(text, sizeof(text), "client_revconfig_ui=%s/revconfig/%s/client_revconfig_%s_ui.ini\n", repo_root,
                play_setup.rev, play_setup.rev);
            check(manifest && strstr(manifest, text), "play manifest: the pair's own client revconfig");
            free(manifest);
            snprintf(path, sizeof(path), "%s/saves/%s.ini", live, user);
            manifest = slurp(path, &size);
            snprintf(text, sizeof(text), "name = %s\n", user);
            check(manifest && strstr(manifest, text) && strstr(manifest, "x = 3206"),
                "play: the fixture is the account's first save, named for it");
            free(manifest);
        }

        /* (2) it logs in: the server's player list says so */
        snprintf(text, sizeof(text), "join %s", user);
        Editor_LiveEncodeCheat(&payload, "", text);
        send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
        {
            int64_t const deadline = now_ms() + 8000;
            while( a.model.play_state != TORIRSMAPED_PLAY_ONLINE && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        check(a.model.play_state == TORIRSMAPED_PLAY_ONLINE && a.model.play_x == 3222 && a.model.play_z == 3218,
            "play: on the server's player list -> logged in, with its tile");
        check(a.model.players_known && a.model.logins == 1 && a.model.player_row_count == 1,
            "play: the model holds the server's players and login count");
        Editor_LivePlayLine(&a.model, text, sizeof(text));
        check(strstr(text, "logged in as") && strstr(text, "m50_50"), "play: the panel line names the square");

        /* (3) a RUN with the client on the server: it took the reload */
        add_spawn(&a, 3206);
        pump();
        mark(&a);
        {
            int const reloads = peer_count("\"reload\"");
            send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
            at = wait_run_done(&a, &status, &step);
            check(at >= 0 && status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE, "play: RUN online OK");
            check(peer_count("\"reload\"") == reloads + 1, "play: RUN online reloaded the server");
        }
        check(strstr(a.model.run_message, "reloaded in the running client") != NULL,
            "play: RUN online -> \"reloaded in the running client\"");
        check(a.model.play_pid == first_pid && a.model.play_starts == 1 && pid_alive(first_pid),
            "play: RUN online started nothing (same pid, one start)");

        /* (4) it logs out: the next RUN starts it again */
        snprintf(text, sizeof(text), "leave %s", user);
        Editor_LiveEncodeCheat(&payload, "", text);
        send_live(&a, TORIRSMAPED_REQ_LIVE_CHEAT, &payload);
        {
            int64_t const deadline = now_ms() + 8000;
            while( a.model.play_state != TORIRSMAPED_PLAY_LOGGED_OUT && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        check(a.model.play_state == TORIRSMAPED_PLAY_LOGGED_OUT, "play: off the player list, process alive -> logged out");
        add_spawn(&a, 3207);
        pump();
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK && strstr(a.model.run_message, "restarted the play client"),
            "play: RUN logged out -> restarted the play client");
        pump_for(300);
        check(a.model.play_starts == 2 && a.model.play_pid > 0 && a.model.play_pid != first_pid
                  && !pid_alive(first_pid),
            "play: the logged-out client was stopped and a new one started");

        /* (5) it dies: the service pass reaps it, the next RUN starts it again */
        pid_before = a.model.play_pid;
        kill((pid_t)pid_before, SIGKILL);
        {
            int64_t const deadline = now_ms() + 5000;
            while( a.model.play_state != TORIRSMAPED_PLAY_EXITED && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        check(a.model.play_state == TORIRSMAPED_PLAY_EXITED && a.model.play_exit == -SIGKILL,
            "play: a killed client reads exited, with its signal");
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK && strstr(a.model.run_message, "it had exited"),
            "play: RUN after it died -> restarted (it had exited)");
        pump_for(200);
        check(a.model.play_starts == 3 && a.model.play_pid > 0 && a.model.play_pid != pid_before,
            "play: a third start");

        /* A window that connects now is told the session as it is: the status
         * and the play state follow its HELLO, with no change to prompt
         * them (a popped-out panel is a second process on the desktop). */
        {
            struct conn b;
            conn_open(&b, maped);
            g_conns[g_conn_count++] = &b;
            mark(&b);
            hello(&b);
            check(wait_fact(&b, TORIRSMAPED_FACT_HELLO, 2000) >= 0, "welcome: a second window's HELLO is answered");
            check(wait_fact(&b, TORIRSMAPED_FACT_LIVE_STATUS, 2000) >= 0 && b.model.state == a.model.state,
                "welcome: the live status follows the HELLO");
            check(wait_fact(&b, TORIRSMAPED_FACT_LIVE_PLAY, 2000) >= 0 && b.model.play_starts == 3
                      && b.model.play_pid == a.model.play_pid && b.model.play_state == a.model.play_state,
                "welcome: the play state follows it (the third start, its pid)");
            g_conn_count--;
            ToriRSMapEd_SessionFree(&b.session);
        }

        /* (6) Play while it is on its way in changes nothing; Stop stops it */
        pid_before = a.model.play_pid;
        mark(&a);
        Editor_LiveEncodePlay(&payload, TORIRSMAPED_PLAY_START);
        send_live(&a, TORIRSMAPED_REQ_LIVE_PLAY, &payload);
        check(wait_fact(&a, TORIRSMAPED_FACT_LIVE_PLAY, 2000) >= 0 && a.model.play_starts == 3
                  && a.model.play_pid == pid_before,
            "play: Play while starting starts nothing new");
        mark(&a);
        Editor_LiveEncodePlay(&payload, TORIRSMAPED_PLAY_STOP);
        send_live(&a, TORIRSMAPED_REQ_LIVE_PLAY, &payload);
        check(wait_fact(&a, TORIRSMAPED_FACT_LIVE_PLAY, 2000) >= 0 && a.model.play_state == TORIRSMAPED_PLAY_NONE
                  && !pid_alive(pid_before),
            "play: Stop stops it");
        mark(&a);
        Editor_LiveEncodePlay(&payload, TORIRSMAPED_PLAY_START);
        send_live(&a, TORIRSMAPED_REQ_LIVE_PLAY, &payload);
        pump_for(300);
        check(a.model.play_state == TORIRSMAPED_PLAY_STARTING && a.model.play_starts == 4 && a.model.play_pid > 0,
            "play: Play starts it again");

        /* (7) detaching the launched session takes the play client with it */
        pid_before = a.model.play_pid;
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
        pump_for(200);
        check(a.model.state == TORIRSMAPED_LIVE_DETACHED && a.model.play_state == TORIRSMAPED_PLAY_NONE
                  && !pid_alive(pid_before),
            "play: detach stops the play client with the session");

        /* (8) a server older than CTL_PLAYERS: never asked, the link holds */
        setenv("MOCK_PEER_NO_PLAYERS", "1", 1);
        add_spawn(&a, 3208);
        pump();
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK, "play: RUN relaunches the session (no players reported)");
        {
            int64_t const deadline = now_ms() + 15000;
            while( (a.model.play_pid <= 0 || a.model.state != TORIRSMAPED_LIVE_ATTACHED) && now_ms() < deadline )
            {
                pump();
                usleep(5000);
            }
        }
        add_spawn(&a, 3209);
        pump();
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK && strstr(a.model.run_message, "does not report its players"),
            "play: RUN on a server without CTL_PLAYERS -> the running client, said so");
        pump_for(200);
        check(a.model.state == TORIRSMAPED_LIVE_ATTACHED && !a.model.players_known && peer_count("\"unknown\"") == 0,
            "play: no CTL_PLAYERS was sent to it; the link holds");
        unsetenv("MOCK_PEER_NO_PLAYERS");

        /* (9) a browser window plays in a tab: no native client, the URL */
        pid_before = a.model.play_pid;
        mark(&a);
        Editor_LiveEncodePlay(&payload, TORIRSMAPED_PLAY_BROWSER);
        send_live(&a, TORIRSMAPED_REQ_LIVE_PLAY, &payload);
        check(wait_fact(&a, TORIRSMAPED_FACT_LIVE_PLAY, 2000) >= 0 && a.model.play_browser
                  && a.model.play_pid <= 0 && !pid_alive(pid_before),
            "play: a browser window stops the native client");
        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_RUN, &payload);
        at = wait_run_done(&a, &status, &step);
        check(at >= 0 && status == EDITOR_HOST_OK && strstr(a.model.run_message, "no play tab")
                  && a.model.play_pid <= 0,
            "play: RUN for a browser window starts nothing and names the (missing) web page");

        mark(&a);
        send_live(&a, TORIRSMAPED_REQ_LIVE_DETACH, &payload);
        pump();
        unsetenv("TORIRS_SIM_HOTKEY");
        unsetenv("TORIRSMAPED_PLAY_ENV_TORIRS_TEST_MARK");
    }

    /* the server closes with no link bound left running */
    ToriRSMapEd_SessionFree(&a.session);
    ToriRSMapEd_SessionFree(&b.session);
    ToriRSMapEd_Close(maped);
    free(maped);
    free(mock);
    if( peer > 0 )
        stop_pid(peer);
    g_conn_count = 0;

    world_pair_checks(scratch, peer_script, fake_script, play_script, repo_root);
    session_boot_submit_checks(scratch, fake_script, repo_root);

    printf("live_editor_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
