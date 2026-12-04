#ifndef SRC_UI_UITREE_COMP_H
#define SRC_UI_UITREE_COMP_H

/*
 * Field accessors for a UI tree node.
 *
 * Every read and write of a node's fields outside the few low-level places in
 * ui/uitree.c that own a slot's storage (push, reclaim, copy, checkpoint) goes
 * through these, addressed by tree and node index -- never by a
 * `struct UITreeComponent*` held across calls.
 *
 * Why: the node is ~490 bytes, and the per-frame walks read a few dozen of
 * them. The plan is a dense main node holding what the walks read plus an
 * index into a side array holding what only events read (drag state, CS1
 * values, params, the child-key index, the model render cache, widget
 * geometry, the plugin canvas fields, the 64-bit ids). With every access
 * behind a row of this table, that split changes the rows' storage and the
 * struct, and no caller.
 *
 * Each row is `static inline` so a walk compiles to the same loads it always
 * did. The index check is an assert, compiled out under NDEBUG.
 *
 *   UITREE_COMP_FIELD(T, Name, path)   T    UITree_Comp<Name>(tree, node)
 *                                      void UITree_CompSet<Name>(tree, node, v)
 *   UITREE_COMP_ARRAY(T, Name, path)   T const* UITree_Comp<Name>(tree, node)
 *                                      T*       UITree_Comp<Name>Mut(tree, node)
 *   UITREE_COMP_BLOCK(T, Name, path)   T const* UITree_Comp<Name>(tree, node)
 *                                      T*       UITree_Comp<Name>Mut(tree, node)
 *
 * Included from ui/uitree.h right after struct UITree; not on its own.
 */

#include <assert.h>
#include <stdint.h>

static inline struct UITreeComponent const*
uitree_comp_at(struct UITree const* tree, int node)
{
    assert(tree);
    assert(node >= 0);
    assert((uint32_t)node < tree->component_count);
    return &tree->components[node];
}

static inline struct UITreeComponent*
uitree_comp_at_mut(struct UITree* tree, int node)
{
    assert(tree);
    assert(node >= 0);
    assert((uint32_t)node < tree->component_count);
    return &tree->components[node];
}

#define UITREE_COMP_FIELD(T, Name, path)                                                           \
    static inline T UITree_Comp##Name(struct UITree const* tree, int node)                         \
    {                                                                                              \
        return uitree_comp_at(tree, node)->path;                                                   \
    }                                                                                              \
    static inline void UITree_CompSet##Name(struct UITree* tree, int node, T v)                    \
    {                                                                                              \
        uitree_comp_at_mut(tree, node)->path = v;                                                  \
    }

#define UITREE_COMP_ARRAY(T, Name, path)                                                           \
    static inline T const* UITree_Comp##Name(struct UITree const* tree, int node)                  \
    {                                                                                              \
        return uitree_comp_at(tree, node)->path;                                                   \
    }                                                                                              \
    static inline T* UITree_Comp##Name##Mut(struct UITree* tree, int node)                         \
    {                                                                                              \
        return uitree_comp_at_mut(tree, node)->path;                                               \
    }

#define UITREE_COMP_BLOCK(T, Name, path)                                                           \
    static inline T const* UITree_Comp##Name(struct UITree const* tree, int node)                  \
    {                                                                                              \
        return &uitree_comp_at(tree, node)->path;                                                  \
    }                                                                                              \
    static inline T* UITree_Comp##Name##Mut(struct UITree* tree, int node)                         \
    {                                                                                              \
        return &uitree_comp_at_mut(tree, node)->path;                                              \
    }

/* Hot block: links, identity and the per-visit flags. */
UITREE_COMP_FIELD(enum UITreeComponentType, Type, type)
UITREE_COMP_FIELD(int32_t, Parent, parent)
UITREE_COMP_FIELD(int32_t, FirstChild, first_child)
UITREE_COMP_FIELD(int32_t, NextSibling, next_sibling)
UITREE_COMP_FIELD(int, ComponentId, component_id)
UITREE_COMP_FIELD(int, Trans, trans)
UITREE_COMP_FIELD(uint8_t, If3, if3)
UITREE_COMP_FIELD(uint8_t, DragActive, drag_active)
UITREE_COMP_FIELD(uint8_t, AlwaysDirty, always_dirty)
UITREE_COMP_FIELD(uint8_t, IsDirty, is_dirty)

