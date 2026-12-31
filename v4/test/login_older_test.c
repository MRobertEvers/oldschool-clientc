/*
 * The two older logins, 2004's (rs225, rs245_2, rs254, rs289) and Old School's of February 2013
 * (osrs1), against a made-up server: `make -C v4 test-login_older`. Of GameCore only what a login
 * needs. The world's RSA key changes nothing here, so the server reads what the client says.
 *
 * Beside each login v3's network does the same one, with the same seed, and hears the same bytes in
 * the same pieces: both must say the same, byte for byte. The modern login: login_test.c.
 */
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/jbase37.h"
#include "net/net_link_watch.h"
#include "net/rev/gameproto_revisions.h"
#include "recorded_server.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "xteas.h"

#define NAME "somebody"
#define PASSWORD "secret7"
#define F32 "ffffffffffffffffffffffffffffffff"
#define KEY_EXPONENT "1"
#define KEY_MODULUS F32 F32 F32 F32
enum
{
    STEPS_PER_SECOND = 50,
    PLAYER_SLOT = 300,
    NO_CONNECTION = SESSION_REPLY_NO_CONNECTION
};

static char const* const k_revisions[] = { "rs225", "rs245_2", "rs254", "rs289", "osrs1" };
enum
{
    RS225,
    RS245_2,
    OSRS1 = 4,
    REVISIONS
};

/* One end's words: what the network put out. */
struct FeatureSource
{
    int dialled;
    int closed;
    int count;
    uint8_t bytes[4096];
};

struct Rig
{
    int revision;
    struct GameProtoRevTable table;
    struct GameCore* core;
    struct ToriRS_Network v3; /* it logs in as well */
    bool v3_follows;
    int32_t seed[2]; /* the client's own */
    struct FeatureSource said;
    int32_t server_seed[2];
    struct Isaac* to_client;
    int logins;
    int lost;
    enum SessionEvent last_lost;
    struct Revision* loaded; /* all but the protocol, which is `table` */
};

static struct Rig R;

static void
make_seed(
    void* user,
    int32_t* seed)
{
    struct Rig const* const r = user;

    seed[0] = r->seed[0];
    seed[1] = r->seed[1];
}

/* A login reads nothing. */
static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{}

static IoServer g_serves = service_io;

static void
open_rig(
    int revision,
    bool reconnects)
{
    static struct GameHost const host = { 0 };
    int32_t checksums[9];
    struct SessionServer server = {
        .host = "nowhere", .pack = "", .key_exponent = KEY_EXPONENT, .key_modulus = KEY_MODULUS
    };

    memset(&R, 0, sizeof(R));
    R.revision = revision;
    R.table = *GameProtoRev_ByName(k_revisions[revision]);
    if( !reconnects )
        R.table.reconnect_kind = NET_RECONNECT_NONE;
    for( int i = 0; i < 9; i++ )
        checksums[i] = 0x1000001 * i;
    server.rev = &R.table;
    R.core = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*R.core));
    R.loaded = load_revision("manifests/manifest_rs289lc.ini");
    R.core->revision = R.loaded;
    R.core->protocol = &R.table;
    R.core->session = Session_New(&server);
    /* They come after the session is there: a server of 2004 says them. */
    Session_SetChecksums(R.core->session, checksums);
    memcpy(R.table.jag_checksum, checksums, sizeof(checksums)); /* v3 is told the same */
    R.core->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&host), true);
    R.core->background = Background_New(R.core->scheduler, host.worker, true);
    GameCore_InitLogin(R.core);
    ToriRS_Network_SetSeedFn(Session_Network(R.core->session), make_seed, &R);
    ToriRS_Network_Init(&R.v3, &R.table, KEY_EXPONENT, KEY_MODULUS);
    ToriRS_Network_SetSeedFn(&R.v3, make_seed, &R);
    R.to_client = isaac_new(NULL, 0);
}

static void
close_rig(void)
{
    GameCoreScheduler_FreeTasks(R.core->scheduler);
    Background_Free(R.core->background);
    R.core->background = NULL;
    GameCore_DestroyLogin(R.core);
    GameCoreScheduler_Free(R.core->scheduler);
    free_queue();
    Session_Free(R.core->session);
    Revision_Free(R.loaded);
    ToriMem_Free(ToriMem_Process(), R.core);
    ToriRS_Network_Free(&R.v3);
    isaac_free(R.to_client);
}

