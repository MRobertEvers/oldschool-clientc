#ifndef RSCACHE_PORCELAIN_MAP_H
#define RSCACHE_PORCELAIN_MAP_H

/*
 * Porcelain (src/porcelain/README.md): loads AND decodes, from an open dat2
 * disk. The plumbing it calls is public; an application that loads its own
 * bytes calls that instead. Plumbing never includes this header.
 *
 * Map squares: terrain (`mX_Z`) and locs (`lX_Z`), named or region-grouped.
 */

struct RSCache_Dat2Disk;
struct RSCache_MapTerrain;
struct RSCache_MapLocs;

/** Resolve, load and decode the terrain of square (map_x, map_z) with the
 *  disk's profile's terrain flags. NULL, with a message, on any failure. */
struct RSCache_MapTerrain*
RSCache_PorcelainMapTerrainNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z);

/** Resolve, load (decrypting with the disk's XTEA key when the profile's maps
 *  are encrypted) and decode the locs of square (map_x, map_z). The disk must
 *  carry a profile. NULL, with a message, on any failure. */
struct RSCache_MapLocs*
RSCache_PorcelainMapLocsNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int map_x,
    int map_z);

#endif
