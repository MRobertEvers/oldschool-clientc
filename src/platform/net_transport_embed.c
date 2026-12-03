/*
 * The server, in this process.
 *
 * A third NetTransport beside TCP and WebSocket, and the only one with no wire
 * under it: instead of a socket it drives `ToriRSServer_Embed_*`, moving bytes
 * between the net subsystem's outbound ring and the server's inbound queue.
 *
 *      client PopOut   --->  ToriRSServer_EmbedWrite
 *                            ToriRSServer_EmbedPump      (and one 600 ms tick)
 *      NET_RECV        <---  ToriRSServer_EmbedRead
 *
 * Nothing above this file changes. `ToriRS_Network` never touched a descriptor
 * to begin with — bytes arrive through HandleCmd(NET_RECV) and leave through
 * PopOut — so from the client's point of view this is the same login handshake,
 * the same RSA block and the same ISAAC ciphers as a real connection. The bytes
 * are the real protocol; only the thing carrying them is different.
 *
 * Selected with `[net:boot] transport=embed` in a manifest, or `--connect
 * embed`. Requires a build with EMBED_SERVER=1 — see the bottom of this file for
 * what happens without one, and src/makefile for why it is not the default.
 */

#include "net_transport.h"
#include "mem/torirs_mem.h"

#include "cmd/cmdbus.h"
#include "net/net.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log/torirs_log.h"
#ifdef TORIRS_EMBED_SERVER

/* Inside the guard: a build without the embedded server pulls in neither the
 * server's headers nor the SDL clock. */
#include "torirsserver/torirs_server_embed.h"
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_zone.h"
#include "perf/torirs_perf.h"
#include "platform_window.h"

/* The party link's descriptors are POSIX; the link itself is
 * torirs_server_embed.c's, which aborts on a host without it. */
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(TORIRS_PLATFORM_WEB)
#define EMBED_PARTY_SOCKETS 1
#include <unistd.h>
#else
#define EMBED_PARTY_SOCKETS 0
#endif

/* The server's own tick. Matched to the real one rather than to the frame rate:
 * a client rendering at 144 Hz must not run the world 144 times a second. */
#define EMBED_TICK_MS 600
/* The client's logic cycle (APP_LOGIC_TICK_MS): the unlocked clock's step, so
 * EMBED_TICK_MS / EMBED_CYCLE_MS = 30 cycles make one tick. */
#define EMBED_CYCLE_MS 20

struct NetTransportEmbed
{
    struct NetTransport base;
    struct ToriRSServerEmbed* embed;
    /* This client's link to `embed` (its client 0) is open. A dropped link
     * or a logout closes it and leaves the world running, as a server does;
     * the next CONNECT opens a new one into the same world. */
    int linked;
    /* The client's protocol name, forwarded to ToriRSServer_EmbedStart so the
     * in-process server's wire always matches the client's. Points into the
     * static revision table, so no copy is needed. */
    char const* rev_name;
    int last_status;
    long next_tick_ms;
    int test_clock;
    unsigned long long test_now;
    /* TORIRS_EMBED_CLOCK_MS: ms this transport pretends have passed per poll,
     * instead of reading the wall clock. @see embed_poll_clock_ms. */
    int poll_clock_ms;
    unsigned long long poll_clock_now;
    /* The unlocked clock (NetTransport_CycleClock): the client's logic cycles
     * run so far, and the count the last clock step saw. */
    int cycle_clock;
    unsigned long long cycle_now;
    unsigned long long cycle_last;
    /* NetTransport_EmbedClientFrameLocked: the client's frames are not the
     * wall clock's. Latched at the first poll in `frame_clocked`, for the
     * transport's whole life: the world (a leader's, or the one a member
     * plays in) then ticks on the client's cycles (the cycle clock), and a
     * world this transport starts dates itself by its ticks
     * (ToriRSServer_EmbedDateFromTicks). A client that locks later (a party
     * host) keeps the clock it started on, which never runs backwards. */
    int client_frame_locked;
    int frame_clocked;
    int frame_clocked_latched;
    /* TORIRS_LOGIC_CYCLES_PER_FRAME (k): a frame is k logic cycles, so each
     * clock step is k x 20 ms of game time. @see embed_clock_step. */
    int cycles_per_frame;
    /* The test clock's first reading and its last: the clock this transport
     * runs on is origin + (test_now - origin) x k, which at k = 1 is
     * test_now itself (a one-client run is byte-identical). */
    int test_origin_set;
    unsigned long long test_origin;
    unsigned long long test_last;
    /* Clock frames (polls that advanced the clock) since the last boundary:
     * a member's READY carries it, the leader checks its own. */
    int clock_frames;
    int leader_boundaries;

