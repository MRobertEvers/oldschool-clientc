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
        "serving world torirs (OWN, writable): saves go to configs/torirs/");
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
        length = links_body(body, "server/scripts/torirs/old.rs2", 1);
        srv_write(server, frame, frame_bytes(frame, TORIRSMAPED_FACT_LINKS, body, length));
        length = links_body(body,
            "server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2", 34);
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

    /* ---- a server that says its world, and answers links ---- */
    test_world_and_links(port, listener);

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
