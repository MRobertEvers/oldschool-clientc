#include "session/session.h"

#include "cmd/cmdbus.h"
#include "game/rs_server_tick.h"
#include "mem/torirs_mem.h"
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
    struct NetLinkWatch link;
    struct SessionRecords records;
    char host[160];
    uint64_t cycle;

    /* Packets wait in the network's own queue, however many. Of its first `seen`, up to
     * `last_seen`, it is known where a tick opens and ends; the first `ready` may be taken. */
    struct RevPacketItem* last_seen;
    int seen;
    int ready;
    bool ticks_have_ends;
    bool tick_open;
    uint64_t tick_opened;
    /* The last one seen ends the session. */
    bool logout_seen;

    struct MapFiles map_files; /* in 225 */

    /* Of a login: what has come and is not read. */
    uint8_t* login_bytes;
    int login_count;
    int login_capacity;
    int32_t seed[4];                        /* that the last request said */
    struct SessionAccepted const* accepted; /* while Session_EnterGame runs */

    /* Not told yet, in this order: a session is dialled again only after it was lost. */
    bool logged_in;
    enum SessionEvent lost;
    bool dial_again;

    bool is_new;    /* Session_IsNewLogin */
    bool key_shown; /* the server has seen the old session's key in this login */
    int game_streams;
    /* Bytes of the game stream came since the last cycle. */
    bool heard;
    uint64_t slept_ms;
    /* The send ring's head at the last cycle, and when it last moved, whoever sent. */
    uint32_t sent_head;
    uint64_t sent_at;
    /* The player asked to leave: a link lost before this is 0 is the logout. */
    int logout_wait;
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
login_take_answer(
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
    .recv = login_take_answer,
    .send = login_send_nothing,
    .poll = login_state,
    .local_index = login_player_slot,
    .reconnect_block = login_player_info,
    .free_ = login_end,
};

static void
forget_records(struct Session* s)
{
    RS_SessionInfo_Reset(&s->records.info);
    s->records.pid = -1;
}

/* v3's network hands these over as it reads them, and frees them. */
static void
take_map_piece(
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
        MapFiles_EndFile(&s->map_files, square, p->kind == 1);
}

