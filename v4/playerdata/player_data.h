#ifndef V4_PLAYERDATA_PLAYER_DATA_H
#define V4_PLAYERDATA_PLAYER_DATA_H

/*
 * PlayerData owns what the server and the scripts have said of the player: the variables
 * (playerdata/variables.h), the skills (stats.h), the inventories (inventories.h), and
 * who is a friend and who is ignored (friends.h).
 *
 * It is told a change as plain values, makes it, and answers what is asked. It informs nobody: whom
 * a change concerns is GameCore's to know (game/changes.c).
 */

struct InvManager;
struct PlayerData;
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
};
struct V3PlayerData
PlayerData_GetV3Data(struct PlayerData* data);

#endif
