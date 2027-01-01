/*
 * The login (game/login_osrs.c) against a made-up server, one step at a time: `make -C v4
 * test-login`. Every answer that there is, a link that closes in every state, a player who gives up
 * in every state, and the proof of work, which a server of ours never asks for. The two older
 * logins: login_older_test.c.
 */
#include "bootmanifest/bootmanifest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "game/rs_login_replies.h"
#include "mem/torirs_mem_libs.h"
#include "net/login/login_osrs_block.h"
#include "net/rev/gameproto_revisions.h"
#include "platform/platform_x_io.h"
#include "recorded_server.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "title/title.h"
#include "title_input.h"
#include "toridraw.h"
#include <CommonCrypto/CommonDigest.h>

#include <time.h>

#define NAME "somebody"
#define PASSWORD "secret7"
#define NEVER_BITS 255 /* no search ends */

static struct PlatformX_IO* g_px;
/* The clock counts this thread's own work, so that other programs do not make a frame late; and so
 * many times over, as on a slower machine. 0: a common clock. */
static int g_slower;

static uint64_t
now_us(void* user)
{
    return g_slower ? clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) / 1000u * (uint64_t)g_slower
                    : clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

/* ---- the server's side ---- */

/* What the client has sent since the last time. */
struct Heard
{
    int dialled;
    int closed;
    int messages; /* `bytes` is the last one */
    int count;    /* of `bytes` */
    uint8_t bytes[TORIRS_CMD_MAX_PAYLOAD];
};

static struct Heard g_heard;

static void
listen_to(struct Server* server)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    g_heard.dialled = g_heard.closed = g_heard.messages = g_heard.count = 0;
    while( ToriRS_Network_PopOut(GameCore_GetNetwork(server->core), &header, payload) )
    {
        g_heard.dialled += header.type == TORIRS_NET_OUT_CONNECT;
        g_heard.closed += header.type == TORIRS_NET_OUT_DISCONNECT;
        if( header.type != TORIRS_NET_OUT_SEND_DATA )
            continue;
        g_heard.messages++;
        g_heard.count = header.length;
        memcpy(g_heard.bytes, payload, header.length);
    }
}

/* In records of `piece` bytes, a frame after each. */
static void
answer_in(
    struct Server* server,
    void const* bytes,
    int count,
    int piece)
{
    send_bytes(server, bytes, count);
    while( server_waiting(server) > 0 )
    {
        server_give(server, piece);
        frames(server->core, 1);
    }
}

static void
answer(
    struct Server* server,
    void const* bytes,
    int count)
{
    answer_in(server, bytes, count, 1 << 20);
}

static uint8_t const k_session_id[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };

static int
ok_answer(uint8_t* out)
{
    memset(out, 0, 2 + 34);
    out[0] = 2;
    out[1] = 37;
    out[7] = 2; /* a moderator */
    out[9] = (uint8_t)(g_rec.local_player_index >> 8);
    out[10] = (uint8_t)g_rec.local_player_index;
    out[11] = 1; /* a member */
    return 2 + 34;
}

static int
challenge(
    uint8_t* out,
    int type,
    int bits,
    char const* salt,
    int salt_len)
{
    int const length = 3 + salt_len + 1;

    out[0] = 69;
    out[1] = (uint8_t)(length >> 8);
    out[2] = (uint8_t)length;
    out[3] = (uint8_t)type;
    out[4] = 1;
    out[5] = (uint8_t)bits;
    memcpy(out + 6, salt, (size_t)salt_len);
    out[6 + salt_len] = 0;
    return 3 + length;
}

