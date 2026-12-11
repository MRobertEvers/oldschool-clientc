#include "revisions.h"

/*
 * RS2 revision 377 on the jagfile container (`cache.rs377`): the identity
 * (rs2, dat1, 377, no quirks).
 *
 * dat1 like lc254 -- config records in the config jagfile, newline-terminated
 * strings, narrow ids -- and every config slot is lc254's. It differs in its
 * sound effects: 377 is past the rt4 mixer rewrite, so a synth record is
 * synth_v2 (the trailing filter, since 289) packed in the dat1 bank and mixed
 * with synth_mix_v2. Its models keep the stamp sniff the pre-table code gave
 * every profile (no census of cache.rs377 has narrowed it to OB2 only).
 *
 * Every slot is what the pre-table derivation (the per-area if-ladders) gave
 * this identity; test_revs pins them.
 *
 * manifests/manifest_rs377lc.ini boots cache.rs377 under revision=254 (the
 * lc254 UI and protocol); this profile is for callers that state 377.
 */

struct RSCache
RSCache_ProfileDat1Rs377(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_RS2;
    cache.epoch = RSCACHE_EPOCH_DAT1;
    cache.revision = 377;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.rev = &RSCACHE_REV_RS377;

    return cache;
}
