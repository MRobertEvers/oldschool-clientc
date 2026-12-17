#ifndef SRC_NET_NET_H
#define SRC_NET_NET_H

/*
 * ToriRS_Network: the networking subsystem the command bus feeds. Owns the
 * hierarchical state machine (DISCONNECTED -> LOGIN -> GAME), the ISAAC
 * ciphers, RSA key, login machine, and packet frame reader; ported from
 * v0/tori_rs_net.u.c with the GGame fields folded into this struct.
 *
 * Raw received bytes arrive via ToriRS_Network_HandleCmd (TORIRS_CMD_NET_RECV
 * on the bus); parsed game packets accumulate in a FIFO the exec layer drains
 * with PopPacket. Outbound bytes (CONNECT / SEND_DATA) go to `out`, which the
 * socket layer or mock server drains — this direction is not on the
 * serialized command bus.
 */

#include "cmd/cmdring.h"
#include "isaac.h"
#include "net/login/login_vtable.h"
#include "net/login/login_lc.h"
#include "packetbuffer.h"
#include "rev/gameproto_revisions.h"
#include "rev/revpacket.h"
#include "rsa.h"

#include <stdint.h>

enum ToriRS_NetState
{
    TORIRS_NET_DISCONNECTED = 0,
    TORIRS_NET_LOGIN,
    TORIRS_NET_GAME,
};

/** Mirrors the platform-side connection status (v0 ToriRSNetConnectionStatus). */
enum ToriRS_NetConnStatus
{
    TORIRS_NET_STATUS_DISCONNECTED = 0,
    TORIRS_NET_STATUS_CONNECTING = 1,
    TORIRS_NET_STATUS_CONNECTED = 2,
    TORIRS_NET_STATUS_FAILED = 3,
};

/** Outbound message types the socket layer consumes (v0 net message types). */
enum ToriRS_NetOutType
{
    TORIRS_NET_OUT_CONNECT = 1,   /* payload "host:port" */
    TORIRS_NET_OUT_SEND_DATA = 2, /* raw bytes to the socket */
    /*
     * Close the connection now, without waiting for the next CONNECT to do it
     * as a side effect.
     *
     * Which matters on a reconnect: the peer learns the old session is over
     * from the FIN, and a server that saves a character on disconnect needs
     * that to happen *before* the re-established session asks for it back. A
     * close folded into the re-dial makes the two simultaneous.
     */
    TORIRS_NET_OUT_DISCONNECT = 3,
};

/**
 * The login screen could not reach a server at all.
 *
 * Outside the protocol's own byte range so it can share ToriRS_Network's
 * login_reply, and negative so a profile spells it by name
 * ([login_reply:connect_failed]) rather than by number.
 */
#define TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED (-100)

/** Reference tables a login block can state a CRC for (the master index's
 *  entries, 255/0 .. 255/63). */
#define TORIRS_NET_ARCHIVE_CRC_MAX 64

struct RevPacket;

/** A LostCity 225 map file packet's consumer (ToriRS_Network_SetMapDataSink). */
typedef void (*ToriRS_Network_MapDataSink)(void* user, struct RevPacket const* packet);

struct ToriRS_Network
{
    enum ToriRS_NetState state;
    /**
     * The server's rejection byte from the last failed login, or -1.
     *
     * Survives the drop back to DISCONNECTED on purpose: that transition is
     * how the login screen learns the attempt failed, and the code is the only
     * thing that says WHY. TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED is the
     * transport's own answer for a socket that never got far enough to be
     * refused.
     */
    int login_reply;
    struct GameProtoRevTable const* rev;

    struct Isaac* random_in;
    struct Isaac* random_out;
    struct rsa rsa;
    int rsa_ready;

    struct LoginProto* loginproto;   /* classic login; live only in LOGIN */
    void* login_generic;             /* rev->login vtable handle; live only in LOGIN */
    struct PacketBuffer packet_buffer; /* live only in GAME */

    /** game -> platform: CONNECT / SEND_DATA frames (not on the command bus). */
    struct ToriRS_CmdRing out;

    /** Payload buffer and queue items kept between packets (packetbuffer.h). */
    struct NetPacketPool packet_pool;

