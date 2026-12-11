/*
 * The terrain tile loop, shared by map_terrain_v1 / v2 (map_forms.h). The two
 * layouts differ only in the width of a tile code and of an overlay id, so the
 * loop takes that code's reader and writer: a part, not a flag.
 *
 * Per tile, codes until 0 or 1:
 *   0         end of tile
 *   1  u8     height, end of tile
 *   2..49     overlay: shape (code-2)/4, rotation (code-2)&3, then the overlay id
 *   50..81    settings = code - 49
 *   82..      underlay id + 1 = code - 81
 */

#include "map_forms.h"

#include <assert.h>

typedef int (*map_terrain_code_get_fn)(struct RSCache_Buffer* buffer);
typedef void (*map_terrain_code_put_fn)(
    struct RSCache_Buffer* buffer,
    int value);

static int
map_terrain_code_u8_get(struct RSCache_Buffer* buffer)
{
    return g1(buffer);
}

static int
map_terrain_code_u16_get(struct RSCache_Buffer* buffer)
{
    return g2_12(buffer);
}

static void
map_terrain_code_u8_put(
    struct RSCache_Buffer* buffer,
    int value)
{
    p1(buffer, value);
}

static void
map_terrain_code_u16_put(
    struct RSCache_Buffer* buffer,
    int value)
{
    p2_12(buffer, value);
}

static void
map_terrain_tiles_get(
    struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer,
    map_terrain_code_get_fn code_get)
{
    assert(terrain);
    assert(buffer);
    for( int level = 0; level < RSCACHE_MAP_TERRAIN_LEVELS; level++ )
    {
        for( int x = 0; x < RSCACHE_MAP_TERRAIN_X; x++ )
        {
            for( int z = 0; z < RSCACHE_MAP_TERRAIN_Z; z++ )
            {
                struct RSCache_MapFloor* tile =
                    &terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level)];

                while( true )
                {
                    int attribute = code_get(buffer);
                    if( attribute == 0 )
                        break;
                    if( attribute == 1 )
                    {
                        int height = g1(buffer);
                        assert(tile->height == 0);
                        tile->height = height;
                        /* Provenance for the encoder: the fixup overwrites
                         * `height` if it is 0, so keep the raw byte. */
                        tile->height_authored = 1;
                        tile->authored_height = (uint8_t)height;
                        break;
                    }
                    if( attribute <= 49 )
                    {
                        tile->overlay_id = code_get(buffer);
                        tile->attr_opcode = attribute;
                        tile->shape = (attribute - 2) / 4;
                        tile->rotation = (attribute - 2) & 3;
                    }
                    else if( attribute <= 81 )
                    {
                        tile->settings = attribute - 49;
                    }
                    else
                    {
                        tile->underlay_id = attribute - 81;
                    }
                }
            }
        }
    }
}

/*
 * Same traversal as the decode. The decoder accepts codes in any order and
 * stops at 0 or 1, so height is necessarily last; the rest go out in ascending
 * code order. shape and rotation are not written: attr_opcode carries them.
 * Height comes from `authored_height`, never `height`, which the fixup
 * rewrites for every tile.
 */
static void
map_terrain_tiles_put(
    const struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer,
    map_terrain_code_put_fn code_put,
    int underlay_max)
{
    assert(terrain);
    assert(buffer);
    for( int level = 0; level < RSCACHE_MAP_TERRAIN_LEVELS; level++ )
    {
        for( int x = 0; x < RSCACHE_MAP_TERRAIN_X; x++ )
        {
            for( int z = 0; z < RSCACHE_MAP_TERRAIN_Z; z++ )
            {
                const struct RSCache_MapFloor* tile =
                    &terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(x, z, level)];

                if( tile->attr_opcode != 0 )
                {
                    code_put(buffer, tile->attr_opcode);
                    code_put(buffer, tile->overlay_id);
                }
                if( tile->settings != 0 )
                    code_put(buffer, tile->settings + 49);
                if( tile->underlay_id != 0 )
                {
                    /* Past the layout's largest code the value wraps onto a
                     * settings or overlay code. The caller checks what it was
                     * given (cachepack's jm2 reader does). */
                    assert(tile->underlay_id <= underlay_max);
                    assert(tile->underlay_id <= RSCACHE_MAP_UNDERLAY_MAX_U16);
                    code_put(buffer, tile->underlay_id + 81);
                }

                if( tile->height_authored )
                {
                    code_put(buffer, 1);
                    p1(buffer, tile->authored_height);
                }
                else
                {
                    code_put(buffer, 0);
                }
            }
        }
    }
}

/* Worst case per tile: an overlay code and its id, a settings code, an
 * underlay code, then the height code and its byte; plus 64 bytes. */
#define MAP_TERRAIN_BOUND(width) (((width) * 5u + 1u) * (uint32_t)RSCACHE_CHUNK_TILE_COUNT + 64u)
