/*
 * The Session with real recordings behind it: what goes in as bytes, in pieces of any size, comes
 * out as whole server ticks, in order.
 */
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/protocol_table.h"
#include "game/revision_rules.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/login/login_osrs_messages.h"
#include "net/net_link_watch.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"

struct Rig
{
    struct GameCore* core;   /* of it only what a login needs */
    struct Session* session; /* its */
    struct Revision* revision;
    struct Server server;
    uint64_t cycle;

    /* The packets taken, by name. */
    int* names;
    int count;
    int capacity;
    int logins;
    enum SessionEvent lost[8];
    int lost_count;
    /* A LOGOUT is executed when it is taken, unless the test does it. */
    bool logout_later;
    struct RevPacket logout;

    /* Counted by this test's own reading of what it took. */
    bool open;
    int ends;    /* SERVER_TICK_END */
    int opened;  /* of them, how many ticks had a packet that opens one */
    int outside; /* packets that came while no tick was open */
    int cut;     /* times it was left with an open tick: the backstop, or a closed link */
};

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{}

static struct Rig*
rig_new(char const* manifest)
{
    static struct GameHost const host = { 0 };
    struct Rig* r = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*r));
    struct SessionServer server;

    r->core = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*r->core));
    r->revision = load_revision(manifest);
    r->core->revision = r->revision;
    r->core->protocol = GameCore_FindProtocolTable(r->revision);
    server = RevisionRules_MakeSessionServer(r->revision, r->core->protocol);
    r->session = Session_New(&server);
    r->core->session = r->session;
    r->core->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&host), true);
    r->core->background = Background_New(r->core->scheduler, host.worker, true);
    GameCore_InitLogin(r->core);
    server_start(&r->server, r->core);
    return r;
}

static IoServer g_serves = service_io;

static void
rig_free(struct Rig* r)
{
    GameCoreScheduler_FreeTasks(r->core->scheduler);
    Background_Free(r->core->background);
    r->core->background = NULL;
    GameCore_DestroyLogin(r->core);
    GameCoreScheduler_Free(r->core->scheduler);
    free_queue();
    Session_Free(r->session);
    Revision_Free(r->revision);
    ToriMem_Free(ToriMem_Process(), r->core);
    server_stop(&r->server);
    ToriMem_Free(ToriMem_Process(), r->names);
    ToriMem_Free(ToriMem_Process(), r);
}

static void
note(
    struct Rig* r,
    int name)
{
    if( r->count == r->capacity )
    {
        r->capacity = r->capacity * 2 + 1024;
        r->names =
            ToriMem_Realloc(ToriMem_Process(), r->names, (size_t)r->capacity * sizeof(*r->names));
    }
    r->names[r->count++] = name;
    if( !r->open && gameproto_packet_latches(name) )
    {
        r->open = true;
        r->opened++;
    }
    else if( !r->open && name != PKT_NAME_SERVER_TICK_END )
        r->outside++;
    if( name == PKT_NAME_SERVER_TICK_END )
        r->ends++;
    if( name == PKT_NAME_SERVER_TICK_END || name == PKT_NAME_LOGOUT ||
        name == PKT_NAME_LOGOUT_WITHREASON || name == PKT_NAME_LOGOUT_TRANSFER )
        r->open = false;
}

static void
run_tasks(struct Rig* r)
{
    run_frame_alone(r->core->scheduler, r->core->background, 0);
}

static void
log_in(struct Rig* r)
{
    GameCore_LogIn(r->core, "replay", "replay");
    run_tasks(r);
}

/* As GameCore does in a frame. */
static void
take(struct Rig* r)
{
    struct RevPacket packet;

    run_tasks(r);
    for( enum SessionEvent e; (e = Session_TakeEvent(r->session)) != SESSION_NOTHING; )
        if( e == SESSION_LOGGED_IN )
            r->logins++;
        else if( e == SESSION_RECONNECT_NOW )
            GameCore_RetryLogin(r->core);
        else
        {
            if( e != SESSION_LOGIN_FAILED )
                GameCore_CancelLogin(r->core);
            CHECK(r->lost_count < 8);
            r->lost[r->lost_count++] = e;
        }
    while( Session_TakePacket(r->session, &packet) )
    {
        bool const logout = packet.packet_type == PKT_NAME_LOGOUT ||
                            packet.packet_type == PKT_NAME_LOGOUT_WITHREASON ||
                            packet.packet_type == PKT_NAME_LOGOUT_TRANSFER;

        note(r, packet.packet_type);
        if( logout && r->logout_later )
        {
            r->logout = packet;
            continue;
        }
        if( logout )
            Session_HandleLogoutPacket(r->session, &packet);
        gameproto_free(&packet);
    }
    if( r->open )
    {
        r->cut++;
        r->open = false;
    }
    run_tasks(r);
}

