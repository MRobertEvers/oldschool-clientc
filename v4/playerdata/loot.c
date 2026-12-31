#include "playerdata/loot.h"

#include "game/rs_loot_store.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

struct LootStore const*
PlayerData_GetLoot(struct PlayerData const* data)
{
    assert(data);
    return &data->loot;
}

void
PlayerData_RemoveLootSource(
    struct PlayerData* data,
    int source)
{
    assert(data);
    LootStore_RemoveById(&data->loot, source);
}
