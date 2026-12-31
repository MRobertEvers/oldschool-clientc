/*
 * map_locs_plain_v1 / map_locs_xtea_v1: how a revision stores a square's loc
 * file (map_forms.h). The record inside is the same; what differs is whether
 * the archive must be decrypted with the square's key first.
 *
 * XTEA: OldSchool below 237 (from 237 the archives are plain and no keys
 * ship); RS2 dat2 from 414. Plain: dat1 (no dat2 map table at all), OldSchool
 * 237 on, and the Void 634/643 builds, whose locs were pre-decrypted
 * (RemoveXteas) -- tables of their own (rs634_void, rs643_void). Whether a key
 * file holds a key for a square cannot answer this: a missing key on an
 * encrypted square yields zero locs, and a key applied to plain data corrupts
 * it silently.
 */

#include "map_forms.h"

const struct RSCache_MapLocsForm map_locs_plain_v1 = {
    .name = "map_locs_plain_v1",
    .xtea = false,
};

const struct RSCache_MapLocsForm map_locs_xtea_v1 = {
    .name = "map_locs_xtea_v1",
    .xtea = true,
};
