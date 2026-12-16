/*
 * The MapEd client: everything a connection to ToriRSMapEd can say and hear.
 *
 * Two layers share this file because they share the connection:
 *
 *   - The EditorHost vtable — the file-flavoured operations (square list,
 *     spawn save, bake). Same seam the local binding implements, so callers
 *     holding a `struct EditorHost` need not know there is a wire.
 *   - The document and state layer — Editor_HostMapEd* — which has no local
 *     equivalent ON PURPOSE: the authoritative document lives only in the
 *     server, so "apply this edit locally" is not an operation any binding
 *     could offer. Intents go up; the mirror mutates only in DrainFacts,
 *     when the server's broadcast comes back — the sender applies its own
 *     echo exactly like every other connection.
 *
 * Two deployments, one protocol:
 *
 *   server=embed   the server runs inside this process; the wire is a pair
 *                  of in-memory byte queues (torirs_maped_embed.h).
 *   server=tcp     the torirsmaped daemon; the wire is a loopback socket.
 *
 * Every request gets a ticket and returns at once ("Requests in flight"
 * below, editor_host.h "requests that do not wait"); the per-frame pump fills
 * in its answer and the caller polls. The older calls that hand back an
 * answer are a synchronous shim over the same queue, and say in the log when
 * one held the window. Broadcasts (FACT_CMD, FACT_STATE, FACT_SAVED) arrive
 * whenever another connection acts, between any two answers: a frame that is
 * a broadcast gets stashed, never dropped, and DrainFacts delivers the stash
 * plus whatever else has arrived. STATE_SET, STROKE and the live and
 * accounts intents are sent without waiting for anything.
 */

#include "editor_host.h"
#include "mem/torirs_mem.h"

#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_build.h"
#include "torirsmaped/torirs_maped_view.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "torirsmaped/torirs_maped_accounts.h"
#include "torirsmaped/torirs_maped_files.h"
#include "torirsmaped/torirs_maped_import.h"
#include "torirsmaped/torirs_maped_revconfig.h"

/*
 * TORIRS_MAPED_NO_EMBED: build the TCP half only.
 *
 * A connection that dials a daemon needs no server in its own address space,
 * and torirsmapedctl is the proof — it is a controller, and a controller that
 * had to link a document, a content tree and a bake to talk to one would make
 * "controllers hold nothing" a claim rather than a fact. Everything else
 * (the game client) leaves the flag off and gets both deployments.
 */
#if !defined(TORIRS_MAPED_NO_EMBED)
#include "torirsmaped/torirs_maped_embed.h"
#endif

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "log/torirs_log.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

/* Sockets as the game server has them (torirsserver/torirs_server_host.c):
 * winsock on Windows, BSD sockets elsewhere, a socket an int either way. */
#include <errno.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define remote_socket_close(fd) closesocket((SOCKET)(fd))
#define remote_interrupted() (WSAGetLastError() == WSAEINTR)
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define remote_socket_close(fd) close(fd)
#define remote_interrupted() (errno == EINTR)
#endif

/** Loopback round trips are milliseconds; a minute means the daemon is gone. */
#define REMOTE_OP_TIMEOUT_MS (60 * 1000)
/** A save writes every dirty document: given longer before the editor calls
 *  the server gone. */
#define REMOTE_SAVE_TIMEOUT_MS (10 * 60 * 1000)
/** A server just started opens its tree before it answers HELLO. */
#define REMOTE_CONNECT_TIMEOUT_MS (2 * 60 * 1000)
/** How long a closing link reads for the server's own close after its BYE
 *  (link_close_graceful). The server closes on the BYE at once; this bounds a
 *  server that is busy or gone. */
#define REMOTE_CLOSE_DRAIN_MS 500

/** A broadcast that arrived while a request was waiting for its answer. */
struct stashed_fact
{
    struct stashed_fact* next;
    uint32_t type;
    uint32_t length;
    uint8_t data[];
};

/** Requests a connection may have unanswered at once. A caller polls its
 *  own and asks again only when the last is answered, so a handful is the
 *  steady state; running out is a caller asking every frame (asserted). */
#define REMOTE_PENDING_MAX 256

/** A stash entry that is not a frame: the answer to a request begun with
 *  notify arrived (or it failed or timed out) at this point of the stream,
 *  while no fact sink was there to tell. DrainFacts hands it to the answer
 *  hook in order with the facts around it. The body is the ticket. */
#define REMOTE_MARK_ANSWER 0xfffffff0u

/** The ticket request_begin answers for a request sent that has no answer. */
#define REMOTE_TICKET_NONE 0xffffffffu

/** One request in flight (see "Requests in flight" below). */
struct remote_pending
{
    /** 0 = a free slot. Tickets only grow, so the oldest is the smallest. */
    uint32_t ticket;
    uint32_t request;
    /** The frame type that answers it. */
    uint32_t want;
    /** The caller's word, kept for the decode (a catalog query's flags). */
    uint32_t aux;
    /** 1 until its answer frame has been taken off the wire. */
    int awaiting;
    /** The caller let go while it was awaiting: its answer is thrown away. */
    int released;
    enum EditorHost_RequestState state;
    double issued_ms;
    double deadline_ms;
    uint8_t* reply;
    uint32_t reply_length;
    /** 1: when it completes, fails or times out, the answer hook hears of it
     *  in stream order with the facts (Editor_HostMapEdSetAnswerHook). */
    int notify;
    /** A run of CMDs sent back to back (Editor_HostMapEdCmdBegin): answers
     *  still to come, how many said other than OK, and the first such
     *  status. 0 for every other request (one answer). */
    uint32_t run_left;
    uint32_t run_refused;
    uint32_t run_status;
    /** An Accounts fence (Editor_HostMapEdAccountsSend): the link's own,
     *  cleared when its answer comes; nobody polls it. */
    int fence;
};

/** Lookups a connection keeps answers for: a panel's rows plus its detail. */
#define REMOTE_ASK_MAX 48
/** An answer this old is asked again (the caller keeps seeing it meanwhile). */
#define REMOTE_ASK_FRESH_MS 1500.0
/** A BUSY (the catalog still being read) is asked again this soon. */
#define REMOTE_ASK_BUSY_MS 400.0

struct remote_ask
{
    /** 0 free, 1 a record, 2 a query page. */
    int what;
    uint32_t kind;
    int32_t id;
    uint32_t flags;
    uint32_t page;
    uint32_t page_size;
    char text[256];
    uint32_t ticket;
    int have;
    enum EditorHost_Status status;
    struct EditorHost_CatalogRecord record;
    struct EditorHost_CatalogPage query;
    struct EditorHost_FileList list;
    struct EditorHost_FileData file;
    /** A record's or page's answer as it came (what 1 and 2), decoded again
     *  into each caller's own copy (Editor_HostMapEdCatalogRecordCached). */
    uint8_t* raw;
    uint32_t raw_length;
    uint32_t raw_flags;
    double answered_ms;
    double touched_ms;
    /** Its answer was read before a FACT_CATALOG_CHANGED that came after it
     *  (outside_take_fact): taken, it is already stale. */
    int outdated;
    /** Asked again after FACT_CATALOG_CHANGED: until the new answer is in, the
     *  old one is not served (a panel that rebuilt from it would keep it). */
    int hold;
};

struct maped_remote
{
    /** Requests in flight, and the next ticket to hand out. */
    struct remote_pending pending[REMOTE_PENDING_MAX];
    uint32_t next_ticket;
    /** The ticket the synchronous shim is holding an answer for (0 none). */
    uint32_t sync_ticket;
    /** 1 while pump_frames walks `in`; the pump never re-enters. */
    int pumping;
    /** Catalog lookups asked without waiting (Editor_HostMapEdAskRecord /
     *  AskQuery): REMOTE_ASK_MAX answers, allocated on the first ask. */
    struct remote_ask* asks;
    /** Told of every notify request's end, in stream order (NULL none). */
    void (*answer_hook)(void* ctx, uint32_t ticket);
    void* answer_ctx;
    /** The link failed once: every later request fails at once. */
    int link_dead;
    /** When the server last answered a request of this link (0 never). The
     *  server answers a connection's requests in order, so a request behind
     *  others is not late while the ones ahead are being answered: its clock
     *  runs from this, not from when it was sent (pending_check_deadlines). */
    double last_answer_ms;
    /** Editor_HostOpenMapEdTcpBegin's HELLO, until it is answered (0 none). */
    uint32_t hello_ticket;
    /** 1 while Editor_HostMapEdDrainFacts hands a fact to its sink. The fact
     *  is still in `in`, so a request made from the handler would read its
     *  reply off the buffer the drain is walking and leave the link out of
     *  step; await_ticket aborts on it. */
    int draining;
    /** Non-NULL for the embed binding. Owned unless `borrowed_embed`. */
    struct ToriRSMapEdEmbed* embed;
    int embed_client;
    /** A peer binding shares another binding's embed and must not stop it. */
    int borrowed_embed;
    /** >= 0 for the tcp binding. */
    int fd;
    /** Reply bytes not yet parsed into whole frames. */
    struct ToriRSMapEdBuf in;
    /** Broadcasts seen while awaiting a reply, in arrival order. */
    struct stashed_fact* stash_head;
    struct stashed_fact* stash_tail;
    /** FACT_HELLO's answer: whether the server can save its tree. */
    /** The web build's io_server /maped/ session (0 = not that link). */
    int web_session;
    /** Bytes link_send held for the next fill's request (web). */
    struct ToriRSMapEdBuf web_out;
    int writable;
    /** FACT_HELLO's trailing reason when the server is read-only ("" when
     *  writable, or from a server that does not say). */
    char read_only_reason[1024];
    /** FACT_HELLO's answer: the Client (session group) this connection
     *  belongs to. State facts relay only within it. */
    uint32_t client_id;
    /** FACT_HELLO v2's capability bits. */
    uint32_t capabilities;
    /** FACT_WORLD (TORIRSMAPED_CAP_WORLD), asked right after HELLO: what the
     *  server serves. `world_said` 0 for an older server. `world_ticket` the
     *  asynchronous connect's question, until it is answered (0 none). */
    int world_said;
    struct EditorHost_World world;
    uint32_t world_ticket;
    /** The newest FACT_CATALOG_SQUARES_CHANGED payload DrainFacts saw, kept
     *  until Editor_HostMapEdCatalogSquaresChanged takes it (only the newest
     *  matters: each one is a whole atlas). NULL when none is pending. */
    struct stashed_fact* atlas_changed;
    /** The last FACT_REVCONFIG_LIST, kept for Editor_HostMapEdRevconfigsTake
     *  (the answer to the asking connection alone; nobody waits for it). */
    struct stashed_fact* revconfigs;
    /** Live-editor facts (173..190: builds, RUN, the live link) DrainFacts
     *  kept for Editor_HostMapEdLiveTake, oldest first. */
    struct stashed_fact* live_head;
    struct stashed_fact* live_tail;
    /** Accounts facts (191..200, torirs_maped_accounts.h) DrainFacts kept
     *  for Editor_HostMapEdAccountsTake, oldest first. */
    struct stashed_fact* accounts_head;
    struct stashed_fact* accounts_tail;
    /** FACT_CATALOG_CHANGED (files changed outside the editor), gathered
     *  until Editor_HostMapEdOutsideTake: how many came, and what they named
     *  (paths once each, documents by their newest state). */
    uint32_t outside_serial;
    struct EditorHost_Outside outside;
    /** The CATALOG_QUERY that asked for those facts was sent (once). */
    int outside_watching;
    /** Accounts fences not yet answered (Editor_HostMapEdAccountsSend). */
    int fences;
};

static int
is_live_fact(uint32_t type)
{
    return type >= TORIRSMAPED_FACT_LIVE_RANGE_FIRST && type <= TORIRSMAPED_FACT_LIVE_RANGE_LAST;
}

static int
is_accounts_fact(uint32_t type)
{
    return type >= TORIRSMAPED_FACT_ACCOUNTS_RANGE_FIRST && type <= TORIRSMAPED_FACT_ACCOUNTS_RANGE_LAST;
}

static int
is_broadcast(uint32_t type)
{
    /* Build, live and accounts facts go to every connection
     * (torirs_maped_build.h, torirs_maped_accounts.h), so one can arrive in
     * the middle of any request's exchange. */
    return type == TORIRSMAPED_FACT_CMD || type == TORIRSMAPED_FACT_STATE
           || type == TORIRSMAPED_FACT_SAVED || type == TORIRSMAPED_FACT_CATALOG_SQUARES_CHANGED
           || type == TORIRSMAPED_FACT_CATALOG_CHANGED || is_live_fact(type) || is_accounts_fact(type);
}

static void
outside_take_fact(
    struct maped_remote* remote,
    const uint8_t* body,
    uint32_t length);

/** Keep one live-editor fact for Editor_HostMapEdLiveTake. */
static void
live_keep(struct maped_remote* remote, uint32_t type, const uint8_t* body, uint32_t length)
{
    struct stashed_fact* fact = ToriMem_Alloc(ToriMem_Editor(), sizeof(*fact) + length);
    struct stashed_fact** head = is_accounts_fact(type) ? &remote->accounts_head : &remote->live_head;
    struct stashed_fact** tail = is_accounts_fact(type) ? &remote->accounts_tail : &remote->live_tail;
    assert(fact);
    fact->next = NULL;
    fact->type = type;
    fact->length = length;
    if( length > 0 )
        memcpy(fact->data, body, length);
    if( *tail )
        (*tail)->next = fact;
    else
        *head = fact;
    *tail = fact;
}

#if defined(__EMSCRIPTEN__)
/*
 * The web build's link to the editor server. Two transports, chosen by the
 * page:
 *
 * A page of the session service (tools/websession: /s/<world>/) holds ONE
 * WebSocket, /s/<world>/maped/ws, and nothing is polled: bytes the server says
 * arrive in the socket's message handler between frames and wait in
 * Module.torirsMaped[id].pending for the next read; bytes the editor says go
 * out at once. Every message carries its byte offset ([u32 offset][bytes]) in
 * both directions. The window never waits for an answer inside a C call (a
 * page cannot receive a WebSocket message while one runs): every request is
 * asked and taken on a later frame, and a call that would still wait is
 * refused (wait_allowed, "web-sync-wait"). The offsets remain for the old
 * synchronous read, built only with TORIRS_MAPED_WEB_SYNC: while a C call
 * waits and nothing is pending, a synchronous POST /maped/sync carries them,
 * the service answers the bytes from the offset the page has, and the
 * socket's copies are dropped by offset.
 * (?maped_transport=xhr on the page keeps the old pipe, for comparison.)
 *
 * Any other page (io_server's /maped/ proxy, src/ioserver/io_maped_proxy.c)
 * keeps the byte pipe over SYNCHRONOUS XMLHttpRequests, one per read.
 *
 * Both live on the page's own origin (torirs_host.js sets
 * window.torirsMapedProxyBase), so there is no second port or CORS.
 */
EM_JS(int, maped_web_open, (int port), {
    var base = (typeof window !== 'undefined' && window.torirsMapedProxyBase) || 'maped';
    var key = '';
    var rnd = new Uint8Array(16);
    (window.crypto || window.msCrypto).getRandomValues(rnd);
    for (var r = 0; r < rnd.length; r++) key += (rnd[r] + 256).toString(16).substring(1);
    var where = new URL(base + '/ws?tagged=1&key=' + key, window.location.href);
    var parts = where.pathname.split('/');
    var wantWs = parts.length === 5 && parts[1] === 's' && parts[3] === 'maped' && parts[4] === 'ws'
        && typeof WebSocket !== 'undefined'
        && new URLSearchParams(window.location.search).get('maped_transport') !== 'xhr';
    Module.torirsMaped = Module.torirsMaped || {};
    if (wantWs) {
        Module.torirsMapedNext = (Module.torirsMapedNext || 1000000) + 1;
        var id = Module.torirsMapedNext;
        where.protocol = where.protocol === 'https:' ? 'wss:' : 'ws:';
        var st = { ws: null, pipe: key, open: false, closed: false, pending: [], pendingBytes: 0,
                   down: 0, up: 0, unacked: [], unackedFrom: 0, queued: [], syncs: 0 };
        var tagged = function(offset, bytes) {
            var m = new Uint8Array(4 + bytes.length);
            new DataView(m.buffer).setUint32(0, offset >>> 0, true);
            m.set(bytes, 4);
            return m;
        };
        st.tagged = tagged;
        try {
            st.ws = new WebSocket(where.href);
        } catch (e) {
            console.error('map editor: the editor server socket did not open: ' + e);
            return -1;
        }
        st.ws.binaryType = 'arraybuffer';
        st.ws.onopen = function() {
            st.open = true;
            for (var i = 0; i < st.queued.length; i++) st.ws.send(st.queued[i]);
            st.queued = [];
        };
        st.ws.onmessage = function(ev) {
            if (typeof ev.data === 'string') return;
            var all = new Uint8Array(ev.data);
            var offset = new DataView(ev.data).getUint32(0, true);
            var bytes = all.subarray(4);
            /* Already taken by a synchronous read: keep only what is new. */
            var skip = (st.down - offset) >>> 0;
            if (skip >= 0x80000000) { skip = 0; }
            if (skip >= bytes.length) return;
            bytes = bytes.subarray(skip);
            st.pending.push(bytes.slice());
            st.pendingBytes += bytes.length;
            st.down = (st.down + bytes.length) >>> 0;
        };
        st.ws.onclose = function() { st.closed = true; };
        st.ws.onerror = function() { st.closed = true; };
        Module.torirsMaped[id] = st;
        return id;
    }
    try {
        var xhr = new XMLHttpRequest();
        xhr.open('POST', base + '/open?port=' + port, false);
        xhr.send();
        if (xhr.status !== 200) {
            console.error('map editor: ' + base + '/open answered ' + xhr.status + ': ' + xhr.responseText);
            return -1;
        }
        return parseInt(xhr.responseText, 10) || -1;
    } catch (e) {
        console.error('map editor: the editor daemon proxy did not answer: ' + e);
        return -1;
    }
});

#if defined(TORIRS_MAPED_WEB_SYNC)
/* The old synchronous read, kept behind a build flag for comparison: while a
 * C call waits (wait_ms > 0) and nothing is pending, a synchronous POST
 * /maped/sync carries the offsets. */
EM_JS(int, maped_web_io, (int session, const unsigned char* out, int out_len, int wait_ms, unsigned char* dst,
                             int dst_cap), {
    var base = (typeof window !== 'undefined' && window.torirsMapedProxyBase) || 'maped';
    var st = Module.torirsMaped && Module.torirsMaped[session];
    if (st && st.ws) {
        if (out_len > 0) {
            var chunk = HEAPU8.slice(out, out + out_len);
            var msg = st.tagged(st.up, chunk);
            st.unacked.push({ offset: st.up, bytes: chunk });
            if (st.open && st.unacked.length > 512) st.unacked.shift();
            st.up = (st.up + chunk.length) >>> 0;
            if (st.open) { st.ws.send(msg); } else { st.queued.push(msg); }
        }
        if (st.pendingBytes === 0 && wait_ms > 0 && !st.closed) {
            /* A C call waits for its answer (await_ticket): the one blocking read. */
            var body = new Uint8Array(0);
            var from = st.up;
            if (st.unacked.length) {
                from = st.unacked[0].offset;
                var total = 0;
                for (var i = 0; i < st.unacked.length; i++) total += st.unacked[i].bytes.length;
                body = new Uint8Array(total);
                var at = 0;
                for (var j = 0; j < st.unacked.length; j++) { body.set(st.unacked[j].bytes, at); at += st.unacked[j].bytes.length; }
            }
            try {
                var xhr = new XMLHttpRequest();
                xhr.open('POST', base + '/sync?s=' + st.pipe + '&from=' + st.down + '&up=' + from + '&wait=' + wait_ms, false);
                xhr.overrideMimeType('text/plain; charset=x-user-defined');
                xhr.send(body);
                st.syncs++;
                Module.torirsMapedSyncReads = (Module.torirsMapedSyncReads || 0) + 1;
                if (xhr.status === 410) { st.closed = true; }
                else if (xhr.status === 200) {
                    var acked = parseInt(xhr.getResponseHeader('X-Up-Acked') || '-1', 10);
                    if (acked >= 0) {
                        while (st.unacked.length && ((acked - st.unacked[0].offset) >>> 0) < 0x80000000
                               && ((acked - (st.unacked[0].offset + st.unacked[0].bytes.length)) >>> 0) < 0x80000000) {
                            st.unacked.shift();
                        }
                    }
                    var text = xhr.responseText;
                    if (text.length) {
                        var got = new Uint8Array(text.length);
                        for (var k = 0; k < text.length; k++) got[k] = text.charCodeAt(k) & 0xff;
                        st.pending.push(got);
                        st.pendingBytes += got.length;
                        st.down = (st.down + got.length) >>> 0;
                    }
                }
            } catch (e) {
                console.error('map editor: the editor server sync read failed: ' + e);
            }
        }
        if (st.pendingBytes === 0) { return st.closed ? -1 : 0; }
        var head = st.pending[0];
        var take = Math.min(head.length, dst_cap);
        HEAPU8.set(head.subarray(0, take), dst);
        if (take < head.length) { st.pending[0] = head.subarray(take); } else { st.pending.shift(); }
        st.pendingBytes -= take;
        return take;
    }
    Module.torirsMapedPending = Module.torirsMapedPending || {};
    var pending = Module.torirsMapedPending[session];
    /* wait_ms < 0: only what an earlier answer left over, no request. */
    if (wait_ms >= 0 && (!(pending && pending.length) || out_len > 0)) {
        try {
            var xhr2 = new XMLHttpRequest();
            xhr2.open('POST', base + '/io?s=' + session + '&wait=' + wait_ms, false);
            xhr2.overrideMimeType('text/plain; charset=x-user-defined');
            xhr2.send(out_len > 0 ? HEAPU8.slice(out, out + out_len) : null);
            Module.torirsMapedSyncReads = (Module.torirsMapedSyncReads || 0) + 1;
            if (xhr2.status === 410) { return -1; }
            if (xhr2.status !== 200) {
                console.error('map editor: ' + base + '/io answered ' + xhr2.status);
                return -1;
            }
            var t2 = xhr2.responseText;
            if (t2.length) {
                var bytes2 = new Uint8Array(t2.length);
                for (var n = 0; n < t2.length; n++) { bytes2[n] = t2.charCodeAt(n) & 0xff; }
                if (pending && pending.length) {
                    var joined = new Uint8Array(pending.length + bytes2.length);
                    joined.set(pending, 0);
                    joined.set(bytes2, pending.length);
                    bytes2 = joined;
                }
                pending = bytes2;
            }
        } catch (e) {
            console.error('map editor: the editor daemon proxy did not answer: ' + e);
            return -1;
        }
    }
    if (!(pending && pending.length)) { Module.torirsMapedPending[session] = null; return 0; }
    var take2 = Math.min(pending.length, dst_cap);
    HEAPU8.set(pending.subarray(0, take2), dst);
    Module.torirsMapedPending[session] = take2 < pending.length ? pending.slice(take2) : null;
    return take2;
});

