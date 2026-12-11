#ifndef RSCACHE_FORMS_MISC_MAP_FORMS_H
#define RSCACHE_FORMS_MISC_MAP_FORMS_H

/*
 * Map squares: the terrain tile stream and how a revision stores its loc file.
 *
 *   form               what                                  old flag / gate
 *   map_terrain_v1     tile codes and overlay ids are u8     RSCACHE_MAP_TERRAIN_DECODE_U8
 *   map_terrain_v2     tile codes and overlay ids are u16    RSCACHE_MAP_TERRAIN_DECODE_U16
 *                      (OldSchool 209 on)
 *   map_locs_plain_v1  the loc file is stored plain          MapLocsEncrypted == false
 *   map_locs_xtea_v1   the loc file is XTEA-encrypted        MapLocsEncrypted == true
 *                      (OldSchool below 237, RS2 dat2 from 414; never on the
 *                      Void builds, which are tables of their own)
 *
 * A terrain form is the 4 x 64 x 64 tile loop only. Allocation, the bytes past
 * the last tile, and the height fixup are the same for every layout and stay
 * in src/datatypes/maps.c.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../../datatypes/maps.h"
#include "../../rsbuffer.h"

#include <stdbool.h>
#include <stdint.h>

struct RSCache_MapTerrainForm
{
    const char* name;
    /** Read every tile of `terrain` (level, then x, then z) from `buffer`. */
    void (*decode)(
        struct RSCache_MapTerrain* terrain,
        struct RSCache_Buffer* buffer);
    /** Write every tile of `terrain`; the caller has checked `encode_bound`. */
    void (*encode)(
        const struct RSCache_MapTerrain* terrain,
        struct RSCache_Buffer* buffer);
    /** Worst case bytes `encode` writes, plus 64 bytes of slack. */
    uint32_t encode_bound;
};

struct RSCache_MapLocsForm
{
    const char* name;
    /** The square's loc archive is XTEA-encrypted and needs its key. */
    bool xtea;
};

extern const struct RSCache_MapTerrainForm map_terrain_v1;
extern const struct RSCache_MapTerrainForm map_terrain_v2;
extern const struct RSCache_MapLocsForm map_locs_plain_v1;
extern const struct RSCache_MapLocsForm map_locs_xtea_v1;

#endif
