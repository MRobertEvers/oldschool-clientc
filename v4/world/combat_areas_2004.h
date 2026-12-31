#ifndef V4_WORLD_COMBAT_AREAS_2004_H
#define V4_WORLD_COMBAT_AREAS_2004_H

/*
 * The places of 2004 where players may fight each other: the wilderness and the Duel Arena, which
 * the client knows by their tiles (Client.java, updateWorldLocation). A table, without state.
 */
#include <stdbool.h>

struct CombatArea
{
    int wilderness_level; /* 0: it is not the wilderness */
    bool is_arena;        /* a ring of the Duel Arena, where a duel is fought */
    bool is_duel_lobby;   /* round the rings: here a player is challenged */
};
/* What this tile of the whole world is. */
struct CombatArea
CombatAreas2004_FindAreaAt(
    int x,
    int z);

#endif