#else
/* No synchronous read: the window never waits inside C for the editor server
 * (await_ticket refuses on the web, wait_allowed), so bytes come only from the
 * socket's handler between frames. */
EM_JS(int, maped_web_io, (int session, const unsigned char* out, int out_len, int wait_ms, unsigned char* dst,
                             int dst_cap), {
    var base = (typeof window !== 'undefined' && window.torirsMapedProxyBase) || 'maped';
    var st = Module.torirsMaped && Module.torirsMaped[session];
    if (st && st.ws) {
        if (out_len > 0) {
            var chunk = HEAPU8.slice(out, out + out_len);
            var msg = st.tagged(st.up, chunk);
            st.unacked.push({ offset: st.up, bytes: chunk });
            if (st.open && st.unacked.length > 512) st.unacked.shift();
            st.up = (st.up + chunk.length) >>> 0;
            if (st.open) { st.ws.send(msg); } else { st.queued.push(msg); }
        }
        if (st.pendingBytes === 0) { return st.closed ? -1 : 0; }
        var head = st.pending[0];
        var take = Math.min(head.length, dst_cap);
        HEAPU8.set(head.subarray(0, take), dst);
        if (take < head.length) { st.pending[0] = head.subarray(take); } else { st.pending.shift(); }
        st.pendingBytes -= take;
        return take;
    }
    Module.torirsMapedPending = Module.torirsMapedPending || {};
    var pending = Module.torirsMapedPending[session];
    /* wait_ms < 0: only what an earlier answer left over, no request. */
    if (wait_ms >= 0 && (!(pending && pending.length) || out_len > 0)) {
        try {
            var xhr2 = new XMLHttpRequest();
            xhr2.open('POST', base + '/io?s=' + session + '&wait=' + wait_ms, false);
            xhr2.overrideMimeType('text/plain; charset=x-user-defined');
            xhr2.send(out_len > 0 ? HEAPU8.slice(out, out + out_len) : null);
            Module.torirsMapedSyncReads = (Module.torirsMapedSyncReads || 0) + 1;
            if (xhr2.status === 410) { return -1; }
            if (xhr2.status !== 200) {
                console.error('map editor: ' + base + '/io answered ' + xhr2.status);
                return -1;
            }
            var t2 = xhr2.responseText;
            if (t2.length) {
                var bytes2 = new Uint8Array(t2.length);
                for (var n = 0; n < t2.length; n++) { bytes2[n] = t2.charCodeAt(n) & 0xff; }
                if (pending && pending.length) {
                    var joined = new Uint8Array(pending.length + bytes2.length);
                    joined.set(pending, 0);
                    joined.set(bytes2, pending.length);
                    bytes2 = joined;
                }
                pending = bytes2;
            }
        } catch (e) {
            console.error('map editor: the editor daemon proxy did not answer: ' + e);
            return -1;
        }
    }
    if (!(pending && pending.length)) { Module.torirsMapedPending[session] = null; return 0; }
    var take2 = Math.min(pending.length, dst_cap);
    HEAPU8.set(pending.subarray(0, take2), dst);
    Module.torirsMapedPending[session] = take2 < pending.length ? pending.slice(take2) : null;
    return take2;
});

#endif

EM_JS(void, maped_web_close, (int session), {
    var st = Module.torirsMaped && Module.torirsMaped[session];
    if (st && st.ws) {
        try { st.ws.close(); } catch (e) { }
        delete Module.torirsMaped[session];
        return;
    }
    try {
        var base = (typeof window !== 'undefined' && window.torirsMapedProxyBase) || 'maped';
        var xhr = new XMLHttpRequest();
        xhr.open('POST', base + '/close?s=' + session, false);
        xhr.send();
    } catch (e) { /* the page is going away */ }
    if (Module.torirsMapedPending) { Module.torirsMapedPending[session] = null; }
});
#endif

static int
link_send(
    struct maped_remote* remote,
    const uint8_t* data,
    int len)
{
    assert(remote);
    assert(data || len == 0);

#if defined(__EMSCRIPTEN__)
    /* Held until the next fill, which sends it with its one request. A
     * session that died (-1) takes nothing. */
    if( remote->web_session < 0 )
        return 0;
    if( remote->web_session > 0 )
    {
        ToriRSMapEd_BufWrite(&remote->web_out, data, len);
        return 1;
    }
#endif

#if !defined(TORIRS_MAPED_NO_EMBED)
    if( remote->embed )
        return ToriRSMapEd_EmbedWrite(remote->embed, remote->embed_client, data, len) == len;
#endif

    {
        int sent_total = 0;
        while( sent_total < len )
        {
            int sent = (int)send(remote->fd, (const char*)data + sent_total, len - sent_total, 0);
            if( sent > 0 )
            {
                sent_total += sent;
                continue;
            }
            if( sent < 0 && remote_interrupted() )
                continue;
            return 0;
        }
        return 1;
    }
}

/**
 * Move whatever the server has said into `in`. Returns 1 when bytes arrived,
 * 0 when the wait timed out empty, -1 when the server is gone.
 */
static int
link_fill(
    struct maped_remote* remote,
    int timeout_ms)
{
    uint8_t chunk[16384];

    assert(remote);

#if !defined(TORIRS_MAPED_NO_EMBED)
    if( remote->embed )
    {
        int got = 0;
        int taken;

        ToriRSMapEd_EmbedPump(remote->embed);
        while( (taken = ToriRSMapEd_EmbedRead(
                    remote->embed, remote->embed_client, chunk, sizeof(chunk))) > 0 )
        {
            ToriRSMapEd_BufWrite(&remote->in, chunk, taken);
            got = 1;
        }
        if( taken < 0 && !got )
            return -1;
        return got;
    }
#endif

#if defined(__EMSCRIPTEN__)
    /* The proxy or the daemon went away once: say so once, and never ask
     * again (a request per frame per window, each failing, flooded the
     * console when io_server stopped). */
    if( remote->web_session < 0 )
        return -1;
    if( remote->web_session > 0 )
    {
        int const out_len = ToriRSMapEd_BufAvailable(&remote->web_out);
        int taken = maped_web_io(remote->web_session, out_len > 0 ? ToriRSMapEd_BufPeek(&remote->web_out) : chunk,
            out_len, timeout_ms, chunk, (int)sizeof(chunk));
        int got = 0;
        if( out_len > 0 )
            ToriRSMapEd_BufConsume(&remote->web_out, out_len);
        while( taken > 0 )
        {
            ToriRSMapEd_BufWrite(&remote->in, chunk, taken);
            got = 1;
            taken = maped_web_io(remote->web_session, chunk, 0, -1, chunk, (int)sizeof(chunk));
            if( taken <= 0 )
                break;
        }
        if( taken < 0 )
        {
            TORIRS_ERR("editor: the map-editor daemon (through this page's io_server) is gone; reload the "
                       "page once it runs again\n");
            remote->web_session = -1;
        }
        if( taken < 0 && !got )
            return -1;
        return got;
    }
#endif

    {
        fd_set readable;
        struct timeval timeout;
        int taken;
        int ready;

        FD_ZERO(&readable);
        FD_SET(remote->fd, &readable);
        timeout.tv_sec = timeout_ms / 1000;
        timeout.tv_usec = (timeout_ms % 1000) * 1000;
        ready = select(remote->fd + 1, &readable, NULL, NULL, &timeout);
        if( ready < 0 )
            return remote_interrupted() ? 0 : -1;
        if( ready == 0 )
            return 0;
        taken = (int)recv(remote->fd, (char*)chunk, (int)sizeof(chunk), 0);
        if( taken <= 0 )
            return -1;
        ToriRSMapEd_BufWrite(&remote->in, chunk, taken);
        return 1;
    }
}

/** One whole frame off the buffer, header consumed, or NULL if none is
 *  complete. The payload pointer is valid until the next buffer write; the
 *  caller consumes `out_length` when done. */
static const uint8_t*
take_frame(
    struct maped_remote* remote,
    uint32_t* out_type,
    uint32_t* out_length)
{
    const uint8_t* head;
    uint32_t length = 0;

    if( ToriRSMapEd_BufAvailable(&remote->in) < TORIRSMAPED_FRAME_HEADER )
        return NULL;
    head = ToriRSMapEd_BufPeek(&remote->in);
    length = ToriRSMapEd_ReadU32(head + 4);
    if( length > TORIRSMAPED_PAYLOAD_MAX )
    {
        TORIRS_ERR("editor: maped answered a corrupt frame\n");
        return NULL;
    }
    if( ToriRSMapEd_BufAvailable(&remote->in)
        < TORIRSMAPED_FRAME_HEADER + (int)length )
        return NULL;

    *out_type = ToriRSMapEd_ReadU32(head);
    *out_length = length;
    ToriRSMapEd_BufConsume(&remote->in, TORIRSMAPED_FRAME_HEADER);
    return ToriRSMapEd_BufPeek(&remote->in);
}

static void
frame_done(
    struct maped_remote* remote,
    uint32_t length)
{
    ToriRSMapEd_BufConsume(&remote->in, (int)length);
}

static void
stash_broadcast(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    struct stashed_fact* fact = ToriMem_Alloc(ToriMem_Editor(), sizeof(*fact) + length);

    fact->next = NULL;
    fact->type = type;
    fact->length = length;
    memcpy(fact->data, body, length);
    if( remote->stash_tail )
        remote->stash_tail->next = fact;
    else
        remote->stash_head = fact;
    remote->stash_tail = fact;
}

/* ------------------------------------------------------------------ */
/* Requests in flight                                                  */
/* ------------------------------------------------------------------ */

/*
 * Every request that has an answer gets a ticket and a record here, and
 * returns at once. The server answers one connection's requests in the order
 * it read them, one answer frame each (torirs_maped.c handle_frame), so the
 * oldest record still waiting owns the next answer frame that is not a
 * broadcast: the wire needs no request id, and an old or new peer sees the
 * same bytes it always did.
 *
 * Answers are filled in by the pump (Editor_HostMapEdPump, and the same walk
 * inside Editor_HostMapEdDrainFacts) and the caller POLLS its record: no
 * caller code runs inside the pump, so nothing can re-enter it while it walks
 * the input buffer -- the hazard behind "a request from inside the fact
 * drain aborts". Issuing a request only appends bytes and a record, so it is
 * legal anywhere, a fact handler included; WAITING for one (the synchronous
 * shim below) is not legal inside the drain and still aborts there.
 *
 * A record that times out stays in the queue until its late answer arrives,
 * which is then thrown away: dropping it at the deadline would hand that
 * answer to the next request and put the link out of step.
 */

static double
remote_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/** The frame that answers `request`, 0 for one that has none: STATE_SET and
 *  BYE, and the live and accounts intents, whose results are facts the
 *  panels take from their queues. */
static uint32_t
reply_type_for(uint32_t request)
{
    if( request == TORIRSMAPED_REQ_HELLO )
        return TORIRSMAPED_FACT_HELLO;
    if( request == TORIRSMAPED_REQ_SQUARE_LIST )
        return TORIRSMAPED_FACT_SQUARE_LIST;
    if( request == TORIRSMAPED_REQ_SQUARE_LOAD )
        return TORIRSMAPED_FACT_SQUARE_LOAD;
    if( request == TORIRSMAPED_REQ_SQUARE_OPEN )
        return TORIRSMAPED_FACT_SQUARE_TEXT;
    if( request == TORIRSMAPED_REQ_DOC_OPEN )
        return TORIRSMAPED_FACT_DOC_TEXT;
    if( request == TORIRSMAPED_REQ_CATALOG_QUERY )
        return TORIRSMAPED_FACT_CATALOG_PAGE;
    if( request == TORIRSMAPED_REQ_CATALOG_RECORD )
        return TORIRSMAPED_FACT_CATALOG_RECORD;
    if( request == TORIRSMAPED_REQ_CATALOG_SQUARES )
        return TORIRSMAPED_FACT_CATALOG_SQUARES;
    if( request == TORIRSMAPED_REQ_CATALOG_USES )
        return TORIRSMAPED_FACT_CATALOG_USES;
    if( request == TORIRSMAPED_REQ_WORLD )
        return TORIRSMAPED_FACT_WORLD;
    if( request == TORIRSMAPED_REQ_LINKS )
        return TORIRSMAPED_FACT_LINKS;
    if( request == TORIRSMAPED_REQ_FILE_LIST )
        return TORIRSMAPED_FACT_FILE_LIST;
    if( request == TORIRSMAPED_REQ_FILE_READ )
        return TORIRSMAPED_FACT_FILE_READ;
    if( request == TORIRSMAPED_REQ_IMPORT )
        return TORIRSMAPED_FACT_IMPORT;
    if( request == TORIRSMAPED_REQ_CATALOG_REVALIDATE )
        return TORIRSMAPED_FACT_CATALOG_REVALIDATE;
    if( request == TORIRSMAPED_REQ_UNSAVED_LIST )
        return TORIRSMAPED_FACT_UNSAVED_LIST;
    /* Revconfig management (torirs_maped_revconfig.h): tickets. */
    if( request == TORIRSMAPED_REQ_REVCONFIG_NAME )
        return TORIRSMAPED_FACT_REVCONFIG_NAME;
    if( request == TORIRSMAPED_REQ_REVCONFIG_JOB )
        return TORIRSMAPED_FACT_REVCONFIG_JOB;
    if( request == TORIRSMAPED_REQ_REVCONFIG_STATES )
        return TORIRSMAPED_FACT_REVCONFIG_STATES;
    if( request == TORIRSMAPED_REQ_REVCONFIG_CHANGES )
        return TORIRSMAPED_FACT_REVCONFIG_CHANGES;
    if( request == TORIRSMAPED_REQ_REVCONFIG_DISCARD )
        return TORIRSMAPED_FACT_REVCONFIG_DISCARD;
    /* Its answer is kept for Editor_HostMapEdRevconfigsTake: nobody waits. */
    if( request == TORIRSMAPED_REQ_REVCONFIG_LIST )
        return 0;
    if( request == TORIRSMAPED_REQ_STATE_SET || request == TORIRSMAPED_REQ_BYE )
        return 0;
    if( request >= TORIRSMAPED_REQ_LIVE_RANGE_FIRST && request <= TORIRSMAPED_REQ_LIVE_RANGE_LAST )
        return 0;
    if( request >= TORIRSMAPED_REQ_ACCOUNTS_RANGE_FIRST && request <= TORIRSMAPED_REQ_ACCOUNTS_RANGE_LAST )
        return 0;
    /* Everything else is answered by FACT_STATUS naming the request: the
     * square and spawn saves, CMD, UNDO/REDO, STROKE, SAVE_ALL, STATE_SYNC,
     * DOC_CLOSE, SAVE, SAVE_AS, DOC_CREATE, SPAWN_VIEW. */
    return TORIRSMAPED_FACT_STATUS;
}

const char*
Editor_HostMapEdRequestName(uint32_t request)
{
    static const struct
    {
        uint32_t type;
        const char* name;
    } names[] = {
        { TORIRSMAPED_REQ_HELLO, "HELLO" },
        { TORIRSMAPED_REQ_SQUARE_LIST, "SQUARE_LIST" },
        { TORIRSMAPED_REQ_SQUARE_LOAD, "SQUARE_LOAD" },
        { TORIRSMAPED_REQ_SQUARE_SAVE, "SQUARE_SAVE" },
        { TORIRSMAPED_REQ_SPAWN_SAVE, "SPAWN_SAVE" },
        { TORIRSMAPED_REQ_SQUARE_OPEN, "SQUARE_OPEN" },
        { TORIRSMAPED_REQ_CMD, "CMD" },
        { TORIRSMAPED_REQ_UNDO, "UNDO" },
        { TORIRSMAPED_REQ_REDO, "REDO" },
        { TORIRSMAPED_REQ_STROKE, "STROKE" },
        { TORIRSMAPED_REQ_SAVE_ALL, "SAVE_ALL" },
        { TORIRSMAPED_REQ_STATE_SYNC, "STATE_SYNC" },
        { TORIRSMAPED_REQ_DOC_OPEN, "DOC_OPEN" },
        { TORIRSMAPED_REQ_DOC_CLOSE, "DOC_CLOSE" },
        { TORIRSMAPED_REQ_SAVE, "SAVE" },
        { TORIRSMAPED_REQ_SAVE_AS, "SAVE_AS" },
        { TORIRSMAPED_REQ_DOC_CREATE, "DOC_CREATE" },
        { TORIRSMAPED_REQ_SPAWN_VIEW, "SPAWN_VIEW" },
        { TORIRSMAPED_REQ_CATALOG_QUERY, "CATALOG_QUERY" },
        { TORIRSMAPED_REQ_CATALOG_RECORD, "CATALOG_RECORD" },
        { TORIRSMAPED_REQ_CATALOG_SQUARES, "CATALOG_SQUARES" },
        { TORIRSMAPED_REQ_CATALOG_USES, "CATALOG_USES" },
        { TORIRSMAPED_REQ_CATALOG_REVALIDATE, "CATALOG_REVALIDATE" },
        { TORIRSMAPED_REQ_UNSAVED_LIST, "UNSAVED_LIST" },
        { TORIRSMAPED_REQ_WORLD, "WORLD" },
        { TORIRSMAPED_REQ_LINKS, "LINKS" },
        { TORIRSMAPED_REQ_FILE_LIST, "FILE_LIST" },
        { TORIRSMAPED_REQ_FILE_READ, "FILE_READ" },
        { TORIRSMAPED_REQ_IMPORT, "IMPORT" },
        { TORIRSMAPED_REQ_REVCONFIG_LIST, "REVCONFIG_LIST" },
        { TORIRSMAPED_REQ_REVCONFIG_NAME, "REVCONFIG_NAME" },
        { TORIRSMAPED_REQ_REVCONFIG_JOB, "REVCONFIG_JOB" },
        { TORIRSMAPED_REQ_REVCONFIG_STATES, "REVCONFIG_STATES" },
        { TORIRSMAPED_REQ_REVCONFIG_CHANGES, "REVCONFIG_CHANGES" },
        { TORIRSMAPED_REQ_REVCONFIG_DISCARD, "REVCONFIG_DISCARD" },
    };
    for( size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++ )
        if( names[i].type == request )
            return names[i].name;
    return "request";
}

static struct remote_pending*
pending_find(
    struct maped_remote* remote,
    uint32_t ticket)
{
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
        if( remote->pending[i].ticket == ticket )
            return &remote->pending[i];
    return NULL;
}

static void
pending_clear(struct remote_pending* record)
{
    ToriMem_Free(ToriMem_Editor(), record->reply);
    memset(record, 0, sizeof(*record));
}

/** The record the next answer frame belongs to: the oldest still awaiting. */
static struct remote_pending*
pending_oldest(struct maped_remote* remote)
{
    struct remote_pending* oldest = NULL;
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
    {
        struct remote_pending* record = &remote->pending[i];
        if( record->ticket && record->awaiting && (!oldest || record->ticket < oldest->ticket) )
            oldest = record;
    }
    return oldest;
}

static void
stash_broadcast(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);

/** A notify request ended where no sink was there to tell: keep the news in
 *  the stash, in order with the facts, for the next DrainFacts. */
static void
stash_answer_mark(
    struct maped_remote* remote,
    uint32_t ticket)
{
    uint8_t body[4];
    ToriRSMapEd_WriteU32(body, ticket);
    stash_broadcast(remote, REMOTE_MARK_ANSWER, body, sizeof(body));
}

/** The link is gone: every request still waiting fails, now. */
static void
pending_fail_all(struct maped_remote* remote)
{
    remote->link_dead = 1;
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
    {
        struct remote_pending* record = &remote->pending[i];
        if( !record->ticket || !record->awaiting )
            continue;
        record->awaiting = 0;
        if( record->fence )
        {
            remote->fences--;
            pending_clear(record);
        }
        else if( record->released )
            pending_clear(record);
        else if( record->state == EDITOR_HOST_REQUEST_PENDING )
        {
            record->state = EDITOR_HOST_REQUEST_FAILED;
            if( record->notify )
                stash_answer_mark(remote, record->ticket);
        }
    }
}

static void
pending_check_deadlines(struct maped_remote* remote)
{
    double now = -1.0;
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
    {
        struct remote_pending* record = &remote->pending[i];
        if( !record->ticket || record->state != EDITOR_HOST_REQUEST_PENDING )
            continue;
        if( now < 0.0 )
            now = remote_now_ms();
        if( now < record->deadline_ms )
            continue;
        /* The server is still working through what was sent before it (a
         * Make copy's 38 splices at 1.5 s each took longer than one request's
         * minute; the run "timed out" with its last splice still to come,
         * and that splice's echo landed outside the edit's History row). */
        if( remote->last_answer_ms > 0.0 && now < remote->last_answer_ms + (record->deadline_ms - record->issued_ms) )
            continue;
        TORIRS_LOG("editor: maped did not answer %s within %d ms\n", Editor_HostMapEdRequestName(record->request),
            (int)(record->deadline_ms - record->issued_ms));
        /* Still awaiting: its late answer must be consumed, not handed on. */
        record->state = EDITOR_HOST_REQUEST_TIMED_OUT;
        if( record->notify )
            stash_answer_mark(remote, record->ticket);
    }
}

/**
 * The answer frame at the head of `in` (header already taken) belongs to the
 * oldest waiting record: store a copy there. Returns 0 when no record wants a
 * frame of this type, which the caller treats as a broadcast or a fault.
 * `*out_notify` gets the ticket of a notify request this frame completed
 * (0 when it completed none).
 */
static int
pending_complete(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* body,
    uint32_t length,
    uint32_t* out_notify)
{
    struct remote_pending* record = pending_oldest(remote);

    *out_notify = 0;
    if( !record || record->want != type )
        return 0;
    remote->last_answer_ms = remote_now_ms();
    if( record->run_left > 0 )
    {
        /* One answer of a run of CMDs: tally it; the run completes with its
         * last answer, as one status (CMD, the first refusal or OK, how many
         * were refused). */
        uint32_t const status = length == 12 ? ToriRSMapEd_ReadU32(body + 4) : (uint32_t)EDITOR_HOST_IO_ERROR;
        if( status != (uint32_t)EDITOR_HOST_OK )
        {
            if( record->run_refused == 0 )
                record->run_status = status;
            record->run_refused++;
        }
        record->run_left--;
        if( record->run_left > 0 )
            return 1;
        record->awaiting = 0;
        if( record->released )
        {
            pending_clear(record);
            return 1;
        }
        if( record->state != EDITOR_HOST_REQUEST_PENDING )
            return 1;
        record->reply = ToriMem_Alloc(ToriMem_Editor(), 12);
        assert(record->reply);
        ToriRSMapEd_WriteU32(record->reply, TORIRSMAPED_REQ_CMD);
        ToriRSMapEd_WriteU32(record->reply + 4, record->run_refused ? record->run_status : (uint32_t)EDITOR_HOST_OK);
        ToriRSMapEd_WriteU32(record->reply + 8, record->run_refused);
        record->reply_length = 12;
        record->state = EDITOR_HOST_REQUEST_DONE;
        if( record->notify )
            *out_notify = record->ticket;
        return 1;
    }
    record->awaiting = 0;
    if( record->fence )
    {
        /* Every fact the Accounts request before it made is in. */
        remote->fences--;
        pending_clear(record);
        return 1;
    }
    if( record->released )
    {
        pending_clear(record);
        return 1;
    }
    if( record->state != EDITOR_HOST_REQUEST_PENDING )
        return 1; /* timed out: the answer came too late to be anyone's */
    record->reply = ToriMem_Alloc(ToriMem_Editor(), length ? length : 1);
    assert(record->reply);
    if( length > 0 )
        memcpy(record->reply, body, length);
    record->reply_length = length;
    record->state = EDITOR_HOST_REQUEST_DONE;
    if( record->notify )
        *out_notify = record->ticket;
    return 1;
}

