#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_SESSION_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_SESSION_H

/*
 * One client's connection: the login handshake, the two ISAAC ciphers, and the
 * inbound frame reader.
 *
 * This is a *state machine*, and that is the whole point of the file. The
 * handshake used to be a straight-line function that blocked on
 * `recv_full(1)`, `recv_full(3)`, `recv_full(len)`. That is fine against a
 * socket with a thread to spare and impossible in-process: an embedded server
 * shares a thread with the client that is supposed to be feeding it, so a
 * blocking read is not a stall, it is a deadlock. Every wait here is instead
 * "do I have enough bytes yet?", re-entered on the next pump.
 *
 * It is also what the socket path always should have been. The old code had two
 * `fprintf(stderr, "split var-u8 header")` bailouts admitting it could not cope
 * with a packet torn across two reads, and stayed correct only because the
 * client happens to write each packet with one write(). That assumption is now
 * gone rather than documented.
 *
 * What is NOT here: game state, and the tick. A session carries bytes and says
 * when the stream came up; the world does the rest.
 */

#include "torirs_server_transport.h"

#include <stddef.h>
#include <stdint.h>

struct Isaac;
struct ToriRSServer;
struct ToriRSServerPlayer;

enum
{
    /*
     * Undecoded inbound bytes. Only has to hold one login block (about 400
     * bytes) or one game packet plus whatever arrived behind it; the reader
     * compacts after every drain.
     */
    TORIRSSERVER_SESSION_IN_MAX = 16384,
};

enum ToriRSServerSessionState
{
    /** Awaiting INIT_GAME_CONNECTION (opcode 14). */
    TORIRSSERVER_SESSION_INIT = 0,
    /** Session id sent; awaiting GAMELOGIN (opcode 16) and its block. */
    TORIRSSERVER_SESSION_LOGIN,
    /**
     * A JS5 (cache download) connection.
     *
     * The same socket carries either service and the client picks with its
     * FIRST byte: 14 opens a game login, 15 opens JS5. That is why this is a
     * session state rather than a second listener -- a vanilla client will not
     * reach the login screen without JS5, so a server that only speaks the game
     * protocol shows a client that never starts.
     *
     * Nothing here is ciphered: JS5 runs before any ISAAC pair exists.
     */
    TORIRSSERVER_SESSION_JS5,
    /**
     * A login is decoded and is being checked off the loop (`auth_async`): the
     * host's blocking-call pool asks the account server for the
     * password check and the character's lease (`auth_kind` says which).
     * Nothing is decoded until the host answers with
     * ToriRSServer_SessionAuthDone.
     */
    TORIRSSERVER_SESSION_AUTH,
    /** Ciphers armed; the game stream is running. */
    TORIRSSERVER_SESSION_ONLINE,
    /** Peer gone, or the stream went unrecoverable. */
    TORIRSSERVER_SESSION_DEAD,
};

struct ToriRSServerSession
{
    struct ToriRSServerTransport transport;
    enum ToriRSServerSessionState state;

    /* Heap, grown on demand up to TORIRSSERVER_SESSION_IN_MAX and cut back
     * to 4 KB once drained; freed by ToriRSServer_SessionFree. */
    uint8_t* in;
    int in_len;
    int in_cap;

    struct Isaac* cipher_out; /* server -> client opcode scramble */
    struct Isaac* cipher_in;  /* client -> server opcode descramble */

    int verbose;

    /** The name typed at the login screen, copied onto the player when the
     *  world comes up. */
    char display_name[32];

    /**
     * Who this connection is, once the host has given it a pool slot.
     *
     * NULL until then, and NULL again after a logout. The session is what
     * *decides* which player a decoded packet belongs to — with one connection
     * "the world's player" happened to be the right answer, and with two it is
     * whichever one logged in first. `player->session` is the same edge read the
     * other way, and the encoders have used it since the encoder pass.
     */
    struct ToriRSServerPlayer* player;

    /*
     * A packet whose opcode has been descrambled but whose body has not all
     * arrived. -1 when there is none.
     *
     * This field is what makes a torn packet survivable, and it exists because
     * ISAAC cannot be rewound: descrambling the opcode spends a byte of
     * keystream whether or not the rest of the packet is present, so the byte
     * is consumed here the instant it is read and the opcode is remembered
     * until the body catches up. The old reader instead printed "split var-u8
     * header" and gave up, and was only ever correct because the client writes
     * each packet with a single write().
     */
    int pending_opcode;

    /** Raised when the game stream arms; cleared by ToriRSServer_SessionTakeLogin
     *  so the caller runs the world's login burst exactly once. */
    int login_raised;

