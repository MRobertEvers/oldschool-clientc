#include "test_harness.h"

int g_failures;

int
main(void)
{
    test_lifecycle_coords();
    test_entity_pool();
    test_pathing_helpers();
    test_registry();
    test_pickset();
    test_mover_text();
    test_mover_text_churn();
    test_minimap_door_churn();
    test_world_slot_tables();
    test_terrain();
    test_player_npc();
    test_projectile();
    test_obj_stack_placeholder();
    test_projectile_target();
    test_projectile_source();
    test_projectile_scripted();
    test_projectile_curves_hand_over();
    test_spotanim();
    test_spotanim_immediate_activation();
    test_spotanim_catchup_activation();
    test_scenery();
    test_scenery_tile_index();
    test_scene_wire_reslots_scenery();
    test_scenery_placement_ops();
    test_obj_stack_count_at();
    test_bridge_levels();
    test_height_at();
    test_coord_to_scene_tile();
    test_roof_level_along_line();
    test_cycle_movers();
    test_delaymove_gate();
    test_walk_keeps_up();
    test_mover_model_flag();
    test_rev239_faces_before_it_moves();
    test_rev239_same_tile_keeps_its_yaw();
    test_rev239_snap_keeps_the_readyanim();
    test_rev239_mode1_keeps_its_facing_on_a_walk();
    test_rev239_turn_seq_follows_the_direction();
    test_rev239_run_and_crawl_directions();
    test_movement_seq_change_keeps_frame();
    test_rev239_opcode_109_catchup();
    test_rev239_step_arrival_rules();
    test_rev239_frame_mover_drops_the_z_carry();
    test_rev239_exact_move_order();
    test_rev239_exact_move_with_teleport();
    test_rev239_exact_move_moves_the_tile();
    test_rev241_held_face_coord_outlives_exact_move();
    test_rev239_projectile_ends();
    test_stop_settles_promptly();
    test_entity_face();
    test_entity_face_across_frames();
    test_try_route();
    test_try_route_nearest_models();
    test_try_route_op();
    test_try_route_op_forceapproach();
    test_force_approach_rotation();
    test_try_route_op_rect();
    test_try_route_op_exit_strategy();
    test_under_target_exit();
    test_features_eras();
    test_bfs_path_source_end_truncation();
    test_collision_loc_change_inverse();
    test_route_coordinate_coincidence();
    test_tile_stack_dedup();
    test_minusedlevel_entity_draw();
    test_spawned_entity_first_placement_snaps();
    test_place_walked_off_scene();
    test_rebuild_shift();
    test_window_park_and_place();
    test_loc_changes_take_standing();
    test_exact_move_across_far_teleport();
    test_obj_raise();
    test_action_anim_restarts_the_readyanim();
    test_cold_seq_is_parked_not_refused();
    test_resent_seq_obeys_its_reply_mode();
    test_action_anim_hands_back_to_the_readyanim_loop_point();
    test_entity_spotanim_holds_until_resident();
    test_entity_spotanim_loop_replays_until_replaced();
    test_entity_spotanim_without_a_seq_retires();
    test_player_spotanim_slots();
    test_delayed_headbar_holds_the_shown_fill();
    test_npc_retype_keeps_animation();
    test_line_of_sight();
    test_line_of_sight_asymmetry();
    test_naive_path_safespot();
    test_occupancy_stacking();
    test_route_window();
    test_collision_types();
    test_follow_dance_semantics();
    test_wall_edge_symmetry();

    sim_path_followers();
    sim_projectile_barrage();
    sim_spotanim_wave();
    sim_mixed_churn();
    sim_scene_reset_midflight();

    if( g_failures )
    {
        fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }

    printf("All tests passed.\n");
    return 0;
}
