/*
 * The player's data without a game: `make -C v4 test-playerdata_alone`. What the server and a
 * script write, what is left of it, and what is told of it.
 */
#include "game/rs_attack_option.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_ops.h"
#include "game/rs_player_stats.h"
#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "inv/inv_manager.h"
#include "net/rev/revpacket.h"
#include "playerdata/friends.h"
#include "playerdata/inventories.h"
#include "playerdata/loot.h"
#include "playerdata/menu_options.h"
#include "playerdata/player_data.h"
#include "playerdata/settings_2004.h"
#include "playerdata/stats.h"
#include "playerdata/variables.h"
#include "varp/varp_manager.h"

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
#define OK(what) printf("ok: %s\n", what)

/* Of the cache of revision 230: the varbits 0 to 4 are the lowest five bits of varp 318, and varp
 * 173 says whether the player runs. */
enum
{
    VARP_COUNT = 400,
    VARP_RUN = 173,
    VARP_MUSIC = 168,
    VARP_ONE_BUTTON = 170,
    VARP_SPLIT_CHAT = 287,
    VARP_PLAYER_ATTACK = 390,
    VARP_NPC_ATTACK = 391,
    VARP_WITH_BITS = 318,
    VARBIT_COUNT = 5
};

/* What the cache says of a varp to the client: 18 and 22 are the two attack options. */
static struct PlayerData*
new_data(void)
{
    static struct VarPType const types[VARP_COUNT] = {
        [VARP_MUSIC] = { 3 },          [VARP_ONE_BUTTON] = { 5 },  [VARP_SPLIT_CHAT] = { 8 },
        [VARP_PLAYER_ATTACK] = { 18 }, [VARP_NPC_ATTACK] = { 22 },
    };
    struct VarBitType varbits[VARBIT_COUNT];
    struct PlayerData* const data = PlayerData_New();
    struct VarPManager* const varps = PlayerData_GetV3Data(data).varps;

    for( int i = 0; i < VARBIT_COUNT; i++ )
        varbits[i] = (struct VarBitType){ .basevar = VARP_WITH_BITS, .startbit = i, .endbit = i };
    CHECK(VarPManager_SetVarpTypes(varps, types, VARP_COUNT));
    CHECK(VarPManager_SetVarbitTypes(varps, varbits, VARBIT_COUNT));
    return data;
}

static void
expect_change(
    struct PlayerData* data,
    enum VarpChangeKind kind,
    int varp)
{
    struct VarpChange change;

    CHECK(PlayerData_TakeVarpChange(data, &change));
    CHECK(change.kind == kind);
    CHECK(change.varp == varp);
}

