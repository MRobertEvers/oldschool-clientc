#ifndef RSCACHE_TEST_ORACLE_PINS_H
#define RSCACHE_TEST_ORACLE_PINS_H

/*
 * What the verbatim pre-forms obj / npc / loc / seq / bas oracles read that
 * the library no longer has.
 *
 * Before the revision tables, the profile functions (src/revisions/rev_*.c)
 * pinned `codec[RSCACHE_TYPE_LOC / NPC / OBJ / SEQUENCE / BAS]`, and the old
 * Flags / CodecVersion derivations read those pins. The tables replaced them and the pins were deleted, so an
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
#ifndef RSCACHE_SEQUENCE_ARCHIVE_REV_220
/** Archive revision at which the frame-sound record split (game rev 220). */
#define RSCACHE_SEQUENCE_ARCHIVE_REV_220 1141
/** Archive revision at which the weight byte appeared (game rev 226). */
#define RSCACHE_SEQUENCE_ARCHIVE_REV_226 1268
#endif
#ifndef RSCACHE_CODEC_LOC_OSRS
#define RSCACHE_CODEC_LOC_OSRS 1
#define RSCACHE_CODEC_LOC_RS2 2
#define RSCACHE_CODEC_LOC_RS2_727 3
#define RSCACHE_CODEC_LOC_RS2_530 4
#endif

/** `p` with the obj / npc / loc / seq / bas pins its profile function used to
 *  set (the stock and quirk builds of a revision alike). */
static inline struct RSCache
oracle_historical_pins(struct RSCache p)
{
    if( p.epoch != RSCACHE_EPOCH_DAT2 )
        return p;
    if( p.game == RSCACHE_GAME_OLDSCHOOL )
    {
        if( p.revision == 184 )
            p.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V1;
        else if( p.revision >= 230 && p.revision <= 243 && p.revision != 240 )
            p.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V3;
        return p;
    }
    if( p.game != RSCACHE_GAME_RS2 )
        return p;
    if( p.revision == 530 || p.revision == 558 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_530;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_530;
        p.codec[RSCACHE_TYPE_SEQUENCE] = p.revision == 530 ? RSCACHE_CODEC_SEQUENCE_RS2_530
                                                           : RSCACHE_CODEC_SEQUENCE_RS2_727;
    }
    else if( p.revision == 634 || p.revision == 643 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_634;
        p.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_RS2_727;
    }
    else if( p.revision == 727 )
    {
        p.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_RS2_727;
        p.codec[RSCACHE_TYPE_NPC] = RSCACHE_CODEC_NPC_RS2_BUILD669;
        p.codec[RSCACHE_TYPE_OBJ] = RSCACHE_CODEC_OBJ_RS2_BUILD670;
        p.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_RS2_727;
        p.codec[RSCACHE_TYPE_BAS] = RSCACHE_CODEC_BAS_RS2_727;
    }
    return p;
}

#endif