    /**
     * Set by a host that checks passwords off the loop (the standalone host
     * does; the embedded world and the selftests check inline). While the
     * state is TORIRSSERVER_SESSION_AUTH, `auth_user` / `auth_pass` are what
     * the host hands its pool, and the rest is what the login needs to finish
     * once the answer is back. `auth_pass` is wiped by SessionAuthDone.
     */
    int auth_async;
    /**
     * The save file, read off the loop by a host that does that (the
     * standalone host's login coroutine) before the login is raised. The
     * world's login parses these bytes instead of opening the file;
     * `save_len` 0 with `save_prefetched` set means there is no file -- a new
     * character. A ToriMem_ServerPlayers() block, freed by the login.
     */
    int save_prefetched;
    uint8_t* save_bytes;
    long save_len;
    char auth_user[64];
    /** The password, or for a TOKEN login the one-time login token. */
    char auth_pass[64];
    /** What the host's pool is asked to check (enum
     *  ToriRSServerSessionAuthKind). */
    int auth_kind;
    int32_t auth_seed[4];
    uint64_t auth_claimed;
    int auth_payload_len;

    /**
     * The handshake was GAMERECONNECT (18), not GAMELOGIN (16).
     *
     * A client whose connection died — a browser tab the OS stopped
     * scheduling, a dropped socket — asks for its session back rather than
     * logging in again. The block is the same one either way; what differs is
     * the answer. A reconnect is owed RECONNECT_OK carrying the player-info
     * init block, because no REBUILD_LOGIN follows it, and that block cannot
     * be written until the player exists and its save has been read. So the
     * response is deferred to the world's login path, and this is how it knows
     * (see ToriRSServer_WorldLogin).
     */
    int reconnect;

    /**
     * The cipher seed this session's handshake established -- the key a later
     * GAMERECONNECT for the same character has to present to be handed it.
     */
    int32_t seed[4];

    /** The web login of this connection at the sign-in gate, from the ticket
     *  the host checked; "" where there is no gate. Set by the host. */
    char web_login[64];

    /** The login stated that `seed` is the operating system's random bytes
     *  (TORIRS_CONTROL_LOGIN_SYSTEM_SEED). */
    int seed_is_system_random;

    /**
     * What a GAMERECONNECT presented as the previous session's seed. Zero for
     * a fresh login. The host compares it against the session being reclaimed
     * (torirs_server_claim.c).
     */
    int32_t presented_seed[4];

    /**
     * A revision-239 LoginResponse.Ok that has been composed but not sent.
     *
     * The response states `index`, the slot the client will treat as itself,
     * and the client learns it from there and nowhere else. That index is
     * `ToriRSServer_WirePlayerIndex(player->pid)` — so it cannot be written
     * during the handshake, because the handshake is what *raises* the login
     * and the pool slot is not handed out until a host answers that raise
     * (host_stage_login, pump_client). Sending it there read
     * `session->player ? session->player->pid : 0` against a field that is
     * still NULL, so every client was told it was index 1: correct for the
     * first player by coincidence, and for the second a client that believes
     * it is the first one. That is not a cosmetic mismatch — the GPI init
     * block skips the local slot, so the client reads every rough position one
     * slot out, and PLAYER_INFO's high-resolution records for the real local
     * player land on a slot the client thinks is someone else.
     *
     * So it waits, exactly as RECONNECT_OK does and for the same reason:
     * `ToriRSServer_WorldLogin` sends it once the player exists, ahead of
     * every game packet.
     */
    int login_ok_pending;

    /** The staffModLevel this login or reconnect is given: 2 for an account
     *  with `admin = 1`, else
     *  TORIRSSERVER_STAFF_LEVEL (a harness's), else 0. Resolved during the
     *  handshake; the pending response carries it and the host copies it onto
     *  the player (`ToriRSServerPlayer.staff_level`). */
    int staff_level;

    /** 1 when this login is an account with `admin = 1`, whatever the
     *  server's settings -- the account itself, not the staff level, which a
     *  harness's TORIRSSERVER_STAFF_LEVEL also raises. The host copies it onto
     *  the player (`ToriRSServerPlayer.account_admin`). */
    int account_admin;

    /** 1 when the account says `record = 1` (torirs_server_recording.h):
     *  answered with the login's check, copied onto the player
     *  (`ToriRSServerPlayer.account_record`). */
    int account_record;

    /** The login header's clientType / platformType (rsprot LoginClientType /
     *  LoginPlatformType), kept for the player the session becomes: a mobile
     *  client (enhanced android 7 / ios 8, or platform android 2 / apple 3)
     *  gets the mobile gameframe (`toplevel_osm`) instead of the desktop
     *  layout modes. Zero for the classic wires that carry neither. */
    int client_type;
    int platform_type;

