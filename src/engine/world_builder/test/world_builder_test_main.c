#include "test_harness.h"

#include <stdio.h>
#include <stdlib.h>

int g_failures = 0;

int
main(void)
{
    if( getenv("WB_BENCH") )
    {
        printf("== world_builder rebuild bench ==\n");
        test_world_builder_bench();
        return 0;
    }

    printf("== world_builder unit tests ==\n");
    test_painters_smoke();
    test_painters_tile_order();
    test_minimap_push_down();
    test_minimap_push_down_colourless_deck();
    test_minimap_wall_corner_pixel();
    test_minimap_vis_below_keeps_walls();
    test_lowmem_tile_rule();
    test_minimap_redraw_tile_matches_bake();
    test_builder_lifecycle();
    test_ground_decor_blocks_per_era();
    test_missing_square_edges_continue_the_ground();
    test_instance_void_zone_edges_continue_the_ground();
    test_rebuild_keeps_tagged_entity_elements();
    test_prerotate_placement();
    test_instance_rotation_is_clockwise();

    printf("== world_builder cache render test ==\n");
    test_world_builder_cache_render();

    printf("== world_builder stepped build test ==\n");
    test_world_builder_stepped();

    printf("== world_builder hot swap test ==\n");
    test_world_builder_region_swap();

    if( g_failures == 0 )
        printf("ALL TESTS PASSED\n");
    else
        printf("%d TEST(S) FAILED\n", g_failures);

    return g_failures == 0 ? 0 : 1;
}
