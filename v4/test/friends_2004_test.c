/*
 * Friends in 2004: `make -C v4 test-old_friends`. A server tells of them, one by one; then the rows
 * of the real interface, their order and the lines in the chat box are those of the client of 2004
 * (Client.java, its UPDATE_FRIENDLIST and MESSAGE_PRIVATE). LostCity's own server says of nobody
 * that he is here, unless a second server for friends runs: so it is tested with packets of this
 * file.
 *
 * The cache: test/cache_2004.h.
 */
#include "chat/chat_box.h"
#include "configs/configs.h"
#include "game/chat_changes.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/player_names_2004.h"
#include "game/rs_clientcode.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/jbase37.h"
#include "net/net.h"
#include "net/rev/revpacket.h"
#include "playerdata/variables.h"
#include "ui/uitree.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

#include "test/game_2004.h"

enum
{
    HERE = 10, /* world 1 */
    THERE = 11
};

static void
run_one_frame(void)
{
    uint64_t const began = PlatformX_CollectInput(
        g_px, GameCore_CommandBus(g_core), GameCore_GetNetwork(g_core), GameCore_GetCycle(g_core));

    run_frame(g_core, began, began + 20000);
}

/* Until the game has gone a step on: it goes by the clock. */
static void
run_one_step(void)
{
    uint64_t const steps = g_core->step_count;

    while( g_core->step_count == steps )
        run_one_frame();
}

static void
hear_friend(
    char const* name,
    int world)
{
    struct PktUpdateFriendListEntry entry = { .world = world };
    struct RevPacket packet = { .packet_type = PKT_NAME_UPDATE_FRIENDLIST };

    snprintf(entry.name, sizeof(entry.name), "%s", name);
    packet._update_friendlist.count = 1;
    packet._update_friendlist.entries = &entry;
    GameCore_SetFriends(g_core, &packet);
}

/* The component in which the client writes this. */
static int32_t
find_row(int code)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int i = 0; i < tree->client_code.count; i++ )
        if( UITree_CompClientCode(tree, tree->client_code.slots[i]) == code )
            return tree->client_code.slots[i];
    CHECK(!"the cache has such a row");
    return -1;
}

static char const*
text_of(int code)
{
    char const* const text =
        UITree_CompRsText(Interface_GetTree(g_core->interface), find_row(code))->text;

    return text ? text : "";
}

static bool
row_says(
    int row,
    char const* name,
    char const* world)
{
    char const* const is = text_of(RS_CC_FRIENDS_START + row);
    char const* const at = text_of(RS_CC_FRIENDS_UPDATE_START + row);

    if( strcmp(is, name) == 0 && strcmp(at, world) == 0 )
        return true;
    printf("     row %d: \"%s\" \"%s\"\n", row, is, at);
    return false;
}

static bool
last_line_is(
    int type,
    char const* who,
    char const* text)
{
    struct RS_ChatMessage const* last = NULL;

    for( int i = 0; i < g_core->chat_box.lines.message_count; i++ )
        if( !last || g_core->chat_box.lines.messages[i].serial > last->serial )
            last = &g_core->chat_box.lines.messages[i];
    if( last && last->type == type && strcmp(last->sender, who) == 0 &&
        strcmp(last->text, text) == 0 )
        return true;
    printf(
        "     the last line: %d \"%s\" \"%s\"\n",
        last ? last->type : -1,
        last ? last->sender : "",
        last ? last->text : "");
    return false;
}

static void
test_rows(void)
{
    hear_friend("Late Riser", 0);
    hear_friend("Bob Smith", THERE);
    hear_friend("Ann", HERE);
    run_one_step();
    CHECK(row_says(0, "Ann", "@gre@World-1"));
    CHECK(row_says(1, "Bob Smith", "@yel@World-2"));
    CHECK(row_says(2, "Late Riser", "@red@Offline"));
    CHECK(row_says(3, "", ""));
    CHECK(g_core->chat_box.lines.message_count == 0);
    printf(
        "ok   who is on this world comes first, then who is on another; a new friend says "
        "nothing\n");
}

static void
test_who_came(void)
{
    hear_friend("Late Riser", HERE);
    CHECK(last_line_is(RS_CHAT_TYPE_PRIVATE_SYSTEM, "", "Late Riser has logged in."));
    hear_friend("Ann", 0);
    CHECK(last_line_is(RS_CHAT_TYPE_PRIVATE_SYSTEM, "", "Ann has logged out."));
    hear_friend("Ann", 0);
    CHECK(g_core->chat_box.lines.message_count == 2);
    run_one_step();
    CHECK(row_says(0, "Late Riser", "@gre@World-1"));
    CHECK(row_says(1, "Bob Smith", "@yel@World-2"));
    CHECK(row_says(2, "Ann", "@red@Offline"));
    /* He is back before Old School would have said that he had left. */
    hear_friend("Ann", HERE);
    CHECK(last_line_is(RS_CHAT_TYPE_PRIVATE_SYSTEM, "", "Ann has logged in."));
    CHECK(g_core->chat_box.lines.message_count == 3);
    printf("ok   who comes and who goes is said at once, and once\n");
}