static struct ToriRS_Network*
network(void)
{
    return Session_Network(R.core->session);
}

/* As GameCore does in a frame. */
static void
frames(int count)
{
    for( ; count > 0; count-- )
    {
        Session_AdvanceToCycle(R.core->session, R.core->step_count++);
        for( enum SessionEvent e; (e = Session_TakeEvent(R.core->session)) != SESSION_NOTHING; )
            if( e == SESSION_LOGGED_IN )
                R.logins++;
            else if( e == SESSION_RECONNECT_NOW )
                GameCore_RetryLogin(R.core);
            else
            {
                R.lost++;
                R.last_lost = e;
            }
        run_frame_alone(R.core->scheduler, R.core->background, 0);
    }
}

static void
read_network(
    struct ToriRS_Network* net,
    struct FeatureSource* said)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    memset(said, 0, sizeof(*said));
    while( ToriRS_Network_PopOut(net, &header, payload) )
    {
        said->dialled += header.type == TORIRS_NET_OUT_CONNECT;
        said->closed += header.type == TORIRS_NET_OUT_DISCONNECT;
        if( header.type != TORIRS_NET_OUT_SEND_DATA )
            continue;
        CHECK(said->count + header.length <= (int)sizeof(said->bytes));
        memcpy(said->bytes + said->count, payload, header.length);
        said->count += header.length;
    }
}

/* What both have said since the last time. */
static void
listen(void)
{
    static struct FeatureSource v3;

    read_network(network(), &R.said);
    read_network(&R.v3, &v3);
    if( !R.v3_follows )
        return;
    CHECK(R.said.dialled == v3.dialled);
    CHECK(R.said.count == v3.count);
    CHECK(memcmp(R.said.bytes, v3.bytes, (size_t)v3.count) == 0);
}

static void
tell(
    int type,
    void const* payload,
    int bytes)
{
    GameCore_HandleNetCommand(R.core, type, payload, bytes);
    if( R.v3_follows )
        ToriRS_Network_HandleCmd(&R.v3, (uint32_t)type, payload, bytes);
}

/* In pieces, a frame after each. 0: all at once. */
static void
give(
    uint8_t const* bytes,
    int count,
    int piece)
{
    for( int at = 0; at < count; )
    {
        int const n = piece == 0 || piece > count - at ? count - at : piece;

        tell(TORIRS_CMD_NET_RECV, bytes + at, n);
        frames(1);
        at += n;
    }
}

static void
tell_link(int32_t status)
{
    tell(TORIRS_CMD_NET_STATUS, &status, (int)sizeof(status));
    frames(1);
}

/* ---- the server ---- */

static uint32_t
int_at(
    uint8_t const* bytes,
    int at)
{
    return (uint32_t)bytes[at] << 24 | (uint32_t)bytes[at + 1] << 16 |
           (uint32_t)bytes[at + 2] << 8 | bytes[at + 3];
}

/* What goes before the request: 2004's 9 bytes, of which the last is `code`, and 8 of a seed. */
static int
answer_to_hello(
    uint8_t* out,
    int code)
{
    int count = 0;

    if( R.revision == OSRS1 )
    {
        out[count++] = (uint8_t)code;
        return count;
    }
    if( R.revision != RS225 )
    {
        memset(out, 0x55, 8); /* nobody looks at them */
        out[8] = (uint8_t)code;
        count = 9;
    }
    for( int i = 0; i < 8; i++ )
        out[count++] = (uint8_t)rand();
    R.server_seed[0] = (int32_t)int_at(out, count - 8);
    R.server_seed[1] = (int32_t)int_at(out, count - 4);
    return count;
}

static int
ok_answer(uint8_t* out)
{
    out[0] = 2;
    if( R.revision == RS225 )
    {
        out[0] = 18; /* the staff's */
        return 1;
    }
    if( R.revision == RS245_2 )
    {
        out[0] = 19; /* his rank is in it; v3 waits for two bytes more, and takes them for that */
        return 1;
    }
    out[1] = 2; /* a moderator */
    out[2] = 1;
    if( R.revision != OSRS1 )
        return 3;
    out[3] = PLAYER_SLOT >> 8;
    out[4] = PLAYER_SLOT & 255;
    out[5] = 1; /* a member */
    return 6;
}

