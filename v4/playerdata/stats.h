#ifndef V4_PLAYERDATA_STATS_H
#define V4_PLAYERDATA_STATS_H

/* Skills, run energy, weight, and the tile that the player is on. A skill's level is worked out
 * from its experience, and the combat level from the skills. */
#include <stdbool.h>

struct PlayerData;
struct RS_PlayerStats;

struct RS_PlayerStats const*
PlayerData_GetStats(struct PlayerData const* data);

/* `level`: as it is now, with what was eaten or lost. */
void
PlayerData_SetStat(
    struct PlayerData* data,
    int stat,
    int level,
    int xp);
/* `hundredths`: the same, of a percent. */
void
PlayerData_SetRunEnergy(
    struct PlayerData* data,
    int percent,
    int hundredths);
void
PlayerData_SetRunWeight(
    struct PlayerData* data,
    int weight);
/* A tile of the whole map. False: it is the one that it was. */
bool
PlayerData_SetTile(
    struct PlayerData* data,
    int x,
    int z);
/* The level by experience that the skill had when this was last called; 0 before the first. To tell
 * an advance from a potion. */
int
PlayerData_TakePreviousLevel(
    struct PlayerData* data,
    int stat);

#endif
