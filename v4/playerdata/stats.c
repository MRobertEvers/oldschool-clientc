#include "playerdata/stats.h"

#include "game/rs_player_stats.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

struct RS_PlayerStats const*
PlayerData_GetStats(struct PlayerData const* data)
{
    assert(data);
    return &data->stats;
}

void
PlayerData_SetStat(
    struct PlayerData* data,
    int stat,
    int level,
    int xp)
{
    assert(data);
    assert(stat >= 0);
    assert(stat < RS_PLAYER_STATS_SKILL_COUNT);
    RS_PlayerStats_SetXp(&data->stats, stat, xp);
    data->stats.current_level[stat] = level;
    RS_PlayerStats_RecomputeCombatLevel(&data->stats);
}

void
PlayerData_SetRunEnergy(
    struct PlayerData* data,
    int percent,
    int hundredths)
{
    assert(data);
    data->stats.run_energy = percent;
    data->stats.run_energy_raw = hundredths;
}

void
PlayerData_SetRunWeight(
    struct PlayerData* data,
    int weight)
{
    assert(data);
    data->stats.run_weight = weight;
}

bool
PlayerData_SetTile(
    struct PlayerData* data,
    int x,
    int z)
{
    assert(data);
    if( x == data->stats.coord_x && z == data->stats.coord_z )
        return false;
    data->stats.coord_x = x;
    data->stats.coord_z = z;
    return true;
}

int
PlayerData_TakePreviousLevel(
    struct PlayerData* data,
    int stat)
{
    int before;

    assert(data);
    assert(stat >= 0);
    assert(stat < RS_PLAYER_STATS_SKILL_COUNT);
    before = data->stats.last_seen_level[stat];
    data->stats.last_seen_level[stat] = data->stats.base_level[stat];
    return before;
}
