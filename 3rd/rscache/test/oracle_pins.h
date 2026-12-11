#ifndef RSCACHE_TEST_ORACLE_PINS_H
#define RSCACHE_TEST_ORACLE_PINS_H

/*
 * What the verbatim pre-forms obj / npc / loc oracles read that the library no
 * longer has.
 *
 * Before the revision tables, the RS2 profile functions (src/revisions/rev_*.c)
 * pinned `codec[RSCACHE_TYPE_LOC / NPC / OBJ]`, and the old Flags derivation
 * read those pins. The tables replaced them and the pins were deleted, so an
 * oracle fed a profile made today must be given them back to answer what it
 * answered then. The values are the deleted constants and assignments, as they
 * stood at the commit that removed them.
 */

#include "rscache.h"

#ifndef RSCACHE_NPC_ARCHIVE_REV_210
#define RSCACHE_NPC_ARCHIVE_REV_210 1493
#endif
#ifndef RSCACHE_CODEC_NPC_OSRS
#define RSCACHE_CODEC_NPC_OSRS 1
#define RSCACHE_CODEC_NPC_RS2 2
#define RSCACHE_CODEC_NPC_RS2_BUILD669 3
#endif
#ifndef RSCACHE_CODEC_LOC_OSRS
#define RSCACHE_CODEC_LOC_OSRS 1
#define RSCACHE_CODEC_LOC_RS2 2
#define RSCACHE_CODEC_LOC_RS2_727 3
#define RSCACHE_CODEC_LOC_RS2_530 4
#endif

/** `p` with the obj / npc / loc pins its profile function used to set. */
static inline struct RSCache
oracle_historical_pins(struct RSCache p)
{
    if( p.game != RSCACHE_GAME_RS2 || p.epoch != RSCACHE_EPOCH_DAT2 )
        return p;
    if( p.revision == 530 || p.revision == 558 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_530;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_530;
    }
    else if( p.revision == 634 || p.revision == 643 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_634;
    }
    else if( p.revision == 727 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_727;
        p.codec[RSCACHE_TYPE_NPC] = RSCACHE_CODEC_NPC_RS2_BUILD669;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_BUILD670;
    }
    return p;
}

#endif