static void
deliver_fact(
    const struct EditorHostMapEdFacts* sink,
    uint32_t type,
    const uint8_t* body,
    uint32_t length);

/**
 * Walk every whole frame `in` holds, reading the wire without waiting first
 * when `fill`: answers complete their records, broadcasts go to `sink` (or the
 * stash when there is none, for the next DrainFacts), the live and accounts
 * facts to their queues. A frame that is neither an answer anyone waits
 * for nor a broadcast means the two halves disagree about the protocol: abort,
 * as a reply out of step always has. Returns the number of frames taken.
 */
static int
pump_frames(
    struct maped_remote* remote,
    const struct EditorHostMapEdFacts* sink,
    int fill,
    int* out_facts)
{
    int taken_frames = 0;
    int facts = 0;

    assert(!remote->pumping);
    remote->pumping = 1;
    for( ;; )
    {
        uint32_t type;
        uint32_t length = 0;
        const uint8_t* body = take_frame(remote, &type, &length);

        if( !body )
        {
            int got;
            if( !fill || remote->link_dead )
                break;
            got = link_fill(remote, 0);
            if( got < 0 )
            {
                TORIRS_LOG("editor: maped server is gone\n");
                pending_fail_all(remote);
                break;
            }
            if( got == 0 )
                break;
            continue;
        }
        taken_frames++;
        {
            uint32_t notify = 0;
            if( pending_complete(remote, type, body, length, &notify) )
            {
                if( notify && sink && remote->answer_hook )
                {
                    /* In stream order: the facts before this answer were
                     * delivered, the ones after it are not yet. */
                    remote->draining = 1;
                    remote->answer_hook(remote->answer_ctx, notify);
                    remote->draining = 0;
                }
                else if( notify )
                    stash_answer_mark(remote, notify);
                frame_done(remote, length);
                continue;
            }
        }
        facts++;
        if( type == TORIRSMAPED_FACT_CATALOG_CHANGED )
            /* Taken here, sink or not: the cached answers it makes stale
             * must not be served one frame longer, and the window reads
             * what it named with Editor_HostMapEdOutsideTake. */
            outside_take_fact(remote, body, length);
        else if( !sink && is_broadcast(type) )
            /* No sink: kept in arrival order for the next DrainFacts, which
             * routes every kind as a wait for an answer always did. */
            stash_broadcast(remote, type, body, length);
        else if( type == TORIRSMAPED_FACT_CATALOG_SQUARES_CHANGED )
        {
            struct stashed_fact* fact = ToriMem_Alloc(ToriMem_Editor(), sizeof(*fact) + length);
            assert(fact);
            fact->next = NULL;
            fact->type = type;
            fact->length = length;
            memcpy(fact->data, body, length);
            ToriMem_Free(ToriMem_Editor(), remote->atlas_changed);
            remote->atlas_changed = fact;
        }
        else if( is_live_fact(type) || is_accounts_fact(type) )
            live_keep(remote, type, body, length);
        else if( type == TORIRSMAPED_FACT_REVCONFIG_LIST )
        {
            struct stashed_fact* fact = ToriMem_Alloc(ToriMem_Editor(), sizeof(*fact) + length);
            assert(fact);
            fact->next = NULL;
            fact->type = type;
            fact->length = length;
            memcpy(fact->data, body, length);
            ToriMem_Free(ToriMem_Editor(), remote->revconfigs);
            remote->revconfigs = fact;
        }
        else if( is_broadcast(type) )
        {
            remote->draining = 1;
            deliver_fact(sink, type, body, length);
            remote->draining = 0;
        }
        else
        {
            struct remote_pending* oldest = pending_oldest(remote);
            /* The link is out of step: every later request would read the
             * wrong reply. Two halves of one protocol disagree; stop. */
            TORIRS_ERR("editor: maped answered frame %u where %s expected -- the link is out of step\n", type,
                oldest ? Editor_HostMapEdRequestName(oldest->request) : "no answer was");
            abort();
        }
        frame_done(remote, length);
    }
    remote->pumping = 0;
    pending_check_deadlines(remote);
    if( out_facts )
        *out_facts = facts;
    return taken_frames;
}

/**
 * One frame, header and payload, in ONE send: two sends put the payload
 * behind Nagle while the header went out alone, and a connection closed in
 * that gap (a popped-out window's Dock right before it exits) lost the
 * payload, the server reading an 8-byte header and then a reset
 * (test-torirsmaped-daemon, 2026-12-13).
 */
static int
send_frame_bytes(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length)
{
    uint8_t small[4096];
    uint32_t const total = TORIRSMAPED_FRAME_HEADER + length;
    uint8_t* frame = total <= sizeof(small) ? small : ToriMem_Alloc(ToriMem_Editor(), total);
    int sent;

    assert(frame);
    ToriRSMapEd_WriteU32(frame, type);
    ToriRSMapEd_WriteU32(frame + 4, length);
    if( length > 0 )
        memcpy(frame + TORIRSMAPED_FRAME_HEADER, payload, length);
    sent = link_send(remote, frame, (int)total);
    if( frame != small )
        ToriMem_Free(ToriMem_Editor(), frame);
    return sent;
}

#if !defined(__EMSCRIPTEN__)
/** A request is small and is waited on: send it now, not after Nagle's
 *  200 ms wait for the previous one's acknowledgement. */
static void
link_nodelay(int fd)
{
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
}

/**
 * Close a link so the server reads everything this side sent. close() on a
 * socket that still holds unread facts sends a reset instead of a FIN, and a
 * reset discards what the server had not read yet: the last fire-and-forget
 * request (a selection, a Dock) could be lost. So: end the sending side, read
 * (and drop) what the server still says until it closes too -- the BYE makes
 * it close -- or a short deadline passes, then close.
 */
static void
link_close_graceful(int fd)
{
    struct timespec t0;
    uint8_t sink[4096];

#ifdef _WIN32
    (void)shutdown((SOCKET)fd, SD_SEND);
#else
    (void)shutdown(fd, SHUT_WR);
#endif
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for( ;; )
    {
        struct timespec now;
        fd_set readable;
        struct timeval timeout;
        long elapsed_ms;
        int ready;

        clock_gettime(CLOCK_MONOTONIC, &now);
        elapsed_ms = (long)(now.tv_sec - t0.tv_sec) * 1000L + (now.tv_nsec - t0.tv_nsec) / 1000000L;
        if( elapsed_ms >= REMOTE_CLOSE_DRAIN_MS )
            break;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        timeout.tv_sec = 0;
        timeout.tv_usec = (REMOTE_CLOSE_DRAIN_MS - elapsed_ms) * 1000L;
        ready = select(fd + 1, &readable, NULL, NULL, &timeout);
        if( ready < 0 && remote_interrupted() )
            continue;
        if( ready <= 0 )
            break;
        if( recv(fd, (char*)sink, (int)sizeof(sink), 0) <= 0 )
            break; /* the server closed: it has read everything */
    }
    remote_socket_close(fd);
}
#else
/* The web build's link is the page's socket to its io_server (maped_web_open):
 * no TCP option of its own to set. */
static void
link_nodelay(int fd)
{
    (void)fd;
}
#endif

/** Process-wide count of requests sent that change something on the server
 *  (Editor_HostMapEdChangesSent): one editor window per process. */
static unsigned g_changes_sent;

/** 0 for a request that only reads (or sets a shared-state field to a value,
 *  which asked twice is the same): the agent server may ask a verb again
 *  when only such requests went out (Editor_HostMapEdChangesSent). */
static int
request_changes_something(uint32_t type)
{
    return !(type == TORIRSMAPED_REQ_HELLO || type == TORIRSMAPED_REQ_SQUARE_LIST
             || type == TORIRSMAPED_REQ_SQUARE_LOAD || type == TORIRSMAPED_REQ_SQUARE_OPEN
             || type == TORIRSMAPED_REQ_DOC_OPEN || type == TORIRSMAPED_REQ_DOC_CLOSE
             || type == TORIRSMAPED_REQ_STATE_SET || type == TORIRSMAPED_REQ_STATE_SYNC
             || type == TORIRSMAPED_REQ_CATALOG_QUERY || type == TORIRSMAPED_REQ_CATALOG_RECORD
             || type == TORIRSMAPED_REQ_CATALOG_SQUARES || type == TORIRSMAPED_REQ_CATALOG_USES
             || type == TORIRSMAPED_REQ_WORLD || type == TORIRSMAPED_REQ_LINKS
             || type == TORIRSMAPED_REQ_FILE_LIST || type == TORIRSMAPED_REQ_FILE_READ
             || type == TORIRSMAPED_REQ_CATALOG_REVALIDATE || type == TORIRSMAPED_REQ_UNSAVED_LIST
             || type == TORIRSMAPED_REQ_BYE);
}

/**
 * Send `type` and, when it has an answer, open its record. Returns the ticket
 * (> 0), REMOTE_TICKET_NONE for a request with no answer that was sent, or 0
 * when the link refused the bytes.
 */
static uint32_t
request_begin(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length,
    int timeout_ms,
    uint32_t aux)
{
    uint32_t const want = reply_type_for(type);
    struct remote_pending* record;

    assert(remote);
    assert(payload || length == 0);
    assert(timeout_ms > 0);
    if( remote->link_dead )
        return 0;
    if( !send_frame_bytes(remote, type, payload, length) )
        return 0;
    if( request_changes_something(type) )
        g_changes_sent++;
    if( want == 0 )
        return REMOTE_TICKET_NONE;
    record = pending_find(remote, 0);
    /* More than REMOTE_PENDING_MAX requests unanswered at once is a caller
     * issuing one per frame without waiting for the last: a bug, not load. */
    assert(record);
    memset(record, 0, sizeof(*record));
    record->ticket = ++remote->next_ticket;
    if( record->ticket == REMOTE_TICKET_NONE )
        record->ticket = ++remote->next_ticket;
    record->request = type;
    record->want = want;
    record->aux = aux;
    record->awaiting = 1;
    record->state = EDITOR_HOST_REQUEST_PENDING;
    record->issued_ms = remote_now_ms();
    record->deadline_ms = record->issued_ms + (double)timeout_ms;
    return record->ticket;
}

/** Send a request that has no answer (STATE_SET, the live and accounts
 *  intents). 1 when the link took it. */
static int
send_intent(
    struct maped_remote* remote,
    uint32_t type,
    const uint8_t* payload,
    uint32_t length)
{
    assert(reply_type_for(type) == 0);
    return request_begin(remote, type, payload, length, REMOTE_OP_TIMEOUT_MS, 0) != 0;
}

/** Where a blocking wait is reported besides stderr (the editor's Output
 *  console, set by the app); NULL for stderr alone. */
static void (*g_block_report)(void* ctx, const char* line);
static void* g_block_report_ctx;

void
Editor_HostMapEdSetBlockReport(
    void (*report)(void* ctx, const char* line),
    void* ctx)
{
    g_block_report = report;
    g_block_report_ctx = ctx;
}

/** 1 in an editor window (Editor_HostMapEdSetWindow): a wait inside a call
 *  is a fault there. */
static int g_window;

void
Editor_HostMapEdSetWindow(int window)
{
    g_window = window;
}

/*
 * A call is about to wait for `record`'s answer (the synchronous shim, or
 * Editor_HostMapEdWait). Returns 1 when it may, 0 when it must not: on the web
 * (a page cannot receive a socket's bytes while C runs, so the wait could
 * never end; the request is refused at once and the caller sees an IO
 * error), unless the build keeps the old synchronous read
 * (TORIRS_MAPED_WEB_SYNC). In a native window a wait for a server in another
 * process is said once per request as an error (and asserts in a debug build
 * run with TORIRS_MAPED_WAIT_STRICT=1); a server in this process answers
 * inside the call and is no wait.
 */
static int
wait_allowed(
    struct maped_remote* remote,
    uint32_t request)
{
    static unsigned char said[256];
    (void)remote;
#if defined(__EMSCRIPTEN__)
    /* Said once per request type, in a fixed form the browser test counts
     * ("web-sync-wait"). */
    if( request < sizeof(said) && !said[request] )
    {
        said[request] = 1;
        TORIRS_ERR("editor: web-sync-wait: %s waits for its answer inside C%s\n",
            Editor_HostMapEdRequestName(request),
#if defined(TORIRS_MAPED_WEB_SYNC)
            " (a synchronous read: TORIRS_MAPED_WEB_SYNC)"
#else
            "; refused (a page cannot receive while C waits): this caller must ask and take its answer on a "
            "later frame"
#endif
        );
    }
#if defined(TORIRS_MAPED_WEB_SYNC)
    return 1;
#else
    return 0;
#endif
#else
    if( g_window && !remote->embed )
    {
        if( request < sizeof(said) && !said[request] )
        {
            said[request] = 1;
            TORIRS_ERR("editor: %s waits for its answer inside a call in the editor window: every request of the "
                       "window must be asked and taken on a later frame\n",
                Editor_HostMapEdRequestName(request));
        }
        /* TORIRS_MAPED_WAIT_STRICT=1 stops a debug build at the caller that
         * did it. Not by default yet: a few rarely used actions (Copy
         * square with its spawns, the instance helper's creates, the
         * Palette's New floor, a builder regeneration that reads a document
         * not yet open) still wait, and a debug window must not die in
         * them. */
        {
            const char* strict = getenv("TORIRS_MAPED_WAIT_STRICT");
            if( strict && strict[0] == '1' )
                assert(!"an editor window waited for its server inside a call");
        }
    }
    return 1;
#endif
}

/** The ms past which a request the UI thread waited for is reported. */
static int
remote_block_warn_ms(void)
{
    static int ms = -1;
    if( ms < 0 )
    {
        const char* env = getenv("TORIRS_MAPED_BLOCK_WARN_MS");
        ms = env && env[0] ? atoi(env) : 50;
        if( ms < 0 )
            ms = 0;
    }
    return ms;
}

/**
 * The synchronous shim: wait for `ticket`'s answer the way every request did
 * before the queue existed. Used by the calls not yet converted; each wait
 * longer than TORIRS_MAPED_BLOCK_WARN_MS (default 50) prints one line naming
 * the request, so what still stalls the window shows in the Output console.
 * Returns the answer's body (the record's copy, valid until reply_done) or
 * NULL when the link failed or the wait timed out.
 */
static const uint8_t*
await_ticket(
    struct maped_remote* remote,
    uint32_t ticket,
    uint32_t* out_type,
    uint32_t* out_length)
{
    struct remote_pending* record;
    double const t0 = remote_now_ms();

    assert(remote);
    assert(out_type);
    assert(out_length);
    if( remote->draining )
    {
        /* A contract violation between the editor's halves: a fact handler
         * waited for the server. Carrying on desyncs the link for the rest
         * of the session (every later request refused, no reason given), so
         * it stops here, at the caller that did it. Begin the request and
         * poll it from outside the drain instead. */
        TORIRS_ERR("editor: a maped request was awaited from inside a fact handler "
                   "(Editor_HostMapEdDrainFacts); ask outside the drain\n");
        abort();
    }
    assert(!remote->pumping);
    if( ticket == 0 )
        return NULL;
    record = pending_find(remote, ticket);
    assert(record);
    assert(remote->sync_ticket == 0);
    remote->sync_ticket = ticket;
    /* What is on the wire already may hold the answer: no wait then. */
    if( record->state == EDITOR_HOST_REQUEST_PENDING && !remote->link_dead )
        (void)pump_frames(remote, NULL, 1, NULL);
    if( record->state == EDITOR_HOST_REQUEST_PENDING && !wait_allowed(remote, record->request) )
    {
        /* Refused: as a timeout, its late answer still taken off the wire. */
        record->state = EDITOR_HOST_REQUEST_FAILED;
    }

    while( record->state == EDITOR_HOST_REQUEST_PENDING )
    {
        if( pump_frames(remote, NULL, 0, NULL) > 0 )
            continue;
        if( remote->link_dead )
            break;
        {
            int got = link_fill(remote, 20);
            if( got < 0 )
            {
                TORIRS_LOG("editor: maped server is gone\n");
                pending_fail_all(remote);
                break;
            }
            if( got == 0 )
                pending_check_deadlines(remote);
        }
    }
    {
        int const waited = (int)(remote_now_ms() - t0);
        int const warn = remote_block_warn_ms();
        if( warn > 0 && waited > warn )
        {
            char line[160];
            snprintf(line, sizeof(line), "editor: maped %s blocked the window for %d ms (a synchronous request%s)",
                Editor_HostMapEdRequestName(record->request), waited, remote->embed ? ", embedded server" : "");
            TORIRS_REPORT("%s\n", line);
            if( g_block_report )
                g_block_report(g_block_report_ctx, line);
        }
    }
    if( record->state != EDITOR_HOST_REQUEST_DONE )
    {
        remote->sync_ticket = 0;
        if( record->awaiting )
        {
            /* Timed out, but its answer still comes: the record stays,
             * released, so the pump takes that answer off the wire. Clearing
             * it handed the late answer to the next request ("answered frame
             * 162 where LINKS expected", an abort; 2026-12-13). */
            record->released = 1;
            ToriMem_Free(ToriMem_Editor(), record->reply);
            record->reply = NULL;
        }
        else
            pending_clear(record);
        return NULL;
    }
    *out_type = record->want;
    *out_length = record->reply_length;
    return record->reply;
}

/** Release the answer await_ticket returned. */
static void
reply_done(struct maped_remote* remote)
{
    struct remote_pending* record;

    assert(remote->sync_ticket != 0);
    record = pending_find(remote, remote->sync_ticket);
    assert(record);
    pending_clear(record);
    remote->sync_ticket = 0;
}

/** How long a synchronous call waits for its answer: REMOTE_OP_TIMEOUT_MS,
 *  or TORIRS_MAPED_REQUEST_TIMEOUT_MS when set (a test's knob: the late
 *  answer after a timeout is what it checks, and a minute is too long). */
static int
remote_op_timeout_ms(void)
{
    static int ms = -1;
    if( ms < 0 )
    {
        const char* env = getenv("TORIRS_MAPED_REQUEST_TIMEOUT_MS");
        ms = env && env[0] && atoi(env) > 0 ? atoi(env) : REMOTE_OP_TIMEOUT_MS;
    }
    return ms;
}

/** Send `request` and wait for its answer: the synchronous calls' one path. */
static const uint8_t*
request_await(
    struct maped_remote* remote,
    uint32_t request,
    const uint8_t* payload,
    uint32_t length,
    uint32_t* out_length)
{
    uint32_t type;
    uint32_t const ticket = request_begin(remote, request, payload, length, remote_op_timeout_ms(), 0);
    assert(ticket != REMOTE_TICKET_NONE);
    return await_ticket(remote, ticket, &type, out_length);
}

/** Decode a FACT_STATUS answer to `request`; `out_extra` (optional) receives
 *  its count field. */
static enum EditorHost_Status
status_decode(
    uint32_t request,
    const uint8_t* fact,
    uint32_t fact_length,
    uint32_t* out_extra)
{
    if( !fact || fact_length != 12 || ToriRSMapEd_ReadU32(fact) != request )
        return EDITOR_HOST_IO_ERROR;
    if( out_extra )
        *out_extra = ToriRSMapEd_ReadU32(fact + 8);
    return (enum EditorHost_Status)ToriRSMapEd_ReadU32(fact + 4);
}

/** Send one request and wait for the FACT_STATUS answering it.
 *  `out_extra` (optional) receives the status frame's count field. */
static enum EditorHost_Status
rpc_status(
    struct maped_remote* remote,
    uint32_t request,
    const uint8_t* payload,
    uint32_t length,
    uint32_t* out_extra)
{
    uint32_t fact_length = 0;
    const uint8_t* fact;
    enum EditorHost_Status status;

    fact = request_await(remote, request, payload, length, &fact_length);
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    status = status_decode(request, fact, fact_length, out_extra);
    reply_done(remote);
    return status;
}

/* ------------------------------------------------------------------ */
/* The EditorHost vtable — the file-flavoured half                     */
/* ------------------------------------------------------------------ */

static enum EditorHost_Status
remote_square_list(
    void* user_data,
    int* out_coords,
    int max,
    int* out_count)
{
    struct maped_remote* remote = user_data;
    uint32_t fact_length = 0;
    const uint8_t* fact;
    enum EditorHost_Status status;
    int count;

    assert(remote);
    assert(out_count);
    assert(out_coords || max == 0);

    fact = request_await(remote, TORIRSMAPED_REQ_SQUARE_LIST, NULL, 0, &fact_length);
    if( !fact || fact_length < 8 )
    {
        if( fact )
            reply_done(remote);
        return EDITOR_HOST_IO_ERROR;
    }
    status = (enum EditorHost_Status)ToriRSMapEd_ReadU32(fact);
    count = (int)ToriRSMapEd_ReadU32(fact + 4);
    if( fact_length != 8 + (uint32_t)count * 8 )
    {
        reply_done(remote);
        return EDITOR_HOST_IO_ERROR;
    }
    for( int i = 0; i < count && i < max; i++ )
    {
        out_coords[i * 2] = (int)ToriRSMapEd_ReadU32(fact + 8 + (uint32_t)i * 8);
        out_coords[i * 2 + 1] = (int)ToriRSMapEd_ReadU32(fact + 12 + (uint32_t)i * 8);
    }
    *out_count = count;
    reply_done(remote);
    return status;
}

/** Shared tail of SQUARE_LOAD and SQUARE_TEXT decoding: two size_plus fields
 *  at `at`, text following, into NUL-terminated blobs. Returns 0 on a length
 *  mismatch. */
static int
decode_two_blobs(
    const uint8_t* fact,
    uint32_t fact_length,
    uint32_t at,
    struct EditorHost_Blob* out_jm2,
    struct EditorHost_Blob* out_jl2)
{
    uint32_t jm2_plus = ToriRSMapEd_ReadU32(fact + at);
    uint32_t jl2_plus = ToriRSMapEd_ReadU32(fact + at + 4);
    size_t jm2_size = jm2_plus > 0 ? jm2_plus - 1 : 0;
    size_t jl2_size = jl2_plus > 0 ? jl2_plus - 1 : 0;

    if( at + 8 + jm2_size + jl2_size != fact_length )
        return 0;

