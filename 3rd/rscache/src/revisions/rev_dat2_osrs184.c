#include "revisions.h"

/*
 * Stock OSRS revision 184: the identity (oldschool, dat2, 184, no quirks).
 *
 * Its own table because the Kronos build of 184 (rev_dat2_osrs184_kronos.c)
 * is a different identity. Its forms are, today, the Kronos table's: at 184
 * both predate every modern layout gate (sequence v1, pre-220 loc payloads,
 * pre-210 npc head icons) -- and the loc layout too. The pre-table derivation
 * gave stock 184 loc_osrs_v1 (an ambient_sound_retain byte after 78/79), but
 * the real Jagex 184 dump (OpenRS2 #109, `cache.osrs184`) has no such byte:
 * 717 of its 37,445 locs misread under loc_osrs_v1 and all consume exactly
 * under loc_osrs_kronos_v1 (tools/formcensus --allforms). So this table names
 * loc_osrs_kronos_v1; every other slot is the old derivation's, and test_revs
 * pins them.
 */

struct RSCache
RSCache_ProfileDat2Osrs184(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 184;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.rev = &RSCACHE_REV_OSRS184;

    return cache;
}