    /*
     * The party (torirs_server_embed.h). A LEADER hosts the world as always
     * and also listens for members: `party_listener` >= 0. A MEMBER hosts no
     * world: `party_join_port` > 0, and its bytes go to the leader's world
     * over `party_fd`, which also carries the boundary handshake that keeps
     * the two clocks in lock step. Neither is set unless a knob asks, so a
     * one-client run takes none of these paths.
     */
    int party_listener;
    int party_size;
    /** The party was hosted at run time (api.drive.party_host), not by the
     *  boot knobs: it is released when its launch session closes and when
     *  this client logs out (party_host_release). */
    int party_runtime;
    /** Its launch session closed: released once no member link is open. */
    int party_release_pending;
    int party_wait_ms;
    int party_trace;
    int party_join_port;
    int party_fd;
    struct ToriRSServerEmbedLinkReader party_in;
    /** Server bytes received for this client, not yet on the bus. */
    uint8_t* party_pending;
    int party_pending_len;
    int party_pending_cap;
    /** The link closed: deliver what is pending, then report it. */
    int party_closed;
    int party_last_tick;
    int party_boundaries;
    /** TORIRS_EMBED_PARTY_SEAT: the seat this member asks for (0: any). */
    int party_seat;
    /** A link was up once. A later dial is a relog, to a leader that is
     *  listening or gone -- either way it answers at once, so it does not
     *  get the boot-time wait. */
    int party_ever_joined;
    /** A party LEADER's own client bytes, held to the boundary: the leader's
     *  client is an ordinary client of its own world, its input reaching the
     *  world where a member's does (at the tick, through the barrier) and its
     *  output leaving where a member's does (after the tick). */
    uint8_t* lead_out;
    int lead_out_len;
    int lead_out_cap;
};

/*
 * TORIRS_EMBED_CLOCK_MS=<ms> — drive the server's 600 ms tick off the POLL
 * COUNT instead of the wall clock.
 *
 * `TORIRS_MAX_FRAMES` already frame-locks the client half: app_frame.c pays
 * exactly one 20 ms logic tick per frame "so that three frames mean the same
 * three cycles every run". The server half was still on the wall clock, so the
 * world ticked whenever the host machine happened to get there — and a bounded
 * headless run of a live world came out DIFFERENT every time. Two runs of the
 * Zuk encounter under an identical command line put the glyph in different
 * places and its animation on a different frame, which is enough to make an
 * A/B of anything in the scene meaningless (tools/zuk_glyph/ needs exactly
 * that A/B).
 *
 * 20 matches the client's own logic tick, so 30 polls make one server tick.
 * Unset, nothing changes: a real session stays on the real clock, because a
 * client that stalls must not have the world stall with it.
 *
 * Read once.
 */
static int
embed_poll_clock_ms(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* env = getenv("TORIRS_EMBED_CLOCK_MS");

        cached = (env && env[0]) ? atoi(env) : 0;
        if( cached < 0 )
            cached = 0;
    }
    return cached;
}

/*
 * The party knobs (torirs_server_embed.h; test/raids/README.md).
 *
 *   TORIRS_EMBED_PARTY_LISTEN=<port>  leader: host the world as always, and
 *                                     accept members on 127.0.0.1:<port>
 *   TORIRS_EMBED_PARTY_SIZE=<n>       leader: hold the world's boundaries
 *                                     until n-1 members have joined
 *   TORIRS_EMBED_PARTY_JOIN=<port>    member: host no world; play in the
 *                                     leader's, on 127.0.0.1:<port>
 *   TORIRS_EMBED_PARTY_SEAT=<n>       member: take seat n (2..; the leader
 *                                     is seat 1), i.e. log in n-th, so the
 *                                     pids are the same every run
 *   TORIRS_EMBED_PARTY_WAIT_S=<s>     both: longest wait for the other end at
 *                                     a boundary (default 60)
 *   TORIRS_EMBED_PARTY_TRACE=1        both: log every boundary as
 *                                     `net: party: boundary k -> tick t
 *                                     digest d` (one format on the leader
 *                                     and every member)
 *   TORIRS_LOGIC_CYCLES_PER_FRAME=k   all: k logic cycles per frame, the
 *                                     clock k x 20 ms per poll, F = 30/k
 *                                     frames per tick; one k for the whole
 *                                     party (SEAT carries it)
 *
 * Read once, at transport creation, so the leader is listening before its
 * loaders run (a member dialling during the leader's boot waits in the
 * backlog instead of being refused).
 */
static int
party_env_int(
    char const* name,
    int fallback)
{
    char const* value = getenv(name);

    return value && value[0] ? atoi(value) : fallback;
}

static void
party_knobs(struct NetTransportEmbed* self)
{
    int listen_port = party_env_int("TORIRS_EMBED_PARTY_LISTEN", 0);
    int join_port = party_env_int("TORIRS_EMBED_PARTY_JOIN", 0);

    self->party_wait_ms = party_env_int("TORIRS_EMBED_PARTY_WAIT_S", 60) * 1000;
    self->party_size = party_env_int("TORIRS_EMBED_PARTY_SIZE", 0);
    self->party_trace = party_env_int("TORIRS_EMBED_PARTY_TRACE", 0);
    self->party_seat = party_env_int("TORIRS_EMBED_PARTY_SEAT", 0);
    if( listen_port <= 0 && join_port <= 0 )
        return;
    if( listen_port > 0 && join_port > 0 )
    {
        TORIRS_ERR("net: party: TORIRS_EMBED_PARTY_LISTEN and _JOIN are both set; a client "
                   "is the leader or a member, not both\n");
        abort();
    }
    if( self->party_wait_ms <= 0 || self->party_size < 0 ||
        self->party_size > TORIRSSERVER_EMBED_CLIENT_MAX || self->party_seat < 0 ||
        self->party_seat == 1 || self->party_seat > TORIRSSERVER_EMBED_CLIENT_MAX )
    {
        TORIRS_ERR("net: party: TORIRS_EMBED_PARTY_WAIT_S must be > 0, "
                   "TORIRS_EMBED_PARTY_SIZE 0..%d and TORIRS_EMBED_PARTY_SEAT 0 or 2..%d\n",
                   TORIRSSERVER_EMBED_CLIENT_MAX, TORIRSSERVER_EMBED_CLIENT_MAX);
        abort();
    }
    if( join_port > 0 )
    {
        self->party_join_port = join_port;
        return;
    }
    self->party_listener = ToriRSServer_EmbedPartyListen(listen_port);
    if( self->party_listener < 0 )
    {
        /* A party run whose leader cannot listen is a run whose members
         * would each wait out their dial and fail one by one; stop here. */
        TORIRS_ERR("net: party: the leader cannot listen on %d\n", listen_port);
        abort();
    }
    /* A boot-time leader: api.drive.party_host is refused in this process. */
    ToriRSServer_EmbedPartyHostNote(1);
}