    /* Blob contract: NUL-terminated for the codec, `size` excluding it. */
    if( jm2_plus > 0 )
    {
        out_jm2->data = ToriMem_Alloc(ToriMem_Editor(), jm2_size + 1);
        memcpy(out_jm2->data, fact + at + 8, jm2_size);
        out_jm2->data[jm2_size] = '\0';
        out_jm2->size = jm2_size;
    }
    if( jl2_plus > 0 )
    {
        out_jl2->data = ToriMem_Alloc(ToriMem_Editor(), jl2_size + 1);
        memcpy(out_jl2->data, fact + at + 8 + jm2_size, jl2_size);
        out_jl2->data[jl2_size] = '\0';
        out_jl2->size = jl2_size;
    }
    return 1;
}

static enum EditorHost_Status
remote_square_load(
    void* user_data,
    int map_x,
    int map_z,
    struct EditorHost_Blob* out_jm2,
    struct EditorHost_Blob* out_jl2)
{
    struct maped_remote* remote = user_data;
    uint8_t payload[8];
    uint32_t fact_length = 0;
    const uint8_t* fact;
    enum EditorHost_Status status;

    assert(remote);
    assert(out_jm2);
    assert(out_jl2);

    out_jm2->data = NULL;
    out_jm2->size = 0;
    out_jl2->data = NULL;
    out_jl2->size = 0;

    ToriRSMapEd_WriteU32(payload, (uint32_t)map_x);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)map_z);
    fact = request_await(remote, TORIRSMAPED_REQ_SQUARE_LOAD, payload, sizeof(payload), &fact_length);
    if( !fact || fact_length < 12 )
    {
        if( fact )
            reply_done(remote);
        return EDITOR_HOST_IO_ERROR;
    }
    status = (enum EditorHost_Status)ToriRSMapEd_ReadU32(fact);
    if( !decode_two_blobs(fact, fact_length, 4, out_jm2, out_jl2) )
        status = EDITOR_HOST_IO_ERROR;
    reply_done(remote);
    return status;
}

static enum EditorHost_Status
remote_square_save(
    void* user_data,
    int map_x,
    int map_z,
    const char* jm2_text,
    size_t jm2_length,
    const char* jl2_text,
    size_t jl2_length)
{
    struct maped_remote* remote = user_data;
    size_t jm2_size = jm2_text ? jm2_length : 0;
    size_t jl2_size = jl2_text ? jl2_length : 0;
    uint32_t length = (uint32_t)(16 + jm2_size + jl2_size);
    uint8_t* payload;
    enum EditorHost_Status status;

    assert(remote);

    payload = ToriMem_Alloc(ToriMem_Editor(), length);
    ToriRSMapEd_WriteU32(payload, (uint32_t)map_x);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)map_z);
    ToriRSMapEd_WriteU32(payload + 8, jm2_text ? (uint32_t)jm2_size + 1 : 0);
    ToriRSMapEd_WriteU32(payload + 12, jl2_text ? (uint32_t)jl2_size + 1 : 0);
    if( jm2_size > 0 )
        memcpy(payload + 16, jm2_text, jm2_size);
    if( jl2_size > 0 )
        memcpy(payload + 16 + jm2_size, jl2_text, jl2_size);

    status = rpc_status(remote, TORIRSMAPED_REQ_SQUARE_SAVE, payload, length, NULL);
    ToriMem_Free(ToriMem_Editor(), payload);
    return status;
}

static enum EditorHost_Status
remote_spawn_save(
    void* user_data,
    int map_x,
    int map_z,
    const char* text,
    size_t length)
{
    struct maped_remote* remote = user_data;
    size_t size = text ? length : 0;
    uint32_t payload_length = (uint32_t)(12 + size);
    uint8_t* payload;
    enum EditorHost_Status status;

    assert(remote);

    payload = ToriMem_Alloc(ToriMem_Editor(), payload_length);
    ToriRSMapEd_WriteU32(payload, (uint32_t)map_x);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)map_z);
    ToriRSMapEd_WriteU32(payload + 8, text ? (uint32_t)size + 1 : 0);
    if( size > 0 )
        memcpy(payload + 12, text, size);

    status = rpc_status(remote, TORIRSMAPED_REQ_SPAWN_SAVE, payload, payload_length, NULL);
    ToriMem_Free(ToriMem_Editor(), payload);
    return status;
}

/** The lock is the server's now: `acquire` answers what HELLO reported, so a
 *  caller probing "can this session save" keeps its one code path. */
static enum EditorHost_Status
remote_session(
    void* user_data,
    int acquire)
{
    struct maped_remote* remote = user_data;

    assert(remote);

    if( !acquire )
        return EDITOR_HOST_OK;
    return remote->writable ? EDITOR_HOST_OK : EDITOR_HOST_LOCKED;
}

static void
free_stash(struct maped_remote* remote)
{
    while( remote->stash_head )
    {
        struct stashed_fact* next = remote->stash_head->next;
        ToriMem_Free(ToriMem_Editor(), remote->stash_head);
        remote->stash_head = next;
    }
    remote->stash_tail = NULL;
}

static void
remote_free(void* user_data)
{
    struct maped_remote* remote = user_data;
    uint8_t header[TORIRSMAPED_FRAME_HEADER];

    if( !remote )
        return;

    /* Best-effort goodbye so the daemon logs a departure, not a drop (not
     * to a link already gone: a send there is a SIGPIPE). */
    ToriRSMapEd_WriteU32(header, TORIRSMAPED_REQ_BYE);
    ToriRSMapEd_WriteU32(header + 4, 0);
    if( !remote->link_dead )
        link_send(remote, header, sizeof(header));

#if !defined(TORIRS_MAPED_NO_EMBED)
    if( remote->embed )
    {
        ToriRSMapEd_EmbedPump(remote->embed);
        if( remote->borrowed_embed )
            ToriRSMapEd_EmbedDisconnect(remote->embed, remote->embed_client);
        else
            ToriRSMapEd_EmbedStop(remote->embed);
    }
#endif
#if defined(__EMSCRIPTEN__)
    if( remote->web_session > 0 )
    {
        (void)link_fill(remote, 0); /* sends the BYE */
    }
    if( remote->web_session > 0 )
    {
        maped_web_close(remote->web_session);
    }
    ToriRSMapEd_BufFree(&remote->web_out);
#endif
    if( remote->fd >= 0 )
    {
#if !defined(__EMSCRIPTEN__)
        if( !remote->link_dead )
            link_close_graceful(remote->fd);
        else
#endif
            remote_socket_close(remote->fd);
    }
    free_stash(remote);
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
        ToriMem_Free(ToriMem_Editor(), remote->pending[i].reply);
    ToriMem_Free(ToriMem_Editor(), remote->atlas_changed);
    ToriMem_Free(ToriMem_Editor(), remote->revconfigs);
    Editor_HostOutsideFree(&remote->outside);
    while( remote->live_head )
    {
        struct stashed_fact* next = remote->live_head->next;
        ToriMem_Free(ToriMem_Editor(), remote->live_head);
        remote->live_head = next;
    }
    while( remote->accounts_head )
    {
        struct stashed_fact* next = remote->accounts_head->next;
        ToriMem_Free(ToriMem_Editor(), remote->accounts_head);
        remote->accounts_head = next;
    }
    remote->accounts_tail = NULL;
    if( remote->asks )
        for( int i = 0; i < REMOTE_ASK_MAX; i++ )
        {
            Editor_HostCatalogRecordFree(&remote->asks[i].record);
            Editor_HostCatalogPageFree(&remote->asks[i].query);
            Editor_HostFileListFree(&remote->asks[i].list);
            Editor_HostFileDataFree(&remote->asks[i].file);
        }
    ToriMem_Free(ToriMem_Editor(), remote->asks);
    ToriRSMapEd_BufFree(&remote->in);
    ToriMem_Free(ToriMem_Editor(), remote);
}

static enum EditorHost_Status
open_doc(
    struct maped_remote* remote,
    enum Editor_DocKind kind,
    const char* key,
    struct EditorHost_DocText* out_text);

/** The AUTHORITY's text of one part — what the document says now, which is
 *  what a client reading "the file" through the server should see. */
static enum EditorHost_Status
remote_doc_load(
    void* user_data,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    struct EditorHost_Blob* out_blob)
{
    struct maped_remote* remote = user_data;
    struct EditorHost_DocText text;
    enum EditorHost_Status status;

    assert(remote);
    assert(key);
    assert(out_blob);

    out_blob->data = NULL;
    out_blob->size = 0;
    status = open_doc(remote, kind, key, &text);
    if( status == EDITOR_HOST_OK )
    {
        if( part < 0 || part >= text.part_count )
            status = EDITOR_HOST_REFUSED;
        else if( !text.parts[part].data )
            status = EDITOR_HOST_ABSENT;
        else
        {
            *out_blob = text.parts[part];
            text.parts[part].data = NULL;
            text.parts[part].size = 0;
        }
    }
    Editor_HostDocTextFree(&text);
    return status;
}

/** A client never writes files: the authority saves its own documents. */
static enum EditorHost_Status
remote_doc_save(
    void* user_data,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    const char* text,
    size_t length)
{
    (void)user_data;
    (void)kind;
    (void)key;
    (void)part;
    (void)text;
    (void)length;
    return EDITOR_HOST_UNSUPPORTED;
}

static const struct EditorHost_VTable remote_vtable = {
    remote_square_list, remote_square_load, remote_square_save, remote_spawn_save,
    remote_session,     remote_free,        remote_doc_load,    remote_doc_save,
};

/* ------------------------------------------------------------------ */
/* Opening a connection                                                */
/* ------------------------------------------------------------------ */

/** The binding behind a host, asserted to be this one — the document layer
 *  has no meaning against any other. */
static struct maped_remote*
as_remote(const struct EditorHost* host)
{
    assert(host);
    assert(host->vtable == &remote_vtable);
    return host->user_data;
}

int
Editor_HostIsMapEd(const struct EditorHost* host)
{
    assert(host);
    return host->vtable == &remote_vtable;
}

static void
hello_payload(
    uint8_t payload[12],
    uint32_t role,
    uint32_t group)
{
    ToriRSMapEd_WriteU32(payload, TORIRSMAPED_PROTO_VERSION);
    ToriRSMapEd_WriteU32(payload + 4, role);
    ToriRSMapEd_WriteU32(payload + 8, group);
}

/** FACT_HELLO into the connection's fields; 0 when it is malformed or speaks
 *  another protocol. */
static int
hello_decode(
    struct maped_remote* remote,
    const uint8_t* fact,
    uint32_t fact_length)
{
    uint32_t version;

    /* 16 bytes from a v2 server; a v1 server answers 12 and fails the
     * version check below. */
    if( !fact || (fact_length != 12 && fact_length < 16) )
        return 0;
    version = ToriRSMapEd_ReadU32(fact);
    remote->writable = (int)ToriRSMapEd_ReadU32(fact + 4);
    remote->client_id = ToriRSMapEd_ReadU32(fact + 8);
    remote->capabilities = fact_length >= 16 ? ToriRSMapEd_ReadU32(fact + 12) : 0;
    remote->read_only_reason[0] = '\0';
    if( fact_length > 16 )
    {
        /* A read-only server's reason: who holds its tree. */
        struct ToriRSMapEdReader reader;
        ToriRSMapEd_ReaderInit(&reader, fact + 16, fact_length - 16);
        ToriRSMapEd_GetString(&reader, remote->read_only_reason, sizeof(remote->read_only_reason));
        if( !ToriRSMapEd_ReaderDone(&reader) )
            remote->read_only_reason[0] = '\0';
    }
    if( version != TORIRSMAPED_PROTO_VERSION )
    {
        TORIRS_LOG("editor: maped speaks protocol %u, this client %d\n",
            version,
            TORIRSMAPED_PROTO_VERSION);
        return 0;
    }
    return 1;
}

/** FACT_WORLD into the connection's fields; 0 when it is malformed. */
static int
world_decode(
    struct maped_remote* remote,
    const uint8_t* fact,
    uint32_t fact_length)
{
    struct ToriRSMapEdReader reader;
    struct EditorHost_World* world = &remote->world;

    remote->world_said = 0;
    memset(world, 0, sizeof(*world));
    if( !fact )
        return 0;
    ToriRSMapEd_ReaderInit(&reader, fact, fact_length);
    world->kind = (int)ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, world->world, sizeof(world->world));
    ToriRSMapEd_GetString(&reader, world->label, sizeof(world->label));
    ToriRSMapEd_GetString(&reader, world->tree_rev, sizeof(world->tree_rev));
    ToriRSMapEd_GetString(&reader, world->content_root, sizeof(world->content_root));
    ToriRSMapEd_GetString(&reader, world->line, sizeof(world->line));
    /* The session (a server that runs one appends it); an older server
     * stops at `line`, and its absence is no fault. Trailing fields a newer
     * server adds after these are read past, as FACT_HELLO's are. */
    if( !reader.bad && reader.at < reader.length )
    {
        ToriRSMapEd_GetString(&reader, world->session_dir, sizeof(world->session_dir));
        world->read_only = (int)ToriRSMapEd_GetU32(&reader);
        world->game_port = (int)ToriRSMapEd_GetU32(&reader);
        world->js5_port = (int)ToriRSMapEd_GetU32(&reader);
        world->io_port = (int)ToriRSMapEd_GetU32(&reader);
        world->debug_port = (int)ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, world->debug_token, sizeof(world->debug_token));
    }
    if( reader.bad )
    {
        memset(world, 0, sizeof(*world));
        return 0;
    }
    remote->world_said = 1;
    return 1;
}

/** The HELLO round trip: proves the wire before the editor builds on it,
 *  learns whether the server can save its tree, and settles which Client
 *  (session group) this connection belongs to — `group` 0 asks for a fresh
 *  one, anything else joins that group's state relay. A server that can say
 *  which world it serves (TORIRSMAPED_CAP_WORLD) is asked that too. */
static int
hello(
    struct maped_remote* remote,
    uint32_t role,
    uint32_t group)
{
    uint8_t payload[12];
    uint32_t fact_length = 0;
    const uint8_t* fact;
    int ok;

    hello_payload(payload, role, group);
    fact = request_await(remote, TORIRSMAPED_REQ_HELLO, payload, sizeof(payload), &fact_length);
    if( !fact )
        return 0;
    ok = hello_decode(remote, fact, fact_length);
    reply_done(remote);
    if( !ok || !(remote->capabilities & TORIRSMAPED_CAP_WORLD) )
        return ok;
    fact = request_await(remote, TORIRSMAPED_REQ_WORLD, NULL, 0, &fact_length);
    if( !fact )
        return 0;
    ok = world_decode(remote, fact, fact_length);
    reply_done(remote);
    return ok;
}

#if !defined(TORIRS_MAPED_NO_EMBED)

int
Editor_HostOpenMapEdEmbed(
    struct EditorHost* host,
    const char* content_dir,
    const char* repo_root)
{
    struct maped_remote* remote;

    assert(host);
    assert(content_dir);

#if defined(__EMSCRIPTEN__)
    /* A page has no filesystem: an in-page ToriRSMapEd could not save the
     * content tree, hold its lock, build packs or RUN -- a read-only editor
     * over an empty MEMFS. The web editor is a client of the NATIVE daemon,
     * always (owner, 2026-11-02): the page boots with --maped ws://<its
     * host>:43610/ (src/web/torirs_host.js), and a boot without one ends
     * here, saying how to start it. */
    TORIRS_ERR("editor: the web editor attaches to the native torirsmaped daemon over WebSocket; this "
               "page booted without one (no --maped). Start it: ./launch run osrs243-mapeditor-web\n");
    (void)repo_root;
    (void)remote;
    return 0;
#endif

    remote = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*remote));
    remote->fd = -1;

    remote->embed = ToriRSMapEd_EmbedStart(content_dir, repo_root);
    if( !remote->embed )
    {
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }
    remote->embed_client = 0;

    if( !hello(remote, TORIRSMAPED_ROLE_GENERIC, 0) )
    {
        ToriRSMapEd_EmbedStop(remote->embed);
        ToriRSMapEd_BufFree(&remote->in);
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }

    host->vtable = &remote_vtable;
    host->user_data = remote;
    return 1;
}

int
Editor_HostOpenMapEdEmbedPeer(
    struct EditorHost* host,
    const struct EditorHost* peer,
    int role,
    int join_group)
{
    struct maped_remote* peer_remote;
    struct maped_remote* remote;
    int client_id;

    assert(host);

    peer_remote = as_remote(peer);
    assert(peer_remote->embed);

    client_id = ToriRSMapEd_EmbedConnect(peer_remote->embed);
    if( client_id < 0 )
    {
        TORIRS_LOG("editor: the embedded maped has no free connection\n");
        return 0;
    }

    remote = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*remote));
    remote->fd = -1;
    remote->embed = peer_remote->embed;
    remote->embed_client = client_id;
    remote->borrowed_embed = 1;

    if( !hello(remote, (uint32_t)role, join_group ? peer_remote->client_id : 0) )
    {
        ToriRSMapEd_EmbedDisconnect(remote->embed, client_id);
        ToriRSMapEd_BufFree(&remote->in);
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }

    host->vtable = &remote_vtable;
    host->user_data = remote;
    return 1;
}

#endif /* !TORIRS_MAPED_NO_EMBED */

struct ToriRSMapEd*
Editor_HostMapEdEmbedServer(const struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);

#if !defined(TORIRS_MAPED_NO_EMBED)
    if( remote->embed )
        return ToriRSMapEd_EmbedServer(remote->embed);
#else
    (void)remote;
#endif
    return NULL;
}

#if !defined(__EMSCRIPTEN__)
/** A connected socket to `server_host`:`port`, or -1 (said why). */
static int
tcp_dial(
    const char* server_host,
    int port)
{
    struct addrinfo hints;
    struct addrinfo* found = NULL;
    char port_text[16];
    int fd = -1;

#ifdef _WIN32
    {
        /* Counted by winsock: whoever else in this process started it too. */
        WSADATA data;
        if( WSAStartup(MAKEWORD(2, 2), &data) != 0 )
        {
            TORIRS_ERR("editor: WSAStartup failed: no maped connection\n");
            return -1;
        }
    }
#endif
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(port_text, sizeof(port_text), "%d", port);
    if( getaddrinfo(server_host, port_text, &hints, &found) != 0 || !found )
    {
        TORIRS_ERR("editor: cannot resolve maped host %s\n", server_host);
        return -1;
    }
    for( struct addrinfo* cursor = found; cursor; cursor = cursor->ai_next )
    {
        fd = (int)socket(cursor->ai_family, cursor->ai_socktype, cursor->ai_protocol);
        if( fd < 0 )
            continue;
        if( connect(fd, cursor->ai_addr, (int)cursor->ai_addrlen) == 0 )
            break;
        remote_socket_close(fd);
        fd = -1;
    }
    freeaddrinfo(found);
    if( fd < 0 )
    {
        TORIRS_ERR("editor: cannot connect to maped at %s:%d\n", server_host, port);
        return -1;
    }
    link_nodelay(fd);
    return fd;
}
#endif

int
Editor_HostOpenMapEdTcp(
    struct EditorHost* host,
    const char* server_host,
    int port,
    int role,
    uint32_t join_group)
{
    struct maped_remote* remote;
    int fd;

    assert(host);
    assert(server_host);

    if( port <= 0 )
        port = TORIRSMAPED_DEFAULT_PORT;

#if defined(__EMSCRIPTEN__)
    /* Its HELLO would wait inside this call, which a page cannot do: the
     * window dials with Editor_HostOpenMapEdDialBegin. */
    (void)remote;
    (void)fd;
    (void)role;
    (void)join_group;
    TORIRS_ERR("editor: Editor_HostOpenMapEdTcp waits for HELLO, which a page cannot: dial with "
               "Editor_HostOpenMapEdDialBegin\n");
    return 0;
#else
    fd = tcp_dial(server_host, port);
    if( fd < 0 )
        return 0;
    remote = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*remote));
    remote->fd = fd;

    if( !hello(remote, (uint32_t)role, join_group) )
    {
        remote_socket_close(fd);
        ToriRSMapEd_BufFree(&remote->in);
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }

    host->vtable = &remote_vtable;
    host->user_data = remote;
    return 1;
#endif
}

int
Editor_HostOpenMapEdDialBegin(
    struct EditorHost* host,
    const char* server_host,
    int port,
    int role,
    uint32_t join_group)
{
    struct maped_remote* remote;
    uint8_t payload[12];

    assert(host);
    assert(server_host);

    if( port <= 0 )
        port = TORIRSMAPED_DEFAULT_PORT;
    remote = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*remote));
    assert(remote);
    remote->fd = -1;
#if defined(__EMSCRIPTEN__)
    /* The page's socket to its session service (maped_web_open): opened
     * here, HELLO queued until it is open; nothing is read until a frame
     * pumps. `server_host` is only the label. */
    remote->web_session = maped_web_open(port);
    if( remote->web_session <= 0 )
    {
        TORIRS_ERR("editor: the page reaches no editor server (port %d): open the editor from the session "
                   "service's page (tools/websession/websession.py)\n",
            port);
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }
#else
    remote->fd = tcp_dial(server_host, port);
    if( remote->fd < 0 )
    {
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }
#endif
    hello_payload(payload, (uint32_t)role, join_group);
    remote->hello_ticket =
        request_begin(remote, TORIRSMAPED_REQ_HELLO, payload, sizeof(payload), REMOTE_CONNECT_TIMEOUT_MS, 0);
    if( remote->hello_ticket == 0 )
    {
#if defined(__EMSCRIPTEN__)
        maped_web_close(remote->web_session);
        ToriRSMapEd_BufFree(&remote->web_out);
#else
        remote_socket_close(remote->fd);
#endif
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }
    host->vtable = &remote_vtable;
    host->user_data = remote;
    return 1;
}

/* ------------------------------------------------------------------ */
/* The document and state layer                                        */
/* ------------------------------------------------------------------ */

int
Editor_HostMapEdWritable(const struct EditorHost* host)
{
    return as_remote(host)->writable;
}

const char*
Editor_HostMapEdReadOnlyReason(const struct EditorHost* host)
{
    return as_remote(host)->read_only_reason;
}

uint32_t
Editor_HostMapEdClientId(const struct EditorHost* host)
{
    return as_remote(host)->client_id;
}

int
Editor_HostMapEdWorld(
    const struct EditorHost* host,
    struct EditorHost_World* out)
{
    const struct maped_remote* remote = as_remote(host);

    assert(out);
    if( !remote->world_said )
        return 0;
    *out = remote->world;
    return 1;
}

int
Editor_HostMapEdRevconfigsAsk(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);

    if( !(remote->capabilities & TORIRSMAPED_CAP_REVCONFIGS) )
        return 0;
    return send_intent(remote, TORIRSMAPED_REQ_REVCONFIG_LIST, NULL, 0);
}

int
Editor_HostMapEdRevconfigsTake(
    struct EditorHost* host,
    struct EditorHost_RevconfigList* out)
{
    struct maped_remote* remote = as_remote(host);
    struct stashed_fact* fact;
    struct ToriRSMapEdReader reader;
    uint32_t count;

