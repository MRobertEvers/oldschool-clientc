#include "revisions.h"

#include "datatypes/dat2_config_sequence.h"

/*
 * OSRS revision 243 (`cache.osrs243`, OpenRS2 #2778, 2026-12-01; the first 243
 * cache was #2777, 2026-11-25). Fetched by tools/fetch_cache_osrs243.sh.
 */

struct RSCache
RSCache_ProfileDat2Osrs243(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 243;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V3;

    cache.rev = &RSCACHE_REV_OSRS243;

    return cache;
}