bool
Session_NextMapFile(
    struct Session* s,
    struct MapFile* file)
{
    assert(s);
    return MapFiles_Next(&s->map_files, file);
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
    s->writer = (struct SessionWriter){ .rev = &s->table, .random_out = s->net.random_out };
    s->table = *server->rev;
    s->table.login = &k_login;
    s->net.rev = &s->table;
    /* Asked of the table, not learned from the first end: the login's tick is a tick too. */
    s->ticks_have_ends = s->table.packetin_wire(PKT_NAME_SERVER_TICK_END) >= 0;
    ToriRS_Network_SetPackRevconfig(&s->net, server->pack[0] ? server->pack : OSRS_LOGIN_PACK_NONE);
    ToriRS_Network_SetMapDataSink(&s->net, take_map_piece, s);
    NetLinkWatch_Reset(&s->link);
    forget_records(s);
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

void
Session_Free(struct Session* s)
{
    if( !s )
        return;
    ToriRS_Network_Free(&s->net);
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

struct SessionRecords*
Session_Records(struct Session* s)
{
    assert(s);
    return &s->records;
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
    return s->is_new;
}

bool
Session_Reconnecting(struct Session const* s)
{
    assert(s);
    return NetLinkWatch_Lost(&s->link);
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
    event = s->lost;
    s->lost = SESSION_NOTHING;
    if( event == SESSION_NOTHING && s->dial_again )
    {
        s->dial_again = false;
        event = SESSION_DIAL_AGAIN;
    }
    return event;
}

/* ---- whole ticks ---- */

static void
close_tick(struct Session* s)
{
    s->tick_open = false;
    s->ready = s->seen;
}

static bool
ends_session(enum GameProtoPktName name)
{
    return name == PKT_NAME_LOGOUT || name == PKT_NAME_LOGOUT_WITHREASON ||
           name == PKT_NAME_LOGOUT_TRANSFER;
}

static void
see_new_packets(struct Session* s)
{
    struct RevPacketItem* item = s->last_seen ? s->last_seen->next_nullable : s->net.packets_head;

    /* `held`: of a PACKET_GROUP that is not all here. */
    for( ; item && !item->held && !s->logout_seen; item = item->next_nullable )
    {
        enum GameProtoPktName const name = item->packet.packet_type;

        s->last_seen = item;
        s->seen++;
        s->logout_seen = ends_session(name);
        if( s->ticks_have_ends && !s->tick_open && gameproto_packet_latches(name) )
        {
            s->tick_open = true;
            s->tick_opened = s->cycle;
        }
        /* No end follows a logout. */
        if( !s->tick_open || name == PKT_NAME_SERVER_TICK_END || s->logout_seen )
            close_tick(s);
    }
}

bool
Session_NextPacket(
    struct Session* s,
    struct RevPacket* out)
{
    int popped;

    assert(s);
    assert(out);
    if( s->ready == 0 )
        return false;
    if( s->net.packets_head == s->last_seen )
        s->last_seen = NULL;
    popped = ToriRS_Network_PopPacket(&s->net, out);
    assert(popped);
    (void)popped;
    s->seen--;
    s->ready--;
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
    bool const keeps_key = s->net.has_prev_seed && !s->key_shown;

    if( keeps_key )
        s->net.has_prev_seed = 0;
    ToriRS_Network_HandleCmd(&s->net, TORIRS_CMD_NET_STATUS, status, bytes);
    if( keeps_key )
        s->net.has_prev_seed = 1;
}

/* The network has another state, or more packets. */
static void
take_network_changes(struct Session* s)
{
    if( s->net.game_stream_serial != s->game_streams )
    {
        s->game_streams = s->net.game_stream_serial;
        s->logged_in = true;
        s->heard = true;
    }
    see_new_packets(s);
    /* The link closed inside a tick: what came of it counts, as in the real client, and no more
     * comes. */
    if( !Session_IsInGame(s) )
        close_tick(s);
}

/* The login that was dialled asks for the session that was lost. */
static bool
asks_for_lost_session(struct Session const* s)
{
    if( s->net.rev->reconnect_kind == NET_RECONNECT_CREDS )
        return s->net.reconnect != 0;
    return login_osrs_can_present_seed(&s->net);
}

static void
begin_login(struct Session* s)
{
    TORI_TELEM_LINE(DEBUG_TRACE, "session: log in to %s\n", s->host);
    s->login_count = 0;
    s->key_shown = false;
    MapFiles_Clear(&s->map_files);
    s->is_new = !asks_for_lost_session(s);
    s->net.conn_status = TORIRS_NET_STATUS_CONNECTING; /* what it was is the last link's */
}

void
Session_Dial(
    struct Session* s,
    struct SessionAccount const* account)
{
    assert(s);
    assert(account);
    assert(account->user[0]);
    assert(s->net.state == TORIRS_NET_DISCONNECTED);
    NetLinkWatch_Reset(&s->link);
    if( account->with_token )
        ToriRS_Network_ConnectLoginToken(&s->net, s->host, account->user, account->secret);
    else
        ToriRS_Network_ConnectLogin(&s->net, s->host, account->user, account->secret);
    begin_login(s);
}

void
Session_DialAgain(struct Session* s)
{
    int dialled;

    assert(s);
    if( !Session_Reconnecting(s) )
        ToriRS_Network_Hop(&s->net); /* its word for a new login */
    dialled = ToriRS_Network_Reconnect(&s->net);
    assert(dialled && "somebody was logged in");
    (void)dialled;
    begin_login(s);
}

bool
Session_IsLoggingIn(struct Session const* s)
{
    assert(s);
    return s->net.state == TORIRS_NET_LOGIN;
}

static void
keep_login_bytes(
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
send_request(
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
    request.seed = s->seed;
    request.session_id = session_id;
    s->key_shown = login_osrs_can_present_seed(&s->net);
    if( s->key_shown )
        request.prev_seed = s->net.prev_seed;
    send_request(s, bytes, login_osrs_write_request(&request, bytes));
}

void
Session_SendOsrs1LoginRequest(struct Session* s)
{
    struct LoginOs1Request request;
    uint8_t bytes[LOGIN_OS1_WRITTEN_MAX];

    assert(s);
    login_os1_make_seed(&s->net, s->seed);
    request = login_os1_request_from(&s->net);
    request.seed = s->seed;
    send_request(s, bytes, login_os1_write_request(&request, bytes));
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
    login_lc_take_server_seed(server_seed, s->seed);
    request = login_lc_request_from(&s->net);
    request.seed = s->seed;
    send_request(s, bytes, login_lc_write_request(&request, bytes));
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
        s->is_new = !accepted->taken_up_again;
    if( !accepted->taken_up_again )
    {
        net->local_index = accepted->player.slot;
        net->staff_mod_level = accepted->player.staff_mod_level;
        net->member = accepted->player.member;
    }
    login_osrs_seed_ciphers(s->seed, net->random_out, net->random_in); /* alike in all three */
    s->accepted = accepted;
    ToriRS_Network_HandleCmd(net, TORIRS_CMD_NET_RECV, s->login_bytes, s->login_count);
    s->accepted = NULL;
    s->login_count = 0;
    assert(Session_IsInGame(s));
    take_network_changes(s);
}

_Static_assert(
    SESSION_REPLY_NO_CONNECTION == TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED,
    "v3's own");

/* If the server has seen the old session's key, the next one is a new login. */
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
    if( !Session_Reconnecting(s) )
        s->lost = SESSION_LOST_REFUSED;
}

void
Session_GiveUpLogin(struct Session* s)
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
    s->last_seen = NULL;
    s->seen = 0;
    close_tick(s);
    s->logout_seen = false;
    s->heard = false;
    s->logout_wait = 0;
    s->dial_again = false;
    if( why != SESSION_LOST_LINK )
        forget_records(s);
    /* The other two dial again; a watch that knows of no session does not. */
    if( why != SESSION_LOST_LINK && why != SESSION_LOST_HOP )
        NetLinkWatch_Reset(&s->link);
    s->lost = why;
}

void
Session_Logout(struct Session* s)
{
    assert(s);
    if( Session_IsInGame(s) )
        s->logout_wait = SESSION_END_LOGOUT_WAIT_CYCLES;
    else
        end_session(s, SESSION_LOST_LOGGED_OUT); /* nobody to ask */
}

void
Session_ServerLogout(
    struct Session* s,
    struct RevPacket const* packet)
{
    enum SessionEvent why = SESSION_LOST_LOGGED_OUT;