/* However large the window is, the frame of 2004 is not: the picture is scaled. */
static void
test_window(void)
{
    static int const k_windows[][2] = {
        { 765,  503  },
        { 1530, 1006 },
        { 1300, 900  },
        { 400,  300  }
    };

    for( size_t i = 0; i < sizeof(k_windows) / sizeof(k_windows[0]); i++ )
    {
        GameCore_SetWindowSize(g_core, k_windows[i][0], k_windows[i][1]);
        CHECK(g_core->picture.window_is_fixed);
        CHECK(g_core->config.canvas_width == 765);
        CHECK(g_core->config.canvas_height == 503);
    }
    printf("ok   in a window of any size the canvas is 765x503\n");
}

static bool
chat_box_shows(char const* text)
{
    struct UIChatView const* const view = &g_core->chat_box.view;

    for( int i = 0; i < view->line_count; i++ )
        for( int j = 0; j < view->lines[i].span_count; j++ )
            if( strcmp(view->lines[i].spans[j].text, text) == 0 )
                return true;
    return false;
}

/* The varp that the client reads as one of its settings. */
static void
set_varp_with_code(
    int code,
    int value)
{
    int varp = 0;

    while( PlayerData_GetVarpClientCode(g_core->player_data, varp) != code )
        CHECK(++varp < 10000);
    GameCore_SetVarp(g_core, varp, value);
}

static void
test_letter(void)
{
    char text[] = "HELLO there. is it YOU";
    struct RevPacket packet = { .packet_type = PKT_NAME_MESSAGE_PRIVATE };

    snprintf(
        packet._message_private.sender, sizeof(packet._message_private.sender), "%s", "bob_smith");
    packet._message_private.message_id = 5;
    packet._message_private.text = text;
    GameCore_AddChat(g_core, &packet);
    CHECK(last_line_is(RS_CHAT_TYPE_PRIVATE_FROM, "Bob Smith", "Hello there. Is it you"));
    CHECK(strcmp(text, "HELLO there. is it YOU") == 0);
    packet._message_private.staff_mod = 3;
    packet._message_private.message_id = 6;
    GameCore_AddChat(g_core, &packet);
    CHECK(
        last_line_is(RS_CHAT_TYPE_PRIVATE_FROM_MOD, "<img=1>Bob Smith", "Hello there. Is it you"));
    /* Split: they stand over the world, and not in the chat box. */
    set_varp_with_code(8, 1);
    GameCore_UpdateChatBox(g_core);
    CHECK(!chat_box_shows("Hello there. Is it you"));
    CHECK(
        last_line_is(RS_CHAT_TYPE_PRIVATE_FROM_MOD, "<img=1>Bob Smith", "Hello there. Is it you"));
    set_varp_with_code(8, 0);
    GameCore_UpdateChatBox(g_core);
    CHECK(chat_box_shows("Hello there. Is it you"));
    printf("ok   a private message has the name and the sentences as they were shown\n");
}

/* What the server of 2004 reads: the name as a number, the rule, whether he is silenced. */
static void
test_report(void)
{
    struct ToriRS_Network* const net = GameCore_GetNetwork(g_core);
    static uint8_t sent[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader about;
    int64_t name = 0;

    net->state = TORIRS_NET_GAME;
    while( ToriRS_Network_PopOut(net, &about, sent) )
        continue;
    GameCore_OpenReport(g_core, "Bad Man");
    CHECK(GameCore_IsReportOpen(g_core));
    GameCore_SendReport(g_core, 3);
    CHECK(!GameCore_IsReportOpen(g_core));
    do
        CHECK(ToriRS_Network_PopOut(net, &about, sent));
    while( about.length != 11 );
    for( int i = 1; i <= 8; i++ )
        name = name << 8 | sent[i];
    CHECK(name == (int64_t)strtobase37("bad_man"));
    CHECK(sent[9] == 3);
    CHECK(sent[10] == 0);
    /* Of nobody there is no report. */
    GameCore_OpenReport(g_core, "");
    while( ToriRS_Network_PopOut(net, &about, sent) )
        continue;
    GameCore_SendReport(g_core, 3);
    while( ToriRS_Network_PopOut(net, &about, sent) )
        CHECK(about.length != 11);
    net->state = TORIRS_NET_DISCONNECTED;
    printf("ok   a report goes to the server\n");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    start_game();
    CHECK(has_rules_of_revision(g_core));
    GameCore_CreateGameframe(g_core);
    for( int place = 1; place < 65535; place++ )
        if( Configs_TranslateComponentId(g_core->configs, place) == (place << 16 | place) )
            GameCore_OpenInterface(g_core, Interface_GetGameframeSlotId(FRAME_SLOT_MAIN), place, 0);
    test_rows();
    test_who_came();
    test_letter();
    test_window();
    test_report();
    end_game();
    printf("old_friends: PASS\n");
    return 0;
}
