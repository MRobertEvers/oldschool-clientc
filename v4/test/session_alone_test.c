/*
 * The Session by itself: no GameCore, no Task, no Revision, no socket. This test is the server at
 * the other end, and takes the login's steps as game/login_osrs.c does. It is linked with session/
 * alone and what that needs. The world's RSA key here changes nothing, so the server can read what
 * is said. With real recordings: session_test.c.
 */
#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "net/isaac.h"
#include "net/login/login_osrs_messages.h"
#include "net/net.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"
#include "session/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

enum
{
    CLIENT_VERSION = 4711, /* not the table's own */
    PLAYER_SLOT = 300,
    /* In a request: its kind and size, the header's 15 bytes, the size of what the key hides. */
    HIDDEN_AT = 3 + 15 + 2
};
#define F32 "ffffffffffffffffffffffffffffffff"

static struct GameProtoRevTable g_table;
static struct Session* g_session;
static uint64_t g_cycle;
static struct Isaac* g_to_client;
static struct Isaac* g_from_client;

/* What the client has sent since the last look. */
static struct
{
    int dialled;
    int closed;
    int count;
    uint8_t bytes[8192];
} g_heard;

static void
listen(void)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    memset(&g_heard, 0, sizeof(g_heard));
    while( ToriRS_Network_PopOut(Session_Network(g_session), &header, payload) )
    {
        g_heard.dialled += header.type == TORIRS_NET_OUT_CONNECT;
        g_heard.closed += header.type == TORIRS_NET_OUT_DISCONNECT;
        if( header.type != TORIRS_NET_OUT_SEND_DATA )
            continue;
        CHECK(g_heard.count + header.length <= (int)sizeof(g_heard.bytes));
        memcpy(g_heard.bytes + g_heard.count, payload, header.length);
        g_heard.count += header.length;
    }
}

static void
give(
    uint8_t const* bytes,
    int count)
{
    Session_HandleNetCommand(g_session, TORIRS_CMD_NET_RECV, bytes, count);
}

static void
tell_link(int32_t status)
{
    Session_HandleNetCommand(g_session, TORIRS_CMD_NET_STATUS, &status, (int)sizeof(status));
}

static void
send_named(enum GameProtoPktName name)
{
    int const opcode = g_table.packetin_wire(name);
    uint8_t bytes[64] = { 0 };
    int count = 0;

    CHECK(opcode >= 0);
    CHECK(g_table.packetin_size(opcode) >= 0);
    CHECK(g_table.packetin_size(opcode) < 60);
    if( opcode >= 0x80 )
        bytes[count++] = (uint8_t)((opcode >> 8 | 0x80) + isaac_next(g_to_client));
    bytes[count++] = (uint8_t)(opcode + isaac_next(g_to_client));
    give(bytes, count + g_table.packetin_size(opcode));
}

/* The next packet's name; -1: there is none now. */
static int
take(void)
{
    struct RevPacket packet;
    int name;

    if( !Session_TakePacket(g_session, &packet) )
        return -1;
    name = packet.packet_type;
    if( name == PKT_NAME_LOGOUT )
        Session_HandleLogoutPacket(g_session, &packet);
    gameproto_free(&packet);
    return name;
}

/* Until something happens. */
static enum SessionEvent
step(int cycles)
{
    enum SessionEvent event = SESSION_NOTHING;

    while( event == SESSION_NOTHING && cycles-- > 0 )
    {
        Session_AdvanceToCycle(g_session, g_cycle++);
        event = Session_TakeEvent(g_session);
    }
    return event;
}

/* ---- the login ---- */

static uint8_t const k_session_id[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };

static int
read_int(uint8_t const* at)
{
    return (int)((uint32_t)at[0] << 24 | at[1] << 16 | at[2] << 8 | at[3]);
}

/* The hello, the session's id, the request. The new seed: what both ends' ciphers run on. */
static void
ask_for_login(int seed[4])
{
    struct LoginOsrsAnswer answer;
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];
    uint8_t const* const request = g_heard.bytes;
    int count;

    CHECK(Session_IsLoggingIn(g_session));
    Session_SendLoginBytes(g_session, bytes, login_osrs_write_hello(bytes));
    listen();
    CHECK(g_heard.dialled == 1);
    CHECK(g_heard.count == 1);
    tell_link(TORIRS_NET_STATUS_CONNECTED);
    give(k_session_id, 4);
    give(k_session_id + 4, 5);
    answer = login_osrs_read_session_id(Session_LoginBytes(g_session, &count), count);
    CHECK(count == 9);
    CHECK(answer.kind == LOGIN_OSRS_ANSWER_SESSION_ID);
    Session_DropLoginBytes(g_session, answer.used);
    Session_SendOsrsLoginRequest(g_session, answer.session_id);
    listen();
    CHECK(g_heard.count == 3 + (request[1] << 8 | request[2]));
    CHECK(read_int(request + 3) == CLIENT_VERSION);
    CHECK(request[HIDDEN_AT] == 1);
    for( int i = 0; i < 4; i++ )
        seed[i] = read_int(request + HIDDEN_AT + 1 + i * 4);
    CHECK(memcmp(request + HIDDEN_AT + 17, k_session_id + 1, 8) == 0);
}