static void
frame(
    struct Rig* r,
    int bytes)
{
    serve(&r->server);
    server_give(&r->server, bytes);
    Session_AdvanceToCycle(r->session, r->cycle++);
    take(r);
}

static void
frames(
    struct Rig* r,
    int count)
{
    for( int i = 0; i < count; i++ )
        frame(r, 1 << 30);
}

static struct Rig*
rig_logged_in(void)
{
    struct Rig* r = rig_new(MANIFEST);

    log_in(r);
    frames(r, 3);
    CHECK(r->logins == 1);
    CHECK(r->count == 1);
    CHECK(r->names[0] == PKT_NAME_UPDATE_PID); /* the login's answer names the player */
    CHECK(Session_IsInGame(r->session));
    r->count = r->outside = 0;
    return r;
}

static int
last_taken(struct Rig const* r)
{
    return r->count > 0 ? r->names[r->count - 1] : -1;
}

/* A tick of the recording that opens, and has at least `packets` packets. */
static int
a_tick(
    int from,
    int packets)
{
    for( int tick = from; tick < g_rec.tick_count; tick++ )
        if( tick_start(tick + 1) - tick_start(tick) >= packets )
            for( int i = tick_start(tick); i < tick_start(tick + 1) - 1; i++ )
                if( gameproto_packet_latches(frame_name(i)) )
                    return tick;
    CHECK(!"the recording has such a tick");
    return -1;
}

/* ---- the login ---- */

static void
test_login(void)
{
    struct Rig* r = rig_new(MANIFEST);

    frames(r, 5);
    CHECK(r->server.connects == 0);
    CHECK(r->count == 0);
    CHECK(Session_GetServerInfo(r->session)->pid == -1);
    log_in(r);
    for( int i = 0; i < 9 + 36; i++ ) /* the answers: a session id, and OK */
    {
        CHECK(r->logins == 0);
        CHECK(!Session_IsInGame(r->session));
        frame(r, 1);
    }
    CHECK(r->logins == 1);
    CHECK(r->server.logged_in_as == 16);
    CHECK(r->lost_count == 0);
    CHECK(Session_IsInGame(r->session));
    CHECK(Session_Player(r->session).slot == g_rec.local_player_index);
    rig_free(r);

    /* The login's answer and the first tick in one read. */
    r = rig_new(MANIFEST);
    log_in(r);
    frames(r, 1);
    serve(&r->server);
    CHECK(r->logins == 0);
    send_tick(&r->server, 0);
    frame(r, 1 << 30);
    CHECK(r->logins == 1);
    CHECK(r->ends == 1);
    CHECK(r->cut == 0);
    rig_free(r);
    OK("the login: a byte in a frame, and its answer with the first tick in one read");
}

static void
test_refused(void)
{
    struct Rig* r = rig_new(MANIFEST);
    uint8_t const invalid = 3;

    log_in(r);
    frames(r, 1);
    send_bytes(&r->server, &invalid, 1);
    server_give(&r->server, 1);
    take(r);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_LOGIN_FAILED);
    CHECK(Session_LoginReply(r->session) == 3);
    log_in(r);
    link_status(&r->server, TORIRS_NET_STATUS_FAILED);
    frames(r, 1000);
    CHECK(r->lost_count == 2);
    CHECK(r->lost[1] == SESSION_LOGIN_FAILED);
    CHECK(Session_LoginReply(r->session) == SESSION_REPLY_NO_CONNECTION);
    CHECK(r->logins == 0);
    rig_free(r);
    OK("a refused login, and one that nobody answers: told once each, and not dialled again");
}

/* ---- the whole recording ---- */

/* The recording's packets, all, in order. */
static void
check_all_came(struct Rig const* r)
{
    int at = 0;

    for( int i = 0; i < g_rec.frame_count; i++ )
    {
        if( frame_name(i) == PKT_NAME_NONE )
            continue;
        CHECK(at < r->count);
        if( r->names[at] != (int)frame_name(i) )
        {
            printf("FAIL packet %d: got %d, want %d\n", i, r->names[at], frame_name(i));
            exit(1);
        }
        at++;
    }
    CHECK(at == r->count);
    CHECK(r->ends == g_rec.tick_count);
}