/* Reads R.said, a request of 2004. The seed goes to `seed`. */
static void
check_request_2004(
    int opcode,
    int32_t seed[4])
{
    uint8_t const* const b = R.said.bytes;
    int const version = R.table.client_version;
    int at = 0;
    int secret;

    CHECK(b[at++] == opcode);
    CHECK(b[at++] == R.said.count - 2);
    if( version > 254 )
    {
        CHECK(b[at] == 255);
        CHECK((b[at + 1] << 8 | b[at + 2]) == version);
        at += 3;
    }
    else
        CHECK(b[at++] == version);
    CHECK(b[at++] == 0); /* not of low memory */
    for( int i = 0; i < 9; i++, at += 4 )
        CHECK((int32_t)int_at(b, at) == R.table.jag_checksum[i]);
    secret = b[at++];
    CHECK(at + secret == R.said.count);
    CHECK(b[at++] == 10);
    for( int i = 0; i < 4; i++, at += 4 )
        seed[i] = (int32_t)int_at(b, at);
    CHECK(seed[2] == R.server_seed[0]);
    CHECK(seed[3] == R.server_seed[1]);
    CHECK(int_at(b, at) == 1337);
    at += 4;
    CHECK(at + (int)strlen(NAME "\n" PASSWORD "\n") == R.said.count);
    CHECK(memcmp(b + at, NAME "\n" PASSWORD "\n", strlen(NAME "\n" PASSWORD "\n")) == 0);
}

static void
check_request_osrs1(
    int opcode,
    int32_t seed[4])
{
    uint8_t* const b = R.said.bytes;
    int at = 3;
    int secret;

    CHECK(b[0] == opcode);
    CHECK((b[1] << 8 | b[2]) == R.said.count - 3);
    CHECK((int)int_at(b, at) == R.table.client_version);
    secret = b[at + 4] << 8 | b[at + 5];
    at += 6;
    CHECK(b[at] == 10);
    for( int i = 0; i < 4; i++ )
        seed[i] = (int32_t)int_at(b, at + 1 + i * 4);
    CHECK(int_at(b, at + 17) == 0);
    CHECK(int_at(b, at + 21) == 0);
    CHECK(secret == 25 + (int)sizeof(PASSWORD));
    CHECK(strcmp((char const*)b + at + 25, PASSWORD) == 0);
    at += secret;
    {
        int32_t key[4] = { seed[0], seed[1], seed[2], seed[3] };

        xteas_decrypt((char*)b + at, R.said.count - at, key);
    }
    CHECK(strcmp((char const*)b + at, NAME) == 0);
    at += (int)sizeof(NAME);
    for( int i = 0; i < 1 + 24 + 16 * 4; i++ )
        CHECK(b[at++] == 0);
    CHECK(at == R.said.count);
}

/* The request is here: 16 a new login's, 18 that of a lost session. Both ends' ciphers begin. */
static void
read_request(int opcode)
{
    int32_t seed[4];
    int servers[4];

    listen();
    if( R.revision == OSRS1 )
        check_request_osrs1(opcode, seed);
    else
        check_request_2004(opcode, seed);
    CHECK(seed[0] == R.seed[0]);
    CHECK(seed[1] == R.seed[1]);
    for( int i = 0; i < 4; i++ )
        servers[i] = seed[i] + 50;
    isaac_seed(R.to_client, servers, 4);
}

static int
write_varp(
    uint8_t* out,
    int value)
{
    int const opcode = R.table.packetin_wire(PKT_NAME_VARP_SMALL);
    int const size = R.table.packetin_size(opcode);

    CHECK(opcode >= 0);
    CHECK(size == 3);
    out[0] = (uint8_t)(opcode + isaac_next(R.to_client));
    memset(out + 1, value, (size_t)size);
    return 1 + size;
}

/* ---- how far a login is ---- */

enum Stage
{
    DIALLED, /* the hello is sent with it */
    LINK_UP,
    HALF_A_SEED, /* or half of whatever goes before the request */
    REQUEST_SENT,
    HALF_AN_ANSWER,
    PAUSED, /* the server wants the client to come again */
    STAGES
};

