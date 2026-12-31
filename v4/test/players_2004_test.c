/*
 * Other players in 2004, by the packets of its server: `make -C v4 test-players_2004`. How one
 * looks is said once, and where he is as a distance: so the client has to know the first when he
 * comes back, and the second when he comes with a new map. The original one: Client.java,
 * getPlayerPosNewVis.
 *
 * The cache: test/cache_2004.h.
 */
#include "configs/configs.h"
#include "game/gameframe_changes.h"
#include "game/pointer_changes.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/jbase37.h"
#include "net/rev/revpacket.h"
#include "ui/uitree.h"
#include "world/game_world.h"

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
    BOB = 5,
    ME_X = 52, /* on the map */
    ME_Z = 52,
    NOBODY = 2047,
    APPEARANCE = 1 /* what comes behind: how he looks */
};

/* ---- a PLAYER_INFO ---- */

static uint8_t g_info[256];
static int g_bits;

static void
put(
    int count,
    int value)
{
    for( int i = count - 1; i >= 0; i--, g_bits++ )
        if( value >> i & 1 )
            g_info[g_bits / 8] |= (uint8_t)(0x80 >> g_bits % 8);
}

static void
put_bytes(
    int count,
    int64_t value)
{
    for( int i = count - 1; i >= 0; i-- )
        put(8, (int)(value >> 8 * i & 0xff));
}

/* He is put on his tile, and nobody is in sight any more. */
static void
begin_info(void)
{
    memset(g_info, 0, sizeof(g_info));
    g_bits = 0;
    put(1, 1);
    put(2, 3); /* he is somewhere else */
    put(2, 0);
    put(7, ME_X);
    put(7, ME_Z);
    put(1, 1);
    put(1, 0); /* nothing comes behind */
    put(8, 0);
}

static void
put_bob(
    int east,
    int north,
    bool looks)
{
    put(11, BOB);
    put(5, east & 31);
    put(5, north & 31);
    put(1, 1);
    put(1, looks);
}

static void
end_info(bool looks)
{
    int size_at;

    put(11, NOBODY);
    g_bits = (g_bits + 7) / 8 * 8;
    if( looks )
    {
        put_bytes(1, APPEARANCE);
        size_at = g_bits / 8;
        put_bytes(1, 0);
        put_bytes(2, 0); /* a man, and nothing over his head */
        for( int i = 0; i < 12 + 5; i++ )
            put_bytes(1, 0); /* he wears nothing */
        for( int i = 0; i < 7; i++ )
            put_bytes(2, 0xffff); /* and does not move */
        put_bytes(8, (int64_t)strtobase37("bob_smith"));
        put_bytes(1, 77);
        if( strcmp(old_revision(), "289") == 0 )
            put_bytes(2, 0);
        g_info[size_at] = (uint8_t)(g_bits / 8 - size_at - 1);
    }
    GameCore_ApplyPlayerInfo(g_core, g_info, g_bits / 8);
}

/* ---- */

static void
want_map(
    int zone_x,
    int zone_z)
{
    struct PktMapRebuild map = { .zonex = zone_x, .zonez = zone_z };
    struct RevPacket packet = { .packet_type = PKT_NAME_REBUILD_NORMAL };

    packet._map_rebuild = map;
    CHECK(GameCore_HandleWorldPacket(g_core, &packet));
}

static void
wait_for_map(void)
{
    uint64_t const until = PlatformWindow_Ticks64() + 60000;

    while( GameWorld_GetRequestedMap(g_core->world, WORLDVIEW_ROOT) ||
           !GameWorld_HasMap(g_core->world, WORLDVIEW_ROOT) )
    {
        uint64_t const began = PlatformX_CollectInput(
            g_px,
            GameCore_CommandBus(g_core),
            GameCore_GetNetwork(g_core),
            GameCore_GetCycle(g_core));

        run_frame(g_core, began, began + 20000);
        CHECK(PlatformWindow_Ticks64() < until);
    }
}

static struct WorldEntity_Player const*
find_bob(void)
{
    int index;

    if( !RS_EntitySync_FindPlayer(&g_core->world->sync, BOB, &index, NULL) )
        return NULL;
    return World_EntityPoolGet(&g_core->world->root->entities.player, index);
}

static bool
bob_is_at(
    int x,
    int z)
{
    struct WorldEntity_Player const* const bob = find_bob();

    if( bob && bob->pathing.route_x[0] == x && bob->pathing.route_z[0] == z )
        return true;
    printf(
        "     he is at %d,%d\n",
        bob ? bob->pathing.route_x[0] : -1,
        bob ? bob->pathing.route_z[0] : -1);
    return false;
}

static bool
bob_has_his_name(void)
{
    struct WorldEntity_Player const* const bob = find_bob();

    return bob && bob->combat_level == 77 &&
           strcmp(World_PlayerName(g_core->world->root, bob), "Bob Smith") == 0;
}

/* By a finger, too: what marks a tap in the newer revisions is a picture that is not in this
 * cache. */
static void
test_click_mark(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);
    int const count = (int)tree->component_count;
    int marks = 0;

    g_core->phone.has_touch = true;
    GameCore_AddPointerNodes(g_core);
    for( int i = count; i < (int)tree->component_count; i++ )
    {
        CHECK(UITree_CompType(tree, i) != UIELEM_BUILTIN_INKWELL);
        marks += UITree_CompType(tree, i) == UIELEM_BUILTIN_CROSS;
    }
    CHECK(marks == 1);
    g_core->phone.has_touch = false;
    printf("ok   a click has its mark on a phone, too\n");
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
    GameCore_CreateGameframe(g_core); /* he has logged in */

    want_map(402, 402); /* Lumbridge */
    wait_for_map();
    begin_info();
    put_bob(1, -2, true);
    end_info(true);
    CHECK(bob_is_at(ME_X + 1, ME_Z - 2));
    CHECK(bob_has_his_name());
    begin_info();
    end_info(false);
    CHECK(!find_bob());
    begin_info();
    put_bob(3, 0, false);
    end_info(false);
    CHECK(bob_is_at(ME_X + 3, ME_Z));
    CHECK(bob_has_his_name());
    printf("ok   he was out of sight, and looks as before\n");

    want_map(420, 409); /* the duel arena */
    CHECK(GameWorld_GetRequestedMap(g_core->world, WORLDVIEW_ROOT));
    begin_info();
    put_bob(-4, 5, false);
    end_info(false);
    wait_for_map();
    CHECK(bob_is_at(ME_X - 4, ME_Z + 5));
    CHECK(bob_has_his_name());
    printf("ok   he came into sight while the map was loaded, and stands where he should\n");
    test_click_mark();
    end_game();
    printf("old_players: PASS\n");
    return 0;
}
