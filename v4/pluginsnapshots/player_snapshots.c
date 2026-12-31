#include "pluginsnapshots/player_snapshots.h"

#include "game/rs_loot_store.h"
#include "game/rs_player_stats.h"
#include "inv/inv_manager.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

static void
store_if_wanted(
    int* out,
    int value)
{
    if( out )
        *out = value;
}

/* ---- skills ---- */

static bool
is_skill(int skill)
{
    return skill >= 0 && skill < RS_PLAYER_STATS_SKILL_COUNT;
}

bool
PluginSnapshots_ReadSkillLevels(
    struct RS_PlayerStats const* stats,
    int skill,
    int* current_level,
    int* base_level)
{
    assert(stats);
    if( !is_skill(skill) )
        return false;
    store_if_wanted(current_level, stats->current_level[skill]);
    store_if_wanted(base_level, stats->base_level[skill]);
    return true;
}

bool
PluginSnapshots_ReadSkillXp(
    struct RS_PlayerStats const* stats,
    int skill,
    int* xp,
    int* level_xp,
    int* next_level_xp)
{
    int level;

    assert(stats);
    if( !is_skill(skill) || stats->last_seen_level[skill] == 0 )
        return false;
    level = stats->base_level[skill] < 1 ? 1 : stats->base_level[skill];
    store_if_wanted(xp, stats->xp[skill]);
    store_if_wanted(level_xp, level >= 2 ? stats->level_xp[level - 2] : 0);
    store_if_wanted(
        next_level_xp, level < RS_PLAYER_STATS_LEVEL_MAX ? stats->level_xp[level - 1] : 0);
    return true;
}

/* ---- containers ---- */

int
PluginSnapshots_GetContainerId(int inventory)
{
    return inventory == TORIRS_INVENTORY_BACKPACK ? INV_MANAGER_CONTAINER_BACKPACK
           : inventory == TORIRS_INVENTORY_WORN   ? INV_MANAGER_CONTAINER_WORN
           : inventory == TORIRS_INVENTORY_BANK   ? INV_MANAGER_CONTAINER_BANK
                                                  : INV_MANAGER_CONTAINER_NONE;
}

int
PluginSnapshots_CountContainerSlots(
    struct InvManager const* inventories,
    int container)
{
    assert(inventories);
    return container >= 0 && InvManager_FindContainer(inventories, container)
               ? InvManager_Size(inventories, container)
               : 0;
}

bool
PluginSnapshots_ReadContainerSlot(
    struct InvManager const* inventories,
    int container,
    int slot,
    int* obj,
    int* count)
{
    if( slot < 0 || slot >= PluginSnapshots_CountContainerSlots(inventories, container) )
        return false;
    store_if_wanted(obj, InvManager_GetObj(inventories, container, slot));
    store_if_wanted(count, InvManager_GetNum(inventories, container, slot));
    return true;
}

/* ---- loot ---- */

static struct LootSource const*
find_loot_source(
    struct LootStore const* loot,
    int source_id)
{
    for( int i = 0; i < loot->source_count; i++ )
        if( loot->sources[i].id == source_id )
            return &loot->sources[i];
    return NULL;
}

bool
PluginSnapshots_ReadLootSource(
    struct LootStore const* loot,
    int index,
    struct ToriRS_LootSource* out)
{
    struct LootSource const* source;

    assert(loot);
    assert(index >= 0);
    assert(out);
    if( index >= loot->source_count )
        return false;
    source = &loot->sources[index];
    *out = (struct ToriRS_LootSource){
        .id = source->id,
        .row_count = source->row_count,
        .kill_count = source->kill_count,
    };
    snprintf(out->name, sizeof(out->name), "%s", source->name ? source->name : "");
    return true;
}

bool
PluginSnapshots_ReadLootRow(
    struct LootStore const* loot,
    int source_id,
    int index,
    struct ToriRS_LootRow* out)
{
    struct LootSource const* const source = find_loot_source(loot, source_id);

    assert(index >= 0);
    assert(out);
    if( !source || index >= source->row_count )
        return false;
    *out = (struct ToriRS_LootRow){
        .obj_id = source->rows[index].obj_id,
        .quantity = source->rows[index].qty,
        .value = source->rows[index].value,
    };
    return true;
}

bool
PluginSnapshots_HasLootSource(
    struct LootStore const* loot,
    int source_id)
{
    return find_loot_source(loot, source_id) != NULL;
}
