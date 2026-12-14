#ifndef WORLD_TEST_HARNESS_H
#define WORLD_TEST_HARNESS_H

#include "world.h"
#include "engine/world_builder/world_paint.h"

#include "features/features.h"

#include <assert.h>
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

/*
 * One whole client cycle of world time.
 *
 * rev-239 splits the actor update across two clocks -- World_Cycle (per 20ms
 * cycle: facings, walk/run sequence choice, route retirement) and
 * World_MoversAdvance (per rendered frame: the ground actually covered). A
 * test has no frame pacing, so it runs them lockstep at one cycle each, which
 * is exactly what a client rendering at 50fps does.
 */
static inline void
World_TestCycle(
    struct World* world,
    int cycles)
{
    for( int i = 0; i < cycles; i++ )
    {
        World_MoversAdvance(world, 1.0f);
        World_Cycle(world, 1);
    }
}

/*
 * What the paint pass registers for `world` as it stands now: a fresh
 * WorldPaint over its scene, one registration pass, its painter. Valid until
 * the next call (which frees it). A test with no builder has no static set,
 * so the painter holds exactly the dynamics.
 */
static inline struct Painter*
World_TestPainter(struct World* world)
{
    static struct WorldPaint* s_paint;

    WorldPaint_Free(s_paint);
    s_paint = WorldPaint_New(world, NULL);
    WorldPaint_Reset(s_paint);
    WorldPaint_RegisterDynamics(s_paint);
    return s_paint->painter;
}

/*
 * Seq rows for a test, written as the functions of seq id they used to be
 * (the getter vtable World had before its seq table): World_TestSeqFill
 * evaluates each one for every id in World_TestSeqIds and copies the answers
 * in as rows. A NULL function answers what an absent getter did: no frames,
 * one cycle a frame, no step, 99 loops, priority 5, replay mode -1, move
 * rules -1, no stretch.
 */
struct World_TestSeqFns
{
    void* userdata;
    int (*frame_count)(void* userdata, int seq_id);
    int (*frame_duration)(void* userdata, int seq_id, int frame);
    int (*frame_step)(void* userdata, int seq_id);
    int (*max_loops)(void* userdata, int seq_id);
    int (*priority)(void* userdata, int seq_id);
    int (*duplicate_behavior)(void* userdata, int seq_id);
    int (*preanim_move)(void* userdata, int seq_id);
    int (*postanim_move)(void* userdata, int seq_id);
    int (*stretches)(void* userdata, int seq_id);
};

/* World_TestDefaultIdle's tracks and every action seq the world tests play. */
static int const World_TestSeqIds[] = {
    100, 200, 201, 202, 203, 300, 400, 500, 900, 901, 902, 903,
    8059, 8111, 8112, 8113, 8114, 9000, 9001, 9002,
};

static inline void
World_TestSeqFillOne(
    struct World* world,
    struct World_TestSeqFns const* f,
    int id)
{
    struct World_SeqInfo info = { 0 };
    int delays[256];

    info.frame_count = f->frame_count ? f->frame_count(f->userdata, id) : 0;
    assert(info.frame_count >= 0 && info.frame_count <= 256);
    if( f->frame_duration && info.frame_count > 0 )
    {
        for( int i = 0; i < info.frame_count; i++ )
        {
            int d = f->frame_duration(f->userdata, id, i);
            delays[i] = d > 0 ? d : 1;
        }
        info.frame_delays = delays;
    }
    info.frame_step = f->frame_step ? f->frame_step(f->userdata, id) : 0;
    info.max_loops = f->max_loops ? f->max_loops(f->userdata, id) : 99;
    if( info.max_loops <= 0 )
        info.max_loops = 99;
    info.priority = f->priority ? f->priority(f->userdata, id) : 5;
    info.duplicate_behavior = f->duplicate_behavior ? f->duplicate_behavior(f->userdata, id) : -1;
    info.preanim_move = f->preanim_move ? f->preanim_move(f->userdata, id) : -1;
    info.postanim_move = f->postanim_move ? f->postanim_move(f->userdata, id) : -1;
    info.stretches = f->stretches ? f->stretches(f->userdata, id) : 0;
    World_SeqTableSet(world, id, &info);
}

static inline void
World_TestSeqFill(
    struct World* world,
    struct World_TestSeqFns const* f)
{
    for( size_t i = 0; i < sizeof(World_TestSeqIds) / sizeof(World_TestSeqIds[0]); i++ )
        World_TestSeqFillOne(world, f, World_TestSeqIds[i]);
}

/* Flat terrain at `height` on every level, read by World_HeightAt. */
static inline void
World_TestFlatTerrain(
    struct World* world,
    int height)
{
    assert(world->heightmap);
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int z = 0; z <= world->_scene_size; z++ )
            for( int x = 0; x <= world->_scene_size; x++ )
                heightmap_set(world->heightmap, x, z, level, height);
}

static inline struct WorldEntityFacet_IdleAnimations
World_TestDefaultIdle(void)
{
    return (struct WorldEntityFacet_IdleAnimations){
        .readyanim = 100,
        .walkanim = 200,
        .turnanim = 300,
        .turnanim_r = 300,
        .runanim = 400,
        .walkanim_b = 201,
        .walkanim_r = 202,
        .walkanim_l = 203,
        .runanim_b = -1,
        .runanim_r = -1,
        .runanim_l = -1,
        .crawlanim = -1,
        .crawlanim_b = -1,
        .crawlanim_r = -1,
        .crawlanim_l = -1,
    };
}

