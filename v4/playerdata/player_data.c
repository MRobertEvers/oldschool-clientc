#include "playerdata/player_data.h"

#include "mem/torirs_mem.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

struct PlayerData*
PlayerData_New(void)
{
    struct PlayerData* const data = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*data));

    assert(data);
    PlayerData_InitVariables(data);
    RS_PlayerStats_Init(&data->stats);
    InvManager_Init(&data->inventories);
    RS_Social_Init(&data->friends);
    LootStore_Init(&data->loot);
    PlayerData_ResetMenuOptions(data, false);
    return data;
}

void
PlayerData_Free(struct PlayerData* data)
{
    if( !data )
        return;
    PlayerData_FreeVariables(data);
    InvManager_Free(&data->inventories);
    LootStore_Free(&data->loot);
    ToriMem_Free(ToriMem_Session(), data);
}

struct V3PlayerData
PlayerData_GetV3Data(struct PlayerData* data)
{
    assert(data);
    return (struct V3PlayerData){ .varps = &data->varps,
                                  .varcs = &data->varcs,
                                  .stats = &data->stats,
                                  .inventories = &data->inventories,
                                  .friends = &data->friends,
                                  .chat_filters = data->chat_filters,
                                  .player_options = &data->player_options,
                                  .loot = &data->loot };
}
