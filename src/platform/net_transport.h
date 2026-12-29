#ifndef SRC_PLATFORM_NET_TRANSPORT_H
#define SRC_PLATFORM_NET_TRANSPORT_H

/*
 * Transport seam. A NetTransport bridges the net subsystem's outbound ring to a
 * concrete wire and pushes received bytes onto the command bus as
 * TORIRS_CMD_NET_* — exactly the PlatformSocket_Poll contract, so the net stack
 * (and record/replay) is transport-blind. The revision table's transport_kind
 * (enum NetTransportKind in rev/gameproto_revisions.h) selects the impl:
 *   NET_TRANSPORT_TCP -> raw TCP (thin adapter over PlatformSocket)
 *   NET_TRANSPORT_WS  -> a minimal RFC 6455 WebSocket client (xrsps)
 *
 * NET_RECV always carries de-framed application bytes: the WS impl strips the
 * WebSocket frame headers, so the framer above (packetbuffer) never sees them.
 */

struct NetTransport;
struct ToriRS_Network;
struct ToriRS_CmdBus;

struct NetTransportVTable
{
    void (*poll)(struct NetTransport* t, struct ToriRS_Network* net, struct ToriRS_CmdBus* bus);
    void (*free_)(struct NetTransport* t);
    /** Would a poll now receive something? Takes nothing. NULL: the kind makes
     *  what it delivers in its poll (the embedded server, a replay), so
     *  nothing ever waits outside one. */
    int (*recv_waits)(struct NetTransport* t);
    /**
     * 1: the peer is across a network (TCP, WebSocket), so it can go quiet,
     * or this client can stop running under it, without the socket closing --
     * the link watch's silence, stall and attempt timers exist for that
     * (net/net_link_watch.h). 0: the peer is in this process or in lock step
     * with it (the embedded server, a party, an RSProx replay): it closes the
     * connection outright when it means to, and its quiet stretches are the
     * session's own (a replay's recorded gaps, a hold, a seek), so no timer
     * may read them as a dead link.
     */
    int peer_remote;
};

struct NetTransport
{
    /** The kind's own table. Also the kind's identity: NetTransport_IsEmbed
     *  and the rest compare it, so it never changes. */
    struct NetTransportVTable const* vtable;
    /**
     * What NetTransport_Poll calls: `vtable`, or the client monitor's counting
     * twin while the Client Settings Status page is open
     * (perf/client_monitor.c). Its own pointer so the swap never touches the
     * kind's identity, and the same two loads a poll always made.
     */
    struct NetTransportVTable const* ops;
};

/** Every constructor's first line: the kind's table, called directly. */
static inline void
NetTransport_Init(
    struct NetTransport* t,
    struct NetTransportVTable const* vtable)
{
    t->vtable = vtable;
    t->ops = vtable;
}

/** Create a transport for the given enum NetTransportKind; default_port applies
 * when the CONNECT target carries no ":port". `rev_name` is the client's
 * protocol name ("osrs239", ...): the embed transport hands it to the
 * in-process server so both ends always speak the same wire; the socket
 * transports ignore it (the remote host chose its own). Returns NULL on
 * unknown kind. */
struct NetTransport*
NetTransport_New(int kind, int default_port, char const* rev_name);

/** One poll step: drain net->out (connect/send), pump the connection, and push
 * received/de-framed bytes + status changes onto the bus. */
static inline void
NetTransport_Poll(struct NetTransport* t, struct ToriRS_Network* net, struct ToriRS_CmdBus* bus)
{
    t->ops->poll(t, net, bus);
}

/** Has something come from the peer that a poll has not taken yet? Asked of the
 *  kind's own table: the monitor's twin counts polls, and this is none. */
static inline int
NetTransport_RecvWaits(struct NetTransport* t)
{
    return t->vtable->recv_waits && t->vtable->recv_waits(t);
}

/** The kind's peer_remote (NetTransportVTable): whether the link watch's
 *  timers apply to a session over `t`. */
static inline int
NetTransport_PeerRemote(struct NetTransport const* t)
{
    return t->vtable->peer_remote;
}

static inline void
NetTransport_Free(struct NetTransport* t)
{
    if( t )
        t->vtable->free_(t);
}

/* The in-process transport's server, or NULL for any other kind. `t` must be
 * a transport: a client with no net asks nothing. */
struct ToriRSServerEmbed;
struct ToriRSServerEmbed* NetTransport_EmbedServer(struct NetTransport* t);

/* The world's clock (clock/game_clock.h GameClock_World), handed over every
 * frame before the poll: the in-process server's 600 ms tick falls where this
 * crosses the next 600 ms, and a party member's READY counts the frames that
 * stepped it. The game clock decides it alone -- the content test's virtual
 * clock, the cycles a frame-locked client ran (so a tick is always 30 client
 * cycles), TORIRS_EMBED_CLOCK_MS's step, or the wall. A party refuses the
 * wall. `t` must be an embed transport, and every poll needs one. */
struct GameClockWorld;
void NetTransport_WorldClock(struct NetTransport* t, struct GameClockWorld const* world);