static void
start_ciphers(int const seed[4])
{
    int own[4];

    for( int i = 0; i < 4; i++ )
        own[i] = seed[i] + 50;
    isaac_seed(g_to_client, own, 4);
    memcpy(own, seed, sizeof(own));
    isaac_seed(g_from_client, own, 4);
}

static void
enter_game(
    uint8_t const* bytes,
    int bytes_count,
    int const seed[4])
{
    struct LoginOsrsAnswer answer;
    struct SessionAccepted accepted;
    int count;

    start_ciphers(seed);
    give(bytes, bytes_count);
    answer = login_osrs_read_answer(Session_LoginBytes(g_session, &count), count);
    CHECK(count == bytes_count);
    CHECK(!Session_IsInGame(g_session));
    accepted = (struct SessionAccepted){
        .bytes = answer.used,
        .resumed = answer.kind == LOGIN_OSRS_ANSWER_RECONNECT_OK,
        .player = { answer.local_index, answer.staff_mod_level, answer.member != 0 },
        .player_info = answer.player_info,
        .player_info_bytes = answer.player_info_len,
    };
    Session_EnterGame(g_session, &accepted);
    CHECK(Session_IsInGame(g_session));
    CHECK(!Session_IsLoggingIn(g_session));
    CHECK(Session_TakeEvent(g_session) == SESSION_LOGGED_IN);
    CHECK(Session_TakeEvent(g_session) == SESSION_NOTHING);
    CHECK(take() == PKT_NAME_UPDATE_PID); /* the network says the player's slot so */
    CHECK(take() == -1);
}

static void
log_in(int seed[4])
{
    struct SessionAccount const account = { "somebody", "secret7", false };
    uint8_t ok[2 + 34] = { 2, 37 };

    Session_Connect(g_session, &account);
    CHECK(Session_IsNewLogin(g_session));
    ask_for_login(seed);
    CHECK(g_heard.bytes[0] == 16);
    CHECK(strcmp((char const*)g_heard.bytes + HIDDEN_AT + 31, account.secret) == 0);
    ok[7] = 2;
    ok[9] = PLAYER_SLOT >> 8;
    ok[10] = PLAYER_SLOT & 255;
    ok[11] = 1;
    enter_game(ok, (int)sizeof(ok), seed);
}

/* ---- */

static void
test_refused(void)
{
    struct SessionAccount const account = { "somebody", "secret7", false };
    int seed[4];

    CHECK(Session_Player(g_session).slot == -1);
    Session_Connect(g_session, &account);
    ask_for_login(seed);
    Session_FailLogin(g_session, 3);
    CHECK(Session_TakeEvent(g_session) == SESSION_LOGIN_FAILED);
    CHECK(Session_LoginReply(g_session) == 3);
    CHECK(!Session_IsLoggingIn(g_session));
    Session_Connect(g_session, &account);
    Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
    CHECK(Session_TakeEvent(g_session) == SESSION_LOGIN_FAILED);
    CHECK(Session_LoginReply(g_session) == SESSION_REPLY_NO_CONNECTION);
    Session_Connect(g_session, &account);
    Session_AbortLogin(g_session);
    CHECK(step(1000) == SESSION_NOTHING);
    listen();
    OK("refused, no connection, given up: told once each but the last, and not dialled again");
}

static void
test_login(int seed[4])
{
    struct SessionClient const client = { .type = 7, .platform = 2, .low_memory = true };
    struct SessionPlayer player;

    Session_SetClient(g_session, &client);
    log_in(seed);
    CHECK(g_heard.bytes[15] == client.type);
    CHECK(g_heard.bytes[16] == client.platform);
    player = Session_Player(g_session);
    CHECK(player.slot == PLAYER_SLOT);
    CHECK(player.staff_mod_level == 2);
    CHECK(player.member);
    OK("a login: the request says the client's version, its type and the password; the answer who "
       "the player is");
}

static void
test_whole_ticks(void)
{
    send_named(PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS);
    CHECK(take() == PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS); /* no tick is open */
    send_named(PKT_NAME_VARP_SMALL);
    send_named(PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS);
    CHECK(step(10) == SESSION_NOTHING);
    CHECK(take() == -1);
    send_named(PKT_NAME_SERVER_TICK_END);
    CHECK(take() == PKT_NAME_VARP_SMALL);
    CHECK(take() == PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS);
    CHECK(take() == PKT_NAME_SERVER_TICK_END);
    CHECK(take() == -1);
    OK("a tick is handed over when its end is here");
}

/* The opcode of one that was sent, of a byte. */
static int
read_opcode(int at)
{
    return (uint8_t)(g_heard.bytes[at] - isaac_next(g_from_client));
}