/* The rule, said again and by another SHA-256: the hash of the whole string has so many zeros. */
static bool
solves(
    uint8_t const* sent,
    int bits,
    char const* salt,
    int salt_len)
{
    static char whole[16384];
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    unsigned long long number = 0;
    int length;

    for( int i = 0; i < 8; i++ )
        number = number << 8 | sent[3 + i];
    length = snprintf(whole, sizeof(whole), "1%x%.*s%llx", bits, salt_len, salt, number);
    CC_SHA256(whole, (CC_LONG)length, hash);
    for( int i = 0; i < bits; i++ )
        if( hash[i / 8] >> (7 - i % 8) & 1 )
            return false;
    return sent[0] == 19 && sent[1] == 0 && sent[2] == 8;
}

/* ---- how far a login is ---- */

enum Stage
{
    DIALLED, /* the hello is sent with it */
    LINK_UP,
    HALF_A_SESSION, /* of the answer to it */
    REQUEST_SENT,
    HALF_AN_ANSWER,
    SEARCHING,
    WORK_SENT,
    STAGES
};

static char const* const k_stages[STAGES] = {
    "dialled",        "the link is up", "half of the session's id", "the request is sent",
    "half an answer", "searching",      "the work is sent",
};

static void
bring_to(
    struct Server* server,
    enum Stage stage)
{
    struct GameCore* const core = server->core;
    uint8_t bytes[600];

    GameCore_LogIn(core, NAME, PASSWORD);
    frames(core, 1);
    CHECK(GameCore_IsLoggingIn(core));
    listen_to(server);
    CHECK(g_heard.dialled == 1);
    CHECK(g_heard.count == 1); /* the hello: the link keeps it until it is up */
    CHECK(g_heard.bytes[0] == 14);
    if( stage == DIALLED )
        return;
    link_status(server, TORIRS_NET_STATUS_CONNECTED);
    frames(core, 1);
    if( stage == LINK_UP )
        return;
    answer(server, k_session_id, 4);
    if( stage == HALF_A_SESSION )
        return;
    answer(server, k_session_id + 4, 5);
    frames(core, 1);
    listen_to(server);
    CHECK(g_heard.messages == 1);
    CHECK(g_heard.bytes[0] == 16);
    CHECK(g_heard.count == 3 + (g_heard.bytes[1] << 8 | g_heard.bytes[2]));
    start_ciphers(server);
    if( stage == REQUEST_SENT )
        return;
    if( stage == HALF_AN_ANSWER )
    {
        (void)ok_answer(bytes);
        answer(server, bytes, 20);
        return;
    }
    answer(server, bytes, challenge(bytes, 0, stage == SEARCHING ? NEVER_BITS : 4, "salt", 4));
    frames(core, 2);
    listen_to(server);
    CHECK(g_heard.count == (stage == SEARCHING ? 0 : 11));
}

/* The title says it, and another login can begin. */
static void
check_failed(
    struct GameCore* core,
    int reply)
{
    struct RS_LoginReply const* const words = RS_LoginReplies_Get(&core->revision->texts, reply);
    char number[32];

    frames(core, 2);
    CHECK(!GameCore_IsLoggingIn(core));
    CHECK(GameCore_GetNetwork(core)->state == TORIRS_NET_DISCONNECTED);
    CHECK(Session_LoginReply(core->session) == reply);
    CHECK(Title_IsOpen(&core->title));
    if( !words )
    {
        snprintf(number, sizeof(number), "refused: %d.", reply);
        CHECK(shows(core, number));
        return;
    }
    for( int i = 0; i < 3; i++ )
        CHECK(!words->line[i][0] || shows(core, words->line[i]));
}

/* A slow machine does what is behind a login in more than one frame. */
static void
wait_for_tick(
    struct Server* server,
    int tick)
{
    for( int i = 0; i < 500 && server->core->server_tick_count < tick; i++ )
        frames(server->core, 1);
    CHECK(server->core->server_tick_count == tick);
}

