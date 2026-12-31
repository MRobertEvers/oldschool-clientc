/*
 * What packets do to the game, where no recording says it: the game as it is, with the real cache,
 * against a server of this file's own that sends a real recording's ticks, breaks off, says goodbye
 * and begins anew.
 */
#include "compare/digest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_player_ops.h"
#include "game/rs_player_stats.h"
#include "game/rs_social.h"
#include "game/world_changes.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "platform/platform_x_io.h"
#include "playerdata/friends.h"
#include "playerdata/inventories.h"
#include "playerdata/menu_options.h"
#include "playerdata/player_data.h"
#include "playerdata/stats.h"
#include "playerdata/variables.h"
#include "scheduler/game_core_scheduler.h"
#include "session/packet_names.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"
#include "varp/varp_manager.h"
#include <toridraw_model.h>

#include <rscache.h>

static struct PlatformX_IO* g_px;

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

static struct GameHost g_host = { .now_us = no_clock };

static struct Revision* g_revision; /* of all the games here */

/* ---- a game and its server ---- */

struct Rig
{
    struct GameCore* core;
    struct Server server;
    int frame;
};

/* What waits at the server comes at the top of the frame, as over the bus. */
static void
frame(struct Rig* r)
{
    uint64_t const at = 1 + (uint64_t)r->frame++ * 20000;

    serve(&r->server);
    server_give(&r->server, server_waiting(&r->server));
    run_frame(r->core, at, at + 20000);
}

static void
frames(
    struct Rig* r,
    int count)
{
    while( count-- > 0 )
        frame(r);
}

static struct Rig*
rig_logged_in(void)
{
    static struct Rig r;
    struct GameConfig const config = {
        .revision = g_revision,
        .user = "replay",
        .password = "replay",
        .canvas_width = 765,
        .canvas_height = 503,
        .frame_locked = true,
    };

    memset(&r, 0, sizeof(r));
    r.core = GameCore_New(&config, &g_host);
    server_start(&r.server, r.core);
    for( int i = 0; i < 400 && !Session_IsInGame(r.core->session); i++ )
        frame(&r);
    CHECK(Session_IsInGame(r.core->session));
    CHECK(!r.core->starting);
    CHECK(r.server.connects == 1);
    return &r;
}

static void
rig_free(struct Rig* r)
{
    free_game(r->core);
    server_stop(&r->server);
}

struct State
{
    uint64_t varps;
    uint64_t invs;
    uint64_t stats;
};

static struct State
state_of(struct GameCore const* core)
{
    return (struct State){ Digest_Varps(PlayerData_GetVarps(core->player_data), NULL),
                           Digest_Invs(PlayerData_GetInventories(core->player_data), NULL),
                           Digest_Stats(PlayerData_GetStats(core->player_data), NULL) };
}

static bool
same(
    struct State a,
    struct State b)
{
    return a.varps == b.varps && a.invs == b.invs && a.stats == b.stats;
}

/* ---- one packet, made here ---- */

/* It is a Task on the main strand like any other; the packet's strings and lists are the Task's to
 * free. */
static void
post(
    struct Rig* r,
    struct RevPacket packet)
{
    Strand_PostTask(r->core->main_strand, CreateTask_Packet(r->core, &packet));
    Strand_RunAll(r->core->main_strand);
    CHECK(Strand_CountTasks(r->core->main_strand) == 0);
}

static char*
text(char const* words)
{
    size_t const bytes = strlen(words) + 1;
    char* const copy = ToriMem_Calloc(ToriMem_Net(), 1, bytes);

    memcpy(copy, words, bytes);
    return copy;
}

static void
post_friend(
    struct Rig* r,
    char const* name,
    int world)
{
    struct RevPacket packet = { .packet_type = PKT_NAME_UPDATE_FRIENDLIST,
                                ._update_friendlist = { .count = 1 } };
    struct PktUpdateFriendListEntry* const entry = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*entry));

    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->world = world;
    packet._update_friendlist.entries = entry;
    post(r, packet);
}

static void
post_line(
    struct Rig* r,
    char const* from,
    char const* words)
{
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_MESSAGE_GAME,
            ._message_game = {
                              .type = 0, .name = from ? text(from) : NULL, .text = text(words) }
    });
}

/* A varp and an inventory that no recording here names. */
#define VARP 300
#define INV 620