/* A frame after every piece; the clock stands, so the backstop has no say. `piece` 0: of any
 * size. */
static void
test_pieces(
    int piece,
    char const* what)
{
    struct Rig* r = rig_logged_in();
    int takes = 0;

    srand(1);
    for( int i = 0; i < g_rec.frame_count; i++ )
        send_frame(&r->server, i);
    while( server_waiting(&r->server) > 0 )
    {
        server_give(&r->server, piece ? piece : 1 + rand() % (rand() % 8 ? 40 : 4000));
        take(r);
        takes++;
    }
    /* A recording may stop inside a tick. */
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    CHECK(r->cut == 0);
    take(r);
    CHECK(r->cut <= 1);
    check_all_came(r);
    OK("  %s: %d packets, %d ticks, in %d frames; none half", what, r->count, r->ends, takes);
    rig_free(r);
}

struct Counts
{
    int packets;
    int outside;
    int ticks;
    int opened;
    int backstops;
    /* How long the opened ones stood open, by the recording's clock. */
    int over_0ms, over_20ms, over_100ms, over_600ms;
    int longest_ms;
};

static void
count_open_times(struct Counts* c)
{
    bool open = false;
    int from = 0;

    for( int i = 0; i < g_rec.frame_count; i++ )
    {
        int const t = (int)g_rec.frames[i].t_ms;

        if( !open && gameproto_packet_latches(frame_name(i)) )
        {
            open = true;
            from = t;
        }
        if( !open || frame_name(i) != PKT_NAME_SERVER_TICK_END )
            continue;
        open = false;
        c->over_0ms += t - from > 0;
        c->over_20ms += t - from > 20;
        c->over_100ms += t - from > 100;
        c->over_600ms += t - from > 600;
        if( t - from > c->longest_ms )
            c->longest_ms = t - from;
    }
}

/* On the recording's own clock. */
static void
test_own_clock(struct Counts* total)
{
    struct Rig* r = rig_logged_in();
    uint64_t const began = r->cycle;
    int next = 0;

    while( next < g_rec.frame_count )
    {
        for( ; next < g_rec.frame_count && g_rec.frames[next].t_ms <= (r->cycle - began) * 20;
             next++ )
            send_frame(&r->server, next);
        frames(r, 1);
    }
    /* Inside a tick at the recording's end, which is no backstop. */
    total->backstops += r->cut;
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    take(r);
    check_all_came(r);
    total->packets += r->count;
    total->outside += r->outside;
    total->ticks += r->ends;
    total->opened += r->opened;
    count_open_times(total);
    OK("  its own clock: %d of %d packets outside a tick, %d of %d ticks opened, %d backstops",
       r->outside,
       r->count,
       r->opened,
       r->ends,
       total->backstops);
    rig_free(r);
}

/* ---- one tick ---- */

static void
test_many_frames(void)
{
    struct Rig* r = rig_logged_in();
    int const tick = a_tick(1, 12);
    int const from = tick_start(tick);
    int const to = tick_start(tick + 1);
    int opens = from;
    int stood = 0;

    while( !gameproto_packet_latches(frame_name(opens)) )
        opens++;
    for( int i = from; i < to; i++ )
    {
        int sent;

        send_frame(&r->server, i);
        sent = server_waiting(&r->server);
        frame(r, sent - 1); /* its last byte in the next frame, 25 at most */
        if( i - from >= 24 )
            server_give(&r->server, 1);
        else
            frame(r, 1);
        if( i < opens )
            CHECK(r->count == i - from + 1);
        else if( i < to - 1 )
        {
            CHECK(r->count == opens - from);
            stood++;
        }
        if( stood == 13 ) /* 26 frames: the backstop is not to come */
        {
            for( i++; i < to; i++ )
                send_frame(&r->server, i);
            frames(r, 1);
        }
    }
    CHECK(stood > 3);
    CHECK(r->count == to - from);
    CHECK(r->cut == 0);
    CHECK(r->ends == 1);
    rig_free(r);
    OK("a tick over many frames: before it opens each packet at once, then none for %d packets, "
       "then all",
       stood);
}

