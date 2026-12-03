#ifndef SRC_EDITOR_EDITOR_DERIVE_H
#define SRC_EDITOR_EDITOR_DERIVE_H

/**
 * Authored document -> what the renderer draws.
 *
 * Its own translation unit, and the only part of the editor that links the
 * cache codec. The document layer beside it is plain data — tiles, a loc list,
 * dirty flags — and stays testable without a cache; this is the one edge that
 * needs one, so it is the one file that pays for it.
 */

#include "editor_types.h"

struct ToriRS_MapTerrain;
struct ToriRS_MapFloor;
struct ToriRS_MapTile;
struct ToriRS_MapLocs;
struct RSCache;

/**
 * Authored tiles -> the renderer's terrain.
 *
 * The square stores what the file says (ToriRS_MapTile: ids, settings,
 * shape, the authored height and whether there was one) and resolves heights
 * on read with the cache fixup's own rule (ToriRS_MapTerrainColumn), so the
 * editor and the game cannot disagree about what its map looks like.
 *
 * `out_terrain` is a terrain (zeroed, or one derived before): what it held is
 * replaced. `profile` supplies the tile-attribute widths, an era difference
 * (u8 before OldSchool 209, u16 after).
 *
 * Returns 1.
 */
int
Editor_SquareDeriveTerrain(
    const struct Editor_Square* square,
    const struct RSCache* profile,
    struct ToriRS_MapTerrain* out_terrain);

/**
 * One tile of a square, derived exactly as Editor_SquareDeriveTerrain derives
 * it -- the per-tile form the EDIT world's tile_set takes.
 *
 * A tile's resolved height depends on nothing but its own column: Perlin noise
 * at its absolute coordinates on level 0, the level below plus its own
 * authored step above that. So one tile costs a walk up its column, not a
 * square's fixup, which is what lets a brush stroke derive only the tiles it
 * touched. The levels above the one edited move with it (a height edit on
 * level 0 lifts every floor stacked on that column), which is why
 * Editor_TileDeriveColumn exists beside it.
 *
 * `x`, `z` are square-local (0..63), `level` 0..3. Agreement with the square
 * derive is checked tile for tile by edit_world_test.
 */
void
Editor_TileDerive(
    const struct Editor_Square* square,
    int x,
    int z,
    int level,
    struct ToriRS_MapFloor* out_floor);

/** One authored tile as the square stores it. */
struct ToriRS_MapTile
Editor_TileStored(const struct Editor_Tile* tile);

/** All four levels of one column into `out_floors[0..3]`. */
void
Editor_TileDeriveColumn(
    const struct Editor_Square* square,
    int x,
    int z,
    struct ToriRS_MapFloor* out_floors);

/**
 * Authored locs -> the renderer's scenery list.
 *
 * A straight copy: unlike heights, loc placements mean on screen exactly what
 * the file says. `out_locs->locs` is allocated here and owned by the caller.
 */
int
Editor_SquareDeriveLocs(
    const struct Editor_Square* square,
    struct ToriRS_MapLocs* out_locs);

#endif
