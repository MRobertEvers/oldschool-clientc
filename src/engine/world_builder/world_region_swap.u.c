#ifndef WORLD_REGION_SWAP_U_C
#define WORLD_REGION_SWAP_U_C

#include "world_builder.h"

/*
 * A region that was read goes into the live world (world_builder.h). Pointers
 * change hands and the scene is told its base: nothing here follows the size of
 * the window, and what is drawn in it is not this file's.
 */

/* The builder's state that describes a scene: the placements its build found hidden
 * behind a -1 multiloc rung. */
static void
region_swap_hidden(
    struct WorldBuilder* live,
    struct WorldBuilder* staged)
{
    struct WorldBuilderHiddenLoc* const hidden_locs = live->hidden_locs;
    int const hidden_count = live->hidden_loc_count;
    int const hidden_capacity = live->hidden_loc_capacity;

    live->hidden_locs = staged->hidden_locs;
    live->hidden_loc_count = staged->hidden_loc_count;
    live->hidden_loc_capacity = staged->hidden_loc_capacity;
    staged->hidden_locs = hidden_locs;
    staged->hidden_loc_count = hidden_count;
    staged->hidden_loc_capacity = hidden_capacity;
}

void
WorldBuilder_RegionLeave(
    struct WorldBuilder* live,
    struct WorldBuilder* empty)
{
    assert(live != empty);
    assert(live->scene == empty->scene);
    assert(!live->build.active);
    World_LeaveScene(live->world, empty->world);
    WorldPaint_SwapScene(live->paint, empty->paint);
    region_swap_hidden(live, empty);
}

void
WorldBuilder_RegionSwap(
    struct WorldBuilder* live,
    struct WorldBuilder* staged)
{
    assert(live != staged);
    assert(live->scene == staged->scene);
    assert(!live->build.active);
    assert(!staged->build.active);
    assert(staged->world != live->world);
    /* The game's layout on both. EDIT keeps build maps resident and ties
     * them to its world's window, which a swap would split from the scene. */
    assert(!live->edit);
    assert(!staged->edit);
    assert(live->static_pool == staged->static_pool);
    assert(staged->world->load_complete);
    World_SwapScene(live->world, staged->world);
    WorldPaint_SwapScene(live->paint, staged->paint);
    region_swap_hidden(live, staged);
    live->lowmem_level = staged->lowmem_level;
    live->lowmem_level_only = staged->lowmem_level_only;
    live->loc_occluders_off = staged->loc_occluders_off;
    live->ground_decor_blocks_inactive = staged->ground_decor_blocks_inactive;
    live->zone_facts = staged->zone_facts;
    ToriDraw_SceneZonesPresent(
        live->scene,
        live->static_pool / TORIDRAW_SCENE_POOL_VIEW_STRIDE,
        live->world->_base_tile_x,
        live->world->_base_tile_z,
        live->world->_scene_size);
}

#endif
