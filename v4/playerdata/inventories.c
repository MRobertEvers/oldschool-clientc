#include "playerdata/inventories.h"

#include "inv/inv_manager.h"
#include "net/rev/revpacket.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

struct InvManager const*
PlayerData_GetInventories(struct PlayerData const* data)
{
    assert(data);
    return &data->inventories;
}

int
PlayerData_CountInventorySlots(
    struct PlayerData const* data,
    int inv)
{
    assert(data);
    return InvManager_Size(&data->inventories, inv);
}

bool
PlayerData_GetItem(
    struct PlayerData const* data,
    int inv,
    int slot,
    int* obj,
    int* count)
{
    struct InvSlot in;

    assert(data);
    assert(obj);
    assert(count);
    if( !InvManager_GetSlot(&data->inventories, inv, slot, &in) )
        return false;
    *obj = in.obj_id;
    *count = in.obj_count;
    return true;
}

void
PlayerData_SetInventory(
    struct PlayerData* data,
    int inv,
    int const* objs,
    int const* counts,
    int slots)
{
    assert(data);
    assert(inv >= 0);
    (void)InvManager_ServerContainer(&data->inventories, inv, slots);
    InvManager_ApplyFull(&data->inventories, inv, objs, counts, slots);
}

void
PlayerData_SetInventorySlots(
    struct PlayerData* data,
    int inv,
    struct PktUpdateInvPartialEntry const* slots,
    int count)
{
    assert(data);
    assert(inv >= 0);
    (void)InvManager_ServerContainer(&data->inventories, inv, 0);
    for( int i = 0; i < count; i++ )
        InvManager_ApplyPartial(
            &data->inventories, inv, &slots[i].slot, &slots[i].obj_id, &slots[i].count, 1);
}

void
PlayerData_EmptyInventory(
    struct PlayerData* data,
    int inv)
{
    assert(data);
    InvManager_ApplyFull(&data->inventories, inv, NULL, NULL, 0);
}

void
PlayerData_ForgetInventories(struct PlayerData* data)
{
    assert(data);
    InvManager_Free(&data->inventories);
}

void
PlayerData_SwapItems(
    struct PlayerData* data,
    int inv,
    int from,
    int to)
{
    assert(data);
    InvManager_SwapSlots(&data->inventories, inv, from, to);
}

void
PlayerData_InsertItem(
    struct PlayerData* data,
    int inv,
    int from,
    int to)
{
    int const way = to > from ? 1 : -1;

    assert(data);
    for( ; from != to; from += way )
        InvManager_SwapSlots(&data->inventories, inv, from, from + way);
}
