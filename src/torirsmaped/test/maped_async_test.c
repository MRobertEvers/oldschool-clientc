/*
 * The editor's requests to its server do not wait (editor_host.h, "requests
 * that do not wait"): this drives editor_host_remote.c's request queue against
 * a fake server this test plays itself, over a real loopback socket, so the
 * answers can come late, split, interleaved with broadcasts, after a timeout,
 * or never (the connection dropped).
 *
 *   maped_async_test
 *
 * One thread: the client never blocks, so the test can be the server between
 * its calls. Built with TORIRS_MAPED_NO_EMBED (the client half only).
 */

#include "editor/editor_host.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_buf.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "torirsmaped/torirs_maped_links.h"
#include "torirsmaped/torirs_maped_build.h"
#include "editor/editor_openset.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped_files.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
int
main(void)
{
    printf("maped_async_test: SKIPPED on Windows: a POSIX socket harness\n");
    return 0;
}
#else

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

static int g_checks;
static int g_failed;

/* Every send() of this process, counted: a request is ONE send (header and
 * payload together), never a header alone that a close could strand. */
static int g_sends;

ssize_t
send(
    int fd,
    const void* data,
    size_t length,
    int flags)
{
    g_sends++;
    return sendto(fd, data, length, flags, NULL, 0);
}

#define CHECK(cond, what)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        g_checks++;                                                                                                    \
        if( !(cond) )                                                                                                  \
        {                                                                                                              \
            g_failed++;                                                                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, what);                                                       \
        }                                                                                                              \
    } while( 0 )

static void
sleep_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

/* ---- the fake server's side of the wire ---------------------------------- */

static void
srv_write(
    int fd,
    const uint8_t* data,
    size_t length)
{
    size_t at = 0;
    while( at < length )
    {
        ssize_t sent = send(fd, data + at, length - at, 0);
        if( sent <= 0 )
        {
            printf("maped_async_test: send failed\n");
            exit(1);
        }
        at += (size_t)sent;
    }
}

/** One frame as bytes into `out` (which must hold 8 + length). */
static size_t
frame_bytes(
    uint8_t* out,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    ToriRSMapEd_WriteU32(out, type);
    ToriRSMapEd_WriteU32(out + 4, length);
    if( length > 0 )
        memcpy(out + 8, body, length);
    return 8 + length;
}

static void
srv_frame(
    int fd,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    uint8_t buffer[512];
    assert(length + 8 <= sizeof(buffer));
    srv_write(fd, buffer, frame_bytes(buffer, type, body, length));
}

static size_t
status_frame(
    uint8_t* out,
    uint32_t request,
    uint32_t status,
    uint32_t extra)
{
    uint8_t body[12];
    ToriRSMapEd_WriteU32(body, request);
    ToriRSMapEd_WriteU32(body + 4, status);
    ToriRSMapEd_WriteU32(body + 8, extra);
    return frame_bytes(out, TORIRSMAPED_FACT_STATUS, body, sizeof(body));
}

static size_t
state_frame(
    uint8_t* out,
    uint32_t key,
    int32_t value)
{
    uint8_t body[16];
    ToriRSMapEd_WriteU32(body, 1);
    ToriRSMapEd_WriteU32(body + 4, key);
    ToriRSMapEd_WriteU32(body + 8, 1);
    ToriRSMapEd_WriteU32(body + 12, (uint32_t)value);
    return frame_bytes(out, TORIRSMAPED_FACT_STATE, body, sizeof(body));
}

/** An empty page: status OK, total 0, page 0, size 10, no rows. */
static size_t
page_frame(uint8_t* out)
{
    uint8_t body[20];
    ToriRSMapEd_WriteU32(body, EDITOR_HOST_OK);
    ToriRSMapEd_WriteU32(body + 4, 0);
    ToriRSMapEd_WriteU32(body + 8, 0);
    ToriRSMapEd_WriteU32(body + 12, 10);
    ToriRSMapEd_WriteU32(body + 16, 0);
    return frame_bytes(out, TORIRSMAPED_FACT_CATALOG_PAGE, body, sizeof(body));
}

/** Read one whole request frame the client sent: its type (body skipped).
 *  Waits up to a second, then answers 0. */
static uint32_t
srv_read_request(int fd)
{
    uint8_t header[8];
    size_t got = 0;
    uint32_t length;
    struct pollfd pfd;

    pfd.fd = fd;
    pfd.events = POLLIN;
    while( got < sizeof(header) )
    {
        ssize_t n;
        if( poll(&pfd, 1, 1000) <= 0 )
            return 0;
        n = recv(fd, header + got, sizeof(header) - got, 0);
        if( n <= 0 )
            return 0;
        got += (size_t)n;
    }
    length = ToriRSMapEd_ReadU32(header + 4);
    while( length > 0 )
    {
        uint8_t sink[256];
        ssize_t n;
        if( poll(&pfd, 1, 1000) <= 0 )
            return 0;
        n = recv(fd, sink, length < sizeof(sink) ? length : sizeof(sink), 0);
        if( n <= 0 )
            return 0;
        length -= (uint32_t)n;
    }
    return ToriRSMapEd_ReadU32(header);
}

/** Read exactly `length` bytes (a second at most). 1 when they came. */
static int
srv_read_exact(
    int fd,
    uint8_t* out,
    size_t length)
{
    size_t got = 0;
    struct pollfd pfd;

    pfd.fd = fd;
    pfd.events = POLLIN;
    while( got < length )
    {
        ssize_t n;
        if( poll(&pfd, 1, 1000) <= 0 )
            return 0;
        n = recv(fd, out + got, length - got, 0);
        if( n <= 0 )
            return 0;
        got += (size_t)n;
    }
    return 1;
}

/** Accept a client that began connecting and answer its HELLO (no world). */
static int
srv_accept_hello(
    struct EditorHost* host,
    int listener,
    uint32_t caps)
{
    int server = accept(listener, NULL, NULL);
    uint8_t hello[16];
    int ready = 0;

    if( server < 0 )
    {
        printf("maped_async_test: accept failed\n");
        exit(1);
    }
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_HELLO, "accept: HELLO first");
    ToriRSMapEd_WriteU32(hello, TORIRSMAPED_PROTO_VERSION);
    ToriRSMapEd_WriteU32(hello + 4, 1);
    ToriRSMapEd_WriteU32(hello + 8, 9);
    ToriRSMapEd_WriteU32(hello + 12, caps);
    srv_frame(server, TORIRSMAPED_FACT_HELLO, hello, sizeof(hello));
    for( int i = 0; i < 200 && ready == 0; i++ )
    {
        ready = Editor_HostMapEdConnectPoll(host);
        if( ready == 0 )
            sleep_ms(5);
    }
    CHECK(ready == 1, "accept: connected");
    return server;
}

/* ---- the client's fact sink ------------------------------------------------ */

struct sink_state
{
    struct EditorHost* host;
    int states;
    int32_t last_value;
    /** A request begun from inside the handler (0 none). */
    uint32_t asked_inside;
};

static void
on_state(
    void* user_data,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct sink_state* state = user_data;
    (void)key;
    state->states++;
    state->last_value = count > 0 ? values[0] : 0;
    /* Beginning a request only queues bytes: legal from inside the drain. */
    if( state->last_value == 77 )
        state->asked_inside = Editor_HostMapEdRequestBegin(state->host, TORIRSMAPED_REQ_REDO, NULL, 0, 0);
}

/** What the ordering test saw, in stream order: 'S<value>' for a state fact,
 *  'A<n>' for the answer of the n-th ticket it began. */
struct order_log
{
    struct EditorHost* host;
    uint32_t tickets[8];
    int ticket_count;
    char seen[128];
    enum EditorHost_Status status[8];
    uint32_t extra[8];
};

static void
order_on_state(
    void* user_data,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct order_log* log = user_data;
    size_t at = strlen(log->seen);
    (void)key;
    snprintf(log->seen + at, sizeof(log->seen) - at, "S%d ", count > 0 ? values[0] : -1);
}

static void
order_on_answer(
    void* ctx,
    uint32_t ticket)
{
    struct order_log* log = ctx;
    size_t at = strlen(log->seen);
    for( int i = 0; i < log->ticket_count; i++ )
        if( log->tickets[i] == ticket )
        {
            /* Like a fact handler: take the status, never wait. */
            (void)Editor_HostMapEdStatusTake(log->host, ticket, &log->status[i], &log->extra[i]);
            snprintf(log->seen + at, sizeof(log->seen) - at, "A%d ", i);
            return;
        }
    snprintf(log->seen + at, sizeof(log->seen) - at, "A? ");
}

static double
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/**
 * Edits queued behind a slow server (design "Debugging while editing"): three
 * CMDs of one stroke (one run, one ticket), an UNDO, one more CMD, all begun
 * at once while the server sits on them -- nothing waits, the server reads
 * them in the order issued, and their answers are heard of in stream order
 * between the facts around them, whether the drain read them or a pump
 * without a sink did (kept as marks for the next drain).
 */