static void
test_packets_out(void)
{
    int const close = g_table.packetout_code(PKTOUT_NAME_CLOSE_MODAL);
    int const alive = g_table.packetout_code(PKTOUT_NAME_NO_TIMEOUT);

    listen(); /* the ten cycles' */
    CHECK(g_heard.count == 0);
    CHECK(close >= 0);
    CHECK(close < 0x80);
    CHECK(alive >= 0);
    CHECK(alive < 0x80);
    SESSION_SEND(g_session, net_out_close_modal(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    listen();
    CHECK(g_heard.count == 1);
    CHECK(read_opcode(0) == close);
    CHECK(step(51) == SESSION_NOTHING);
    listen();
    CHECK(g_heard.count == 1);
    CHECK(read_opcode(0) == alive);
    OK("a packet out, by the cipher; and after a second of silence that it is still there");
}

static void
test_lost_link(int seed[4])
{
    int const old[4] = { seed[0], seed[1], seed[2], seed[3] };
    uint8_t again[3 + 4608] = { 15, 4608 >> 8, 4608 & 255 };
    uint8_t const* const shown = g_heard.bytes + HIDDEN_AT + 25;

    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    CHECK(step(3) == SESSION_CONNECTION_LOST);
    CHECK(Session_IsReconnecting(g_session));
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    CHECK(!Session_IsNewLogin(g_session));
    ask_for_login(seed);
    CHECK(g_heard.bytes[0] == 18);
    for( int i = 0; i < 4; i++ )
        CHECK(read_int(shown + i * 4) == old[i]);
    CHECK(memcmp(old, seed, sizeof(old)) != 0);
    enter_game(again, (int)sizeof(again), seed);
    CHECK(step(1) == SESSION_NOTHING);
    CHECK(!Session_IsReconnecting(g_session));
    CHECK(Session_Player(g_session).slot == PLAYER_SLOT);
    CHECK(Session_Player(g_session).staff_mod_level == 2);
    OK("a lost link: the old seed in place of the password, and the player is who he was");
}

/* The next attempt, and that it fails before the server answers. */
static void
dial_in_vain(void)
{
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    listen();
    tell_link(TORIRS_NET_STATUS_FAILED);
    Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
}

static void
test_unreachable(int seed[4])
{
    int const old[4] = { seed[0], seed[1], seed[2], seed[3] };
    uint8_t const* const shown = g_heard.bytes + HIDDEN_AT + 25;
    uint8_t ok[2 + 34] = { 2, 37 };

    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    CHECK(step(3) == SESSION_CONNECTION_LOST);
    dial_in_vain();
    dial_in_vain();
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    CHECK(!Session_IsNewLogin(g_session));
    ask_for_login(seed);
    CHECK(g_heard.bytes[0] == 18);
    for( int i = 0; i < 4; i++ )
        CHECK(read_int(shown + i * 4) == old[i]);
    OK("a server that was not reached twice: the key of the lost session is still shown");

    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    CHECK(Session_IsNewLogin(g_session));
    ask_for_login(seed);
    CHECK(g_heard.bytes[0] == 16);
    ok[9] = PLAYER_SLOT >> 8;
    ok[10] = PLAYER_SLOT & 255;
    enter_game(ok, (int)sizeof(ok), seed);
    CHECK(step(1) == SESSION_NOTHING);
    CHECK(!Session_IsReconnecting(g_session));
    OK("a server that saw it and closed the link: a new login");
}

static void
test_logout(void)
{
    uint8_t const sent[1] = { 0 };

    Session_Logout(g_session);
    send_named(PKT_NAME_LOGOUT);
    CHECK(take() == PKT_NAME_LOGOUT);
    CHECK(Session_TakeEvent(g_session) == SESSION_LOGGED_OUT);
    CHECK(!Session_IsInGame(g_session));
    listen();
    CHECK(g_heard.closed == 1);
    SESSION_SEND(g_session, net_out_close_modal(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    Session_SendLoginBytes(g_session, sent, 1);
    CHECK(step(1000) == SESSION_NOTHING);
    listen();
    CHECK(g_heard.count == 0);
    CHECK(g_heard.dialled == 0);
    OK("a logout: the link is closed, and nothing is sent any more");
}

int
main(void)
{
    struct SessionServer const server = {
        .rev = &g_table,
        .host = "nowhere",
        .pack = "",
        .key_exponent = "1",
        .key_modulus = F32 F32 F32 F32,
    };
    int seed[4];

    ToriMem_Init();
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_table = *GameProtoRev_OSRS239();
    g_table.client_version = CLIENT_VERSION;
    g_to_client = isaac_new(NULL, 0);
    g_from_client = isaac_new(NULL, 0);
    g_session = Session_New(&server);
    test_refused();
    test_login(seed);
    test_whole_ticks();
    test_packets_out();
    test_lost_link(seed);
    test_unreachable(seed);
    test_logout();
    log_in(seed);
    OK("and the next login goes");
    Session_Free(g_session);
    isaac_free(g_to_client);
    isaac_free(g_from_client);
    printf("session_alone_test: PASS\n");
    return 0;
}