/*
 * The RUNTIME party host (raid seam37; torirs_server_embed.h): a listen socket
 * the driver opened after boot (api.drive.party_host), taken at this poll and
 * attached exactly as the boot knobs attach theirs at CONNECT -- the next
 * boundary waits for size - 1 seats (TORIRS_EMBED_PARTY_WAIT_S), then the
 * lock step runs. The leader's own first boundary after it is not judged for
 * its frame count, as at boot. Only a leader with a world and no party.
 */
static void
party_host_take(struct NetTransportEmbed* self)
{
    int listener = -1;
    int size = 0;

    if( !self->embed || self->party_listener >= 0 || self->party_join_port > 0 )
        return;
    if( !ToriRSServer_EmbedPartyHostTake(&listener, &size) )
        return;
    self->party_listener = listener;
    self->party_size = size;
    self->party_runtime = 1;
    if( self->party_trace == 0 )
        self->party_trace = 1;
    ToriRSServer_EmbedPartyAttach(self->embed, self->party_listener, self->party_size,
                                  self->party_wait_ms, self->party_trace);
    ToriRSServer_EmbedPartyAuditArm(1);
    self->leader_boundaries = 0;
    TORIRS_ERR("net: party: hosting at runtime: a party of %d, waiting up to %d s for %d seat(s)\n",
               size, self->party_wait_ms / 1000, size - 1);
}

/*
 * Let a RUNTIME party go (ToriRSServer_EmbedPartyHostRelease, or this client
 * logging out): the world drops every member's link, and a member whose link
 * ends exits (party_member_lost); the listener is closed and this process may
 * host again. Without it the listener outlived the party: a logout's DISCONNECT
 * kept it, the next CONNECT attached it to the new world, and that world's
 * first boundary held the client up to TORIRS_EMBED_PARTY_WAIT_S for members
 * that had already quit -- the Scripts tab's next Play hung after its login.
 */
static void
party_host_release(
    struct NetTransportEmbed* self,
    char const* why)
{
    assert(self->party_runtime);
    assert(self->party_listener >= 0);
    if( self->embed )
    {
        /* The leader's held bytes go in now: from here client 0 is pumped
         * every frame, as before the party. */
        if( self->lead_out_len > 0 )
            ToriRSServer_EmbedWrite(self->embed, 0, self->lead_out, self->lead_out_len);
        ToriRSServer_EmbedPartyDetach(self->embed);
    }
    self->lead_out_len = 0;
#if EMBED_PARTY_SOCKETS
    close(self->party_listener);
#endif
    self->party_listener = -1;
    self->party_size = 0;
    self->party_runtime = 0;
    self->party_release_pending = 0;
    ToriRSServer_EmbedPartyAuditArm(0);
    ToriRSServer_EmbedPartyHostNote(0);
    TORIRS_ERR("net: party: the runtime party is released (%s)\n", why);
}

static void
emit_status(
    struct NetTransportEmbed* self,
    struct ToriRS_CmdBus* bus,
    int status)
{
    if( self->last_status == status )
        return;
    self->last_status = status;
    CmdBus_PushNetStatus(bus, status);
}

/*
 * Advance this transport's clock to this poll and say whether it crossed the
 * next 600 ms boundary. The leader runs the world's tick on it; a member
 * sends READY on it and waits for the leader's TICK.
 */