static void
test_edit_ordering(
    struct EditorHost* host,
    int server)
{
    struct order_log log;
    struct EditorHostMapEdFacts sink;
    struct Editor_Cmd cmd;
    uint8_t wire[512];
    size_t at;
    double t0;
    uint32_t run;
    uint32_t joined;

    memset(&log, 0, sizeof(log));
    memset(&sink, 0, sizeof(sink));
    memset(&cmd, 0, sizeof(cmd));
    log.host = host;
    sink.user_data = &log;
    sink.on_state = order_on_state;
    cmd.kind = EDITOR_CMD_TILE;
    Editor_HostMapEdSetAnswerHook(host, order_on_answer, &log);

    t0 = now_ms();
    run = Editor_HostMapEdCmdBegin(host, &cmd, 0);
    joined = Editor_HostMapEdCmdBegin(host, &cmd, 1);
    CHECK(run != 0 && joined == run, "ordering: a stroke's second CMD joins the first's run");
    CHECK(Editor_HostMapEdCmdBegin(host, &cmd, 1) == run, "ordering: and the third");
    log.tickets[0] = run;
    log.tickets[1] = Editor_HostMapEdHistoryBegin(host, 0);
    log.tickets[2] = Editor_HostMapEdCmdBegin(host, &cmd, 1);
    log.ticket_count = 3;
    CHECK(log.tickets[2] != run, "ordering: a CMD behind the UNDO opens a run of its own (the UNDO is newer)");
    CHECK(now_ms() - t0 < 50.0, "ordering: issuing five requests to a server that is not answering waited for nothing");
    CHECK(Editor_HostMapEdRequestsInFlight(host) == 3, "ordering: three records for five requests");

    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "ordering: the server read CMD 1 first");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "ordering: CMD 2");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "ordering: CMD 3");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_UNDO, "ordering: then the UNDO");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "ordering: then the last CMD");

    /* The injected delay: nothing answered yet, and a pump finds nothing. */
    sleep_ms(30);
    (void)Editor_HostMapEdDrainFacts(host, &sink);
    CHECK(log.seen[0] == '\0', "ordering: no answer heard before the server answers");

    /* The run's three answers (the second refused), each echo before its
     * answer as the server sends them; the UNDO's; the last CMD's. */
    at = state_frame(wire, 1, 1);
    at += status_frame(wire + at, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK, 0);
    at += status_frame(wire + at, TORIRSMAPED_REQ_CMD, EDITOR_HOST_REFUSED, 0);
    at += status_frame(wire + at, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK, 0);
    at += state_frame(wire + at, 1, 2);
    at += status_frame(wire + at, TORIRSMAPED_REQ_UNDO, EDITOR_HOST_OK, 2);
    srv_write(server, wire, at);
    /* Read by a pump with no sink (as a synchronous wait elsewhere would):
     * the answers are kept as marks between the facts. */
    for( int i = 0; i < 50 && Editor_HostMapEdRequestsInFlight(host) > 1; i++ )
    {
        (void)Editor_HostMapEdPump(host);
        sleep_ms(5);
    }
    CHECK(log.seen[0] == '\0', "ordering: a pump without a sink tells nobody yet");
    at = state_frame(wire, 1, 3);
    at += status_frame(wire + at, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK, 0);
    srv_write(server, wire, at);
    for( int i = 0; i < 200 && strstr(log.seen, "A2") == NULL; i++ )
    {
        (void)Editor_HostMapEdDrainFacts(host, &sink);
        sleep_ms(5);
    }
    CHECK(strcmp(log.seen, "S1 A0 S2 A1 S3 A2 ") == 0, "ordering: answers heard in stream order between the facts");
    if( strcmp(log.seen, "S1 A0 S2 A1 S3 A2 ") != 0 )
        printf("  seen: %s\n", log.seen);
    CHECK(log.status[0] == EDITOR_HOST_REFUSED && log.extra[0] == 1,
        "ordering: the run's one status is its first refusal, with one refused");
    CHECK(log.status[1] == EDITOR_HOST_OK && log.extra[1] == 2, "ordering: the UNDO's count");
    CHECK(log.status[2] == EDITOR_HOST_OK && log.extra[2] == 0, "ordering: the last CMD accepted");
    CHECK(Editor_HostMapEdRequestsInFlight(host) == 0, "ordering: nothing left in flight");
    Editor_HostMapEdSetAnswerHook(host, NULL, NULL);
}

static enum EditorHost_RequestState
pump_until(
    struct EditorHost* host,
    uint32_t ticket);

/** A FACT_CATALOG_RECORD body: `sources` source paths, one field (key,
 *  value, source), and the NOWAIT tail. */
static uint32_t
record_body(
    uint8_t* out,
    uint32_t status,
    int sources,
    uint32_t done,
    uint32_t total)
{
    static const char* const paths[] = { "scripts/shop/osrs243/shop.obj", "scripts/shop/torirs/shop.obj" };
    struct ToriRSMapEdBuf buf;
    uint32_t length;

    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, status);
    ToriRSMapEd_PutU32(&buf, TORIRSMAPED_CATALOG_OBJ);
    ToriRSMapEd_PutU32(&buf, (uint32_t)-1);
    ToriRSMapEd_PutString(&buf, "thistle_tea");
    ToriRSMapEd_PutString(&buf, sources ? "Thistle tea" : "");
    ToriRSMapEd_PutU32(&buf, 0);
    ToriRSMapEd_PutU32(&buf, (uint32_t)sources);
    for( int i = 0; i < sources; i++ )
    {
        ToriRSMapEd_PutString(&buf, paths[i]);
        ToriRSMapEd_PutU32(&buf, 1u << i);
        ToriRSMapEd_PutU32(&buf, 10u + (uint32_t)i);
    }
    ToriRSMapEd_PutU32(&buf, sources ? 1 : 0);
    if( sources )
    {
        ToriRSMapEd_PutString(&buf, "cost");
        ToriRSMapEd_PutString(&buf, "12");
        ToriRSMapEd_PutU32(&buf, 1);
    }
    ToriRSMapEd_PutU32(&buf, done);
    ToriRSMapEd_PutU32(&buf, total);
    length = (uint32_t)ToriRSMapEd_BufAvailable(&buf);
    memcpy(out, ToriRSMapEd_BufPeek(&buf), length);
    ToriRSMapEd_BufFree(&buf);
    return length;
}

/**
 * A record asked while the server's catalog is still being read (the warm
 * build): the server answers BUSY at once with its progress -- not a record
 * without its sources -- and the asker asks again until the answer is the
 * whole record (package T's regression: a BUSY read as "no sources").
 */
static void
test_record_during_warm_build(
    int port,
    int listener)
{
    struct EditorHost host;
    int server;
    uint8_t body[1024];
    uint8_t frame[1100];
    uint8_t request[256];
    uint32_t length;
    struct EditorHost_CatalogRecord record;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    uint32_t ticket;
    int asks = 0;
    int whole = 0;

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "record: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT);
    while( !whole && asks < 5 )
    {
        int done;
        ticket = Editor_HostMapEdCatalogRecordBegin(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea");
        asks++;
        CHECK(srv_read_exact(server, request, 8) == 1 && ToriRSMapEd_ReadU32(request) == TORIRSMAPED_REQ_CATALOG_RECORD,
            "record: the server read CATALOG_RECORD");
        length = ToriRSMapEd_ReadU32(request + 4);
        CHECK(length == 4 + 4 + 4 + 11 + 4 && srv_read_exact(server, request + 8, length) == 1
                  && ToriRSMapEd_ReadU32(request + 8 + length - 4) == TORIRSMAPED_CATALOG_RECORD_NOWAIT,
            "record: the request carries NOWAIT");
        /* Two answers during the build, then the whole record. */
        length = asks < 3 ? record_body(body, EDITOR_HOST_BUSY, 0, 30u * (uint32_t)asks, 100)
                          : record_body(body, EDITOR_HOST_OK, 2, 1, 1);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_RECORD, body, length));
        CHECK(pump_until(&host, ticket) == EDITOR_HOST_REQUEST_DONE, "record: answered");
        done = Editor_HostMapEdCatalogRecordTake(&host, ticket, &status, &record);
        CHECK(done == 1, "record: taken");
        if( status == EDITOR_HOST_BUSY )
        {
            CHECK(record.source_count == 0 && record.field_count == 0 && record.progress_total == 100
                      && record.progress_done == 30u * (uint32_t)asks,
                "record: BUSY is no record, with the build's progress");
        }
        else
        {
            whole = 1;
            CHECK(status == EDITOR_HOST_OK, "record: the last answer is OK");
            CHECK(record.source_count == 2 && strcmp(record.sources[1].path, "scripts/shop/torirs/shop.obj") == 0,
                "record: with every source it names");
            CHECK(record.field_count == 1 && strcmp(record.fields[0].key, "cost") == 0, "record: and its fields");
        }
        Editor_HostCatalogRecordFree(&record);
    }
    CHECK(whole && asks == 3, "record: asked three times, the third whole");
    Editor_HostClose(&host);
    close(server);
}

