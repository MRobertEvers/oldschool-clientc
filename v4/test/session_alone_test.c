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
#include "net/torirs_control.h"
#include "session/session.h"
#include "session/session_key.h"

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

/* ---- a session of an earlier run of the client ---- */

static void
start_session_anew(void)
{
    struct SessionServer const server = {
        .rev = &g_table,
        .host = "nowhere",
        .pack = "",
        .key_exponent = "1",
        .key_modulus = F32 F32 F32 F32,
    };

    Session_Free(g_session);
    g_session = Session_New(&server);
}

static void
test_key_text(void)
{
    static struct SessionKey const keys[] = {
        { .seed = { INT32_MIN, INT32_MAX, -1, 0 }, .player = { 65535, 2, true } },
        { .seed = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN },
         .older_seed = { INT32_MIN, INT32_MIN, INT32_MIN, INT32_MIN + 7 },
         .has_older_seed = true,
         .player = { INT32_MAX, INT32_MAX, false } },
    };
    static char const* const junk[] = {
        "",
        "secret7",
        "1,2,3,4,5", /* v3's */
        "1,2,3,4,5,6,x",
        "1,2,3,4,5,0,1,8",
        "1,2,3,4,5,0,1,8,9,10,11,12",
        "1,2,3,4,5,0,1 ",
        "1,2,3,4,5,0,1,",
        "1,2,3,4,-1,0,1", /* nobody's slot */
        "1,2,3,4,5,0,2",
    };
    char text[SESSION_KEY_TEXT_SIZE];
    struct SessionKey read;

    for( int i = 0; i < 2; i++ )
    {
        SessionKey_WriteText(&keys[i], text);
        CHECK(SessionKey_ReadText(text, &read));
        CHECK(memcmp(read.seed, keys[i].seed, sizeof(read.seed)) == 0);
        CHECK(read.has_older_seed == keys[i].has_older_seed);
        CHECK(memcmp(read.older_seed, keys[i].older_seed, sizeof(read.older_seed)) == 0);
        CHECK(read.player.slot == keys[i].player.slot);
        CHECK(read.player.staff_mod_level == keys[i].player.staff_mod_level);
        CHECK(read.player.member == keys[i].player.member);
    }
    for( int i = 0; i < (int)(sizeof(junk) / sizeof(junk[0])); i++ )
        CHECK(!SessionKey_ReadText(junk[i], &read));
    OK("the key as text, and what is none");
}

/* The key that the first run left is shown by the second, which has no password. */
static void
ask_for_earlier_session(
    struct SessionKey const* key,
    int seed[4])
{
    uint8_t const* const request = g_heard.bytes;

    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    CHECK(!Session_IsNewLogin(g_session));
    ask_for_login(seed);
    CHECK(request[0] == 18);
    CHECK((uint32_t)read_int(request + 7) == TORIRS_CONTROL_LOGIN_SUBVERSION_FRESH);
    for( int i = 0; i < 4; i++ )
        CHECK(read_int(request + HIDDEN_AT + 25 + i * 4) == key->seed[i]);
}