    /** Parsed inbound packets, oldest first. */
    struct RevPacketItem* packets_head;
    struct RevPacketItem* packets_tail;
    /**
     * An open PACKET_GROUP: the bytes of it not yet consumed. Jagex's client
     * holds its frame until a group's N bytes are all in (deob client.java,
     * var3.field1554), so the group's packets apply together -- a rebuild
     * and the placement that depends on it in one frame. The members are
     * queued `held` and released when this reaches 0.
     */
    int group_open;
    int group_left;
    /** Counts the logins that reached TORIRS_NET_GAME on this network, the
     *  reconnects included: something owed once per game stream (the device
     *  report, app/app_device_lock.c) is owed again when this moves. */
    int game_stream_serial;

    int conn_status;
    /** The transport's NetTransport_PeerRemote, set when the host attaches
     *  it: 1 for a server across a network, whose silence the link watch
     *  times (app_net_link_watch); 0 for an in-process or replayed one. */
    int peer_remote;

    char host[128];
    char username[64];
    char password[64];
    /**
     * What `password` is: 0, a password, or 2, a one-time login token from
     * the play endpoint (the deob's class660.field7035; torirs_server_oauth.h).
     * The login block carries it as the auth type. Set by the connect call.
     */
    int login_auth_type;

    /** What the login block says this client is: the revision-239 login
     *  header's clientType / platformType (rsprot LoginClientType /
     *  LoginPlatformType: 7 = enhanced android, 10 = enhanced linux;
     *  platform 2 = android, 0 = default). The app sets them from the same
     *  resolved identity the cache scripts are told (CS2VM2_SetClientIdentity),
     *  so the server and the scripts agree on which gameframe this is. */
    int client_type;
    /** The low-memory mode, as the login block states it ([lowmem]
     *  login_flag: 289 Client 2968 `p1(lowMem ? 1 : 0)`, 225 client 7133;
     *  rev 239 bit 0 of the client-settings byte, deob client.java 1349).
     *  The app sets it with the identity above. */
    int lowmem;
    int platform_type;
    /**
     * The CRC of each reference table of the cache this client runs from
     * (255/i, as its master index states it), for the OSRS login block's CRC
     * slots (login_osrs.c, login_osrs_block.h): `archive_crc[i]` for index i,
     * 0 for an index the cache does not have. `archive_crc_count` is 0 until
     * the app states them (ToriRS_Network_SetArchiveCrcs); the block then
     * carries the revision table's old values.
     */
    uint32_t archive_crc[TORIRS_NET_ARCHIVE_CRC_MAX];
    int archive_crc_count;
    /**
     * The pack revconfig this client's cache comes from: the stem of its
     * client revconfig's `[pack] revconfig`, or OSRS_LOGIN_PACK_NONE for a
     * cache no pack built. Stated by the app (ToriRS_Network_SetPackRevconfig)
     * before a marked OSRS login, which asserts it was: the ToriRS login
     * carries it with the revision's name, and the server refuses a login
     * whose pair is not its own (docs/PACK_REVCONFIG.md, "Agreement between client and server": it
     * holds for a JS5-filled cache too).
     */
    char pack_revconfig[64];
    /**
     * Log in as a stock client: the OSRS block's subVersion is not ours and
     * the block carries no agreement, so it is byte for byte what a client
     * that is not this tree's sends, and the server sends it no control
     * frames. 0 (ours) unless ToriRS_Network_SetLoginStock said so: a test
     * standing in for a stock client.
     */
    int login_stock;

    loginproto_seed_fn seed_fn;
    void* seed_user;

    /* Where LostCity 225's map files go (PKT_NAME_DATA_LAND / _LOC and their
     * _DONE): handed over as they arrive, never queued -- the packet queue is
     * waiting on them. NULL drops them. */
    ToriRS_Network_MapDataSink map_data_sink;
    void* map_data_user;

    /**
     * This handshake is a reconnect, not a fresh login.
     *
     * Read by the login drivers when they build their block: it selects
     * GAMERECONNECT (18) over GAMELOGIN (16) and, at revisions that separate
     * them, swaps the credential section for the previous session's cipher
     * seed. Set by ToriRS_Network_Reconnect and cleared once the handshake
     * either succeeds or fails, so a later fresh login is not mislabelled.
     */
    int reconnect;
    /** The next ToriRS_Network_Reconnect is a world hop's login: a fresh
     * GAMELOGIN with the credentials, as the deob's gameState 45 sends, not
     * a GAMERECONNECT. Set by ToriRS_Network_Hop, spent by the reconnect. */
    int hop;

    /** The cipher seed the previous session authenticated with; what a
     * reconnect presents in place of a password. Valid when `has_prev_seed`. */
    int32_t prev_seed[4];
    int has_prev_seed;