static void
check_dialled(void)
{
    listen();
    CHECK(R.said.dialled == 1);
    if( R.revision == RS225 )
    {
        CHECK(R.said.count == 0);
        return;
    }
    CHECK(R.said.count == (R.revision == OSRS1 ? 1 : 2));
    CHECK(R.said.bytes[0] == 14);
    if( R.revision != OSRS1 )
        CHECK(R.said.bytes[1] == (strtobase37(NAME) >> 16 & 31));
}

static void
new_seed(void)
{
    R.seed[0] = rand();
    R.seed[1] = rand();
}

/* v3's network logs in too, if it is told to follow. */
static void
dial(void)
{
    new_seed();
    GameCore_LogIn(R.core, NAME, PASSWORD);
    if( R.v3_follows )
        ToriRS_Network_ConnectLogin(&R.v3, "nowhere", NAME, PASSWORD);
    frames(1);
    CHECK(GameCore_IsLoggingIn(R.core));
}

static void
answer_hello(
    int opcode,
    int piece)
{
    uint8_t bytes[32];
    int const count = answer_to_hello(bytes, 0);

    give(bytes, count, piece);
    frames(1);
    read_request(opcode);
}

/* The server's wish to be asked again. */
static uint8_t const*
wish_to_pause(int* count)
{
    static uint8_t const hop[2] = { 21, 0 };
    static uint8_t const again[1] = { 1 };

    *count = R.revision == RS225 ? 1 : 2;
    return R.revision == RS225 ? again : hop;
}

static void
bring_to(enum Stage stage)
{
    uint8_t bytes[32];
    uint8_t const* wish;
    int count;

    dial();
    check_dialled();
    if( stage == DIALLED )
        return;
    tell_link(TORIRS_NET_STATUS_CONNECTED);
    if( stage == LINK_UP )
        return;
    if( stage == HALF_A_SEED )
    {
        give(bytes, answer_to_hello(bytes, 0) / 2, 0);
        return;
    }
    answer_hello(16, 0);
    if( stage == HALF_AN_ANSWER )
        give(bytes, ok_answer(bytes) / 2, 0);
    if( stage != PAUSED )
        return;
    wish = wish_to_pause(&count);
    give(wish, count, 0);
    listen();
    CHECK(R.said.closed == 1);
}

/* v3's ciphers stand where v4's do. */
static void
check_ciphers(void)
{
    if( !R.v3_follows )
        return;
    CHECK(isaac_next(network()->random_in) == isaac_next(R.v3.random_in));
    CHECK(isaac_next(network()->random_out) == isaac_next(R.v3.random_out));
}

static void
check_failed(int reply)
{
    CHECK(!GameCore_IsLoggingIn(R.core));
    CHECK(!Session_IsLoggingIn(R.core->session));
    CHECK(!Session_IsInGame(R.core->session));
    frames(1);
    CHECK(R.lost == 1);
    CHECK(R.last_lost == SESSION_LOGIN_FAILED);
    CHECK(Session_LoginReply(R.core->session) == reply);
    R.lost = 0;
}

/* The link goes, and then the player: the session is over at once. */
static void
leave_game(void)
{
    ToriRS_Network_Logout(network());
    ToriRS_Network_Logout(&R.v3);
    Session_Logout(R.core->session);
    frames(1);
    CHECK(R.last_lost == SESSION_LOGGED_OUT);
    listen();
    R.logins = R.lost = 0;
}

static int
next_packet(struct ToriRS_Network* v3)
{
    struct RevPacket packet;
    int name = -1;

    if( v3 ? ToriRS_Network_PopPacket(v3, &packet) != 0
           : Session_TakePacket(R.core->session, &packet) )
    {
        name = packet.packet_type;
        gameproto_free(&packet);
    }
    return name;
}

/* ---- */

static void
check_player(void)
{
    struct SessionPlayer const player = Session_Player(R.core->session);

    CHECK(player.staff_mod_level == (R.revision == RS225 ? 1 : 2));
    CHECK(player.slot == (R.revision == OSRS1 ? PLAYER_SLOT : -1));
    CHECK(player.member == (R.revision == OSRS1));
}

