#include "uitree_hover.h"

#include "uitree_layout.h"
#include "uitree_frame.h"
#include <stdlib.h>

#include <assert.h>
#include <stddef.h>

void
UITree_HoverRoutingReset(struct UIHoverRouting* routing)
{
    assert(routing);

    routing->hovered_node = -1;
    routing->over_main_com_id = -1;
    routing->over_side_com_id = -1;
    routing->over_chat_com_id = -1;
    routing->over_main_com_id_prev = -1;
    routing->over_side_com_id_prev = -1;
    routing->over_chat_com_id_prev = -1;
    routing->minimenu_node = -1;
    routing->chat_node = -1;
}

void
UITree_HoverRoutingBeginFrame(struct UIHoverRouting* routing)
{
    assert(routing);

    routing->hovered_node = -1;
    routing->over_main_com_id = -1;
    routing->over_side_com_id = -1;
    routing->over_chat_com_id = -1;
}

bool
UITree_HoverRoutingCommitFrame(struct UIHoverRouting* routing)
{
    assert(routing);

    if( routing->over_main_com_id != routing->over_main_com_id_prev ||
        routing->over_side_com_id != routing->over_side_com_id_prev ||
        routing->over_chat_com_id != routing->over_chat_com_id_prev )
    {
        routing->over_main_com_id_prev = routing->over_main_com_id;
        routing->over_side_com_id_prev = routing->over_side_com_id;
        routing->over_chat_com_id_prev = routing->over_chat_com_id;
        return true;
    }
    return false;
}

struct UITreeHoverIds
UITree_HoverRoutingToIds(struct UIHoverRouting const* routing)
{
    struct UITreeHoverIds ids = {
        .main_com_id = -1,
        .side_com_id = -1,
        .chat_com_id = -1,
    };
    assert(routing);

    ids.main_com_id = routing->over_main_com_id;
    ids.side_com_id = routing->over_side_com_id;
    ids.chat_com_id = routing->over_chat_com_id;
    return ids;
}

struct FrameHoverEvent
{
    int32_t node_plus_one;
    int hovered;
    int reset;
};
struct FrameHoverEvents
{
    struct FrameHoverEvent* items;
    int count, capacity;
};

