#include "mem/torirs_mem.h"
#include "engine/torirs_map_from_rscache.h"

#include <assert.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define TORIRS_MAP_LEVEL_TILES (TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z)

static size_t
map_level_bytes(int tile_count)
{
    return offsetof(struct ToriRS_MapTerrainLevel, tiles) +
           (size_t)tile_count * sizeof(struct ToriRS_MapTile);
}

void
ToriRS_MapTerrainSetLevel(
    struct ToriRS_MapTerrain* terrain,
    int level,
    const struct ToriRS_MapTile* tiles)
{
    struct ToriRS_MapTerrainLevel* stored;
    int count = 0;
    int n = 0;

    assert(terrain);
    assert(tiles);
    assert(level >= 0);
    assert(level < TORIRS_MAP_TERRAIN_LEVELS);

    ToriMem_Free(ToriMem_Assets(), terrain->levels[level]);
    terrain->levels[level] = NULL;

    for( int i = 0; i < TORIRS_MAP_LEVEL_TILES; i++ )
        if( !ToriRS_MapTileIsZero(tiles[i]) )
            count++;
    /* Every tile the zero tile: the level is absent, and reads say so. */
    if( count == 0 )
        return;

    stored = ToriMem_Alloc(ToriMem_Assets(), map_level_bytes(count));
    assert(stored);
    for( int z = 0; z < TORIRS_MAP_TERRAIN_Z; z++ )
    {
        uint64_t row = 0;

        stored->row_start[z] = (uint16_t)n;
        for( int x = 0; x < TORIRS_MAP_TERRAIN_X; x++ )
        {
            struct ToriRS_MapTile tile = tiles[x + z * TORIRS_MAP_TERRAIN_X];

            if( ToriRS_MapTileIsZero(tile) )
                continue;
            row |= (uint64_t)1 << x;
            stored->tiles[n++] = tile;
        }
        stored->rows[z] = row;
    }
    assert(n == count);
    stored->tile_count = n;
    terrain->levels[level] = stored;
}

void
ToriRS_MapTerrainSetTile(
    struct ToriRS_MapTerrain* terrain,
    int x,
    int z,
    int level,
    struct ToriRS_MapTile tile)
{
    struct ToriRS_MapTerrainLevel* stored;
    uint64_t bit;
    int count;
    int index;

    assert(terrain);
    assert(x >= 0);
    assert(x < TORIRS_MAP_TERRAIN_X);
    assert(z >= 0);
    assert(z < TORIRS_MAP_TERRAIN_Z);
    assert(level >= 0);
    assert(level < TORIRS_MAP_TERRAIN_LEVELS);

    stored = terrain->levels[level];
    bit = (uint64_t)1 << x;
    if( stored && (stored->rows[z] & bit) )
    {
        /* Stored already: overwritten in place, a zero tile included (it
         * reads the same as an absent one). */
        stored->tiles[stored->row_start[z] + __builtin_popcountll(stored->rows[z] & (bit - 1))] =
            tile;
        return;
    }
    /* Absent already reads as the zero tile. */
    if( ToriRS_MapTileIsZero(tile) )
        return;

    /* A new tile: the level grows by one, made if it was absent. */
    count = stored ? stored->tile_count : 0;
    stored = ToriMem_Realloc(ToriMem_Assets(), stored, map_level_bytes(count + 1));
    assert(stored);
    if( count == 0 )
        memset(stored, 0, offsetof(struct ToriRS_MapTerrainLevel, tiles));
    index = stored->row_start[z] + __builtin_popcountll(stored->rows[z] & (bit - 1));
    memmove(&stored->tiles[index + 1], &stored->tiles[index],
        (size_t)(count - index) * sizeof(stored->tiles[0]));
    stored->tiles[index] = tile;
    stored->rows[z] |= bit;
    for( int r = z + 1; r < TORIRS_MAP_TERRAIN_Z; r++ )
        stored->row_start[r]++;
    stored->tile_count = count + 1;
    terrain->levels[level] = stored;
}

void
ToriRS_MapTerrainClear(struct ToriRS_MapTerrain* terrain)
{
    assert(terrain);
    for( int level = 0; level < TORIRS_MAP_TERRAIN_LEVELS; level++ )
    {
        ToriMem_Free(ToriMem_Assets(), terrain->levels[level]);
        terrain->levels[level] = NULL;
    }
}

/*
 * RSCache_MapTerrainFixup's rule, one column at a time, from what the square
 * stores: the height a raw decode + fixup would have left in each level's
 * `height`. Kept the fixup's own way round -- an authored raw 0 reads as no
 * height, raw 1 is an authored zero, each level stacks on the int16 the level
 * below resolved to -- so a square built from here meshes exactly what the
 * stored resolved height used to mesh.
 */
