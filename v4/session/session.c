#include "session/session.h"

#include "cmd/cmdbus.h"
#include "game/rs_server_tick.h"
#include "mem/torirs_mem.h"
#include "net/isaac.h"
#include "net/login/login_lc_messages.h"
#include "net/login/login_os1_messages.h"
#include "net/login/login_osrs_messages.h"
#include "net/login/login_vtable.h"
#include "net/net.h"
#include "net/net_link_watch.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"
#include "net/session_end.h"
#include "session/session_key.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum
{
    CYCLE_MS = 20,
    /* Quiet for so long, the client says that it is still there. */
    KEEPALIVE_CYCLES = 50,
    /* A tick's end that did not come within a whole tick will not. */
    TICK_OPEN_MAX_CYCLES = APP_SERVER_TICK_LOGIC_CYCLES,
};

struct Session
{
    struct ToriRS_Network net;
    /* The revision's table, but for its login: that is k_login. */
    struct GameProtoRevTable table;
    struct SessionWriter writer;
    struct NetLinkWatch link_watch;
    struct SessionServerInfo server_info;
    char host[160];
    uint64_t cycle;

    /* Packets wait in the network's own queue, however many. Of its first `seen`, up to
     * `last_scanned`, it is known where a tick opens and ends; the first `ready` may be taken. */
    struct RevPacketItem* last_scanned;
    int scanned_packets;
    int takeable_packets;
    bool ticks_have_ends;
    bool tick_open;
    uint64_t tick_open_cycle;
    /* The last one seen ends the session. */
    bool logout_seen;

    struct MapFiles map_files; /* in 225 */

    /* Of a login: what has come and is not read. */
    uint8_t* login_bytes;
    int login_count;
    int login_capacity;
    int32_t seed[4];                        /* that the last request said */
    struct Isaac* seed_source;              /* Session_SetRandom. NULL: not given */
    struct SessionAccepted const* accepted; /* while Session_EnterGame runs */

    /* Not told yet, in this order: a session is dialled again only after it was lost. */
    bool logged_in;
    enum SessionEvent pending_event;
    bool reconnect_pending;

    bool is_new_login;             /* Session_IsNewLogin */
    bool previous_key_sent;        /* the server has seen the old session's key in this login */
    bool has_no_password;          /* the session was begun by its key: Session_ResumeFromKey */
    struct SessionKey resumed_key; /* that one */
    int other_seed_attempts;       /* use_other_seed */
    int game_streams;
    /* Bytes of the game stream came since the last cycle. */
    bool received_bytes;
    uint64_t slept_ms;
    /* The send ring's head at the last cycle, and when it last moved, whoever sent. */
    uint32_t sent_head;
    uint64_t last_send_cycle;
    /* The player asked to leave: a link lost before this is 0 is the logout. */
    int logout_cycles_left;
};

/*
 * v3's network drives a login itself, by the machine that the revision's table names, inside the
 * call that brings the bytes. Ours is a Task. So the network is given a machine that does nothing:
 * it waits until Session_EnterGame has the server's answer, and hands that over. Then the network
 * does what it does after every login: it says the player's slot, reads the player table of a
 * RECONNECT_OK, and takes the bytes behind the answer as the game stream.
 */
static void*
login_begin(
    struct ToriRS_Network* net,
    char const* user,
    char const* password)
{
    return (char*)net - offsetof(struct Session, net);
}

static int
login_accept_reply(
    void* session,
    uint8_t const* bytes,
    int count)
{
    struct Session const* const s = session;

    assert(s->accepted);
    assert(count >= s->accepted->bytes);
    return s->accepted->bytes;
}

static int
login_send_nothing(
    void* session,
    uint8_t* out,
    int size)
{
    return 0;
}

static int
login_state(void* session)
{
    struct Session const* const s = session;

    return s->accepted ? LOGINPROTO_SUCCESS : LOGINPROTO_AWAIT_RECV;
}

static int
login_player_slot(void* session)
{
    struct Session const* const s = session;

    return s->net.local_index;
}

static uint8_t const*
login_player_info(
    void* session,
    int* count)
{
    struct Session const* const s = session;

    *count = s->accepted->player_info_bytes;
    return s->accepted->player_info;
}

static void
login_end(void* session)
{}