static void
test_resumed_from_key(int seed[4])
{
    uint8_t again[3 + 4608] = { 15, 4608 >> 8, 4608 & 255 };
    struct SessionKey first;
    struct SessionKey second;

    CHECK(Session_FindKey(g_session, &first));
    for( int i = 0; i < 4; i++ )
        CHECK(first.seed[i] == seed[i]);
    first.player.staff_mod_level = 2;
    start_session_anew();
    Session_ResumeFromKey(g_session, "somebody", &first);
    CHECK(Session_IsReconnecting(g_session));
    dial_in_vain(); /* the server is not there yet: that refuses nothing */
    ask_for_earlier_session(&first, seed);
    enter_game(again, (int)sizeof(again), seed);
    CHECK(step(1) == SESSION_NOTHING);
    CHECK(!Session_IsReconnecting(g_session));
    CHECK(Session_Player(g_session).slot == PLAYER_SLOT);
    CHECK(Session_Player(g_session).staff_mod_level == 2);
    CHECK(strcmp(Session_GetUser(g_session), "somebody") == 0);
    CHECK(Session_FindKey(g_session, &second));
    CHECK(memcmp(first.seed, second.seed, sizeof(first.seed)) != 0);
    OK("an earlier run's session goes on by its key; the server is told that this client has "
       "nothing of it; and the key is another one now");

    /* From here on it has something of the session. */
    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    CHECK(step(3) == SESSION_CONNECTION_LOST);
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    Session_Reconnect(g_session);
    ask_for_login(seed);
    CHECK(g_heard.bytes[0] == 18);
    CHECK((uint32_t)read_int(g_heard.bytes + 7) == TORIRS_CONTROL_LOGIN_SUBVERSION);
    /* Refused: nobody has a password for a login of its own. */
    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
    CHECK(Session_TakeEvent(g_session) == SESSION_RECONNECT_REFUSED);
    CHECK(!Session_IsReconnecting(g_session));
    CHECK(step(1000) == SESSION_NOTHING);
    listen();
    CHECK(g_heard.dialled == 0);
    OK("its link is lost and the server refuses: it ends, and nobody logs in without a password");
}

/* A page that was loaded again while it asked for the session: whether the server has heard that,
 * and so has the new seed, nobody told it. */
static void
test_loaded_again_while_asking(int seed[4])
{
    uint8_t again[3 + 4608] = { 15, 4608 >> 8, 4608 & 255 };
    struct SessionKey const first = {
        .seed = { 1, 2, 3, 4 },
          .player = { PLAYER_SLOT, 2, true }
    };
    struct SessionKey asked;
    struct SessionKey older;

    start_session_anew();
    Session_ResumeFromKey(g_session, "somebody", &first);
    CHECK(step(1000) == SESSION_RECONNECT_NOW);
    CHECK(!Session_FindKey(g_session, &asked));
    Session_Reconnect(g_session);
    CHECK(!Session_FindKey(g_session, &asked)); /* nothing was said yet */
    ask_for_login(seed);
    CHECK(Session_FindKey(g_session, &asked));
    CHECK(asked.has_older_seed);
    CHECK(asked.player.slot == PLAYER_SLOT);
    CHECK(asked.player.staff_mod_level == 2);
    for( int i = 0; i < 4; i++ )
        CHECK(asked.seed[i] == seed[i] && asked.older_seed[i] == first.seed[i]);

    start_session_anew(); /* it had not heard it */
    Session_ResumeFromKey(g_session, "somebody", &asked);
    ask_for_earlier_session(&asked, seed);
    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
    CHECK(Session_TakeEvent(g_session) == SESSION_NOTHING);
    older = asked;
    memcpy(older.seed, asked.older_seed, sizeof(older.seed));
    memcpy(older.older_seed, asked.seed, sizeof(older.older_seed));
    ask_for_earlier_session(&older, seed);
    enter_game(again, (int)sizeof(again), seed);
    CHECK(Session_FindKey(g_session, &asked));
    CHECK(!asked.has_older_seed);
    OK("loaded again while it asked: the new seed is shown, and if the server does not know it, "
       "the "
       "one before");

    /* It was still busy with that request, and has the new seed a moment later; or it knows
     * neither. */
    older.has_older_seed = true;
    for( int knows = 0; knows < 2; knows++ )
    {
        struct SessionKey shown = older;

        start_session_anew();
        Session_ResumeFromKey(g_session, "somebody", &older);
        for( int i = 0; i < 3; i++ )
        {
            CHECK(Session_TakeEvent(g_session) == SESSION_NOTHING);
            memcpy(shown.seed, i == 1 ? older.older_seed : older.seed, sizeof(shown.seed));
            ask_for_earlier_session(&shown, seed);
            if( i == 2 && knows )
                break;
            tell_link(TORIRS_NET_STATUS_DISCONNECTED);
            Session_FailLogin(g_session, SESSION_REPLY_NO_CONNECTION);
        }
        if( knows )
            enter_game(again, (int)sizeof(again), seed);
        else
            CHECK(Session_TakeEvent(g_session) == SESSION_RECONNECT_REFUSED);
    }
    OK("then the new one once more, for the server may have been busy; and if it knows neither, it "
       "ends");
}