static void
check_in_game(struct Server* server)
{
    struct GameCore* const core = server->core;
    struct SessionPlayer const player = Session_Player(core->session);

    CHECK(!GameCore_IsLoggingIn(core));
    CHECK(Session_IsInGame(core->session));
    CHECK(player.slot == g_rec.local_player_index);
    CHECK(player.staff_mod_level == 2);
    CHECK(player.member);
    frames(core, 2);
    CHECK(!Title_IsOpen(&core->title));
}

static void
log_out(struct Server* server)
{
    send_named(server, PKT_NAME_LOGOUT, 0, 0);
    server_give(server, 1 << 20);
    for( int i = 0; i < 500 && Session_IsInGame(server->core->session); i++ )
        frames(server->core, 1);
    wait_for_title(server->core);
    listen_to(server);
}

/* ---- */

static void
test_accepted(struct Server* server)
{
    uint8_t ok[64];
    int const count = ok_answer(ok);
    int ticks;

    /* A tick of the game directly behind it, in the same read. */
    bring_to(server, REQUEST_SENT);
    ticks = server->core->server_tick_count;
    send_bytes(server, ok, count);
    send_tick(server, 0);
    server_give(server, 1 << 20);
    frames(server->core, 3);
    check_in_game(server);
    wait_for_tick(server, ticks + 1);
    log_out(server);
    OK("OK, and a whole tick behind it in the same read: it is done");

    GameCore_LogIn(server->core, NAME, PASSWORD);
    frames(server->core, 1);
    link_status(server, TORIRS_NET_STATUS_CONNECTED);
    frames(server->core, 1);
    answer_in(server, k_session_id, 9, 1);
    frames(server->core, 1);
    start_ciphers(server);
    ticks = server->core->server_tick_count;
    send_bytes(server, ok, count);
    send_tick(server, 0);
    answer_in(server, NULL, 0, 1);
    check_in_game(server);
    wait_for_tick(server, ticks + 1);
    log_out(server);
    OK("the same, in single bytes");
}