/* The server says that so many bytes belong together. No tick is open. */
static void
test_group(void)
{
    struct Rig* r = rig_logged_in();
    enum GameProtoPktName const member = PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS;
    struct GameProtoRevTable const* rev = Session_Network(r->session)->rev;
    int const size = 1 + rev->packetin_size(rev->packetin_wire(member));

    CHECK(rev->packetin_wire(member) < 0x80);
    send_named(&r->server, PKT_NAME_PACKET_GROUP_START, 0, 2 * size);
    send_named(&r->server, member, 0, 0);
    frames(r, 1);
    CHECK(r->count == 0);
    send_named(&r->server, member, 0, 0);
    frames(r, 1);
    CHECK(r->count == 3);
    rig_free(r);
    OK("a PACKET_GROUP: none of it until all is here");
}

static void
test_big_tick(void)
{
    struct Rig* r = rig_logged_in();
    int const varps = 200000;

    for( int i = 0; i < varps; i++ )
        send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    frame(r, 1 << 30);
    CHECK(r->count == 0);
    send_named(&r->server, PKT_NAME_SERVER_TICK_END, 0, 0);
    frame(r, 1 << 30);
    CHECK(r->count == varps + 1);
    CHECK(r->ends == 1);
    CHECK(r->cut == 0);
    rig_free(r);
    OK("a tick of %d packets, in one frame", varps);
}

static void
test_backstop(void)
{
    struct Rig* r = rig_logged_in();

    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    send_named(&r->server, PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS, 0, 0);
    frames(r, 29);
    CHECK(r->count == 0);
    frames(r, 1);
    CHECK(r->count == 2);
    CHECK(r->cut == 1);
    /* What is late of it: one more that opens, and the end. */
    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    frames(r, 1);
    CHECK(r->count == 2);
    send_named(&r->server, PKT_NAME_SERVER_TICK_END, 0, 0);
    frames(r, 1);
    CHECK(r->count == 4);
    CHECK(r->cut == 1);
    CHECK(Session_IsInGame(r->session));
    rig_free(r);
    OK("the backstop: a tick without an end goes in its 30th cycle");
}

/* A revision that sends no SERVER_TICK_END: rs289, with its own login. */
static void
test_no_tick_ends(void)
{
    struct Rig* r = rig_new("manifests/manifest_rs289lc.ini");
    uint8_t const seed[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    uint8_t const ok[3] = { 2, 0, 1 };

    CHECK(Session_Network(r->session)->rev->packetin_wire(PKT_NAME_SERVER_TICK_END) < 0);
    log_in(r);
    serve(&r->server); /* the answer to the hello */
    send_bytes(&r->server, seed, (int)sizeof(seed));
    frames(r, 1);
    r->server.logged_in_as = 16; /* its request is another one: `serve` need not read it */
    start_ciphers(&r->server);
    send_bytes(&r->server, ok, (int)sizeof(ok));
    frames(r, 1);
    CHECK(Session_IsInGame(r->session));
    CHECK(r->logins == 1);
    r->count = 0;
    for( int i = 1; i <= 3; i++ )
    {
        send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
        frame(r, 1 << 30);
        CHECK(r->count == i);
    }
    rig_free(r);
    OK("a revision without tick ends: each packet at once");
}

/* ---- the end of a session ---- */

static void
test_server_logout(void)
{
    struct Rig* r = rig_logged_in();
    int const tick = a_tick(1, 5);
    int taken;

    Session_GetServerInfo(r->session)->pid = 7;
    RS_SessionInfo_SetRebootTimer(&Session_GetServerInfo(r->session)->info, 100, 30);
    /* Inside a tick, with a tick behind it and the close, all in one read. */
    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    send_named(&r->server, PKT_NAME_LOGOUT, 0, 0);
    send_tick(&r->server, tick);
    server_give(&r->server, 1 << 30);
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    r->logout_later = true;
    frames(r, 1);
    CHECK(r->count == 2);
    frames(r, 999);
    CHECK(r->count == 2);
    CHECK(last_taken(r) == PKT_NAME_LOGOUT);
    CHECK(r->cut == 0);
    CHECK(r->lost_count == 0);
    CHECK(Session_GetServerInfo(r->session)->info.reboot_timer == 3000 - 1000);
    Session_HandleLogoutPacket(r->session, &r->logout);
    frames(r, 1000);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_LOGGED_OUT);
    CHECK(r->count == 2);
    CHECK(r->server.connects == 1);
    CHECK(Session_GetServerInfo(r->session)->pid == -1);
    CHECK(Session_GetServerInfo(r->session)->info.reboot_timer == 0);
    OK("LOGOUT inside a tick, a tick and the close behind it: nothing behind it comes, no redial, "
       "all forgotten");

    r->logout_later = false;
    for( int reason = 0; reason < 3; reason++ )
    {
        static enum SessionEvent const want[3] = { SESSION_LOGGED_OUT,
                                                   SESSION_KICKED,
                                                   SESSION_SERVER_UPDATING };

        log_in(r);
        frames(r, 3);
        CHECK(Session_IsInGame(r->session));
        taken = r->count;
        send_tick(&r->server, tick);
        send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
        send_named(&r->server, PKT_NAME_LOGOUT_WITHREASON, reason, 0);
        send_tick(&r->server, tick);
        /* Bytes of the tick behind it come later too. */
        frame(r, server_waiting(&r->server) - 3);
        CHECK(!Session_IsInGame(r->session)); /* it did not wait for the end of the tick it is in */
        frames(r, 10);
        CHECK(r->count == taken + tick_start(tick + 1) - tick_start(tick) + 2);
        CHECK(last_taken(r) == PKT_NAME_LOGOUT_WITHREASON);
        CHECK(r->lost[r->lost_count - 1] == want[reason]);
    }
    CHECK(r->lost_count == 4);
    CHECK(r->server.connects == 4);
    rig_free(r);
    OK("LOGOUT_WITHREASON behind a whole tick: logged out, kicked, updating");
}

