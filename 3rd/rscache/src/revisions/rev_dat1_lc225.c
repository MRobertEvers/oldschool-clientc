#include "revisions.h"

/*
 * LostCity revision 225 (May 2004) -- the world manifests/manifest_rs225lc.ini
 * boots, streamed off a 2004scapeServer checkout at ENGINE_REVISION=225.
 *
 * Its configs, maps, sprites, fonts and textures are the 2004 formats the
 * 245.2 profile decodes; one record is not: the interface component
 * (LostCity_JavaClient branch 225, Component.unpack) has no alpha byte, a
 * one-byte child count, no `swappable` inventory flag and two colours after a
 * rect's or text's colour where 245.2 has three. That is the component codec's
 * version 1 (dat1_config_component.c).
 *
 * The models and animations of this era are not idx1 / idx2 files at all but
 * streams in the `models` jag archive; the client's cache source answers them
 * in the later layout (src/platform/platform_x_io_jag.h), so no codec here
 * sees the difference.
 */

struct RSCache
RSCache_ProfileDat1Lc225(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_RS2;
    cache.epoch = RSCACHE_EPOCH_DAT1;
    cache.revision = 225;
    cache.quirks = RSCACHE_QUIRK_NONE;
    cache.codec[RSCACHE_TYPE_COMPONENT] = 1;

    cache.rev = &RSCACHE_REV_LC225;

    return cache;
}