    /** 1 when the login's subVersion was TORIRS_CONTROL_LOGIN_SUBVERSION: a
     *  ToriRS client, which reads control frames (net/torirs_control.h). A
     *  stock client is never sent one. */
    int torirs_control;
    /** 1 when it was TORIRS_CONTROL_LOGIN_SUBVERSION_FRESH: a ToriRS client
     *  booted fresh, holding no game state, so a reconnect from it is not
     *  re-attached with a resync (torirs_server_claim.h). */
    int client_fresh;
};

/*
 * The server's public identity, for a client built in the same process.
 *
 * Over a socket the client gets these from its manifest and the two ends agree
 * by configuration. In-process there is no manifest, and a test that restated
 * the modulus would be a second copy that can drift from the private half in
 * torirs_server_session.c. The exponent is the protocol's fixed 10001.
 */
extern const char* const TORIRSSERVER_RSA_PUBLIC_EXPONENT;
extern const char* const TORIRSSERVER_RSA_PUBLIC_MODULUS;

/** Take over a transport. Does not touch it until the first pump. */
void
ToriRSServer_SessionInit(
    struct ToriRSServerSession* session,
    const struct ToriRSServerTransport* transport,
    int verbose);

void
ToriRSServer_SessionFree(struct ToriRSServerSession* session);

/** Close the JS5 cache every session shares (opened on the first JS5
 *  handshake). The host's teardown; the next handshake opens it again. */
void
ToriRSServer_SessionJs5Release(void);

/**
 * The server-cache boot's client opener (ToriRSServer_ServCacheSetClientOpener):
 * open the JS5 store now, while the boot holds the cache pair's locks, from
 * `client_dir` (or TORIRSSERVER_JS5_CACHE when set), and pin it
 * (Js5ServerCacheSetPinned): what it serves changes only when a reload
 * swaps the rebuilt pair in (ToriRSServer_SessionJs5Reload).
 */
void
ToriRSServer_SessionJs5OpenPinned(const char* client_dir);

/**
 * Re-read the pinned JS5 store from its directory (the reload holds the
 * client cache's lock). 1 when it now serves what the directory holds (or
 * there is no store open: the first handshake opens it), 0 when the
 * directory does not validate and the old contents are still served.
 */
int
ToriRSServer_SessionJs5Reload(void);

/**
 * The reload that switches the world to a pair in other folders: serve
 * `client_dir` from now on (Js5ServerCacheReloadFrom), every handle into the
 * old folder closed. Under TORIRSSERVER_JS5_CACHE the store is that folder's
 * and is re-read in place, as ToriRSServer_SessionJs5Reload. 1, or 0 when
 * `client_dir` does not validate and the old contents are still served.
 */
int
ToriRSServer_SessionJs5Switch(const char* client_dir);

/** The same switch with its slow half (opening `client_dir`'s store and
 *  building its master) on any thread: Prepare returns the store to take, or
 *  NULL when nothing is to be switched that way (no JS5 store runs, or
 *  TORIRSSERVER_JS5_CACHE pins another; then Switch as before) or it does not
 *  open; Take, at the tick, swaps it in. Free an untaken one with
 *  ToriRSServer_SessionJs5Discard. */
struct Js5ServerCache;

struct Js5ServerCache*
ToriRSServer_SessionJs5Prepare(const char* client_dir);

void
ToriRSServer_SessionJs5Take(struct Js5ServerCache* prepared);

void
ToriRSServer_SessionJs5Discard(struct Js5ServerCache* prepared);

/**
 * The CRC of each reference table the JS5 store serves, as its master index
 * (255/255) states it: `crc[i]` for index i, 0 for an index it does not have.
 * Returns the entry count (at most `capacity`), or 0 when no store opens.
 * What a login's CRC block is held to (the server revconfig's [login]
 * check_crcs).
 */
int
ToriRSServer_SessionJs5ReferenceCrcs(
    uint32_t* crc,
    int capacity);

struct ToriRSServerWire;

/**
 * The pack revconfig this world states to a login's agreement: the running
 * server cache's stamp name, or OSRS_LOGIN_PACK_NONE when it was booted from
 * a cache no pack built (login_osrs_block.h).
 */
const char*
ToriRSServer_WorldPackName(void);

