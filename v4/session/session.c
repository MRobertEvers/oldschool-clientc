#include "session/session.h"

#include "cmd/cmdbus.h"
#include "game/rs_server_tick.h"
#include "mem/torirs_mem.h"
#include "net/login/login_osrs_block.h"
#include "net/net.h"
#include "net/net_link_watch.h"
#include "net/net_out.h"
#include "net/proto/proto_adapt.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"
#include "net/session_end.h"
#include "telemetry/telemetry.h"

#include <assert.h>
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

    /* Not told yet. If both, it was logged in first: a login needs the platform, and so a frame. */
    bool logged_in;
    enum SessionEvent lost;

    bool is_new; /* the one that was dialled last asked for no old session */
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

static void
forget_records(struct Session* s)
{
    RS_SessionInfo_Reset(&s->records.info);
    s->records.pid = -1;
}

struct Session*
Session_New(struct SessionServer const* server)
{
    struct Session* const s = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*s));

    assert(s);
    assert(server->rev);
    if( server->client_version > 0 )
        GameProtoRev_SetClientVersion(server->rev, server->client_version);
    ToriRS_Network_Init(&s->net, server->rev, server->key_exponent, server->key_modulus);
    assert(s->net.rsa_ready);
    /* The network takes an empty host for "never logged in". */
    if( server->host[0] && server->port > 0 )
        snprintf(s->host, sizeof(s->host), "%s:%d", server->host, server->port);
    else
        snprintf(s->host, sizeof(s->host), "%s", server->host[0] ? server->host : "replay");
    ToriRS_Network_Enable(&s->net);
    /* Asked of the table, not learned from the first end: the login's tick is a tick too. */
    Session_SetRevision(s, s->net.rev, 0, "");
    NetLinkWatch_Reset(&s->link);
    forget_records(s);
    return s;
}

void
Session_SetRevision(
    struct Session* s,
    struct GameProtoRevTable const* rev,
    int client_version,
    char const* pack)
{
    assert(s);
    assert(rev);
    assert(pack);
    assert(s->net.state == TORIRS_NET_DISCONNECTED);
    if( client_version > 0 && rev != s->net.rev )
        GameProtoRev_SetClientVersion(rev, client_version);
    s->net.rev = rev;
    s->ticks_have_ends = rev->packetin_wire(PKT_NAME_SERVER_TICK_END) >= 0;
    ToriRS_Network_SetPackRevconfig(&s->net, pack[0] ? pack : OSRS_LOGIN_PACK_NONE);
}

void
Session_Free(struct Session* s)
{
    if( !s )
        return;
    ToriRS_Network_Free(&s->net);
    ProtoAdapt_FreePools();
    ToriMem_Free(ToriMem_Net(), s);
}

struct ToriRS_Network*
Session_Network(struct Session* s)
{
    assert(s);
    return &s->net;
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

/* ---- the login and the end of a session ---- */

static void
begin_session(
    struct Session* s,
    char const* user)
{
    assert(s);
    assert(user);
    assert(user[0]);
    assert(s->net.state == TORIRS_NET_DISCONNECTED);
    TORI_TELEM_LINE(DEBUG_TRACE, "session: log in to %s\n", s->host);
    NetLinkWatch_Reset(&s->link);
    s->is_new = true;
}

void
Session_Login(
    struct Session* s,
    char const* user,
    char const* password)
{
    assert(password);
    begin_session(s, user);
    ToriRS_Network_ConnectLogin(&s->net, s->host, user, password);
}

void
Session_LoginWithToken(
    struct Session* s,
    char const* user,
    char const* token)
{
    assert(token);
    begin_session(s, user);
    ToriRS_Network_ConnectLoginToken(&s->net, s->host, user, token);
}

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
    enum ToriRS_NetState was;

    assert(s);
    assert(
        type == TORIRS_CMD_NET_CONNECT || type == TORIRS_CMD_NET_RECV ||
        type == TORIRS_CMD_NET_STATUS);
    if( bytes > 0 )
        assert(payload);
    was = s->net.state;
    ToriRS_Network_HandleCmd(&s->net, (uint32_t)type, payload, bytes);
    if( type == TORIRS_CMD_NET_RECV && Session_IsInGame(s) )
        s->heard = true;
    if( s->net.game_stream_serial != s->game_streams )
    {
        s->game_streams = s->net.game_stream_serial;
        s->logged_in = true;
    }
    else if(
        was == TORIRS_NET_LOGIN && s->net.state == TORIRS_NET_DISCONNECTED &&
        !Session_Reconnecting(s) )
        s->lost = SESSION_LOST_REFUSED;
    see_new_packets(s);
    /* The link closed inside a tick: what came of it counts, as in the real client, and no more
     * comes. */
    if( !Session_IsInGame(s) )
        close_tick(s);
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
        .logging_in = s->net.state == TORIRS_NET_LOGIN,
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
        s->is_new = !s->net.has_prev_seed || s->net.rev->reconnect_kind != NET_RECONNECT_SEED;
        if( !ToriRS_Network_Reconnect(&s->net) )
            end_session(s, SESSION_LOST_GAVE_UP);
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