static void
test_varps(void)
{
    struct PlayerData* const data = new_data();
    struct VarpChange none;

    CHECK(!PlayerData_HasVarpChange(data));
    PlayerData_SetVarp(data, VARP_RUN, 1);
    CHECK(PlayerData_GetVarp(data, VARP_RUN) == 1);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_RUN);
    expect_change(data, VARP_SENT_BY_SERVER, VARP_RUN);
    CHECK(!PlayerData_TakeVarpChange(data, &none));
    PlayerData_SetVarp(data, VARP_RUN, 1);
    expect_change(data, VARP_SENT_BY_SERVER, VARP_RUN);
    CHECK(!PlayerData_HasVarpChange(data));
    OK("a varp that is sent again with its value is told of as sent, and not as new");

    PlayerData_SetVarpOptimistic(data, VARP_RUN, 0);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_RUN);
    PlayerData_SetVarpOptimistic(data, VARP_RUN, 0);
    CHECK(!PlayerData_HasVarpChange(data));
    PlayerData_SyncVarps(data);
    CHECK(PlayerData_GetVarp(data, VARP_RUN) == 1);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_RUN);
    expect_change(data, VARP_SENT_BY_SERVER, VARP_RUN);
    CHECK(!PlayerData_HasVarpChange(data));
    OK("a click that the server does not confirm is taken back, and that is told of");

    /* As a script does it, inside v3's code. */
    VarPManager_SetVarbitOptimistic(PlayerData_GetV3Data(data).varps, 3, 1);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_WITH_BITS);
    CHECK(PlayerData_GetVarp(data, VARP_WITH_BITS) == 8);
    CHECK(PlayerData_GetVarbit(data, 3) == 1);
    CHECK(PlayerData_GetVarbit(data, 2) == 0);
    CHECK(PlayerData_FindVarpOfVarbit(data, 3) == VARP_WITH_BITS);
    CHECK(PlayerData_FindVarpOfVarbit(data, VARBIT_COUNT) == -1);
    OK("a varbit is its bits of a varp, and it is the varp that is told of");

    PlayerData_SetVarpLong(data, 20, 5000000000ll);
    PlayerData_ResetVarps(data);
    expect_change(data, VARP_HAS_NEW_VALUE, 20);
    expect_change(data, VARP_SENT_BY_SERVER, 20);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_RUN);
    expect_change(data, VARP_HAS_NEW_VALUE, VARP_WITH_BITS);
    expect_change(data, VARP_HAS_NEW_VALUE, 20);
    expect_change(data, VARP_SENT_BY_SERVER, -1);
    CHECK(PlayerData_GetVarp(data, VARP_RUN) == 0);
    CHECK(!PlayerData_HasVarp(data, VARP_COUNT));
    CHECK(PlayerData_GetVarp(data, VARP_COUNT) == 0);
    OK("a new login: those that were not 0, then every one at once");
    PlayerData_Free(data);
}

/* More than there is room for at first, and some are taken before the others come. */
static void
test_many_changes(void)
{
    struct PlayerData* const data = new_data();

    for( int varp = 0; varp < 100; varp++ )
        PlayerData_SetVarpOptimistic(data, varp, 1);
    for( int varp = 0; varp < 50; varp++ )
        expect_change(data, VARP_HAS_NEW_VALUE, varp);
    for( int varp = 100; varp < VARP_COUNT; varp++ )
        PlayerData_SetVarpOptimistic(data, varp, 1);
    for( int varp = 50; varp < VARP_COUNT; varp++ )
        expect_change(data, VARP_HAS_NEW_VALUE, varp);
    CHECK(!PlayerData_HasVarpChange(data));
    PlayerData_Free(data);
    OK("none of many changes is lost, and they are told of in their order");
}

/* A loc that is one of two by a varbit, and not there by any other value. */
static void
test_transforms(void)
{
    static int const ids[] = { 1524, 1525, -1 };
    struct PlayerData* const data = new_data();
    struct VarpTransform const by_varbit = { .ids = ids, .count = 3, .varbit = 2, .varp = -1 };
    struct VarpTransform const by_varp = { .ids = ids, .count = 3, .varbit = -1, .varp = VARP_RUN };
    struct VarpTransform const none = { .varbit = -1, .varp = -1 };

    CHECK(PlayerData_ResolveTransform(data, &by_varbit) == 1524);
    PlayerData_SetVarp(data, VARP_WITH_BITS, 4);
    CHECK(PlayerData_ResolveTransform(data, &by_varbit) == 1525);
    CHECK(PlayerData_IsTransformOfVarp(data, &by_varbit, VARP_WITH_BITS));
    CHECK(!PlayerData_IsTransformOfVarp(data, &by_varbit, VARP_RUN));
    PlayerData_SetVarp(data, VARP_RUN, 7);
    CHECK(PlayerData_ResolveTransform(data, &by_varp) == -1);
    CHECK(PlayerData_ResolveTransform(data, &none) == -1);
    PlayerData_Free(data);
    OK("which loc it is now, by a varbit and by a varp");
}

static void
test_varcs(void)
{
    struct PlayerData* const data = new_data();

    PlayerData_SetVarc(data, 65, 200);
    PlayerData_SetVarcText(data, 335, "hello");
    PlayerData_ResetVarps(data);
    CHECK(PlayerData_GetVarc(data, 65) == 200);
    CHECK(strcmp(PlayerData_GetVarcText(data, 335), "hello") == 0);
    PlayerData_Free(data);
    OK("varcs: numbers and texts, which a new login does not clear");
}

