#include "revisions.h"

#include "datatypes/dat2_config_sequence.h"

/*
 * Stock OSRS revision 184: the identity (oldschool, dat2, 184, no quirks).
 *
 * Its own table because the Kronos build of 184 (rev_dat2_osrs184_kronos.c)
 * is a different client: Kronos writes loc opcodes 78/79 without the
 * ambient_sound_retain byte a stock client of the same revision writes, so a
 * stock 184 cache reads its locs with loc_osrs_v1, not loc_osrs_kronos_v1.
 * Every other slot is the Kronos table's: at 184 both predate every modern
 * layout gate (sequence v1, pre-220 loc payloads, pre-210 npc head icons).
 *
 * Every slot is what the pre-table derivation (the per-area if-ladders) gave
 * this identity; test_revs pins them.
 *
 * Note `cache.osrs184` is NOT read with this profile: that cache carries the
 * Kronos loc shape (EXCEPTIONS.md D9: its loc records consume exactly only with
 * the quirk), so it is opened as "kronos" / "osrs184_kronos".
 */

struct RSCache
RSCache_ProfileDat2Osrs184(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 184;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V1;

    cache.rev = &RSCACHE_REV_OSRS184;

    return cache;
}