    assert(out);
    memset(out, 0, sizeof(*out));
    fact = remote->revconfigs;
    if( !fact )
        return 0;
    remote->revconfigs = NULL;
    ToriRSMapEd_ReaderInit(&reader, fact->data, fact->length);
    count = ToriRSMapEd_GetU32(&reader);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct EditorHost_Revconfig row;
        memset(&row, 0, sizeof(row));
        ToriRSMapEd_GetString(&reader, row.name, sizeof(row.name));
        row.kind = (int)ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, row.revision, sizeof(row.revision));
        /* More than the list holds: the rest are not shown, and the log
         * says so once. */
        if( out->count < EDITOR_HOST_REVCONFIGS_MAX )
            out->rows[out->count++] = row;
    }
    ToriMem_Free(ToriMem_Editor(), fact);
    if( reader.bad )
    {
        TORIRS_LOG("editor: dropping a malformed FACT_REVCONFIG_LIST\n");
        memset(out, 0, sizeof(*out));
        return 0;
    }
    if( count > EDITOR_HOST_REVCONFIGS_MAX )
        TORIRS_LOG("editor: the server holds %u revconfigs; the first %d are listed\n", (unsigned)count,
            EDITOR_HOST_REVCONFIGS_MAX);
    return 1;
}

uint32_t
Editor_HostMapEdCapabilities(const struct EditorHost* host)
{
    return as_remote(host)->capabilities;
}

void
Editor_HostDocTextFree(struct EditorHost_DocText* text)
{
    if( !text )
        return;

    Editor_HostBlobFree(&text->parts[0]);
    Editor_HostBlobFree(&text->parts[1]);
    text->part_count = 0;
}

/** FACT_DOC_TEXT into `out_text` (zeroed first); IO_ERROR when malformed. */
static enum EditorHost_Status
doc_text_decode(
    const uint8_t* fact,
    uint32_t fact_length,
    enum Editor_DocKind kind,
    struct EditorHost_DocText* out_text)
{
    struct ToriRSMapEdReader reader;
    enum EditorHost_Status status;
    uint32_t part_count;

    memset(out_text, 0, sizeof(*out_text));
    out_text->kind = kind;
    if( !fact )
        return EDITOR_HOST_IO_ERROR;

    ToriRSMapEd_ReaderInit(&reader, fact, fact_length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    out_text->kind = (enum Editor_DocKind)ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out_text->key, sizeof(out_text->key));
    ToriRSMapEd_GetString(&reader, out_text->storage, sizeof(out_text->storage));
    out_text->dirty = ToriRSMapEd_GetU32(&reader);
    part_count = ToriRSMapEd_GetU32(&reader);
    if( part_count > 2 )
        reader.bad = 1;
    for( uint32_t i = 0; i < part_count && !reader.bad; i++ )
    {
        uint32_t size_plus = ToriRSMapEd_GetU32(&reader);
        uint32_t size = size_plus > 0 ? size_plus - 1 : 0;

        if( reader.bad || reader.length - reader.at < size )
        {
            reader.bad = 1;
            break;
        }
        /* Blob contract: NUL-terminated for the codec, `size` excluding it;
         * absent (size_plus 0) stays NULL. */
        if( size_plus > 0 )
        {
            out_text->parts[i].data = ToriMem_Alloc(ToriMem_Editor(), size + 1);
            memcpy(out_text->parts[i].data, fact + reader.at, size);
            out_text->parts[i].data[size] = '\0';
            out_text->parts[i].size = size;
        }
        reader.at += size;
    }
    out_text->part_count = (int)part_count;
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostDocTextFree(out_text);
        status = EDITOR_HOST_IO_ERROR;
    }
    return status;
}

/** DOC_OPEN's payload: `u32 kind, string key`. */
static void
doc_ref_payload(
    struct ToriRSMapEdBuf* payload,
    enum Editor_DocKind kind,
    const char* key)
{
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, (uint32_t)kind);
    ToriRSMapEd_PutString(payload, key);
}

static enum EditorHost_Status
open_doc(
    struct maped_remote* remote,
    enum Editor_DocKind kind,
    const char* key,
    struct EditorHost_DocText* out_text)
{
    struct ToriRSMapEdBuf payload;
    uint32_t fact_length = 0;
    const uint8_t* fact;
    enum EditorHost_Status status;

    doc_ref_payload(&payload, kind, key);
    fact = request_await(remote, TORIRSMAPED_REQ_DOC_OPEN, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), &fact_length);
    ToriRSMapEd_BufFree(&payload);
    status = doc_text_decode(fact, fact_length, kind, out_text);
    if( fact )
        reply_done(remote);
    return status;
}

enum EditorHost_Status
Editor_HostMapEdDocOpen(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    struct EditorHost_DocText* out_text)
{
    assert(key);
    assert(out_text);
    return open_doc(as_remote(host), kind, key, out_text);
}

/** Send `u32 kind, string key` as `request` and await its FACT_STATUS. */
static enum EditorHost_Status
rpc_doc_ref(
    struct maped_remote* remote,
    uint32_t request,
    enum Editor_DocKind kind,
    const char* key,
    uint32_t* out_extra)
{
    struct ToriRSMapEdBuf payload;
    enum EditorHost_Status status;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)kind);
    ToriRSMapEd_PutString(&payload, key);
    status = rpc_status(
        remote,
        request,
        ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload),
        out_extra);
    ToriRSMapEd_BufFree(&payload);
    return status;
}

enum EditorHost_Status
Editor_HostMapEdDocClose(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key)
{
    assert(key);
    return rpc_doc_ref(as_remote(host), TORIRSMAPED_REQ_DOC_CLOSE, kind, key, NULL);
}

int
Editor_HostMapEdDocCloseSend(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key)
{
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(key);
    doc_ref_payload(&payload, kind, key);
    ticket = request_begin(as_remote(host), TORIRSMAPED_REQ_DOC_CLOSE, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    if( ticket == 0 )
        return 0;
    /* Nobody reads a close's answer: it keeps its place in the queue and is
     * thrown away when it comes. */
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

int
Editor_HostMapEdSave(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key)
{
    uint32_t count = 0;
    enum EditorHost_Status status;

    assert(key);

    status = rpc_doc_ref(as_remote(host), TORIRSMAPED_REQ_SAVE, kind, key, &count);
    if( status != EDITOR_HOST_OK )
        return -1;
    return (int)count;
}

/** DOC_CREATE's payload. */
static void
doc_create_payload(
    struct ToriRSMapEdBuf* payload,
    const struct EditorHost_DocCreate* request)
{
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, (uint32_t)request->kind);
    ToriRSMapEd_PutString(payload, request->key);
    ToriRSMapEd_PutString(payload, request->storage);
    ToriRSMapEd_PutU32(payload, (uint32_t)request->template_kind
                                    | (request->join_stroke ? TORIRSMAPED_DOC_CREATE_IN_STROKE : 0u));
    ToriRSMapEd_PutString(payload, request->source_key);
    ToriRSMapEd_PutU32(payload, (uint32_t)request->fill_height);
    ToriRSMapEd_PutU32(payload, (uint32_t)request->fill_underlay);
}

/** SAVE_AS's payload. */
static void
save_as_payload(
    struct ToriRSMapEdBuf* payload,
    enum Editor_DocKind kind,
    const char* key,
    const char* new_key)
{
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, (uint32_t)kind);
    ToriRSMapEd_PutString(payload, key);
    ToriRSMapEd_PutString(payload, new_key);
}

uint32_t
Editor_HostMapEdDocCreateBegin(
    struct EditorHost* host,
    const struct EditorHost_DocCreate* request)
{
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(request);
    doc_create_payload(&payload, request);
    ticket = request_begin(as_remote(host), TORIRSMAPED_REQ_DOC_CREATE, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

uint32_t
Editor_HostMapEdSaveAsBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    const char* new_key)
{
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(key);
    assert(new_key);
    save_as_payload(&payload, kind, key, new_key);
    ticket = request_begin(as_remote(host), TORIRSMAPED_REQ_SAVE_AS, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

enum EditorHost_Status
Editor_HostMapEdDocCreate(
    struct EditorHost* host,
    const struct EditorHost_DocCreate* request)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    enum EditorHost_Status status;

    assert(request);

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)request->kind);
    ToriRSMapEd_PutString(&payload, request->key);
    ToriRSMapEd_PutString(&payload, request->storage);
    ToriRSMapEd_PutU32(&payload, (uint32_t)request->template_kind
                                     | (request->join_stroke ? TORIRSMAPED_DOC_CREATE_IN_STROKE : 0u));
    ToriRSMapEd_PutString(&payload, request->source_key);
    ToriRSMapEd_PutU32(&payload, (uint32_t)request->fill_height);
    ToriRSMapEd_PutU32(&payload, (uint32_t)request->fill_underlay);
    status = rpc_status(
        remote,
        TORIRSMAPED_REQ_DOC_CREATE,
        ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload),
        NULL);
    ToriRSMapEd_BufFree(&payload);
    return status;
}

enum EditorHost_Status
Editor_HostMapEdSaveAs(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key,
    const char* new_key,
    int* out_id)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    enum EditorHost_Status status;
    uint32_t id = 0;

    assert(key);
    assert(new_key);

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)kind);
    ToriRSMapEd_PutString(&payload, key);
    ToriRSMapEd_PutString(&payload, new_key);
    status = rpc_status(
        remote,
        TORIRSMAPED_REQ_SAVE_AS,
        ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload),
        &id);
    ToriRSMapEd_BufFree(&payload);
    if( out_id )
        *out_id = status == EDITOR_HOST_OK ? (int)id : -1;
    return status;
}

enum EditorHost_Status
Editor_HostMapEdSquareOpen(
    struct EditorHost* host,
    int map_x,
    int map_z,
    struct EditorHost_Blob* out_jm2,
    struct EditorHost_Blob* out_jl2,
    int* out_dirty_map,
    int* out_dirty_loc)
{
    struct maped_remote* remote = as_remote(host);
    uint8_t payload[8];
    uint32_t fact_length = 0;
    const uint8_t* fact;
    enum EditorHost_Status status;

    assert(out_jm2);
    assert(out_jl2);
    assert(out_dirty_map);
    assert(out_dirty_loc);

    out_jm2->data = NULL;
    out_jm2->size = 0;
    out_jl2->data = NULL;
    out_jl2->size = 0;
    *out_dirty_map = 0;
    *out_dirty_loc = 0;

    ToriRSMapEd_WriteU32(payload, (uint32_t)map_x);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)map_z);
    fact = request_await(remote, TORIRSMAPED_REQ_SQUARE_OPEN, payload, sizeof(payload), &fact_length);
    if( !fact || fact_length < 28 )
    {
        if( fact )
            reply_done(remote);
        return EDITOR_HOST_IO_ERROR;
    }
    status = (enum EditorHost_Status)ToriRSMapEd_ReadU32(fact);
    *out_dirty_map = (int)ToriRSMapEd_ReadU32(fact + 12);
    *out_dirty_loc = (int)ToriRSMapEd_ReadU32(fact + 16);
    if( !decode_two_blobs(fact, fact_length, 20, out_jm2, out_jl2) )
        status = EDITOR_HOST_IO_ERROR;
    reply_done(remote);
    return status;
}

enum EditorHost_Status
Editor_HostMapEdCmd(
    struct EditorHost* host,
    const struct Editor_Cmd* command)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    enum EditorHost_Status status;

    assert(command);

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_CmdEncode(command, &payload);
    status = rpc_status(
        remote,
        TORIRSMAPED_REQ_CMD,
        ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload),
        NULL);
    ToriRSMapEd_BufFree(&payload);
    return status;
}

static int
history_request(
    struct EditorHost* host,
    uint32_t request)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t count = 0;

    if( rpc_status(remote, request, NULL, 0, &count) != EDITOR_HOST_OK )
        return 0;
    return (int)count;
}

int
Editor_HostMapEdUndo(struct EditorHost* host)
{
    return history_request(host, TORIRSMAPED_REQ_UNDO);
}

int
Editor_HostMapEdRedo(struct EditorHost* host)
{
    return history_request(host, TORIRSMAPED_REQ_REDO);
}

enum EditorHost_Status
Editor_HostMapEdStroke(
    struct EditorHost* host,
    int begin)
{
    struct maped_remote* remote = as_remote(host);
    uint8_t payload[4];

    ToriRSMapEd_WriteU32(payload, (uint32_t)begin);
    return rpc_status(remote, TORIRSMAPED_REQ_STROKE, payload, sizeof(payload), NULL);
}

int
Editor_HostMapEdSaveAll(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t count = 0;
    enum EditorHost_Status status =
        rpc_status(remote, TORIRSMAPED_REQ_SAVE_ALL, NULL, 0, &count);

    if( status == EDITOR_HOST_LOCKED )
        return -1;
    if( status != EDITOR_HOST_OK )
        return -1;
    return (int)count;
}

int
Editor_HostMapEdStateSet(
    struct EditorHost* host,
    uint32_t key,
    const int32_t* values,
    int count)
{
    struct maped_remote* remote = as_remote(host);
    uint8_t payload[8 + 4 * TORIRSMAPED_STATE_VALUES_MAX];

    assert(values || count == 0);
    assert(count >= 0);
    assert(count <= TORIRSMAPED_STATE_VALUES_MAX);

    ToriRSMapEd_WriteU32(payload, key);
    ToriRSMapEd_WriteU32(payload + 4, (uint32_t)count);
    for( int i = 0; i < count; i++ )
        ToriRSMapEd_WriteU32(payload + 8 + (uint32_t)i * 4, (uint32_t)values[i]);
    /* Fire and forget: the echo arrives as a FACT_STATE broadcast. */
    return send_intent(remote, TORIRSMAPED_REQ_STATE_SET, payload, 8 + (uint32_t)count * 4);
}

int
Editor_HostMapEdStateSync(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t count = 0;

    /* The replayed FACT_STATEs are broadcasts by type, so await_reply stashes
     * each one on the way to the status frame — DrainFacts then delivers
     * them, which is exactly the path a live change takes. */
    if( rpc_status(remote, TORIRSMAPED_REQ_STATE_SYNC, NULL, 0, &count) != EDITOR_HOST_OK )
        return -1;
    return (int)count;
}

enum EditorHost_Status
Editor_HostMapEdSpawnView(
    struct EditorHost* host,
    const int32_t* camera,
    int* out_pid)
{
    struct maped_remote* remote = as_remote(host);
    uint8_t payload[4 * TORIRSMAPED_CAMERA_VALUES];
    uint32_t pid = 0;
    enum EditorHost_Status status;

    assert(camera);
    assert(out_pid);
    for( int i = 0; i < TORIRSMAPED_CAMERA_VALUES; i++ )
        ToriRSMapEd_WriteU32(payload + 4 * i, (uint32_t)camera[i]);
    status = rpc_status(remote, TORIRSMAPED_REQ_SPAWN_VIEW, payload, sizeof(payload), &pid);
    *out_pid = (int)pid;
    return status;
}

int
Editor_HostMapEdLiveSend(struct EditorHost* host, uint32_t type, const uint8_t* payload, uint32_t length)
{
    struct maped_remote* remote = as_remote(host);
    assert(payload || length == 0);
    /* Only the live-editor's requests ride this: anything else has its own
     * call that awaits its answer. */
    assert(type >= TORIRSMAPED_REQ_LIVE_RANGE_FIRST);
    assert(type <= TORIRSMAPED_REQ_LIVE_RANGE_LAST);
    return send_intent(remote, type, payload, length);
}

/** Pop the oldest kept fact of one queue into the caller's copy. */
static int
kept_take(struct stashed_fact** head, struct stashed_fact** tail, uint32_t* out_type, uint8_t** out_body,
    uint32_t* out_length)
{
    struct stashed_fact* fact = *head;
    if( !fact )
        return 0;
    *head = fact->next;
    if( !*head )
        *tail = NULL;
    *out_type = fact->type;
    *out_length = fact->length;
    *out_body = ToriMem_Alloc(ToriMem_Editor(), fact->length ? fact->length : 1);
    assert(*out_body);
    if( fact->length > 0 )
        memcpy(*out_body, fact->data, fact->length);
    ToriMem_Free(ToriMem_Editor(), fact);
    return 1;
}

/*
 * The Accounts requests have no answer frame: what they make (a list, a
 * view, a status) is broadcast as facts, to the asker among others. So that
 * "nothing asked of the server is unanswered" (Editor_HostMapEdLinkBusy, the
 * agent's `wait until=settled`) is exact for them too, each is followed by a
 * FENCE: a request with an answer and no effect (DOC_CLOSE of no document,
 * answered ABSENT), which the server answers after it has handled the
 * Accounts request before it -- so when the fence's answer is in, every fact
 * that request sent this connection is in front of it. The wire is unchanged,
 * and any server answers it. (A change the game server makes later, an edit
 * of an online player, comes when it comes: no request waits for it.)
 */
static void
accounts_fence(struct maped_remote* remote)
{
    uint8_t payload[8];
    uint32_t ticket;
    struct remote_pending* record;

    ToriRSMapEd_WriteU32(payload, (uint32_t)EDITOR_DOC_TEXT);
    ToriRSMapEd_WriteU32(payload + 4, 0); /* the empty key: no document */
    ticket = request_begin(remote, TORIRSMAPED_REQ_DOC_CLOSE, payload, sizeof(payload), REMOTE_OP_TIMEOUT_MS, 0);
    if( ticket == 0 || ticket == REMOTE_TICKET_NONE )
        return;
    record = pending_find(remote, ticket);
    assert(record);
    record->fence = 1;
    remote->fences++;
}

int
Editor_HostMapEdAccountsSend(struct EditorHost* host, uint32_t type, const uint8_t* payload, uint32_t length)
{
    struct maped_remote* remote = as_remote(host);
    int sent;
    assert(payload || length == 0);
    assert(type >= TORIRSMAPED_REQ_ACCOUNTS_RANGE_FIRST);
    assert(type <= TORIRSMAPED_REQ_ACCOUNTS_RANGE_LAST);
    sent = send_intent(remote, type, payload, length);
    if( sent )
        accounts_fence(remote);
    return sent;
}

int
Editor_HostMapEdAccountsTake(struct EditorHost* host, uint32_t* out_type, uint8_t** out_body, uint32_t* out_length)
{
    struct maped_remote* remote = as_remote(host);
    assert(out_type);
    assert(out_body);
    assert(out_length);
    return kept_take(&remote->accounts_head, &remote->accounts_tail, out_type, out_body, out_length);
}

int
Editor_HostMapEdLiveTake(struct EditorHost* host, uint32_t* out_type, uint8_t** out_body, uint32_t* out_length)
{
    struct maped_remote* remote = as_remote(host);
    struct stashed_fact* fact;
    assert(out_type);
    assert(out_body);
    assert(out_length);
    fact = remote->live_head;
    if( !fact )
        return 0;
    remote->live_head = fact->next;
    if( !remote->live_head )
        remote->live_tail = NULL;
    /* The fact's own allocation carries the body: hand back a copy the
     * caller frees, and free the record. */
    *out_type = fact->type;
    *out_length = fact->length;
    *out_body = ToriMem_Alloc(ToriMem_Editor(), fact->length ? fact->length : 1);
    assert(*out_body);
    if( fact->length > 0 )
        memcpy(*out_body, fact->data, fact->length);
    ToriMem_Free(ToriMem_Editor(), fact);
    return 1;
}

/* ------------------------------------------------------------------ */
/* The catalog                                                         */
/* ------------------------------------------------------------------ */

/*
 * Each answer is decoded into ONE allocation: the arrays first (sized from
 * bounds the payload length gives — a wire string costs at least four bytes,
 * so no count can exceed length / its minimum encoding), then the strings,
 * NUL-terminated (a string never grows: `u32 len, bytes` becomes
 * `bytes, NUL`). A hostile count past those bounds is malformed, not an
 * allocation request.
 */

struct catalog_arena
{
    char* at;
    char* end;
};

static const char*
arena_string(
    struct ToriRSMapEdReader* reader,
    struct catalog_arena* arena)
{
    uint32_t length = 0;
    const uint8_t* bytes = ToriRSMapEd_GetBytes(reader, &length);
    char* text;
    if( !bytes || (size_t)(arena->end - arena->at) < (size_t)length + 1 )
    {
        reader->bad = 1;
        return "";
    }
    text = arena->at;
    memcpy(text, bytes, length);
    text[length] = '\0';
    arena->at += length + 1;
    return text;
}

/** Send `payload` as `request` and await `fact`; NULL when the link failed. */
static const uint8_t*
catalog_rpc(
    struct maped_remote* remote,
    uint32_t request,
    struct ToriRSMapEdBuf* payload,
    uint32_t fact,
    uint32_t* out_length)
{
    const uint8_t* answer = request_await(
        remote, request, ToriRSMapEd_BufPeek(payload), (uint32_t)ToriRSMapEd_BufAvailable(payload), out_length);
    assert(reply_type_for(request) == fact);
    (void)fact;
    ToriRSMapEd_BufFree(payload);
    return answer;
}

/** CATALOG_QUERY's payload, the PROGRESS flag dropped for a server that does
 *  not read it; answers the flags actually sent. */
static uint32_t
catalog_query_payload(
    struct maped_remote* remote,
    struct ToriRSMapEdBuf* payload,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size)
{
    /* PROGRESS goes only to a server that reads it: an older one would
     * answer the v2 payload, which has no tail to read. */
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_PROGRESS) )
        flags &= ~(uint32_t)TORIRSMAPED_CATALOG_PROGRESS;
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, kind);
    ToriRSMapEd_PutString(payload, filter);
    ToriRSMapEd_PutU32(payload, flags);
    ToriRSMapEd_PutU32(payload, page);
    ToriRSMapEd_PutU32(payload, page_size);
    return flags;
}

/** FACT_CATALOG_PAGE into `out_page` (zeroed first); `flags` are the ones
 *  the query was sent with. */
static enum EditorHost_Status
catalog_page_decode(
    const uint8_t* fact,
    uint32_t length,
    uint32_t flags,
    struct EditorHost_CatalogPage* out_page)
{
    struct ToriRSMapEdReader reader;
    struct catalog_arena arena;
    uint32_t rows;
    size_t field_bound;
    struct EditorHost_CatalogField* fields;
    int field_at = 0;
    enum EditorHost_Status status;
    char* mem;

