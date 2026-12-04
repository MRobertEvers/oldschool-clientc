#include "test_harness.h"
#include <stdlib.h>

void test_plugin_contract_native(void);
void test_tree_arrays_bounded(void);
void test_native_geometry_audit(void);
void test_native_object_swap_state(void);
void test_native_hook_slot_ownership(void);
void test_retained_operation_state(void);
void test_live_widget_geometry(void);
void test_live_widget_visibility(void);
void test_widget_sidebar_group(void);
void test_owned_widgets(void);
void test_owned_widget_in_cc_create_column(void);
void test_owned_widget_operations(void);
void test_owned_image_widgets(void);
void test_owned_control_click_reports_node(void);
void test_plugin_contract_copy(void);

int g_failures;
void test_anchor_reorder(void);
void test_visible_children(void);
void test_canvas_queries(void);
void test_canvas_floor_measures(void);
void test_overlay_off_canvas(void);
void test_mount_layout(void);
void test_overlay_retention(void);

int
main(void)
{
    if( getenv("TORIRS_TEST_CONTRACT_V3") )
    {
        test_scripted_entity_overlay();
        test_plugin_contract_native();
    test_native_geometry_audit();
    test_native_object_swap_state();
    test_native_hook_slot_ownership();
    test_retained_operation_state();
    test_live_widget_geometry();
    test_live_widget_visibility();
    test_widget_sidebar_group();
    test_owned_widgets();
    test_owned_widget_in_cc_create_column();
    test_owned_widget_operations();
    test_owned_image_widgets();
    test_widget_anchor_depth();
    test_input_walk_equivalence();
    test_widget_skin();
    test_widget_skin_survives_cc_rebuild();
    test_widget_idempotent_edits();
    test_owned_budget();
    test_owned_canvas_position();
        test_plugin_contract_copy();
        return g_failures ? 1 : 0;
    }
    test_plugin_contract_native();
    test_native_geometry_audit();
    test_native_object_swap_state();
    test_native_hook_slot_ownership();
    test_retained_operation_state();
    test_live_widget_geometry();
    test_live_widget_visibility();
    test_widget_sidebar_group();
    test_owned_widgets();
    test_owned_widget_in_cc_create_column();
    test_owned_widget_operations();
    test_owned_image_widgets();
    test_widget_anchor_depth();
    test_input_walk_equivalence();
    test_visible_children();
    test_anchor_reorder();
    test_widget_skin();
    test_widget_skin_survives_cc_rebuild();
    test_widget_idempotent_edits();
    test_owned_budget();
    test_owned_canvas_position();
    test_layer_clip_compounds();
    test_held_drag_over_group();
    test_plugin_contract_copy();
    test_canvas_queries();
    test_canvas_floor_measures();
    test_overlay_off_canvas();
    test_overlay_retention();
    test_dirty_marking();
    test_layout_named_invalidation();
    test_walk_topology();
    test_mounted_world_resize();
    test_hover_input();
    test_cc_create_layer_is_passthrough();
    test_click_event_coords();
    test_pointer_owner_blocks_tree();
    test_layout_build();
    test_mount_layout();
    test_toplevel164_tab_strip();
    test_mutate_emit();
    test_apply_object_silhouette();
    test_drag_composite();
    test_drag_scrollbar_ondrag_held();
    test_drag_scrollbar_inplace_emit();
    test_drag_scrollbar_137_geometry();
    test_drag_cc_dragpickup_seeds();
    test_press_repeat_and_release();
    test_widget_hidden_cancels_active_input();
    test_scroll_hit();
    test_wheel_stops_at_interface();
    test_drag_scrolled();
    test_emit_icons();
    test_emit_stack_count_zero();
    test_emit_stack_count_placeholder();
    test_emit_golden();
    test_key_dispatch();
    test_input_field();
    test_same_frame_press_release_clicks();
    test_owned_control_click_reports_node();
    test_touch_swipe_scrolls_layer();
    test_touch_drag_on_draggable_does_not_swipe();
    test_feedback_overlay_never_takes_a_click();
    test_minimenu();
    test_id_index();
    test_block_pool();
    test_hook_store_churn();
    test_id_shortcuts();
    test_child_subid();
    test_cc_find_dynamic_only();
    test_menu_submenus();
    test_component_params();
    test_inkwell_spec_copy();
    test_open_close_steady();
    test_tree_arrays_bounded();
    test_mounted_component_inherits_container_hidden();
    test_clear_hooks_preserves_sibling_on_op();
    test_click_hook_inherits_nearest_parent();
    test_mount_slot_reclaim_no_shadow_text();
    test_pause_pending_please_wait();
    test_reclaim_drops_nested_mount_records();
    test_live_node_sets();
    test_timer_preorder();
    test_debug_overlay();
    test_chrome_exec();
    test_chrome_panel_draw();
    test_chrome_shell();
    test_entity_overlay_draw_order();
    test_scripted_entity_overlay();
    test_scripted_entity_overlay_clipped();
    test_scripted_overlay_arc();
    test_server_driven_viewport_widgets();
    test_frame_replacement();
    test_frame_authored_metadata();
    test_roles();

    if( g_failures )
    {
        fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }

    printf("All UITree tests passed.\n");
    return 0;
}
