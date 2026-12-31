#ifndef WORLD_BUILDER_TEST_HARNESS_H
#define WORLD_BUILDER_TEST_HARNESS_H

#include <stdio.h>

extern int g_failures;

#define TEST_ASSERT(cond, msg)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);                        \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* Unit tests (no disk). */
void test_painters_smoke(void);
void test_painters_tile_order(void);
void test_minimap_push_down(void);
void test_minimap_push_down_colourless_deck(void);
void test_minimap_wall_corner_pixel(void);
void test_minimap_vis_below_keeps_walls(void);
void test_lowmem_tile_rule(void);
void test_minimap_redraw_tile_matches_bake(void);
void test_builder_lifecycle(void);
void test_ground_decor_blocks_per_era(void);
void test_missing_square_edges_continue_the_ground(void);
void test_instance_void_zone_edges_continue_the_ground(void);
void test_rebuild_keeps_tagged_entity_elements(void);
void test_prerotate_placement(void);
void test_instance_rotation_is_clockwise(void);

/* Cache-backed render integration test (skips if cache dir missing). */
void test_world_builder_cache_render(void);

/* A region a unit a call against one in one go (skips if cache dir missing). */
void test_world_builder_steps(void);

/* Windows read beside the one in use, zone by zone (skips if cache dir missing). */
void
test_world_builder_by_zones(void);

/* Rebuild stutter bench (WB_BENCH=1 runs this instead of the tests). */
void test_world_builder_bench(void);

#endif