    memset(out_page, 0, sizeof(*out_page));
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    ToriRSMapEd_ReaderInit(&reader, fact, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    out_page->total = ToriRSMapEd_GetU32(&reader);
    out_page->page = ToriRSMapEd_GetU32(&reader);
    out_page->page_size = ToriRSMapEd_GetU32(&reader);
    rows = ToriRSMapEd_GetU32(&reader);
    /* a row is at least 24 bytes, a field at least 8 */
    if( reader.bad || rows > length / 24 )
    {
        memset(out_page, 0, sizeof(*out_page));
        return EDITOR_HOST_IO_ERROR;
    }
    field_bound = length / 8;
    mem = ToriMem_Alloc(ToriMem_Editor(),
        (size_t)rows * sizeof(*out_page->rows) + field_bound * sizeof(*fields) + length + 1);
    assert(mem);
    out_page->storage = mem;
    out_page->rows = (struct EditorHost_CatalogRow*)mem;
    fields = (struct EditorHost_CatalogField*)(mem + (size_t)rows * sizeof(*out_page->rows));
    arena.at = (char*)(fields + field_bound);
    arena.end = arena.at + length + 1;

    for( uint32_t i = 0; i < rows && !reader.bad; i++ )
    {
        struct EditorHost_CatalogRow* row = &out_page->rows[i];
        uint32_t count;
        row->kind = ToriRSMapEd_GetU32(&reader);
        row->id = (int32_t)ToriRSMapEd_GetU32(&reader);
        row->name = arena_string(&reader, &arena);
        row->display = arena_string(&reader, &arena);
        row->provenance = ToriRSMapEd_GetU32(&reader);
        count = ToriRSMapEd_GetU32(&reader);
        if( reader.bad || count > field_bound - (size_t)field_at )
        {
            reader.bad = 1;
            break;
        }
        row->fields = fields + field_at;
        row->field_count = (int)count;
        for( uint32_t f = 0; f < count; f++ )
        {
            fields[field_at].key = arena_string(&reader, &arena);
            fields[field_at].value = arena_string(&reader, &arena);
            field_at++;
        }
    }
    out_page->row_count = (int)rows;
    if( flags & TORIRSMAPED_CATALOG_PROGRESS )
    {
        /* The v3 tail (torirs_maped_catalog.h). */
        out_page->page_flags = ToriRSMapEd_GetU32(&reader);
        out_page->progress_done = ToriRSMapEd_GetU32(&reader);
        out_page->progress_total = ToriRSMapEd_GetU32(&reader);
    }
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostCatalogPageFree(out_page);
        return EDITOR_HOST_IO_ERROR;
    }
    return status;
}

enum EditorHost_Status
Editor_HostMapEdCatalogQuery(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    const uint8_t* fact;
    uint32_t length = 0;
    enum EditorHost_Status status;

    assert(filter);
    assert(out_page);
    memset(out_page, 0, sizeof(*out_page));
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return EDITOR_HOST_UNSUPPORTED;
    flags = catalog_query_payload(remote, &payload, kind, filter, flags, page, page_size);
    fact = catalog_rpc(remote, TORIRSMAPED_REQ_CATALOG_QUERY, &payload, TORIRSMAPED_FACT_CATALOG_PAGE, &length);
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    status = catalog_page_decode(fact, length, flags, out_page);
    reply_done(remote);
    return status;
}

void
Editor_HostCatalogPageFree(struct EditorHost_CatalogPage* page)
{
    if( !page )
        return;
    ToriMem_Free(ToriMem_Editor(), page->storage);
    memset(page, 0, sizeof(*page));
}

static struct remote_pending*
caller_record(
    struct maped_remote* remote,
    uint32_t ticket);

/** FACT_CATALOG_RECORD into `out_record` (zeroed first); `flags` are the
 *  ones the request was sent with (the NOWAIT tail). */
static enum EditorHost_Status
catalog_record_decode(
    const uint8_t* fact,
    uint32_t length,
    uint32_t flags,
    struct EditorHost_CatalogRecord* out_record)
{
    struct ToriRSMapEdReader reader;
    struct catalog_arena arena;
    uint32_t count;
    enum EditorHost_Status status;
    char* mem;
    size_t source_bound;
    size_t field_bound;

    memset(out_record, 0, sizeof(*out_record));
    if( !fact )
        return EDITOR_HOST_IO_ERROR;

    /* a source is at least 12 bytes, a field at least 20 */
    source_bound = length / 12;
    field_bound = length / 20;
    mem = ToriMem_Alloc(ToriMem_Editor(), source_bound * sizeof(*out_record->sources)
                                              + field_bound * sizeof(*out_record->fields) + length + 1);
    assert(mem);
    out_record->storage = mem;
    out_record->sources = (struct EditorHost_CatalogSource*)mem;
    out_record->fields =
        (struct EditorHost_CatalogRecordField*)(mem + source_bound * sizeof(*out_record->sources));
    arena.at = (char*)(out_record->fields + field_bound);
    arena.end = arena.at + length + 1;

    ToriRSMapEd_ReaderInit(&reader, fact, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    out_record->kind = ToriRSMapEd_GetU32(&reader);
    out_record->id = (int32_t)ToriRSMapEd_GetU32(&reader);
    out_record->name = arena_string(&reader, &arena);
    out_record->display = arena_string(&reader, &arena);
    out_record->provenance = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    if( count > source_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        out_record->sources[i].path = arena_string(&reader, &arena);
        uint32_t const provenance = ToriRSMapEd_GetU32(&reader);
        out_record->sources[i].provenance = provenance & ~TORIRSMAPED_CATALOG_SOURCE_SHARED;
        out_record->sources[i].shared = (provenance & TORIRSMAPED_CATALOG_SOURCE_SHARED) != 0;
        out_record->sources[i].line = ToriRSMapEd_GetU32(&reader);
    }
    out_record->source_count = reader.bad ? 0 : (int)count;
    count = ToriRSMapEd_GetU32(&reader);
    if( count > field_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct EditorHost_CatalogRecordField* field = &out_record->fields[i];
        uint32_t source;
        uint32_t old_source;
        field->key = arena_string(&reader, &arena);
        field->value = arena_string(&reader, &arena);
        source = ToriRSMapEd_GetU32(&reader);
        field->overridden_value = arena_string(&reader, &arena);
        old_source = ToriRSMapEd_GetU32(&reader);
        field->source = source < (uint32_t)out_record->source_count ? (int)source : -1;
        field->overridden_source =
            old_source < (uint32_t)out_record->source_count ? (int)old_source : -1;
        if( field->overridden_source < 0 && !field->overridden_value[0] )
            field->overridden_value = NULL;
    }
    out_record->field_count = reader.bad ? 0 : (int)count;
    if( flags & TORIRSMAPED_CATALOG_RECORD_NOWAIT )
    {
        out_record->progress_done = ToriRSMapEd_GetU32(&reader);
        out_record->progress_total = ToriRSMapEd_GetU32(&reader);
    }
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostCatalogRecordFree(out_record);
        return EDITOR_HOST_IO_ERROR;
    }
    return status;
}

/** CATALOG_RECORD's payload; NOWAIT goes only to a server that reads it.
 *  Answers the flags actually sent. */
static uint32_t
catalog_record_payload(
    struct maped_remote* remote,
    struct ToriRSMapEdBuf* payload,
    uint32_t kind,
    int32_t id,
    const char* name,
    uint32_t flags)
{
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_RECORD_NOWAIT) )
        flags = 0;
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, kind);
    ToriRSMapEd_PutU32(payload, (uint32_t)id);
    ToriRSMapEd_PutString(payload, name);
    if( flags )
        ToriRSMapEd_PutU32(payload, flags);
    return flags;
}

static enum EditorHost_Status
catalog_record_sync(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    uint32_t flags,
    struct EditorHost_CatalogRecord* out_record)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    const uint8_t* fact;
    uint32_t length = 0;
    enum EditorHost_Status status;

    assert(name);
    assert(out_record);
    memset(out_record, 0, sizeof(*out_record));
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return EDITOR_HOST_UNSUPPORTED;
    flags = catalog_record_payload(remote, &payload, kind, id, name, flags);
    fact = catalog_rpc(remote, TORIRSMAPED_REQ_CATALOG_RECORD, &payload, TORIRSMAPED_FACT_CATALOG_RECORD, &length);
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    status = catalog_record_decode(fact, length, flags, out_record);
    reply_done(remote);
    return status;
}

enum EditorHost_Status
Editor_HostMapEdCatalogRecord(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record)
{
    return catalog_record_sync(host, kind, id, name, 0, out_record);
}

enum EditorHost_Status
Editor_HostMapEdCatalogRecordNoWait(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record)
{
    return catalog_record_sync(host, kind, id, name, TORIRSMAPED_CATALOG_RECORD_NOWAIT, out_record);
}

uint32_t
Editor_HostMapEdCatalogRecordBegin(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    uint32_t flags;
    uint32_t ticket;

    assert(name);
    assert(remote->capabilities & TORIRSMAPED_CAP_CATALOG);
    flags = catalog_record_payload(remote, &payload, kind, id, name, TORIRSMAPED_CATALOG_RECORD_NOWAIT);
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_RECORD, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, flags);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

int
Editor_HostMapEdCatalogRecordTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogRecord* out_record)
{
    struct remote_pending* record;

    assert(out_status);
    assert(out_record);
    if( ticket == 0 )
    {
        memset(out_record, 0, sizeof(*out_record));
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(as_remote(host), ticket);
    assert(record->request == TORIRSMAPED_REQ_CATALOG_RECORD);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = catalog_record_decode(
        record->state == EDITOR_HOST_REQUEST_DONE ? record->reply : NULL, record->reply_length, record->aux, out_record);
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

/** FACT_CATALOG_USES into `out_uses` (zeroed first). */
static enum EditorHost_Status
catalog_uses_decode(
    const uint8_t* fact,
    uint32_t length,
    struct EditorHost_CatalogUses* out_uses)
{
    struct ToriRSMapEdReader reader;
    struct catalog_arena arena;
    uint32_t count;
    enum EditorHost_Status status;
    char* mem;
    size_t row_bound;
    char ignored[256];

    memset(out_uses, 0, sizeof(*out_uses));
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    /* a row is at least 20 bytes */
    row_bound = length / 20;
    mem = ToriMem_Alloc(ToriMem_Editor(), row_bound * sizeof(*out_uses->rows) + length + 1);
    assert(mem);
    out_uses->storage = mem;
    out_uses->rows = (struct EditorHost_CatalogUse*)mem;
    arena.at = mem + row_bound * sizeof(*out_uses->rows);
    arena.end = arena.at + length + 1;

    ToriRSMapEd_ReaderInit(&reader, fact, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    out_uses->kind = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, ignored, sizeof(ignored));
    out_uses->next_cursor = ToriRSMapEd_GetU32(&reader);
    out_uses->files_done = ToriRSMapEd_GetU32(&reader);
    out_uses->files_total = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    if( count > row_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct EditorHost_CatalogUse* row = &out_uses->rows[i];
        row->use = ToriRSMapEd_GetU32(&reader);
        row->path = arena_string(&reader, &arena);
        row->line = ToriRSMapEd_GetU32(&reader);
        row->count = ToriRSMapEd_GetU32(&reader);
        row->text = arena_string(&reader, &arena);
    }
    out_uses->row_count = reader.bad ? 0 : (int)count;
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostCatalogUsesFree(out_uses);
        return EDITOR_HOST_IO_ERROR;
    }
    return status;
}

static void
catalog_uses_payload(
    struct ToriRSMapEdBuf* payload,
    uint32_t kind,
    const char* name,
    uint32_t cursor)
{
    memset(payload, 0, sizeof(*payload));
    ToriRSMapEd_PutU32(payload, kind);
    ToriRSMapEd_PutString(payload, name);
    ToriRSMapEd_PutU32(payload, cursor);
}

enum EditorHost_Status
Editor_HostMapEdCatalogUses(
    struct EditorHost* host,
    uint32_t kind,
    const char* name,
    uint32_t cursor,
    struct EditorHost_CatalogUses* out_uses)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    const uint8_t* fact;
    uint32_t length = 0;
    enum EditorHost_Status status;

    assert(name);
    assert(out_uses);
    memset(out_uses, 0, sizeof(*out_uses));
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_USES) )
        return EDITOR_HOST_UNSUPPORTED;
    catalog_uses_payload(&payload, kind, name, cursor);
    fact = catalog_rpc(remote, TORIRSMAPED_REQ_CATALOG_USES, &payload, TORIRSMAPED_FACT_CATALOG_USES, &length);
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    status = catalog_uses_decode(fact, length, out_uses);
    reply_done(remote);
    return status;
}

uint32_t
Editor_HostMapEdCatalogUsesBegin(
    struct EditorHost* host,
    uint32_t kind,
    const char* name,
    uint32_t cursor)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(name);
    assert(remote->capabilities & TORIRSMAPED_CAP_CATALOG_USES);
    catalog_uses_payload(&payload, kind, name, cursor);
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_USES, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

int
Editor_HostMapEdCatalogUsesTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogUses* out_uses)
{
    struct remote_pending* record;

    assert(out_status);
    assert(out_uses);
    if( ticket == 0 )
    {
        memset(out_uses, 0, sizeof(*out_uses));
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(as_remote(host), ticket);
    assert(record->request == TORIRSMAPED_REQ_CATALOG_USES);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = catalog_uses_decode(
        record->state == EDITOR_HOST_REQUEST_DONE ? record->reply : NULL, record->reply_length, out_uses);
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

void
Editor_HostCatalogUsesFree(struct EditorHost_CatalogUses* uses)
{
    if( !uses )
        return;
    ToriMem_Free(ToriMem_Editor(), uses->storage);
    memset(uses, 0, sizeof(*uses));
}

void
Editor_HostCatalogRecordFree(struct EditorHost_CatalogRecord* record)
{
    if( !record )
        return;
    ToriMem_Free(ToriMem_Editor(), record->storage);
    memset(record, 0, sizeof(*record));
}

/** FACT_CATALOG_SQUARES / _CHANGED into `out`. Returns the fact's status,
 *  or EDITOR_HOST_IO_ERROR (and `out` empty) when it is malformed. */
static enum EditorHost_Status
decode_catalog_squares(
    const uint8_t* body,
    uint32_t length,
    struct EditorHost_CatalogSquares* out)
{
    struct ToriRSMapEdReader reader;
    struct catalog_arena arena;
    enum EditorHost_Status status;
    uint32_t count;
    char* mem;
    const char** storages;
    struct EditorHost_CatalogArea* areas;
    struct EditorHost_CatalogSquare* squares;
    int* area_ids;
    int area_at = 0;
    /* a storage is >= 4 bytes, an area >= 12, a square >= 32 (36 with its
     * loc_count), an area id 4 */
    size_t storage_bound = length / 4;
    size_t area_bound = length / 12;
    size_t square_bound = length / 32;
    size_t id_bound = length / 4;

    memset(out, 0, sizeof(*out));
    mem = ToriMem_Alloc(ToriMem_Editor(), storage_bound * sizeof(*storages)
                                              + area_bound * sizeof(*areas)
                                              + square_bound * sizeof(*squares)
                                              + id_bound * sizeof(*area_ids) + length + 1);
    assert(mem);
    storages = (const char**)mem;
    areas = (struct EditorHost_CatalogArea*)(storages + storage_bound);
    squares = (struct EditorHost_CatalogSquare*)(areas + area_bound);
    area_ids = (int*)(squares + square_bound);
    arena.at = (char*)(area_ids + id_bound);
    arena.end = arena.at + length + 1;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    if( status != EDITOR_HOST_OK )
    {
        /* BUSY (the index still building): empty lists follow. */
        ToriMem_Free(ToriMem_Editor(), mem);
        memset(out, 0, sizeof(*out));
        return status;
    }
    count = ToriRSMapEd_GetU32(&reader);
    if( count > storage_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
        storages[i] = arena_string(&reader, &arena);
    out->storage_count = (int)count;
    count = ToriRSMapEd_GetU32(&reader);
    if( count > area_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        areas[i].internal_name = arena_string(&reader, &arena);
        areas[i].display_name = arena_string(&reader, &arena);
        areas[i].is_main = (int)ToriRSMapEd_GetU32(&reader);
    }
    out->area_count = (int)count;
    count = ToriRSMapEd_GetU32(&reader);
    if( count > square_bound )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct EditorHost_CatalogSquare* sq = &squares[i];
        uint32_t storage;
        uint32_t primary;
        uint32_t area_n;
        sq->map_x = (int32_t)ToriRSMapEd_GetU32(&reader);
        sq->map_z = (int32_t)ToriRSMapEd_GetU32(&reader);
        storage = ToriRSMapEd_GetU32(&reader);
        sq->flags = ToriRSMapEd_GetU32(&reader);
        sq->spawn_count = (int)ToriRSMapEd_GetU32(&reader);
        sq->rgb = ToriRSMapEd_GetU32(&reader);
        primary = ToriRSMapEd_GetU32(&reader);
        area_n = ToriRSMapEd_GetU32(&reader);
        if( storage >= (uint32_t)out->storage_count || area_n > id_bound - (size_t)area_at
            || (primary != TORIRSMAPED_CATALOG_NO_AREA && primary >= (uint32_t)out->area_count) )
        {
            reader.bad = 1;
            break;
        }
        sq->storage = (int)storage;
        sq->primary_area = primary == TORIRSMAPED_CATALOG_NO_AREA ? -1 : (int)primary;
        sq->areas = area_ids + area_at;
        sq->area_count = (int)area_n;
        for( uint32_t a = 0; a < area_n; a++ )
        {
            uint32_t area = ToriRSMapEd_GetU32(&reader);
            if( area >= (uint32_t)out->area_count )
                reader.bad = 1;
            area_ids[area_at++] = (int)area;
        }
        /* The row says whether it carries the count (a server with
         * TORIRSMAPED_CAP_CATALOG_SQUARE_LOCS that was asked for it); the
         * bit is wire framing, not a square fact, so it does not reach
         * `flags`. A v2 row leaves loc_count 0. */
        sq->loc_count = 0;
        if( sq->flags & TORIRSMAPED_SQUARE_LOC_COUNT )
        {
            sq->flags &= ~(uint32_t)TORIRSMAPED_SQUARE_LOC_COUNT;
            sq->loc_count = (int)ToriRSMapEd_GetU32(&reader);
        }
    }
    out->square_count = (int)count;
    out->storages = storages;
    out->areas = areas;
    out->squares = squares;
    out->storage_mem = mem;
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostCatalogSquaresFree(out);
        return EDITOR_HOST_IO_ERROR;
    }
    return status;
}

enum EditorHost_Status
Editor_HostMapEdCatalogSquares(
    struct EditorHost* host,
    struct EditorHost_CatalogSquares* out_atlas)
{
    return Editor_HostMapEdCatalogSquaresFlags(host, 0, out_atlas);
}

/** CATALOG_SQUARES' body for this server (see the flags note inside). */
static void
catalog_squares_payload(
    struct maped_remote* remote,
    struct ToriRSMapEdBuf* payload,
    uint32_t flags)
{
    memset(payload, 0, sizeof(*payload));
    /* The flags go only to a server that reads them: an older one takes an
     * empty body and ends a session that sends anything else. The loc counts
     * whenever the server offers them; NOWAIT (answered BUSY while the warm
     * build runs) when the caller asked and the server knows it. */
    if( remote->capabilities & TORIRSMAPED_CAP_CATALOG_SQUARE_LOCS )
        flags |= TORIRSMAPED_CATALOG_SQUARES_LOCS;
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_SQUARES_NOWAIT) )
        flags &= ~(uint32_t)TORIRSMAPED_CATALOG_SQUARES_NOWAIT;
    if( flags )
        ToriRSMapEd_PutU32(payload, flags);
}

enum EditorHost_Status
Editor_HostMapEdCatalogSquaresFlags(
    struct EditorHost* host,
    uint32_t flags,
    struct EditorHost_CatalogSquares* out_atlas)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    const uint8_t* fact;
    uint32_t length = 0;
    enum EditorHost_Status status;

    assert(out_atlas);
    memset(out_atlas, 0, sizeof(*out_atlas));
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return EDITOR_HOST_UNSUPPORTED;

    catalog_squares_payload(remote, &payload, flags);
    fact = catalog_rpc(remote, TORIRSMAPED_REQ_CATALOG_SQUARES, &payload,
        TORIRSMAPED_FACT_CATALOG_SQUARES, &length);
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    status = decode_catalog_squares(fact, length, out_atlas);
    reply_done(remote);
    return status;
}

int
Editor_HostMapEdCatalogSquaresChanged(
    struct EditorHost* host,
    struct EditorHost_CatalogSquares* out_atlas)
{
    struct maped_remote* remote = as_remote(host);
    struct stashed_fact* fact;
    enum EditorHost_Status status;

    assert(out_atlas);
    memset(out_atlas, 0, sizeof(*out_atlas));
    fact = remote->atlas_changed;
    if( !fact )
        return 0;
    remote->atlas_changed = NULL;
    status = decode_catalog_squares(fact->data, fact->length, out_atlas);
    ToriMem_Free(ToriMem_Editor(), fact);
    if( status == EDITOR_HOST_IO_ERROR )
    {
        TORIRS_LOG("editor: dropping a malformed FACT_CATALOG_SQUARES_CHANGED\n");
        return 0;
    }
    return 1;
}

void
Editor_HostCatalogSquaresFree(struct EditorHost_CatalogSquares* atlas)
{
    if( !atlas )
        return;
    ToriMem_Free(ToriMem_Editor(), atlas->storage_mem);
    memset(atlas, 0, sizeof(*atlas));
}

static void
deliver_fact(
    const struct EditorHostMapEdFacts* sink,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    switch( type )
    {
    case TORIRSMAPED_FACT_CMD:
    {
        struct Editor_Cmd command;
        enum ToriRSMapEdCmdDecodeResult decoded;

        if( length < 8 )
        {
            TORIRS_LOG("editor: dropping a malformed FACT_CMD\n");
            return;
        }
        decoded = ToriRSMapEd_CmdDecode(body + 8, length - 8, &command);
        if( decoded == TORIRSMAPED_CMD_DECODE_UNKNOWN_KIND )
        {
            /* A newer peer's edit: apply nothing, re-open to resync. */
            if( sink->on_resync )
                sink->on_resync(sink->user_data, command.doc_kind, command.doc_key);
            return;
        }
        if( decoded != TORIRSMAPED_CMD_DECODE_OK )
        {
            TORIRS_LOG("editor: dropping a malformed FACT_CMD\n");
            return;
        }
        if( sink->on_cmd )
            sink->on_cmd(
                sink->user_data,
                ToriRSMapEd_ReadU32(body),
                (int)ToriRSMapEd_ReadU32(body + 4),
                &command);
        return;
    }
    case TORIRSMAPED_FACT_SAVED:
    {
        struct ToriRSMapEdReader reader;
        struct Editor_DocRef* rows;
        uint32_t count;

        ToriRSMapEd_ReaderInit(&reader, body, length);
        count = ToriRSMapEd_GetU32(&reader);
        /* Each row is at least 8 bytes, which bounds a hostile count. */
        if( reader.bad || count > length / 8 )
            return;
        rows = ToriMem_Alloc(ToriMem_Editor(), ((size_t)count + 1) * sizeof(*rows));
        assert(rows);
        for( uint32_t i = 0; i < count; i++ )
        {
            uint32_t kind = ToriRSMapEd_GetU32(&reader);
            rows[i].kind = (enum Editor_DocKind)kind;
            ToriRSMapEd_GetString(&reader, rows[i].key, sizeof(rows[i].key));
            if( kind >= EDITOR_DOC_KIND_COUNT )
                reader.bad = 1;
        }
        if( ToriRSMapEd_ReaderDone(&reader) && sink->on_saved )
            sink->on_saved(sink->user_data, (int)count, rows);
        ToriMem_Free(ToriMem_Editor(), rows);
        return;
    }
    case TORIRSMAPED_FACT_STATE:
    {
        uint32_t count;
        int32_t values[TORIRSMAPED_STATE_VALUES_MAX];
        if( length < 12 )
            return;
        count = ToriRSMapEd_ReadU32(body + 8);
        if( count > TORIRSMAPED_STATE_VALUES_MAX || length != 12 + count * 4 )
            return;
        for( uint32_t i = 0; i < count; i++ )
            values[i] = (int32_t)ToriRSMapEd_ReadU32(body + 12 + i * 4);
        if( sink->on_state )
            sink->on_state(
                sink->user_data, ToriRSMapEd_ReadU32(body + 4), values, (int)count);
        return;
    }
    default:
        return;
    }
}