static void
find_hovered_recursive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int mouse_x,
    int mouse_y,
    int scroll_off_x,
    int scroll_off_y,
    struct UITreeScrollClip const* clip,
    struct UITreeScrollClip const* surface,
    int* out_hovered_component_id,
    struct FrameHoverEvents* ordered,
    int ancestors_visible)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return;

    UITree_WalkCountNodeVisit(tree);

    /* An ancestor is not natively visible, so nothing under it is. The caller
     * carries that down instead of every node re-walking its whole ancestor
     * chain through UITree_NodeNativeVisible. */
    if( !ancestors_visible )
        return;

    bool const clipped = clip && clip->clip_w > 0 && clip->clip_h > 0 &&
                         !UITree_PointInClip(mouse_x, mouse_y, clip);
    if( clipped && !ordered->items ) return;

    int component = node_index;
    /* Match hit-test / emit: any hidden node is pruned (no self-report, no
     * children). IF_SETHIDE on type=5 spell icons must stop on_mouse_repeat
     * from firing — otherwise a later hidden Lumbridge icon overwrites a
     * visible jewellery-enchant sibling (last-match-wins). IF1 overlayer
     * tooltips stay correct: the visible cell redirects via over_layer_id;
     * the hidden tooltip layer never needs to self-report.
     *
     * Read before the native gate: both are pure rejections, and this one is
     * the common one (the ~2,000 hidden chat lines the walk enters a frame),
     * so it goes first and the gate's host questions are asked only of nodes
     * that survive it. */
    if( UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) || UITree_CompScreenHidden(tree, component) ||
        (UITree_CompProjectionHidden(tree, component) || UITree_CompWidgetHidden(tree, component)) ) return;

    /* Native visibility for THIS node only; the ancestors' half arrived above.
     * For the paint question the self and ancestor conditions are the same
     * test, so `gate.visible` answers both and is what the children get. */
    struct UITreeNativeGate const gate = UITree_NodeNativeGate(tree, component, -1, host);
    if( !gate.visible ) return;

    /* Inactive sidebar tabs contribute nothing — gate FIRST (like the emit
     * walk), before this node can self-report as hovered via over_layer_id /
     * over_color / hover hooks below. */
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR && host )
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        if( UITree_Host(host, &req) != UITree_CompSidebar(tree, component)->tabno )
            return;
    }

    int bx = 0;
    int by = 0;
    int bw = 0;
    int bh = 0;
    UITree_LayoutGetBounds(tree, component, &bx, &by, &bw, &bh);

    bool const mouse_in_bounds = !clipped && UITree_PointInScrolledBounds(
        mouse_x, mouse_y, bx, by, bw, bh, scroll_off_x, scroll_off_y);

    /* field4189/noClickThrough clears mouse events queued by widgets rendered
     * underneath before this widget contributes its own events. Preserve that
     * ordering here: discard the previous hover, then let this node/children
     * become hovered below. */
    int candidate = -1;
    int const reset = mouse_in_bounds &&
                      (UITree_CompNoClickThrough(tree, component) || (ordered->items && node_index == tree->world_index));

    if( mouse_in_bounds && UITree_CompComponentId(tree, component) >= 0 )
    {
        /* IF1 over-layer / colourOver redirect (TS addComponentOptions). */
        if( UITree_CompOverLayerId(tree, component) >= 0 )
            candidate = UITree_CompOverLayerId(tree, component);
        else if( UITree_CompOverColor(tree, component) != 0 )
            candidate = UITree_CompComponentId(tree, component);
        /* CS2/IF3 addition: components with hover scripts must also report as
         * hovered so on_mouse_over / on_mouse_leave / on_mouse_repeat dispatch
         * (main loop). */
        else if( UITree_Hooks(tree, component)->on_mouse_over.script_id > 0 ||
                 UITree_Hooks(tree, component)->on_mouse_leave.script_id > 0 ||
                 UITree_Hooks(tree, component)->on_mouse_repeat.script_id > 0 )
            candidate = UITree_CompComponentId(tree, component);
        /* A login checkbox with hover art: the deob swaps the plate while the
         * pointer is inside the box (class56.field472/473). */
        else if( UITree_CompType(tree, component) == UIELEM_BUILTIN_LOGIN_TOGGLE &&
                 UITree_CompLoginToggle(tree, component)->scene_id_hover > 0 )
            candidate = UITree_CompComponentId(tree, component);
    }

    if( ordered->items )
    {
        /*
         * A record that neither resets nor names a candidate is inert: the
         * scan over the reordered list does nothing at it. It is left out
         * rather than recorded, which is exact for the reorder too --
         * UITree_FrameReorder places a unit's tree at its FIRST record, and
         * because a unit's subtree is visited contiguously (a mount sweep
         * happens inside its container's visit), every record between a
         * unit's first inert one and its first live one belongs to that same
         * tree, so the surviving records keep their relative order. On the
         * gameframe this walk enters ~2,850 nodes a frame and a handful are
         * under the pointer; the rest used to be sorted and scanned for
         * nothing.
         */
        if( candidate >= 0 || reset )
        {
            assert(ordered->count < ordered->capacity);
            ordered->items[ordered->count++] = (struct FrameHoverEvent){ node_index + 1, candidate, reset };
        }
    }
    else
    {
        if( reset ) *out_hovered_component_id = -1;
        if( candidate >= 0 ) *out_hovered_component_id = candidate;
    }

    /* Inactive sidebar tabs already returned above; recursion only depends on
     * the mouse being inside this node's bounds. */
    if( !mouse_in_bounds && !ordered->items ) return;

    int child_scroll_x = scroll_off_x;
    int child_scroll_y = scroll_off_y;
    struct UITreeScrollClip child_clip = clip ? *clip : (struct UITreeScrollClip){ 0 };
    struct UITreeScrollClip child_surface = surface ? *surface : (struct UITreeScrollClip){ 0 };

    /* Same shared clip rule as the emit walk (UITree_LayerChildClip), so hover
     * matches drawn pixels: own bounds ∩ the clip it was drawn under
     * (OldSchool) or ∩ the enclosing surface (2004). Screen coords (emit clips at x - scroll_off). */
    {
        struct UITreeScrollClip cc, cs;
        /* Collapsed clipping layer: nothing under it is drawn, so nothing under
         * it can be hit either (same rule as emit_walk_node). */
        if( UITree_LayerCullsChildren(tree, component, bw, bh) )
            return;
        enum UITreeChildClip const rule = UITree_LayerChildClip(
            tree, component, clip, surface, bx - scroll_off_x, by - scroll_off_y, bw, bh, &cc, &cs);
        if( rule == UITREE_CHILD_CLIP_EMPTY )
            return;
        if( rule == UITREE_CHILD_CLIP_SET )
        {
            child_clip = cc;
            child_surface = cs;
        }
    }
    if( UITree_CompType(tree, component) == UIELEM_RS_LAYER )
    {
        int effective_scroll_x;
        int effective_scroll_y;
        UITree_ScrollGetClamped(tree, component, &effective_scroll_x, &effective_scroll_y);
        if( UITree_ScrollLayerNeedsHorizontal(tree, component) )
            child_scroll_x += effective_scroll_x;
        if( UITree_ScrollLayerNeedsVertical(tree, component) )
            child_scroll_y += effective_scroll_y;
    }

    /* Rendering visits InterfaceParent roots after ordinary children and does
     * not apply the host's own scroll to them. Hover must use that same order
     * and origin or a mounted control can draw in one place and fire hover
     * hooks in another. Type-0 capture also clears hover selected underneath
     * the host before the mounted subtree gets its turn. */
    int const mount_rec = UITree_InterfaceParentFind(tree, UITree_CompComponentId(tree, component));
    int const has_mounts = mount_rec >= 0;
    int const mount_type = has_mounts ? tree->interface_parents[mount_rec].type : -1;
    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, node_index, &vis_count); }
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        if( mount_sweep == 1 && mount_type == 0 )
            *out_hovered_component_id = -1;

        for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, node_index); vi++ )
        {
            int32_t const child = UITree_CompVisibleChildren(tree, node_index)[vi];
            int const is_mount =
                has_mounts &&
                UITree_ChildMountType(
                    tree, UITree_CompComponentId(tree, component), child) >= 0;
            if( is_mount != mount_sweep )
                continue;
            find_hovered_recursive(
                tree,
                host,
                child,
                mouse_x,
                mouse_y,
                is_mount ? scroll_off_x : child_scroll_x,
                is_mount ? scroll_off_y : child_scroll_y,
                &child_clip,
                &child_surface,
                out_hovered_component_id, ordered, gate.visible);
        }
    }
}