static struct NetLoginVTable const k_login = {
    .new_ = login_begin,
    .recv = login_accept_reply,
    .send = login_send_nothing,
    .poll = login_state,
    .local_index = login_player_slot,
    .reconnect_block = login_player_info,
    .free_ = login_end,
};

static void
reset_server_info(struct Session* s)
{
    RS_SessionInfo_Reset(&s->server_info.info);
    s->server_info.pid = -1;
}

/* v3's network hands these over as it reads them, and frees them. */
static void
handle_map_packet(
    void* user,
    struct RevPacket const* packet)
{
    struct Session* const s = user;
    struct PktMapData const* const p = &packet->_map_data;
    int const square = p->map_x << 8 | p->map_z;

    if( packet->packet_type == PKT_NAME_DATA_LAND || packet->packet_type == PKT_NAME_DATA_LOC )
        MapFiles_AddPiece(
            &s->map_files, square, p->kind == 1, p->offset, p->total, p->data, p->data_length);
    else
        MapFiles_MarkComplete(&s->map_files, square, p->kind == 1);
}

bool
Session_TakeMapFile(
    struct Session* s,
    struct MapFile* file)
{
    assert(s);
    return MapFiles_TakeComplete(&s->map_files, file);
}

struct Session*
Session_New(struct SessionServer const* server)
{
    struct Session* const s = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*s));

    assert(s);
    assert(server->rev);
    assert(server->pack);
    ToriRS_Network_Init(&s->net, server->rev, server->key_exponent, server->key_modulus);
    assert(s->net.rsa_ready);
    /* The network takes an empty host for "never logged in". */
    if( server->host[0] && server->port > 0 )
        snprintf(s->host, sizeof(s->host), "%s:%d", server->host, server->port);
    else
        snprintf(s->host, sizeof(s->host), "%s", server->host[0] ? server->host : "replay");
    ToriRS_Network_Enable(&s->net);
    s->writer = (struct SessionWriter){ .rev = &s->table, .opcode_cipher = s->net.random_out };
    s->table = *server->rev;
    s->table.login = &k_login;
    s->net.rev = &s->table;
    /* Asked of the table, not learned from the first end: the login's tick is a tick too. */
    s->ticks_have_ends = s->table.packetin_wire(PKT_NAME_SERVER_TICK_END) >= 0;
    ToriRS_Network_SetPackRevconfig(&s->net, server->pack[0] ? server->pack : OSRS_LOGIN_PACK_NONE);
    ToriRS_Network_SetMapDataSink(&s->net, handle_map_packet, s);
    NetLinkWatch_Reset(&s->link_watch);
    reset_server_info(s);
    return s;
}

void
Session_SetChecksums(
    struct Session* s,
    int32_t const checksums[9])
{
    assert(s);
    assert(checksums);
    assert(s->net.state == TORIRS_NET_DISCONNECTED);
    memcpy(s->table.jag_checksum, checksums, sizeof(s->table.jag_checksum));
}

void
Session_SetClient(
    struct Session* s,
    struct SessionClient const* client)
{
    assert(s);
    assert(client);
    s->net.client_type = client->type;
    s->net.platform_type = client->platform;
    s->net.lowmem = client->low_memory;
}

/* The first `count` words of a login's new seed. False: they stay as they are, for no random words
 * were given, or a test states the seed itself. */
static bool
fill_random_seed(
    struct Session* s,
    int count)
{
    if( !s->seed_source || s->net.seed_fn )
        return false;
    for( int i = 0; i < count; i++ )
        s->seed[i] = isaac_next(s->seed_source);
    return true;
}

void
Session_SetRandom(
    struct Session* s,
    uint32_t const words[8])
{
    int seed[8];

    assert(s);
    assert(words);
    assert(!s->seed_source);
    memcpy(seed, words, sizeof(seed));
    s->seed_source = isaac_new(seed, 8);
}

void
Session_Free(struct Session* s)
{
    if( !s )
        return;
    ToriRS_Network_Free(&s->net);
    if( s->seed_source )
        isaac_free(s->seed_source);
    ToriMem_Free(ToriMem_Net(), s->login_bytes);
    MapFiles_Clear(&s->map_files);
    ToriMem_Free(ToriMem_Net(), s);
}

struct ToriRS_Network*
Session_Network(struct Session* s)
{
    assert(s);
    return &s->net;
}

int
Session_LoginReply(struct Session const* s)
{
    assert(s);
    return s->net.login_reply;
}