int
Editor_HostMapEdDrainFacts(
    struct EditorHost* host,
    const struct EditorHostMapEdFacts* sink)
{
    struct maped_remote* remote = as_remote(host);
    int delivered = 0;

    assert(sink);

    /* Stashed first — they arrived first. */
    while( remote->stash_head )
    {
        struct stashed_fact* fact = remote->stash_head;
        remote->stash_head = fact->next;
        if( !remote->stash_head )
            remote->stash_tail = NULL;
        if( is_live_fact(fact->type) || is_accounts_fact(fact->type) )
        {
            /* Kept for the Live / Accounts panels' polls
             * (Editor_HostMapEdLiveTake, Editor_HostMapEdAccountsTake). */
            live_keep(remote, fact->type, fact->data, fact->length);
            ToriMem_Free(ToriMem_Editor(), fact);
            delivered++;
            continue;
        }
        if( fact->type == REMOTE_MARK_ANSWER )
        {
            uint32_t const ticket = ToriRSMapEd_ReadU32(fact->data);
            ToriMem_Free(ToriMem_Editor(), fact);
            /* A ticket its owner already took or let go has nothing to tell. */
            if( remote->answer_hook && pending_find(remote, ticket) )
            {
                remote->draining = 1;
                remote->answer_hook(remote->answer_ctx, ticket);
                remote->draining = 0;
            }
            continue;
        }
        if( fact->type == TORIRSMAPED_FACT_CATALOG_SQUARES_CHANGED )
        {
            /* Kept for the picker's poll rather than handed to the sink. */
            fact->next = NULL;
            ToriMem_Free(ToriMem_Editor(), remote->atlas_changed);
            remote->atlas_changed = fact;
            delivered++;
            continue;
        }
        remote->draining = 1;
        deliver_fact(sink, fact->type, fact->data, fact->length);
        remote->draining = 0;
        ToriMem_Free(ToriMem_Editor(), fact);
        delivered++;
    }

    /* Then whatever the wire has right now — a poll, never a wait. Answers
     * to requests in flight complete their records on the way. */
    {
        int facts = 0;
        (void)pump_frames(remote, sink, 1, &facts);
        delivered += facts;
    }
    return delivered;
}

/* ------------------------------------------------------------------ */
/* The asynchronous calls                                              */
/* ------------------------------------------------------------------ */

/** The record behind a ticket a caller holds: asserted to exist and not to
 *  have been released (polling a ticket after letting it go is a bug). */
static struct remote_pending*
caller_record(
    struct maped_remote* remote,
    uint32_t ticket)
{
    struct remote_pending* record;

    assert(ticket != 0);
    assert(ticket != REMOTE_TICKET_NONE);
    record = pending_find(remote, ticket);
    assert(record);
    assert(!record->released);
    return record;
}

uint32_t
Editor_HostMapEdRequestBegin(
    struct EditorHost* host,
    uint32_t request,
    const uint8_t* payload,
    uint32_t length,
    int timeout_ms)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t ticket;

    /* A request with no answer has nothing to poll: send it as an intent. */
    assert(reply_type_for(request) != 0);
    ticket = request_begin(remote, request, payload, length, timeout_ms > 0 ? timeout_ms : REMOTE_OP_TIMEOUT_MS, 0);
    assert(ticket != REMOTE_TICKET_NONE);
    return ticket;
}

enum EditorHost_RequestState
Editor_HostMapEdRequestPoll(
    struct EditorHost* host,
    uint32_t ticket,
    const uint8_t** out_body,
    uint32_t* out_length)
{
    struct remote_pending* record = caller_record(as_remote(host), ticket);

    if( out_body )
        *out_body = record->state == EDITOR_HOST_REQUEST_DONE ? record->reply : NULL;
    if( out_length )
        *out_length = record->state == EDITOR_HOST_REQUEST_DONE ? record->reply_length : 0;
    return record->state;
}

void
Editor_HostMapEdRequestRelease(
    struct EditorHost* host,
    uint32_t ticket)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_pending* record = caller_record(remote, ticket);

    assert(ticket != remote->sync_ticket);
    if( record->awaiting )
    {
        /* Its answer is still to come and must still be taken off the wire
         * in its turn; the record goes when it does. */
        record->released = 1;
        ToriMem_Free(ToriMem_Editor(), record->reply);
        record->reply = NULL;
        return;
    }
    pending_clear(record);
}

int
Editor_HostMapEdPump(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    int const before = Editor_HostMapEdRequestsInFlight(host);

    /* A pump from inside a fact handler would walk the buffer the drain is
     * walking. */
    assert(!remote->draining);
    (void)pump_frames(remote, NULL, 1, NULL);
    return before - Editor_HostMapEdRequestsInFlight(host);
}

int
Editor_HostMapEdRequestsInFlight(const struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    int count = 0;

    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
        if( remote->pending[i].ticket && remote->pending[i].state == EDITOR_HOST_REQUEST_PENDING )
            count++;
    return count;
}

/** The lookup (Editor_HostMapEdAsk*) holding `ticket`, NULL for none. */
static const struct remote_ask*
ticket_ask(
    const struct maped_remote* remote,
    uint32_t ticket)
{
    for( int i = 0; remote->asks && i < REMOTE_ASK_MAX; i++ )
        if( remote->asks[i].ticket == ticket )
            return &remote->asks[i];
    return NULL;
}

const char*
Editor_HostMapEdLinkBusy(const struct EditorHost* host)
{
    static char said[96];
    struct maped_remote* remote = as_remote(host);

    /* Answers read by a pump with no sink: their facts are applied at the
     * next drain (Editor_PumpFacts), not yet. */
    if( remote->stash_head )
        return "answers that came in are not applied yet";
    /* An Accounts request (no answer frame of its own: its fence), and the
     * facts it sent that the Accounts panel has not taken yet. */
    if( remote->fences > 0 )
        return "an Accounts request is unanswered";
    if( remote->accounts_head )
        return "Accounts facts came in and are not applied yet";
    for( int i = 0; i < REMOTE_PENDING_MAX; i++ )
    {
        const struct remote_pending* record = &remote->pending[i];
        if( !record->ticket || record->released || record->fence )
            continue;
        /* A lookup (a row's name, a preview) changes nothing the window holds
         * when it lands, and the rows on screen ask again every
         * REMOTE_ASK_FRESH_MS: counted, they keep a busy panel from ever
         * settling. An action waiting on one is counted by its caller (the
         * panels' deferred ask). */
        if( ticket_ask(remote, record->ticket) )
            continue;
        /* Unanswered, or answered and not taken by the caller that asked:
         * either way what it carries is not in the window yet. */
        snprintf(said, sizeof(said), "%s %s", Editor_HostMapEdRequestName(record->request),
            record->state == EDITOR_HOST_REQUEST_PENDING ? "is unanswered" : "is answered and not taken yet");
        return said;
    }
    return NULL;
}

/** Take a finished status answer: 0 while pending, else 1 with `*out_status`
 *  (IO_ERROR when the link failed or the wait timed out) and the ticket
 *  released. */
static int
status_take(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    uint32_t* out_extra)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_pending* record;

    assert(out_status);
    if( ticket == 0 )
    {
        /* The link refused the request when it was begun. */
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(remote, ticket);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = record->state == EDITOR_HOST_REQUEST_DONE
                      ? status_decode(record->request, record->reply, record->reply_length, out_extra)
                      : EDITOR_HOST_IO_ERROR;
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

int
Editor_HostMapEdStatusTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    uint32_t* out_extra)
{
    if( ticket != 0 )
        assert(caller_record(as_remote(host), ticket)->want == TORIRSMAPED_FACT_STATUS);
    return status_take(host, ticket, out_status, out_extra);
}

uint32_t
Editor_HostMapEdSaveAllBegin(struct EditorHost* host)
{
    return request_begin(as_remote(host), TORIRSMAPED_REQ_SAVE_ALL, NULL, 0, REMOTE_SAVE_TIMEOUT_MS, 0);
}

