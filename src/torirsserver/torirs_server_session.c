/*
 * The login handshake and the inbound frame reader, as a state machine.
 *
 * See torirs_server_session.h for why it is one. The short version: every wait is
 * "have enough bytes arrived yet?", answered against a buffer, so nothing here
 * blocks and an in-process client can feed the server on the same thread.
 */

#include "torirs_server_session.h"
#include "torirs_server_servcache.h"
#include "torirs_server_recording.h"
#include "mem/torirs_mem.h"

#include "net/login/login_osrs_block.h"

#include "js5/server/js5_server_cache.h"

#include <stdlib.h>

#include <xteas.h>

#include "torirs_server.h"
#include "torirs_server_auth.h"
#include "torirs_server_claim.h"
#include "torirs_server_oauth.h"
#include "torirs_server_revconfig.h"

#include "net/isaac.h"
#include "net/torirs_control.h"
#include "torirsserver/wire/osrs230/packetout.h"
#include "net/rsa.h"

#include "rsprot_buf.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/*
 * The server's identity. Fixed, and matching every manifest's rsa_mod: the client
 * encrypts the login block with (E=10001, N), this decrypts with (D, N).
 */
static const char* MOCK_RSA_D =
    "795ae97353fb30c7d069891454220c40d0c006732e9180cd3b74f0fcd02a74980d363ffc0a19e8cfe13b7d556"
    "b8874e22576d0e3bb214b8bbfdcdee7295036a63ad32111d525f65546d3bae015c190654a52424f1a946d4135"
    "1f17a48e80fe0a33a0118c8c436f810f2585cf874828890d486c26ac1cd29a824d2fdac6032305";

/* The modulus, stated once and shared by both halves. */
const char* const TORIRSSERVER_RSA_PUBLIC_EXPONENT = "10001";
const char* const TORIRSSERVER_RSA_PUBLIC_MODULUS =
    "c30fcbc01e071ff224ea1a6508052d1140f87abaf8f40f7004efa59926708e5d99e2bc832fdca8276482dd0d6"
    "90f644156850f47886f8032b3e9aa52508d24e8c9b7c50b8d8b8716fb8c3993bb6ce15e2124883edb7aaa7241"
    "a8b530f806c61cd1345879413fc105980a4f5fcdb3f0d743b14b16228b4d1496c83d3755a78a19";

#define MOCK_RSA_N TORIRSSERVER_RSA_PUBLIC_MODULUS

#define SESSION_ID 0x0102030405060708ULL

/* ------------------------------------------------------------------ */
/* Lifetime                                                            */
/* ------------------------------------------------------------------ */

void
ToriRSServer_SessionInit(
    struct ToriRSServerSession* session,
    const struct ToriRSServerTransport* transport,
    int verbose)
{
    memset(session, 0, sizeof(*session));
    session->transport = *transport;
    session->state = TORIRSSERVER_SESSION_INIT;
    session->verbose = verbose;
    /* Not memset's 0, which is a real opcode — a zeroed session would decode
     * its first byte as the body of a packet nobody sent. */
    session->pending_opcode = -1;
}

void
ToriRSServer_SessionFree(struct ToriRSServerSession* session)
{
    isaac_free(session->cipher_out);
    isaac_free(session->cipher_in);
    session->cipher_out = NULL;
    session->cipher_in = NULL;
    ToriMem_Free(ToriMem_ServerNet(), session->in);
    session->in = NULL;
    session->in_len = 0;
    session->in_cap = 0;
    /* A login that never reached the world leaves its prefetched save. */
    ToriMem_Free(ToriMem_ServerPlayers(), session->save_bytes);
    session->save_bytes = NULL;
    session->save_prefetched = 0;
    memset(session->auth_pass, 0, sizeof(session->auth_pass));
    if( session->transport.close )
        session->transport.close(session->transport.ctx);
    session->state = TORIRSSERVER_SESSION_DEAD;
}

void
ToriRSServer_SessionKill(struct ToriRSServerSession* session)
{
    session->state = TORIRSSERVER_SESSION_DEAD;
}

int
ToriRSServer_SessionAlive(const struct ToriRSServerSession* session)
{
    return session->state != TORIRSSERVER_SESSION_DEAD;
}

int
ToriRSServer_SessionPollfd(const struct ToriRSServerSession* session)
{
    if( !session->transport.pollfd )
        return -1;
    return session->transport.pollfd(session->transport.ctx);
}

int
ToriRSServer_SessionBuffered(const struct ToriRSServerSession* session)
{
    if( !session->transport.buffered )
        return 0;
    return session->transport.buffered(session->transport.ctx);
}

int
ToriRSServer_SessionPendingOut(const struct ToriRSServerSession* session)
{
    if( !session->transport.pending )
        return 0;
    return session->transport.pending(session->transport.ctx);
}

int
ToriRSServer_SessionPendingIn(const struct ToriRSServerSession* session)
{
    return session->in_len;
}

int
ToriRSServer_SessionSend(
    struct ToriRSServerSession* session,
    const uint8_t* data,
    int len)
{
    if( session->state == TORIRSSERVER_SESSION_DEAD || !session->transport.send )
        return -1;
    return session->transport.send(session->transport.ctx, data, len);
}

int
ToriRSServer_SessionLoginAnswered(const struct ToriRSServerSession* session)
{
    assert(session);
    return !session->reconnect && !session->login_ok_pending;
}

int
ToriRSServer_SessionTakeLogin(struct ToriRSServerSession* session)
{
    int raised = session->login_raised;

    session->login_raised = 0;
    return raised;
}

/* ------------------------------------------------------------------ */
/* Buffer                                                             */
/* ------------------------------------------------------------------ */

/** Drop `count` consumed bytes off the front. */
/* The input buffer's starting size, and what a drained one shrinks to. */
#define SESSION_IN_MIN 4096

static void
consume(
    struct ToriRSServerSession* session,
    int count)
{
    if( count <= 0 )
        return;
    if( count >= session->in_len )
    {
        session->in_len = 0;
        /* Drained: back to the starting size, so a session between packets
         * holds 4 KB rather than whatever its largest packet needed. */
        if( session->in_cap > SESSION_IN_MIN )
        {
            session->in = ToriMem_Realloc(ToriMem_ServerNet(), session->in, SESSION_IN_MIN);
            assert(session->in);
            session->in_cap = SESSION_IN_MIN;
        }
        return;
    }
    memmove(session->in, session->in + count, (size_t)(session->in_len - count));
    session->in_len -= count;
}

/*
 * Pull one read's worth. Returns 0 when the peer is gone.
 *
 * Exactly one recv, never a loop, and that is a correctness requirement rather
 * than a simplification: an accepted socket is blocking, so the caller's
 * select() is what guarantees the *first* read returns. A second read has no
 * such guarantee and would park the whole server until the client happened to
 * say something else.
 *
 * The cost is that a burst larger than the buffer spans several pumps, which
 * costs nothing — each pump consumes what it can and the next one continues.
 */