/**
 * A save and what is issued behind it (design: the window never waits): an
 * edit issued while a Save is in flight, and a Submit pressed then, reach the
 * server AFTER the save -- the save covers what was issued before it, the
 * edit lands after it, and the Submit (which saves and builds what is saved)
 * starts only once the save is done -- and none of it waits.
 */
static void
test_save_then_edit_and_submit(
    int port,
    int listener)
{
    struct EditorHost host;
    struct Editor_Cmd cmd;
    uint8_t wire[256];
    size_t at;
    int server;
    double t0;
    uint32_t save;
    uint32_t edit;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    uint32_t extra = 0;

    memset(&host, 0, sizeof(host));
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = EDITOR_CMD_TILE;
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "save: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_CATALOG);
    t0 = now_ms();
    save = Editor_HostMapEdSaveAllBegin(&host);
    edit = Editor_HostMapEdCmdBegin(&host, &cmd, 0);
    CHECK(Editor_HostMapEdLiveSend(&host, TORIRSMAPED_REQ_SUBMIT, wire, 0) == 1, "save: Submit sent during the save");
    CHECK(save != 0 && edit != 0 && now_ms() - t0 < 50.0, "save: save, edit and Submit issued without waiting");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_ALL, "save: the server reads the save first");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "save: then the edit issued during it");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SUBMIT, "save: then the Submit, after both");
    CHECK(Editor_HostMapEdStatusTake(&host, save, &status, &extra) == 0, "save: pending while the server saves");
    at = status_frame(wire, TORIRSMAPED_REQ_SAVE_ALL, EDITOR_HOST_OK, 4);
    at += status_frame(wire + at, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK, 0);
    srv_write(server, wire, at);
    CHECK(pump_until(&host, save) == EDITOR_HOST_REQUEST_DONE, "save: the save's answer");
    CHECK(Editor_HostMapEdStatusTake(&host, save, &status, &extra) == 1 && status == EDITOR_HOST_OK && extra == 4,
        "save: OK, 4 documents (what was issued before it)");
    CHECK(pump_until(&host, edit) == EDITOR_HOST_REQUEST_DONE, "save: the edit's answer after it");
    CHECK(Editor_HostMapEdStatusTake(&host, edit, &status, NULL) == 1 && status == EDITOR_HOST_OK, "save: edit OK");
    Editor_HostClose(&host);
    close(server);
}

/**
 * The long tail's helper (Editor_HostMapEdAskRecord / AskQuery): the first
 * ask answers "pending" at once and sends one request; asking again while it
 * is on its way sends nothing; the answer completes the row; a fresh answer
 * is served from the cache with no request.
 */
static void
test_ask_pending_rows(
    int port,
    int listener)
{
    struct EditorHost host;
    uint8_t body[1024];
    uint8_t frame[1100];
    uint32_t length;
    int server;
    double t0;
    const struct EditorHost_CatalogRecord* record = NULL;
    const struct EditorHost_CatalogPage* page = NULL;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    int got = 0;
    intptr_t const live_before = ToriMem_LiveTotal();

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "ask: connect begins");
    server = srv_accept_hello(&host, listener,
        TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT | TORIRSMAPED_CAP_CATALOG_PROGRESS);
    t0 = now_ms();
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 0,
        "ask: the first ask is pending");
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 0,
        "ask: asked again while on its way: still pending");
    CHECK(Editor_HostMapEdAskQuery(&host, TORIRSMAPED_CATALOG_LOC, "crate", 0, 0, 10, &status, &page) == 0,
        "ask: a query, pending");
    CHECK(now_ms() - t0 < 50.0, "ask: nothing waited");
    CHECK(Editor_HostMapEdRequestsInFlight(&host) == 2, "ask: one request per question, not per ask");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_RECORD, "ask: the server read the record question");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_QUERY, "ask: and the query");
    length = record_body(body, EDITOR_HOST_OK, 2, 1, 1);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_RECORD, body, length));
    {
        uint8_t page_body[32];
        ToriRSMapEd_WriteU32(page_body, EDITOR_HOST_OK);
        ToriRSMapEd_WriteU32(page_body + 4, 0);
        ToriRSMapEd_WriteU32(page_body + 8, 0);
        ToriRSMapEd_WriteU32(page_body + 12, 10);
        ToriRSMapEd_WriteU32(page_body + 16, 0);
        ToriRSMapEd_WriteU32(page_body + 20, 0);
        ToriRSMapEd_WriteU32(page_body + 24, 1);
        ToriRSMapEd_WriteU32(page_body + 28, 1);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_PAGE, page_body, sizeof(page_body)));
    }
    for( int i = 0; i < 200 && !got; i++ )
    {
        got = Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record);
        if( !got )
            sleep_ms(5);
    }
    CHECK(got == 1 && status == EDITOR_HOST_OK && record && record->source_count == 2,
        "ask: the pending row completes with the whole record");
    got = 0;
    for( int i = 0; i < 200 && !got; i++ )
    {
        got = Editor_HostMapEdAskQuery(&host, TORIRSMAPED_CATALOG_LOC, "crate", 0, 0, 10, &status, &page);
        if( !got )
            sleep_ms(5);
    }
    CHECK(got == 1 && status == EDITOR_HOST_OK && page && page->page_size == 10, "ask: the query's row completes");
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 1
              && Editor_HostMapEdRequestsInFlight(&host) == 0,
        "ask: a fresh answer comes from the cache, no request");
    Editor_HostClose(&host);
    /* Both answers were still kept when it closed: as decoded and as they came. */
    CHECK(ToriMem_LiveTotal() == live_before, "ask: closing the link frees the answers it kept");
    close(server);
}

/**
 * Package y6's conversions, none of which waits: the window's dial (HELLO
 * asked, answered on a later poll: what the web's link needs, a page cannot
 * wait inside C), a catalog record in the synchronous calls' shape from the
 * cache (BUSY while on its way, then the caller's own copy, then no request
 * while fresh), a Copy to new's SAVE_AS taken later with its id, and a close
 * nobody waits for.
 */
static void
test_dial_cached_copy_close(
    int port,
    int listener)
{
    struct EditorHost host;
    struct EditorHost_CatalogRecord record;
    uint8_t body[1024];
    uint8_t frame[1100];
    uint32_t length;
    uint32_t ticket;
    uint32_t extra = 0;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    int server;
    int got = 0;
    double t0;

    memset(&host, 0, sizeof(host));
    t0 = now_ms();
    CHECK(Editor_HostOpenMapEdDialBegin(&host, "127.0.0.1", port, TORIRSMAPED_ROLE_GENERIC, 0) == 1,
        "dial: begins without HELLO's answer");
    CHECK(now_ms() - t0 < 50.0, "dial: nothing waited");
    CHECK(Editor_HostMapEdConnectPoll(&host) == 0, "dial: not connected until HELLO is answered");
    server = srv_accept_hello(&host, listener,
        TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT | TORIRSMAPED_CAP_CATALOG_PROGRESS);

    CHECK(Editor_HostMapEdCatalogRecordCached(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &record)
              == EDITOR_HOST_BUSY,
        "cached: BUSY while the answer is on its way");
    CHECK(record.storage == NULL && record.field_count == 0, "cached: an empty record meanwhile");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_RECORD, "cached: one question asked");
    length = record_body(body, EDITOR_HOST_OK, 2, 1, 1);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_RECORD, body, length));
    for( int i = 0; i < 200 && !got; i++ )
    {
        status = Editor_HostMapEdCatalogRecordCached(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &record);
        got = status != EDITOR_HOST_BUSY;
        if( !got )
        {
            Editor_HostCatalogRecordFree(&record);
            sleep_ms(5);
        }
    }
    CHECK(got && status == EDITOR_HOST_OK && record.source_count == 2, "cached: the caller's own whole record");
    Editor_HostCatalogRecordFree(&record);
    CHECK(Editor_HostMapEdCatalogRecordCached(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &record)
                  == EDITOR_HOST_OK
              && Editor_HostMapEdRequestsInFlight(&host) == 0,
        "cached: a fresh answer again, a second copy, no request");
    Editor_HostCatalogRecordFree(&record);

    t0 = now_ms();
    ticket = Editor_HostMapEdSaveAsBegin(&host, EDITOR_DOC_CFG, "npc:tanner", "npc:tanner_copy");
    CHECK(ticket != 0 && now_ms() - t0 < 50.0, "copy: SAVE_AS begun, nothing waited");
    CHECK(Editor_HostMapEdStatusTake(&host, ticket, &status, &extra) == 0, "copy: pending until answered");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_AS, "copy: the server read SAVE_AS");
    srv_write(server, frame, status_frame(frame, TORIRSMAPED_REQ_SAVE_AS, EDITOR_HOST_OK, 4242));
    got = 0;
    for( int i = 0; i < 200 && !got; i++ )
    {
        (void)Editor_HostMapEdPump(&host);
        got = Editor_HostMapEdStatusTake(&host, ticket, &status, &extra);
        if( !got )
            sleep_ms(5);
    }
    CHECK(got && status == EDITOR_HOST_OK && extra == 4242, "copy: taken later, with the new id");

    CHECK(Editor_HostMapEdDocCloseSend(&host, EDITOR_DOC_SQUARE, "m50_50") == 1, "close: sent");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_DOC_CLOSE, "close: the server read DOC_CLOSE");
    srv_write(server, frame, status_frame(frame, TORIRSMAPED_REQ_DOC_CLOSE, EDITOR_HOST_OK, 0));
    for( int i = 0; i < 200 && Editor_HostMapEdRequestsInFlight(&host) > 0; i++ )
    {
        (void)Editor_HostMapEdPump(&host);
        sleep_ms(5);
    }
    CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "close: its answer taken off the wire and thrown away");
    Editor_HostClose(&host);
    close(server);
}