struct SessionPlayer
Session_Player(struct Session const* s)
{
    assert(s);
    return (struct SessionPlayer){
        .slot = s->net.local_index,
        .staff_mod_level = s->net.staff_mod_level,
        .member = s->net.member != 0,
    };
}

struct SessionWriter const*
Session_Writer(struct Session const* s)
{
    assert(s);
    return &s->writer;
}

void
Session_SendPacket(
    struct Session* s,
    uint8_t const* bytes,
    int count)
{
    assert(s);
    assert(bytes);
    assert(count > 0);
    assert(Session_IsInGame(s));
    ToriRS_Network_SendRaw(&s->net, bytes, count);
}

/* What the server's packets said of the session: reboot timer, pid. GameCore writes it. */
struct SessionServerInfo*
Session_GetServerInfo(struct Session* s)
{
    assert(s);
    return &s->server_info;
}

bool
Session_IsInGame(struct Session const* s)
{
    assert(s);
    return s->net.state == TORIRS_NET_GAME;
}

bool
Session_IsNewLogin(struct Session const* s)
{
    assert(s);
    return s->is_new_login;
}

bool
Session_IsReconnecting(struct Session const* s)
{
    assert(s);
    return NetLinkWatch_Lost(&s->link_watch);
}

enum SessionEvent
Session_TakeEvent(struct Session* s)
{
    enum SessionEvent event;

    assert(s);
    if( s->logged_in )
    {
        s->logged_in = false;
        return SESSION_LOGGED_IN;
    }
    event = s->pending_event;
    s->pending_event = SESSION_NOTHING;
    if( event == SESSION_NOTHING && s->reconnect_pending )
    {
        s->reconnect_pending = false;
        event = SESSION_RECONNECT_NOW;
    }
    return event;
}

/* ---- whole ticks ---- */

static void
close_tick(struct Session* s)
{
    s->tick_open = false;
    s->takeable_packets = s->scanned_packets;
}

static bool
is_logout_packet(enum GameProtoPktName name)
{
    return name == PKT_NAME_LOGOUT || name == PKT_NAME_LOGOUT_WITHREASON ||
           name == PKT_NAME_LOGOUT_TRANSFER;
}

static void
scan_new_packets(struct Session* s)
{
    struct RevPacketItem* item =
        s->last_scanned ? s->last_scanned->next_nullable : s->net.packets_head;

    /* `held`: of a PACKET_GROUP that is not all here. */
    for( ; item && !item->held && !s->logout_seen; item = item->next_nullable )
    {
        enum GameProtoPktName const name = item->packet.packet_type;

        s->last_scanned = item;
        s->scanned_packets++;
        s->logout_seen = is_logout_packet(name);
        if( s->ticks_have_ends && !s->tick_open && gameproto_packet_latches(name) )
        {
            s->tick_open = true;
            s->tick_open_cycle = s->cycle;
        }
        /* No end follows a logout. */
        if( !s->tick_open || name == PKT_NAME_SERVER_TICK_END || s->logout_seen )
            close_tick(s);
    }
}

bool
Session_TakePacket(
    struct Session* s,
    struct RevPacket* out)
{
    int popped;

    assert(s);
    assert(out);
    if( s->takeable_packets == 0 )
        return false;
    if( s->net.packets_head == s->last_scanned )
        s->last_scanned = NULL;
    popped = ToriRS_Network_PopPacket(&s->net, out);
    assert(popped);
    (void)popped;
    s->scanned_packets--;
    s->takeable_packets--;
    return true;
}

/* ---- the login ---- */

/* v3's network forgets the old session's key whenever a login that was to take it up again fails.
 * Here only if the server has seen the key in that login: a server that was not reached has refused
 * nothing. So a short loss of the network does not end at the title. */
static void
handle_link_status(
    struct Session* s,
    void const* status,
    int bytes)
{
    bool const keeps_key = s->net.has_prev_seed && !s->previous_key_sent;

    if( keeps_key )
        s->net.has_prev_seed = 0;
    ToriRS_Network_HandleCmd(&s->net, TORIRS_CMD_NET_STATUS, status, bytes);
    if( keeps_key )
        s->net.has_prev_seed = 1;
}