/* The box: layout-resolved bounds first (the per-visit reads), then the
 * authored layout inputs. Field by field, so the hot front and the cold rest
 * can live apart. */
UITREE_COMP_FIELD(uint8_t, LayoutResolved, position.layout_resolved)
UITREE_COMP_FIELD(int, AbsX, position.abs_x)
UITREE_COMP_FIELD(int, AbsY, position.abs_y)
UITREE_COMP_FIELD(int, AbsW, position.abs_w)
UITREE_COMP_FIELD(int, AbsH, position.abs_h)
UITREE_COMP_FIELD(int, X, position.x)
UITREE_COMP_FIELD(int, Y, position.y)
UITREE_COMP_FIELD(int, Width, position.width)
UITREE_COMP_FIELD(int, Height, position.height)
UITREE_COMP_FIELD(enum UITreeElemPositionKind, PositionKind, position.kind)
UITREE_COMP_FIELD(int, RelativeFlags, position.relative_flags)
UITREE_COMP_FIELD(int, AnchorX, position.anchor_x)
UITREE_COMP_FIELD(int, AnchorY, position.anchor_y)
UITREE_COMP_FIELD(int, Left, position.left)
UITREE_COMP_FIELD(int, Top, position.top)
UITREE_COMP_FIELD(int, Right, position.right)
UITREE_COMP_FIELD(int, Bottom, position.bottom)
UITREE_COMP_FIELD(int8_t, XMode, position.x_mode)
UITREE_COMP_FIELD(int8_t, YMode, position.y_mode)
UITREE_COMP_FIELD(int8_t, WidthMode, position.width_mode)
UITREE_COMP_FIELD(int8_t, HeightMode, position.height_mode)
UITREE_COMP_FIELD(int, AspectW, position.aspect_w)
UITREE_COMP_FIELD(int, AspectH, position.aspect_h)
UITREE_COMP_FIELD(int, SafeAreaSource, position.safe_area_source)
UITREE_COMP_FIELD(int, SafeAreaFlags, position.safe_area_flags)
UITREE_COMP_FIELD(int, SafeAreaMargin, position.safe_area_margin)

/* Behavior: `hide` is read on every visit; the rest only by events. */
UITREE_COMP_FIELD(uint8_t, Hide, behavior.hide)
UITREE_COMP_FIELD(uint8_t, ScriptKind, behavior.script_kind)
UITREE_COMP_FIELD(int, ScriptsCount, behavior.scripts_count)
UITREE_COMP_FIELD(int**, Scripts, behavior.scripts)
UITREE_COMP_FIELD(int*, ScriptsLengths, behavior.scripts_lengths)
UITREE_COMP_FIELD(int, ComparatorCount, behavior.comparator_count)
UITREE_COMP_FIELD(int*, ScriptComparator, behavior.script_comparator)
UITREE_COMP_FIELD(int*, ScriptOperand, behavior.script_operand)
UITREE_COMP_FIELD(int, ButtonType, behavior.button_type)
UITREE_COMP_FIELD(int, ClientCode, behavior.client_code)
UITREE_COMP_FIELD(int32_t, ClickMask, behavior.click_mask)
UITREE_COMP_FIELD(int32_t, TargetMask, behavior.target_mask)
UITREE_COMP_FIELD(int, OverLayerId, behavior.over_layer_id)
UITREE_COMP_FIELD(int, OverColor, behavior.over_color)
UITREE_COMP_FIELD(int, ActiveColor, behavior.active_color)
UITREE_COMP_FIELD(int, ActiveOverColor, behavior.active_over_color)