static int
embed_clock_step(struct NetTransportEmbed* self)
{
    long now;
    int run_tick;
    int stepped;

    /*
     * Which clock. In a quest run the content-test virtual clock
     * (content_test.c: 20 ms per frame, held while a screenshot or async IO is
     * in flight) wins over TORIRS_EMBED_CLOCK_MS; both are a pure function of
     * the frame sequence. Under TORIRS_LOGIC_CYCLES_PER_FRAME=k a frame is k
     * cycles of game time, so the clock moves k x its step and a 600 ms tick
     * is 30/k frames (torirs_server_embed.h, "Lockstep, pinned").
     */
    if( self->test_clock )
    {
        if( !self->test_origin_set )
        {
            self->test_origin_set = 1;
            self->test_origin = self->test_now;
            self->test_last = self->test_now;
        }
        stepped = self->test_now != self->test_last;
        self->test_last = self->test_now;
        now = (long)(self->test_origin +
                     (self->test_now - self->test_origin) * (unsigned long long)self->cycles_per_frame);
    }
    else if( self->cycle_clock && self->frame_clocked )
    {
        /* The unlocked clock: world time is the client's cycles x 20 ms, so
         * the tick below falls on every 30th cycle however fast frames come,
         * and a frame that ran no cycle (a loading screen, a settle pause)
         * moves the world not at all. Already k cycles a frame at k > 1.
         * The same for every client frame-locked when this world started
         * (TORIRS_MAX_FRAMES without --unlocked: a capped bounded run, the
         * scan meter gate's), whose world ticked on the wall clock against
         * frames that pay one cycle each -- so how many frames a tick took
         * was the machine's speed. Not for a client that locks later (a
         * party host): `frame_clocked` is latched at the first poll. */
        stepped = self->cycle_now != self->cycle_last;
        self->cycle_last = self->cycle_now;
        now = (long)(self->cycle_now * EMBED_CYCLE_MS);
    }
    else if( self->poll_clock_ms > 0 )
    {
        self->poll_clock_now +=
            (unsigned long long)self->poll_clock_ms * (unsigned long long)self->cycles_per_frame;
        now = (long)self->poll_clock_now;
        stepped = 1;
    }
    else
    {
        /* A party paced by the wall clock is a party whose boundaries fall
         * wherever the host machine got to: no lock step at all. */
        if( self->party_join_port > 0 || self->party_listener >= 0 )
        {
            TORIRS_ERR("net: party: a party client needs a frame clock (TORIRS_MAX_FRAMES with "
                       "the quest driver, or TORIRS_EMBED_CLOCK_MS); refusing the wall clock\n");
            abort();
        }
        now = (long)PlatformWindow_Ticks64();
        stepped = 1;
    }
    if( stepped )
        self->clock_frames++;
    run_tick = self->next_tick_ms == 0 || now >= self->next_tick_ms;
    if( run_tick )
    {
        /* Anchored to the schedule rather than to `now`, so a slow frame does
         * not push every later tick out — same rule as the socket server's. */
        if( self->next_tick_ms == 0 || now - self->next_tick_ms > 5 * EMBED_TICK_MS )
            self->next_tick_ms = now + EMBED_TICK_MS;
        else
            self->next_tick_ms += EMBED_TICK_MS;
    }
    return run_tick;
}

static void party_member_poll(
    struct NetTransportEmbed* self,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus);

static void
embed_poll(
    struct NetTransport* transport,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus)
{
    struct NetTransportEmbed* self = (struct NetTransportEmbed*)transport;
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    static uint8_t inbound[65536];
    int run_tick;
    int got;

    /* Whose clock this transport's world runs on, decided once, at the first
     * poll (the client says before every poll). */
    if( !self->frame_clocked_latched )
    {
        self->frame_clocked_latched = 1;
        self->frame_clocked = self->client_frame_locked;
    }

    /* One poll per frame, one frame per poll, while a party link is up
     * (ToriRSServer_EmbedPartyAuditPoll aborts otherwise). */
    ToriRSServer_EmbedPartyAuditPoll();
    /* A launched member's guard against a leader that is gone (raid
     * seam37): at most one kill(pid, 0) a second, nothing without the knob. */
    ToriRSServer_EmbedLaunchWatchdog();

    if( self->party_join_port > 0 )
    {
        party_member_poll(self, net, bus);
        return;
    }

