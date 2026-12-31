#ifndef TORIRS_MAP_FROM_RSCACHE_H
#define TORIRS_MAP_FROM_RSCACHE_H

#include "engine/torirs_types.h"

#include <rscache.h>

/** The decoded square in the client's form (ToriRS_MapTerrain): its stored
 *  fields only. `src` may be fixed up or raw; its `height` is not read. */
struct ToriRS_MapTerrain*
ToriRS_MapTerrainFromRSCache(
    int map_x,
    int map_z,
    const struct RSCache_MapTerrain* src);

/**
 * Replace one level with `tiles` (TORIRS_MAP_TERRAIN_X * _Z of them, indexed
 * x + z * TORIRS_MAP_TERRAIN_X). Only the non-zero tiles are kept; a level of
 * nothing but zero tiles is left absent.
 */
void
ToriRS_MapTerrainSetLevel(
    struct ToriRS_MapTerrain* terrain,
    int level,
    const struct ToriRS_MapTile* tiles);

/**
 * Write one tile (square-local x, z). Makes its level when it was absent and
 * grows it by one when the tile was not stored -- the editor's per-column
 * write; a whole square goes through ToriRS_MapTerrainSetLevel.
 */
void
ToriRS_MapTerrainSetTile(
    struct ToriRS_MapTerrain* terrain,
    int x,
    int z,
    int level,
    struct ToriRS_MapTile tile);

/** Drop every level: every tile reads as the zero tile. */
void
ToriRS_MapTerrainClear(struct ToriRS_MapTerrain* terrain);

/**
 * One column's four floors (square-local x, z) into `out_floors[0..3]`, each
 * with its RESOLVED height: RSCache_MapTerrainFixup's rule applied to the
 * stored authored heights -- Perlin at the square's world coordinates on
 * level 0 where none was authored, the level below plus the authored step
 * above it.
 */
void
ToriRS_MapTerrainColumn(
    const struct ToriRS_MapTerrain* terrain,
    int x,
    int z,
    struct ToriRS_MapFloor* out_floors);

struct ToriRS_MapLocs*
ToriRS_MapLocsFromRSCache(const struct RSCache_MapLocs* src);

#endif