/* Is `t` the in-process transport (NetTransport_NewEmbed)? */
int NetTransport_IsEmbed(struct NetTransport const* t);

/* The client's frames are not the wall clock's (GameClock_FrameLocked:
 * `--unlocked`, TORIRS_MAX_FRAMES), handed over every frame before the poll.
 * Read when the in-process server starts and kept for its life: such a
 * client's world dates itself by its ticks (ToriRSServer_EmbedDateFromTicks),
 * so `date_vars` / `date_minutes` do not depend on the wall clock. `t` must be
 * an embed transport. */
void NetTransport_EmbedClientFrameLocked(struct NetTransport* t, int frame_locked);

/*
 * RSProx replay (net_transport_replay.c): the server's half of a recorded
 * Jagex session, played back at this client. Created directly rather than by
 * kind, because it needs the recording: `rec` is an indexed
 * RsproxRecording (net/rsprox_recording.h), moved into the transport.
 * `rev` is the client's table for the recording's revision.
 */
struct RsproxRecording;
struct GameProtoRevTable;

struct NetTransport*
NetTransport_NewReplay(struct RsproxRecording* rec, struct GameProtoRevTable const* rev);

int NetTransport_IsReplay(struct NetTransport const* t);

/** The world's time (clock/game_clock.h GameClock_WorldMs), every frame
 *  before the poll: the recording plays by its steps. The game clock decides
 *  it -- the client's cycles x 20 ms when it is frame-locked or at a speed
 *  other than real time (30 cycles are one 600 ms tick however fast frames
 *  come), the wall otherwise, a frame's stall capped at
 *  NET_TRANSPORT_REPLAY_MAX_STEP_MS (a stall is not recorded time). `t` must
 *  be a replay transport. */
#define NET_TRANSPORT_REPLAY_MAX_STEP_MS 1000
void NetTransport_ReplayClock(struct NetTransport* t, unsigned long long world_ms);

/** What the replay's waits for the client are bounded by -- a rebuild that never
 *  ends, a seek that stands still -- is this clock from now on, handed over every
 *  frame before the poll, and not the wall's. For a run whose own time is counted
 *  (App_CountedMs): which packets come while a world is being built must not be the
 *  machine's choice in it. */
void NetTransport_ReplayWaitClock(struct NetTransport* t, unsigned long long wait_ms);

/** Unlocked: play as fast as the client runs, the recording's gaps kept in
 *  cycles. Locked (the default): at the recording's own pace. Switchable at
 *  any time; the clock does not jump. */
void NetTransport_ReplaySetUnlocked(struct NetTransport* t, int unlocked);
/** The clock in force: the setting above, or unlocked while a seek runs. */
int NetTransport_ReplayUnlocked(struct NetTransport* t);

/** The pace while locked, in thousandths of the recording's own: 1500, 2000,
 *  4000 (the account site's replay page). Any speed but 1000 takes the clock
 *  from the client's cycles, which the client runs at that multiple of the
 *  wall clock (main_replay.c follows this every frame, GameClock_SetSpeed).
 *  Unlocked overrides it. */
#define NET_TRANSPORT_REPLAY_SPEED_MIN 250
#define NET_TRANSPORT_REPLAY_SPEED_MAX 16000
void NetTransport_ReplaySetSpeed(struct NetTransport* t, int speed_milli);
int NetTransport_ReplaySpeed(struct NetTransport* t);

/** The client pays a fixed count of cycles a frame whatever the wall clock
 *  says (GameClock_FrameLocked: a bounded run, TORIRS_MAX_FRAMES, as the browser's
 *  fast-forward recipe sets it), every frame. Its cycles are then its clock
 *  even while the replay is locked, so the replay plays off them too: off the
 *  wall clock, a client running k cycles a frame outran the packets k times
 *  over and closed the session on its 15 s silence rule (net_link_watch.h)
 *  half a second after a lock, and every login after that the same way. */
void NetTransport_ReplayClientFrameLocked(struct NetTransport* t, int frame_locked);

/** SERVER_TICK_ENDs the client has executed, ever (RS_ServerTick_Serial of App.server_tick),
 *  every frame before the poll: a seek lands, and a hold reports, on the
 *  client's own count. */
void NetTransport_ReplayClientTicks(struct NetTransport* t, unsigned serial);
/** The client's packet pipeline is held on a load it awaits (a scene build, a
 *  cache fetch), every frame: the stalled-seek watchdog does not count it as
 *  a seek going nowhere (replay/replay_scrub.h ReplayScrub_ClientBusy). */
void NetTransport_ReplayClientBusy(struct NetTransport* t, int busy);

/*
 * The scrubber's controls (replay/replay_scrub.h). A position is a tick: tick
 * t is every packet of ticks < t executed by the client, none later staged.
 *
 *   Seek  to `tick` (clamped to 0..tick_count); replaces a seek in flight;
 *         keeps the hold / run state. Behind the playhead -- or after the
 *         recording finished -- the session restarts from the login.
 *   Step  to the position + `ticks` (a seek's target while one is in flight),
 *         then hold.
 *   Hold  stop the replay clock at the next tick boundary.
 *   Run   release a hold.
 *
 * While NetTransport_ReplaySeeking the client is expected to run as fast as it can,
 * undrawn and muted (main/main_replay.c MainReplay_Frame).
 */
