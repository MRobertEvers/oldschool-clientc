#include "mem/torirs_mem.h"
#include "editor_derive.h"

#include "editor_doc.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/torirs_types.h"

#include <rscache.h>

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- derivation --------------------------------------------------------- */

int
Editor_SquareDeriveTerrain(
    const struct Editor_Square* square,
    const struct RSCache* profile,
    struct ToriRS_MapTerrain* out_terrain)
{
    struct ToriRS_MapTile* plane;

    assert(square);
    assert(profile);
    assert(out_terrain);
    /* Kept in the signature: the tile widths it selects are an era property the
     * caller must not have to guess, and a future encode path here needs it. */
    (void)profile;

    /*
     * The authored record is exactly what the square stores: the tokens the
     * file spells, height provenance included. No height is resolved here --
     * the square derives that on read (ToriRS_MapTerrainColumn), by the rule
     * of the cache's own fixup, so an edited square resolves exactly the way a
     * loaded one does. Whatever `out_terrain` held is replaced.
     */
    ToriRS_MapTerrainClear(out_terrain);
    out_terrain->map_x = square->map_x;
    out_terrain->map_z = square->map_z;

    plane = ToriMem_Alloc(ToriMem_Assets(), EDITOR_SQUARE_X * EDITOR_SQUARE_Z * sizeof(*plane));
    assert(plane);
    for( int level = 0; level < EDITOR_SQUARE_LEVELS; level++ )
    {
        for( int z = 0; z < EDITOR_SQUARE_Z; z++ )
            for( int x = 0; x < EDITOR_SQUARE_X; x++ )
                plane[x + z * EDITOR_SQUARE_X] =
                    Editor_TileStored(&square->tiles[Editor_TileIndex(x, z, level)]);
        ToriRS_MapTerrainSetLevel(out_terrain, level, plane);
    }
    ToriMem_Free(ToriMem_Assets(), plane);
    return 1;
}

struct ToriRS_MapTile
Editor_TileStored(const struct Editor_Tile* tile)
{
    struct ToriRS_MapTile stored;

    assert(tile);
    assert(tile->shape < 64);
    assert(tile->rotation < 4);
    stored.overlay_id = tile->overlay_id;
    stored.underlay_id = tile->underlay_id;
    stored.settings = tile->settings;
    /* Shape and rotation as the decoder reads them off the attribute opcode:
     * stated whether or not the tile names an overlay. */
    stored.shape_rotation = (uint8_t)(tile->shape << 2 | tile->rotation);
    stored.authored_height = tile->height;
    stored.flags = tile->has_height ? TORIRS_MAP_TILE_AUTHORED_HEIGHT : 0;
    return stored;
}

/*
 * The fixup of RSCache_MapTerrainFixup, one column at a time, read off the
 * authored record rather than a derived square. The square's own read of the
 * same rule (ToriRS_MapTerrainColumn) is held equal to this by
 * edit_world_test, which derives every tile of its squares both ways after its
 * random edits.
 */
void
Editor_TileDeriveColumn(
    const struct Editor_Square* square,
    int x,
    int z,
    struct ToriRS_MapFloor* out_floors)
{
    int below = 0;

    assert(square);
    assert(out_floors);
    assert(x >= 0);
    assert(x < EDITOR_SQUARE_X);
    assert(z >= 0);
    assert(z < EDITOR_SQUARE_Z);

    for( int level = 0; level < EDITOR_SQUARE_LEVELS; level++ )
    {
        const struct Editor_Tile* tile = &square->tiles[Editor_TileIndex(x, z, level)];
        struct ToriRS_MapFloor* to = &out_floors[level];
        /* The raw wire value the square derive hands the fixup: 0 where the
         * file said nothing -- and, as there, an authored raw 0 reads as
         * absent, a state the format cannot hold anyway. */
        int raw = tile->has_height ? (int)tile->height : 0;
        int height;

        if( raw == 0 )
        {
            if( level == 0 )
                height = RSCache_MapProceduralHeight(
                    square->map_x * EDITOR_SQUARE_X + x, square->map_z * EDITOR_SQUARE_Z + z);
            else
                height = below - RSCACHE_MAP_UNITS_LEVEL_HEIGHT;
        }
        else
        {
            if( raw == 1 )
                raw = 0;
            height = (level == 0 ? 0 : below) - raw * RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
        }

        to->overlay_id = tile->overlay_id;
        to->underlay_id = tile->underlay_id;
        to->height = (int16_t)height;
        to->settings = tile->settings;
        to->shape = tile->shape;
        to->rotation = tile->rotation;
        to->has_authored_height = tile->has_height;
        to->authored_height = tile->height;
        /* The fixup reads the stored int16, so the next level stacks on the
         * truncated value, exactly as the square derive's does. */
        below = to->height;
    }
}

void
Editor_TileDerive(
    const struct Editor_Square* square,
    int x,
    int z,
    int level,
    struct ToriRS_MapFloor* out_floor)
{
    struct ToriRS_MapFloor column[EDITOR_SQUARE_LEVELS];

    assert(square);
    assert(out_floor);
    assert(level >= 0);
    assert(level < EDITOR_SQUARE_LEVELS);

    Editor_TileDeriveColumn(square, x, z, column);
    *out_floor = column[level];
}

int
Editor_SquareDeriveLocs(
    const struct Editor_Square* square,
    struct ToriRS_MapLocs* out_locs)
{
    assert(square);
    assert(out_locs);

    out_locs->chunk_mapx = square->map_x;
    out_locs->chunk_mapz = square->map_z;
    out_locs->locs_count = square->loc_count;
    out_locs->locs = NULL;

    if( square->loc_count > 0 )
    {
        out_locs->locs = ToriMem_Alloc(ToriMem_Assets(), (size_t)square->loc_count * sizeof(*out_locs->locs));
        assert(out_locs->locs);
        for( int i = 0; i < square->loc_count; i++ )
        {
            const struct Editor_Loc* from = &square->locs[i];
            struct ToriRS_MapLoc* to = &out_locs->locs[i];

            to->loc_id = from->loc_id;
            to->shape_select = from->shape;
            to->orientation = from->rotation;
            to->chunk_pos_x = from->x;
            to->chunk_pos_z = from->z;
            to->chunk_pos_level = from->level;
        }
    }
    return 1;
}