static void
test_each_kind(void)
{
    struct Rig* const r = rig_logged_in();
    struct GameCore* const core = r->core;
    struct VarPManager* const varps = PlayerData_GetV3Data(core->player_data).varps;
    int const lines = core->chat_box.lines.message_count;
    int objs[] = { 995, -1, 4151 };
    int counts[] = { 1000, 0, 1 };

    CHECK(VarPManager_Slot(varps, VARP) >= 0);
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_VARP_SMALL, ._varp_small = { VARP, -5 }
    });
    CHECK(VarPManager_GetVarp(varps, VARP) == -5);
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_VARP_LARGE, ._varp_large = { VARP, 123456 }
    });
    CHECK(VarPManager_GetVarp(varps, VARP) == 123456);
    VarPManager_SetVarpOptimistic(
        varps, VARP, 9); /* a script's, that the server does not take up */
    post(r, (struct RevPacket){ .packet_type = PKT_NAME_VARP_SYNC });
    CHECK(VarPManager_GetVarp(varps, VARP) == 123456);
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_VARP_LONG, ._varp_long = { VARP, 5000000000ll }
    });
    CHECK(VarPManager_GetVarpLong(varps, VARP) == 5000000000ll);
    post(r, (struct RevPacket){ .packet_type = PKT_NAME_VARP_RESET });
    CHECK(VarPManager_GetVarp(varps, VARP) == 0);
    CHECK(VarPManager_GetVarpLong(varps, VARP) == 0);
    OK("varps: small, large, long, back to the server's, all to 0");

    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_UPDATE_STAT, ._update_stat = { 3, 1154, 7 }
    });
    CHECK(PlayerData_GetStats(core->player_data)->xp[3] == 1154);
    CHECK(PlayerData_GetStats(core->player_data)->base_level[3] == 10);
    CHECK(PlayerData_GetStats(core->player_data)->current_level[3] == 7);
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_UPDATE_STAT, ._update_stat = { 200, 1, 1 }
    });
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_UPDATE_RUNENERGY, ._update_run_energy = { 63, 6312 }
    });
    post(
        r,
        (struct RevPacket){ .packet_type = PKT_NAME_UPDATE_RUNWEIGHT,
                            ._update_runweight = { -4 } });
    CHECK(PlayerData_GetStats(core->player_data)->run_energy == 63);
    CHECK(PlayerData_GetStats(core->player_data)->run_energy_raw == 6312);
    CHECK(PlayerData_GetStats(core->player_data)->run_weight == -4);
    OK("stats: a level by its experience, energy, weight; a skill that is none changes nothing");

    {
        struct RevPacket full = {
            .packet_type = PKT_NAME_UPDATE_INV_FULL, ._update_inv_full = { 7, INV, 3, NULL, NULL }
        };
        struct RevPacket slots = {
            .packet_type = PKT_NAME_UPDATE_INV_PARTIAL,
            ._update_inv_partial = { .component_id = 7, .inv_id = INV, .count = 1 }
        };

        full._update_inv_full.obj_ids =
            memcpy(ToriMem_Calloc(ToriMem_Net(), 3, sizeof(int)), objs, sizeof(objs));
        full._update_inv_full.obj_counts =
            memcpy(ToriMem_Calloc(ToriMem_Net(), 3, sizeof(int)), counts, sizeof(counts));
        post(r, full);
        CHECK(InvManager_Size(PlayerData_GetInventories(core->player_data), INV) == 3);
        CHECK(InvManager_GetObj(PlayerData_GetInventories(core->player_data), INV, 0) == 995);
        CHECK(InvManager_GetNum(PlayerData_GetInventories(core->player_data), INV, 0) == 1000);
        CHECK(!InvManager_FindContainer(
            PlayerData_GetInventories(core->player_data),
            7)); /* the component: only for the client of 2013 */
        slots._update_inv_partial.entries =
            ToriMem_Calloc(ToriMem_Net(), 1, sizeof(struct PktUpdateInvPartialEntry));
        slots._update_inv_partial.entries[0] = (struct PktUpdateInvPartialEntry){ 5, 526, 2 };
        post(r, slots);
        CHECK(InvManager_Size(PlayerData_GetInventories(core->player_data), INV) == 6);
        CHECK(InvManager_GetObj(PlayerData_GetInventories(core->player_data), INV, 5) == 526);
        CHECK(InvManager_GetObj(PlayerData_GetInventories(core->player_data), INV, 2) == 4151);
        post(
            r,
            (struct RevPacket){
                .packet_type = PKT_NAME_UPDATE_INV_STOP_TRANSMIT,
                ._update_inv_stop_transmit = { 7, INV }
        });
        CHECK(InvManager_Total(PlayerData_GetInventories(core->player_data), INV, 4151) == 0);
    }
    OK("inventories: whole, one slot past the end, emptied");

    post_friend(r, "Zezima", 301);
    post_friend(r, "Zezima", 0);
    CHECK(PlayerData_GetFriends(core->player_data)->friend_count == 1);
    CHECK(PlayerData_IsFriend(core->player_data, "zezima"));
    post_line(r, NULL, "Welcome.");
    CHECK(core->chat_box.lines.message_count == lines + 1);
    PlayerData_AddIgnored2004(core->player_data, "Nuisance");
    post_line(r, "Nuisance", "Buy my things.");
    CHECK(core->chat_box.lines.message_count == lines + 1);
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_CHAT_FILTER_SETTINGS, ._chat_filter_settings = { 2, -1, 1 }
    });
    CHECK(PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PUBLIC) == 2);
    CHECK(PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_PRIVATE) == 0);
    CHECK(PlayerData_GetChatFilter(core->player_data, RS_UI_CHAT_FILTER_TRADE) == 1);
    OK("friends and chat: one entry a friend, no line of an ignored player, a filter not sent "
       "stays");

    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_UPDATE_PID, ._update_pid = { 77, 0 }
    });
    post(
        r,
        (struct RevPacket){ .packet_type = PKT_NAME_UPDATE_REBOOT_TIMER,
                            ._update_reboot_timer = { 10 } });
    post(r, (struct RevPacket){ .packet_type = PKT_NAME_SITE_SETTINGS, ._text = { text("abc") } });
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_SET_PLAYER_OP,
            ._set_player_op = { .slot = 3, .primary = 1, .text = text("Trade with") }
    });
    CHECK(Session_GetServerInfo(core->session)->pid == 77);
    CHECK(Session_GetServerInfo(core->session)->info.reboot_timer == 300);
    CHECK(strcmp(Session_GetServerInfo(core->session)->info.site_settings, "abc") == 0);
    CHECK(strcmp(PlayerData_GetPlayerOptions(core->player_data)->text[2], "Trade with") == 0);
    frame(r);
    CHECK(Session_GetServerInfo(core->session)->info.reboot_timer == 299);
    OK("the account: pid, 10 ticks to an update that count down, a string, an option of another "
       "player's menu");

    CHECK(!core->world_map.heatmap.is_on);
    post(
        r,
        (struct RevPacket){ .packet_type = PKT_NAME_SET_HEATMAP_ENABLED, ._int_value.value = 1 });
    CHECK(core->world_map.heatmap.is_on);
    post(r, (struct RevPacket){ .packet_type = PKT_NAME_SET_HEATMAP_ENABLED });
    CHECK(!core->world_map.heatmap.is_on);

    CHECK(core->unhandled_packets[PKT_NAME_DATA_LAND] == 0);
    post(r, (struct RevPacket){ .packet_type = PKT_NAME_DATA_LAND });
    CHECK(core->unhandled_packets[PKT_NAME_DATA_LAND] == 1);
    for( int name = 0; name < PKT_NAME_COUNT; name++ )
        CHECK(Session_GetPacketName(name)[0]);
    OK("what nobody takes is counted; each of the %d packets has a name", PKT_NAME_COUNT - 1);
    rig_free(r);
}

