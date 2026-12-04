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
 * A node is two records: the MAIN one (struct UITreeComponent), which holds
 * what the per-frame paths read, and its EXT record (struct
 * UITreeComponentExt), reached through the main record's `ext`, which holds
 * what only events read. The rows below say which record a field is on, and a
 * caller never needs to know.
 *
 *   UITREE_COMP_FIELD(T, Name, path)   main record
 *   UITREE_COMP_EXT(T, Name, path)     ext record
 *     T    UITree_Comp<Name>(tree, node)
 *     void UITree_CompSet<Name>(tree, node, v)
 *   UITREE_COMP_EXT_ARRAY(T, Name, path)
 *     T const* UITree_Comp<Name>(tree, node)
 *     T*       UITree_Comp<Name>Mut(tree, node)
 *   UITREE_COMP_BLOCK(T, Name, path)   main record, handed out whole
 *     T const* UITree_Comp<Name>(tree, node)
 *     T*       UITree_Comp<Name>Mut(tree, node)
 *
 * An ext read of a node that has no record of its own reads record 0, the
 * shared defaults, so a read never branches. An ext write of the default
 * value to such a node is a no-op; any other write gives the node its record
 * first (UITree_ExtMut).
 *
 * A setter asserts that the value survives the narrower width it is stored
 * in. Each row is `static inline`; the checks are asserts, compiled out
 * under NDEBUG.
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

/** The node's ext record, or record 0 (the defaults) when it has none. */
static inline struct UITreeComponentExt const*
uitree_ext_at(struct UITree const* tree, int node)
{
    struct UITreeComponent const* c = uitree_comp_at(tree, node);
    assert(tree->exts);
    assert(c->ext < tree->ext_count);
    return &tree->exts[c->ext];
}

/** The node's own ext record, given one first if it is still on record 0.
 *  Never for a freed slot. @see UITree_ExtMut. */
struct UITreeComponentExt*
UITree_ExtMut(struct UITree* tree, int node);

#define UITREE_COMP_FIELD(T, Name, path)                                                           \
    static inline T UITree_Comp##Name(struct UITree const* tree, int node)                         \
    {                                                                                              \
        return (T)uitree_comp_at(tree, node)->path;                                                \
    }                                                                                              \
    static inline void UITree_CompSet##Name(struct UITree* tree, int node, T v)                    \
    {                                                                                              \
        struct UITreeComponent* const c_ = uitree_comp_at_mut(tree, node);                         \
        c_->path = v;                                                                              \
        assert((T)c_->path == v);                                                                  \
    }

#define UITREE_COMP_EXT(T, Name, path)                                                             \
    static inline T UITree_Comp##Name(struct UITree const* tree, int node)                         \
    {                                                                                              \
        return (T)uitree_ext_at(tree, node)->path;                                                 \
    }                                                                                              \
    static inline void UITree_CompSet##Name(struct UITree* tree, int node, T v)                    \
    {                                                                                              \
        struct UITreeComponentExt* e_;                                                             \
        if( uitree_comp_at(tree, node)->ext == 0 && (T)tree->exts[0].path == v )                   \
            return;                                                                                \
        e_ = UITree_ExtMut(tree, node);                                                            \
        e_->path = v;                                                                              \
        assert((T)e_->path == v);                                                                  \
    }