/* The network has another state, or more packets. */
static void
handle_network_change(struct Session* s)
{
    if( s->net.game_stream_serial != s->game_streams )
    {
        s->game_streams = s->net.game_stream_serial;
        s->logged_in = true;
        s->received_bytes = true;
    }
    scan_new_packets(s);
    /* The link closed inside a tick: what came of it counts, as in the real client, and no more
     * comes. */
    if( !Session_IsInGame(s) )
        close_tick(s);
}

/* The login that was dialled asks for the session that was lost. */
static bool
requests_lost_session(struct Session const* s)
{
    if( s->net.rev->reconnect_kind == NET_RECONNECT_CREDS )
        return s->net.reconnect != 0;
    return login_osrs_can_present_seed(&s->net);
}

static void
reset_login(struct Session* s)
{
    TORI_TELEM_LINE(DEBUG_TRACE, "session: log in to %s\n", s->host);
    s->login_count = 0;
    s->previous_key_sent = false;
    MapFiles_Clear(&s->map_files);
    s->is_new_login = !requests_lost_session(s);
    s->net.conn_status = TORIRS_NET_STATUS_CONNECTING; /* what it was is the last link's */
}

void
Session_Connect(
    struct Session* s,
    struct SessionAccount const* account)
{
    assert(s);
    assert(account);
    assert(account->user[0]);
    assert(s->net.state == TORIRS_NET_DISCONNECTED);
    NetLinkWatch_Reset(&s->link_watch);
    s->has_no_password = false;
    if( account->with_token )
        ToriRS_Network_ConnectLoginToken(&s->net, s->host, account->user, account->secret);
    else
        ToriRS_Network_ConnectLogin(&s->net, s->host, account->user, account->secret);
    reset_login(s);
}

void
Session_Reconnect(struct Session* s)
{
    int dialled;

    assert(s);
    if( !Session_IsReconnecting(s) )
        ToriRS_Network_Hop(&s->net); /* its word for a new login */
    dialled = ToriRS_Network_Reconnect(&s->net);
    assert(dialled && "somebody was logged in");
    (void)dialled;
    reset_login(s);
}

/* ---- a session of an earlier run ---- */

bool
Session_CanResumeFromKey(struct Session const* s)
{
    assert(s);
    return s->table.reconnect_kind == NET_RECONNECT_SEED;
}

/* The network is left as it stands after that session has lost its link. */
void
Session_ResumeFromKey(
    struct Session* s,
    char const* user,
    struct SessionKey const* key)
{
    struct ToriRS_Network* const net = &s->net;

    assert(s);
    assert(user);
    assert(user[0]);
    assert(key);
    assert(Session_CanResumeFromKey(s));
    assert(net->state == TORIRS_NET_DISCONNECTED);
    snprintf(net->host, sizeof(net->host), "%s", s->host);
    snprintf(net->username, sizeof(net->username), "%s", user);
    net->password[0] = '\0';
    memcpy(net->prev_seed, key->seed, sizeof(net->prev_seed));
    net->has_prev_seed = 1;
    net->local_index = key->player.slot;
    net->staff_mod_level = key->player.staff_mod_level;
    net->member = key->player.member;
    net->resume_in_flight = 1; /* the request says that this client has nothing of the session */
    s->has_no_password = true;
    s->resumed_key = *key;
    s->other_seed_attempts = key->has_older_seed ? 2 : 0;
    NetLinkWatch_Reset(&s->link_watch);
    (void)NetLinkWatch_Drop(&s->link_watch);
}

bool
Session_FindKey(
    struct Session const* s,
    struct SessionKey* key)
{
    assert(s);
    assert(key);
    *key = (struct SessionKey){ .player = Session_Player(s) };
    if( !Session_CanResumeFromKey(s) || !s->net.has_prev_seed )
        return false;
    if( Session_IsInGame(s) )
    {
        memcpy(key->seed, s->net.prev_seed, sizeof(key->seed));
        return true;
    }
    if( !Session_IsLoggingIn(s) || !s->previous_key_sent )
        return false;
    memcpy(key->seed, s->seed, sizeof(key->seed));
    memcpy(key->older_seed, s->net.prev_seed, sizeof(key->older_seed));
    key->has_older_seed = true;
    return true;
}

char const*
Session_GetUser(struct Session const* s)
{
    assert(s);
    return s->net.username;
}

bool
Session_IsLoggingIn(struct Session const* s)
{
    assert(s);
    return s->net.state == TORIRS_NET_LOGIN;
}

