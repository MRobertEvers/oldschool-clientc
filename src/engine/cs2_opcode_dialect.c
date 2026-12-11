#include "cs2_opcode_dialect.h"


#include <assert.h>

struct CS2VM2_Dialect const*
CS2_DialectForCache(const struct RSCache* cache)
{
    assert(cache);
    if( RSCache_IsRs2Dat2(cache) )
        return &CS2VM2_DIALECT_RS2_634;
    if( cache->game == RSCACHE_GAME_OLDSCHOOL && cache->revision != RSCACHE_REVISION_UNKNOWN )
    {
        /* The launch build (16 Feb 2013) on dat2: its own dialect. */
        if( cache->revision == 1 && cache->epoch == RSCACHE_EPOCH_DAT2 )
            return &CS2VM2_DIALECT_OSRS_1;
        if( cache->revision <= 229 )
            return &CS2VM2_DIALECT_OSRS_229;
        if( cache->revision == 230 )
            return &CS2VM2_DIALECT_OSRS_230;
        if( cache->revision >= 243 )
            return &CS2VM2_DIALECT_OSRS_243;
    }
    return &CS2VM2_DIALECT_OSRS;
}