static void
test_accepted(void)
{
    static int const pieces[] = { 0, 1, 2, 3, 5 };

    for( int i = 0; i < (int)(sizeof(pieces) / sizeof(pieces[0])); i++ )
    {
        uint8_t bytes[64];
        int count;

        R.v3_follows = R.revision != RS245_2;
        dial();
        check_dialled();
        tell_link(TORIRS_NET_STATUS_CONNECTED);
        CHECK(Session_IsNewLogin(R.core->session));
        answer_hello(16, pieces[i]);
        /* Three packets of the game behind it. */
        count = ok_answer(bytes);
        for( int k = 0; k < 3; k++ )
            count += write_varp(bytes + count, k);
        give(bytes, count, pieces[i]);
        frames(1);
        CHECK(!GameCore_IsLoggingIn(R.core));
        CHECK(R.logins == 1);
        CHECK(!R.v3_follows || R.v3.state == TORIRS_NET_GAME);
        CHECK(Session_IsInGame(R.core->session));
        CHECK(Session_IsNewLogin(R.core->session));
        check_player();
        for( int k = 0; R.v3_follows && k < 4; k++ )
            CHECK(next_packet(NULL) == next_packet(&R.v3));
        for( int k = 0; !R.v3_follows && k < 4; k++ )
            CHECK((next_packet(NULL) >= 0) == (k < 3));
        check_ciphers();
        listen();
        leave_game();
    }
}

/* What v4 does of a reply that v3 ends the login at. */
static bool
is_pause(int code)
{
    if( R.revision == OSRS1 )
        return code == 21 || code == 23;
    return code == 1 || (code == 21 && R.revision != RS225);
}

static bool
is_yes(int code)
{
    return code == 2 || (R.revision <= RS245_2 && code == 18) ||
           (R.revision == RS245_2 && code == 19);
}

static void
test_refused(void)
{
    for( int code = 0; code < 256; code++ )
    {
        uint8_t const bytes[2] = { (uint8_t)code, 0 };

        if( is_yes(code) || is_pause(code) )
            continue;
        R.v3_follows = true;
        bring_to(REQUEST_SENT);
        give(bytes, 1, 0);
        if( code == 15 && R.revision != OSRS1 )
        {
            /* The character is in the world. */
            CHECK(Session_IsInGame(R.core->session));
            CHECK(R.v3.state == TORIRS_NET_GAME);
            frames(1);
            leave_game();
            continue;
        }
        check_failed(code);
        CHECK(R.v3.login_reply == code);
        listen();
        CHECK(R.said.closed == 1);
        /* The answer and the close in one frame: the answer counts. */
        R.v3_follows = false;
        bring_to(REQUEST_SENT);
        GameCore_HandleNetCommand(R.core, TORIRS_CMD_NET_RECV, bytes, 1);
        tell_link(TORIRS_NET_STATUS_DISCONNECTED);
        check_failed(code);
        listen();
    }
}

/* It says so in place of the seed. v3 does not look at 2004's. */
static void
test_hello_refused(void)
{
    R.v3_follows = R.revision == OSRS1;
    for( int code = 1; code < 256; code++ )
    {
        uint8_t bytes[32];

        if( R.revision == RS225 || (R.revision != OSRS1 && is_pause(code)) )
            continue;
        bring_to(LINK_UP);
        (void)answer_to_hello(bytes, code);
        give(bytes, R.revision == OSRS1 ? 1 : 9, 1);
        check_failed(code);
        listen();
        CHECK(R.said.count == 0);
    }
}

/* Not before `steps`; then it is a new login, with a new seed. */
static void
check_dials_after(int steps)
{
    new_seed();
    for( int i = 0; i < steps - 1; i++ )
    {
        frames(1);
        CHECK(GameCore_IsLoggingIn(R.core));
        CHECK(!Session_IsLoggingIn(R.core->session));
        if( i == steps / 2 )
            tell_link(TORIRS_NET_STATUS_DISCONNECTED), i++; /* the server hangs up too */
    }
    listen();
    CHECK(R.said.dialled == 0);
    frames(2);
    check_dialled();
    CHECK(R.lost == 0);
    tell_link(TORIRS_NET_STATUS_CONNECTED);
    answer_hello(16, 0);
}