/**
 * Whether a login may play on a world whose wire is `wire` and whose stated
 * pack is `world_pack` (login_osrs_block.h, "THE TORIRS AGREEMENT").
 *
 * `marked` is whether its subVersion was ours. An unmarked login holds unless
 * the wire is a derived (wide-id) revision. A marked one holds when the two
 * names at `*pos` of `body` (the XTEA body, `body_len` bytes) are exactly the
 * wire's name and `world_pack`; a name that is empty, over-long or runs off
 * the body does not hold. A world whose `world_pack` is OSRS_LOGIN_PACK_NONE
 * (no server cache, so no stamp) compares the revision only. On 0, `why` is one sentence naming both sides
 * ("client said X/Y, stamp says X'/Y'").
 */
int
ToriRSServer_LoginAgreementHolds(
    const struct ToriRSServerWire* wire,
    const char* world_pack,
    int marked,
    const uint8_t* body,
    int body_len,
    int* pos,
    char* why,
    size_t why_size);

/**
 * Move whatever the transport has into the session and advance as far as the
 * bytes allow: complete the handshake, then decode and dispatch whole packets.
 *
 * Never blocks and never partially consumes a packet. Returns 0 once the
 * session is dead, which is the caller's cue to stop.
 */
int
ToriRSServer_SessionPump(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv);

/** What a TORIRSSERVER_SESSION_AUTH session asks the host to check. */
enum ToriRSServerSessionAuthKind
{
    /** `auth_pass` is the password. */
    TORIRSSERVER_SESSION_AUTH_PASSWORD,
    /** `auth_pass` is a one-time login token (auth type TOKEN), for the
     *  host to redeem (ToriRSServer_OAuthRedeemOtl) before the lease. */
    TORIRSSERVER_SESSION_AUTH_TOKEN,
    /** A GAMERECONNECT: no password, only the lease. The host asks for that
     *  only once the session key opens the character it names
     *  (ToriRSServer_ClaimAllowed). */
    TORIRSSERVER_SESSION_AUTH_RECONNECT,
};

/**
 * The answer to a TORIRSSERVER_SESSION_AUTH check: an enum
 * ToriRSServerAuthResult, and the account's admin and record flags. Finishes
 * the login exactly as an inline check would have (a refusal is sent and the
 * session dies; anything else arms the stream and raises the login).
 */
void
ToriRSServer_SessionAuthDone(
    struct ToriRSServerSession* session,
    struct ToriRSServer* srv,
    int auth,
    int admin,
    int record);

/** 1 exactly once, on the pump that armed the game stream. The caller answers
 *  it by initialising the world and sending the login burst. */
int
ToriRSServer_SessionTakeLogin(struct ToriRSServerSession* session);

/**
 * Send the revision-239 LoginResponse.Ok the handshake held back.
 *
 * Called by `ToriRSServer_WorldLogin` once the session has its pool slot, and
 * a no-op for anything with nothing pending — a reconnect (RECONNECT_OK is the
 * response there) or a pre-239 wire (a bare `0x02` goes out inline, and the
 * local index arrives later as UPDATE_PID).
 *
 * Returns 0 and kills the session if the write fails.
 */
int
ToriRSServer_SessionSendLoginOk(struct ToriRSServerSession* session);

/** 1 when no login answer is owed any more. While it is 0 the client reads the
 *  login stream, and the only bytes this session may be sent are the answer:
 *  RECONNECT_OK for a reconnect, LoginResponse.Ok for a login that waits for
 *  its pool slot. */
int
ToriRSServer_SessionLoginAnswered(const struct ToriRSServerSession* session);

/** Frame-level write. Bytes are already scrambled and framed by the encoder. */
int
ToriRSServer_SessionSend(
    struct ToriRSServerSession* session,
    const uint8_t* data,
    int len);

int
ToriRSServer_SessionAlive(const struct ToriRSServerSession* session);

/** A descriptor to select() on, or -1 when there is nothing to wait on —
 *  which is what an embedded session always reports. */
int
ToriRSServer_SessionPollfd(const struct ToriRSServerSession* session);

/** Bytes the transport already holds — see its `buffered` contract. Nonzero
 *  means pump now; waiting on the descriptor would wait for a peer that is
 *  itself waiting for this session's reply. */
int
ToriRSServer_SessionBuffered(const struct ToriRSServerSession* session);

/** Bytes this session has written that the peer has not been given yet — see
 *  the transport's `pending` contract. */
int
ToriRSServer_SessionPendingOut(const struct ToriRSServerSession* session);

/** Undecoded inbound bytes the session is holding on its own account.
 *  Nonzero after a pump means it stopped early (a login to run, or JS5
 *  backpressure) and must be re-entered without waiting for the peer. */
int
ToriRSServer_SessionPendingIn(const struct ToriRSServerSession* session);

void
ToriRSServer_SessionKill(struct ToriRSServerSession* session);

#endif
