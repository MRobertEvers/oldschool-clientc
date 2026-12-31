#ifndef V4_PLAYERDATA_LOOT_H
#define V4_PLAYERDATA_LOOT_H

/* What the player's kills have dropped, as the scripts of the loot tracker write it down. */

struct LootStore;
struct PlayerData;

struct LootStore const*
PlayerData_GetLoot(struct PlayerData const* data);
/* Of one that is not written down: nothing. */
void
PlayerData_RemoveLootSource(
    struct PlayerData* data,
    int source);

#endif