void
ToriRS_MapTerrainColumn(
    const struct ToriRS_MapTerrain* terrain,
    int x,
    int z,
    struct ToriRS_MapFloor* out_floors)
{
    int below = 0;

    assert(terrain);
    assert(out_floors);

    for( int level = 0; level < TORIRS_MAP_TERRAIN_LEVELS; level++ )
    {
        struct ToriRS_MapTile tile = ToriRS_MapTerrainTile(terrain, x, z, level);
        int raw = ToriRS_MapTileHasAuthoredHeight(tile) ? (int)tile.authored_height : 0;
        int height;

        if( raw == 0 )
        {
            if( level == 0 )
                height = RSCache_MapProceduralHeight(
                    terrain->map_x * TORIRS_MAP_TERRAIN_X + x,
                    terrain->map_z * TORIRS_MAP_TERRAIN_Z + z);
            else
                height = below - RSCACHE_MAP_UNITS_LEVEL_HEIGHT;
        }
        else
        {
            if( raw == 1 )
                raw = 0;
            height = (level == 0 ? 0 : below) - raw * RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
        }

        out_floors[level] = ToriRS_MapTileFloor(tile, height);
        below = out_floors[level].height;
    }
}

static struct ToriRS_MapTile
map_tile_from_rscache(const struct RSCache_MapFloor* s)
{
    struct ToriRS_MapTile tile;

    assert(s->shape < 64);
    assert(s->rotation < 4);
    tile.overlay_id = s->overlay_id;
    tile.underlay_id = s->underlay_id;
    tile.settings = s->settings;
    tile.shape_rotation = (uint8_t)(s->shape << 2 | s->rotation);
    /* Carried, not derivable: what the file said about the height is what
     * the resolved height is computed from on read, and what anything writing
     * terrain back needs. */
    tile.authored_height = s->authored_height;
    tile.flags = s->height_authored ? TORIRS_MAP_TILE_AUTHORED_HEIGHT : 0;
    return tile;
}

struct ToriRS_MapTerrain*
ToriRS_MapTerrainFromRSCache(
    int map_x,
    int map_z,
    const struct RSCache_MapTerrain* src)
{
    struct ToriRS_MapTerrain* terrain;
    struct ToriRS_MapTile* plane;

    assert(src);

    terrain = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*terrain));
    assert(terrain);

    terrain->map_x = map_x;
    terrain->map_z = map_z;

    /* One level at a time through a dense scratch plane; the square keeps
     * only the levels' non-zero tiles. `height` is not read: it is whatever
     * the decode left there (resolved or raw), and the square derives its own. */
    plane = ToriMem_Alloc(ToriMem_Assets(), TORIRS_MAP_LEVEL_TILES * sizeof(*plane));
    assert(plane);
    for( int level = 0; level < TORIRS_MAP_TERRAIN_LEVELS; level++ )
    {
        for( int z = 0; z < TORIRS_MAP_TERRAIN_Z; z++ )
            for( int x = 0; x < TORIRS_MAP_TERRAIN_X; x++ )
                plane[x + z * TORIRS_MAP_TERRAIN_X] =
                    map_tile_from_rscache(&src->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level)]);
        ToriRS_MapTerrainSetLevel(terrain, level, plane);
    }
    ToriMem_Free(ToriMem_Assets(), plane);

    return terrain;
}

struct ToriRS_MapLocs*
ToriRS_MapLocsFromRSCache(const struct RSCache_MapLocs* src)
{
    struct ToriRS_MapLocs* locs;

    assert(src);

    locs = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*locs));
    assert(locs);

    locs->chunk_mapx = src->chunk_mapx;
    locs->chunk_mapz = src->chunk_mapz;
    locs->locs_count = src->locs_count;

    if( src->locs_count > 0 && src->locs )
    {
        locs->locs = ToriMem_Alloc(ToriMem_Assets(), (size_t)src->locs_count * sizeof(*locs->locs));
        assert(locs->locs);
        for( int i = 0; i < src->locs_count; i++ )
        {
            const struct RSCache_MapLoc* s = &src->locs[i];
            struct ToriRS_MapLoc* d = &locs->locs[i];

            d->loc_id = s->loc_id;
            d->shape_select = s->shape_select;
            d->orientation = s->orientation;
            d->chunk_pos_x = s->chunk_pos_x;
            d->chunk_pos_z = s->chunk_pos_z;
            d->chunk_pos_level = s->chunk_pos_level;
        }
    }

    return locs;
}