int
UITree_FindHoveredComponentIdForRegion(
    struct UITree const* tree, struct UITreeHost const* host, int32_t root_index,
    int mouse_x, int mouse_y, int region_x, int region_y, int region_w, int region_h)
{
    int hovered = -1;
    struct FrameHoverEvents ordered = { 0 };
    assert(tree);
    if( region_w <= 0 || region_h <= 0 || mouse_x < region_x || mouse_y < region_y ||
        mouse_x >= region_x + region_w || mouse_y >= region_y + region_h ||
        (root_index >= 0 && (uint32_t)root_index >= tree->component_count) ) return -1;
    if( UITree_FrameHasDepth(tree) )
    {
        /* Borrowed, not allocated: this used to be a ~9 KB calloc+free per call
         * on the plugin path. Undefined contents are fine — every entry up to
         * `count` is fully assigned before it is read. */
        ordered.capacity = (int)tree->component_count + 1;
        ordered.items = UITree_WalkScratchAcquire(
            tree, UITREE_WALK_SCRATCH_HOVER, (size_t)ordered.capacity * sizeof(*ordered.items));
    }
    if( root_index >= 0 )
        find_hovered_recursive(tree, host, root_index, mouse_x, mouse_y, 0, 0,
                               NULL, NULL, &hovered, &ordered,
                               /* A region walk can start anywhere in the tree, so
                                * its ancestors are a real question. */
                               UITree_NodeNativeChainPresent(
                                   tree, host, UITree_CompParent(tree, root_index), -1, false));
    else
        for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
            if( UITree_RootIsDisplayable(tree, root) )
                find_hovered_recursive(tree, host, root, mouse_x, mouse_y, 0, 0,
                                       NULL, NULL, &hovered, &ordered,
                                       UITree_NodeNativeChainPresent(
                                           tree, host, UITree_CompParent(tree, root), -1, false));
    if( ordered.items )
    {
        ordered.count = UITree_FrameReorder(tree, host, ordered.items, ordered.count,
                          sizeof(*ordered.items), offsetof(struct FrameHoverEvent, node_plus_one));
        for( int i = 0; i < ordered.count; i++ )
        {
            if( ordered.items[i].reset ) hovered = -1;
            if( ordered.items[i].hovered >= 0 ) hovered = ordered.items[i].hovered;
        }
        UITree_WalkScratchRelease(tree, UITREE_WALK_SCRATCH_HOVER);
    }
    return hovered;
}