    /* 1. client -> server */
    while( ToriRS_Network_PopOut(net, &header, payload) )
    {
        if( header.type == TORIRS_NET_OUT_CONNECT )
        {
            /*
             * There is no host to dial, so "connecting" and "connected" are the
             * same instant. Saying so matters: the client holds its login block
             * until the transport reports CONNECTED, because over a socket that
             * is the platform layer's job to report.
             */
            if( !self->embed )
            {
                self->embed = ToriRSServer_EmbedStart(self->rev_name);
                if( !self->embed )
                {
                    TORIRS_ERR("net: embedded server failed to start\n");
                    emit_status(self, bus, TORIRS_NET_STATUS_FAILED);
                    return;
                }
                /* A frame-locked client's world dates itself by its ticks,
                 * so two runs of it agree on `date_vars`; decided here, once,
                 * for the world's whole life (a party host that locks later
                 * keeps the wall's date: it must never run backwards). */
                if( self->frame_clocked )
                    ToriRSServer_EmbedDateFromTicks(self->embed);
                if( self->party_listener >= 0 )
                {
                    ToriRSServer_EmbedPartyAttach(self->embed, self->party_listener,
                                                  self->party_size, self->party_wait_ms,
                                                  self->party_trace);
                    ToriRSServer_EmbedPartyAuditArm(1);
                }
                self->next_tick_ms = 0;
                self->leader_boundaries = 0;
                self->clock_frames = 0;
                self->linked = 1; /* ToriRSServer_EmbedStart opened client 0 */
            }
            else if( !self->linked )
            {
                /* The world outlived the last link: this one joins it, so a
                 * reconnect finds the departed player's record (claim.c). */
                int client = ToriRSServer_EmbedConnect(self->embed);

                assert(client == 0);
                (void)client;
                self->linked = 1;
            }
            emit_status(self, bus, TORIRS_NET_STATUS_CONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_SEND_DATA && self->embed && self->party_listener >= 0 )
        {
            /*
             * A PARTY LEADER'S OWN CLIENT IS AN ORDINARY CLIENT (owner,
             * 2026-10-07: "It should behave just as every other client").
             * Its bytes wait for the boundary, as a member's wait on the link
             * for the barrier; written then, ahead of the tick, they decode
             * where a member's do. Before this the leader's client was pumped
             * every frame mid-interval -- the one-client embed path
             * (552ea7f80) kept when the party link was added beside it
             * (3736f3d22) -- so whatever the server answered outside the tick
             * reached the leader up to a tick before the members.
             */
            if( self->lead_out_len + (int)header.length > self->lead_out_cap )
            {
                int cap = self->lead_out_cap ? self->lead_out_cap : 4096;

                while( cap < self->lead_out_len + (int)header.length )
                    cap *= 2;
                self->lead_out = ToriMem_Realloc(ToriMem_Net(), self->lead_out, (size_t)cap);
                self->lead_out_cap = cap;
            }
            memcpy(self->lead_out + self->lead_out_len, payload, header.length);
            self->lead_out_len += (int)header.length;
        }
        else if( header.type == TORIRS_NET_OUT_SEND_DATA && self->embed )
        {
            /* One client: this host is the game itself, playing alone. */
            ToriRSServer_EmbedWrite(self->embed, 0, payload, header.length);
        }
        else if( header.type == TORIRS_NET_OUT_DISCONNECT && self->embed && self->party_listener < 0 )
        {
            /*
             * The LINK ends, the world does not: exactly what the socket host
             * does when a connection closes (host_conn_release) and what a real
             * server does on a dropped link. The world lets go of the player
             * -- writing its save -- and notes it departed, so a reconnect
             * inside the reclaim window comes back to its slot
             * (ToriRSServer_ClaimSlot), and a later login loads the save into
             * the same running world. Stopping the whole server here made
             * every reconnect meet a freshly booted one with no record of the
             * player: "has no session to reclaim; refusing", always.
             */
            ToriRSServer_EmbedDisconnect(self->embed, 0);
            self->linked = 0;
            emit_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_DISCONNECT && self->embed )
        {
            /*
             * A party leader's world dies with its session: its members'
             * links are released with it (party_host_release).
             */
            ToriRSServer_EmbedStop(self->embed);
            self->linked = 0;
            self->embed = NULL;
            self->next_tick_ms = 0;
            if( self->party_runtime )
                party_host_release(self, "this client logged out");
            else if( self->party_listener >= 0 )
                ToriRSServer_EmbedPartyAuditArm(0);
            emit_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
        }
    }

    /* A party whose launch session closed lets go once its members have
     * (their `quit` comes at their next boundary, the service's kill after the
     * grace), so each exits on its own `quit` rather than on a dropped link;
     * and before a new host is taken, so both in one frame leave the new one
     * attached. */
    if( ToriRSServer_EmbedPartyHostReleaseTake() && self->party_runtime )
        self->party_release_pending = 1;
    if( self->party_release_pending &&
        (!self->embed || ToriRSServer_EmbedPartyOpen(self->embed) == 0) )
        party_host_release(self, "its launch session closed and every member has left");
    if( !self->embed )
        return;
    party_host_take(self);

    /* 2. let the server act, and tick it on its own schedule */
    run_tick = embed_clock_step(self);
    if( run_tick && self->party_listener >= 0 )
    {
        /* The leader holds itself to the F it holds its members to: its own
         * clock frames since its last boundary (the first boundary follows
         * the connect, which ticks at once). */
        self->leader_boundaries++;
        if( !ToriRSServer_EmbedPartyReadyCheck(
                1, self->clock_frames,
                ToriRSServer_EmbedPartyFramesPerTick(self->cycles_per_frame),
                self->leader_boundaries == 1) )
            abort();
    }
    if( run_tick )
        self->clock_frames = 0;

    /* A party leader's world is serviced at the boundary only, like every
     * member's view of it: its own held bytes go in first, then the pump. */
    if( self->party_listener >= 0 && run_tick && self->lead_out_len > 0 )
    {
        ToriRSServer_EmbedWrite(self->embed, 0, self->lead_out, self->lead_out_len);
        self->lead_out_len = 0;
    }

    /* (between boundaries: no pump; step 3 still drains the boundary's
     * output as the bus has room, as a member's pending bytes are) */
    if( self->party_listener < 0 || run_tick )
    {
        int alive = 1;
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_SERVER)
        {
            alive = ToriRSServer_EmbedPump(self->embed, run_tick);
            /* With members attached the pump's "anyone alive" outlives this
             * client's own session; the leader's link is client 0's. */
            if( self->party_listener >= 0 )
                alive = alive && ToriRSServer_EmbedClientAlive(self->embed, 0);
            /* Growth gauges: sample after the pump so a tick's zone/npc work is
             * reflected this frame. Cheap (two ints + one field). */
            {
                struct ToriRSServer* srv = ToriRSServer_EmbedWorld(self->embed);
                int zone_count = 0;
                int zone_cap = 0;
                if( srv )
                {
                    ToriRSServer_ZoneMapStats(srv, &zone_count, &zone_cap);
                    TORIRS_PERF_COUNT_SET(TORIRS_PERF_CTR_ZONE_MAP_COUNT, zone_count);
                    TORIRS_PERF_COUNT_SET(TORIRS_PERF_CTR_ZONE_MAP_CAPACITY, zone_cap);
                    TORIRS_PERF_COUNT_SET(
                        TORIRS_PERF_CTR_NPC_SLOT_MAX, srv->npc_slot_max);
                }
            }
        }
        /* No link open (between a drop and the reconnect): the world ticks
         * on and there is no session to report on. */
        if( !alive && self->linked )
        {
            emit_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
            return;
        }
    }

    /*
     * 3. server -> client, in bus-sized pieces.
     *
     * Room first: ToriRSServer_EmbedRead consumes what it returns, so a read whose
     * bytes the bus then refuses is a hole in the byte stream rather than a
     * delay. Requiring space for a whole `inbound` (plus one header per chunk
     * it could be split into) before reading keeps the remainder queued in the
     * embedded server until the next poll.
     */
    while( CmdBus_FreeBytes(bus) >=
               sizeof(inbound) + (sizeof(inbound) / TORIRS_CMD_MAX_PAYLOAD + 1) *
                                     sizeof(struct ToriRS_CmdHeader) &&
           (got = ToriRSServer_EmbedRead(self->embed, 0, inbound, (int)sizeof(inbound))) > 0 )
    {
        int off = 0;

        while( off < got )
        {
            int chunk = got - off;

            if( chunk > TORIRS_CMD_MAX_PAYLOAD )
                chunk = TORIRS_CMD_MAX_PAYLOAD;
            CmdBus_Push(bus, TORIRS_CMD_NET_RECV, inbound + off, (uint16_t)chunk);
            off += chunk;
        }
    }
}