/**
 * Sixteen squares added in one frame (a 4x4 window in one gesture) while the
 * server has not answered: the open set keeps all sixteen, in order, once
 * each (editor_openset.h; one pending slot kept only the last), a close of a
 * pending one cancels it, a replace empties the set -- and the sixteen
 * DOC_OPENs go out back to back, all read by the server before any answer,
 * so the set opens after one round of answers, not sixteen.
 */
static void
test_open_set_parallel(
    int port,
    int listener)
{
    struct Editor_OpenSet set;
    struct EditorHost host;
    uint32_t tickets[EDITOR_OPENSET_MAX];
    int server;
    int read = 0;
    int done = 0;
    double t0;

    memset(&set, 0, sizeof(set));
    for( int x = 48; x < 52; x++ )
        for( int z = 48; z < 52; z++ )
            CHECK(Editor_OpenSetAdd(&set, x, z, z == 51 ? "maps/torirs" : "") == 1, "openset: an add joins");
    CHECK(Editor_OpenSetAdd(&set, 49, 49, "") == 1 && set.count == 16, "openset: a square asked again keeps one place");
    CHECK(Editor_OpenSetAdd(&set, 60, 60, "") == 0 && set.count == 16, "openset: a seventeenth is refused, not lost silently");
    CHECK(set.refs[0].map_x == 48 && set.refs[0].map_z == 48 && set.refs[15].map_x == 51 && set.refs[15].map_z == 51
              && strcmp(set.refs[3].storage, "maps/torirs") == 0,
        "openset: in the order asked, with their storage");
    CHECK(Editor_OpenSetRemove(&set, 50, 50) == 1 && set.count == 15 && set.refs[10].map_x == 50 && set.refs[10].map_z == 51,
        "openset: closing a pending square cancels it; the rest keep their order");
    CHECK(Editor_OpenSetRemove(&set, 50, 50) == 0, "openset: cancelling it again finds nothing");
    Editor_OpenSetAdd(&set, 50, 50, "");
    Editor_OpenSetClear(&set);
    CHECK(set.count == 0, "openset: a replacing Open lets the pending adds lapse");

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "openset: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_CATALOG);
    t0 = now_ms();
    for( int i = 0; i < EDITOR_OPENSET_MAX; i++ )
    {
        char key[32];
        snprintf(key, sizeof(key), "m%d_%d", 48 + i / 4, 48 + i % 4);
        tickets[i] = Editor_HostMapEdDocOpenBegin(&host, EDITOR_DOC_SQUARE, key);
    }
    CHECK(now_ms() - t0 < 50.0 && Editor_HostMapEdRequestsInFlight(&host) == 16,
        "openset: sixteen opens asked in one frame, nothing waited");
    for( int i = 0; i < EDITOR_OPENSET_MAX; i++ )
        read += srv_read_request(server) == TORIRSMAPED_REQ_DOC_OPEN;
    CHECK(read == 16, "openset: the server holds all sixteen before answering any (they went out back to back)");
    for( int i = 0; i < EDITOR_OPENSET_MAX; i++ )
    {
        uint8_t body[64];
        uint8_t frame[96];
        struct ToriRSMapEdBuf buf;
        char key[32];
        uint32_t length;
        snprintf(key, sizeof(key), "m%d_%d", 48 + i / 4, 48 + i % 4);
        memset(&buf, 0, sizeof(buf));
        ToriRSMapEd_PutU32(&buf, EDITOR_HOST_OK);
        ToriRSMapEd_PutU32(&buf, EDITOR_DOC_SQUARE);
        ToriRSMapEd_PutString(&buf, key);
        ToriRSMapEd_PutString(&buf, "");
        ToriRSMapEd_PutU32(&buf, 0);
        ToriRSMapEd_PutU32(&buf, 2);
        ToriRSMapEd_PutU32(&buf, 1);
        ToriRSMapEd_PutU32(&buf, 1);
        length = (uint32_t)ToriRSMapEd_BufAvailable(&buf);
        memcpy(body, ToriRSMapEd_BufPeek(&buf), length);
        ToriRSMapEd_BufFree(&buf);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_DOC_TEXT, body, length));
    }
    for( int i = 0; i < EDITOR_OPENSET_MAX; i++ )
    {
        struct EditorHost_DocText text;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        if( pump_until(&host, tickets[i]) == EDITOR_HOST_REQUEST_DONE
            && Editor_HostMapEdDocOpenTake(&host, tickets[i], &status, &text) == 1 && status == EDITOR_HOST_OK )
            done++;
        Editor_HostDocTextFree(&text);
    }
    CHECK(done == 16, "openset: all sixteen documents arrive from one round of answers");
    Editor_HostClose(&host);
    close(server);
}

/** "Where used" asked a slice at a time without waiting: pending until the
 *  server answers, then the rows and the cursor to go on from. */
static void
test_uses_begin_take(
    int port,
    int listener)
{
    struct EditorHost host;
    struct EditorHost_CatalogUses uses;
    struct ToriRSMapEdBuf buf;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    uint8_t body[256];
    uint8_t frame[300];
    uint32_t length;
    uint32_t ticket;
    int server;

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "uses: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_USES);
    ticket = Editor_HostMapEdCatalogUsesBegin(&host, TORIRSMAPED_CATALOG_OBJ, "thistle_tea", 0);
    CHECK(ticket != 0 && Editor_HostMapEdCatalogUsesTake(&host, ticket, &status, &uses) == 0, "uses: pending at once");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_USES, "uses: the server read the slice");
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, EDITOR_HOST_OK);
    ToriRSMapEd_PutU32(&buf, TORIRSMAPED_CATALOG_OBJ);
    ToriRSMapEd_PutString(&buf, "thistle_tea");
    ToriRSMapEd_PutU32(&buf, 7);
    ToriRSMapEd_PutU32(&buf, 3);
    ToriRSMapEd_PutU32(&buf, 10);
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutString(&buf, "scripts/shop/torirs/shop.rs2");
    ToriRSMapEd_PutU32(&buf, 12);
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutString(&buf, "inv_add(inv, thistle_tea, 1);");
    length = (uint32_t)ToriRSMapEd_BufAvailable(&buf);
    memcpy(body, ToriRSMapEd_BufPeek(&buf), length);
    ToriRSMapEd_BufFree(&buf);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_USES, body, length));
    CHECK(pump_until(&host, ticket) == EDITOR_HOST_REQUEST_DONE, "uses: answered");
    CHECK(Editor_HostMapEdCatalogUsesTake(&host, ticket, &status, &uses) == 1 && status == EDITOR_HOST_OK
              && uses.row_count == 1 && uses.next_cursor == 7 && uses.rows[0].line == 12,
        "uses: the slice's row and the cursor to go on from");
    Editor_HostCatalogUsesFree(&uses);
    Editor_HostClose(&host);
    close(server);
}

/** A folder listed and a file read through the server (FILE_LIST /
 *  FILE_READ): pending at once, then the entries and the bytes. */
