#include "revisions.h"

/*
 * OSRS revision 236.
 *
 * Cache-side deltas vs 235:
 *   - npc opcodes 130 idleAnimRestart, 147 zbuf=false
 *   - loc opcode 96 raise (already under OSRS_220 gate)
 */

struct RSCache
RSCache_ProfileDat2Osrs236(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 236;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.rev = &RSCACHE_REV_OSRS236;

    return cache;
}