#define UITREE_COMP_EXT_ARRAY(T, Name, path)                                                       \
    static inline T const* UITree_Comp##Name(struct UITree const* tree, int node)                  \
    {                                                                                              \
        return uitree_ext_at(tree, node)->path;                                                    \
    }                                                                                              \
    static inline T* UITree_Comp##Name##Mut(struct UITree* tree, int node)                         \
    {                                                                                              \
        return UITree_ExtMut(tree, node)->path;                                                    \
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

/* Links, identity and the per-visit flags. */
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

/* The box: the layout-resolved bounds every walk reads, then the authored
 * layout inputs the resolve reads. */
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
UITREE_COMP_EXT(int, AnchorX, anchor_x)
UITREE_COMP_EXT(int, AnchorY, anchor_y)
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

/* Behavior: what the walks and the hit tests read is on the main record; the
 * CS1 scripts and the target mask, which only events read, are on the ext. */
UITREE_COMP_FIELD(uint8_t, Hide, hide)
UITREE_COMP_EXT(uint8_t, ScriptKind, script_kind)
UITREE_COMP_FIELD(int, ScriptsCount, scripts_count)
UITREE_COMP_EXT(int**, Scripts, scripts)
UITREE_COMP_EXT(int*, ScriptsLengths, scripts_lengths)
UITREE_COMP_EXT(int, ComparatorCount, comparator_count)
UITREE_COMP_EXT(int*, ScriptComparator, script_comparator)
UITREE_COMP_EXT(int*, ScriptOperand, script_operand)
UITREE_COMP_FIELD(int, ButtonType, button_type)
UITREE_COMP_FIELD(int, ClientCode, client_code)
UITREE_COMP_FIELD(int32_t, ClickMask, click_mask)
UITREE_COMP_EXT(int32_t, TargetMask, target_mask)
UITREE_COMP_FIELD(int, OverLayerId, over_layer_id)
UITREE_COMP_FIELD(int, OverColor, over_color)
UITREE_COMP_FIELD(int, ActiveColor, active_color)
UITREE_COMP_FIELD(int, ActiveOverColor, active_over_color)

/* Everything else on the node. */
UITREE_COMP_FIELD(uint8_t, Freed, freed)
UITREE_COMP_FIELD(uint64_t, Incarnation, incarnation)
UITREE_COMP_FIELD(int32_t, FreeNext, list_next)
UITREE_COMP_EXT(int32_t, LastChildHint, last_child_hint)
UITREE_COMP_EXT(int32_t, ChildKeyMax, child_key_max)
UITREE_COMP_EXT(int32_t*, ChildKeyIndex, child_key_index)
UITREE_COMP_EXT(int32_t, ChildKeyIndexCap, child_key_index_cap)
UITREE_COMP_EXT(uint8_t, ChildKeyIndexBad, child_key_index_bad)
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
UITREE_COMP_EXT(int, FillColour, fill_colour)
UITREE_COMP_EXT(char*, DataText, data_text)
UITREE_COMP_FIELD(uint8_t, NoClickThrough, no_click_through)
UITREE_COMP_EXT(uint8_t, Draggable, draggable)
UITREE_COMP_EXT(int, DragBehavior, drag_behavior)
UITREE_COMP_EXT(uint8_t, DragDeadZone, drag_dead_zone)
UITREE_COMP_EXT(uint8_t, DragDeadTime, drag_dead_time)
UITREE_COMP_EXT(uint8_t, ModelTransparent, model_transparent)
UITREE_COMP_EXT(int, DragRenderAreaUid, drag_render_area_uid)
UITREE_COMP_EXT(int, DragRenderAreaChildIndex, drag_render_area_child_index)
UITREE_COMP_EXT(int, DragVisualX, drag_visual_x)
UITREE_COMP_EXT(int, DragVisualY, drag_visual_y)
UITREE_COMP_EXT(int, DragVisualTrans, drag_visual_trans)
UITREE_COMP_FIELD(uint8_t, Cs1Active, cs1_active)
UITREE_COMP_FIELD(uint8_t, NativeHide, native_hide)
UITREE_COMP_FIELD(uint8_t, MountHidden, mount_hidden)
UITREE_COMP_EXT_ARRAY(int, Cs1Values, cs1_values)
UITREE_COMP_FIELD(struct UITreeRuntimeHooks*, RuntimeHooks, runtime_hooks)
UITREE_COMP_EXT(int, TargetPriority, target_priority)
UITREE_COMP_EXT(uint8_t, ForceLeftClick, force_left_click)
UITREE_COMP_EXT(uint64_t, PluginOwner, plugin_owner)
UITREE_COMP_EXT(char*, PluginKey, plugin_key)
UITREE_COMP_EXT(uint64_t, PluginOpSerial, plugin_op_serial)
UITREE_COMP_FIELD(uint8_t, PluginCanvasPinned, plugin_canvas_pinned)
UITREE_COMP_EXT(int32_t, PluginCanvasX, plugin_canvas_x)
UITREE_COMP_EXT(int32_t, PluginCanvasY, plugin_canvas_y)
UITREE_COMP_FIELD(uint8_t, ScreenHidden, screen_hidden)
UITREE_COMP_FIELD(uint8_t, ProjectionHidden, projection_hidden)
UITREE_COMP_FIELD(uint8_t, WidgetHidden, widget_hidden)
UITREE_COMP_FIELD(uint8_t, WidgetTextOutline, widget_text_outline)
UITREE_COMP_FIELD(uint8_t, SlotTag, slot_tag)
UITREE_COMP_FIELD(uint8_t, FrameMemberPlus1, frame_member_plus1)
UITREE_COMP_EXT(uint16_t, RoleId, role_id)
UITREE_COMP_EXT(uint32_t, HotkeyEffects, hotkey_effects)
UITREE_COMP_EXT(struct UITreeComponentParam*, Params, params)
UITREE_COMP_EXT(int, ParamsCount, params_count)
UITREE_COMP_EXT(int, ParamsCapacity, params_capacity)
UITREE_COMP_FIELD(int, ScrollX, scroll_x)
UITREE_COMP_FIELD(int, ScrollY, scroll_y)
UITREE_COMP_EXT(int, TransBot, trans_bot)
UITREE_COMP_FIELD(uint16_t, MenuOptions, menu_options)
UITREE_COMP_FIELD(uint16_t, OpKeys, op_keys)
UITREE_COMP_EXT(struct UITreeMenuSubmenuOptions*, MenuSubmenus, menu_submenus)

/* Host-owned live-widget geometry edits, on the ext record. The main record's
 * `has_widget_geometry` answers for the frame paths (the emit's skin and text
 * edits, the resolve's position override), so they follow `ext` only for a
 * node a plugin has edited. */
static inline struct UITreeWidgetGeometry*
UITree_CompWidgetGeometry(struct UITree const* tree, int node)
{
    return uitree_comp_at(tree, node)->has_widget_geometry ? uitree_ext_at(tree, node)->widget_geometry : NULL;
}
static inline void
UITree_CompSetWidgetGeometry(struct UITree* tree, int node, struct UITreeWidgetGeometry* v)
{
    if( !v && !uitree_comp_at(tree, node)->has_widget_geometry )
        return;
    UITree_ExtMut(tree, node)->widget_geometry = v;
    uitree_comp_at_mut(tree, node)->has_widget_geometry = v != NULL;
}

/* The model render cache is an RS_MODEL's, in its arm. Any other node has
 * none, and may only be told so. */
static inline struct UITreeModelRenderCache*
UITree_CompModelRenderCache(struct UITree const* tree, int node)
{
    struct UITreeComponent const* c = uitree_comp_at(tree, node);
    return c->type == UIELEM_RS_MODEL ? c->u.rs_model.model_render_cache : NULL;
}
static inline void
UITree_CompSetModelRenderCache(struct UITree* tree, int node, struct UITreeModelRenderCache* v)
{
    struct UITreeComponent* c = uitree_comp_at_mut(tree, node);
    if( c->type != UIELEM_RS_MODEL )
    {
        assert(!v);
        return;
    }
    c->u.rs_model.model_render_cache = v;
}

/* Whole block, for the layout code that resolves a box as one unit. */
UITREE_COMP_BLOCK(struct UITreeElemPosition, Position, position)

/* Per-type data: one arm of the union, selected by `type`. An arm stays
 * together, so it is handed out whole. */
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
#undef UITREE_COMP_EXT
#undef UITREE_COMP_EXT_ARRAY
#undef UITREE_COMP_BLOCK

#endif