/* ---- the server's ticks, and the end of a session ---- */

#define TICKS 12 /* of the recording: with the first inventories and stats in them */

/* The state after each of the first ticks. */
static void
play(
    struct Rig* r,
    struct State after[TICKS])
{
    for( int tick = 0; tick < TICKS; tick++ )
    {
        int const ended = r->core->server_tick_count;

        send_tick(&r->server, tick);
        frame(r);
        CHECK(r->core->server_tick_count == ended + 1);
        after[tick] = state_of(r->core);
    }
}

static void
test_whole_ticks(void)
{
    struct Rig* const r = rig_logged_in();
    struct State whole[TICKS];
    struct State const none = state_of(r->core);
    struct Rig* pieces;
    int cut = 0;

    play(r, whole);
    CHECK(!same(whole[TICKS - 1], none));
    CHECK(whole[TICKS - 1].invs != none.invs);
    CHECK(whole[TICKS - 1].stats != none.stats);
    rig_free(r);

    pieces = rig_logged_in();
    for( int tick = 0; tick < TICKS; tick++ )
    {
        struct State const before = state_of(pieces->core);
        int const first = tick_start(tick);
        int const end = tick_start(tick + 1);

        for( int i = first; i < end; )
        {
            /* Not longer than Session waits for a tick's end. */
            for( int n = 0; n < (end - first + 19) / 20 && i < end; n++ )
                send_frame(&pieces->server, i++);
            frame(pieces);
            CHECK(same(state_of(pieces->core), i == end ? whole[tick] : before));
            cut++;
        }
    }
    OK("%d ticks over %d frames: each lands whole, in the frame of its end", TICKS, cut);
    rig_free(pieces);
}