/* ---- skills ---- */

static void
test_stats(void)
{
    struct PlayerData* const data = PlayerData_New();
    struct RS_PlayerStats const* const stats = PlayerData_GetStats(data);

    CHECK(stats->base_level[RS_SKILL_HITPOINTS] == 10);
    CHECK(stats->combat_level == 3);
    OK("a new account: 10 hitpoints, combat level 3");

    PlayerData_SetStat(data, RS_SKILL_HITPOINTS, 7, 1153);
    CHECK(stats->base_level[RS_SKILL_HITPOINTS] == 9);
    PlayerData_SetStat(data, RS_SKILL_HITPOINTS, 7, 1154);
    CHECK(stats->base_level[RS_SKILL_HITPOINTS] == 10);
    CHECK(stats->current_level[RS_SKILL_HITPOINTS] == 7);
    for( int skill = RS_SKILL_ATTACK; skill <= RS_SKILL_MAGIC; skill++ )
        PlayerData_SetStat(data, skill, 99, 13034431);
    CHECK(stats->base_level[RS_SKILL_MAGIC] == 99);
    CHECK(stats->combat_level == 126);
    OK("a level is by its experience, whatever was lost of it; all 99 are combat level 126");

    CHECK(PlayerData_TakePreviousLevel(data, RS_SKILL_PRAYER) == 0);
    PlayerData_SetStat(data, RS_SKILL_PRAYER, 120, 13034431);
    CHECK(PlayerData_TakePreviousLevel(data, RS_SKILL_PRAYER) == 99);
    OK("a potion is no advance");

    PlayerData_SetRunEnergy(data, 63, 6312);
    PlayerData_SetRunWeight(data, -4);
    CHECK(stats->run_energy == 63);
    CHECK(stats->run_energy_raw == 6312);
    CHECK(stats->run_weight == -4);
    CHECK(PlayerData_SetTile(data, 3222, 3218));
    CHECK(!PlayerData_SetTile(data, 3222, 3218));
    CHECK(PlayerData_SetTile(data, 3222, 3219));
    PlayerData_Free(data);
    OK("energy, weight, and whether the tile is another");
}

/* ---- inventories ---- */

static void
expect_items(
    struct PlayerData const* data,
    int inv,
    int const* objs,
    int slots)
{
    int obj;
    int count;

    CHECK(PlayerData_CountInventorySlots(data, inv) == slots);
    for( int i = 0; i < slots; i++ )
    {
        CHECK(PlayerData_GetItem(data, inv, i, &obj, &count));
        CHECK(obj == objs[i]);
    }
    CHECK(!PlayerData_GetItem(data, inv, slots, &obj, &count));
}

/* Coins, a whip, bones, a lobster. */
static void
test_inventories(void)
{
    enum
    {
        BANK = INV_MANAGER_CONTAINER_BANK
    };
    static int const objs[] = { 995, 4151, 526, 379 };
    static int const counts[] = { 1000, 1, 1, 0 };
    struct PktUpdateInvPartialEntry const later[] = {
        { 5, 995, 20 },
        { 0, -1,  0  }
    };
    struct PlayerData* const data = PlayerData_New();
    int obj;
    int count;

    CHECK(PlayerData_CountInventorySlots(data, BANK) == 0);
    CHECK(!PlayerData_GetItem(data, BANK, 0, &obj, &count));
    PlayerData_SetInventory(data, BANK, objs, counts, 4);
    expect_items(data, BANK, objs, 4);
    CHECK(PlayerData_GetItem(data, BANK, 3, &obj, &count));
    CHECK(count == 0);
    OK("a whole inventory; a place that is held for an item is not empty, though there is none");

    PlayerData_SwapItems(data, BANK, 0, 3);
    expect_items(data, BANK, (int[]){ 379, 4151, 526, 995 }, 4);
    PlayerData_InsertItem(data, BANK, 3, 1);
    expect_items(data, BANK, (int[]){ 379, 995, 4151, 526 }, 4);
    PlayerData_InsertItem(data, BANK, 0, 2);
    expect_items(data, BANK, (int[]){ 995, 4151, 379, 526 }, 4);
    OK("an item that is dragged: the two change places, or those between make room");

    PlayerData_SetInventorySlots(data, BANK, later, 2);
    expect_items(data, BANK, (int[]){ -1, 4151, 379, 526, -1, 995 }, 6);
    PlayerData_EmptyInventory(data, BANK);
    expect_items(data, BANK, (int[]){ -1, -1, -1, -1, -1, -1 }, 6);
    PlayerData_ForgetInventories(data);
    CHECK(PlayerData_CountInventorySlots(data, BANK) == 0);
    PlayerData_Free(data);
    OK("some slots, one of them behind the end; emptied; forgotten");
}

