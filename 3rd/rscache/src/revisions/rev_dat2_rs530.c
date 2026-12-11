#include "revisions.h"

#include "../datatypes/dat2_config_obj.h"
#include "../datatypes/dat2_config_sequence.h"

/*
 * RuneScape 2, rev 530 — the January 2009 source cache for the marked
 * 2009scape Summoning lane.
 *
 * The boundary declarations here are the important part.  Revision 530 is the
 * first FRAMEMAP_V3 build, but it is still a FRAME_V1 build (FRAME_V2 starts at
 * 610).  In particular, do not copy rs643's explicit FRAME_V2 pin: doing so
 * consumes a byte which is not present and shifts every transform in the
 * archive.
 *
 * Sequence and obj are different streams from both contemporary OldSchool and
 * the later RS2 branches: the sequence codec is pinned here, the obj form is
 * the revision table's (tables/rs530.c).
 */

struct RSCache
RSCache_ProfileDat2Rs530(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_RS2;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 530;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.codec[RSCACHE_TYPE_OVERLAY] = RSCACHE_CODEC_FLO_RS2;
    cache.codec[RSCACHE_TYPE_UNDERLAY] = RSCACHE_CODEC_FLO_RS2;
    cache.codec[RSCACHE_TYPE_FRAMEMAP] = RSCACHE_CODEC_FRAMEMAP_V3;
    cache.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_RS2_530;

    /* obj / npc / loc layouts are the revision table's slots (RSCACHE_REV_RS530),
     * not codec pins. */
    /* FRAME is deliberately derived: rev 530 is FRAME_V1, below threshold 610. */
    cache.rev = &RSCACHE_REV_RS530;

    return cache;
}