static void
store_login_bytes(
    struct Session* s,
    void const* bytes,
    int count)
{
    if( s->login_count + count > s->login_capacity )
    {
        s->login_capacity = (s->login_count + count) * 2;
        s->login_bytes = ToriMem_Realloc(ToriMem_Net(), s->login_bytes, (size_t)s->login_capacity);
        assert(s->login_bytes);
    }
    memcpy(s->login_bytes + s->login_count, bytes, (size_t)count);
    s->login_count += count;
}

uint8_t const*
Session_LoginBytes(
    struct Session const* s,
    int* count)
{
    assert(s);
    assert(count);
    *count = s->login_count;
    return s->login_bytes;
}

void
Session_DropLoginBytes(
    struct Session* s,
    int count)
{
    assert(s);
    assert(count > 0);
    assert(count <= s->login_count);
    s->login_count -= count;
    memmove(s->login_bytes, s->login_bytes + count, (size_t)s->login_count);
}

void
Session_SendLoginBytes(
    struct Session* s,
    uint8_t const* bytes,
    int count)
{
    assert(s);
    assert(bytes);
    if( Session_IsLoggingIn(s) )
        ToriRS_Network_SendRaw(&s->net, bytes, count);
}

static void
send_login_request(
    struct Session* s,
    uint8_t const* bytes,
    int count)
{
    assert(count > 0 && "the world's RSA key encrypts");
    Session_SendLoginBytes(s, bytes, count);
}

void
Session_SendOsrsLoginRequest(
    struct Session* s,
    uint64_t session_id)
{
    struct LoginOsrsRequest request;
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];

    assert(s);
    login_osrs_make_seed(&s->net, s->seed);
    request = login_osrs_request_from(&s->net);
    request.has_system_seed = fill_random_seed(s, 4);
    request.seed = s->seed;
    request.session_id = session_id;
    s->previous_key_sent = login_osrs_can_present_seed(&s->net);
    if( s->previous_key_sent )
        request.prev_seed = s->net.prev_seed;
    send_login_request(s, bytes, login_osrs_write_request(&request, bytes));
}

void
Session_SendOsrs1LoginRequest(struct Session* s)
{
    struct LoginOs1Request request;
    uint8_t bytes[LOGIN_OS1_WRITTEN_MAX];

    assert(s);
    login_os1_make_seed(&s->net, s->seed);
    (void)fill_random_seed(s, 4);
    request = login_os1_request_from(&s->net);
    request.seed = s->seed;
    send_login_request(s, bytes, login_os1_write_request(&request, bytes));
}

void
Session_SendLostCityHello(struct Session* s)
{
    uint8_t bytes[LOGIN_LC_WRITTEN_MAX];

    assert(s);
    Session_SendLoginBytes(s, bytes, login_lc_write_hello(s->net.username, bytes));
}

void
Session_SendLostCityLoginRequest(
    struct Session* s,
    uint64_t server_seed)
{
    struct LoginLcRequest request;
    uint8_t bytes[LOGIN_LC_WRITTEN_MAX];

    assert(s);
    login_lc_make_own_seed(&s->net, s->seed);
    (void)fill_random_seed(s, 2); /* the other two are the server's */
    login_lc_take_server_seed(server_seed, s->seed);
    request = login_lc_request_from(&s->net);
    request.seed = s->seed;
    send_login_request(s, bytes, login_lc_write_request(&request, bytes));
}

void
Session_EnterGame(
    struct Session* s,
    struct SessionAccepted const* accepted)
{
    struct ToriRS_Network* const net = &s->net;

    assert(s);
    assert(accepted);
    assert(accepted->bytes > 0);
    assert(Session_IsLoggingIn(s));
    memcpy(net->prev_seed, s->seed, sizeof(net->prev_seed));
    net->has_prev_seed = 1;
    /* By its key a session is taken up again or refused. The older kinds ask for it, and are let in
     * either way. */
    if( net->rev->reconnect_kind == NET_RECONNECT_CREDS )
        s->is_new_login = !accepted->resumed;
    if( !accepted->resumed )
    {
        net->local_index = accepted->player.slot;
        net->staff_mod_level = accepted->player.staff_mod_level;
        net->member = accepted->player.member;
    }
    login_osrs_seed_ciphers(s->seed, net->random_out, net->random_in); /* alike in all three */
    s->other_seed_attempts = 0;
    s->accepted = accepted;
    ToriRS_Network_HandleCmd(net, TORIRS_CMD_NET_RECV, s->login_bytes, s->login_count);
    s->accepted = NULL;
    s->login_count = 0;
    assert(Session_IsInGame(s));
    handle_network_change(s);
}