    /** The local player's slot as last stated by a login response, or -1.
     * A reconnect keeps it: RECONNECT_OK restates nothing. */
    int local_index;
    /** The login response's staffModLevel (deob client.field892): 2 is a
     * moderator. What CS2 STAFFMODLEVEL answers, and what the chatbox's staff
     * paths key on. Kept across a reconnect like `local_index`. */
    int staff_mod_level;
    /** The login response's member byte (deob client.field770): 1 is a
     *  members account. The friend and ignore lists' free limits (200 and
     *  100, RS_Social_FriendListFull) key on it. Kept across a reconnect like
     *  `staff_mod_level`. */
    int member;

    /**
     * A previous session's seed and slot were handed in from outside this
     * process (ToriRS_Network_ArmResume) and the next ConnectLogin presents
     * them as a reconnect, once. What a reloaded browser tab boots with.
     */
    int resume_armed;

    /**
     * The handshake in flight is that armed reconnect. Left standing if it
     * fails, so the caller can learn so once (ToriRS_Network_TakeResumeRefused)
     * and log in with the password instead.
     */
    int resume_in_flight;

    /**
     * This connection is the RSProx replay transport's (main.c, `--replay`):
     * the one writer of the replay control frames (net/torirs_control.h,
     * TORIRS_CONTROL_REPLAY_*). Marked once, when that transport is made; a
     * replay frame on any other connection aborts
     * (App_ReplayControlExpected).
     */
    int replay;
    /**
     * This run talks to a server through this handle. Set once by the App
     * that made it, right after Init, and never cleared; a handle a test
     * builds by hand is not enabled unless it says so.
     */
    int enabled;
};

/** Initialize with a revision table and RSA key (hex exponent/modulus). */
void
ToriRS_Network_Init(
    struct ToriRS_Network* net,
    struct GameProtoRevTable const* rev,
    char const* rsa_exp_hex,
    char const* rsa_mod_hex);

void
ToriRS_Network_Free(struct ToriRS_Network* net);

/** This connection is played back by the RSProx replay transport, for the
 *  rest of its life. */
void
ToriRS_Network_MarkReplay(struct ToriRS_Network* net);

/** Was this connection marked as the RSProx replay transport's? */
int
ToriRS_Network_IsReplay(struct ToriRS_Network const* net);

/** This run talks to a server through `net`, for the rest of its life. */
void
ToriRS_Network_Enable(struct ToriRS_Network* net);

/** Was `net` enabled? False for a handle nothing called Enable on. */
int
ToriRS_Network_Enabled(struct ToriRS_Network const* net);

/**
 * The reference-table CRCs the next login states (see `archive_crc`): `crc[i]`
 * for index i, `count` entries (at most TORIRS_NET_ARCHIVE_CRC_MAX). A count
 * of 0 forgets them.
 */
void
ToriRS_Network_SetArchiveCrcs(
    struct ToriRS_Network* net,
    uint32_t const* crc,
    int count);

/** The pack revconfig name the next login states (see `pack_revconfig`):
 *  1 .. OSRS_LOGIN_AGREEMENT_NAME_MAX - 1 bytes. */
void
ToriRS_Network_SetPackRevconfig(
    struct ToriRS_Network* net,
    char const* name);

/** Log in as a stock client from now on (see `login_stock`). */
void
ToriRS_Network_SetLoginStock(struct ToriRS_Network* net);

/** Deterministic client seed (tests / record-replay). */
void
ToriRS_Network_SetSeedFn(
    struct ToriRS_Network* net,
    loginproto_seed_fn seed_fn,
    void* user);

/**
 * Hand LostCity 225's map files (DATA_LAND / DATA_LOC chunks and their
 * _DONE) to `sink` as they are decoded, instead of the packet queue. The
 * packets behind a 225 REBUILD_NORMAL wait on these files, so a queued copy
 * would wait on itself. The sink borrows the packet; the network frees it.
 */
void
ToriRS_Network_SetMapDataSink(
    struct ToriRS_Network* net,
    ToriRS_Network_MapDataSink sink,
    void* user);

/**
 * Begin the login handshake as ToriRS_Network_ConnectLogin does, with a
 * one-time login token in place of the password: the block says auth type
 * TOKEN, and the server spends the token instead of checking a password.
 * Revisions whose login has no auth type (pre-OSRS) send it as a password.
 */
void
ToriRS_Network_ConnectLoginToken(
    struct ToriRS_Network* net,
    char const* host,
    char const* username,
    char const* token);

