#include "game/rs_shown_tiles.h"

#include "game/rs_highlight.h"
#include "game/rs_instance_grid.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>

void
RS_ShownTiles_Cleanup(struct RS_ShownTiles* shown)
{
    if( !shown )
        return;
    ToriMem_Free(ToriMem_Plugins(), shown->tiles);
    *shown = (struct RS_ShownTiles){ 0 };
}

void
RS_ShownTiles_NoteSceneChange(struct RS_ShownTiles* shown)
{
    assert(shown);
    shown->is_current = false;
}

static void
add_shown_tile(
    struct RS_ShownTiles* shown,
    int group,
    int coord)
{
    if( shown->count == shown->capacity )
    {
        shown->capacity = shown->capacity ? shown->capacity * 2 : 16;
        shown->tiles = ToriMem_Realloc(
            ToriMem_Plugins(), shown->tiles, (size_t)shown->capacity * sizeof(*shown->tiles));
        assert(shown->tiles);
    }
    shown->tiles[shown->count++] = (struct RS_ShownTile){ .group = group, .coord = coord };
}

void
RS_ShownTiles_Update(
    struct RS_ShownTiles* shown,
    struct RS_HighlightState const* highlights,
    struct RS_InstanceGrid const* grid,
    int base_x,
    int base_z,
    int side)
{
    static struct RS_InstanceGrid const own_tiles = { 0 };

    assert(shown);
    assert(highlights);
    assert(grid);
    if( shown->is_current && shown->revision == highlights->revision )
        return;
    shown->is_current = true;
    shown->revision = highlights->revision;
    shown->count = 0;
    for( int i = 0; i < highlights->member_count[RS_HIGHLIGHT_TILE]; i++ )
    {
        struct RS_HighlightMember const* const member = &highlights->member[RS_HIGHLIGHT_TILE][i];
        /* A tile of the scene itself (flags 0) is where it says. */
        struct RS_InstanceGrid const* const from =
            member->flags != 0 && !RS_InstanceGrid_IsInstanceCoord(member->coord) ? grid
                                                                                  : &own_tiles;
        int cell = 0;
        int coord;

        if( !RS_HighlightGroupLive(highlights, RS_HIGHLIGHT_TILE, member->group) )
            continue;
        while( (coord = RS_InstanceGrid_FindNextCopy(from, member->coord, &cell)) >= 0 )
        {
            int const x = RS_HIGHLIGHT_COORD_X(coord) - base_x;
            int const z = RS_HIGHLIGHT_COORD_Z(coord) - base_z;

            if( x >= 0 && x < side && z >= 0 && z < side )
                add_shown_tile(shown, member->group, coord);
        }
    }
}