/* ---- friends ---- */

static void
test_friends(void)
{
    struct PlayerData* const data = PlayerData_New();
    struct RS_Social* const v3 = PlayerData_GetV3Data(data).friends;
    char name[16];

    PlayerData_ForgetFriends(data); /* a login */
    CHECK(!PlayerData_IsFriendListLoaded(data));
    PlayerData_MarkFriendListLoaded(data);
    CHECK(PlayerData_IsFriendListLoaded(data));
    CHECK(PlayerData_AddFriend2004(data, "Zezima", "Durial321", false) == NAME_ADDED);
    CHECK(PlayerData_AddFriend2004(data, "zezima", "Durial321", false) == NAME_IS_FRIEND);
    CHECK(PlayerData_AddFriend2004(data, "durial321", "Durial321", false) == NAME_IS_OWN);
    CHECK(PlayerData_AddIgnored2004(data, "Zezima") == NAME_IS_FRIEND);
    CHECK(PlayerData_AddIgnored2004(data, "Bug Abuser") == NAME_ADDED);
    CHECK(PlayerData_AddIgnored2004(data, "bug_abuser") == NAME_IS_IGNORED);
    CHECK(PlayerData_AddFriend2004(data, "Bug Abuser", "Durial321", false) == NAME_IS_IGNORED);
    CHECK(PlayerData_IsIgnored(data, "bug abuser"));
    OK("a name is on one of the two lists, however it is written");

    CHECK(!PlayerData_FindOnlineFriend(data, "Zezima"));
    RS_Social_SetFriendWorld(v3, 0, 11);
    CHECK(strcmp(PlayerData_FindOnlineFriend(data, "ZEZIMA"), "Zezima") == 0);
    CHECK(PlayerData_IsSpeechShown(data, "Anybody"));
    PlayerData_SetChatFilter(data, RS_UI_CHAT_FILTER_PUBLIC, CHAT_FILTER_FRIENDS);
    CHECK(PlayerData_IsSpeechShown(data, "Zezima"));
    CHECK(!PlayerData_IsSpeechShown(data, "Anybody"));
    CHECK(PlayerData_GetNextChatFilter(data, RS_UI_CHAT_FILTER_PUBLIC) == CHAT_FILTER_OFF);
    PlayerData_SetChatFilter(data, RS_UI_CHAT_FILTER_PUBLIC, CHAT_FILTER_OFF);
    CHECK(!PlayerData_IsSpeechShown(data, "Zezima"));
    CHECK(PlayerData_GetNextChatFilter(data, RS_UI_CHAT_FILTER_PUBLIC) == CHAT_FILTER_HIDE);
    PlayerData_SetChatFilter(data, RS_UI_CHAT_FILTER_TRADE, CHAT_FILTER_OFF);
    CHECK(PlayerData_GetNextChatFilter(data, RS_UI_CHAT_FILTER_TRADE) == CHAT_FILTER_ON);
    OK("who is online, whose words are shown over the head, and what a filter's button does next");

    for( int i = 1; i < 100; i++ )
    {
        snprintf(name, sizeof(name), "Friend %d", i);
        CHECK(PlayerData_AddFriend2004(data, name, "Durial321", false) == NAME_ADDED);
    }
    CHECK(PlayerData_AddFriend2004(data, "Lynx Titan", "Durial321", false) == NAME_LIST_IS_FULL);
    CHECK(PlayerData_AddFriend2004(data, "Lynx Titan", "Durial321", true) == NAME_ADDED);
    CHECK(PlayerData_RemoveFriend(data, "Friend 7"));
    CHECK(!PlayerData_RemoveFriend(data, "Friend 7"));
    CHECK(PlayerData_RemoveIgnored(data, "Bug Abuser"));
    CHECK(!PlayerData_IsIgnored(data, "Bug Abuser"));
    OK("100 friends for a free account, 200 for a member");

    PlayerData_OrderFriendsByWorld(data, 10);
    RS_Social_SetFriendWorld(v3, RS_Social_FriendIndex(v3, "Friend 50"), 12);
    RS_Social_SetFriendWorld(v3, RS_Social_FriendIndex(v3, "Friend 60"), 10);
    RS_Social_SortFriends(v3);
    CHECK(PlayerData_GetFriends(data)->friend_world[0] > 0);
    CHECK(PlayerData_GetFriends(data)->friend_world[2] > 0);
    CHECK(PlayerData_GetFriends(data)->friend_world[3] == 0);
    CHECK(!PlayerData_HasSeenMessage(data, 77));
    PlayerData_RememberMessage(data, 77);
    CHECK(PlayerData_HasSeenMessage(data, 77));
    PlayerData_ForgetFriends(data);
    CHECK(PlayerData_GetFriends(data)->friend_count == 0);
    CHECK(!PlayerData_IsFriendListLoaded(data));
    PlayerData_Free(data);
    OK("who is in the game comes first; a message is known again; another player has other "
       "friends");
}