static void
test_files_ask(
    int port,
    int listener)
{
    struct EditorHost host;
    struct ToriRSMapEdBuf buf;
    const struct EditorHost_FileList* list = NULL;
    const struct EditorHost_FileData* data = NULL;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    uint8_t frame[512];
    int server;
    int got = 0;

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "files: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_FILES);
    CHECK(Editor_HostMapEdAskFileList(&host, "scripts/shop/torirs", &status, &list) == 0, "files: a listing is pending");
    CHECK(Editor_HostMapEdAskFileRead(&host, "scripts/shop/torirs/a.rs2", &status, &data) == 0, "files: a read too");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_FILE_LIST, "files: FILE_LIST is 110 on the wire");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_FILE_READ, "files: FILE_READ is 111");
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&buf, "scripts/shop/torirs");
    ToriRSMapEd_PutU32(&buf, 0);
    ToriRSMapEd_PutU32(&buf, 2);
    ToriRSMapEd_PutString(&buf, "a.rs2");
    ToriRSMapEd_PutU32(&buf, 0);
    ToriRSMapEd_PutU32(&buf, 9);
    ToriRSMapEd_PutString(&buf, "quests");
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutU32(&buf, 0);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_FILE_LIST, ToriRSMapEd_BufPeek(&buf),
                                 (uint32_t)ToriRSMapEd_BufAvailable(&buf)));
    ToriRSMapEd_BufFree(&buf);
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&buf, "scripts/shop/torirs/a.rs2");
    ToriRSMapEd_PutU32(&buf, 9);
    ToriRSMapEd_PutU32(&buf, 0);
    ToriRSMapEd_PutU32(&buf, 9);
    ToriRSMapEd_BufWrite(&buf, (const uint8_t*)"[proc,a]\n", 9);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_FILE_READ, ToriRSMapEd_BufPeek(&buf),
                                 (uint32_t)ToriRSMapEd_BufAvailable(&buf)));
    ToriRSMapEd_BufFree(&buf);
    for( int i = 0; i < 200 && !got; i++ )
    {
        got = Editor_HostMapEdAskFileList(&host, "scripts/shop/torirs", &status, &list);
        if( !got )
            sleep_ms(5);
    }
    CHECK(got && status == EDITOR_HOST_OK && list && list->count == 2 && strcmp(list->entries[1].name, "quests") == 0
              && list->entries[1].is_dir == 1 && list->entries[0].size == 9,
        "files: the listing's entries, folders marked");
    got = 0;
    for( int i = 0; i < 200 && !got; i++ )
    {
        got = Editor_HostMapEdAskFileRead(&host, "scripts/shop/torirs/a.rs2", &status, &data);
        if( !got )
            sleep_ms(5);
    }
    CHECK(got && status == EDITOR_HOST_OK && data && data->length == 9 && data->total == 9
              && strcmp(data->data, "[proc,a]\n") == 0,
        "files: the file's bytes, NUL-terminated");
    Editor_HostClose(&host);
    close(server);
}

/** Pump until `ticket` leaves PENDING or about a second passes. */

static enum EditorHost_RequestState
pump_until(
    struct EditorHost* host,
    uint32_t ticket)
{
    for( int i = 0; i < 200; i++ )
    {
        enum EditorHost_RequestState state;
        (void)Editor_HostMapEdPump(host);
        state = Editor_HostMapEdRequestPoll(host, ticket, NULL, NULL);
        if( state != EDITOR_HOST_REQUEST_PENDING )
            return state;
        sleep_ms(5);
    }
    return EDITOR_HOST_REQUEST_PENDING;
}

/** Pump until the record ask answers (1) or a second passes (0). */
static int
ask_record_until(
    struct EditorHost* host,
    enum EditorHost_Status* status,
    const struct EditorHost_CatalogRecord** record)
{
    for( int i = 0; i < 200; i++ )
    {
        if( Editor_HostMapEdAskRecord(host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", status, record) )
            return 1;
        sleep_ms(5);
    }
    return 0;
}

/**
 * Files changed outside the editor (FACT_CATALOG_CHANGED, package ya): the
 * window asks for the fact once (a CATALOG_QUERY with the WATCH flag) and
 * only of a server that can send it; the fact is taken without a sink and
 * without the unknown-frame abort; every kept answer is forgotten and asked
 * again exactly once, the old one not served meanwhile; the paths and the
 * documents it names reach the window once; REVALIDATE is a ticket whose
 * answer is consumed; an older server is asked nothing.
 */
static void
test_outside_changed(
    int port,
    int listener)
{
    struct EditorHost host;
    struct EditorHost_Outside outside;
    struct ToriRSMapEdBuf fact;
    uint8_t body[1024];
    uint8_t frame[1100];
    uint8_t header[8];
    uint32_t length;
    int server;
    const struct EditorHost_CatalogRecord* record = NULL;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "outside: connect begins");
    server = srv_accept_hello(&host, listener,
        TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT | TORIRSMAPED_CAP_CATALOG_CHANGED);

    /* The opt-in: one CATALOG_QUERY carrying the WATCH flag, once. */
    CHECK(Editor_HostMapEdCatalogWatch(&host) == 1, "outside: watch asked");
    CHECK(Editor_HostMapEdCatalogWatch(&host) == 1, "outside: asked again: nothing more sent");
    CHECK(srv_read_exact(server, header, 8) == 1 && ToriRSMapEd_ReadU32(header) == TORIRSMAPED_REQ_CATALOG_QUERY,
        "outside: the server read a CATALOG_QUERY");
    length = ToriRSMapEd_ReadU32(header + 4);
    CHECK(length == 4 + 4 + 4 + 4 + 4 && srv_read_exact(server, body, length) == 1
              && (ToriRSMapEd_ReadU32(body + 8) & TORIRSMAPED_CATALOG_WATCH) != 0,
        "outside: with the WATCH flag");
    srv_write(server, frame, page_frame(frame));

    /* A record answered and kept. */
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 0,
        "outside: the record asked");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_RECORD, "outside: the server read the record question");
    length = record_body(body, EDITOR_HOST_OK, 1, 1, 1);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_RECORD, body, length));
    CHECK(ask_record_until(&host, &status, &record) == 1 && record && record->source_count == 1,
        "outside: the record kept, one source");
    CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "outside: nothing in flight (the watch page consumed)");

    /* The fact: one path, one document read again, one kept with its text. */
    memset(&fact, 0, sizeof(fact));
    ToriRSMapEd_PutU32(&fact, 5);
    ToriRSMapEd_PutU32(&fact, 2);
    ToriRSMapEd_PutU32(&fact, 1);
    ToriRSMapEd_PutString(&fact, "scripts/quests/quest_thistlewick/torirs/thistle_den.obj");
    ToriRSMapEd_PutU32(&fact, 2);
    ToriRSMapEd_PutU32(&fact, EDITOR_DOC_CFG);
    ToriRSMapEd_PutString(&fact, "obj:thistle_tea");
    ToriRSMapEd_PutU32(&fact, 0);
    ToriRSMapEd_PutString(&fact, "");
    ToriRSMapEd_PutU32(&fact, EDITOR_DOC_CFG);
    ToriRSMapEd_PutString(&fact, "obj:thistle_cake");
    ToriRSMapEd_PutU32(&fact, 1);
    ToriRSMapEd_PutString(&fact, "[thistle_cake]\ncost=5\n");
    length = (uint32_t)ToriRSMapEd_BufAvailable(&fact);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_CHANGED, ToriRSMapEd_BufPeek(&fact), length));
    ToriRSMapEd_BufFree(&fact);
    for( int i = 0; i < 200 && Editor_HostMapEdOutsideSerial(&host) == 0; i++ )
    {
        (void)Editor_HostMapEdPump(&host);
        sleep_ms(5);
    }
    CHECK(Editor_HostMapEdOutsideSerial(&host) == 1, "outside: the fact taken by a pump with no sink, no abort");

    /* The kept record is forgotten: asked again once, the old one not served. */
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 0,
        "outside: the record is asked again, pending (the old answer not served)");
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 0
              && Editor_HostMapEdRequestsInFlight(&host) == 1,
        "outside: asked again while on its way: one request, not two");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_RECORD, "outside: the server read the question once");
    length = record_body(body, EDITOR_HOST_OK, 2, 1, 1);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_RECORD, body, length));
    CHECK(ask_record_until(&host, &status, &record) == 1 && record && record->source_count == 2,
        "outside: the new answer (two sources) replaces it");
    CHECK(Editor_HostMapEdAskRecord(&host, TORIRSMAPED_CATALOG_OBJ, -1, "thistle_tea", &status, &record) == 1
              && Editor_HostMapEdRequestsInFlight(&host) == 0,
        "outside: then fresh from the cache, no request");

    /* What it named, once. */
    CHECK(Editor_HostMapEdOutsideTake(&host, &outside) == 1 && outside.facts == 1 && outside.path_total == 1
              && outside.path_count == 1 && strcmp(outside.paths[0], "scripts/quests/quest_thistlewick/torirs/thistle_den.obj") == 0,
        "outside: the path named");
    CHECK(outside.catalog_revision == 5 && outside.links_revision == 2, "outside: the revisions");
    CHECK(outside.doc_count == 2 && outside.docs[0].state == 0 && strcmp(outside.docs[0].key, "obj:thistle_tea") == 0
              && outside.docs[0].disk == NULL,
        "outside: a document read again on the server");
    CHECK(outside.doc_count == 2 && outside.docs[1].state == 1 && outside.docs[1].disk
              && strcmp(outside.docs[1].disk, "[thistle_cake]\ncost=5\n") == 0,
        "outside: a document kept for its unsaved edits, with the file's text");
    Editor_HostOutsideFree(&outside);
    CHECK(Editor_HostMapEdOutsideTake(&host, &outside) == 0 && outside.facts == 0, "outside: taken once");

    /* The window came back to the front: REVALIDATE, its answer consumed. */
    CHECK(Editor_HostMapEdCatalogRevalidate(&host) == 1, "outside: revalidate sent");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_REVALIDATE, "outside: the server read REVALIDATE");
    ToriRSMapEd_WriteU32(body, EDITOR_HOST_OK);
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_CATALOG_REVALIDATE, body, 4));
    for( int i = 0; i < 100 && Editor_HostMapEdRequestsInFlight(&host) > 0; i++ )
    {
        (void)Editor_HostMapEdPump(&host);
        sleep_ms(5);
    }
    CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "outside: its answer consumed");
    Editor_HostClose(&host);
    close(server);

    /* An older server: asked nothing, and it sends no such fact. */
    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "outside old: connect begins");
    server = srv_accept_hello(&host, listener, TORIRSMAPED_CAP_CATALOG);
    CHECK(Editor_HostMapEdCatalogWatch(&host) == 0, "outside old: no watch asked of a server without the capability");
    CHECK(Editor_HostMapEdCatalogRevalidate(&host) == 0, "outside old: no revalidate either");
    CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "outside old: nothing in flight");
    {
        struct pollfd pfd;
        pfd.fd = server;
        pfd.events = POLLIN;
        CHECK(poll(&pfd, 1, 100) == 0, "outside old: the server read nothing");
    }
    CHECK(Editor_HostMapEdOutsideSerial(&host) == 0, "outside old: nothing taken");
    Editor_HostClose(&host);
    close(server);
}