static inline struct World*
World_TestMakeReadyEra(
    int scene_size,
    struct ToriRS_FeatureTable const* features)
{
    struct World* world = World_New();
    World_ResetScene(world, 50, 50, scene_size);
    World_SetLoadComplete(world, true);
    World_SetFeatures(world, features);
    return world;
}

/* The lane this tree ships: rev-239 features, so the frame-paced mover. A test
 * that is about the 2004 mover asks for it by name with World_TestMakeReadyEra
 * (ToriRS_Features_LostCity), which is the only era that still moves actors on
 * the cycle clock. */
static inline struct World*
World_TestMakeReady(int scene_size)
{
    return World_TestMakeReadyEra(scene_size, ToriRS_Features_OSRS());
}

static inline int
World_TestPoolIterateCount(const struct World_EntityPool* pool)
{
    int n = 0;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
        n++;
    return n;
}

/* Drains the queue and returns the number of REMOVAL events in it. Other known
 * kinds are skipped rather than counted — a delayed spotanim emits a start
 * event too, and callers here are counting despawns. An unrecognised kind is
 * still a failure, so a new event kind cannot be added without deciding what
 * these counts mean for it. */
static inline int
World_TestDrainRemovedEvents(struct World* world)
{
    int n = World_EventsCount(world);
    int removed = 0;
    for( int i = 0; i < n; i++ )
    {
        const struct World_Event* ev = World_EventsPeek(world, i);
        if( !ev )
            g_failures++;
        else if( ev->kind == WorldEventKind_EntityRemoved )
            removed++;
        else if( ev->kind != WorldEventKind_SpotanimStarted )
            g_failures++;
    }
    World_EventsClear(world);
    return removed;
}

/* Unit tests */
void test_lifecycle_coords(void);
void test_entity_pool(void);
void test_pathing_helpers(void);
void test_registry(void);
void test_pickset(void);
void test_mover_text(void);
void test_mover_text_churn(void);
void test_minimap_door_churn(void);
void test_world_slot_tables(void);
void test_terrain(void);
void test_player_npc(void);
void test_projectile(void);
void test_obj_stack_placeholder(void);
void test_projectile_target(void);
void test_projectile_source(void);
void test_projectile_scripted(void);
void test_spotanim(void);
void test_spotanim_immediate_activation(void);
void test_spotanim_catchup_activation(void);
void test_scenery(void);
void test_scenery_tile_index(void);
void test_scene_wire_reslots_scenery(void);
void test_scenery_placement_ops(void);
void test_obj_stack_count_at(void);
void test_bridge_levels(void);
void test_height_at(void);
void test_coord_to_scene_tile(void);
void test_roof_level_along_line(void);
void test_cycle_movers(void);
void test_delaymove_gate(void);
void test_walk_keeps_up(void);
void test_mover_model_flag(void);
void test_rev239_faces_before_it_moves(void);
void test_rev239_same_tile_keeps_its_yaw(void);
void test_rev239_snap_keeps_the_readyanim(void);
void test_rev239_mode1_keeps_its_facing_on_a_walk(void);
void test_rev239_turn_seq_follows_the_direction(void);
void test_rev239_run_and_crawl_directions(void);
void test_movement_seq_change_keeps_frame(void);
void test_rev239_opcode_109_catchup(void);
void test_rev239_step_arrival_rules(void);
void test_rev239_frame_mover_drops_the_z_carry(void);
void test_rev239_exact_move_order(void);
void test_rev239_exact_move_with_teleport(void);
void test_rev239_exact_move_moves_the_tile(void);
void test_rev241_held_face_coord_outlives_exact_move(void);
void test_rev239_projectile_ends(void);
void test_stop_settles_promptly(void);
void test_entity_face(void);
void test_entity_face_across_frames(void);
void test_try_route(void);
void test_try_route_nearest_models(void);
void test_try_route_op(void);
void test_try_route_op_forceapproach(void);
void test_force_approach_rotation(void);
void test_try_route_op_rect(void);
void test_try_route_op_exit_strategy(void);
void test_under_target_exit(void);
void test_features_eras(void);
void test_bfs_path_source_end_truncation(void);
void test_collision_loc_change_inverse(void);
void test_route_coordinate_coincidence(void);
void test_tile_stack_dedup(void);
void test_minusedlevel_entity_draw(void);
void test_spawned_entity_first_placement_snaps(void);
void test_rebuild_shift(void);
void test_window_park_and_place(void);
void test_loc_changes_take_standing(void);
void test_exact_move_across_far_teleport(void);
void test_obj_raise(void);
void test_action_anim_restarts_the_readyanim(void);
void test_cold_seq_is_parked_not_refused(void);
void test_resent_seq_obeys_its_reply_mode(void);
void test_action_anim_hands_back_to_the_readyanim_loop_point(void);
void test_entity_spotanim_holds_until_resident(void);
void test_entity_spotanim_loop_replays_until_replaced(void);
void test_entity_spotanim_without_a_seq_retires(void);
void test_player_spotanim_slots(void);
void test_delayed_headbar_holds_the_shown_fill(void);
void test_npc_retype_keeps_animation(void);
void test_line_of_sight(void);
void test_line_of_sight_asymmetry(void);
void test_naive_path_safespot(void);
void test_occupancy_stacking(void);
void test_route_window(void);
void test_collision_types(void);
void test_follow_dance_semantics(void);
void test_wall_edge_symmetry(void);

/* Simulations */
void sim_path_followers(void);
void sim_projectile_barrage(void);
void sim_spotanim_wave(void);
void sim_mixed_churn(void);
void sim_scene_reset_midflight(void);

#endif