static void
test_lost_in_tick(void)
{
    struct Rig* const r = rig_logged_in();
    struct GameCore* const core = r->core;
    struct State whole[TICKS];
    struct State again[TICKS];
    struct State before;

    play(r, whole);
    GameCore_SetVarp(core, VARP, 5);
    post_line(r, NULL, "before");
    before = state_of(core);
    /* Half a tick, and the link is gone. What came counts. */
    send_named(&r->server, PKT_NAME_UPDATE_RUNENERGY, 0x12, 0x34);
    frame(r);
    CHECK(PlayerData_GetStats(core->player_data)->run_energy_raw != 0x1234);
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    frame(r);
    CHECK(PlayerData_GetStats(core->player_data)->run_energy_raw == 0x1234);
    frame(r);
    CHECK(Session_IsReconnecting(core->session));
    CHECK(same(state_of(core), before));
    CHECK(core->chat_box.lines.message_count > 0);
    OK("a link lost in the middle of a tick: what came is done, and what the player has stays on "
       "the screen");

    for( int i = 0; i < 200 && !Session_IsInGame(core->session); i++ )
        frame(r);
    frame(r);
    CHECK(Session_IsInGame(core->session));
    CHECK(r->server.logged_in_as == 18);
    CHECK(PlayerData_GetInventories(core->player_data)->container_count == 0);
    CHECK(VarPManager_GetVarp(PlayerData_GetVarps(core->player_data), VARP) == 5);
    CHECK(state_of(core).stats == before.stats);
    CHECK(core->chat_box.lines.message_count > 0);
    play(r, again);
    CHECK(again[TICKS - 1].invs == whole[TICKS - 1].invs);
    CHECK(again[TICKS - 1].stats == whole[TICKS - 1].stats);
    OK("taken up again: only the inventories are forgotten, for they are sent anew; the ticks go "
       "on");
    rig_free(r);
}

static bool
nothing_left(struct GameCore* core)
{
    struct VarPManager const* const v = PlayerData_GetVarps(core->player_data);

    for( int i = 0; i < v->varp_count; i++ )
        if( v->var[i] || v->var_serv[i] )
            return false;
    return PlayerData_GetFriends(core->player_data)->friend_count == 0 &&
           PlayerData_GetFriends(core->player_data)->ignore_count == 0 &&
           core->chat_box.lines.message_count == 0 && !core->chat_box.lines.newest &&
           !PlayerData_GetPlayerOptions(core->player_data)->text[2][0] &&
           Session_GetServerInfo(core->session)->pid == -1;
}

/* What is left of one player would be the next one's. */
static void
fill(struct Rig* r)
{
    GameCore_SetVarp(r->core, VARP, 5);
    post_friend(r, "Zezima", 301);
    post_line(r, NULL, "hello");
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_UPDATE_PID, ._update_pid = { 77, 0 }
    });
    post(
        r,
        (struct RevPacket){
            .packet_type = PKT_NAME_SET_PLAYER_OP,
            ._set_player_op = { .slot = 3, .text = text("Follow") }
    });
    CHECK(!nothing_left(r->core));
}

static void
test_logout(void)
{
    struct Rig* const r = rig_logged_in();
    struct GameCore* const core = r->core;
    struct State first[TICKS];
    struct State second[TICKS];
    int varps;

    play(r, first);
    fill(r);
    varps = PlayerData_GetVarps(core->player_data)->varp_count;
    /* A tick that says goodbye, and one more behind it. */
    send_named(&r->server, PKT_NAME_UPDATE_RUNENERGY, 0x12, 0x34);
    send_packet(&r->server, core->protocol->packetin_wire(PKT_NAME_LOGOUT), NULL, 0);
    send_named(&r->server, PKT_NAME_UPDATE_RUNENERGY, 0x56, 0x78);
    frame(r);
    CHECK(!Session_IsInGame(core->session));
    CHECK(PlayerData_GetStats(core->player_data)->run_energy_raw == 0x1234);
    CHECK(nothing_left(core));
    CHECK(PlayerData_GetVarps(core->player_data)->varp_count == varps);
    frames(r, 500);
    CHECK(r->server.connects == 1);
    OK("LOGOUT: in its own frame all that the player had is gone; nothing behind it is read, "
       "nobody dials");

    GameCore_LogIn(core, "replay", "replay");
    for( int i = 0; i < 10 && !Session_IsInGame(core->session); i++ )
        frame(r);
    CHECK(Session_IsInGame(core->session));
    CHECK(r->server.logged_in_as == 16);
    play(r, second);
    for( int tick = 0; tick < TICKS; tick++ )
    {
        CHECK(second[tick].varps == first[tick].varps);
        CHECK(second[tick].invs == first[tick].invs);
    }
    CHECK(second[TICKS - 1].stats == first[TICKS - 1].stats);
    OK("and the next login begins like the first: %d ticks, the same varps and inventories after "
       "each",
       TICKS);
    rig_free(r);
}