/** A FACT_WORLD body as a server writes it. */
static uint32_t
world_body(
    uint8_t* out,
    uint32_t kind,
    const char* world,
    const char* label,
    const char* rev,
    const char* root,
    const char* line)
{
    struct ToriRSMapEdBuf buf;
    uint32_t length;
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, kind);
    ToriRSMapEd_PutString(&buf, world);
    ToriRSMapEd_PutString(&buf, label);
    ToriRSMapEd_PutString(&buf, rev);
    ToriRSMapEd_PutString(&buf, root);
    ToriRSMapEd_PutString(&buf, line);
    length = (uint32_t)ToriRSMapEd_BufAvailable(&buf);
    memcpy(out, ToriRSMapEd_BufPeek(&buf), length);
    ToriRSMapEd_BufFree(&buf);
    return length;
}

/** A FACT_LINKS body (OP_ENTITY): status OK, world torirs, one row. */
static uint32_t
links_body(
    uint8_t* out,
    const char* rel,
    int line)
{
    struct ToriRSMapEdBuf buf;
    uint32_t length;
    memset(&buf, 0, sizeof(buf));
    ToriRSMapEd_PutU32(&buf, EDITOR_HOST_OK);
    ToriRSMapEd_PutString(&buf, "torirs");
    ToriRSMapEd_PutString(&buf, "");
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutString(&buf, "[opnpc1,thistle_elder]");
    ToriRSMapEd_PutString(&buf, "opnpc1");
    ToriRSMapEd_PutString(&buf, "thistle_elder");
    ToriRSMapEd_PutString(&buf, rel);
    ToriRSMapEd_PutU32(&buf, (uint32_t)line);
    ToriRSMapEd_PutU32(&buf, TORIRSMAPED_LINK_SPECIFIC);
    ToriRSMapEd_PutU32(&buf, TORIRSMAPED_LINK_OWN);
    ToriRSMapEd_PutU32(&buf, 1);
    ToriRSMapEd_PutU32(&buf, 0);
    ToriRSMapEd_PutString(&buf, "this world's own");
    length = (uint32_t)ToriRSMapEd_BufAvailable(&buf);
    memcpy(out, ToriRSMapEd_BufPeek(&buf), length);
    ToriRSMapEd_BufFree(&buf);
    return length;
}

/**
 * A server with TORIRSMAPED_CAP_WORLD and _LINKS: the connect asks the world
 * after HELLO and is ready only once it is answered; two link questions in
 * flight, the first dropped by its asker before its answer comes (the
 * selection changed) -- its answer is read off the wire and thrown away, the
 * second's arrives whole.
 */
static void
test_world_and_links(
    int port,
    int listener)
{
    struct EditorHost host;
    struct EditorHost_World said;
    int server;
    uint8_t body[1024];
    uint8_t frame[1100];
    uint32_t length;
    int ready = 0;

    memset(&host, 0, sizeof(host));
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "world: connect begins");
    server = accept(listener, NULL, NULL);
    if( server < 0 )
    {
        printf("maped_async_test: accept failed\n");
        exit(1);
    }
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_HELLO, "world: HELLO first");
    {
        uint8_t hello[16];
        ToriRSMapEd_WriteU32(hello, TORIRSMAPED_PROTO_VERSION);
        ToriRSMapEd_WriteU32(hello + 4, 1);
        ToriRSMapEd_WriteU32(hello + 8, 3);
        ToriRSMapEd_WriteU32(hello + 12, TORIRSMAPED_CAP_WORLD | TORIRSMAPED_CAP_LINKS);
        srv_frame(server, TORIRSMAPED_FACT_HELLO, hello, sizeof(hello));
    }
    for( int i = 0; i < 20 && ready == 0; i++ )
    {
        ready = Editor_HostMapEdConnectPoll(&host);
        sleep_ms(5);
    }
    CHECK(ready == 0, "world: HELLO answered, but not ready until the world is");
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_WORLD, "world: the client asked REQ_WORLD after HELLO");
    length = world_body(body, 1, "torirs", "torirs", "osrs243", "/srv/content",
        "serving world torirs (OWN, writable): saves go to its own files");
    srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_WORLD, body, length));
    for( int i = 0; i < 200 && ready == 0; i++ )
    {
        ready = Editor_HostMapEdConnectPoll(&host);
        if( ready == 0 )
            sleep_ms(5);
    }
    CHECK(ready == 1, "world: connected once FACT_WORLD came");
    CHECK(Editor_HostMapEdWorld(&host, &said) == 1, "world: the server said its world");
    CHECK(said.kind == 1 && strcmp(said.world, "torirs") == 0 && strcmp(said.label, "torirs") == 0,
        "world: kind own, world torirs, label torirs");
    CHECK(strcmp(said.tree_rev, "osrs243") == 0 && strcmp(said.content_root, "/srv/content") == 0
              && strstr(said.line, "OWN, writable") != NULL,
        "world: the tree's revision, the server's root and its sentence");

    {
        struct ToriRSMapEdLinksQuery query;
        struct ToriRSMapEdBuf payload;
        struct ToriRSMapEdLinksAnswer* answer = calloc(1, sizeof(*answer));
        uint32_t stale;
        uint32_t fresh;
        const uint8_t* reply = NULL;
        uint32_t reply_length = 0;

        memset(&query, 0, sizeof(query));
        query.op = TORIRSMAPED_LINKS_OP_ENTITY;
        snprintf(query.type, sizeof(query.type), "npc");
        snprintf(query.name, sizeof(query.name), "thistle_elder");
        memset(&payload, 0, sizeof(payload));
        ToriRSMapEd_LinksQueryEncode(&payload, &query);
        stale = Editor_HostMapEdRequestBegin(&host, TORIRSMAPED_REQ_LINKS, ToriRSMapEd_BufPeek(&payload),
            (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
        fresh = Editor_HostMapEdRequestBegin(&host, TORIRSMAPED_REQ_LINKS, ToriRSMapEd_BufPeek(&payload),
            (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
        ToriRSMapEd_BufFree(&payload);
        CHECK(stale != 0 && fresh != 0 && stale != fresh, "links: two questions in flight");
        /* The selection changed: the asker drops the first before it is
         * answered. */
        Editor_HostMapEdRequestRelease(&host, stale);
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_LINKS, "links: the server read the first question");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_LINKS, "links: and the second");
        length = links_body(body, "scripts/general/torirs/old.rs2", 1);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_LINKS, body, length));
        length = links_body(body,
            "scripts/quests/quest_thistlewick/torirs/quest_thistlewick.rs2", 34);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_LINKS, body, length));
        CHECK(pump_until(&host, fresh) == EDITOR_HOST_REQUEST_DONE, "links: the second answer arrives");
        CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "links: the dropped one's answer was read and thrown away");
        (void)Editor_HostMapEdRequestPoll(&host, fresh, &reply, &reply_length);
        CHECK(answer && ToriRSMapEd_LinksAnswerDecode(TORIRSMAPED_LINKS_OP_ENTITY, reply, reply_length, answer) == 1,
            "links: FACT_LINKS decodes");
        CHECK(answer && answer->status == EDITOR_HOST_OK && strcmp(answer->world, "torirs") == 0 && answer->count == 1,
            "links: status OK, world torirs, one row");
        CHECK(answer && answer->count == 1 && answer->rows[0].line == 34 && answer->rows[0].effective
                  && strstr(answer->rows[0].rel, "quest_thistlewick.rs2") != NULL,
            "links: the row is the second answer's, not the dropped one's (quest_thistlewick.rs2:34)");
        Editor_HostMapEdRequestRelease(&host, fresh);
        CHECK(answer && ToriRSMapEd_LinksAnswerDecode(TORIRSMAPED_LINKS_OP_ENTITY, body, length - 1, answer) == 0
                  && answer->count == 0 && answer->status == EDITOR_HOST_IO_ERROR,
            "links: a short FACT_LINKS is malformed, not rows");
        ToriRSMapEd_LinksAnswerFree(answer);
        free(answer);
    }
    Editor_HostClose(&host);
    close(server);
}