static void
test_hop(void)
{
    struct Rig* r = rig_logged_in();
    int const opcode = Session_Network(r->session)->rev->packetin_wire(PKT_NAME_LOGOUT_TRANSFER);
    uint8_t const world[] = { 'w', '3', 0, 1, 45, 0, 0, 0, 0 };

    send_packet(&r->server, opcode, world, (int)sizeof(world));
    frames(r, 6);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_WORLD_HOP);
    CHECK(r->server.connects == 2);
    CHECK(r->server.logged_in_as == 16);
    CHECK(r->logins == 2);
    CHECK(Session_IsInGame(r->session));
    rig_free(r);
    OK("LOGOUT_TRANSFER: a new login, with the password");
}

static void
test_player_logout(void)
{
    struct Rig* r = rig_logged_in();

    Session_Logout(r->session);
    frames(r, 249);
    CHECK(Session_IsInGame(r->session));
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    frames(r, 200);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_LOGGED_OUT);
    CHECK(r->server.connects == 1);

    log_in(r);
    frames(r, 3);
    Session_Logout(r->session);
    frames(r, 251);
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    frames(r, 1);
    CHECK(r->lost_count == 2);
    CHECK(r->lost[1] == SESSION_CONNECTION_LOST);

    /* While it dials: there is nobody to ask. */
    Session_Logout(r->session);
    frames(r, 1000);
    CHECK(r->lost_count == 3);
    CHECK(r->lost[2] == SESSION_LOGGED_OUT);
    CHECK(!Session_IsReconnecting(r->session));
    CHECK(r->server.connects == 2);
    rig_free(r);
    OK("the player's logout: a close within 5 s is the answer, a later one is a lost link");
}

/* ---- the link ---- */

static void
test_closed_in_tick(void)
{
    struct Rig* r = rig_logged_in();
    int const tick = a_tick(1, 5);

    Session_GetServerInfo(r->session)->pid = 7;
    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    send_named(&r->server, PKT_NAME_VARP_SMALL, 0, 0);
    frame(r, server_waiting(&r->server) - 1); /* the third is not all here */
    CHECK(r->count == 0);
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    frame(r, 0);
    CHECK(r->count == 2);
    CHECK(r->lost_count == 0);
    frame(r, 0);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_CONNECTION_LOST);
    CHECK(Session_IsReconnecting(r->session));
    CHECK(Session_GetServerInfo(r->session)->pid == 7);
    frames(r, 5);
    CHECK(r->server.connects == 2);
    CHECK(r->server.logged_in_as == 18);
    CHECK(r->logins == 2);
    CHECK(!Session_IsReconnecting(r->session));
    r->count = r->ends = r->cut = 0;
    send_tick(&r->server, tick);
    frames(r, 1);
    CHECK(r->ends == 1);
    CHECK(r->count == tick_start(tick + 1) - tick_start(tick));
    CHECK(r->cut == 0);
    rig_free(r);
    OK("closed inside a tick: what came is handed over, then the link is lost and taken up again; "
       "a whole tick on it");
}