/* Everything else on the node. */
UITREE_COMP_FIELD(uint8_t, Freed, freed)
UITREE_COMP_FIELD(uint64_t, Incarnation, incarnation)
UITREE_COMP_FIELD(int32_t, FreeNext, free_next)
UITREE_COMP_FIELD(int32_t, LastChildHint, last_child_hint)
UITREE_COMP_FIELD(int32_t, ChildKeyMax, child_key_max)
UITREE_COMP_FIELD(int32_t*, ChildKeyIndex, child_key_index)
UITREE_COMP_FIELD(int32_t, ChildKeyIndexCap, child_key_index_cap)
UITREE_COMP_FIELD(uint8_t, ChildKeyIndexBad, child_key_index_bad)
UITREE_COMP_FIELD(int32_t*, VisibleChildren, visible_children)
UITREE_COMP_FIELD(int32_t, VisibleChildCount, visible_child_count)
UITREE_COMP_FIELD(int32_t, VisibleChildCapacity, visible_child_capacity)
UITREE_COMP_FIELD(uint8_t, VisibleChildrenValid, visible_children_valid)
UITREE_COMP_FIELD(uint8_t, Dynamic, dynamic)
UITREE_COMP_FIELD(int, DynamicChildIndex, dynamic_child_index)
UITREE_COMP_FIELD(int, ItemId, item_id)
UITREE_COMP_FIELD(int, ItemCount, item_count)
UITREE_COMP_FIELD(int, ItemSceneId, item_scene_id)
UITREE_COMP_FIELD(int, ItemAtlasIndex, item_atlas_index)
UITREE_COMP_FIELD(uint8_t, ItemNumMode, item_num_mode)
UITREE_COMP_FIELD(int, Colour, colour)
UITREE_COMP_FIELD(int, FillColour, fill_colour)
UITREE_COMP_FIELD(char*, DataText, data_text)
UITREE_COMP_FIELD(uint8_t, NoClickThrough, no_click_through)
UITREE_COMP_FIELD(uint8_t, Draggable, draggable)
UITREE_COMP_FIELD(int, DragBehavior, drag_behavior)
UITREE_COMP_FIELD(uint8_t, DragDeadZone, drag_dead_zone)
UITREE_COMP_FIELD(uint8_t, DragDeadTime, drag_dead_time)
UITREE_COMP_FIELD(uint8_t, ModelTransparent, model_transparent)
UITREE_COMP_FIELD(struct UITreeModelRenderCache*, ModelRenderCache, model_render_cache)
UITREE_COMP_FIELD(int, DragRenderAreaUid, drag_render_area_uid)
UITREE_COMP_FIELD(int, DragRenderAreaChildIndex, drag_render_area_child_index)
UITREE_COMP_FIELD(int, DragVisualX, drag_visual_x)
UITREE_COMP_FIELD(int, DragVisualY, drag_visual_y)
UITREE_COMP_FIELD(int, DragVisualTrans, drag_visual_trans)
UITREE_COMP_FIELD(uint8_t, Cs1Active, cs1_active)
UITREE_COMP_FIELD(uint8_t, NativeHide, native_hide)
UITREE_COMP_FIELD(uint8_t, MountHidden, mount_hidden)
UITREE_COMP_ARRAY(int, Cs1Values, cs1_values)
UITREE_COMP_FIELD(struct UITreeRuntimeHooks*, RuntimeHooks, runtime_hooks)
UITREE_COMP_FIELD(int, TargetPriority, target_priority)
UITREE_COMP_FIELD(uint8_t, ForceLeftClick, force_left_click)
UITREE_COMP_FIELD(struct UITreeWidgetGeometry*, WidgetGeometry, widget_geometry)
UITREE_COMP_FIELD(uint64_t, PluginOwner, plugin_owner)
UITREE_COMP_FIELD(char*, PluginKey, plugin_key)
UITREE_COMP_FIELD(uint64_t, PluginOpSerial, plugin_op_serial)
UITREE_COMP_FIELD(uint8_t, PluginCanvasPinned, plugin_canvas_pinned)
UITREE_COMP_FIELD(int32_t, PluginCanvasX, plugin_canvas_x)
UITREE_COMP_FIELD(int32_t, PluginCanvasY, plugin_canvas_y)
UITREE_COMP_FIELD(uint8_t, ScreenHidden, screen_hidden)
UITREE_COMP_FIELD(uint8_t, ProjectionHidden, projection_hidden)
UITREE_COMP_FIELD(uint8_t, WidgetHidden, widget_hidden)
UITREE_COMP_FIELD(uint8_t, WidgetTextOutline, widget_text_outline)
UITREE_COMP_FIELD(uint8_t, SlotTag, slot_tag)
UITREE_COMP_FIELD(uint8_t, FrameMemberPlus1, frame_member_plus1)
UITREE_COMP_FIELD(uint16_t, RoleId, role_id)
UITREE_COMP_FIELD(uint32_t, HotkeyEffects, hotkey_effects)
UITREE_COMP_FIELD(struct UITreeComponentParam*, Params, params)
UITREE_COMP_FIELD(int, ParamsCount, params_count)
UITREE_COMP_FIELD(int, ParamsCapacity, params_capacity)
UITREE_COMP_FIELD(int, ScrollX, scroll_x)
UITREE_COMP_FIELD(int, ScrollY, scroll_y)
UITREE_COMP_FIELD(int, TransBot, trans_bot)
UITREE_COMP_FIELD(uint16_t, MenuOptions, menu_options)
UITREE_COMP_FIELD(uint16_t, OpKeys, op_keys)
UITREE_COMP_FIELD(struct UITreeMenuSubmenuOptions*, MenuSubmenus, menu_submenus)