int
main(void)
{
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    int listener;
    int server;
    int port;
    struct EditorHost host;
    struct sink_state sink_state;
    struct EditorHostMapEdFacts sink;
    uint8_t wire[2048];
    size_t at;

    signal(SIGPIPE, SIG_IGN);
    /* The synchronous shim's wait, short enough to time out in a test. */
    setenv("TORIRS_MAPED_REQUEST_TIMEOUT_MS", "150", 1);
    memset(&host, 0, sizeof(host));
    memset(&sink_state, 0, sizeof(sink_state));
    memset(&sink, 0, sizeof(sink));
    sink_state.host = &host;
    sink.user_data = &sink_state;
    sink.on_state = on_state;

    /* Not asserts: the test's own calls must run in an NDEBUG build too. */
    listener = socket(AF_INET, SOCK_STREAM, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if( listener < 0 || bind(listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(listener, 4) != 0
        || getsockname(listener, (struct sockaddr*)&addr, &addr_len) != 0 )
    {
        printf("maped_async_test: cannot listen on loopback\n");
        return 1;
    }
    port = ntohs(addr.sin_port);

    /* ---- connecting does not wait for HELLO ---- */
    CHECK(Editor_HostOpenMapEdTcpBegin(&host, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "connect begins");
    server = accept(listener, NULL, NULL);
    if( server < 0 )
    {
        printf("maped_async_test: accept failed\n");
        return 1;
    }
    CHECK(srv_read_request(server) == TORIRSMAPED_REQ_HELLO, "the client sent HELLO");
    CHECK(Editor_HostMapEdConnectPoll(&host) == 0, "no answer yet: still connecting, and the poll returned");
    {
        uint8_t hello[16];
        ToriRSMapEd_WriteU32(hello, TORIRSMAPED_PROTO_VERSION);
        ToriRSMapEd_WriteU32(hello + 4, 1);
        ToriRSMapEd_WriteU32(hello + 8, 7);
        ToriRSMapEd_WriteU32(hello + 12, TORIRSMAPED_CAP_CATALOG | TORIRSMAPED_CAP_CATALOG_PROGRESS);
        srv_frame(server, TORIRSMAPED_FACT_HELLO, hello, sizeof(hello));
    }
    {
        int ready = 0;
        for( int i = 0; i < 200 && ready == 0; i++ )
        {
            ready = Editor_HostMapEdConnectPoll(&host);
            if( ready == 0 )
                sleep_ms(5);
        }
        CHECK(ready == 1, "HELLO answered: connected");
    }
    CHECK(Editor_HostMapEdClientId(&host) == 7, "the HELLO's client id was taken");
    CHECK(Editor_HostMapEdWritable(&host) == 1, "the HELLO's writable was taken");
    {
        /* New client, older server (no TORIRSMAPED_CAP_WORLD): connected on
         * HELLO alone, no REQ_WORLD sent (an older server closes on a frame
         * it does not know: the next request it reads below is SAVE_ALL), and
         * no world is known from it. */
        struct EditorHost_World said;
        CHECK(Editor_HostMapEdWorld(&host, &said) == 0, "an older server says no world, and none is invented");
    }

    /* ---- two in flight, answered together behind a broadcast, polled out
     *      of order ---- */
    {
        uint32_t const save = Editor_HostMapEdSaveAllBegin(&host);
        uint32_t const query =
            Editor_HostMapEdCatalogQueryBegin(&host, TORIRSMAPED_CATALOG_LOC, "crate", 0, 0, 10);
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        uint32_t extra = 0;
        struct EditorHost_CatalogPage page;

        CHECK(save != 0 && query != 0 && save != query, "two tickets");
        CHECK(Editor_HostMapEdRequestsInFlight(&host) == 2, "two in flight");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_ALL, "server read SAVE_ALL first");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CATALOG_QUERY, "then CATALOG_QUERY");
        CHECK(Editor_HostMapEdStatusTake(&host, save, &status, &extra) == 0, "save pending before any answer");

        at = state_frame(wire, 1, 5);
        at += status_frame(wire + at, TORIRSMAPED_REQ_SAVE_ALL, EDITOR_HOST_OK, 3);
        at += page_frame(wire + at);
        srv_write(server, wire, at);

        CHECK(pump_until(&host, query) == EDITOR_HOST_REQUEST_DONE, "the query completes");
        CHECK(Editor_HostMapEdCatalogQueryTake(&host, query, &status, &page) == 1, "query taken first");
        CHECK(status == EDITOR_HOST_OK && page.page_size == 10 && page.row_count == 0, "the page decodes");
        Editor_HostCatalogPageFree(&page);
        CHECK(Editor_HostMapEdStatusTake(&host, save, &status, &extra) == 1, "save taken second");
        CHECK(status == EDITOR_HOST_OK && extra == 3, "the save's own answer: OK, 3 documents");
        CHECK(sink_state.states == 0, "the broadcast waits for the drain");
        CHECK(Editor_HostMapEdDrainFacts(&host, &sink) == 1, "the drain delivers the stashed broadcast");
        CHECK(sink_state.states == 1 && sink_state.last_value == 5, "...with its value");
    }

    /* ---- an answer split across reads ---- */
    {
        uint32_t const stroke = Editor_HostMapEdRequestBegin(&host, TORIRSMAPED_REQ_STROKE, wire, 4, 0);
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_STROKE, "server read STROKE");
        at = status_frame(wire, TORIRSMAPED_REQ_STROKE, EDITOR_HOST_OK, 0);
        srv_write(server, wire, 5);
        sleep_ms(20);
        (void)Editor_HostMapEdPump(&host);
        CHECK(Editor_HostMapEdRequestPoll(&host, stroke, NULL, NULL) == EDITOR_HOST_REQUEST_PENDING,
            "half a frame completes nothing");
        srv_write(server, wire + 5, at - 5);
        CHECK(pump_until(&host, stroke) == EDITOR_HOST_REQUEST_DONE, "the rest completes it");
        Editor_HostMapEdRequestRelease(&host, stroke);
    }

    /* ---- a timeout: the late answer is thrown away, the next request gets
     *      its own ---- */
    {
        uint32_t const slow = Editor_HostMapEdRequestBegin(&host, TORIRSMAPED_REQ_UNDO, NULL, 0, 50);
        uint32_t next;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        uint32_t extra = 0;

        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_UNDO, "server read UNDO");
        sleep_ms(80);
        (void)Editor_HostMapEdPump(&host);
        CHECK(Editor_HostMapEdRequestPoll(&host, slow, NULL, NULL) == EDITOR_HOST_REQUEST_TIMED_OUT,
            "no answer within 50 ms: timed out");
        CHECK(Editor_HostMapEdStatusTake(&host, slow, &status, &extra) == 1 && status == EDITOR_HOST_IO_ERROR,
            "a timed-out status takes as IO_ERROR");
        next = Editor_HostMapEdRequestBegin(&host, TORIRSMAPED_REQ_REDO, NULL, 0, 0);
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_REDO, "server read REDO");
        at = status_frame(wire, TORIRSMAPED_REQ_UNDO, EDITOR_HOST_OK, 11);
        at += status_frame(wire + at, TORIRSMAPED_REQ_REDO, EDITOR_HOST_OK, 22);
        srv_write(server, wire, at);
        CHECK(pump_until(&host, next) == EDITOR_HOST_REQUEST_DONE, "REDO completes");
        CHECK(Editor_HostMapEdStatusTake(&host, next, &status, &extra) == 1 && status == EDITOR_HOST_OK && extra == 22,
            "REDO got REDO's answer, not UNDO's late one");
    }

    /* ---- a ticket let go before its answer ---- */
    {
        uint32_t const dropped = Editor_HostMapEdSaveAllBegin(&host);
        uint32_t kept;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        uint32_t extra = 0;

        Editor_HostMapEdRequestRelease(&host, dropped);
        kept = Editor_HostMapEdSaveAllBegin(&host);
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_ALL, "first SAVE_ALL read");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_ALL, "second SAVE_ALL read");
        at = status_frame(wire, TORIRSMAPED_REQ_SAVE_ALL, EDITOR_HOST_OK, 1);
        at += status_frame(wire + at, TORIRSMAPED_REQ_SAVE_ALL, EDITOR_HOST_OK, 2);
        srv_write(server, wire, at);
        CHECK(pump_until(&host, kept) == EDITOR_HOST_REQUEST_DONE, "the kept one completes");
        CHECK(Editor_HostMapEdStatusTake(&host, kept, &status, &extra) == 1 && extra == 2,
            "with the second answer: the released one consumed the first");
        CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "nothing left in flight");
    }

    /* ---- a request begun from inside a fact handler ---- */
    {
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        uint32_t extra = 0;

        at = state_frame(wire, 1, 77);
        srv_write(server, wire, at);
        for( int i = 0; i < 200 && sink_state.asked_inside == 0; i++ )
        {
            (void)Editor_HostMapEdDrainFacts(&host, &sink);
            if( sink_state.asked_inside == 0 )
                sleep_ms(5);
        }
        CHECK(sink_state.asked_inside != 0, "the handler's request was begun inside the drain");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_REDO, "and it reached the server");
        at = status_frame(wire, TORIRSMAPED_REQ_REDO, EDITOR_HOST_OK, 9);
        srv_write(server, wire, at);
        CHECK(pump_until(&host, sink_state.asked_inside) == EDITOR_HOST_REQUEST_DONE, "it completes on a later pump");
        CHECK(Editor_HostMapEdStatusTake(&host, sink_state.asked_inside, &status, &extra) == 1 && extra == 9,
            "with its answer");
    }

    /* ---- a synchronous call that times out: its late answer is read off
     *      the wire and thrown away, and the next call gets its own (the
     *      shim once cleared the record, so the late answer went to the next
     *      request and the client aborted "out of step"; 2026-12-13) ---- */
    {
        double const t0 = now_ms();
        int steps;

        CHECK(Editor_HostMapEdSaveAll(&host) == -1, "sync timeout: SAVE_ALL unanswered fails");
        CHECK(now_ms() - t0 >= 140.0 && now_ms() - t0 < 2000.0, "sync timeout: after the 150 ms timeout");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_SAVE_ALL, "sync timeout: the server read SAVE_ALL");
        /* The late answer, and the answer to the call about to be made. */
        at = status_frame(wire, TORIRSMAPED_REQ_SAVE_ALL, EDITOR_HOST_OK, 5);
        at += status_frame(wire + at, TORIRSMAPED_REQ_UNDO, EDITOR_HOST_OK, 7);
        srv_write(server, wire, at);
        sleep_ms(20);
        steps = Editor_HostMapEdUndo(&host);
        CHECK(steps == 7, "sync timeout: the next call (UNDO) got its own answer, not SAVE_ALL's late one");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_UNDO, "sync timeout: the server read UNDO");
        CHECK(Editor_HostMapEdRequestsInFlight(&host) == 0, "sync timeout: nothing left in flight");
    }

    /* ---- one send per frame ---- */
    {
        int32_t values[3] = { 4, 5, 6 };
        uint8_t got[8 + 8 + 12];
        struct Editor_Cmd cmd;
        uint32_t ticket;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;

        g_sends = 0;
        CHECK(Editor_HostMapEdStateSet(&host, TORIRSMAPED_STATE_SELECTION, values, 3) == 1, "one send: STATE_SET sent");
        CHECK(g_sends == 1, "one send: a STATE_SET with a payload is one send()");
        CHECK(srv_read_exact(server, got, sizeof(got)) == 1 && ToriRSMapEd_ReadU32(got) == TORIRSMAPED_REQ_STATE_SET
                  && ToriRSMapEd_ReadU32(got + 4) == 20 && ToriRSMapEd_ReadU32(got + 16) == 4,
            "one send: header and payload arrived whole");
        memset(&cmd, 0, sizeof(cmd));
        cmd.kind = EDITOR_CMD_TILE;
        g_sends = 0;
        ticket = Editor_HostMapEdCmdBegin(&host, &cmd, 0);
        CHECK(g_sends == 1, "one send: a CMD is one send()");
        CHECK(srv_read_request(server) == TORIRSMAPED_REQ_CMD, "one send: the server read the CMD");
        at = status_frame(wire, TORIRSMAPED_REQ_CMD, EDITOR_HOST_OK, 0);
        srv_write(server, wire, at);
        CHECK(pump_until(&host, ticket) == EDITOR_HOST_REQUEST_DONE, "one send: the CMD answered");
        CHECK(Editor_HostMapEdStatusTake(&host, ticket, &status, NULL) == 1 && status == EDITOR_HOST_OK,
            "one send: OK");
    }

    /* ---- edits queued behind a slow server ---- */
    test_edit_ordering(&host, server);

    /* ---- closing right after a fire-and-forget request delivers it ---- */
    {
        struct EditorHost quick;
        int quick_server;
        int32_t values[1] = { 42 };
        uint8_t got[8 + 12];
        uint8_t eof[16];

        memset(&quick, 0, sizeof(quick));
        CHECK(Editor_HostOpenMapEdTcpBegin(&quick, port, TORIRSMAPED_ROLE_GENERIC, 0) == 1, "close: connect begins");
        quick_server = srv_accept_hello(&quick, listener, 0);
        /* Facts the client never reads: closing over them is what reset the
         * connection and dropped the request still in flight. */
        at = state_frame(wire, 1, 1);
        at += state_frame(wire + at, 1, 2);
        srv_write(quick_server, wire, at);
        sleep_ms(20);
        CHECK(Editor_HostMapEdStateSet(&quick, TORIRSMAPED_STATE_TOOL, values, 1) == 1, "close: the last request sent");
        Editor_HostClose(&quick);
        CHECK(srv_read_exact(quick_server, got, sizeof(got)) == 1 && ToriRSMapEd_ReadU32(got) == TORIRSMAPED_REQ_STATE_SET
                  && ToriRSMapEd_ReadU32(got + 16) == 42,
            "close: the server read the whole request sent right before the close");
        CHECK(srv_read_request(quick_server) == TORIRSMAPED_REQ_BYE, "close: then the BYE");
        CHECK(recv(quick_server, eof, sizeof(eof), 0) == 0, "close: then an orderly close, not a reset");
        close(quick_server);
    }

    /* ---- a record asked during the catalog's warm build ---- */
    test_record_during_warm_build(port, listener);

    /* ---- a save, an edit and a Submit issued during it ---- */
    test_save_then_edit_and_submit(port, listener);

    /* ---- the long tail's pending rows ---- */
    test_ask_pending_rows(port, listener);
    test_dial_cached_copy_close(port, listener);

    /* ---- sixteen squares added in one gesture ---- */
    test_open_set_parallel(port, listener);

    /* ---- Where used, a slice at a time ---- */
    test_uses_begin_take(port, listener);

    /* ---- the content tree through the server ---- */
    test_files_ask(port, listener);

    /* ---- a server that says its world, and answers links ---- */
    test_world_and_links(port, listener);

    /* ---- files changed outside the editor ---- */
    test_outside_changed(port, listener);

    /* ---- the connection drops: everything in flight fails at once ---- */
    {
        uint32_t const a = Editor_HostMapEdSaveAllBegin(&host);
        uint32_t const b = Editor_HostMapEdDocOpenBegin(&host, EDITOR_DOC_TEXT, "x.rs2");
        enum EditorHost_Status status = EDITOR_HOST_OK;
        struct EditorHost_DocText text;

        CHECK(Editor_HostMapEdRequestsInFlight(&host) == 2, "two in flight before the drop");
        close(server);
        CHECK(pump_until(&host, a) == EDITOR_HOST_REQUEST_FAILED, "the first fails");
        CHECK(Editor_HostMapEdRequestPoll(&host, b, NULL, NULL) == EDITOR_HOST_REQUEST_FAILED,
            "the second failed in the same pump");
        CHECK(Editor_HostMapEdDocOpenTake(&host, b, &status, &text) == 1 && status == EDITOR_HOST_IO_ERROR,
            "a failed DOC_OPEN takes as IO_ERROR");
        Editor_HostMapEdRequestRelease(&host, a);
        CHECK(Editor_HostMapEdSaveAllBegin(&host) == 0, "a dead link refuses new requests");
        CHECK(Editor_HostMapEdStatusTake(&host, 0, &status, NULL) == 1 && status == EDITOR_HOST_IO_ERROR,
            "...which take as IO_ERROR");
        CHECK(Editor_HostMapEdSaveAll(&host) == -1, "the synchronous shim fails at once, no wait");
    }

    Editor_HostClose(&host);
    close(listener);
    printf("maped_async_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

#endif
