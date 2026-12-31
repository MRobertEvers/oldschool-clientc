/*
 * The player's menu of 225 and 245.2, which the client itself makes by the tile where the player
 * stands: `make -C v4 test-old_combat_area`. What belongs to a tile is of the original
 * (LostCity_JavaClient 245.2, Client.java: updateWorldLocation and addPlayerOptions). The map is
 * one of Lumbridge and is told to be elsewhere: only the numbers of its tiles are asked for.
 *
 * The cache: test/cache_2004.h.
 */
#include "game/combat_area_2004.h"
#include "game/gameframe_changes.h"
#include "game/rs_player_ops.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"
#include "playerdata/menu_options.h"
#include "world/game_world.h"

#include <stdint.h>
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

#include "test/game_2004.h"

/* PLAYER_INFO: the local player is placed on tile 52, 52 of the map, and nobody else is in sight.
 * In bits: 1 11 00 0110100 0110100 1 0 00000000 11111111111. */
static uint8_t g_info[] = { 0xe3, 0x46, 0x90, 0x01, 0xff, 0xc0 };
enum
{
    TILE = 52
};

static void
load_map(void)
{
    struct PktMapRebuild const map = { .zonex = 402, .zonez = 402 };
    struct RevPacket packet = { .packet_type = PKT_NAME_REBUILD_NORMAL };
    uint64_t const until = PlatformWindow_Ticks64() + 60000;

    packet._map_rebuild = map;
    CHECK(GameCore_HandleWorldPacket(g_core, &packet));
    while( !GameWorld_HasMap(g_core->world, WORLDVIEW_ROOT) )
    {
        uint64_t const began = PlatformX_CollectInput(
            g_px,
            GameCore_CommandBus(g_core),
            GameCore_GetNetwork(g_core),
            GameCore_GetCycle(g_core));

        run_frame(g_core, began, began + 20000);
        CHECK(PlatformWindow_Ticks64() < until);
    }
    GameCore_ApplyPlayerInfo(g_core, g_info, sizeof(g_info));
    CHECK(GameWorld_LocalPlayer(g_core->world));
}

static void
stand_at(
    int x,
    int z)
{
    g_core->world->root->_base_tile_x = x - TILE;
    g_core->world->root->_base_tile_z = z - TILE;
    GameCore_SetFixedPlayerOps(g_core);
}

static void
test_areas(void)
{
    static struct
    {
        int x;
        int z;
        char const* duel;
        char const* attack;
        char const* trade;
        bool has_sign;
        char const* where;
    } const k_places[] = {
        { 3222, 3218, "",          "",       "Trade with", false, "Lumbridge"                },
        { 3100, 3519, "",          "",       "Trade with", false, "below the wilderness"     },
        { 3100, 3520, "",          "Attack", "Trade with", true,  "its first row"            },
        { 2943, 3600, "",          "",       "Trade with", false, "west of it"               },
        { 3391, 3967, "",          "Attack", "Trade with", true,  "its last column"          },
        { 3130, 9920, "",          "Attack", "Trade with", true,  "a dungeon under it"       },
        { 3332, 3206, "",          "Fight",  "Trade with", true,  "a ring of the Duel Arena" },
        { 3331, 3206, "Duel-with", "",       "Trade with", false, "beside the ring"          },
        { 3389, 3258, "",          "Fight",  "Trade with", true,  "its last ring"            },
        { 3360, 3300, "Duel-with", "",       "Trade with", false, "the hospital"             },
        { 3393, 3325, "Duel-with", "",       "Trade with", false, "the lobby's last tile"    },
        { 3393, 3326, "",          "",       "Trade with", false, "behind it"                },
        { 3094, 3106, "",          "",       "",           false, "Tutorial Island"          },
    };

    for( size_t i = 0; i < sizeof(k_places) / sizeof(k_places[0]); i++ )
    {
        struct RS_PlayerOps const* const ops = PlayerData_GetPlayerOptions(g_core->player_data);

        stand_at(k_places[i].x, k_places[i].z);
        if( strcmp(ops->text[0], k_places[i].duel) != 0 ||
            strcmp(ops->text[1], k_places[i].attack) != 0 ||
            strcmp(ops->text[3], k_places[i].trade) != 0 )
            printf(
                "%s: '%s' '%s' '%s'\n",
                k_places[i].where,
                ops->text[0],
                ops->text[1],
                ops->text[3]);
        CHECK(strcmp(ops->text[0], k_places[i].duel) == 0);
        CHECK(strcmp(ops->text[1], k_places[i].attack) == 0);
        CHECK(strcmp(ops->text[2], "Follow") == 0);
        CHECK(strcmp(ops->text[3], k_places[i].trade) == 0);
        /* Who fights in the arena does so with a plain click. */
        CHECK(ops->primary[1] == (strcmp(k_places[i].attack, "Fight") == 0));
        CHECK(GameCore_HasCombatAreaSign(g_core) == k_places[i].has_sign);
    }
    printf("ok   what is offered, by the tile\n");
}

static void
add_row(
    struct UIMinimenu* menu,
    int op,
    int player)
{
    UIMinimenu_AddOption(
        menu,
        op == 3   ? "Trade with"
        : op == 2 ? "Follow"
                  : "Duel-with",
        0,
        op,
        (struct UIMinimenuPick){ .kind = UI_MINIMENU_PICK_PLAYER, .secondary_id = player });
}

static void
test_order(void)
{
    struct UIMinimenu menu;

    UIMinimenu_Reset(&menu);
    add_row(&menu, 3, 5);
    add_row(&menu, 2, 5);
    add_row(&menu, 3, 9); /* another player on the same tile */
    add_row(&menu, 2, 9);
    add_row(&menu, 0, 9);
    GameCore_OrderFixedPlayerRows(g_core, &menu);
    CHECK(menu.options[0].action_index == 2 && menu.options[0].pick.secondary_id == 5);
    CHECK(menu.options[1].action_index == 3 && menu.options[1].pick.secondary_id == 5);
    CHECK(menu.options[2].action_index == 2 && menu.options[2].pick.secondary_id == 9);
    CHECK(menu.options[3].action_index == 3 && menu.options[3].pick.secondary_id == 9);
    CHECK(menu.options[4].action_index == 0);
    printf("ok   \"Trade with\" stands over \"Follow\"\n");
}

/* The server of 254 says it: what it has said is not touched, wherever the player stands. */
static void
test_newer_server(void)
{
    g_core->protocol = GameProtoRev_ByName("lc254");
    CHECK(g_core->protocol);
    PlayerData_SetPlayerOption(g_core->player_data, 1, "Challenge", false);
    stand_at(3100, 3600);
    CHECK(strcmp(PlayerData_GetPlayerOptions(g_core->player_data)->text[0], "Challenge") == 0);
    CHECK(!GameCore_HasCombatAreaSign(g_core));
    printf("ok   a server that says it itself is believed\n");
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
    GameCore_CreateGameframe(g_core); /* as after a login */
    load_map();
    g_core->protocol = GameProtoRev_ByName("lc245_2");
    CHECK(g_core->protocol);
    test_areas();
    test_order();
    test_newer_server();
    end_game();
    printf("old_combat_area: PASS\n");
    return 0;
}
