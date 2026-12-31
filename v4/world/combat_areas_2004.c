#include "world/combat_areas_2004.h"

static bool
is_within(
    int value,
    int first,
    int last)
{
    return value >= first && value <= last;
}

/* Six rings, two beside each other and three rows, all in one map square. */
static bool
is_in_arena_ring(
    int x,
    int z)
{
    int const x_in_square = x - 3328;
    int const z_in_square = z - 3200;

    return (is_within(x_in_square, 4, 29) || is_within(x_in_square, 36, 61)) &&
           (is_within(z_in_square, 6, 20) || is_within(z_in_square, 25, 39) ||
            is_within(z_in_square, 44, 58));
}

static int
find_wilderness_level(
    int x,
    int z)
{
    int const first_row = is_within(z, 3520, 6399)    ? 3520
                          : is_within(z, 9920, 12799) ? 9920 /* its dungeons */
                                                      : -1;

    return first_row >= 0 && is_within(x, 2944, 3391) ? (z - first_row) / 8 + 1 : 0;
}

struct CombatArea
CombatAreas2004_FindAreaAt(
    int x,
    int z)
{
    bool const is_arena = is_in_arena_ring(x, z);

    return (struct CombatArea){
        .wilderness_level = find_wilderness_level(x, z),
        .is_arena = is_arena,
        .is_duel_lobby = !is_arena && is_within(x, 3328, 3393) && is_within(z, 3203, 3325),
    };
}
