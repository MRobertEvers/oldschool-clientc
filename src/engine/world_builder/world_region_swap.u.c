#ifndef WORLD_REGION_SWAP_U_C
#define WORLD_REGION_SWAP_U_C

#include "world_builder.h"

/*
 * A region that was read goes into the live world (world_builder.h). Pointers
 * change hands and the scene is told its base: nothing here follows the size of
 * the window, and what is drawn in it is not this file's.
 */

void
WorldBuilder_RegionSwap(
    struct WorldBuilder* live,
    struct WorldBuilder* staged)
{
    struct WorldBuilderHiddenLoc* const hidden_locs = live->hidden_locs;
    int const hidden_count = live->hidden_loc_count;
    int const hidden_capacity = live->hidden_loc_capacity;

    assert(live != staged);
    assert(live->scene == staged->scene);
    assert(!live->build.active);
    assert(!staged->build.active);
    assert(staged->world != live->world);
    /* The game's layout on both. EDIT keeps build maps resident and ties
     * them to its world's window, which a swap would split from the scene. */
    assert(!live->edit);
    assert(!staged->edit);
    assert(live->static_pool == TORIDRAW_SCENE_POOL_STATIC);
    assert(staged->world->load_complete);
    World_SwapScene(live->world, staged->world);
    WorldPaint_SwapScene(live->paint, staged->paint);
    /* The builder state that describes it: the placements its build found hidden
     * behind a -1 multiloc rung, and its rules. */
    live->hidden_locs = staged->hidden_locs;
    live->hidden_loc_count = staged->hidden_loc_count;
    live->hidden_loc_capacity = staged->hidden_loc_capacity;
    staged->hidden_locs = hidden_locs;
    staged->hidden_loc_count = hidden_count;
    staged->hidden_loc_capacity = hidden_capacity;
    live->lowmem_level = staged->lowmem_level;
    live->lowmem_level_only = staged->lowmem_level_only;
    live->loc_occluders_off = staged->loc_occluders_off;
    live->ground_decor_blocks_inactive = staged->ground_decor_blocks_inactive;
    live->zone_facts = staged->zone_facts;
    ToriDraw_SceneZonesPresent(
        live->scene,
        live->world->_base_tile_x,
        live->world->_base_tile_z,
        live->world->_scene_size);
}

#endif