static void
test_refused(struct Server* server)
{
    int said = 0;

    for( int code = 0; code < 256; code++ )
    {
        uint8_t const byte = (uint8_t)code;

        if( code == 2 || code == 15 || code == 69 )
            continue;
        bring_to(server, code % 2 ? REQUEST_SENT : WORK_SENT);
        answer(server, &byte, 1);
        check_failed(server->core, code);
        listen_to(server);
        CHECK(g_heard.closed == 1);
        said++;
    }
    OK("refused with each of the %d codes: the title says the revision's words for it", said);

    bring_to(server, LINK_UP);
    answer(server, (uint8_t const[9]){ 7 }, 9);
    check_failed(server->core, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
    OK("no session for the hello");

    /* The answer and the close in one frame: the answer counts. */
    bring_to(server, REQUEST_SENT);
    send_bytes(server, (uint8_t const[1]){ 3 }, 1);
    server_give(server, 1);
    link_status(server, TORIRS_NET_STATUS_DISCONNECTED);
    check_failed(server->core, 3);
    OK("refused and hung up in the same breath: the reason is said");
    listen_to(server);
}

static void
make_salt(
    char* salt,
    int length)
{
    for( int i = 0; i < length; i++ )
        salt[i] = "0123456789abcdef"[rand() & 15];
}

static void
solve(
    struct Server* server,
    int bits,
    int salt_len)
{
    static char salt[8300];
    static uint8_t bytes[8400];

    make_salt(salt, salt_len);
    answer(server, bytes, challenge(bytes, 0, bits, salt, salt_len));
    for( int i = 0; i < 400; i++ )
    {
        listen_to(server);
        if( g_heard.count > 0 )
            break;
        frames(server->core, 1);
    }
    CHECK(g_heard.count == 11);
    CHECK(solves(g_heard.bytes, bits, salt, salt_len));
}

static void
test_proof_of_work(struct Server* server)
{
    /* OldSchool's are 1,004 and 1,005 characters. */
    static int const lengths[] = { 0, 4, 53, 61, 62, 64, 255, 256, 495, 1004, 1005, 8180 };
    uint8_t ok[64];

    for( int i = 0; i < (int)(sizeof(lengths) / sizeof(lengths[0])); i++ )
    {
        bring_to(server, REQUEST_SENT);
        solve(server, 11, lengths[i]);
        if( i % 2 )
            solve(server, 9, 1004);
        answer(server, ok, ok_answer(ok));
        frames(server->core, 2);
        check_in_game(server);
        log_out(server);
    }
    OK("a proof of work, and two, with salts of 0 to 8,180 characters: right by a second "
       "reckoning");
}

static void
test_no_solution(struct Server* server)
{
    static char salt[9000];
    static uint8_t bytes[9100];

    bring_to(server, REQUEST_SENT);
    answer(server, bytes, challenge(bytes, 1, 4, "salt", 4));
    check_failed(server->core, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
    OK("a kind of work that nobody knows");
    listen_to(server);

    make_salt(salt, 8190);
    bring_to(server, REQUEST_SENT);
    answer(server, bytes, challenge(bytes, 0, 4, salt, 8190));
    check_failed(server->core, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
    OK("a salt that is too long: refused, not cut");
    listen_to(server);

    bring_to(server, SEARCHING);
    for( int i = 0; i < 30000 && GameCore_IsLoggingIn(server->core); i++ )
        frames(server->core, 1);
    check_failed(server->core, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
    OK("a difficulty that nothing meets: ten million tries, and it says so");
    listen_to(server);
}

static void
test_closed_everywhere(struct Server* server)
{
    for( int stage = 0; stage < STAGES; stage++ )
        for( int failed = 0; failed < 2; failed++ )
        {
            bring_to(server, stage);
            link_status(server, failed ? TORIRS_NET_STATUS_FAILED : TORIRS_NET_STATUS_DISCONNECTED);
            check_failed(server->core, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
            listen_to(server);
            CHECK(g_heard.count == 0);
        }
    OK("the link closes in each of %d states: no connection, it says, and the next login goes",
       STAGES);
}

static void
test_given_up_everywhere(struct Server* server)
{
    struct GameCore* const core = server->core;
    int const tasks = GameCoreScheduler_CountTasks(core->scheduler);

    for( int stage = 0; stage < STAGES; stage++ )
    {
        GameCore_GetNetwork(core)->login_reply = 0;
        bring_to(server, stage);
        CHECK(GameCoreScheduler_CountTasks(core->scheduler) == tasks + 1);
        press(core, TORIRS_OSRSKEY_ESCAPE);
        CHECK(!GameCore_IsLoggingIn(core));
        CHECK(GameCoreScheduler_CountTasks(core->scheduler) == tasks);
        listen_to(server);
        CHECK(g_heard.closed == 1);
        CHECK(g_heard.count == 0);
        /* As the platform answers to that, and what was on its way. */
        server_give(server, 100);
        link_status(server, TORIRS_NET_STATUS_DISCONNECTED);
        frames(core, 3);
        CHECK(GameCore_GetNetwork(core)->state == TORIRS_NET_DISCONNECTED);
        CHECK(Session_LoginReply(core->session) == TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
        CHECK(!shows(core, "rror connecting"));
        CHECK(Title_IsOpen(&core->title));
    }
    OK("Escape in each of them: hung up, nothing is said, no Task is left");
}

static void
test_taken_up_again(struct Server* server)
{
    struct GameCore* const core = server->core;
    static uint8_t bytes[3 + 4608];
    uint8_t ok[64];

    bring_to(server, REQUEST_SENT);
    answer(server, ok, ok_answer(ok));
    frames(core, 2);
    check_in_game(server);
    send_named(server, PKT_NAME_SERVER_TICK_END, 0, 0);
    server_give(server, 100);
    frames(core, 1);
    listen_to(server);
    link_status(server, TORIRS_NET_STATUS_DISCONNECTED);
    for( int i = 0; i < 10 && !GameCore_IsLoggingIn(core); i++ )
        frames(core, 1);
    listen_to(server);
    CHECK(g_heard.dialled == 1);
    link_status(server, TORIRS_NET_STATUS_CONNECTED);
    frames(core, 1);
    answer(server, k_session_id, 9);
    frames(core, 1);
    listen_to(server);
    CHECK(g_heard.bytes[0] == 18);
    start_ciphers(server);
    bytes[0] = 15;
    bytes[1] = 4608 >> 8;
    bytes[2] = 4608 & 255;
    send_bytes(server, bytes, (int)sizeof(bytes));
    send_named(server, PKT_NAME_SERVER_TICK_END, 0, 0);
    server_give(server, 1 << 20);
    frames(core, 2);
    CHECK(Session_IsInGame(core->session));
    CHECK(!Session_IsNewLogin(core->session));
    CHECK(!Session_IsReconnecting(core->session));
    CHECK(Session_Player(core->session).slot == g_rec.local_player_index);
    CHECK(Session_Player(core->session).staff_mod_level == 2);
    log_out(server);
    OK("a lost link: the old seed, and RECONNECT_OK with a table of players and a tick behind it");
}

/* 2004's server names the seconds, and the title counts them. The client is of another revision but
 * for its login. */
static void
test_left_another_world(struct Server* server)
{
    static uint8_t const before[17] = { 0 };
    static uint8_t const hop[2] = { 21, 2 };
    struct GameCore* const core = server->core;
    struct Session* const own_session = core->session;
    struct GameProtoRevTable const* const own_protocol = core->protocol;
    struct SessionServer its_server;
    char line[64];

    core->protocol = GameProtoRev_ByName("rs289");
    its_server = RevisionRules_MakeSessionServer(core->revision, core->protocol);
    core->session = Session_New(&its_server);
    ToriRS_Network_SetSeedFn(GameCore_GetNetwork(core), seed_fn, server);
    GameCore_LogIn(core, NAME, PASSWORD);
    frames(core, 1);
    link_status(server, TORIRS_NET_STATUS_CONNECTED);
    frames(core, 1);
    answer(server, before, (int)sizeof(before));
    listen_to(server);
    CHECK(g_heard.bytes[0] == 16);
    answer(server, hop, (int)sizeof(hop));
    for( int seconds = 2; seconds >= 0; seconds-- )
    {
        frames(core, seconds == 2 ? 10 : 50);
        CHECK(shows(core, "You have only just left another world."));
        snprintf(line, sizeof(line), "transferred in: %d seconds", seconds);
        CHECK(shows(core, line));
    }
    listen_to(server);
    CHECK(g_heard.dialled == 0);
    frames(core, 45);
    CHECK(!shows(core, "another world"));
    CHECK(shows(core, "onnecting"));
    listen_to(server);
    CHECK(g_heard.dialled == 1);
    press(core, TORIRS_OSRSKEY_ESCAPE);
    CHECK(!GameCore_IsLoggingIn(core));
    CHECK(!shows(core, "onnecting"));
    listen_to(server);
    Session_Free(core->session);
    core->session = own_session;
    core->protocol = own_protocol;
    OK("just left another world (2004): the title counts the seconds, and it is dialled again");
}

/* As on a phone: this machine's clock runs so many times faster. */
static void
test_picture_goes_on(struct Server* server)
{
    struct GameCore* const core = server->core;
    uint64_t longest = 0;
    uint64_t next;
    int count = 0;
    int late = 0;
    int x;
    int y;

    click(core, "Existing User");
    bring_to(server, REQUEST_SENT);
    g_slower = 10;
    {
        static char salt[1004];
        static uint8_t bytes[1100];

        make_salt(salt, 1004);
        send_bytes(server, bytes, challenge(bytes, 0, NEVER_BITS, salt, 1004));
        server_give(server, 1 << 20);
    }
    next = now_us(NULL);
    for( ; count < 500; count++ )
    {
        uint64_t const began = next;

        next = began + 20000;
        run_frame(core, began, next);
        if( now_us(NULL) - began > longest && count > 5 )
            longest = now_us(NULL) - began;
        late += count > 5 && now_us(NULL) > next + 1000;
        while( now_us(NULL) < next )
            continue;
        next = now_us(NULL);
    }
    g_slower = 0;
    CHECK(GameCore_IsLoggingIn(core));
    printf(
        "     %d frames of 20 ms, the longest %.1f ms, %d late by more than a piece\n",
        count,
        (double)longest / 1000.0,
        late);
    CHECK(late <= count / 100);
    /* It hears the keys and the mouse. */
    type(core, "abc");
    CHECK(shows(core, "abc"));
    place_of(core, "Password: ", &x, &y);
    button(core, TORIRS_CMD_INPUT_MOUSE_DOWN, x, y);
    button(core, TORIRS_CMD_INPUT_MOUSE_UP, x, y);
    type(core, "zz");
    CHECK(shows(core, "Password: **"));
    CHECK(GameCore_IsLoggingIn(core));
    press(core, TORIRS_OSRSKEY_ESCAPE);
    CHECK(!GameCore_IsLoggingIn(core));
    listen_to(server);
    OK("while it searches, on a machine 10 times slower: no frame is late, and the title is there");
}

/* v3's own machine, which does it all in one call, with the same salts. */
static void
test_v3(void)
{
    static struct ToriRS_Network net;
    static char salt[1005];
    static uint8_t bytes[1100];
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;
    int const lengths[] = { 4, 255, 256, 1004 };
    int count = 0;

    for( int i = 0; i < 4; i++ )
    {
        make_salt(salt, lengths[i]);
        ToriRS_Network_Init(
            &net,
            GameProtoRev_ByName("osrs243"),
            "10001",
            "b6f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f0f1");
        ToriRS_Network_SetLoginStock(&net);
        ToriRS_Network_ConnectLogin(&net, "nowhere:0", NAME, PASSWORD);
        ToriRS_Network_HandleCmd(&net, TORIRS_CMD_NET_RECV, k_session_id, 9);
        ToriRS_Network_HandleCmd(
            &net, TORIRS_CMD_NET_RECV, bytes, challenge(bytes, 0, 11, salt, lengths[i]));
        while( ToriRS_Network_PopOut(&net, &header, payload) )
            if( header.type == TORIRS_NET_OUT_SEND_DATA && payload[0] == 19 )
                count += solves(payload, 11, salt, lengths[i]);
        ToriRS_Network_Free(&net);
    }
    CHECK(count == 4);
    OK("v3's login solves them too, OldSchool's length with the others");
}

/* ---- */

static struct Revision* g_revision;

/* `user` NULL: up to the title. */
static struct GameCore*
start_client_as(
    struct Server* server,
    char const* user)
{
    struct GameConfig config = {
        .canvas_width = 765, .canvas_height = 503, .user = user, .password = PASSWORD
    };
    static struct GameHost host = { .now_us = now_us };
    struct GameCore* core;

    g_revision = load_revision(MANIFEST);
    config.revision = g_revision;
    core = GameCore_New(&config, &host);
    server_start(server, core);
    if( !user )
        wait_for_title(core);
    return core;
}

static struct GameCore*
start_client(struct Server* server)
{
    return start_client_as(server, NULL);
}

static void
stop_client(struct Server* server)
{
    free_game(server->core);
    server_stop(server);
    Revision_Free(g_revision);
}

/* --user and --password, or the manifest's: he has seen no title until then. */
static void
test_refused_at_the_start(void)
{
    struct Server server;
    struct GameCore* const core = start_client_as(&server, NAME);

    for( int i = 0; i < 4000 && !GameCore_IsLoggingIn(core); i++ )
        frames(core, 1);
    link_status(&server, TORIRS_NET_STATUS_CONNECTED);
    frames(core, 1);
    answer(&server, k_session_id, 9);
    frames(core, 1);
    CHECK(!Title_IsOpen(&core->title));
    answer(&server, (uint8_t const[1]){ 3 }, 1);
    wait_for_title(core);
    check_failed(core, 3);
    CHECK(shows(core, NAME));
    stop_client(&server);
    OK("refused at the start: the form says why, with the name in it");
}

/* ---- a session of an earlier run: --user and --resume, as a page that was loaded again has them
 * ---- */

static struct GameCore*
start_client_with_key(
    struct Server* server,
    char const* key)
{
    struct GameConfig config = { .canvas_width = 765,
                                 .canvas_height = 503,
                                 .user = NAME,
                                 .password = PASSWORD,
                                 .session_key = key };
    static struct GameHost host = { .now_us = now_us };
    struct GameCore* core;

    g_revision = load_revision(MANIFEST);
    config.revision = g_revision;
    core = GameCore_New(&config, &host);
    server_start(server, core);
    for( int i = 0; i < 4000 && !GameCore_IsLoggingIn(core); i++ )
        frames(core, 1);
    return core;
}

static bool
says_reconnecting(struct GameCore const* core)
{
    struct Picture const* const picture = &core->picture; /* the last one that was made */

    return !Title_IsOpen(&core->title) && picture->loading_percent == 100 &&
           picture->loading_text && strstr(picture->loading_text, "Reconnecting");
}

/* Up to the request, which has to be one for the lost session. */
static void
answer_until_request(struct Server* server)
{
    struct GameCore* const core = server->core;
    struct SessionToKeep kept;

    CHECK(GameCore_IsLoggingIn(core));
    CHECK(says_reconnecting(core));
    link_status(server, TORIRS_NET_STATUS_CONNECTED);
    frames(core, 1);
    answer(server, k_session_id, 9);
    frames(core, 1);
    listen_to(server);
    CHECK(g_heard.bytes[0] == 18);
    CHECK(says_reconnecting(core));
    /* Loaded again in this moment, it needs the key that the server may have now. */
    CHECK(GameCore_TakeSessionToKeep(core, &kept));
    CHECK(strcmp(kept.user, NAME) == 0);
    CHECK(kept.key[0]);
    start_ciphers(server);
}

static void
test_earlier_session(void)
{
    static uint8_t bytes[3 + 4608] = { 15, 4608 >> 8, 4608 & 255 };
    struct SessionToKeep first;
    struct SessionToKeep second;
    struct Server server;
    struct GameCore* core = start_client(&server);
    uint8_t ok[64];

    CHECK(!GameCore_TakeSessionToKeep(core, &first));
    bring_to(&server, REQUEST_SENT);
    CHECK(!GameCore_TakeSessionToKeep(core, &first));
    answer(&server, ok, ok_answer(ok));
    frames(core, 2);
    CHECK(GameCore_TakeSessionToKeep(core, &first));
    CHECK(!GameCore_TakeSessionToKeep(core, &second));
    CHECK(strcmp(first.user, NAME) == 0);
    CHECK(!strstr(first.key, PASSWORD));
    stop_client(&server);

    core = start_client_with_key(&server, first.key);
    answer_until_request(&server);
    send_bytes(&server, bytes, (int)sizeof(bytes));
    send_named(&server, PKT_NAME_SERVER_TICK_END, 0, 0);
    server_give(&server, 1 << 20);
    frames(core, 2);
    CHECK(Session_IsInGame(core->session));
    CHECK(!Title_IsOpen(&core->title));
    CHECK(core->loading_percent == -1);
    CHECK(Session_Player(core->session).slot == g_rec.local_player_index);
    CHECK(Session_Player(core->session).staff_mod_level == 2);
    CHECK(Session_Player(core->session).member);
    CHECK(GameCore_TakeSessionToKeep(core, &second));
    CHECK(strcmp(second.user, NAME) == 0);
    CHECK(strcmp(second.key, first.key) != 0);
    log_out(&server);
    CHECK(GameCore_TakeSessionToKeep(core, &second));
    CHECK(second.user[0] == '\0');
    CHECK(second.key[0] == '\0');
    stop_client(&server);
    OK("a session of an earlier run goes on under the loading bar, with no title; each login gives "
       "another key, and a logout says to forget it");

    core = start_client_with_key(&server, first.key);
    answer_until_request(&server);
    link_status(&server, TORIRS_NET_STATUS_DISCONNECTED); /* ours refuses so */
    wait_for_title(core);
    frames(core, 2);
    CHECK(shows(core, "Your session has ended."));
    CHECK(shows(core, "Password: "));
    CHECK(!shows(core, NAME));
    CHECK(!GameCore_IsLoggingIn(core));
    CHECK(core->loading_percent == -1);
    CHECK(GameCore_TakeSessionToKeep(core, &second));
    CHECK(second.user[0] == '\0');
    frames(core, 600);
    CHECK(!GameCore_IsLoggingIn(core));
    listen_to(&server);
    CHECK(g_heard.dialled == 0);
    stop_client(&server);
    OK("the server does not give it back: an empty form, which says that it has ended; nobody logs "
       "in by himself");

    core = start_client_with_key(&server, first.key);
    answer_until_request(&server);
    answer(&server, (uint8_t const[1]){ 14 }, 1);
    wait_for_title(core);
    frames(core, 2);
    CHECK(shows(core, "The server is being updated."));
    stop_client(&server);
    OK("and what else the server says of it is said");

    core = start_client_with_key(&server, first.key);
    for( int i = 0; i < 1000 && !Title_IsOpen(&core->title); i++ )
    {
        if( GameCore_IsLoggingIn(core) )
        {
            CHECK(says_reconnecting(core));
            link_status(&server, TORIRS_NET_STATUS_FAILED);
        }
        frames(core, 1);
    }
    wait_for_title(core);
    frames(core, 2);
    CHECK(shows(core, "Connection lost."));
    CHECK(GameCore_TakeSessionToKeep(core, &second));
    CHECK(second.user[0] == '\0');
    stop_client(&server);
    OK("nobody is there: it asks a few times, and the form says that the connection is lost");

    core = start_client_with_key(&server, "no key");
    CHECK(GameCore_IsLoggingIn(core));
    CHECK(Session_IsNewLogin(core->session));
    CHECK(core->loading_percent == -1);
    stop_client(&server);
    OK("what is no key: a login as ever");
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Server server;
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("login: FAIL, there is no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);

    (void)serve; /* the server that answers by itself */
    test_v3();
    (void)start_client(&server);
    test_picture_goes_on(&server);
    test_accepted(&server);
    test_refused(&server);
    test_proof_of_work(&server);
    test_closed_everywhere(&server);
    test_given_up_everywhere(&server);
    test_taken_up_again(&server);
    test_no_solution(&server);
    test_left_another_world(&server);
    stop_client(&server);

    test_refused_at_the_start();
    test_earlier_session();

    /* The disk keeps some of what it has read. */
    (void)start_client(&server);
    stop_client(&server);
    before = ToriMem_LiveTotal();
    for( int stage = 0; stage < STAGES; stage++ )
    {
        (void)start_client(&server);
        bring_to(&server, stage);
        stop_client(&server);
        if( ToriMem_LiveTotal() != before )
            printf("     closed while %s\n", k_stages[stage]);
        CHECK(ToriMem_LiveTotal() == before);
    }
    OK("the client is closed in each of them: every byte is given back");
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("login: ok\n");
    return 0;
}
