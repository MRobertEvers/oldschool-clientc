#ifndef V4_CONDITIONS_H
#define V4_CONDITIONS_H

/*
 * THE CONDITIONS of an old interface (CS1): what a component of 2004 has in place of a script. Each
 * is a short sum of numbers of the player; compared with another number it says whether the
 * component is "active" (it has another colour, text or picture then), or it is written into the
 * text, in place of "%1".
 *
 * They are worked out when a number that one of them reads is another one, and not in each frame.
 * So WHOEVER CHANGES SUCH A NUMBER TELLS, by its kind:
 *
 *     opcode                                          reads
 *      1  2  3  6   level, base level, experience     CONDITION_STATS
 *      9            the sum of all levels             CONDITION_STATS
 *      8            the combat level                  CONDITION_STATS: it is made of them
 *      4 10         how many of an item               CONDITION_INVENTORIES
 *      5  7 13      a varp, a part of it, a bit       CONDITION_VARPS
 *     14            a varbit                          CONDITION_VARPS
 *     11            the run energy                    CONDITION_ENERGY
 *     12            the weight                        CONDITION_WEIGHT
 *     18 19         the player's tile                 CONDITION_PLACE
 *     15 16 17 20   nothing: minus, divided, times, a number
 *
 * The result is written into v3's node: v3's host of these scripts works on the tree, as the one of
 * the newer scripts does.
 */
#include "game/rs_cs1_host.h"

#include <stdbool.h>
#include <stdint.h>

enum ConditionInput
{
    CONDITION_STATS = 1 << 0,
    CONDITION_INVENTORIES = 1 << 1,
    CONDITION_VARPS = 1 << 2,
    CONDITION_ENERGY = 1 << 3,
    CONDITION_WEIGHT = 1 << 4,
    CONDITION_PLACE = 1 << 5,
    /* A component has come, or has another text. */
    CONDITION_COMPONENTS = 1 << 6
};

struct Conditions
{
    struct RS_CS1Host host;
    unsigned told;  /* of enum ConditionInput, since the last time */
    unsigned reads; /* what those that are there read */
    int count;      /* so many were there when that was looked up */
    uint32_t tree_changes;
};

void
Conditions_Init(
    struct Conditions* c,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct RS_PlayerStats* stats);
void
Conditions_Tell(
    struct Conditions* c,
    enum ConditionInput what);
/* One of them reads it, of those that are there: who would have to work it out first may ask. */
bool
Conditions_Read(
    struct Conditions* c,
    enum ConditionInput what);
/* Once in a step. True: one is another one now. */
bool
Conditions_Update(struct Conditions* c);

#endif