void NetTransport_ReplaySeek(struct NetTransport* t, int tick);
void NetTransport_ReplayStep(struct NetTransport* t, int ticks);
void NetTransport_ReplayHold(struct NetTransport* t);
void NetTransport_ReplayRun(struct NetTransport* t);
/** Play on from a hold and hold again at `tick` (not behind the playhead). */
void NetTransport_ReplayHoldAt(struct NetTransport* t, int tick);
int NetTransport_ReplaySeeking(struct NetTransport* t);
int NetTransport_ReplayHeld(struct NetTransport* t);
/*
 * Session checkpoints (replay/replay_checkpoint.h, the store the scrubber
 * keeps: replay/replay_checkpoint_store.h). The client side is
 * replay/replay_checkpoint_play.c, every replay frame:
 *
 *   CheckpointWanted  a clean tick boundary (everything handed out executed,
 *                     nothing on the bus) the store wants a checkpoint at;
 *                     the client takes one and hands it over (CheckpointAdd);
 *   RestoreWanted     a seek's RESTORE step is ready: the checkpoint to put
 *                     back; the client restores it and says so (Restored).
 *   SeekFromCheckpoint the checkpoint check's seek (replay_scrub.h).
 */
#define NETTRANSPORT_HAS_REPLAY_CHECKPOINTS 1
struct ReplayCheckpoint;
int NetTransport_ReplayCheckpointWanted(struct NetTransport* t, int* out_tick, unsigned long long* out_clock_ms);
void NetTransport_ReplayCheckpointAdd(
    struct NetTransport* t,
    int tick,
    unsigned long long clock_ms,
    struct ReplayCheckpoint* cp);
struct ReplayCheckpoint const* NetTransport_ReplayRestoreWanted(struct NetTransport* t);
void NetTransport_ReplayRestored(struct NetTransport* t, double cost_ms);
void NetTransport_ReplaySeekFromCheckpoint(
    struct NetTransport* t,
    int tick,
    struct ReplayCheckpoint const* cp,
    int cp_tick,
    unsigned long long cp_clock_ms,
    int preroll);
/** The store's count and bytes, for the report. */
void NetTransport_ReplayCheckpointStats(struct NetTransport* t, int* out_count, unsigned long long* out_bytes);

/** The plan later seeks get: 1 the fast one (chase, keyframe, pre-roll), 0
 *  every tick simulated. Starts as TORIRS_REPLAY_SEEK says (`fast` or
 *  `fullsim`; unset is the default, replay/replay_scrub.h). */
void NetTransport_ReplaySetSeekFast(struct NetTransport* t, int fast);
struct ReplaySeekTimes;
/** The last landed seek's phase times (replay/replay_scrub.h). */
void NetTransport_ReplaySeekTimes(struct NetTransport* t, struct ReplaySeekTimes* out);
/** Client cycles per chase tick (1..30): TORIRS_REPLAY_CHASE_CYCLES. */
void NetTransport_ReplaySetChaseCycles(struct NetTransport* t, int cycles);
/** What the world ledger asks a typed npc customisation's colour counts of,
 *  by type (net/rev GameProtoNpcTypeLengths; ReplayScrub_SetNpcTypeLengths).
 *  Before the first poll. */
void NetTransport_ReplaySetNpcTypeLengths(
    struct NetTransport* t,
    int (*npc_types)(void* ctx, int old, int npc_type, int head, int* recolours, int* retextures),
    void* npc_types_ctx);

/** The recording's timeline as the page's timeline() JSON, malloc'd. */
char* NetTransport_ReplayTimelineJson(struct NetTransport* t);

struct NetTransportReplayStatus
{
    /** "idle", "connecting", "logging_in", "playing", "finished". */
    char const* phase;
    int tick;
    int tick_count;
    unsigned long long clock_ms;
    unsigned long long duration_ms;
    int unlocked;
    /** NetTransport_ReplaySetSpeed's setting (1000 = real time). */
    int speed_milli;
    /** Held at a rebuild until the client reports MAP_BUILD_COMPLETE. */
    int waiting_map;
    int revision;
    int world;
    /** Logins answered so far: "idle" with none is a client still booting. */
    int sessions;
    /** Of those, the ones that took the session up again over a new
     *  connection -- a recorded RECONNECT's RECONNECT_OK, a hop's login --
     *  rather than playing it from the start. */
    int resumed;
    /** The replay clock is held (a hold, or after a step). */
    int held;
    /** A seek is in flight; seek_target / seek_from are -1 when not. */
    int seeking;
    int seek_target;
    int seek_from;
    /** "", "restart", "chase", "world" or "preroll" (replay/replay_scrub.h). */
    char const* seek_phase;
    /** The recording header's timestamp: unix ms at t_ms 0. */
    long long timestamp_ms;
};

void NetTransport_ReplayGetStatus(struct NetTransport* t, struct NetTransportReplayStatus* out);

#endif