static void
test_silence(void)
{
    struct Rig* r = rig_logged_in();
    int keepalives;

    Session_Network(r->session)->peer_remote = 1;
    send_tick(&r->server, 0);
    frames(r, 1);
    r->server.sent_in_game = 0;
    frames(r, NET_LINK_TIMEOUT_MS / 20 - 1);
    CHECK(r->lost_count == 0);
    CHECK(r->server.sent_in_game >= 14); /* 749 cycles, one in 50 */
    CHECK(r->server.sent_in_game <= 15);
    frames(r, 1);
    CHECK(r->lost_count == 1);
    CHECK(r->lost[0] == SESSION_CONNECTION_LOST);
    keepalives = r->server.sent_in_game;
    frames(r, 5);
    CHECK(r->server.logged_in_as == 18);
    CHECK(r->logins == 2);
    OK("15 s of silence: %d keepalives, then the link is lost and taken up again", keepalives);

    /* Nobody answers any more. */
    link_status(&r->server, TORIRS_NET_STATUS_FAILED);
    r->server.connects = 0;
    for( int i = 0; i < 1000; i++ )
    {
        struct ToriRS_CmdHeader header;
        static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

        Session_AdvanceToCycle(r->session, r->cycle++);
        take(r);
        while( ToriRS_Network_PopOut(Session_Network(r->session), &header, payload) )
            if( header.type == TORIRS_NET_OUT_CONNECT )
            {
                r->server.connects++;
                link_status(&r->server, TORIRS_NET_STATUS_FAILED);
            }
    }
    CHECK(r->lost_count == 3);
    CHECK(r->lost[1] == SESSION_CONNECTION_LOST);
    CHECK(r->lost[2] == SESSION_RECONNECT_FAILED);
    CHECK(r->server.connects == NET_LINK_RECONNECT_MAX_ATTEMPTS);
    CHECK(!Session_IsReconnecting(r->session));
    rig_free(r);
    OK("no server: %d attempts, then it gives up", NET_LINK_RECONNECT_MAX_ATTEMPTS);
}

static void
test_slept(void)
{
    struct Rig* r = rig_logged_in();

    Session_Network(r->session)->peer_remote = 1;
    send_tick(&r->server, 0);
    frames(r, 5);
    r->server.sent_in_game = 0;
    Session_AddSleepTime(r->session, 60000);
    frames(r, 2);
    CHECK(r->server.sent_in_game == 1);
    frames(r, NET_LINK_WAKE_ANSWER_MS / 20 - 2);
    CHECK(r->lost_count == 0);
    frames(r, 1);
    CHECK(r->lost_count == 1);
    rig_free(r);
    OK("back from sleep: the server is asked at once, and has 5 s to answer");
}

int
main(void)
{
    struct Counts total = { 0 };
    int recordings = 0;

    ToriMem_Init();
    ToriMem_InstallAll();
    setvbuf(stdout, NULL, _IOLBF, 0);
    for( ; recording_open(recordings); recordings++ )
    {
        OK("recording %d, revision %d, %d s:",
           recordings + 1,
           g_rec.revision,
           (int)(g_rec.duration_ms / 1000));
        test_pieces(1, "one byte");
        test_pieces(0, "pieces of any size");
        test_pieces(1 << 30, "all at once");
        test_own_clock(&total);
        RsproxRecording_Free(&g_rec);
    }
    OK("%d recordings: %d packets, %d outside a tick; %d ticks, %d of them opened",
       recordings,
       total.packets,
       total.outside,
       total.ticks,
       total.opened);
    OK("open for more than 0 ms %d, 20 ms %d, 100 ms %d, 600 ms %d; the longest %d ms; backstops "
       "%d",
       total.over_0ms,
       total.over_20ms,
       total.over_100ms,
       total.over_600ms,
       total.longest_ms,
       total.backstops);

    CHECK(recording_open(0));
    test_login();
    test_refused();
    test_many_frames();
    test_group();
    test_big_tick();
    test_backstop();
    test_no_tick_ends();
    test_server_logout();
    test_hop();
    test_player_logout();
    test_closed_in_tick();
    test_silence();
    test_slept();
    RsproxRecording_Free(&g_rec);
    ToriMem_Shutdown();
    printf("session_test: PASS\n");
    return 0;
}