/* Whole blocks, for the layout code that resolves a box as one unit. */
UITREE_COMP_BLOCK(struct UITreeElemPosition, Position, position)
UITREE_COMP_BLOCK(struct UITreeBehavior, Behavior, behavior)

/* Per-type data: one arm of the union, selected by `type`. An arm stays
 * together wherever it lives, so it is handed out whole. */
UITREE_COMP_BLOCK(struct UITreeArmSprite, Sprite, u.sprite)
UITREE_COMP_BLOCK(struct UITreeArmInkwell, Inkwell, u.inkwell)
UITREE_COMP_BLOCK(struct UITreeArmRedstoneTab, RedstoneTab, u.redstone_tab)
UITREE_COMP_BLOCK(struct UITreeArmMinimap, Minimap, u.minimap)
UITREE_COMP_BLOCK(struct UITreeArmWorld, World, u.world)
UITREE_COMP_BLOCK(struct UITreeArmSidebar, Sidebar, u.sidebar)
UITREE_COMP_BLOCK(struct UITreeArmRsText, RsText, u.rs_text)
UITREE_COMP_BLOCK(struct UITreeArmRsGraphic, RsGraphic, u.rs_graphic)
UITREE_COMP_BLOCK(struct UITreeArmRsModel, RsModel, u.rs_model)
UITREE_COMP_BLOCK(struct UITreeArmRsRect, RsRect, u.rs_rect)
UITREE_COMP_BLOCK(struct UITreeArmRsArc, RsArc, u.rs_arc)
UITREE_COMP_BLOCK(struct UITreeArmRsInv, RsInv, u.rs_inv)
UITREE_COMP_BLOCK(struct UITreeArmRsLayer, RsLayer, u.rs_layer)
UITREE_COMP_BLOCK(struct UITreeArmTabIcon, TabIcon, u.tab_icon)
UITREE_COMP_BLOCK(struct UITreeArmMinimenu, Minimenu, u.minimenu)
UITREE_COMP_BLOCK(struct UITreeArmHovertext, Hovertext, u.hovertext)
UITREE_COMP_BLOCK(struct UITreeArmRebootTimer, RebootTimer, u.reboot_timer)
UITREE_COMP_FIELD(struct UITreeLoginInputConfig*, LoginInputPtr, u.login_input)
UITREE_COMP_BLOCK(struct UITreeArmLoginButton, LoginButton, u.login_button)
UITREE_COMP_BLOCK(struct UITreeArmLoginToggle, LoginToggle, u.login_toggle)
UITREE_COMP_BLOCK(struct UITreeArmLoginMessage, LoginMessage, u.login_message)
UITREE_COMP_BLOCK(struct UITreeArmTitleProgress, TitleProgress, u.title_progress)
UITREE_COMP_BLOCK(struct UITreeArmTitleFlames, TitleFlames, u.title_flames)
UITREE_COMP_BLOCK(struct UITreeArmTitleProgressText, TitleProgressText, u.title_progress_text)
UITREE_COMP_FIELD(struct UITreeDebugOverlayConfig*, DebugOverlayPtr, u.debug_overlay)
UITREE_COMP_FIELD(struct UITreeChatConfig*, ChatPtr, u.chat)
UITREE_COMP_FIELD(struct UITreeChatButtonConfig*, ChatButtonPtr, u.chat_button)
UITREE_COMP_BLOCK(struct UITreeArmRsLine, RsLine, u.rs_line)
UITREE_COMP_BLOCK(struct UITreeArmRsInvText, RsInvText, u.rs_inv_text)

#undef UITREE_COMP_FIELD
#undef UITREE_COMP_ARRAY
#undef UITREE_COMP_BLOCK

#endif