_Static_assert(
    SESSION_REPLY_NO_CONNECTION == TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED,
    "v3's own");

static void
end_session(
    struct Session* s,
    enum SessionEvent why);

/* The server has refused the key of an earlier run's session. If that run did not live to hear what
 * became of its last request, it left two seeds, and the other one may be the right one: so that is
 * shown in the next attempt, and then the first one again, for the server may still have been busy
 * with that request. */
static bool
use_other_seed(struct Session* s)
{
    struct SessionKey* const key = &s->resumed_key;
    int32_t refused[4];

    if( s->other_seed_attempts == 0 )
        return false;
    s->other_seed_attempts--;
    memcpy(refused, key->seed, sizeof(refused));
    memcpy(key->seed, key->older_seed, sizeof(key->seed));
    memcpy(key->older_seed, refused, sizeof(key->older_seed));
    memcpy(s->net.prev_seed, key->seed, sizeof(s->net.prev_seed));
    s->net.has_prev_seed = 1;
    return true;
}

/* If the server has seen the old session's key, the next one is a new login, or there is none. */
void
Session_FailLogin(
    struct Session* s,
    int reply)
{
    int32_t const closed = TORIRS_NET_STATUS_DISCONNECTED;

    assert(s);
    assert(!Session_IsInGame(s));
    if( Session_IsLoggingIn(s) )
    {
        handle_link_status(s, &closed, (int)sizeof(closed));
        ToriRS_Network_Logout(&s->net); /* our end of the link too */
    }
    s->net.login_reply = reply;
    if( !Session_IsReconnecting(s) )
        s->pending_event = SESSION_LOGIN_FAILED;
    else if( s->has_no_password && !s->net.has_prev_seed && !use_other_seed(s) )
        end_session(s, SESSION_RECONNECT_REFUSED);
}

void
Session_AbortLogin(struct Session* s)
{
    assert(s);
    if( Session_IsLoggingIn(s) )
        ToriRS_Network_Logout(&s->net);
}

/* ---- the end of a session ---- */

/* The close goes into the send ring, behind what was sent before it. */
static void
end_session(
    struct Session* s,
    enum SessionEvent why)
{
    TORI_TELEM_LINE(
        DEBUG_TRACE,
        "session: ended, reason %d, at cycle %llu\n",
        (int)why,
        (unsigned long long)s->cycle);
    ToriRS_Network_Logout(&s->net); /* its queue goes too */
    s->last_scanned = NULL;
    s->scanned_packets = 0;
    close_tick(s);
    s->logout_seen = false;
    s->received_bytes = false;
    s->logout_cycles_left = 0;
    s->reconnect_pending = false;
    if( why != SESSION_CONNECTION_LOST )
        reset_server_info(s);
    /* The other two dial again; a watch that knows of no session does not. */
    if( why != SESSION_CONNECTION_LOST && why != SESSION_WORLD_HOP )
        NetLinkWatch_Reset(&s->link_watch);
    s->pending_event = why;
}

void
Session_Logout(struct Session* s)
{
    assert(s);
    if( Session_IsInGame(s) )
        s->logout_cycles_left = SESSION_END_LOGOUT_WAIT_CYCLES;
    else
        end_session(s, SESSION_LOGGED_OUT); /* nobody to ask */
}

void
Session_HandleLogoutPacket(
    struct Session* s,
    struct RevPacket const* packet)
{
    enum SessionEvent why = SESSION_LOGGED_OUT;

    assert(s);
    assert(packet);
    assert(is_logout_packet(packet->packet_type));
    assert(s->logout_seen);
    assert(s->scanned_packets == 0);
    if( packet->packet_type == PKT_NAME_LOGOUT_TRANSFER )
    {
        why = SESSION_WORLD_HOP;
        (void)NetLinkWatch_Drop(&s->link_watch);
        ToriRS_Network_Hop(&s->net);
    }
    else if(
        packet->packet_type == PKT_NAME_LOGOUT_WITHREASON &&
        packet->_logout_withreason.reason == 1 )
        why = SESSION_KICKED;
    else if(
        packet->packet_type == PKT_NAME_LOGOUT_WITHREASON &&
        packet->_logout_withreason.reason == 2 )
        why = SESSION_SERVER_UPDATING;
    end_session(s, why);
}

