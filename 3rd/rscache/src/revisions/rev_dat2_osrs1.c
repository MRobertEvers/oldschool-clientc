#include "revisions.h"

#include "../datatypes/dat2_config_loc.h"

/*
 * OldSchool revision 1 — the 16 February 2013 launch build (`cache.osrs1`,
 * OpenRS2 runescape cache 241). A 2007-era engine on the JS5 container.
 *
 * Reference: the launch client's own decoders (Lost City's refactor of the
 * OS1 client, `jagex3/config`, `jagex3/js5`, `jagex3/dash3d`, ...).
 *
 * Placeholder; codec pins are filled in below once measured.
 */

struct RSCache
RSCache_ProfileDat2Osrs1(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 1;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_OSRS1;

    return cache;
}