static void
end_with(int code)
{
    uint8_t const byte = (uint8_t)code;

    give(&byte, 1, 0);
    check_failed(code);
    listen();
}

static void
test_pauses(void)
{
    static uint8_t const hop[2] = { 21, 4 };
    static uint8_t const again[1] = { 1 };
    static uint8_t const retry[1] = { 23 };
    uint8_t bytes[32];

    R.v3_follows = false;
    if( R.revision == OSRS1 )
    {
        bring_to(REQUEST_SENT);
        give(hop, 2, 1);
        check_dials_after((4 + 3) * STEPS_PER_SECOND);
        end_with(3);
        /* A retry is at once, and once alone. */
        bring_to(REQUEST_SENT);
        new_seed();
        give(retry, 1, 0);
        frames(1);
        check_dialled();
        tell_link(TORIRS_NET_STATUS_CONNECTED);
        answer_hello(16, 0);
        end_with(23);
        return;
    }
    bring_to(REQUEST_SENT);
    give(again, 1, 0);
    check_dials_after(2 * STEPS_PER_SECOND);
    give(again, 1, 0); /* as often as it says so */
    check_dials_after(2 * STEPS_PER_SECOND);
    end_with(3);
    if( R.revision == RS225 )
        return;
    bring_to(REQUEST_SENT);
    give(hop, 2, 1);
    check_dials_after((4 + 1) * STEPS_PER_SECOND);
    end_with(3);
    /* How long is never said. */
    bring_to(REQUEST_SENT);
    give(hop, 1, 1);
    CHECK(GameCore_IsLoggingIn(R.core));
    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    check_failed(21);
    listen();
    /* The hello is answered so. */
    bring_to(LINK_UP);
    (void)answer_to_hello(bytes, 1);
    give(bytes, 9, 0);
    check_dials_after(2 * STEPS_PER_SECOND);
    end_with(3);
}

static void
test_closed_everywhere(void)
{
    R.v3_follows = false;
    for( int stage = 0; stage < PAUSED; stage++ )
        for( int failed = 0; failed < 2; failed++ )
        {
            if( R.revision <= RS245_2 && stage == HALF_AN_ANSWER )
                continue; /* it is one byte */
            bring_to(stage);
            tell_link(failed ? TORIRS_NET_STATUS_FAILED : TORIRS_NET_STATUS_DISCONNECTED);
            check_failed(NO_CONNECTION);
            listen();
            CHECK(R.said.count == 0);
        }
}

static void
test_given_up_everywhere(void)
{
    R.v3_follows = false;
    for( int stage = 0; stage < STAGES; stage++ )
    {
        bring_to(stage);
        CHECK(GameCoreScheduler_CountTasks(R.core->scheduler) == 1);
        GameCore_CancelLogin(R.core);
        CHECK(!GameCore_IsLoggingIn(R.core));
        CHECK(GameCoreScheduler_CountTasks(R.core->scheduler) == 0);
        tell_link(TORIRS_NET_STATUS_DISCONNECTED);
        frames(500);
        listen();
        CHECK(R.said.count == 0);
        CHECK(R.said.dialled == 0);
        CHECK(R.said.closed == (stage != PAUSED));
        CHECK(R.lost == 0);
    }
}

/* ---- a lost session ---- */

static void
wait_for_dial(void)
{
    new_seed();
    for( int i = 0; i < 1000 && !GameCore_IsLoggingIn(R.core); i++ )
        frames(1);
    frames(1);
    if( R.v3_follows )
        CHECK(ToriRS_Network_Reconnect(&R.v3));
    check_dialled();
    CHECK(!Session_IsNewLogin(R.core->session));
    tell_link(TORIRS_NET_STATUS_CONNECTED);
    CHECK(Session_IsReconnecting(R.core->session));
}

static void
enter_and_lose(void)
{
    uint8_t bytes[32];

    R.v3_follows = R.revision != RS245_2;
    bring_to(REQUEST_SENT);
    give(bytes, ok_answer(bytes), 0);
    frames(1);
    CHECK(Session_IsInGame(R.core->session));
    /* osrs1's answer names the player's slot, and the network says that as a packet. */
    CHECK(next_packet(NULL) == (R.revision == OSRS1 ? PKT_NAME_UPDATE_PID : -1));
    CHECK(!R.v3_follows || next_packet(&R.v3) == (R.revision == OSRS1 ? PKT_NAME_UPDATE_PID : -1));
    tell_link(TORIRS_NET_STATUS_DISCONNECTED);
    for( int i = 0; i < 5 && R.lost == 0; i++ )
        frames(1);
    CHECK(R.lost == 1);
    CHECK(R.last_lost == SESSION_CONNECTION_LOST);
    listen();
    R.logins = R.lost = 0;
}