void
Session_AddSleepTime(
    struct Session* s,
    uint64_t ms)
{
    assert(s);
    s->slept_ms += ms;
}

/* ---- the link ---- */

void
Session_HandleNetCommand(
    struct Session* s,
    int type,
    void const* payload,
    int bytes)
{
    assert(s);
    assert(
        type == TORIRS_CMD_NET_CONNECT || type == TORIRS_CMD_NET_RECV ||
        type == TORIRS_CMD_NET_STATUS);
    if( bytes > 0 )
        assert(payload);
    if( type == TORIRS_CMD_NET_RECV && Session_IsLoggingIn(s) )
    {
        store_login_bytes(s, payload, bytes);
        return;
    }
    if( type == TORIRS_CMD_NET_STATUS )
        handle_link_status(s, payload, bytes);
    else
        ToriRS_Network_HandleCmd(&s->net, (uint32_t)type, payload, bytes);
    if( type == TORIRS_CMD_NET_RECV && Session_IsInGame(s) )
        s->received_bytes = true;
    handle_network_change(s);
}

static void
send_keepalive(
    struct Session* s,
    bool now)
{
    if( s->net.out.head == s->sent_head &&
        (now || s->cycle - s->last_send_cycle >= KEEPALIVE_CYCLES) )
        SESSION_SEND(s, net_out_no_timeout(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    if( s->net.out.head == s->sent_head )
        return;
    s->sent_head = s->net.out.head;
    s->last_send_cycle = s->cycle;
}

static void
watch_link(struct Session* s)
{
    struct NetLinkSighting seen = {
        .now_ms = (s->cycle + 1) * CYCLE_MS, /* 0 is the watch's "never" */
        .asleep_total_ms = s->slept_ms,
        .in_game = Session_IsInGame(s),
        .logging_in = Session_IsLoggingIn(s),
        /* What came before the close is taken first. */
        .socket_closed = s->net.state == TORIRS_NET_DISCONNECTED && s->takeable_packets == 0 &&
                         (s->net.conn_status == TORIRS_NET_STATUS_DISCONNECTED ||
                          s->net.conn_status == TORIRS_NET_STATUS_FAILED),
        .peer_remote = s->net.peer_remote != 0,
    };
    char const* why = "";

    if( s->received_bytes && !Session_IsReconnecting(s) )
        NetLinkWatch_NotePacket(&s->link_watch, seen.now_ms);
    s->received_bytes = false;
    switch( NetLinkWatch_Step(&s->link_watch, &seen, &why) )
    {
    case NET_LINK_LOST:
        TORI_TELEM_LINE(DEBUG_TRACE, "session: the link is lost: %s\n", why);
        end_session(s, s->logout_cycles_left > 0 ? SESSION_LOGGED_OUT : SESSION_CONNECTION_LOST);
        break;
    case NET_LINK_WOKE:
        send_keepalive(s, true);
        break;
    case NET_LINK_RECONNECT:
        TORI_TELEM_LINE(
            DEBUG_TRACE, "session: dial again, attempt %d\n", s->link_watch.reconnect_attempts);
        s->reconnect_pending = true;
        break;
    case NET_LINK_GAVE_UP:
        end_session(s, SESSION_RECONNECT_FAILED);
        break;
    case NET_LINK_REESTABLISHED:
    case NET_LINK_IDLE:
        break;
    }
}

void
Session_AdvanceToCycle(
    struct Session* s,
    uint64_t cycle)
{
    assert(s);
    s->cycle = cycle;
    (void)RS_SessionInfo_StepRebootTimer(&s->server_info.info);
    if( Session_IsInGame(s) )
        send_keepalive(s, false);
    if( s->tick_open && cycle - s->tick_open_cycle >= TICK_OPEN_MAX_CYCLES )
    {
        TORI_TELEM_LINE(
            DEBUG_TRACE,
            "session: a tick without an end, at cycle %llu\n",
            (unsigned long long)cycle);
        close_tick(s);
    }
    /* The server has said goodbye: its closed socket is no lost link. */
    if( !s->logout_seen )
        watch_link(s);
    if( s->logout_cycles_left > 0 )
        s->logout_cycles_left--;
}