/* ---- the menu ---- */

static bool
has_modes(
    struct PlayerData const* data,
    int view,
    int tile,
    int entity)
{
    struct InteractionModes const modes = PlayerData_GetInteractionModes(data, view);

    return modes.tile == tile && modes.entity == entity;
}

static void
test_menu_options(void)
{
    struct PlayerData* const data = new_data();
    struct RS_PlayerOps const* const options = PlayerData_GetPlayerOptions(data);

    PlayerData_ResetMenuOptions(data, true);
    CHECK(options->npc_attack_option == RS_ATTACK_OPTION_HIDDEN);
    PlayerData_SetVarp(data, VARP_NPC_ATTACK, RS_ATTACK_OPTION_RIGHTCLICK);
    PlayerData_ApplyAttackVarp(data, VARP_NPC_ATTACK);
    PlayerData_ApplyAttackVarp(data, VARP_RUN);
    CHECK(options->npc_attack_option == RS_ATTACK_OPTION_RIGHTCLICK);
    CHECK(options->player_attack_option == RS_ATTACK_OPTION_HIDDEN);
    PlayerData_SetPlayerOption(data, 4, "Trade with", true);
    PlayerData_HideOptions(data, OPTIONS_OF_LOCS, true);
    CHECK(strcmp(options->text[3], "Trade with") == 0);
    CHECK(PlayerData_AreOptionsHidden(data, OPTIONS_OF_LOCS));
    CHECK(!PlayerData_AreOptionsHidden(data, OPTIONS_OF_NPCS));
    OK("the attack options by their varps, a player's options, and options that are hidden");

    CHECK(has_modes(data, 0, 1, 1));
    CHECK(PlayerData_SetInteractionModes(
        data, INTERACTION_BOAT_ANY, INTERACTION_VIEW_NONE, &(struct InteractionModes){ 2, 0 }));
    CHECK(has_modes(data, 0, 2, 0));
    CHECK(PlayerData_SetInteractionModes(data, 0, 0, &(struct InteractionModes){ 0, 3 }));
    CHECK(has_modes(data, 0, 0, 3));
    CHECK(has_modes(data, 1, 2, 0));
    CHECK(!PlayerData_SetInteractionModes(data, 0, 0, &(struct InteractionModes){ 3, 0 }));
    CHECK(has_modes(data, 0, 0, 3));
    CHECK(PlayerData_SetInteractionModes(data, 0, 0, NULL));
    CHECK(has_modes(data, 0, 2, 0));
    /* A boat that comes after its modes, as view 1; and one that does not have any. */
    CHECK(PlayerData_SetInteractionModes(
        data, 501, INTERACTION_VIEW_NONE, &(struct InteractionModes){ 1, 2 }));
    PlayerData_ApplyKeptInteractionModes(data, 502, 2);
    PlayerData_ApplyKeptInteractionModes(data, 501, 1);
    CHECK(has_modes(data, 1, 1, 2));
    CHECK(has_modes(data, 2, 2, 0));
    PlayerData_ResetInteractionModesOfView(data, 1);
    CHECK(has_modes(data, 1, 2, 0));
    OK("what a click may do: in all views, in one, and on a boat that is not here yet");

    PlayerData_ResetMenuOptions(data, false);
    CHECK(options->npc_attack_option == RS_ATTACK_OPTION_DEPENDS);
    CHECK(!options->text[3][0]);
    CHECK(!PlayerData_AreOptionsHidden(data, OPTIONS_OF_LOCS));
    CHECK(has_modes(data, 0, 1, 1));
    PlayerData_Free(data);
    OK("another player's menu has nothing of it");
}