static void
test_lost_link(void)
{
    static uint8_t const yes[1] = { 15 };
    static uint8_t const no[2] = { 5, 0 };
    uint8_t bytes[32];
    uint8_t const* wish;
    int count;

    enter_and_lose();
    wait_for_dial();
    answer_hello(18, 0);
    R.v3_follows = R.revision != RS245_2; /* it was not let in, above */
    give(yes, 1, 0);
    frames(2);
    CHECK(R.logins == 1);
    CHECK(R.lost == 0);
    CHECK(Session_IsInGame(R.core->session));
    CHECK(!Session_IsNewLogin(R.core->session));
    CHECK(!Session_IsReconnecting(R.core->session));
    check_player();
    /* Of a session that goes on it says the slot again; v3's does not, but its world stays. */
    CHECK(next_packet(NULL) == (R.revision == OSRS1 ? PKT_NAME_UPDATE_PID : -1));
    check_ciphers();
    leave_game();

    /* Refused, unreachable, told to wait: it is dialled again after Session's own while, and asks
     * for the old session each time. The last server has forgotten it. */
    enter_and_lose();
    R.v3_follows = false;
    wait_for_dial();
    answer_hello(18, 0);
    give(no, 1, 0);
    CHECK(!GameCore_IsLoggingIn(R.core));
    wait_for_dial();
    tell_link(TORIRS_NET_STATUS_FAILED);
    CHECK(!GameCore_IsLoggingIn(R.core));
    wait_for_dial();
    answer_hello(18, 0);
    wish = wish_to_pause(&count);
    give(wish, count, 0);
    CHECK(!GameCore_IsLoggingIn(R.core));
    wait_for_dial();
    answer_hello(18, 0);
    CHECK(R.lost == 0);
    give(bytes, ok_answer(bytes), 0);
    frames(2);
    CHECK(R.logins == 1);
    CHECK(Session_IsNewLogin(R.core->session));
    check_player();
    leave_game();
}

/* A revision that has no such login asks as if it were new. */
static void
test_no_reconnect(void)
{
    enter_and_lose();
    new_seed();
    for( int i = 0; i < 1000 && !GameCore_IsLoggingIn(R.core); i++ )
        frames(1);
    frames(1);
    CHECK(!R.v3_follows || ToriRS_Network_Reconnect(&R.v3));
    check_dialled();
    CHECK(Session_IsNewLogin(R.core->session));
    tell_link(TORIRS_NET_STATUS_CONNECTED);
    answer_hello(16, 0);
}

int
main(void)
{
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    (void)serve; /* recorded_server.h's own server is not needed */
    (void)send_tick;
    (void)recording_open;
    (void)server_start;
    (void)server_stop;
    (void)link_status;
    (void)server_give;
    (void)send_named;
    for( int revision = 0; revision < REVISIONS; revision++ )
    {
        srand((unsigned)revision + 1);
        open_rig(revision, true);
        test_accepted();
        test_refused();
        test_hello_refused();
        test_pauses();
        test_closed_everywhere();
        test_given_up_everywhere();
        test_lost_link();
        close_rig();
        open_rig(revision, false);
        test_no_reconnect();
        close_rig();
        OK("%s: accepted, every refusal, pauses, a link that closes, given up, a lost session",
           k_revisions[revision]);
    }
    open_rig(0, true);
    close_rig();
    before = ToriMem_LiveTotal();
    for( int revision = 0; revision < REVISIONS; revision++ )
        for( int stage = 0; stage < STAGES; stage++ )
        {
            open_rig(revision, true);
            bring_to(stage);
            close_rig();
            CHECK(ToriMem_LiveTotal() == before);
        }
    OK("the client is closed in each state: every byte is given back");
    printf("login_older: ok\n");
    return 0;
}