    assert(s);
    assert(packet);
    assert(ends_session(packet->packet_type));
    assert(s->logout_seen);
    assert(s->seen == 0);
    if( packet->packet_type == PKT_NAME_LOGOUT_TRANSFER )
    {
        why = SESSION_LOST_HOP;
        (void)NetLinkWatch_Drop(&s->link);
        ToriRS_Network_Hop(&s->net);
    }
    else if(
        packet->packet_type == PKT_NAME_LOGOUT_WITHREASON &&
        packet->_logout_withreason.reason == 1 )
        why = SESSION_LOST_KICKED;
    else if(
        packet->packet_type == PKT_NAME_LOGOUT_WITHREASON &&
        packet->_logout_withreason.reason == 2 )
        why = SESSION_LOST_UPDATING;
    end_session(s, why);
}

void
Session_CheckAfterSleep(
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
        keep_login_bytes(s, payload, bytes);
        return;
    }
    if( type == TORIRS_CMD_NET_STATUS )
        handle_link_status(s, payload, bytes);
    else
        ToriRS_Network_HandleCmd(&s->net, (uint32_t)type, payload, bytes);
    if( type == TORIRS_CMD_NET_RECV && Session_IsInGame(s) )
        s->heard = true;
    take_network_changes(s);
}

static void
keep_alive(
    struct Session* s,
    bool now)
{
    if( s->net.out.head == s->sent_head && (now || s->cycle - s->sent_at >= KEEPALIVE_CYCLES) )
        SESSION_SEND(s, net_out_no_timeout(net->rev, net->random_out, buf, sizeof(buf)));
    if( s->net.out.head == s->sent_head )
        return;
    s->sent_head = s->net.out.head;
    s->sent_at = s->cycle;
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
        .socket_closed = s->net.state == TORIRS_NET_DISCONNECTED && s->ready == 0 &&
                         (s->net.conn_status == TORIRS_NET_STATUS_DISCONNECTED ||
                          s->net.conn_status == TORIRS_NET_STATUS_FAILED),
        .peer_remote = s->net.peer_remote != 0,
    };
    char const* why = "";

    if( s->heard && !Session_Reconnecting(s) )
        NetLinkWatch_NotePacket(&s->link, seen.now_ms);
    s->heard = false;
    switch( NetLinkWatch_Step(&s->link, &seen, &why) )
    {
    case NET_LINK_LOST:
        TORI_TELEM_LINE(DEBUG_TRACE, "session: the link is lost: %s\n", why);
        end_session(s, s->logout_wait > 0 ? SESSION_LOST_LOGGED_OUT : SESSION_LOST_LINK);
        break;
    case NET_LINK_WOKE:
        keep_alive(s, true);
        break;
    case NET_LINK_RECONNECT:
        TORI_TELEM_LINE(
            DEBUG_TRACE, "session: dial again, attempt %d\n", s->link.reconnect_attempts);
        s->dial_again = true;
        break;
    case NET_LINK_GAVE_UP:
        end_session(s, SESSION_LOST_GAVE_UP);
        break;
    case NET_LINK_REESTABLISHED:
    case NET_LINK_IDLE:
        break;
    }
}

void
Session_StepCycles(
    struct Session* s,
    uint64_t cycle)
{
    assert(s);
    s->cycle = cycle;
    (void)RS_SessionInfo_StepRebootTimer(&s->records.info);
    if( Session_IsInGame(s) )
        keep_alive(s, false);
    if( s->tick_open && cycle - s->tick_opened >= TICK_OPEN_MAX_CYCLES )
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
    if( s->logout_wait > 0 )
        s->logout_wait--;
}
