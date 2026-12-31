#ifndef V4_PLUGINSNAPSHOTS_PLAYER_SNAPSHOTS_H
#define V4_PLUGINSNAPSHOTS_PLAYER_SNAPSHOTS_H

/*
 * WHAT A PLUGIN READS OF THE PLAYER: skills, containers, and the loot that is written down, in the
 * words of v3's contract with plugins (plugin/torirs_plugin_types.h).
 */
#include "plugin/torirs_plugin_types.h"

#include <stdbool.h>

struct InvManager;
struct LootStore;
struct RS_PlayerStats;

/* Each value that is wanted: NULL, it is not. False: there is no such skill. */
bool
PluginSnapshots_ReadSkillLevels(
    struct RS_PlayerStats const* stats,
    int skill,
    int* current_level,
    int* base_level);
/* `level_xp`, `next_level_xp`: where this level and the next begin. False: the server has not said
 * it yet, and the numbers of a new account are no reading. */
bool
PluginSnapshots_ReadSkillXp(
    struct RS_PlayerStats const* stats,
    int skill,
    int* xp,
    int* level_xp,
    int* next_level_xp);

/* The server's number of a container that the contract names (TORIRS_INVENTORY_...);
 * INV_MANAGER_CONTAINER_NONE: it has no such name. */
int
PluginSnapshots_GetContainerId(int inventory);
/* 0: the server has sent no such container. */
int
PluginSnapshots_CountContainerSlots(
    struct InvManager const* inventories,
    int container);
/* False: there is no such slot. */
bool
PluginSnapshots_ReadContainerSlot(
    struct InvManager const* inventories,
    int container,
    int slot,
    int* obj,
    int* count);

/* By their index, from 0. False: there are no more. */
bool
PluginSnapshots_ReadLootSource(
    struct LootStore const* loot,
    int index,
    struct ToriRS_LootSource* out);
bool
PluginSnapshots_ReadLootRow(
    struct LootStore const* loot,
    int source_id,
    int index,
    struct ToriRS_LootRow* out);
bool
PluginSnapshots_HasLootSource(
    struct LootStore const* loot,
    int source_id);

#endif
