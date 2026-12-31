/*
 * Friends in 2004: `make -C v4 test-old_friends`. A server tells of them, one by one; then the rows
 * of the real interface, their order and the lines in the chat box are those of the client of 2004
 * (Client.java, its UPDATE_FRIENDLIST and MESSAGE_PRIVATE). LostCity's own server says of nobody
 * that he is here, unless a second server for friends runs: so it is tested with packets of this
 * file.
 *
 * The cache: test/old_cache.h.
 */
#include "chat/chat_box.h"
#include "configs/configs.h"
#include "game/frame_changes.h"
#include "game/interface_changes.h"
#include "game/rs_clientcode.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/revpacket.h"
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

#include "test/old_game.h"

enum
{
    HERE = 10, /* world 1 */
    THERE = 11
};

static void
run_one_frame(void)
{
    uint64_t const began = PlatformX_CollectInput(
        g_px, GameCore_CommandBus(g_core), GameCore_Network(g_core), GameCore_Cycle(g_core));

    run_frame(g_core, began, began + 20000);
}

/* Until the game has gone a step on: it goes by the clock. */
static void
run_one_step(void)
{
    uint64_t const steps = g_core->steps;

    while( g_core->steps == steps )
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
    struct UITree const* const tree = Interface_Tree(g_core->interface);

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
        UITree_CompRsText(Interface_Tree(g_core->interface), find_row(code))->text;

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

    for( int i = 0; i < g_core->chat.message_count; i++ )
        if( !last || g_core->chat.messages[i].serial > last->serial )
            last = &g_core->chat.messages[i];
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
    CHECK(g_core->chat.message_count == 0);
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
    CHECK(g_core->chat.message_count == 2);
    run_one_step();
    CHECK(row_says(0, "Late Riser", "@gre@World-1"));
    CHECK(row_says(1, "Bob Smith", "@yel@World-2"));
    CHECK(row_says(2, "Ann", "@red@Offline"));
    /* He is back before Old School would have said that he had left. */
    hear_friend("Ann", HERE);
    CHECK(last_line_is(RS_CHAT_TYPE_PRIVATE_SYSTEM, "", "Ann has logged in."));
    CHECK(g_core->chat.message_count == 3);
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
        GameCore_SetWindow(g_core, k_windows[i][0], k_windows[i][1]);
        CHECK(g_core->picture.fixed);
        CHECK(g_core->config.canvas_width == 765);
        CHECK(g_core->config.canvas_height == 503);
    }
    printf("ok   in a window of any size the canvas is 765x503\n");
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
    printf("ok   a private message has the name and the sentences as they were shown\n");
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
    GameCore_OpenFrame(g_core);
    for( int place = 1; place < 65535; place++ )
        if( Configs_ComponentNumber(g_core->configs, place) == (place << 16 | place) )
            GameCore_OpenInterface(g_core, Interface_FrameSlot(FRAME_SLOT_MAIN), place, 0);
    test_rows();
    test_who_came();
    test_letter();
    test_window();
    end_game();
    printf("old_friends: PASS\n");
    return 0;
}