static void
party_close(struct NetTransportEmbed* self)
{
#if EMBED_PARTY_SOCKETS
    if( self->party_fd >= 0 )
    {
        /* Marks still queued are this tick's: the run ended before its READY.
         * They go now, ahead of the close; the leader takes them before its
         * log closes (torirs_server_embed.c party_final_marks). A link already
         * gone takes nothing, and the rest are dropped with it. */
        char mark[TORIRSSERVER_EMBED_LINK_MARK_MAX];

        while( ToriRSServer_EmbedMemberMarkTake(mark, (int)sizeof(mark)) )
        {
            if( !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_MARK,
                                            (const uint8_t*)mark, (int)strlen(mark)) )
                break;
        }
        close(self->party_fd);
    }
#endif
    if( self->party_fd >= 0 )
        ToriRSServer_EmbedPartyAuditArm(0);
    self->party_fd = -1;
    ToriRSServer_EmbedMemberLinkNote(0);
    ToriRSServer_EmbedLinkReaderFree(&self->party_in);
}

static void
embed_free(struct NetTransport* transport)
{
    struct NetTransportEmbed* self = (struct NetTransportEmbed*)transport;

    if( self->embed )
        ToriRSServer_EmbedStop(self->embed);
    party_close(self);
#if EMBED_PARTY_SOCKETS
    if( self->party_listener >= 0 )
        close(self->party_listener);
#endif
    ToriMem_Free(ToriMem_Net(), self->party_pending);
    ToriMem_Free(ToriMem_Net(), self->lead_out);
    ToriMem_Free(ToriMem_Net(), self);
}

/* ------------------------------------------------------------------ */
/* Party member: this client's world is in the leader's process        */
/* ------------------------------------------------------------------ */

static void
party_pending_append(
    struct NetTransportEmbed* self,
    const uint8_t* data,
    int len)
{
    if( self->party_pending_len + len > self->party_pending_cap )
    {
        int cap = self->party_pending_cap ? self->party_pending_cap : 65536;

        while( cap < self->party_pending_len + len )
            cap *= 2;
        self->party_pending =
            (uint8_t*)ToriMem_Realloc(ToriMem_Net(), self->party_pending, (size_t)cap);
        self->party_pending_cap = cap;
    }
    memcpy(self->party_pending + self->party_pending_len, data, (size_t)len);
    self->party_pending_len += len;
}

/* The link went away (or was given up on): say so, and END THIS MEMBER.
 *
 * Raid seam22 (party_death_and_member_readers; seam21's open item): a member
 * whose world is gone must not run on. It used to deliver what had arrived and
 * report DISCONNECTED, and the client then ran on its own clock -- in the long
 * Bloat scratch the leader died and the members drove about 1000 more client
 * ticks against no world, then timed out their `done` barrier, writing rows
 * the world never clocked. Every way this is reached means the lock step is
 * over for this raider: the leader's process ended (its run finished or it
 * died), the leader dropped this seat (no READY within
 * TORIRS_EMBED_PARTY_WAIT_S, or the world ended this player's session), the
 * leader went still past the wait, or the link broke protocol. A member's own
 * logout (TORIRS_NET_OUT_DISCONNECT) closes the link through party_close and
 * never comes here.
 *
 * So the member stops at this boundary, loudly: the line names the boundary
 * count (the leader's trace is the reference), and exit() flushes the line and
 * the ledger rows already written. run.py appends the member's
 * `run.unfinished` row quoting this line when its script had not finished,
 * and gate.party_lockstep compares the traces up to the leader's last
 * boundary. A run that ends normally never reaches this: every raider passes
 * the last barrier on the same lockstep tick and finishes in that frame,
 * before its next boundary. */
static void
party_member_lost(
    struct NetTransportEmbed* self,
    char const* why)
{
    TORIRS_ERR("net: party: link to the leader %s after %d boundar%s\n", why,
               self->party_boundaries, self->party_boundaries == 1 ? "y" : "ies");
    party_close(self);
    self->party_closed = 1;
    TORIRS_ERR("net: party: abort: this member's world is gone (the leader's link %s after "
               "boundary %d, tick %d) -- a member never runs past its leader\n",
               why, self->party_boundaries, self->party_last_tick);
    exit(EXIT_FAILURE);
}

/*
 * This client reached its boundary: READY, then wait for the leader's TICK,
 * collecting the tick's output on the way. Blocking here is the lock step --
 * this client does not run past a tick its world has not run.
 */
