#ifndef V4_PLAYERDATA_PLAYER_DATA_H
#define V4_PLAYERDATA_PLAYER_DATA_H

/*
 * PlayerData owns what the server and the scripts have said of the player:
 *     variables.h      varps, varbits and varcs
 *     stats.h          skills, run energy, weight
 *     inventories.h    the backpack, the bank, a shop
 *     friends.h        friends, ignored players, the chat's filters
 *     menu_options.h   what a menu may offer
 *     settings_2004.h  the settings that a client of 2004 has in varps
 *     loot.h           what kills have dropped
 *
 * It is told a change as plain values, makes it, and answers what is asked. It informs nobody: whom
 * a change concerns is GameCore's to know (game/changes.c).
 */

struct InvManager;
struct LootStore;
struct PlayerData;
struct RS_PlayerOps;
struct RS_PlayerStats;
struct RS_Social;
struct VarCManager;
struct VarPManager;

struct PlayerData*
PlayerData_New(void);
void
PlayerData_Free(struct PlayerData* data); /* NULL is fine */

/* v3's own structs, for v3's own functions that write into them: its host of the scripts, its
 * loaders. Whoever else wants something of the player asks the functions of playerdata/. Which
 * files may call it is in tools/boundaries.py. */
struct V3PlayerData
{
    struct VarPManager* varps;
    struct VarCManager* varcs;
    struct RS_PlayerStats* stats;
    struct InvManager* inventories;
    struct RS_Social* friends;
    int* chat_filters; /* by enum RS_UIChatFilter */
    struct RS_PlayerOps* player_options;
    struct LootStore* loot;
};
struct V3PlayerData
PlayerData_GetV3Data(struct PlayerData* data);

#endif