static void
test_hop(void)
{
    struct Rig* const r = rig_logged_in();
    struct GameCore* const core = r->core;
    struct State first[TICKS];
    struct State second[TICKS];
    uint8_t const world[] = { 'w', '3', 0, 1, 45, 0, 0, 0, 0 };

    play(r, first);
    fill(r);
    send_packet(
        &r->server,
        core->protocol->packetin_wire(PKT_NAME_LOGOUT_TRANSFER),
        world,
        (int)sizeof(world));
    frame(r);
    CHECK(nothing_left(core));
    frames(r, 10);
    CHECK(Session_IsInGame(core->session));
    CHECK(r->server.connects == 2);
    CHECK(r->server.logged_in_as == 16);
    play(r, second);
    CHECK(same(first[TICKS - 1], second[TICKS - 1]));
    OK("LOGOUT_TRANSFER: the same is forgotten, and it logs in to the other world by itself");
    rig_free(r);
}

/* ---- a machine on which a login's step takes many frames ---- */

static uint64_t g_slow_us;

/* Whoever has so much time has used it up after one piece. */
static uint64_t
slow_clock(void* user)
{
    return g_slow_us += 11000;
}

static void
slow_frame(
    struct Server* server,
    struct GameCore* core)
{
    uint64_t const at = g_slow_us;

    serve(server);
    server_give(server, server_waiting(server));
    run_frame(core, at, at + 20000);
}

/* The map is ready before the packets of the login's first tick are done. So it is put in frames
 * later, behind them. `dropped`: and before that, nobody wants it any more. */
static void
test_map_in_slow_login(bool dropped)
{
    struct GameHost host = g_host;
    struct GameConfig const config = {
        .revision = g_revision,
        .user = "replay",
        .password = "replay",
        .canvas_width = 765,
        .canvas_height = 503,
    };
    struct GameCore* core;
    struct Server server;
    bool waited = false;
    int count = 0;

    host.now_us = slow_clock;
    core = GameCore_New(&config, &host);
    server_start(&server, core);
    for( int i = 0; i < 4000 && !Session_IsInGame(core->session); i++ )
        slow_frame(&server, core);
    CHECK(Session_IsInGame(core->session));
    send_tick(&server, 0);
    for( ; count < 20000 && (count < 5 || core->logging_in || core->map_tasks[0]); count++ )
    {
        struct ToriRS_Task const* const window = core->map_tasks[0];
        int const waiting = Strand_CountTasks(core->main_strand);

        slow_frame(&server, core);
        if( waited || !window || window != core->map_tasks[0] || core->painter_maps[0] ||
            !window->parked ||
            window->park.trigger != GameCoreScheduler_GetNextFrameTrigger(core->scheduler) )
            continue;
        CHECK(waiting > 1);
        waited = true;
        if( dropped )
            GameCore_CancelMapLoading(core, 0);
    }
    CHECK(waited);
    CHECK(!core->logging_in);
    CHECK((core->painter_maps[0] != NULL) == !dropped);
    OK("a slow login of %d frames: the map waits behind the packets%s",
       count,
       dropped ? ", and is dropped" : "");
    /* A client that is closed in the middle of a read of the cache leaves 1 KB of v3's. Not
     * here. */
    for( int i = 0; i < 6000 && GameCoreScheduler_CountTasks(core->scheduler) > 0; i++ )
        slow_frame(&server, core);
    free_game(core);
    server_stop(&server);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_MES", "0", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("packets: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    CHECK(recording_open(0));
    CHECK(g_rec.tick_count > TICKS);

    before = (long long)ToriMem_LiveTotal();
    g_revision = load_revision(MANIFEST);
    test_each_kind();
    test_whole_ticks();
    test_lost_in_tick();
    test_logout();
    test_hop();
    test_map_in_slow_login(false);
    test_map_in_slow_login(true);
    /* What the process keeps for the next model or archive. */
    ToriDraw_NormalsPoolDrain();
    Revision_Free(g_revision);
    ToriMem_PagePoolRelease();
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");

    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    printf("packets: PASS\n");
    return 0;
}