/** Begin the login handshake: enter LOGIN and push a CONNECT to `out`. */
void
ToriRS_Network_ConnectLogin(
    struct ToriRS_Network* net,
    char const* host,
    char const* username,
    char const* password);

/**
 * Re-establish a session that was lost, reusing the stored host/credentials.
 *
 * This is the wire half of the reference client's `lostCon` (Client-TS
 * Client.ts:2734, deob gameState 40): the same handshake as ConnectLogin, but
 * announced as GAMERECONNECT so a server that kept the character can hand the
 * session back instead of logging it in again. Callers own the client-side
 * reset; this touches only the connection.
 *
 * Which handshake that is, is the revision's to state: `rev->reconnect_kind`
 * picks between LostCity's credential block behind opcode 18, RSProt's
 * cipher-seed block behind the same opcode, and having no reconnect at all.
 * The last of those still re-establishes the session — it sends an ordinary
 * GAMELOGIN, and a server that persists a character on disconnect hands the
 * same one back. The difference is a password round trip, not an outcome.
 *
 * Returns 0 when there is nothing to reconnect to (no prior ConnectLogin).
 */
int
ToriRS_Network_Reconnect(struct ToriRS_Network* net);

/**
 * The session moved world (LOGOUT_TRANSFER): the next ToriRS_Network_Reconnect
 * logs in afresh -- GAMELOGIN with the credentials it has, which the deob sends
 * from gameState 45 -- rather than presenting the seed. The answer is
 * LoginResponse.Ok, whose index the new world assigned.
 */
void
ToriRS_Network_Hop(struct ToriRS_Network* net);

/**
 * Hand this network a session that another process was playing: the cipher
 * seed that session authenticated with, and the slot it was told it had.
 *
 * A reloaded browser tab loses both with the wasm heap, and without them all
 * it can send is a fresh GAMELOGIN -- which a server reads as a new arrival,
 * not as the same player coming back. Armed, the next ToriRS_Network_ConnectLogin
 * sends GAMERECONNECT with this seed instead, once.
 *
 * Returns 0 when this revision has no seed reconnect, and the answer matters
 * to the caller: the title screen holds its loading bar over a reconnect
 * rather than showing a login form, and doing that over a handshake that is
 * really a passwordless GAMELOGIN is a bar that waits for a reply nothing can
 * send.
 */
int
ToriRS_Network_ArmResume(
    struct ToriRS_Network* net,
    int32_t const seed[4],
    int local_index);

/**
 * 1, once, when the armed reconnect was refused (or its link dropped) -- the
 * caller then logs in with the credentials it has. The seed is dropped with
 * it: whatever session it named is not coming back.
 */
int
ToriRS_Network_TakeResumeRefused(struct ToriRS_Network* net);

/**
 * Handle one TORIRS_CMD_NET_* command (raw-byte semantics):
 *   NET_RECV   -> drain bytes through the active state machine
 *   NET_STATUS -> update conn status; disconnect on FAILED/DISCONNECTED
 *   NET_CONNECT is a producer-only echo and is ignored here.
 */
void
ToriRS_Network_HandleCmd(
    struct ToriRS_Network* net,
    uint32_t cmd_type,
    uint8_t const* data,
    int len);

/** Server-initiated logout: tear down the game session state and return to
 * DISCONNECTED (login state machine freed, parsed FIFO drained). */
void
ToriRS_Network_Logout(struct ToriRS_Network* net);

/** Queue raw bytes to the socket (SEND_DATA). */
void
ToriRS_Network_SendRaw(
    struct ToriRS_Network* net,
    uint8_t const* data,
    int len);

/** Pop the oldest parsed packet into `out` (shallow copy; heap fields
 *  transfer to the caller, which must free with gameproto_free).
 *  Returns 1 when a packet was popped. */
int
ToriRS_Network_PopPacket(
    struct ToriRS_Network* net,
    struct RevPacket* out);

/** 1 when ToriRS_Network_PopPacket would hand out a packet now: a whole
 *  packet has arrived from the server and waits for the client to pop it. */
int
ToriRS_Network_HasPacket(struct ToriRS_Network const* net);

/** Drain the outbound ring into a socket-facing consumer. Returns 1 and
 *  fills header/payload when a frame was popped. payload must hold
 *  TORIRS_CMD_MAX_PAYLOAD bytes. */
int
ToriRS_Network_PopOut(
    struct ToriRS_Network* net,
    struct ToriRS_CmdHeader* header,
    uint8_t* payload);

#endif