static void
party_member_boundary(struct NetTransportEmbed* self)
{
    long deadline = ToriRSServer_EmbedNowMs() + self->party_wait_ms;
    uint8_t ready[TORIRSSERVER_EMBED_LINK_READY_LEN];

    /* READY carries this member's clock frames since its last TICK; the
     * leader holds it to F (torirs_server_embed.h, "Lockstep, pinned"). */
    ToriRSServer_EmbedLinkReadyEncode(ready, self->clock_frames);
    self->clock_frames = 0;
    /* A launched member polls its mailbox and posts its status once a tick,
     * here, before its READY (raid seam37; torirs_server_embed.h 'M'); the
     * answer comes before the TICK. A run.py member sends nothing. */
    {
        static char mail[TORIRSSERVER_EMBED_LINK_MAIL_MAX];
        int const mail_length = ToriRSServer_EmbedMemberMailRequest(mail, (int)sizeof(mail));

        if( mail_length > 0 &&
            !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_MAIL,
                                        (const uint8_t*)mail, mail_length) )
        {
            party_member_lost(self, "closed");
            return;
        }
    }
    /* This tick's tick-log marks ('K'), before the READY: the leader pushes
     * them at its barrier, stamped with the tick they were made on. */
    {
        char mark[TORIRSSERVER_EMBED_LINK_MARK_MAX];

        while( ToriRSServer_EmbedMemberMarkTake(mark, (int)sizeof(mark)) )
        {
            if( !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_MARK,
                                            (const uint8_t*)mark, (int)strlen(mark)) )
            {
                party_member_lost(self, "closed");
                return;
            }
        }
    }
    if( !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_READY, ready,
                                    TORIRSSERVER_EMBED_LINK_READY_LEN) )
    {
        party_member_lost(self, "closed");
        return;
    }
    for( ;; )
    {
        int type;
        const uint8_t* payload;
        int len;
        long left;
        int filled;

        while( ToriRSServer_EmbedLinkNext(&self->party_in, &type, &payload, &len) )
        {
            if( type == TORIRSSERVER_EMBED_LINK_DATA )
                party_pending_append(self, payload, len);
            else if( type == TORIRSSERVER_EMBED_LINK_MAIL_ANSWER )
                ToriRSServer_EmbedMemberMailDeliver(payload, len);
            else if( type == TORIRSSERVER_EMBED_LINK_TICK )
            {
                int tick = 0;
                uint32_t digest = 0;

                if( !ToriRSServer_EmbedLinkTickDecode(payload, len, &tick, &digest) )
                {
                    party_member_lost(self, "sent a TICK of the wrong length (link protocol)");
                    return;
                }
                self->party_boundaries++;
                /* The leader prints the same line (party_flush): the three
                 * traces of one run compare line for line. */
                if( self->party_trace )
                    TORIRS_ERR("net: party: boundary %d -> tick %d digest %08x\n",
                               self->party_boundaries, tick, digest);
                self->party_last_tick = tick;
                ToriRSServer_EmbedLockstepNote(tick);
                ToriRSServer_EmbedClientTickNote(tick);
                return;
            }
            else
            {
                party_member_lost(self, "sent a frame the leader never sends");
                return;
            }
        }
        ToriRSServer_EmbedLaunchWatchdog();
        left = deadline - ToriRSServer_EmbedNowMs();
        if( left <= 0 )
        {
            party_member_lost(self, "sent no TICK within TORIRS_EMBED_PARTY_WAIT_S");
            return;
        }
        filled = ToriRSServer_EmbedLinkFill(self->party_fd, &self->party_in,
                                            left > 1000 ? 1000 : (int)left);
        if( filled < 0 )
        {
            /* Whatever the leader sent before it went still counts. */
            while( ToriRSServer_EmbedLinkNext(&self->party_in, &type, &payload, &len) )
                if( type == TORIRSSERVER_EMBED_LINK_DATA )
                    party_pending_append(self, payload, len);
            party_member_lost(self, "closed");
            return;
        }
    }
}

static void
party_member_poll(
    struct NetTransportEmbed* self,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    /* 1. client -> the leader's world */
    while( ToriRS_Network_PopOut(net, &header, payload) )
    {
        if( header.type == TORIRS_NET_OUT_CONNECT )
        {
            if( self->party_fd < 0 )
            {
                uint8_t seat[TORIRSSERVER_EMBED_LINK_SEAT_LEN];

                self->party_fd = ToriRSServer_EmbedPartyDial(
                    self->party_join_port, self->party_ever_joined ? 2000 : self->party_wait_ms);
                if( self->party_fd < 0 )
                {
                    emit_status(self, bus, TORIRS_NET_STATUS_FAILED);
                    return;
                }
                /* SEAT carries the link protocol and this member's k: the
                 * leader refuses a mismatch of either, loudly. */
                ToriRSServer_EmbedLinkSeatEncode(seat, self->party_seat, self->cycles_per_frame);
                if( !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_SEAT, seat,
                                                TORIRSSERVER_EMBED_LINK_SEAT_LEN) )
                {
                    party_close(self);
                    emit_status(self, bus, TORIRS_NET_STATUS_FAILED);
                    return;
                }
                self->party_ever_joined = 1;
                ToriRSServer_EmbedMemberLinkNote(1);
                TORIRS_ERR("net: party: joined the leader on 127.0.0.1:%d (seat %d)\n",
                           self->party_join_port, self->party_seat);
                self->party_closed = 0;
                self->party_pending_len = 0;
                self->party_boundaries = 0;
                self->next_tick_ms = 0;
                self->clock_frames = 0;
                ToriRSServer_EmbedPartyAuditArm(1);
            }
            emit_status(self, bus, TORIRS_NET_STATUS_CONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_SEND_DATA && self->party_fd >= 0 )
        {
            if( !ToriRSServer_EmbedLinkSend(self->party_fd, TORIRSSERVER_EMBED_LINK_DATA, payload,
                                            header.length) )
                party_member_lost(self, "closed");
        }
        else if( header.type == TORIRS_NET_OUT_DISCONNECT && self->party_fd >= 0 )
        {
            /* The leader's world logs this player out when the link ends,
             * as a socket server does when a socket ends. */
            party_close(self);
            self->party_pending_len = 0;
            self->next_tick_ms = 0;
            emit_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
        }
    }

    /* 2. the boundary, on this client's own clock */
    if( self->party_fd >= 0 && embed_clock_step(self) )
        party_member_boundary(self);

    /* 3. the leader's bytes -> this client, as the bus has room */
    if( self->party_pending_len > 0 )
    {
        int off = 0;

        while( off < self->party_pending_len &&
               CmdBus_FreeBytes(bus) >=
                   (size_t)TORIRS_CMD_MAX_PAYLOAD + sizeof(struct ToriRS_CmdHeader) )
        {
            int chunk = self->party_pending_len - off;

            if( chunk > TORIRS_CMD_MAX_PAYLOAD )
                chunk = TORIRS_CMD_MAX_PAYLOAD;
            CmdBus_Push(bus, TORIRS_CMD_NET_RECV, self->party_pending + off, (uint16_t)chunk);
            off += chunk;
        }
        memmove(self->party_pending, self->party_pending + off,
                (size_t)(self->party_pending_len - off));
        self->party_pending_len -= off;
    }
    if( self->party_closed && self->party_pending_len == 0 )
    {
        self->party_closed = 0;
        self->next_tick_ms = 0;
        emit_status(self, bus, TORIRS_NET_STATUS_DISCONNECTED);
    }
}