uint32_t
Editor_HostMapEdSaveBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key)
{
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(key);
    doc_ref_payload(&payload, kind, key);
    ticket = request_begin(as_remote(host), TORIRSMAPED_REQ_SAVE, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_SAVE_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

uint32_t
Editor_HostMapEdDocOpenBegin(
    struct EditorHost* host,
    enum Editor_DocKind kind,
    const char* key)
{
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(key);
    doc_ref_payload(&payload, kind, key);
    ticket = request_begin(as_remote(host), TORIRSMAPED_REQ_DOC_OPEN, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, (uint32_t)kind);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

int
Editor_HostMapEdDocOpenTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_DocText* out_text)
{
    struct remote_pending* record;

    assert(out_status);
    assert(out_text);
    if( ticket == 0 )
    {
        memset(out_text, 0, sizeof(*out_text));
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(as_remote(host), ticket);
    assert(record->request == TORIRSMAPED_REQ_DOC_OPEN);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = doc_text_decode(record->state == EDITOR_HOST_REQUEST_DONE ? record->reply : NULL,
        record->reply_length, (enum Editor_DocKind)record->aux, out_text);
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

uint32_t
Editor_HostMapEdCatalogQueryBegin(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(filter);
    /* The caller asks Editor_HostMapEdCapabilities first: a server without a
     * catalog has nothing to answer. */
    assert(remote->capabilities & TORIRSMAPED_CAP_CATALOG);
    flags = catalog_query_payload(remote, &payload, kind, filter, flags, page, page_size);
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_QUERY, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, flags);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

int
Editor_HostMapEdCatalogQueryTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogPage* out_page)
{
    struct remote_pending* record;

    assert(out_status);
    assert(out_page);
    if( ticket == 0 )
    {
        memset(out_page, 0, sizeof(*out_page));
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(as_remote(host), ticket);
    assert(record->request == TORIRSMAPED_REQ_CATALOG_QUERY);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = catalog_page_decode(
        record->state == EDITOR_HOST_REQUEST_DONE ? record->reply : NULL, record->reply_length, record->aux, out_page);
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

/* ---- connecting without waiting -------------------------------------- */

#if !defined(__EMSCRIPTEN__)
int
Editor_HostOpenMapEdTcpBegin(
    struct EditorHost* host,
    int port,
    int role,
    uint32_t join_group)
{
    struct maped_remote* remote;
    struct sockaddr_in addr;
    uint8_t payload[12];
    int fd;

    assert(host);
    assert(port > 0);

#ifdef _WIN32
    {
        WSADATA data;
        if( WSAStartup(MAKEWORD(2, 2), &data) != 0 )
        {
            TORIRS_ERR("editor: WSAStartup failed: no maped connection\n");
            return 0;
        }
    }
#endif
    fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if( fd < 0 )
        return 0;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    /* A loopback connect to a bound listener completes from the kernel's
     * backlog, before the server accepts: this does not wait on it. */
    if( connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
    {
        remote_socket_close(fd);
        return 0;
    }

    link_nodelay(fd);
    remote = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*remote));
    assert(remote);
    remote->fd = fd;
    hello_payload(payload, (uint32_t)role, join_group);
    /* The server answers HELLO once its tree is open, which for a server
     * just started is seconds: the window keeps drawing meanwhile. */
    remote->hello_ticket = request_begin(remote, TORIRSMAPED_REQ_HELLO, payload, sizeof(payload),
        REMOTE_CONNECT_TIMEOUT_MS, 0);
    if( remote->hello_ticket == 0 )
    {
        remote_socket_close(fd);
        ToriMem_Free(ToriMem_Editor(), remote);
        return 0;
    }
    host->vtable = &remote_vtable;
    host->user_data = remote;
    return 1;
}
#endif

int
Editor_HostMapEdConnectPoll(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_pending* record;
    int ok;

    if( remote->hello_ticket == 0 && remote->world_ticket == 0 )
        return remote->link_dead ? -1 : 1;
    (void)pump_frames(remote, NULL, 1, NULL);
    if( remote->hello_ticket != 0 )
    {
        record = caller_record(remote, remote->hello_ticket);
        if( record->state == EDITOR_HOST_REQUEST_PENDING )
            return 0;
        ok = record->state == EDITOR_HOST_REQUEST_DONE && hello_decode(remote, record->reply, record->reply_length);
        pending_clear(record);
        remote->hello_ticket = 0;
        if( !ok )
        {
            remote->link_dead = 1;
            return -1;
        }
        /* The world before the editor opens on it: the window adopts what
         * the server serves, and refuses a server that serves another. */
        if( !(remote->capabilities & TORIRSMAPED_CAP_WORLD) )
            return 1;
        remote->world_ticket = request_begin(remote, TORIRSMAPED_REQ_WORLD, NULL, 0, REMOTE_CONNECT_TIMEOUT_MS, 0);
        if( remote->world_ticket == 0 )
        {
            remote->link_dead = 1;
            return -1;
        }
        return 0;
    }
    record = caller_record(remote, remote->world_ticket);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    ok = record->state == EDITOR_HOST_REQUEST_DONE && world_decode(remote, record->reply, record->reply_length);
    pending_clear(record);
    remote->world_ticket = 0;
    if( !ok )
    {
        remote->link_dead = 1;
        return -1;
    }
    return 1;
}

uint32_t
Editor_HostMapEdCatalogSquaresBegin(
    struct EditorHost* host,
    uint32_t flags)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    assert(remote->capabilities & TORIRSMAPED_CAP_CATALOG);
    catalog_squares_payload(remote, &payload, flags);
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_SQUARES, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

int
Editor_HostMapEdCatalogSquaresTake(
    struct EditorHost* host,
    uint32_t ticket,
    enum EditorHost_Status* out_status,
    struct EditorHost_CatalogSquares* out_atlas)
{
    struct remote_pending* record;

    assert(out_status);
    assert(out_atlas);
    memset(out_atlas, 0, sizeof(*out_atlas));
    if( ticket == 0 )
    {
        *out_status = EDITOR_HOST_IO_ERROR;
        return 1;
    }
    record = caller_record(as_remote(host), ticket);
    assert(record->request == TORIRSMAPED_REQ_CATALOG_SQUARES);
    if( record->state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    *out_status = record->state == EDITOR_HOST_REQUEST_DONE
                      ? decode_catalog_squares(record->reply, record->reply_length, out_atlas)
                      : EDITOR_HOST_IO_ERROR;
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

int
Editor_HostMapEdStrokeSend(
    struct EditorHost* host,
    int begin)
{
    struct maped_remote* remote = as_remote(host);
    uint8_t payload[4];
    uint32_t ticket;

    ToriRSMapEd_WriteU32(payload, (uint32_t)begin);
    ticket = request_begin(remote, TORIRSMAPED_REQ_STROKE, payload, sizeof(payload), REMOTE_OP_TIMEOUT_MS, 0);
    if( ticket == 0 )
        return 0;
    /* Nobody reads a stroke's answer: it keeps its place in the queue, so
     * the commands after it still reach the server after it, and is thrown
     * away when it comes. */
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

/* ---- edits that do not wait ---------------------------------------------- */

void
Editor_HostMapEdSetAnswerHook(
    struct EditorHost* host,
    void (*hook)(void* ctx, uint32_t ticket),
    void* ctx)
{
    struct maped_remote* remote = as_remote(host);
    remote->answer_hook = hook;
    remote->answer_ctx = ctx;
}

uint32_t
Editor_HostMapEdCmdBegin(
    struct EditorHost* host,
    const struct Editor_Cmd* command,
    int join)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    struct remote_pending* tail = NULL;
    uint32_t ticket;

    assert(command);
    if( remote->link_dead )
        return 0;
    /* Joining is only sound while the run is the NEWEST request: its answers
     * are then the next ones on the wire, back to back. */
    if( join && remote->next_ticket != 0 )
    {
        tail = pending_find(remote, remote->next_ticket);
        if( tail && (tail->run_left == 0 || !tail->awaiting || tail->released
                        || tail->state != EDITOR_HOST_REQUEST_PENDING) )
            tail = NULL;
    }
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_CmdEncode(command, &payload);
    if( tail )
    {
        if( !send_frame_bytes(remote, TORIRSMAPED_REQ_CMD, ToriRSMapEd_BufPeek(&payload),
                (uint32_t)ToriRSMapEd_BufAvailable(&payload)) )
            ticket = 0;
        else
        {
            tail->run_left++;
            tail->deadline_ms = remote_now_ms() + (double)REMOTE_OP_TIMEOUT_MS;
            ticket = tail->ticket;
        }
    }
    else
    {
        ticket = request_begin(remote, TORIRSMAPED_REQ_CMD, ToriRSMapEd_BufPeek(&payload),
            (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
        if( ticket != 0 )
        {
            tail = pending_find(remote, ticket);
            assert(tail);
            tail->run_left = 1;
            tail->notify = 1;
        }
    }
    ToriRSMapEd_BufFree(&payload);
    return ticket;
}

uint32_t
Editor_HostMapEdHistoryBegin(
    struct EditorHost* host,
    int redo)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t const ticket = request_begin(
        remote, redo ? TORIRSMAPED_REQ_REDO : TORIRSMAPED_REQ_UNDO, NULL, 0, REMOTE_OP_TIMEOUT_MS, 0);

    if( ticket != 0 )
        pending_find(remote, ticket)->notify = 1;
    return ticket;
}

int
Editor_HostMapEdWait(
    struct EditorHost* host,
    uint32_t ticket)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_pending* record;
    double const t0 = remote_now_ms();
    uint32_t request;

    if( remote->draining )
    {
        TORIRS_ERR("editor: a maped request was awaited from inside a fact handler "
                   "(Editor_HostMapEdDrainFacts); ask outside the drain\n");
        abort();
    }
    assert(!remote->pumping);
    record = caller_record(remote, ticket);
    request = record->request;
    if( record->state == EDITOR_HOST_REQUEST_PENDING && !remote->link_dead )
        (void)pump_frames(remote, NULL, 1, NULL);
    if( record->state == EDITOR_HOST_REQUEST_PENDING && !wait_allowed(remote, request) )
        return 0;
    /* Pumps without a sink: what arrives meanwhile, facts and the answers'
     * marks, is stashed in order for the next DrainFacts. */
    while( record->state == EDITOR_HOST_REQUEST_PENDING && !remote->link_dead )
    {
        int got;
        if( pump_frames(remote, NULL, 0, NULL) > 0 )
            continue;
        got = link_fill(remote, 20);
        if( got < 0 )
        {
            TORIRS_LOG("editor: maped server is gone\n");
            pending_fail_all(remote);
            break;
        }
        if( got == 0 )
            pending_check_deadlines(remote);
    }
    {
        int const waited = (int)(remote_now_ms() - t0);
        int const warn = remote_block_warn_ms();
        if( warn > 0 && waited > warn )
        {
            char line[160];
            snprintf(line, sizeof(line), "editor: maped %s blocked the window for %d ms (waited for edits%s)",
                Editor_HostMapEdRequestName(request), waited, remote->embed ? ", embedded server" : "");
            TORIRS_REPORT("%s\n", line);
            if( g_block_report )
                g_block_report(g_block_report_ctx, line);
        }
    }
    return record->state == EDITOR_HOST_REQUEST_DONE;
}

void
Editor_HostMapEdRequestNotify(
    struct EditorHost* host,
    uint32_t ticket)
{
    struct remote_pending* record = caller_record(as_remote(host), ticket);
    /* Asked right after Begin, before any pump could complete it. */
    assert(record->state == EDITOR_HOST_REQUEST_PENDING);
    record->notify = 1;
}

/* ---- catalog lookups that do not wait (Editor_HostMapEdAsk*) ------------ */

static void
ask_drop_answer(struct remote_ask* ask)
{
    ToriMem_Free(ToriMem_Editor(), ask->raw);
    ask->raw = NULL;
    ask->raw_length = 0;
    Editor_HostCatalogRecordFree(&ask->record);
    Editor_HostCatalogPageFree(&ask->query);
    Editor_HostFileListFree(&ask->list);
    Editor_HostFileDataFree(&ask->file);
}

void
Editor_HostFileListFree(struct EditorHost_FileList* list)
{
    if( !list )
        return;
    ToriMem_Free(ToriMem_Editor(), list->storage);
    memset(list, 0, sizeof(*list));
}

void
Editor_HostFileDataFree(struct EditorHost_FileData* data)
{
    if( !data )
        return;
    ToriMem_Free(ToriMem_Editor(), data->data);
    memset(data, 0, sizeof(*data));
}

/** FACT_FILE_LIST into `out` (zeroed first). */
static enum EditorHost_Status
file_list_decode(
    const uint8_t* fact,
    uint32_t length,
    struct EditorHost_FileList* out)
{
    struct ToriRSMapEdReader reader;
    struct catalog_arena arena;
    enum EditorHost_Status status;
    char rel[1024];
    uint32_t count;
    char* mem;

    memset(out, 0, sizeof(*out));
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    ToriRSMapEd_ReaderInit(&reader, fact, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, rel, sizeof(rel));
    out->truncated = (int)ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    /* an entry is at least 12 bytes */
    if( reader.bad || count > length / 12 )
        return EDITOR_HOST_IO_ERROR;
    mem = ToriMem_Alloc(ToriMem_Editor(), (size_t)count * sizeof(*out->entries) + length + 1);
    assert(mem);
    out->storage = mem;
    out->entries = (struct EditorHost_FileEntry*)mem;
    arena.at = mem + (size_t)count * sizeof(*out->entries);
    arena.end = arena.at + length + 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        out->entries[i].name = arena_string(&reader, &arena);
        out->entries[i].is_dir = (int)ToriRSMapEd_GetU32(&reader);
        out->entries[i].size = ToriRSMapEd_GetU32(&reader);
    }
    out->count = (int)count;
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        Editor_HostFileListFree(out);
        return EDITOR_HOST_IO_ERROR;
    }
    return status;
}

/** FACT_FILE_READ into `out` (zeroed first). */
static enum EditorHost_Status
file_read_decode(
    const uint8_t* fact,
    uint32_t length,
    struct EditorHost_FileData* out)
{
    struct ToriRSMapEdReader reader;
    enum EditorHost_Status status;
    char rel[1024];
    uint32_t got;

    memset(out, 0, sizeof(*out));
    if( !fact )
        return EDITOR_HOST_IO_ERROR;
    ToriRSMapEd_ReaderInit(&reader, fact, length);
    status = (enum EditorHost_Status)ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, rel, sizeof(rel));
    out->total = ToriRSMapEd_GetU32(&reader);
    out->offset = ToriRSMapEd_GetU32(&reader);
    got = ToriRSMapEd_GetU32(&reader);
    if( reader.bad || reader.length - reader.at != got )
        return EDITOR_HOST_IO_ERROR;
    out->data = ToriMem_Alloc(ToriMem_Editor(), (size_t)got + 1);
    assert(out->data);
    if( got > 0 )
        memcpy(out->data, fact + reader.at, got);
    out->data[got] = '\0';
    out->length = got;
    return status;
}

/** The entry for this question: found, or a free or least recently used one
 *  taken (its request let go). */
static struct remote_ask*
ask_entry(
    struct EditorHost* host,
    int what,
    uint32_t kind,
    int32_t id,
    const char* text,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* victim = NULL;

    if( !remote->asks )
    {
        remote->asks = ToriMem_Calloc(ToriMem_Editor(), REMOTE_ASK_MAX, sizeof(*remote->asks));
        assert(remote->asks);
    }
    for( int i = 0; i < REMOTE_ASK_MAX; i++ )
    {
        struct remote_ask* ask = &remote->asks[i];
        if( ask->what == what && ask->kind == kind && ask->id == id && ask->flags == flags && ask->page == page
            && ask->page_size == page_size && strcmp(ask->text, text) == 0 )
            return ask;
        if( !victim || !ask->what || (victim->what && ask->touched_ms < victim->touched_ms) )
            victim = ask;
    }
    if( victim->ticket )
        Editor_HostMapEdRequestRelease(host, victim->ticket);
    ask_drop_answer(victim);
    memset(victim, 0, sizeof(*victim));
    victim->what = what;
    victim->kind = kind;
    victim->id = id;
    victim->flags = flags;
    victim->page = page;
    victim->page_size = page_size;
    snprintf(victim->text, sizeof(victim->text), "%s", text);
    return victim;
}

/** Take the entry's answer if it came. */
static void
ask_poll(
    struct EditorHost* host,
    struct remote_ask* ask)
{
    int done;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
    struct EditorHost_CatalogRecord record;
    struct EditorHost_CatalogPage query;

    if( !ask->ticket )
        return;
    if( ask->what >= 3 )
    {
        /* The file requests' answers are decoded here, from the record. */
        const uint8_t* body = NULL;
        uint32_t body_length = 0;
        enum EditorHost_RequestState const state =
            Editor_HostMapEdRequestPoll(host, ask->ticket, &body, &body_length);
        if( state == EDITOR_HOST_REQUEST_PENDING )
            return;
        ask_drop_answer(ask);
        if( ask->what == 3 )
            status = file_list_decode(state == EDITOR_HOST_REQUEST_DONE ? body : NULL, body_length, &ask->list);
        else
            status = file_read_decode(state == EDITOR_HOST_REQUEST_DONE ? body : NULL, body_length, &ask->file);
        Editor_HostMapEdRequestRelease(host, ask->ticket);
        ask->status = status;
        ask->have = 1;
        ask->ticket = 0;
        ask->answered_ms = ask->outdated ? 0.0 : remote_now_ms();
        ask->hold = ask->outdated;
        ask->outdated = 0;
        return;
    }
    {
        /* Kept as it came too: a caller of the Cached calls gets its own
         * decoded copy, which it frees as it freed the synchronous answer. */
        const uint8_t* body = NULL;
        uint32_t body_length = 0;
        uint32_t const flags = caller_record(as_remote(host), ask->ticket)->aux;
        enum EditorHost_RequestState const state = Editor_HostMapEdRequestPoll(host, ask->ticket, &body, &body_length);
        if( state == EDITOR_HOST_REQUEST_PENDING )
            return;
        if( state != EDITOR_HOST_REQUEST_DONE )
            body = NULL;
        ask_drop_answer(ask);
        if( body )
        {
            ask->raw = ToriMem_Alloc(ToriMem_Editor(), body_length ? body_length : 1);
            assert(ask->raw);
            if( body_length > 0 )
                memcpy(ask->raw, body, body_length);
            ask->raw_length = body_length;
            ask->raw_flags = flags;
        }
        if( ask->what == 1 )
            status = catalog_record_decode(body, body_length, flags, &record);
        else
            status = catalog_page_decode(body, body_length, flags, &query);
        Editor_HostMapEdRequestRelease(host, ask->ticket);
        done = 1;
    }
    (void)done;
    if( ask->what == 1 )
        ask->record = record;
    else
        ask->query = query;
    ask->status = status;
    ask->have = 1;
    ask->ticket = 0;
    ask->answered_ms = ask->outdated ? 0.0 : remote_now_ms();
    ask->hold = ask->outdated;
    ask->outdated = 0;
}

static int
ask_run(
    struct EditorHost* host,
    struct remote_ask* ask)
{
    struct maped_remote* remote = as_remote(host);
    double const now = remote_now_ms();
    /* A server in this process answers at once: asked every time, so what
     * the in-process tests see is the synchronous call's answer, never a
     * kept one. A partial page (the catalog still being read) is as short-
     * lived as a BUSY. */
    double const fresh = remote->embed ? 0.0
                         : ask->have && (ask->status == EDITOR_HOST_BUSY
                                            || (ask->what == 2 && (ask->query.page_flags & TORIRSMAPED_CATALOG_PAGE_PARTIAL)))
                             ? REMOTE_ASK_BUSY_MS
                             : REMOTE_ASK_FRESH_MS;

    ask->touched_ms = now;
    if( remote->embed && ask->have && !ask->ticket )
        ask->answered_ms = now - 1.0; /* fresh is 0: asked again below */
    /* Read what the wire holds first (never waiting): an answer that came
     * since the last frame's drain completes the row now. */
    if( ask->ticket && !remote->draining && !remote->pumping )
        (void)Editor_HostMapEdPump(host);
    ask_poll(host, ask);
    if( ask->ticket || (ask->have && now - ask->answered_ms < fresh) )
        return ask->ticket && ask->hold ? 0 : ask->have;
    if( remote->embed && ask->what < 3 )
    {
        /* A server in this process answers inside the call either way: asked
         * as the synchronous call (which keeps the in-process tests' answers,
         * the warm build finished first, exactly as they were). */
        ask_drop_answer(ask);
        if( ask->what == 1 )
            ask->status = Editor_HostMapEdCatalogRecord(host, ask->kind, ask->id, ask->text, &ask->record);
        else
            ask->status = Editor_HostMapEdCatalogQuery(
                host, ask->kind, ask->text, ask->flags, ask->page, ask->page_size, &ask->query);
        ask->have = 1;
        ask->answered_ms = now;
        return 1;
    }
    if( ask->what >= 3 )
    {
        struct ToriRSMapEdBuf payload;
        memset(&payload, 0, sizeof(payload));
        ToriRSMapEd_PutString(&payload, ask->text);
        if( ask->what == 4 )
            ToriRSMapEd_PutU32(&payload, ask->page); /* the offset (AskFileReadAt) */
        ToriRSMapEd_PutU32(&payload, ask->what == 3 ? TORIRSMAPED_FILES_LIST_MAX : TORIRSMAPED_FILES_READ_MAX);
        ask->ticket = request_begin(remote, ask->what == 3 ? TORIRSMAPED_REQ_FILE_LIST : TORIRSMAPED_REQ_FILE_READ,
            ToriRSMapEd_BufPeek(&payload), (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
        ToriRSMapEd_BufFree(&payload);
    }
    else if( ask->what == 1 )
        ask->ticket = Editor_HostMapEdCatalogRecordBegin(host, ask->kind, ask->id, ask->text);
    else
        ask->ticket = Editor_HostMapEdCatalogQueryBegin(
            host, ask->kind, ask->text, ask->flags | TORIRSMAPED_CATALOG_PROGRESS, ask->page, ask->page_size);
    if( ask->ticket == 0 )
    {
        ask_drop_answer(ask);
        ask->status = EDITOR_HOST_IO_ERROR;
        ask->have = 1;
        ask->answered_ms = now;
        return 1;
    }
    if( !remote->draining && !remote->pumping )
    {
        (void)Editor_HostMapEdPump(host);
        ask_poll(host, ask);
    }
    return ask->ticket && ask->hold ? 0 : ask->have;
}

int
Editor_HostMapEdAskRecord(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    enum EditorHost_Status* out_status,
    const struct EditorHost_CatalogRecord** out_record)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(name);
    assert(out_status);
    assert(out_record);
    *out_record = NULL;
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
    {
        *out_status = EDITOR_HOST_UNSUPPORTED;
        return 1;
    }
    ask = ask_entry(host, 1, kind, name[0] ? -1 : id, name, 0, 0, 0);
    if( !ask_run(host, ask) )
        return 0;
    *out_status = ask->status;
    *out_record = &ask->record;
    return 1;
}

int
Editor_HostMapEdAskQuery(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    enum EditorHost_Status* out_status,
    const struct EditorHost_CatalogPage** out_page)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(filter);
    assert(out_status);
    assert(out_page);
    *out_page = NULL;
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
    {
        *out_status = EDITOR_HOST_UNSUPPORTED;
        return 1;
    }
    ask = ask_entry(host, 2, kind, 0, filter, flags, page, page_size);
    if( !ask_run(host, ask) )
        return 0;
    *out_status = ask->status;
    *out_page = &ask->query;
    return 1;
}

enum EditorHost_Status
Editor_HostMapEdCatalogRecordCached(
    struct EditorHost* host,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(name);
    assert(out_record);
    memset(out_record, 0, sizeof(*out_record));
    /* A server in this process answers inside the call: asked as the
     * synchronous call, which never waits there. */
    if( remote->embed )
        return Editor_HostMapEdCatalogRecord(host, kind, id, name, out_record);
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return EDITOR_HOST_UNSUPPORTED;
    ask = ask_entry(host, 1, kind, name[0] ? -1 : id, name, 0, 0, 0);
    if( !ask_run(host, ask) )
        return EDITOR_HOST_BUSY;
    if( !ask->raw )
        return ask->status;
    return catalog_record_decode(ask->raw, ask->raw_length, ask->raw_flags, out_record);
}

enum EditorHost_Status
Editor_HostMapEdCatalogQueryCached(
    struct EditorHost* host,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(filter);
    assert(out_page);
    memset(out_page, 0, sizeof(*out_page));
    if( remote->embed )
        return Editor_HostMapEdCatalogQuery(host, kind, filter, flags, page, page_size, out_page);
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return EDITOR_HOST_UNSUPPORTED;
    ask = ask_entry(host, 2, kind, 0, filter, flags, page, page_size);
    if( !ask_run(host, ask) )
        return EDITOR_HOST_BUSY;
    if( !ask->raw )
        return ask->status;
    return catalog_page_decode(ask->raw, ask->raw_length, ask->raw_flags, out_page);
}

/* ---- actions that found a document still on its way ------------------- */

/** Process-wide: one editor window per process (as the block report). */
static unsigned g_action_waits;

void
Editor_HostMapEdNoteActionWaited(void)
{
    g_action_waits++;
}

unsigned
Editor_HostMapEdActionWaits(void)
{
    return g_action_waits;
}

unsigned
Editor_HostMapEdChangesSent(void)
{
    return g_changes_sent;
}

static int g_agent_verb_running;

void
Editor_HostMapEdAgentVerbRunning(int running)
{
    g_agent_verb_running = running;
}

int
Editor_HostMapEdAgentVerbIsRunning(void)
{
    return g_agent_verb_running;
}

int
Editor_HostMapEdAskFileList(
    struct EditorHost* host,
    const char* rel,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileList** out_list)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(rel);
    assert(out_status);
    assert(out_list);
    *out_list = NULL;
    if( !(remote->capabilities & TORIRSMAPED_CAP_FILES) )
    {
        *out_status = EDITOR_HOST_UNSUPPORTED;
        return 1;
    }
    ask = ask_entry(host, 3, 0, 0, rel, 0, 0, 0);
    if( !ask_run(host, ask) )
        return 0;
    *out_status = ask->status;
    *out_list = &ask->list;
    return 1;
}

int
Editor_HostMapEdAskFileReadAt(
    struct EditorHost* host,
    const char* rel,
    uint32_t offset,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileData** out_data)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(rel);
    assert(out_status);
    assert(out_data);
    *out_data = NULL;
    if( !(remote->capabilities & TORIRSMAPED_CAP_FILES) )
    {
        *out_status = EDITOR_HOST_UNSUPPORTED;
        return 1;
    }
    /* The offset is the entry's page: each slice its own answer. */
    ask = ask_entry(host, 4, 0, 0, rel, 0, offset, 0);
    if( !ask_run(host, ask) )
        return 0;
    *out_status = ask->status;
    *out_data = &ask->file;
    return 1;
}

int
Editor_HostMapEdAskFileRead(
    struct EditorHost* host,
    const char* rel,
    enum EditorHost_Status* out_status,
    const struct EditorHost_FileData** out_data)
{
    struct maped_remote* remote = as_remote(host);
    struct remote_ask* ask;

    assert(rel);
    assert(out_status);
    assert(out_data);
    *out_data = NULL;
    if( !(remote->capabilities & TORIRSMAPED_CAP_FILES) )
    {
        *out_status = EDITOR_HOST_UNSUPPORTED;
        return 1;
    }
    ask = ask_entry(host, 4, 0, 0, rel, 0, 0, 0);
    if( !ask_run(host, ask) )
        return 0;
    *out_status = ask->status;
    *out_data = &ask->file;
    return 1;
}

/* ---- files changed outside the editor (FACT_CATALOG_CHANGED) ------------ */

void
Editor_HostOutsideFree(struct EditorHost_Outside* outside)
{
    if( !outside )
        return;
    for( int i = 0; i < outside->path_count; i++ )
        ToriMem_Free(ToriMem_Editor(), outside->paths[i]);
    ToriMem_Free(ToriMem_Editor(), outside->paths);
    for( int i = 0; i < outside->doc_count; i++ )
        ToriMem_Free(ToriMem_Editor(), outside->docs[i].disk);
    ToriMem_Free(ToriMem_Editor(), outside->docs);
    memset(outside, 0, sizeof(*outside));
}

/** One path into the gathered list, once. */
static void
outside_add_path(
    struct EditorHost_Outside* outside,
    const char* path)
{
    for( int i = 0; i < outside->path_count; i++ )
        if( strcmp(outside->paths[i], path) == 0 )
            return;
    outside->path_total++;
    if( outside->path_count >= EDITOR_HOST_OUTSIDE_PATHS )
        return;
    if( !outside->paths )
    {
        outside->paths = ToriMem_Calloc(ToriMem_Editor(), EDITOR_HOST_OUTSIDE_PATHS, sizeof(*outside->paths));
        assert(outside->paths);
    }
    outside->paths[outside->path_count] = ToriMem_Strdup(ToriMem_Editor(), path);
    assert(outside->paths[outside->path_count]);
    outside->path_count++;
}

/** One document into the gathered list; a later fact about it replaces the
 *  earlier (its newest state is the one that holds). */
static void
outside_add_doc(
    struct EditorHost_Outside* outside,
    uint32_t kind,
    const char* key,
    uint32_t state,
    const char* disk,
    size_t disk_length)
{
    struct EditorHost_OutsideDoc* doc = NULL;

    for( int i = 0; i < outside->doc_count && !doc; i++ )
        if( (uint32_t)outside->docs[i].kind == kind && strcmp(outside->docs[i].key, key) == 0 )
            doc = &outside->docs[i];
    if( !doc )
    {
        outside->docs =
            ToriMem_Realloc(ToriMem_Editor(), outside->docs, (size_t)(outside->doc_count + 1) * sizeof(*outside->docs));
        assert(outside->docs);
        doc = &outside->docs[outside->doc_count++];
        memset(doc, 0, sizeof(*doc));
    }
    ToriMem_Free(ToriMem_Editor(), doc->disk);
    doc->kind = (enum Editor_DocKind)kind;
    snprintf(doc->key, sizeof(doc->key), "%s", key);
    doc->state = state;
    doc->disk = NULL;
    doc->disk_length = 0;
    if( state != 0 && disk_length > 0 )
    {
        doc->disk = ToriMem_Alloc(ToriMem_Editor(), disk_length + 1);
        assert(doc->disk);
        memcpy(doc->disk, disk, disk_length);
        doc->disk[disk_length] = '\0';
        doc->disk_length = disk_length;
    }
}

/**
 * FACT_CATALOG_CHANGED: `u32 catalog_revision, u32 links_revision, u32 count,
 * count x string path`, then (a server that reads documents again) `u32 n,
 * n x (u32 kind, string key, u32 state, string disk)`. Every kept catalog,
 * record, file and query answer goes stale: the next Ask asks again, and an
 * answer read off the wire before this fact (not yet taken by its asker) is
 * stale the moment it is taken. Answers still to come were made after the
 * change (the server answers in order) and stand.
 */
static void
outside_take_fact(
    struct maped_remote* remote,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    uint32_t catalog_revision;
    uint32_t links_revision;
    uint32_t count;

    for( int i = 0; remote->asks && i < REMOTE_ASK_MAX; i++ )
    {
        struct remote_ask* ask = &remote->asks[i];
        if( !ask->what )
            continue;
        if( ask->ticket )
        {
            struct remote_pending* record = pending_find(remote, ask->ticket);
            if( record && record->state != EDITOR_HOST_REQUEST_PENDING )
                ask->outdated = 1;
        }
        else if( ask->have )
        {
            ask->answered_ms = 0.0;
            ask->hold = 1;
        }
    }
    remote->outside_serial++;
    remote->outside.facts++;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    catalog_revision = ToriRSMapEd_GetU32(&reader);
    links_revision = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    /* A path is at least its 4-byte length: bounds a hostile count. */
    if( reader.bad || count > length / 4 )
    {
        TORIRS_LOG("editor: dropping a malformed FACT_CATALOG_CHANGED (its caches are forgotten all the same)\n");
        return;
    }
    remote->outside.catalog_revision = catalog_revision;
    remote->outside.links_revision = links_revision;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        char path[1024];
        ToriRSMapEd_GetString(&reader, path, sizeof(path));
        if( !reader.bad )
            outside_add_path(&remote->outside, path);
    }
    if( reader.bad || reader.at >= reader.length )
        return; /* a server that names no documents */
    count = ToriRSMapEd_GetU32(&reader);
    if( reader.bad || count > length / 16 )
        return;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        char key[EDITOR_DOC_KEY_MAX];
        uint32_t const kind = ToriRSMapEd_GetU32(&reader);
        uint32_t state;
        uint32_t disk_length;
        const char* disk;

        ToriRSMapEd_GetString(&reader, key, sizeof(key));
        state = ToriRSMapEd_GetU32(&reader);
        /* The file's text, read in place (it may be long). */
        disk_length = ToriRSMapEd_GetU32(&reader);
        if( reader.bad || disk_length > reader.length - reader.at || kind >= EDITOR_DOC_KIND_COUNT )
            break;
        disk = (const char*)(reader.data + reader.at);
        reader.at += disk_length;
        outside_add_doc(&remote->outside, kind, key, state, disk, disk_length);
    }
}

int
Editor_HostMapEdCatalogWatch(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    struct ToriRSMapEdBuf payload;
    uint32_t ticket;

    if( remote->outside_watching )
        return 1;
    /* An older server reads no such flag and sends no such fact: nothing. */
    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_CHANGED) )
        return 0;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_CATALOG_ANY);
    ToriRSMapEd_PutString(&payload, "");
    ToriRSMapEd_PutU32(&payload, TORIRSMAPED_CATALOG_WATCH);
    ToriRSMapEd_PutU32(&payload, 0);
    ToriRSMapEd_PutU32(&payload, 1);
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_QUERY, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), REMOTE_OP_TIMEOUT_MS, 0);
    ToriRSMapEd_BufFree(&payload);
    if( ticket == 0 )
        return 0;
    /* Only the flag matters: the page is not wanted. */
    Editor_HostMapEdRequestRelease(host, ticket);
    remote->outside_watching = 1;
    return 1;
}

int
Editor_HostMapEdCatalogRevalidate(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t ticket;

    if( !(remote->capabilities & TORIRSMAPED_CAP_CATALOG_CHANGED) )
        return 0;
    ticket = request_begin(remote, TORIRSMAPED_REQ_CATALOG_REVALIDATE, NULL, 0, REMOTE_OP_TIMEOUT_MS, 0);
    if( ticket == 0 )
        return 0;
    /* What it finds comes as FACT_CATALOG_CHANGED; its own answer is only
     * "asked". */
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}

uint32_t
Editor_HostMapEdOutsideSerial(const struct EditorHost* host)
{
    return as_remote(host)->outside_serial;
}

int
Editor_HostMapEdOutsideTake(
    struct EditorHost* host,
    struct EditorHost_Outside* out)
{
    struct maped_remote* remote = as_remote(host);

    assert(out);
    *out = remote->outside;
    memset(&remote->outside, 0, sizeof(remote->outside));
    return out->facts > 0;
}

/* ---- what the server holds unsaved (REQ_UNSAVED_LIST) -------------------- */

uint32_t
Editor_HostMapEdUnsavedListBegin(struct EditorHost* host)
{
    struct maped_remote* remote = as_remote(host);
    uint32_t ticket;

    if( !(remote->capabilities & TORIRSMAPED_CAP_UNSAVED_LIST) )
        return 0;
    ticket = request_begin(remote, TORIRSMAPED_REQ_UNSAVED_LIST, NULL, 0, REMOTE_OP_TIMEOUT_MS, 0);
    return ticket == REMOTE_TICKET_NONE ? 0 : ticket;
}

int
Editor_HostMapEdUnsavedListTake(
    struct EditorHost* host,
    uint32_t ticket,
    struct Editor_DocRef** out_rows,
    int* out_count)
{
    const uint8_t* body = NULL;
    uint32_t length = 0;
    struct ToriRSMapEdReader reader;
    enum EditorHost_RequestState state;
    uint32_t count;

    assert(out_rows);
    assert(out_count);
    *out_rows = NULL;
    *out_count = 0;
    state = Editor_HostMapEdRequestPoll(host, ticket, &body, &length);
    if( state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    if( state == EDITOR_HOST_REQUEST_DONE )
    {
        ToriRSMapEd_ReaderInit(&reader, body, length);
        count = ToriRSMapEd_GetU32(&reader);
        /* A row is at least 8 bytes: bounds a hostile count. */
        if( !reader.bad && count <= length / 8 && count > 0 )
        {
            struct Editor_DocRef* rows = ToriMem_Calloc(ToriMem_Editor(), count, sizeof(*rows));
            assert(rows);
            for( uint32_t i = 0; i < count && !reader.bad; i++ )
            {
                uint32_t const kind = ToriRSMapEd_GetU32(&reader);
                rows[i].kind = (enum Editor_DocKind)kind;
                ToriRSMapEd_GetString(&reader, rows[i].key, sizeof(rows[i].key));
                if( kind >= EDITOR_DOC_KIND_COUNT )
                    reader.bad = 1;
            }
            if( ToriRSMapEd_ReaderDone(&reader) )
            {
                *out_rows = rows;
                *out_count = (int)count;
            }
            else
                ToriMem_Free(ToriMem_Editor(), rows);
        }
    }
    Editor_HostMapEdRequestRelease(host, ticket);
    return 1;
}