/* ---- settings of 2004, loot ---- */

static void
test_settings_2004(void)
{
    struct PlayerData* const data = new_data();
    struct ClientSettings2004 const* const settings = PlayerData_GetSettings2004(data);

    PlayerData_SetVarp(data, VARP_MUSIC, 2);
    PlayerData_SetVarp(data, VARP_ONE_BUTTON, 1);
    PlayerData_SetVarp(data, VARP_SPLIT_CHAT, 1);
    CHECK(PlayerData_ApplySettingVarp2004(data, VARP_MUSIC) == SETTING_2004_VOLUME);
    CHECK(PlayerData_ApplySettingVarp2004(data, VARP_ONE_BUTTON) == SETTING_2004_OTHER);
    CHECK(
        PlayerData_ApplySettingVarp2004(data, VARP_SPLIT_CHAT) == SETTING_2004_SPLIT_PRIVATE_CHAT);
    CHECK(PlayerData_ApplySettingVarp2004(data, VARP_RUN) == SETTING_2004_NONE);
    CHECK(settings->music_level == 2);
    CHECK(settings->one_mouse_button);
    CHECK(settings->split_private_chat);
    CHECK(!settings->plain_speech);
    CHECK(PlayerData_GetVolumePercent2004(0) == 100);
    CHECK(PlayerData_GetVolumePercent2004(settings->music_level) == 40);
    CHECK(PlayerData_GetVolumePercent2004(4) == 0);
    PlayerData_ResetSettings2004(data);
    CHECK(settings->music_level == 0);
    CHECK(!settings->one_mouse_button);
    PlayerData_Free(data);
    OK("the settings of 2004 by the cache's word for a varp");
}

static void
test_loot(void)
{
    struct PlayerData* const data = PlayerData_New();
    struct LootStore* const v3 = PlayerData_GetV3Data(data).loot;

    LootStore_AddKillLoot(v3, "Goblin", 526, 1, 0, 1);
    LootStore_AddKillLoot(v3, "Man", 995, 3, 3, 2);
    CHECK(LootStore_SourceCount(PlayerData_GetLoot(data)) == 2);
    PlayerData_RemoveLootSource(data, LootStore_SourceIdByName(v3, "Goblin"));
    CHECK(LootStore_SourceCount(PlayerData_GetLoot(data)) == 1);
    PlayerData_Free(data);
    OK("what a kill has dropped is written down, and taken away again");
}

int
main(void)
{
    test_varps();
    test_many_changes();
    test_transforms();
    test_varcs();
    test_stats();
    test_inventories();
    test_friends();
    test_menu_options();
    test_settings_2004();
    test_loot();
    return 0;
}