static int
fill(struct ToriRSServerSession* session)
{
    int space;
    int got;

    /* Room for at least a few KB more, doubling toward the maximum. */
    if( session->in_cap - session->in_len < SESSION_IN_MIN &&
        session->in_cap < TORIRSSERVER_SESSION_IN_MAX )
    {
        int cap = session->in_cap ? session->in_cap * 2 : SESSION_IN_MIN;

        if( cap > TORIRSSERVER_SESSION_IN_MAX )
            cap = TORIRSSERVER_SESSION_IN_MAX;
        session->in = ToriMem_Realloc(ToriMem_ServerNet(), session->in, (size_t)cap);
        assert(session->in);
        session->in_cap = cap;
    }
    space = session->in_cap - session->in_len;
    if( space <= 0 )
    {
        /*
         * A full buffer that the reader could not consume from means the peer
         * sent a packet longer than TORIRSSERVER_SESSION_IN_MAX, which no revision
         * does. Dropping the session beats spinning on a read that can never
         * make progress.
         */
        fprintf(stderr, "torirsserver: inbound buffer full (%d bytes), dropping session\n",
                session->in_len);
        return 0;
    }

    got = session->transport.recv(session->transport.ctx, session->in + session->in_len, space);
    if( got < 0 )
        return 0;
    /* got == 0 is "nothing available yet" — not an error, and specifically not
     * end-of-stream: a WebSocket read can deliver less than one whole frame. */
    session->in_len += got;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Handshake                                                          */
/* ------------------------------------------------------------------ */

/**
 * Does this world speak the revision-239 login block?
 *
 * Read off the wire adapter rather than a second setting: "which bytes we
 * write" and "which bytes we expect" are one decision, and letting them be two
 * is how a server ends up parsing one revision and answering in another.
 */
static int
login_is_239(const struct ToriRSServer* srv)
{
    const struct ToriRSServerWire* wire = (srv && srv->wire) ? srv->wire
                                                        : ToriRSServer_WireDefault();
    return wire->revision >= 239;
}

/**
 * Does this world speak the revision-1 login (the 2013 launch client)?
 * A one-byte handshake answer, a login block of {version, RSA, XTEA} with no
 * header fields, and a seven-byte response: see step_login_os1.
 */
static int
login_is_os1(const struct ToriRSServer* srv)
{
    const struct ToriRSServerWire* wire = (srv && srv->wire) ? srv->wire
                                                        : ToriRSServer_WireDefault();
    return wire->revision == 1;
}

/*
 * TORIRSSERVER_STAFF_LEVEL: the staffModLevel every login is given at least
 * (an account with `admin = 1` always gets 2).
 *
 * Keep normal sessions at the golden value 0, but let an isolated integration
 * run opt into the client's own CLIENT_CHEAT path.  The mock already exposes
 * ::commands specifically so a session can be steered repeatably; rev239 will
 * only encode those commands as CLIENT_CHEAT when the login response
 * advertises staff privileges. Without this switch, real AWT input silently
 * becomes public chat and never reaches handle_cheat().
 */
static int
login_staff_level(void)
{
    char const* configured = getenv("TORIRSSERVER_STAFF_LEVEL");
    char* end = NULL;
    long parsed;

    if( !configured || !configured[0] )
        return 0;
    parsed = strtol(configured, &end, 10);
    if( end == configured || *end != '\0' )
        return 0;
    if( parsed < 0 )
        return 0;
    if( parsed > 3 )
        return 3;
    return (int)parsed;
}

/* ------------------------------------------------------------------ */
/* JS5                                                                 */
/* ------------------------------------------------------------------ */

/*
 * The cache the JS5 service serves, opened once for the process.
 *
 * Lazy and shared rather than per-session: it is a pair of read-only file
 * handles plus a computed master index, and a client opens JS5 and the game as
 * two separate connections, so per-session would rebuild the master index on
 * every reconnect.
 *
 * TORIRSSERVER_JS5_CACHE overrides the directory. It defaults to the same cache the
 * world boots from, because serving one revision's content while the world
 * reads another is a mismatch nothing downstream can detect.
 */
static struct Js5ServerCache* g_js5;
static int g_js5_tried;

/*
 * How far ahead of the peer the JS5 service will run before it stops building
 * answers. Half a megabyte is several whole groups in flight -- enough that a
 * download never waits on the loop -- and two orders of magnitude below
 * TORIRSSERVER_CONN_OUT_MAX, so a session that trips this is throttled rather
 * than dropped.
 */
#define TORIRSSERVER_JS5_BACKLOG_MAX (512 * 1024)

static struct Js5ServerCache*
js5_cache(void)
{
    if( !g_js5_tried )
    {
        char const* dir = getenv("TORIRSSERVER_JS5_CACHE");
        if( !dir )
            dir = getenv("TORIRSSERVER_CACHE");
        if( !dir )
            dir = TORIRSSERVER_CACHE_DIR_DEFAULT;
        g_js5_tried = 1;
        g_js5 = Js5ServerCacheOpen(dir);
    }
    return g_js5;
}

void
ToriRSServer_SessionJs5Release(void)
{
    Js5ServerCacheFree(g_js5);
    g_js5 = NULL;
    g_js5_tried = 0;
}

void
ToriRSServer_SessionJs5OpenPinned(const char* client_dir)
{
    char const* dir = getenv("TORIRSSERVER_JS5_CACHE");

    assert(client_dir);
    if( !dir || !dir[0] )
        dir = client_dir;
    else
        fprintf(stderr,
                "torirsserver: JS5 serves TORIRSSERVER_JS5_CACHE=%s, not the client cache %s "
                "the server cache was checked against\n",
                dir, client_dir);
    Js5ServerCacheFree(g_js5);
    g_js5 = Js5ServerCacheOpen(dir);
    g_js5_tried = 1;
    if( g_js5 )
        Js5ServerCacheSetPinned(g_js5, true);
}

int
ToriRSServer_SessionJs5Reload(void)
{
    if( !g_js5 )
        return 1;
    return Js5ServerCacheReload(g_js5) > 0;
}

struct Js5ServerCache*
ToriRSServer_SessionJs5Prepare(const char* client_dir)
{
    char const* override = getenv("TORIRSSERVER_JS5_CACHE");

    assert(client_dir);
    /* g_js5 is set at boot and only swapped at the tick: reading whether it
     * exists from the reload's worker is safe. */
    if( (override && override[0]) || !g_js5 )
        return NULL;
    return Js5ServerCacheOpen(client_dir);
}

void
ToriRSServer_SessionJs5Take(struct Js5ServerCache* prepared)
{
    assert(prepared);
    assert(g_js5);
    Js5ServerCacheTake(g_js5, prepared);
}

void
ToriRSServer_SessionJs5Discard(struct Js5ServerCache* prepared)
{
    Js5ServerCacheFree(prepared);
}

int
ToriRSServer_SessionJs5Switch(const char* client_dir)
{
    char const* override = getenv("TORIRSSERVER_JS5_CACHE");

    assert(client_dir);
    if( override && override[0] )
        return ToriRSServer_SessionJs5Reload();
    if( !g_js5 )
        return 1;
    return Js5ServerCacheReloadFrom(g_js5, client_dir) > 0;
}

int
ToriRSServer_SessionJs5ReferenceCrcs(
    uint32_t* crc,
    int capacity)
{
    struct Js5ServerCache* js5 = js5_cache();
    struct Js5ServerBlob blob;
    int count;

    assert(crc);
    assert(capacity > 0);
    if( !js5 )
        return 0;
    memset(&blob, 0, sizeof(blob));
    if( Js5ServerCacheLoad(js5, 255, 255, &blob) != JS5_SERVER_CACHE_OK )
        return 0;
    /* [0] compression (none), [1..4] length, then (crc, version) per index. */
    count = blob.size > 5 ? (int)((blob.size - 5) / 8) : 0;
    if( count > capacity )
        count = capacity;
    for( int i = 0; i < count; i++ )
    {
        const uint8_t* e = blob.data + 5 + 8 * (size_t)i;

        crc[i] = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
    }
    Js5ServerBlobFree(&blob);
    return count;
}

/**
 * The JS5 handshake: p1 15, p4 revision, p4 seed x4 -> p1 status (no seeds
 * at revision 1).
 *
 * The revision to accept is the world's own (`--rev`): both clients announce
 * their cache's revision, so a fixed 239 here refused every osrs241 client.
 * `TORIRSSERVER_JS5_REV` overrides it, because the revision a client
 * announces and the revision whose content a cache holds are two different
 * facts that drift apart between the day a cache is archived and the day the
 * game updates. Answering 6 (out of date) is what a client reports as
 * `error_game_js5connect_outofdate`.
 */
static int
step_js5_init(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    uint8_t status;
    int client_rev;
    char const* want = getenv("TORIRSSERVER_JS5_REV");
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    int accept_rev = want ? atoi(want) : wire->revision;

    if( session->in_len < 1 + 4 )
        return 0; /* the revision has not arrived */
    client_rev = (session->in[1] << 24) | (session->in[2] << 16) |
                 (session->in[3] << 8) | session->in[4];
    /* Revision 1 (OldSchool's 2013 launch build) sends no seeds: its revision
     * is the whole handshake (js5/js5.c, js5/server/js5_server_session.c). */
    if( client_rev == 1 )
        consume(session, 1 + 4);
    else if( session->in_len < 1 + 20 )
        return 0; /* the whole handshake has not arrived */
    else
        consume(session, 1 + 20);

    if( !js5_cache() )
    {
        fprintf(stderr, "torirsserver: JS5 requested but no cache could be opened\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( client_rev != accept_rev )
    {
        fprintf(stderr, "torirsserver: JS5 client revision %d, serving %d -> out of date\n",
                client_rev, accept_rev);
        status = 6;
        ToriRSServer_SessionSend(session, &status, 1);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    status = 0;
    if( ToriRSServer_SessionSend(session, &status, 1) < 0 )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    fprintf(stderr, "torirsserver: JS5 session opened at revision %d\n", client_rev);
    session->state = TORIRSSERVER_SESSION_JS5;
    return 1;
}

/**
 * Serve whatever whole JS5 requests are buffered.
 *
 * A request is four bytes: opcode, archive, group. Opcodes 2, 3 and 4 are
 * flow-control and XOR hints a server may ignore; 0 and 1 are prefetch and
 * urgent, which differ only in queue priority and not in the answer.
 */
static int
step_js5_serve(struct ToriRSServerSession* session)
{
    struct Js5ServerCache* js5 = js5_cache();
    int served = 0;

    while( session->in_len >= 4 )
    {
        /*
         * Backpressure, and the reason it has to exist here.
         *
         * A request is four bytes and its answer is a whole cache group, so a
         * client that pipelines its prefetch queue -- which is how every
         * client primes a cache -- asks for tens of megabytes in one read.
         * Answering all of it in one pump was fine while a JS5 connection had
         * a process to itself and a blocking write: the kernel refused, the
         * child parked, and the queue never existed. A host that carries every
         * connection on one thread cannot park, so its transport queues
         * instead, and without this the queue IS the download.
         *
         * Returning "did not advance" stops the pump with the remaining
         * requests still buffered; the host re-enters when the socket has
         * drained. Nothing is lost and nothing is reordered.
         */
        if( served && ToriRSServer_SessionPendingOut(session) > TORIRSSERVER_JS5_BACKLOG_MAX )
            return 0;

        int opcode = session->in[0];
        int archive = session->in[1];
        int group = (session->in[2] << 8) | session->in[3];
        size_t out_size = 0u;
        uint8_t* out = NULL;

        consume(session, 4);
        served = 1;

        if( opcode == 2 || opcode == 3 || opcode == 4 )
            continue;
        if( opcode != 0 && opcode != 1 )
        {
            fprintf(stderr, "torirsserver: unknown JS5 request opcode %d\n", opcode);
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 1;
        }

        enum Js5ServerCacheResult result =
            Js5ServerCacheBuildResponse(js5, archive, group, &out, &out_size);
        if( result == JS5_SERVER_CACHE_OK &&
            ToriRSServer_SessionSend(session, out, (int)out_size) < 0 )
        {
            ToriMem_Free(ToriMem_ServerNet(), out);
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 1;
        }
        /*
         * Log served groups too, not only missing ones.
         *
         * Logging failures alone reads as silence when everything is fine AND
         * when the client is asking for nothing at all — and those are very
         * different situations. A black screen with a healthy packet stream is
         * exactly the case where the difference matters: it says whether the
         * client is failing to load the map or failing to ask for it.
         */
        {
            /* Its own switch (TORIRSSERVER_TRACE_JS5=1) rather than --verbose: the
             * client issues six figures of prefetch requests, so this is the
             * one trace that has to be separable from everything else. */
            static int trace = -1;

            if( trace < 0 )
            {
                char const* v = getenv("TORIRSSERVER_TRACE_JS5");
                trace = (v && *v && *v != '0') ? 1 : 0;
            }
            if( trace || session->verbose )
            {
                if( result == JS5_SERVER_CACHE_OK )
                    fprintf(stderr, "torirsserver: JS5 %s %d/%d -> %zu bytes\n",
                            opcode == 1 ? "urgent" : "prefetch", archive, group,
                            out_size);
                else
                    fprintf(stderr, "torirsserver: JS5 has no %d/%d\n", archive, group);
            }
        }
        ToriMem_Free(ToriMem_ServerNet(), out);
    }
    return served;
}

/*
 * Step 1: INIT_GAME_CONNECTION. One byte in, nine out.
 *
 * Returns 1 when it advanced, 0 when it needs more bytes.
 */
static int
step_init(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    uint8_t out[16];
    struct RsprotBuf buf;

    if( session->in_len < 1 )
        return 0;
    /*
     * One socket, two services, chosen by this byte: 14 is a game login and 15
     * is a JS5 cache download. A vanilla OldSchool client always opens JS5
     * first and treats a refusal as "unable to connect to the update server",
     * so answering only 14 produces a client that never reaches its login
     * screen -- which is not a symptom that points anywhere near here.
     */
    if( session->in[0] == 15 )
        return step_js5_init(session, srv);

    if( session->in[0] != 14 )
    {
        fprintf(stderr, "torirsserver: expected opcode 14 or 15, got %d\n", session->in[0]);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    consume(session, 1);

    rsprot_buf_wrap(&buf, out, sizeof(out));
    rsprot_p1(&buf, 0);
    /* Revision 1 reads the status byte and nothing else: its login block has
     * no session key to echo (Client.login, loginStep 3). */
    if( !login_is_os1(srv) )
        rsprot_p8_12345678(&buf, (int64_t)SESSION_ID);
    if( ToriRSServer_SessionSend(session, out, (int)buf.wpos) < 0 )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    session->state = TORIRSSERVER_SESSION_LOGIN;
    return 1;
}

/*
 * Step 2: GAMELOGIN, its RSA block, and arming both ciphers.
 *
 * Returns 1 when it advanced, 0 when it needs more bytes. Unlike the old
 * straight-line version this re-enters cleanly on a block split across reads —
 * nothing is consumed until the whole thing is present.
 */
/* A password check's refusal: say so to the client and end the session.
 * Returns 1 when the login was refused. */
static int
login_refused(
    struct ToriRSServerSession* session,
    const char* user,
    int auth,
    int auth_type)
{
    if( auth == TORIRSSERVER_AUTH_REFUSED || auth == TORIRSSERVER_AUTH_UNUSABLE ||
        auth == TORIRSSERVER_AUTH_WEAK || auth == TORIRSSERVER_AUTH_MANAGED )
    {
        uint8_t refused = OSRS_LOGINRES_INVALID_USER_OR_PASS;

        fprintf(stderr, "torirsserver: login refused for '%s': %s\n", user,
                auth == TORIRSSERVER_AUTH_REFUSED
                    ? (auth_type == OSRS_LOGIN_AUTH_TOKEN ? "one-time login token not valid for this account"
                                                          : "wrong password")
                : auth == TORIRSSERVER_AUTH_WEAK
                    ? "no account, and the password breaks the rules, so it was not claimed"
                : auth == TORIRSSERVER_AUTH_MANAGED
                    ? "the account is linked to a site login; it signs in only through it"
                    : "unusable name or empty password");
        /* 3 is "invalid username or password" at 230 and 239 alike. */
        ToriRSServer_SessionSend(session, &refused, 1);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( auth == TORIRSSERVER_AUTH_ONLINE || auth == TORIRSSERVER_AUTH_UNAVAILABLE )
    {
        /* Jagex's own two: 5 "Your account is already logged in. Try again in
         * 60 secs...", 8 "Unable to connect. Login server offline."
         * (LostCity_OS1 jagex3/jstring/Text.java LOGIN5_*, LOGIN8_*). */
        uint8_t refused = auth == TORIRSSERVER_AUTH_ONLINE ? OSRS_LOGINRES_ALREADY_ONLINE
                                                           : OSRS_LOGINRES_LOGIN_SERVER_OFFLINE;

        fprintf(stderr, "torirsserver: login refused for '%s': %s\n", user,
                auth == TORIRSSERVER_AUTH_ONLINE
                    ? "another world holds the character (the account server's lease)"
                    : "the account server did not answer");
        ToriRSServer_SessionSend(session, &refused, 1);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( auth == TORIRSSERVER_AUTH_CLAIMED )
        fprintf(stderr, "torirsserver: '%s' had no password; the one it logged in with is now its password\n",
                user);
    return 0;
}

/* On a world that checks passwords, a name longer than the session keeps is
 * refused before anything is asked for it: `display_name` would hold only its
 * beginning, and the account checked would not be the character played.
 * Returns 1 when the login was refused. */
static int
login_name_refused(
    struct ToriRSServerSession* session,
    const struct ToriRSServer* srv,
    const char* user)
{
    if( !srv->check_passwords || strlen(user) < sizeof(session->display_name) )
        return 0;
    return login_refused(session, user, TORIRSSERVER_AUTH_UNUSABLE, OSRS_LOGIN_AUTH_PASSWORD);
}

/*
 * The login block's reference-table CRCs against the client cache this world
 * serves, when its server revconfig says `[login] check_crcs = 1`
 * (torirs_server_revconfig.h). `body` is the decrypted XTEA body, whose last
 * 4 * count bytes are the CRC block in the revision's slots
 * (login_osrs_block.h). The comparison is with the JS5 store's master index:
 * what a JS5 client would download to match.
 *
 * A mismatch is answered with the revision's "game updated" response
 * (OSRS_LOGINRES_CLIENT_OUT_OF_DATE, 6: the profile's "RuneScape has been
 * updated!" text) before anything is raised, so no session or player is
 * made; the log names every index that differs. 1 after such a refusal, 0
 * when the login goes on (also with the check off).
 */
const char*
ToriRSServer_WorldPackName(void)
{
    const struct ToriRSServerCache* running = ToriRSServer_ServCacheRunning();

    /* A world booted from no server cache (the server pack beside a Jagex
     * cache) has no stamp, and states the none name: it holds a login to its
     * revision only (ToriRSServer_LoginAgreementHolds). */
    return running ? running->stamp.name : OSRS_LOGIN_PACK_NONE;
}

int
ToriRSServer_LoginAgreementHolds(
    const struct ToriRSServerWire* wire,
    const char* world_pack,
    int marked,
    const uint8_t* body,
    int body_len,
    int* pos,
    char* why,
    size_t why_size)
{
    char revision[OSRS_LOGIN_AGREEMENT_NAME_MAX];
    char pack[OSRS_LOGIN_AGREEMENT_NAME_MAX];

    assert(wire);
    assert(world_pack);
    assert(world_pack[0]);
    assert(pos);
    assert(why);
    assert(why_size > 0);
    if( !marked )
    {
        /* A stock client states no names and is judged as it always was --
         * except by a world on a derived revision, whose wide forms it
         * cannot read. */
        if( !wire->wide_ids )
            return 1;
        snprintf(why, why_size,
                 "client said nothing (a stock login), stamp says %s/%s: a stock client cannot "
                 "read %s's wide ids",
                 wire->name, world_pack, wire->name);
        return 0;
    }
    assert(body || body_len == 0);
    if( !osrs_login_agreement_name_read(body, body_len, pos, revision) )
    {
        snprintf(why, why_size,
                 "client said no readable revision (empty, over %d bytes or unterminated), "
                 "stamp says %s/%s",
                 OSRS_LOGIN_AGREEMENT_NAME_MAX - 1, wire->name, world_pack);
        return 0;
    }
    if( !osrs_login_agreement_name_read(body, body_len, pos, pack) )
    {
        snprintf(why, why_size,
                 "client said %s and no readable pack revconfig (empty, over %d bytes or "
                 "unterminated), stamp says %s/%s",
                 revision, OSRS_LOGIN_AGREEMENT_NAME_MAX - 1, wire->name, world_pack);
        return 0;
    }
    /* A world of no pack has no stamp to hold the client's pack to: it was
     * booted from the server pack, which no pack revconfig built, while the
     * client states what its revconfig names. Refusing there refused every
     * client of the live world (2026-12-11). The revision is compared on
     * every world: it is what the wire's ids are read by. */
    if( strcmp(revision, wire->name) == 0 &&
        (strcmp(world_pack, OSRS_LOGIN_PACK_NONE) == 0 || strcmp(pack, world_pack) == 0) )
        return 1;
    snprintf(why, why_size, "client said %s/%s, stamp says %s/%s", revision, pack, wire->name,
             world_pack);
    return 0;
}

/*
 * The ToriRS agreement (login_osrs_block.h): after the username, a marked
 * login states the revision its client speaks and the pack revconfig its
 * cache was built from. Both are compared with this world's wire and stamp,
 * always -- the one check that holds for a cache JS5 filled, which carries
 * no pack.stamp to refuse it at the client's boot: such a client reads its
 * cache narrow, and a world that serves osrs243_<set> would otherwise hand it
 * ids it decodes as others. An unmarked (stock) login is refused only by a
 * derived-revision world. 1 after a refusal, answered 6 like a CRC mismatch.
 */
static int
login_build_refused(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv,
    const uint8_t* body,
    int body_len,
    int pos,
    const char* user)
{
    const struct ToriRSServerWire* wire;
    char why[512];
    uint8_t refused = OSRS_LOGINRES_CLIENT_OUT_OF_DATE;

    assert(session);
    assert(user);
    wire = (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    if( ToriRSServer_LoginAgreementHolds(wire, ToriRSServer_WorldPackName(),
                                         session->torirs_control, body, body_len, &pos, why,
                                         sizeof(why)) )
        return 0;
    fprintf(stderr, "torirsserver: login refused for '%s': %s; answered %d (game updated)\n",
            user, why, refused);
    ToriRSServer_SessionSend(session, &refused, 1);
    session->state = TORIRSSERVER_SESSION_DEAD;
    return 1;
}

static int
login_crcs_refused(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv,
    const uint8_t* body,
    int body_len,
    const char* user)
{
    const struct ToriRSServerRevconfig* rc = ToriRSServer_Revconfig();
    const struct ToriRSServerWire* wire;
    struct OsrsLoginCrcLayout layout;
    uint32_t sent[OSRS_LOGIN_CRC_MAX];
    uint8_t present[OSRS_LOGIN_CRC_MAX];
    uint32_t served[OSRS_LOGIN_CRC_MAX];
    int served_count;
    char differ[512];
    size_t used = 0;
    int differing = 0;
    uint8_t refused = OSRS_LOGINRES_CLIENT_OUT_OF_DATE;

    assert(session);
    assert(body);
    assert(user);
    if( !rc || !rc->check_crcs )
        return 0;
    wire = (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();
    layout = osrs_login_crc_layout(wire->revision);
    memset(served, 0, sizeof(served));
    served_count = ToriRSServer_SessionJs5ReferenceCrcs(served, OSRS_LOGIN_CRC_MAX);
    differ[0] = '\0';
    if( body_len < 4 * layout.count )
    {
        snprintf(differ, sizeof(differ), " the block is %d bytes, too short for its %d CRCs",
                 body_len, layout.count);
        differing = 1;
    }
    else if( served_count <= 0 )
    {
        snprintf(differ, sizeof(differ), " this world's JS5 store has no master index to check "
                                         "them against");
        differing = 1;
    }
    else
    {
        osrs_login_crc_decode(layout, body + body_len - 4 * layout.count, sent, present);
        for( int index = 0; index < OSRS_LOGIN_CRC_MAX; index++ )
        {
            uint32_t want = index < served_count ? served[index] : 0u;

            if( !present[index] || sent[index] == want )
                continue;
            differing++;
            if( used < sizeof(differ) )
                used += (size_t)snprintf(differ + used, sizeof(differ) - used,
                                         " index %d (client %08x, served %08x)", index,
                                         (unsigned)sent[index], (unsigned)want);
        }
    }
    if( !differing )
        return 0;
    fprintf(stderr,
            "torirsserver: login refused for '%s': its cache is not the client cache this world "
            "serves (wire %s, CRC slots from %s):%s; answered %d (game updated)\n",
            user, wire->name, layout.source, differ, refused);
    ToriRSServer_SessionSend(session, &refused, 1);
    session->state = TORIRSSERVER_SESSION_DEAD;
    return 1;
}

/* Everything a login does once its password (if any) is settled: the name,
 * the staff level, the response, the ciphers. Shared by the inline check and
 * ToriRSServer_SessionAuthDone. */
static int
login_finish(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv,
    const char* user,
    const int32_t seed[4],
    uint64_t claimed,
    int payload_len,
    int admin,
    int record)
{
    int32_t seed_in[4];
    uint8_t ok = 2;

    /*
     * The session keeps the name; it does NOT write it onto the player here.
     * ToriRSServer_WorldInit memsets the whole player struct and runs after this,
     * so a name written now is a name silently erased — which is exactly what
     * used to happen, and why `displayname` in a script reported nothing. The
     * caller copies it across with ToriRSServer_WorldSetDisplayName once the
     * world is up.
     */
    snprintf(session->display_name, sizeof(session->display_name), "%s",
             user[0] ? user : "Player");

    /* The staff level, for a login and a reconnect alike: the response below
     * carries it at 239, and the player gets it whatever the revision. An
     * account's admin flag holds whatever the server's settings: an admin
     * may cheat everywhere, and the rev-239 client sends a `::command` as a
     * cheat only when this level says staff. */
    session->account_admin = admin;
    session->account_record = record;
    session->staff_level = login_staff_level();
    if( session->account_admin && session->staff_level < 2 )
        session->staff_level = 2;
    if( session->staff_level > 0 )
        fprintf(stderr, "torirsserver: '%s' is staff, staffModLevel=%d\n", user,
                session->staff_level);
    fprintf(stderr, "torirsserver: %s user='%s' session=%s\n",
            session->reconnect ? "reconnect" : "login", user,
            claimed == SESSION_ID ? "ok" : "MISMATCH");

    consume(session, 3 + payload_len);

    /*
     * A reconnect's response is deferred, not skipped.
     *
     * RECONNECT_OK carries the player-info init block, and that block states
     * where the player is — which is not known until the world is up and the
     * save has been read. So the world's login path sends it (see
     * ToriRSServer_WorldLogin), and the only thing that happens here is arming the
     * ciphers, exactly as a fresh login does. Nothing is sent in between, so
     * the client still sees the response ahead of the first game packet.
     */
    if( session->reconnect )
    {
        /* fall through to the cipher arming below */
    }
    else if( login_is_239(srv) || login_is_os1(srv) )
    {
        /*
         * LoginResponse.Ok is composed here and sent by the world login.
         * Revision 1's response states the slot too (2, then staff level,
         * player mod, the index, members), so it waits for the same reason.
         *
         * Everything it carries except one field is known now; that field is
         * `index`, the slot the client will treat as itself, and it is not.
         * See `login_ok_pending` in torirs_server_session.h — the pool slot is
         * handed out by whichever host answers the login this function is
         * about to raise, so reading `session->player` here named nobody and
         * every client was told it was index 1.
         *
         * The body below is therefore written by
         * ToriRSServer_SessionSendLoginOk, which runs once there is a player
         * to ask. The staff level was resolved above, because it is a
         * property of the account rather than of the slot.
         *
         * A bare `0x02` is what this server used to send, and at 239 that is
         * not "a shorter response", it is a desync: the client reads a length
         * and then 34 bytes, so it swallows the first 35 bytes of the login
         * burst as though they were the response body. The burst that follows
         * then starts mid-packet. Nothing reports an error — the client simply
         * never sees the packets it ate, which reads as "the server didn't send
         * them".
         */
        session->login_ok_pending = 1;
    }
    else if( ToriRSServer_SessionSend(session, &ok, 1) < 0 )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    /* The client seeds its out-cipher with the raw seed and its in-cipher with
     * seed + 50, so the server is the mirror image. */
    for( int i = 0; i < 4; i++ )
        seed_in[i] = seed[i] + 50;
    session->cipher_out = isaac_new(seed_in, 4);
    session->cipher_in = isaac_new((int32_t*)seed, 4);
    if( !session->cipher_out || !session->cipher_in )
    {
        fprintf(stderr, "torirsserver: isaac_new failed\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    session->state = TORIRSSERVER_SESSION_ONLINE;
    session->login_raised = 1;
    return 1;
}

/*
 * Step 2 at revision 1: the 2013 launch client's login block, from its own
 * writer (Client.login, loginStep 5):
 *
 *   p1 16 (login) or 18 (reconnect), p2 length, then
 *   p4 version (1)
 *   p2 RSA length, RSA { p1 10, p4 seed x4, p8 0, pjstr password }
 *   XTEA keyed by the seed, whole 8-byte blocks only:
 *     { pjstr username, p1 lowmem, 24-byte uid, p4 x16 archive CRCs }
 *
 * A reconnect carries the same block -- name and password -- and the client
 * accepts a full login (2) in answer to it as well as reconnectDone (15). It
 * is answered as a fresh login: the world's raise takes the character over
 * from the dropped session, which is what the 239 seed handshake protects and
 * this revision has nothing to say about. The CRCs are not checked; neither
 * are they at the other revisions.
 */
static int
step_login_os1(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    struct RsprotBuf in;
    struct RsprotBuf body;
    struct rsa rsa;
    uint8_t plain[512];
    int payload_len;
    int rsa_size;
    int plain_len;
    int body_off;
    int body_len;
    int version;
    int32_t seed[4];
    char user[64];
    char pass[64];

    if( session->in_len < 3 )
        return 0;
    if( session->in[0] != OSRS_LOGIN_GAMELOGIN && session->in[0] != OSRS_LOGIN_GAMERECONNECT )
    {
        fprintf(stderr, "torirsserver: expected opcode 16 or 18, got %d\n", session->in[0]);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    payload_len = (session->in[1] << 8) | session->in[2];
    if( payload_len < 6 || payload_len > TORIRSSERVER_SESSION_IN_MAX - 3 )
    {
        fprintf(stderr, "torirsserver: bad login block length (%d)\n", payload_len);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( session->in_len < 3 + payload_len )
        return 0;
    if( session->in[0] == OSRS_LOGIN_GAMERECONNECT )
        fprintf(stderr, "torirsserver: revision-1 reconnect, answered as a fresh login\n");
    session->reconnect = 0;

    rsprot_buf_wrap_read(&in, session->in + 3, (size_t)payload_len);
    version = rsprot_g4_1234(&in);
    rsa_size = rsprot_g2_12(&in);
    body_off = 3 + 6 + rsa_size;
    body_len = payload_len - 6 - rsa_size;
    if( !rsprot_buf_ok(&in) || rsa_size <= 0 || body_len < 0 )
    {
        fprintf(stderr, "torirsserver: revision-1 login block malformed (rsa %d of %d)\n",
                rsa_size, payload_len);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( version != 1 )
    {
        /* 6: "RuneScape has been updated! Please reload this page." */
        uint8_t refused = 6;

        fprintf(stderr, "torirsserver: revision-1 world, client announced version %d\n", version);
        ToriRSServer_SessionSend(session, &refused, 1);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    if( rsa_init(&rsa, MOCK_RSA_D, MOCK_RSA_N) != 0 )
    {
        fprintf(stderr, "torirsserver: rsa_init failed\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    plain_len = rsa_crypt(&rsa, session->in + 9, (size_t)rsa_size, plain, sizeof(plain));
    if( plain_len <= 0 )
    {
        fprintf(stderr, "torirsserver: rsa decrypt failed\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    rsprot_buf_wrap_read(&in, plain, (size_t)plain_len);
    {
        int check = rsprot_g1(&in);

        if( check != 10 )
        {
            fprintf(stderr,
                    "torirsserver: RSA check byte is %d, expected 10 — the client's "
                    "modulus does not match this server's key\n",
                    check);
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 1;
        }
    }
    for( int i = 0; i < 4; i++ )
        seed[i] = rsprot_g4_1234(&in);
    memcpy(session->seed, seed, sizeof(session->seed));
    memset(session->presented_seed, 0, sizeof(session->presented_seed));
    (void)rsprot_g8_12345678(&in);
    rsprot_gjstr_copy(&in, pass, sizeof(pass));
    if( !rsprot_buf_ok(&in) )
    {
        fprintf(stderr, "torirsserver: revision-1 RSA block truncated\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    xteas_decrypt((char*)session->in + body_off, body_len, seed);
    rsprot_buf_wrap_read(&body, session->in + body_off, (size_t)body_len);
    rsprot_gjstr_copy(&body, user, sizeof(user));
    (void)rsprot_g1(&body); /* lowmem */
    if( !rsprot_buf_ok(&body) || !user[0] )
    {
        fprintf(stderr, "torirsserver: revision-1 login body has no username\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    if( login_name_refused(session, srv, user) )
        return 1;
    if( srv->check_passwords && session->auth_async )
    {
        snprintf(session->auth_user, sizeof(session->auth_user), "%s", user);
        snprintf(session->auth_pass, sizeof(session->auth_pass), "%s", pass);
        memset(pass, 0, sizeof(pass));
        session->auth_kind = TORIRSSERVER_SESSION_AUTH_PASSWORD;
        memcpy(session->auth_seed, seed, sizeof(session->auth_seed));
        session->auth_claimed = SESSION_ID;
        session->auth_payload_len = payload_len;
        session->state = TORIRSSERVER_SESSION_AUTH;
        return 1;
    }
    if( srv->check_passwords )
    {
        enum ToriRSServerAuthResult auth = ToriRSServer_AuthLogin(user, pass);

        memset(pass, 0, sizeof(pass));
        if( login_refused(session, user, auth, OSRS_LOGIN_AUTH_PASSWORD) )
            return 1;
    }
    memset(pass, 0, sizeof(pass));
    /* SESSION_ID: this revision's block carries no session key, so there is
     * nothing to mismatch. */
    return login_finish(session, srv, user, seed, SESSION_ID, payload_len,
                        ToriRSServer_AuthIsAdmin(user), ToriRSServer_AuthIsRecorded(user));
}

static int
step_login(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    struct RsprotBuf in;
    struct rsa rsa;
    uint8_t plain[512];
    int payload_len;
    int rsa_size;
    int plain_len;
    int32_t seed[4];
    uint64_t claimed;
    char user[64];
    char pass[64];
    /* OSRS_LOGIN_AUTH_PASSWORD, or _TOKEN: `pass` then holds a one-time login
     * token from the play endpoint (torirs_server_oauth.h), not a password. */
    int auth_type = OSRS_LOGIN_AUTH_PASSWORD;
    int body_off = 0;
    int body_len = 0;

    assert(srv);
    if( login_is_os1(srv) )
        return step_login_os1(session, srv);
    if( session->in_len < 3 )
        return 0;
    /*
     * GAMELOGIN or GAMERECONNECT. RSProt decodes both with the same
     * LoginBlockDecoder and differs only in the authentication section inside
     * the RSA block, so everything below is shared and the two places that
     * care read `reconnect`.
     */
    if( session->in[0] != OSRS_LOGIN_GAMELOGIN &&
        session->in[0] != OSRS_LOGIN_GAMERECONNECT )
    {
        fprintf(stderr, "torirsserver: expected opcode 16 or 18, got %d\n", session->in[0]);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    session->reconnect = session->in[0] == OSRS_LOGIN_GAMERECONNECT;
    if( session->reconnect && !login_is_239(srv) )
    {
        /*
         * Refuse rather than hang. The reconnect answer is RECONNECT_OK
         * carrying a v5 player-info init block, and a pre-239 wire has no such
         * block to send — so accepting the opcode here would arm the ciphers,
         * defer a response that never comes, and leave the client waiting on a
         * connection that looks alive.
         */
        fprintf(stderr, "torirsserver: GAMERECONNECT is a revision-239 opcode; this world is not\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    payload_len = (session->in[1] << 8) | session->in[2];
    if( payload_len < 13 || payload_len > TORIRSSERVER_SESSION_IN_MAX - 3 )
    {
        fprintf(stderr, "torirsserver: bad login block length (%d)\n", payload_len);
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    if( session->in_len < 3 + payload_len )
        return 0; /* the rest of the block is still in flight */

    /*
     * The header, whose SHAPE is per-revision.
     *
     * Revision 237 inserted `serverVersion` between subVersion and clientType.
     * Four bytes, and nothing downstream would notice: the three bytes after it
     * are all small ints, so a 230 reader on a 239 block picks up plausible
     * values for clientType/platformType/externalAuth and then reads the RSA
     * size two bytes out of position — which surfaces as "rsa decrypt failed",
     * a message that points at the key rather than at the offset.
     *
     * The layout for both is stated once in src/net/login/login_osrs_block.h;
     * the client driver writes it from the same file.
     */
    rsprot_buf_wrap_read(&in, session->in + 3, (size_t)payload_len);
    (void)rsprot_g4_1234(&in); /* version */
    /* subVersion: our client's flag that it reads control frames, and whether
     * it booted fresh (net/torirs_control.h). */
    {
        int32_t sub = rsprot_g4_1234(&in);

        session->client_fresh = sub == TORIRS_CONTROL_LOGIN_SUBVERSION_FRESH;
        session->torirs_control =
            sub == TORIRS_CONTROL_LOGIN_SUBVERSION || session->client_fresh;
    }
    /* serverVersion, new at revision 237: what a ToriRS client says of its seed
     * (net/torirs_control.h). */
    session->seed_is_system_random = 0;
    if( login_is_239(srv) )
        session->seed_is_system_random =
            rsprot_g4_1234(&in) == TORIRS_CONTROL_LOGIN_SYSTEM_SEED && session->torirs_control;
    session->client_type = rsprot_g1(&in);   /* clientType (LoginClientType) */
    session->platform_type = rsprot_g1(&in); /* platformType (LoginPlatformType) */
    (void)rsprot_g1(&in);                    /* externalAuth */
    rsa_size = rsprot_g2_12(&in);
    /*
     * Where the XTEA body starts, captured now because `in` is about to be
     * re-wrapped over the RSA plaintext and the offset would be gone.
     */
    body_off = 3 + in.rpos + rsa_size;
    body_len = payload_len - in.rpos - rsa_size;
    if( !rsprot_buf_ok(&in) )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    if( rsa_init(&rsa, MOCK_RSA_D, MOCK_RSA_N) != 0 )
    {
        fprintf(stderr, "torirsserver: rsa_init failed\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }
    plain_len = rsa_crypt(&rsa, session->in + 3 + in.rpos, (size_t)rsa_size, plain,
                          sizeof(plain));
    if( plain_len <= 0 )
    {
        fprintf(stderr, "torirsserver: rsa decrypt failed\n");
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 1;
    }

    rsprot_buf_wrap_read(&in, plain, (size_t)plain_len);
    {
        int check = rsprot_g1(&in);
        /*
         * The one place a wrong RSA key announces itself.
         *
         * Everything after this is read out of a buffer that decrypted to
         * noise, so without this check the failure appears as a garbage
         * username or a seed that makes every subsequent packet unreadable —
         * both of which look like protocol bugs rather than key mismatch.
         */
        if( check != 1 )
        {
            fprintf(stderr,
                    "torirsserver: RSA check byte is %d, expected 1 — the client's "
                    "modulus does not match this server's key\n",
                    check);
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 1;
        }
    }
    for( int i = 0; i < 4; i++ )
        seed[i] = rsprot_g4_1234(&in);
    memcpy(session->seed, seed, sizeof(session->seed));
    memset(session->presented_seed, 0, sizeof(session->presented_seed));
    claimed = (uint64_t)rsprot_g8_12345678(&in);
    if( session->reconnect )
    {
        /*
         * GameReconnectDecoder's authentication section: the four ints of the
         * previous session's cipher seed, and nothing else — no OTP block, no
         * auth type, no password. Kept for the host, which hands a character
         * back only to the session that presents the seed it was playing on
         * (torirs_server_claim.c).
         */
        for( int i = 0; i < 4; i++ )
            session->presented_seed[i] = rsprot_g4_1234(&in);
        pass[0] = '\0';
    }
    else if( login_is_239(srv) )
    {
        /*
         * The OTP discriminator, ahead of the auth type at this revision. Its
         * four payload bytes mean different things per kind (a trusted-computer
         * identifier, a 3-byte authenticator key plus a pad, or nothing) and
         * this server authenticates none of them — but they must be CONSUMED,
         * because the username and password follow immediately after.
         */
        int otp = rsprot_g1(&in);
        (void)rsprot_g4_1234(&in);
        if( otp < 0 || otp > 3 )
        {
            fprintf(stderr, "torirsserver: unknown OTP kind %d in login block\n", otp);
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 1;
        }
    }
    if( !session->reconnect )
        auth_type = rsprot_g1(&in); /* 0 password, 2 token */
    if( login_is_239(srv) )
    {
        /*
         * At 239 the RSA block ends with the password; the USERNAME lives in
         * the XTEA body, which this server does not read (see below). The 230
         * block carries both here, in the other order.
         *
         * A reconnect's RSA block ended at the cipher key, so there is no
         * password to read — but the body, and so the username, is unchanged.
         */
        if( !session->reconnect )
            rsprot_gjstr_copy(&in, pass, sizeof(pass));
        /*
         * The username is the first field of the XTEA body, keyed on the seeds
         * we just recovered. Decrypting in place is safe: the block is fully
         * buffered by the length check above and consumed immediately after.
         *
         * The rest of the body -- window state, uuid, host platform stats --
         * is read by nothing here, and the archive CRCs at its end only when
         * the server revconfig turns the check on (login_crcs_refused).
         */
        snprintf(user, sizeof(user), "%s", "Player");
        if( body_len > 0 && body_off + body_len <= session->in_len )
        {
            struct RsprotBuf body;
            xteas_decrypt((char*)session->in + body_off, body_len, seed);
            rsprot_buf_wrap_read(&body, session->in + body_off, (size_t)body_len);
            rsprot_gjstr_copy(&body, user, sizeof(user));
            if( !rsprot_buf_ok(&body) || !user[0] )
                snprintf(user, sizeof(user), "%s", "Player");
            if( login_build_refused(session, srv, session->in + body_off, body_len,
                                    (int)body.rpos, user) )
                return 1;
            if( login_crcs_refused(session, srv, session->in + body_off, body_len, user) )
                return 1;
        }
        else
        {
            if( login_build_refused(session, srv, NULL, 0, 0, user) )
                return 1;
            if( login_crcs_refused(session, srv, session->in, 0, user) )
                return 1;
        }
    }
    else if( session->reconnect )
    {
        /* Pre-239 blocks carry the name in the RSA section, which a reconnect
         * replaces wholesale. Nothing else states it, so the session keeps the
         * name it had — the caller re-applies it to the reloaded player. */
        snprintf(user, sizeof(user), "%s",
                 session->display_name[0] ? session->display_name : "Player");
    }
    else
    {
        rsprot_gjstr_copy(&in, user, sizeof(user));
        rsprot_gjstr_copy(&in, pass, sizeof(pass));
    }

    if( login_name_refused(session, srv, user) )
        return 1;

    /*
     * The password, on a server that checks them (torirs_server_auth.h).
     *
     * Here, before the login is raised, and not in the world's login: a raise
     * is what takes over a session already playing this name, so a check any
     * later would let a wrong password kick the real player off. A reconnect
     * carries no password and needs none -- the host gives the character back
     * only to the session key it was playing on, which a password login made.
     *
     * A host that checks off the loop (`auth_async`, the standalone host) gets
     * EVERY login of a password-checking world, a reconnect and a one-time
     * login token too: its pool asks the account server for the check
     * and for the character's lease (accountserver/account_server.h), and a
     * reconnect needs the lease as much as a login does -- after a logout the
     * lease is gone, and another world may have the character by now.
     */
    if( srv->check_passwords && session->auth_async )
    {
        snprintf(session->auth_user, sizeof(session->auth_user), "%s", user);
        snprintf(session->auth_pass, sizeof(session->auth_pass), "%s", pass);
        memset(pass, 0, sizeof(pass));
        session->auth_kind = session->reconnect ? TORIRSSERVER_SESSION_AUTH_RECONNECT
                             : auth_type == OSRS_LOGIN_AUTH_TOKEN ? TORIRSSERVER_SESSION_AUTH_TOKEN
                                                                  : TORIRSSERVER_SESSION_AUTH_PASSWORD;
        memcpy(session->auth_seed, seed, sizeof(session->auth_seed));
        session->auth_claimed = claimed;
        session->auth_payload_len = payload_len;
        session->state = TORIRSSERVER_SESSION_AUTH;
        return 1;
    }
    if( !session->reconnect && srv->check_passwords )
    {
        {
            /* A token is the deob's one-time login (class660.field7035): minted by
             * the play endpoint for exactly one account, spent here. It is never
             * a claim -- the account it names already signed in to get it. */
            enum ToriRSServerAuthResult auth =
                auth_type == OSRS_LOGIN_AUTH_TOKEN
                    ? (ToriRSServer_OAuthRedeemOtl(pass, user, (long long)time(NULL))
                           ? TORIRSSERVER_AUTH_OK
                           : TORIRSSERVER_AUTH_REFUSED)
                    : ToriRSServer_AuthLogin(user, pass);

            memset(pass, 0, sizeof(pass));
            if( login_refused(session, user, auth, auth_type) )
                return 1;
        }
    }
    memset(pass, 0, sizeof(pass));
    return login_finish(session, srv, user, seed, claimed, payload_len,
                        ToriRSServer_AuthIsAdmin(user), ToriRSServer_AuthIsRecorded(user));
}

int
ToriRSServer_SessionSendLoginOk(struct ToriRSServerSession* session)
{
    uint8_t body[64];
    struct RsprotBuf out;
    int index;

    assert(session);
    if( !session->login_ok_pending )
        return 1;
    /* The whole point of the deferral: the response cannot state a slot the
     * session does not have yet, and reaching this with no player would put
     * the old bug back with an extra step in front of it. */
    assert(session->player);
    session->login_ok_pending = 0;
    index = ToriRSServer_WirePlayerIndex(session->player->pid);

    if( login_is_os1(session->player->world) )
    {
        /* Revision 1: 2, then staffmodlevel, playermod, the slot, members --
         * five bytes the client reads before the first game packet, which it
         * takes to be REBUILD_NORMAL without looking at the opcode. */
        rsprot_buf_wrap(&out, body, sizeof(body));
        rsprot_p1(&out, OSRS_LOGINRES_OK);
        rsprot_p1(&out, session->staff_level);
        rsprot_p1(&out, 0);
        rsprot_p2_12(&out, index);
        rsprot_p1(&out, 1);
        if( ToriRSServer_SessionSend(session, body, (int)out.wpos) < 0 )
        {
            session->state = TORIRSSERVER_SESSION_DEAD;
            return 0;
        }
        return 1;
    }

    /*
     * 34 bytes of body behind a var-byte length.
     *
     * The length byte over-reports by 3. RSProt adds `Byte + Short` to it
     * for this response alone, and OldSchool has apparently always done so;
     * matching it matters more than explaining it.
     *
     * `index` is the slot the client will treat as itself, and it must be
     * the same number the GPI init block skipped and PLAYER_INFO keys on.
     */
    rsprot_buf_wrap(&out, body, sizeof(body));
    rsprot_p1(&out, OSRS_LOGINRES_OK);
    rsprot_p1(&out, 34 + 3);
    rsprot_p1(&out, 0); /* no authenticator */
    rsprot_p4_1234(&out, 0); /* ...and no code */
    rsprot_p1(&out, session->staff_level);
    rsprot_p1(&out, 0); /* playerMod */
    rsprot_p2_12(&out, index);
    rsprot_p1(&out, 1); /* member */
    rsprot_p8_12345678(&out, 0); /* accountHash */
    rsprot_p8_12345678(&out, 0); /* userId */
    rsprot_p8_12345678(&out, 0); /* userHash */
    if( ToriRSServer_SessionSend(session, body, (int)out.wpos) < 0 )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Game stream                                                        */
/* ------------------------------------------------------------------ */

/*
 * TORIRS_SERVER_BREAKDOWN=<ms>: name the inbound packet whose handler ran
 * longer than that.
 *
 * The pump's own breakdown (torirs_server_embed.c) splits "draining client input"
 * from "running the world tick", and the tick splits itself by phase — but the
 * input half was one number with nothing under it. That hid a real stall: a
 * click is a packet, and the trigger script it fires runs *here*, in the decode
 * loop, not in any tick phase. A 300 ms input half therefore pointed at
 * everything and nothing. This names the opcode.
 */
static int g_pkt_bd_ms = -1;

static int
pkt_bd_on(void)
{
    if( g_pkt_bd_ms < 0 )
    {
        char const* v = getenv("TORIRS_SERVER_BREAKDOWN");

        g_pkt_bd_ms = (v && v[0]) ? atoi(v) : 0;
    }
    return g_pkt_bd_ms > 0;
}

static uint64_t
pkt_bd_now_us(void)
{
    struct timespec ts;

    if( clock_gettime(CLOCK_MONOTONIC, &ts) != 0 )
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/*
 * Decode whole packets and hand them to the world.
 *
 * Two rules carry the whole function.
 *
 * **Never guess.** An unknown opcode is framed as zero-length, which
 * resynchronises on the next byte instead of consuming a made-up payload and
 * desyncing the ISAAC stream for good.
 *
 * **The opcode byte is spent when it is read.** ISAAC is a keystream cipher and
 * cannot be rewound, so there is no way to look at an opcode and put it back.
 * It is therefore consumed immediately and parked in `pending_opcode` until the
 * body arrives, which is what lets a packet torn across two reads survive. The
 * length prefix is *not* scrambled, so re-reading that costs nothing.
 */
static int
step_online(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    int progressed = 0;
    /* Which revision's client-prot table frames what arrives. See
     * `packetout_size` in torirs_server_wire.h for why this is not the 230 one. */
    const struct ToriRSServerWire* wire =
        (srv && srv->wire) ? srv->wire : ToriRSServer_WireDefault();

    for( ;; )
    {
        int size;
        int len_bytes;
        int payload_len;
        int name;
        int bd_on = pkt_bd_on();
        uint64_t bd_t0;

        if( session->pending_opcode < 0 )
        {
            if( session->in_len < 1 )
                break;
            /* The player's packets wait for the tick (ToriRSServer_WorldInput).
             * While a whole read would not fit behind them, leave the bytes
             * unread -- before the opcode, whose keystream byte cannot be put
             * back -- and pick them up after the tick has drained the queue. */
            if( session->player &&
                !ToriRSServer_WorldInputRoom(session->player, TORIRSSERVER_SESSION_IN_MAX) )
                break;
            session->pending_opcode =
                (session->in[0] - isaac_next(session->cipher_in)) & 0xff;
            consume(session, 1);
            if( session->player && session->player->session_key.has_shown_seed )
                ToriRSServer_ClaimForgetShownSeed(session->player);
        }

        /* Not an opcode: a ToriRS client's control frame follows
         * (net/torirs_control.h, client to server). Only from a session whose
         * login carried the flag -- any other client's 0xFF is its own. */
        if( session->torirs_control && session->pending_opcode == TORIRS_CONTROL_CLIENT_ESCAPE )
        {
            int type;
            int length;

            if( session->in_len < TORIRS_CONTROL_HEADER_BYTES )
                break; /* header still in flight; the escape stays parked */
            length = (int)torirs_control_get_u32(session->in + 8);
            if( !torirs_control_magic_ok(session->in) || length < 0 ||
                length > TORIRS_CONTROL_CLIENT_PAYLOAD_MAX )
            {
                fprintf(stderr, "torirsserver: <- control frame out of step (length %d); "
                                "dropping the session\n", length);
                ToriRSServer_SessionKill(session);
                return progressed;
            }
            if( session->in_len < TORIRS_CONTROL_HEADER_BYTES + length )
                break;
            type = (int)torirs_control_get_u32(session->in + 4);
            if( session->player )
                ToriRSServer_WorldControlIn(session->player, type,
                                            session->in + TORIRS_CONTROL_HEADER_BYTES, length);
            consume(session, TORIRS_CONTROL_HEADER_BYTES + length);
            session->pending_opcode = -1;
            progressed = 1;
            continue;
        }

        size = wire->packetout_size(session->pending_opcode);
        if( size == PKTOUT_LENGTH_VARU8 )
            len_bytes = 1;
        else if( size == PKTOUT_LENGTH_VARU16 )
            len_bytes = 2;
        else
            len_bytes = 0;

        if( session->in_len < len_bytes )
            break; /* length prefix still in flight; opcode stays parked */

        if( len_bytes == 1 )
            payload_len = session->in[0];
        else if( len_bytes == 2 )
            payload_len = (session->in[0] << 8) | session->in[1];
        else
            payload_len = size;

        if( session->in_len < len_bytes + payload_len )
            break; /* body still in flight; nothing consumed */

        name = wire->packetout_name(session->pending_opcode);

        /*
         * Revision 1 is the one wire whose client sends packets this engine
         * has no input for at all (the 2013 client's window, camera and
         * anticheat reports among them). Framed and dropped like any other
         * unnamed opcode, but said once per opcode, so a click that does
         * nothing can be told from one that was never routed.
         */
        if( name == PKTOUT_NAME_NONE && wire->revision == 1 )
        {
            static uint8_t told[256];

            if( !told[session->pending_opcode & 0xff] )
            {
                char const* prot = wire->packetout_prot_name
                                       ? wire->packetout_prot_name(session->pending_opcode)
                                       : NULL;

                told[session->pending_opcode & 0xff] = 1;
                fprintf(stderr,
                        "torirsserver: osrs1 <- op %d %s (%d byte(s)) has no engine input; "
                        "dropped (said once)\n",
                        session->pending_opcode, prot ? prot : "(not in the table)",
                        payload_len);
            }
        }

        /*
         * TORIRSSERVER_TRACE_IN=1 -- the client->server half, the mirror of
         * TORIRSSERVER_TRACE_OUT. Prints the revision's own name for the opcode and
         * whether anything routed it, because the two failures look identical
         * from the game's side: a click that produces nothing because the
         * opcode is unmapped, and one that produces nothing because the body
         * was translated into the wrong numbers.
         */
        {
            static int trace = -1;

            if( trace < 0 )
            {
                char const* v = getenv("TORIRSSERVER_TRACE_IN");
                trace = (v && *v && *v != '0') ? 1 : 0;
            }
            if( trace )
            {
                char const* prot = wire->packetout_prot_name
                                       ? wire->packetout_prot_name(session->pending_opcode)
                                       : NULL;

                fprintf(stderr, "torirsserver: <- op %3d %-24s %d byte(s)%s\n",
                        session->pending_opcode, prot ? prot : "?", payload_len,
                        name == PKTOUT_NAME_NONE ? "  [no canonical name]" : "");
            }
        }

        /*
         * The body may not be the one the handlers read. `translate_in`
         * rewrites it and can RENAME it -- at 239 one opcode covers what 230
         * splits into twenty -- so the name is re-read from its return value
         * rather than kept from the table. See torirs_server_wire.h.
         */
        bd_t0 = bd_on ? pkt_bd_now_us() : 0;

        /* As it arrived, before translate_in rewrites it: the recording is
         * framed by the revision's own table, as the client framed it. */
        if( session->player && session->player->recording )
            ToriRSServer_RecordingClientPacket(session->player->recording,
                                               session->pending_opcode, session->in + len_bytes,
                                               payload_len, len_bytes);

        {
            uint8_t xlat[TORIRSSERVER_SESSION_IN_MAX];
            int xlat_len = 0;
            int translated = wire->translate_in(session->pending_opcode, name,
                                                session->in + len_bytes, payload_len, xlat,
                                                (int)sizeof(xlat), &xlat_len);

            /* A socket's bytes: a body its revision's layout does not read is
             * dropped here, the one place a wrong body is not a contract
             * violation. What the handlers get is a canonical body. */
            if( translated == PKTOUT_NAME_NONE )
            {
                if( session->verbose )
                    fprintf(stderr, "torirsserver: <- op %d (%d bytes) not translated, dropped\n",
                            session->pending_opcode, payload_len);
            }
            else
            {
                /* Addressed to whoever this connection is, not to "the world's
                 * player": with two sessions the second one's clicks used to
                 * move the first one's character. */
                (void)srv;
                ToriRSServer_WorldInput(session->player, translated, xlat, xlat_len);
            }
        }

        /* No answer leaves from here: the packet is handled inside the next
         * tick and what it draws rides that tick's flush, as on the real
         * server. (A response closed with its own SERVER_TICK_END used to give
         * a clicking client two fences a tick; 2026-10-09, the Verzik P3 live
         * seat.) */

        if( bd_on )
        {
            uint64_t us = pkt_bd_now_us() - bd_t0;

            if( us >= (uint64_t)g_pkt_bd_ms * 1000u )
            {
                char const* prot = wire->packetout_prot_name
                                       ? wire->packetout_prot_name(session->pending_opcode)
                                       : NULL;

                fprintf(stderr, "server_pkt: op %d %s took %.2f ms (%d byte(s))\n",
                        session->pending_opcode, prot ? prot : "?", us / 1000.0, payload_len);
            }
        }

        consume(session, len_bytes + payload_len);
        session->pending_opcode = -1;
        progressed = 1;
    }

    return progressed;
}

/* ------------------------------------------------------------------ */
/* Pump                                                               */
/* ------------------------------------------------------------------ */

int
ToriRSServer_SessionPump(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv)
{
    if( session->state == TORIRSSERVER_SESSION_DEAD )
        return 0;

    if( !fill(session) )
    {
        session->state = TORIRSSERVER_SESSION_DEAD;
        return 0;
    }

    /*
     * Loop rather than a single step: one fill can carry the whole handshake
     * plus the first game packets, which an embedded host routinely does
     * because it writes everything it has before yielding. Each step returns 0
     * when it wants more bytes, which is the only way out.
     */
    for( ;; )
    {
        int advanced = 0;

        switch( session->state )
        {
        case TORIRSSERVER_SESSION_INIT:
            advanced = step_init(session, srv);
            break;
        case TORIRSSERVER_SESSION_LOGIN:
            advanced = step_login(session, srv);
            break;
        case TORIRSSERVER_SESSION_JS5:
            advanced = step_js5_serve(session);
            break;
        case TORIRSSERVER_SESSION_AUTH:
            /* Waiting on the host's answer (ToriRSServer_SessionAuthDone). */
            break;
        case TORIRSSERVER_SESSION_ONLINE:
            advanced = step_online(session, srv);
            break;
        case TORIRSSERVER_SESSION_DEAD:
            return 0;
        }

        if( !advanced )
            break;
        /* The login burst has to run before any packet behind it is decoded,
         * so hand control back the moment the stream arms. */
        if( session->login_raised )
            break;
    }

    return session->state != TORIRSSERVER_SESSION_DEAD;
}

void
ToriRSServer_SessionAuthDone(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv,
    int auth,
    int admin,
    int record)
{
    char user[64];

    assert(session);
    assert(srv);
    assert(session->state == TORIRSSERVER_SESSION_AUTH);
    memset(session->auth_pass, 0, sizeof(session->auth_pass));
    snprintf(user, sizeof(user), "%s", session->auth_user);
    session->state = TORIRSSERVER_SESSION_LOGIN;
    if( login_refused(session, user, auth,
                      session->auth_kind == TORIRSSERVER_SESSION_AUTH_TOKEN ? OSRS_LOGIN_AUTH_TOKEN
                                                                            : OSRS_LOGIN_AUTH_PASSWORD) )
        return;
    login_finish(session, srv, user, session->auth_seed, session->auth_claimed,
                 session->auth_payload_len, admin, record);
}