/* What it says of its seed: the request's serverVersion. */
static int
read_seed_mark(void)
{
    return read_int(g_heard.bytes + 11);
}

static void
state_seed(
    void* user,
    int32_t* seed)
{
    seed[0] = 11;
    seed[1] = 22;
}

static void
test_random_words(void)
{
    static uint32_t const words[8] = { 1, 2, 3, 4, 5, 6, 7, 0xffffffffu };
    struct Isaac* const expected = isaac_new((int*)words, 8);
    struct SessionKey key;
    int seed[4];

    start_session_anew();
    log_in(seed);
    CHECK(read_seed_mark() == 0);
    test_logout();

    start_session_anew();
    Session_SetRandom(g_session, words);
    for( int login = 0; login < 3; login++ )
    {
        log_in(seed);
        CHECK(read_seed_mark() == TORIRS_CONTROL_LOGIN_SYSTEM_SEED);
        for( int i = 0; i < 4; i++ )
            CHECK(seed[i] == isaac_next(expected));
        if( login < 2 )
            test_logout();
    }
    CHECK(Session_FindKey(g_session, &key));

    start_session_anew(); /* a session that is taken up again has a new seed too */
    Session_SetRandom(g_session, words);
    Session_ResumeFromKey(g_session, "somebody", &key);
    ask_for_earlier_session(&key, seed);
    CHECK(read_seed_mark() == TORIRS_CONTROL_LOGIN_SYSTEM_SEED);

    start_session_anew(); /* who states a seed does not say that it is the system's */
    Session_SetRandom(g_session, words);
    ToriRS_Network_SetSeedFn(Session_Network(g_session), state_seed, NULL);
    log_in(seed);
    CHECK(read_seed_mark() == 0);
    CHECK(seed[0] == 11);
    CHECK(seed[1] == 22);
    isaac_free(expected);
    OK("all four words of a seed are made of the system's, and the request says so");
}

static void
test_refused_key(int seed[4])
{
    struct SessionKey const key = {
        .seed = { 1, 2, 3, 4 },
          .player = { PLAYER_SLOT, 0, false }
    };

    start_session_anew();
    Session_ResumeFromKey(g_session, "somebody", &key);
    ask_for_earlier_session(&key, seed);
    Session_FailLogin(g_session, 14);
    CHECK(Session_TakeEvent(g_session) == SESSION_RECONNECT_REFUSED);
    CHECK(Session_LoginReply(g_session) == 14);
    CHECK(step(1000) == SESSION_NOTHING);
    listen();
    CHECK(g_heard.dialled == 0);

    log_in(seed); /* CHECKs that it is a new one, with the password */
    CHECK((uint32_t)read_int(g_heard.bytes + 7) == TORIRS_CONTROL_LOGIN_SUBVERSION);
    test_logout();
    OK("a key that the server refuses: told once, not dialled again, and a login goes after it");

    start_session_anew();
    Session_ResumeFromKey(g_session, "somebody", &key);
    for( int i = 0; i < 5; i++ )
        dial_in_vain();
    CHECK(step(1000) == SESSION_RECONNECT_FAILED);
    CHECK(step(1000) == SESSION_NOTHING);
    OK("no server for it: five attempts, then it gives up");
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
    test_key_text();
    test_resumed_from_key(seed);
    test_refused_key(seed);
    test_loaded_again_while_asking(seed);
    test_random_words();
    Session_Free(g_session);
    isaac_free(g_to_client);
    isaac_free(g_from_client);
    printf("session_alone_test: PASS\n");
    return 0;
}