static struct NetTransportVTable const k_embed_vtable = {
    .poll = embed_poll,
    .free_ = embed_free,
};

struct ToriRSServerEmbed*
NetTransport_TestClock(struct NetTransport* t, unsigned long long now)
{
    assert(t);
    /* A socket transport has no test clock: that is an answer, not a
     * violation. "There is no transport" is the caller's to know. */
    if( t->vtable != &k_embed_vtable )
        return NULL;
    struct NetTransportEmbed* self = (struct NetTransportEmbed*)t;
    self->test_clock = 1;
    self->test_now = now;
    return self->embed;
}

void
NetTransport_CycleClock(struct NetTransport* t, unsigned long long cycles)
{
    assert(t);
    assert(t->vtable == &k_embed_vtable);
    struct NetTransportEmbed* self = (struct NetTransportEmbed*)t;
    self->cycle_clock = 1;
    self->cycle_now = cycles;
}

int
NetTransport_IsEmbed(struct NetTransport const* t)
{
    assert(t);
    return t->vtable == &k_embed_vtable;
}

void
NetTransport_EmbedClientFrameLocked(struct NetTransport* t, int frame_locked)
{
    assert(t);
    assert(t->vtable == &k_embed_vtable);
    struct NetTransportEmbed* self = (struct NetTransportEmbed*)t;
    self->client_frame_locked = frame_locked != 0;
}

struct NetTransport*
NetTransport_NewEmbed(int default_port, char const* rev_name)
{
    struct NetTransportEmbed* self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    (void)default_port; /* nothing to bind, nothing to dial */
    NetTransport_Init(&self->base, &k_embed_vtable);
    self->rev_name = rev_name;
    self->last_status = -1;
    self->poll_clock_ms = embed_poll_clock_ms();
    self->cycles_per_frame = ToriRSServer_EmbedLogicCyclesPerFrame();
    self->party_listener = -1;
    self->party_fd = -1;
    party_knobs(self);
    /* The server is started on CONNECT rather than here, so a client that never
     * logs in does not pay for loading the cache and the content tree. */
    return &self->base;
}

#else /* !TORIRS_EMBED_SERVER */

/*
 * Not built in.
 *
 * The embedded server is opt-in because linking it puts the whole server —
 * the tick, the script VM, the content loaders — inside the client binary, and
 * makes the client's build depend on a content tree it otherwise never reads.
 * That is the right default for a *client*; it is the wrong default for anyone
 * who wants one process.
 *
 *     make -C src torirs EMBED_SERVER=1
 *
 * Failing loudly here beats silently falling back to TCP and leaving someone to
 * work out why a manifest that says `transport=embed` is dialling port 43594.
 */
struct NetTransport*
NetTransport_NewEmbed(int default_port, char const* rev_name)
{
    (void)default_port;
    (void)rev_name;
    TORIRS_LOG("net: this build has no embedded server — rebuild with "
            "`make -C src torirs EMBED_SERVER=1`\n");
    return NULL;
}

struct ToriRSServerEmbed*
NetTransport_TestClock(struct NetTransport* t, unsigned long long now)
{
    assert(t);
    (void)t;
    (void)now;
    /* No embed transport exists in this build: no test clock. */
    return NULL;
}

void
NetTransport_CycleClock(struct NetTransport* t, unsigned long long cycles)
{
    (void)cycles;
    assert(t);
    (void)t;
    /* No embed transport exists in this build, so `t` is a socket one. */
    assert(!"NetTransport_CycleClock: this build has no embedded server");
}

int
NetTransport_IsEmbed(struct NetTransport const* t)
{
    assert(t);
    (void)t;
    return 0;
}

void
NetTransport_EmbedClientFrameLocked(struct NetTransport* t, int frame_locked)
{
    (void)frame_locked;
    assert(t);
    (void)t;
    /* No embed transport exists in this build (NetTransport_IsEmbed is 0). */
    assert(!"NetTransport_EmbedClientFrameLocked: this build has no embedded server");
}

#endif
