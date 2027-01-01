#include "telemetry/telemetry.h"
#include <stdio.h>
#include <stdlib.h>
#include "uitree_input.h"

#include "uitree_inv_view.h"
#include "uitree_layout.h"
#include "uitree_frame.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "log/torirs_log.h"

static int32_t frame_ordered_hit(struct UITree const* tree, struct UITreeHost const* host,
                                 int px, int py, int geometric);

/* Screen click (px,py) landed on one of an RS_INV grid's slot rects. Inventory
 * components carry cols/rows in their base width/height (4x7 for the backpack),
 * so the node's own layout bounds are only a few pixels — the drawn slots span
 * far past them. The reference hit-tests each 32x32 slot rect directly
 * (addComponentOptions TYPE_INV), so collection must too, or the whole grid is
 * invisible to the right-click menu. scroll_off is folded into the click the
 * same way add_inv_slot_rows does (UITree_AccumScrollOffset). */
static bool
collect_inv_grid_slot_hit(
    struct UITree const* tree,
    int component,
    int bx,
    int by,
    int px,
    int py,
    int scroll_off_x,
    int scroll_off_y)
{
    struct UITreeInvGridLayout layout;

    if( UITree_CompType(tree, component) != UIELEM_RS_INV )
        return false;

    layout.cols = UITree_CompRsInv(tree, component)->cols;
    layout.rows = UITree_CompRsInv(tree, component)->rows;
    layout.margin_x = UITree_CompRsInv(tree, component)->margin_x;
    layout.margin_y = UITree_CompRsInv(tree, component)->margin_y;
    layout.offset_x = UITree_InvSlots(tree, component)->offset_x;
    layout.offset_y = UITree_InvSlots(tree, component)->offset_y;

    return UITree_InvViewGridHitTest(bx, by, &layout, px + scroll_off_x, py + scroll_off_y) >= 0;
}

bool
UITree_PointInComponent(
    struct UITree const* tree,
    int node,
    int px,
    int py)
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    UITree_LayoutGetBounds(tree, node, &x, &y, &w, &h);
    if( w <= 0 || h <= 0 )
        return false;
    return px >= x && px < x + w && py >= y && py < y + h;
}

static bool
rs_node_is_decorative_passthrough(
    struct UITree const* tree,
    int component)
{
    if( UITree_CompButtonType(tree, component) != 0 || UITree_CompClientCode(tree, component) != 0 )
        return false;
    if( UITree_CompClickMask(tree, component) != 0 )
        return false;
    /* An `option` or any op text. */
    return !UITree_MenuHasOpText(tree, component);
}

bool
UITree_ComponentIsPassThrough(
    struct UITree const* tree,
    int component,
    struct UITreeHost const* host)
{
    assert(component >= 0);

    /* Runtime click/op/hold/drag hooks make the node a real click target even
     * if it is a layer or decorative graphic (scrollbar arrows are hold-only). */
    uint64_t const hooks = UITree_HookMask(tree, component);
    if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK)) || (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_OP)) ||
        (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_HOLD)) || (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK_REPEAT)) ||
        (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_RELEASE)) || (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_DRAG)) ||
        UITree_ComponentIsDraggable(tree, component) )
        return false;

    /* An IF3 text-entry field is a click target on the strength of BEING one.
     * It carries no op, no click mask and no hook -- `~torirs_cc_search_box`
     * creates the type-12 child and sets nothing but its font, its colour and
     * its input limits -- so every other test here calls it decoration and the
     * click falls through to the panel behind it. That is exactly what "the
     * text box does nothing" was: no menu row, no packet, no focus, nothing to
     * see. @see `rs_text.input` in uitree.h. */
    if( UITree_IsInputNode(tree, component) )
        return false;

    switch( UITree_CompType(tree, component) )
    {
    case UIELEM_BUILTIN_WORLD:
    case UIELEM_BUILTIN_SIDEBAR:
    case UIELEM_BUILTIN_CHAT:
        return true;
    case UIELEM_BUILTIN_SPRITE:
        /* RevConfig frame art is decoration even when it carries an explicit
         * box for role anchoring. In particular, rs245_2lc's 172x156 mapback
         * is painted after the 146x151 minimap and covers it geometrically;
         * treating that plate as a target makes the visible map inert. Hooks
         * were checked above, so a deliberately scripted sprite remains a
         * real input target. */
        return true;
    case UIELEM_RS_LAYER:
        /*
         * A layer is *usually* structure and must not eat clicks — but "usually"
         * is not "always", and the cache says which. `stats:attack` is a
         * `type=0` layer with `clickmask=6` and `op1=*`/`op2=*`: the whole cell
         * is the button, and script 393 fills its op text in
         * (`if_setop(2, "View <skill> guide", $component0)`) while the graphics
         * and numbers stacked on top of it are ops-less children.
         *
         * Returning `true` unconditionally here made every such cell
         * unclickable: the children are decorative and correctly refuse the
         * hit, and the parent that owns the ops refused it too, so the click
         * resolved to no component at all and no menu was ever built.
         *
         * Deliberately NARROWER than `rs_node_is_decorative_passthrough`, which
         * the graphic/text/rect arms use: that predicate also makes a node
         * interactive for a non-zero `button_type` or `client_code`, and on a
         * *layer* those two catch structural slots that were never meant to be
         * click targets. Measured: reusing it verbatim made `toplevel:sidemodal`
         * (161:74, `clientcode=1354`, 190x261 over the whole sidebar) start
         * picking, so empty sidebar space answered with a Cancel-only menu
         * where it used to fall through. Real components mounted inside it
         * still won — the hit test takes the topmost — so nothing broke, but it
         * is a behaviour change with no reason behind it.
         *
         * A click mask or an actual op is the cache saying "this is a button".
         * That is the whole of what this arm needs, and it leaves every other
         * layer exactly as pass-through as it was.
         */
        if( UITree_CompClickMask(tree, component) != 0 )
            return false;
        return !UITree_MenuHasOpText(tree, component);
    case UIELEM_BUILTIN_CROSS:
        /* The click marker is decoration, same as the two arms below — it is
         * never a target. Gating this on GET_CROSS_ACTIVE (which is what
         * ComponentVisibleHost/ComponentShouldEmit legitimately ask, and which
         * still drives whether it draws) made the node interactive for the 400ms
         * the cross animates: its layout box is 16x16 at the canvas origin, so
         * the top-left corner of the viewport went dead for the rest of every
         * click's marker. */
        return true;
    case UIELEM_BUILTIN_INKWELL:
    case UIELEM_BUILTIN_MULTIWAY:
    case UIELEM_BUILTIN_REBOOT_TIMER:
        /*
         * The rest of the decoration this switch's own rule ("every decorative
         * overlay type needs an entry") had not caught yet.
         *
         * The touch marker is the cross's twin and cost the same way: 64x64,
         * parked at the canvas ORIGIN when idle and following the finger when
         * not, a late root sibling -- so with no entry here it fell to
         * `default: return false` and won every hit test it covered. On the
         * mobile gameframe the top-left corner is where the logout, chat and
         * keyboard stones live: a TAP on them resolved to the marker and ran
         * nothing, while a long press still worked, because the minimenu is
         * built from components that carry ops and never sees this node.
         *
         * The multiway icon and the reboot countdown are the same kind of
         * thing drawn over the viewport: never targets, and a node that eats a
         * world click there is a dead patch of ground. A hook attached to any
         * of the three still makes it interactive -- that test is above.
         */
        return true;
    case UIELEM_BUILTIN_MINIMENU:
    {
        assert(host);
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_MINIMENU_VISIBLE };
        return UITree_Host(host, &req) == 0;
    }
    case UIELEM_BUILTIN_DEBUG_OVERLAY:
        /* Pass-through here even though the overlay *is* clickable: its node is
         * an unsized late root sibling, so making it interactive would shadow
         * the whole interface (see the note below). The overlay owns its own
         * hit test instead — the app offers the event to ToriRSChrome_Mouse* first
         * and only falls through to the tree when that returns 0. That also
         * keeps the module free of any dependency on ui/ input. */
        return true;
    case UIELEM_BUILTIN_HOVERTEXT:
    case UIELEM_BUILTIN_ENTITY_OVERLAY:
        /* Purely decorative overlays (the "Walk here /..." line; health bars
         * and hitsplats); they must never eat world clicks.
         *
         * RevConfig normally places these as late siblings, and
         * UITree_HitTestInteractive lets a later root's hit win over earlier
         * ones — so a non-passthrough unsized overlay node here does not just
         * shadow the world, it shadows the entire interface. Every decorative
         * overlay type needs an entry in this switch. */
        return true;
    case UIELEM_RS_INV:
    case UIELEM_RS_INV_TEXT:
        return true;
    case UIELEM_RS_GRAPHIC:
    case UIELEM_RS_TEXT:
    case UIELEM_RS_RECT:
    case UIELEM_RS_MODEL:
    case UIELEM_RS_LINE:
        if( !rs_node_is_decorative_passthrough(tree, component) )
            return false;
        /* Cache clickmask/ops make continue prompts live; choice rows are
         * cc_created TEXT with neither. At rev 230 the server arms them via
         * IF_SETEVENTS on the parent container (sub range) — without consulting
         * that mask they stay decorative and every mouse click falls through. */
        if( host )
        {
            struct UITreeHostRequest req = {
                .kind = UITREE_HOST_GET_IF_EVENTS,
                .u.get_if_events.com_id = UITree_CompComponentId(tree, component),
            };
            if( UITree_Host(host, &req) != 0 )
                return false;
        }
        return true;
    default:
        return false;
    }
}

/*
 * Returns the topmost interactive hit in the subtree, or -1. When a node with
 * no_click_through geometrically contains the point, *out_blocks is set so the
 * caller discards anything rendered *under* this subtree (mirrors the reference's
 * collectWidgetsAtPoint noClickThrough slice — a modal panel eats click-through).
 *
 * `*out_blocks_world` answers a second, wider question the world gate asks:
 * does the interface stop input reaching the SCENE here, whether or not any
 * widget wanted the click itself. Two things set it, and they are the two the
 * reference has (xrsps `findBlockingWidgetInHits`, which is `isPointOverWidget`
 * — "should the UI consume this world click"):
 *
 *   - a `noClickThrough` layer covering the point. In the reference this is
 *     the cache field on type-0 records, decoded beside scrollWidth/Height, and
 *     `Cs1ScriptRunner:542` resets the whole minimenu to Cancel when one is
 *     under the pointer — i.e. it discards the world rows the scene pass added.
 *   - the clipped host rectangle of a modal sub-interface (IF_OPENSUB type 0).
 *     The reference applies this barrier at the host before walking the mounted
 *     group, so blank space outside a smaller/offset mounted root is modal too.
 *     Overlay/tab mounts remain transparent unless one of their own layers
 *     raises noClickThrough.
 *
 * It deliberately does NOT include "some widget here is interactive" — the
 * caller already tests that separately, and folding the two would make a
 * hovered chat line block the wheel.
 */
/*
 * TORIRS_HIT_TRACE, read once.
 *
 * It used to be a getenv() per node, and the hit walk runs over the whole tree
 * twice a frame (app_world_mouse_gate asks PointBlocksWorld and then
 * HitTestInteractive at the same point). getenv on Windows is a linear scan of
 * the environment block, so an off-by-default trace was costing a scan per
 * component per walk per frame -- 14.3% of non-raster work on an in-world
 * frame, all of it spent deciding not to print.
 */
static int
hit_trace_armed(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = ToriTelemetry_DebugEnv("TORIRS_HIT_TRACE") ? 1 : 0;
    return armed;
}

static int32_t
hit_test_interactive_recursive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int px,
    int py,
    int scroll_off_x,
    int scroll_off_y,
    struct UITreeScrollClip const* clip,
    struct UITreeScrollClip const* surface,
    int* out_blocks,
    int* out_blocks_world,
    int ancestors_present)
{
    assert(tree);
    if( out_blocks )
        *out_blocks = 0;
    if( out_blocks_world )
        *out_blocks_world = 0;
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return -1;

    UITree_WalkCountNodeVisit(tree);

    /* Some ancestor is not present for input, so neither is anything under it.
     * The caller carries that fact down (UITree_NodeNativeGate.children_input);
     * node_native_available used to rediscover it by re-walking the whole chain
     * from every node, which is what made this walk O(n x depth). */
    if( !ancestors_present )
        return -1;

    if( clip && clip->clip_w > 0 && clip->clip_h > 0 && !UITree_PointInClip(px, py, clip) )
        return -1;

    int component = node_index;

    /* Match emit: hidden subtrees are not interactive.
     *
     * screen_hidden included, and it is the one that was missing: the title
     * screen's four groups (menu / form / info / progress) are fully
     * overlapping siblings that app_title_sync_groups switches between with
     * exactly this flag, so while it went untested every one of them took
     * clicks at once and the LAST declared won. On the login form that is the
     * info screen's "Try again" plate, which covers the right half of Login
     * and the left half of Cancel -- both buttons visibly lit and dead over
     * the overlap. */
    if( UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) || UITree_CompScreenHidden(tree, component) ||
        (UITree_CompProjectionHidden(tree, component) || UITree_CompWidgetHidden(tree, component)) )
        return -1;

    /* Inactive sidebar tabs contribute nothing — gate FIRST, exactly like the
     * emit walk's early return (uitree_emit.c). Sidebar tabs are fully
     * overlapping siblings; if this ran only on recursion (below) an inactive
     * tab carrying no_click_through would still set *out_blocks and discard the
     * active tab's already-found hit. Return -1 with blocks left 0. */
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR && host )
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        if( UITree_Host(host, &req) != UITree_CompSidebar(tree, component)->tabno )
            return -1;
    }

    /* Availability for THIS node only: the ancestors' half arrived as
     * `ancestors_present` above. */
    struct UITreeNativeGate const gate = UITree_NodeNativeGate(tree, component, -1, host);
    if( !gate.self_input ) return -1;
    int bx = 0;
    int by = 0;
    int bw = 0;
    int bh = 0;
    UITree_LayoutGetBounds(tree, component, &bx, &by, &bw, &bh);

    /* A drag in progress moves the widget (and its whole subtree) on screen but
     * leaves position.abs_* untouched (emit applies the same translation). Fold
     * the drag delta into the scroll offset — PointInScrolledBounds tests against
     * bx - scroll_off, so subtracting the delta shifts the hitbox to match what
     * is drawn. This keeps a dragged item's hitbox under the cursor. */
    if( UITree_CompDragActive(tree, component) )
    {
        scroll_off_x -= UITree_CompDragVisualX(tree, component) - (bx - scroll_off_x);
        scroll_off_y -= UITree_CompDragVisualY(tree, component) - (by - scroll_off_y);
    }

    bool const point_in_self =
        UITree_PointInScrolledBounds(px, py, bx, by, bw, bh, scroll_off_x, scroll_off_y);

    /*
     * Every node, and through TORIRS_REPORT.
     *
     * It used to print only `component_id > 0` and through TORIRS_LOG, which
     * left it blind in both directions at once: a builtin (a login field, a
     * login button, the minimap) carries no component id, and TORIRS_LOG is
     * compiled out of the optimized build people actually run. So the trace
     * that exists to answer "why did my click do nothing" could not see the
     * nodes whose clicks are hardest to reason about. It is gated by its own
     * environment variable, which is what TORIRS_REPORT is for.
     */
    if( hit_trace_armed() )
        TORIRS_REPORT("hit: idx=%d com=%d type=%d box=%d,%d %dx%d in_self=%d passthru=%d vis=%d\n",
            node_index,
            UITree_CompComponentId(tree, component),
            (int)UITree_CompType(tree, component),
            bx, by, bw, bh,
            (int)point_in_self,
            (int)UITree_ComponentIsPassThrough(tree, component, host),
            (int)gate.hit_visible);

    int32_t hit = -1;
    if( point_in_self &&
        !UITree_ComponentIsPassThrough(tree, component, host) &&
        gate.hit_visible )
        hit = node_index;

    /* A no_click_through node covering the point blocks click-through to nodes
     * rendered underneath it (even if the node itself is a passthrough container). */
    int blocks = (point_in_self && UITree_CompNoClickThrough(tree, component)) ? 1 : 0;
    int blocks_world = blocks;

    int child_scroll_x = scroll_off_x;
    int child_scroll_y = scroll_off_y;
    struct UITreeScrollClip child_clip = clip ? *clip : (struct UITreeScrollClip){ 0 };
    struct UITreeScrollClip child_surface = surface ? *surface : (struct UITreeScrollClip){ 0 };

    /* Same shared clip rule as the emit walk (UITree_LayerChildClip), so hitboxes
     * match drawn pixels: own bounds ∩ the clip it was drawn under (OldSchool)
     * or ∩ the enclosing surface (2004). Screen coords — scroll_off_x/y already
     * folds in any drag delta, matching emit's drag-shifted clip. */
    {
        struct UITreeScrollClip cc, cs;
        /* Collapsed clipping layer: nothing under it is drawn, so nothing under
         * it can be hit either (same rule as emit_walk_node). Sentinel is -1,
         * matching every other "no hit here" exit in this function — this one
         * used to return 0, a valid node index, which a parent's `child_hit >=
         * 0` check reads as a real hit on node 0 and lets it clobber an
         * already-found sibling's hit (uitree_input.c below, `child_hit >= 0`).
         * A collapsed sibling next to a real interactive target (e.g. the
         * stat-orbs panel next to the minimap in the rev-230 gameframe) made
         * every click on the target resolve to node 0 instead. */
        if( UITree_LayerCullsChildren(tree, component, bw, bh) )
            return -1;
        enum UITreeChildClip const rule = UITree_LayerChildClip(
            tree, component, clip, surface, bx - scroll_off_x, by - scroll_off_y, bw, bh, &cc, &cs);
        if( rule == UITREE_CHILD_CLIP_EMPTY )
            return -1;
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

    /* The physical tree reparents mounted interface roots under their host, but
     * the reference still traverses them as a separate, final pass. Ordinary
     * children inherit the host's local scroll; mounted roots deliberately do
     * not (ancestor scroll is already present in scroll_off_x/y).
     *
     * A type-0 InterfaceParent raises its barrier at this boundary, against the
     * host's clipped rectangle. That discards the host/ordinary-child hit just
     * as class415 clears earlier mouse/menu work, while allowing the mounted
     * subtree walked next to become the target. */
    int const mount_rec = UITree_InterfaceParentFind(tree, UITree_CompComponentId(tree, component));
    int const has_mounts = mount_rec >= 0;
    int const mount_type = has_mounts ? tree->interface_parents[mount_rec].type : -1;
    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, node_index, &vis_count); }
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        if( mount_sweep == 1 && mount_type == 0 && point_in_self )
        {
            hit = -1;
            blocks = 1;
            blocks_world = 1;
        }

        for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, node_index); vi++ )
        {
            int32_t const child = UITree_CompVisibleChildren(tree, node_index)[vi];
            int const is_mount =
                has_mounts &&
                UITree_ChildMountType(
                    tree, UITree_CompComponentId(tree, component), child) >= 0;
            int child_blocks = 0;
            int child_blocks_world = 0;
            int32_t child_hit;

            if( is_mount != mount_sweep )
                continue;
            child_hit = hit_test_interactive_recursive(
                tree,
                host,
                child,
                px,
                py,
                is_mount ? scroll_off_x : child_scroll_x,
                is_mount ? scroll_off_y : child_scroll_y,
                &child_clip,
                &child_surface,
                &child_blocks,
                &child_blocks_world,
                gate.children_input);
            /* Later siblings render on top. A blocking child also discards this
             * node's own hit and earlier siblings. */
            if( child_blocks )
            {
                hit = child_hit;
                blocks = 1;
            }
            else if( child_hit >= 0 )
                hit = child_hit;
            /* World blocking only accumulates: a sibling drawn later cannot
             * un-block what an earlier one covered, because both remain drawn. */
            if( child_blocks_world )
                blocks_world = 1;
        }
    }

    if( out_blocks )
        *out_blocks = blocks;
    if( out_blocks_world )
        *out_blocks_world = blocks_world;
    return hit;
}

int32_t
UITree_HitTestRecursive(
    struct UITree const* tree,
    int32_t node_index,
    int px,
    int py)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return -1;

    int component = node_index;

    /* Match emit: hidden subtrees are not interactive. */
    if( UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) || UITree_CompScreenHidden(tree, component) ||
        (UITree_CompProjectionHidden(tree, component) || UITree_CompWidgetHidden(tree, component)) )
        return -1;

    int32_t hit = -1;
    /* Layers are containers only — do not claim the hit themselves. Empty overlay
     * layers otherwise steal clicks from hooked widgets underneath. */
    if( UITree_CompType(tree, component) != UIELEM_RS_LAYER &&
        UITree_PointInComponent(tree, component, px, py) )
        hit = node_index;

    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, node_index, &vis_count); }
    for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, node_index); vi++ )
    {
        int32_t const child = UITree_CompVisibleChildren(tree, node_index)[vi];
        int32_t child_hit = UITree_HitTestRecursive(tree, child, px, py);
        if( child_hit >= 0 )
            hit = child_hit;
    }

    return hit;
}

int32_t
UITree_HitTest(
    struct UITree const* tree,
    int px,
    int py)
{
    assert(tree);
    if( UITree_FrameHasDepth(tree) ) return frame_ordered_hit(tree, NULL, px, py, 1);
    if( tree->root_index < 0 )
        return -1;

    int32_t hit = -1;
    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        int32_t root_hit;
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        root_hit = UITree_HitTestRecursive(tree, root, px, py);
        if( root_hit >= 0 )
            hit = root_hit;
    }

    return hit;
}

struct FrameInputEvent
{
    int32_t node_plus_one;
    unsigned char menu, interactive, geometric, barrier, world;
};

struct collect_nodes_ctx
{
    int32_t* out;
    struct FrameInputEvent* events;
    int max;
    int count;
    /** Entries below this index were drawn under a blocking panel/mount. */
    int barrier;
};

/* Same traversal rules as hit_test_interactive_recursive, but appends every
 * menu-relevant containing node in RENDER order (under -> top); the caller
 * slices at the barrier and reverses for top-most-first. */
static void
collect_nodes_recursive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int px,
    int py,
    int scroll_off_x,
    int scroll_off_y,
    struct UITreeScrollClip const* clip,
    struct UITreeScrollClip const* surface,
    struct collect_nodes_ctx* ctx,
    int ancestors_present)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return;

    UITree_WalkCountNodeVisit(tree);

    /* See hit_test_interactive_recursive: an ancestor that is not present for
     * input hides everything below it, and the caller already knows. */
    if( !ancestors_present )
        return;

    bool const clipped = clip && clip->clip_w > 0 && clip->clip_h > 0 && !UITree_PointInClip(px, py, clip);
    if( clipped && !ctx->events ) return;

    int component = node_index;

    if( UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) || UITree_CompScreenHidden(tree, component) ||
        (UITree_CompProjectionHidden(tree, component) || UITree_CompWidgetHidden(tree, component)) ) return;
    /* Availability for THIS node only, evaluated ONCE. It used to be two
     * UITree_NodeNativeInputPresent calls straddling the sidebar gate below,
     * each re-walking the ancestor chain and issuing a host request per
     * ancestor, so the collection cost O(n x depth x 2). */
    struct UITreeNativeGate const gate = UITree_NodeNativeGate(tree, component, -1, host);
    if( !gate.self_input ) return;

    /* Inactive sidebar tabs contribute nothing — gate FIRST (like the emit
     * walk), before the no_click_through barrier below. Otherwise an inactive
     * but overlapping tab carrying no_click_through raises ctx->barrier and
     * discards the active tab's already-collected inventory/menu entries. */
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR && host )
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        if( UITree_Host(host, &req) != UITree_CompSidebar(tree, component)->tabno )
            return;
    }

    /* No second availability test here: the sidebar gate cannot change what the
     * one above answered for this (component, host) pair. */
    int bx = 0;
    int by = 0;
    int bw = 0;
    int bh = 0;
    UITree_LayoutGetBounds(tree, component, &bx, &by, &bw, &bh);

    if( UITree_CompDragActive(tree, component) )
    {
        scroll_off_x -= UITree_CompDragVisualX(tree, component) - (bx - scroll_off_x);
        scroll_off_y -= UITree_CompDragVisualY(tree, component) - (by - scroll_off_y);
    }

    bool const point_in_self =
        !clipped && UITree_PointInScrolledBounds(px, py, bx, by, bw, bh, scroll_off_x, scroll_off_y);

    /* A blocking panel discards everything rendered under it — including
     * entries already collected — but keeps itself and its subtree. */
    if( !ctx->events && point_in_self &&
        UITree_CompNoClickThrough(tree, component) && ctx->count > ctx->barrier )
        ctx->barrier = ctx->count;

    /* An RS_INV grid's clickable area is the union of its slot rects, not its
     * (cols x rows)-pixel layout bounds — collect it when a slot is hit even if
     * the click misses the tiny node box. */
    bool const inv_slot_hit =
        !clipped && collect_inv_grid_slot_hit(tree, component, bx, by, px, py, scroll_off_x, scroll_off_y);

    /* UITree_ComponentIsPassThrough issues a host request for every ordinary
     * graphic/text/rect (GET_IF_EVENTS), and this node asks it twice — once for
     * `interactive`, once for `menu`. Memoised, not hoisted: the lazy form keeps
     * the old short-circuit exactly, which matters because the MINIMENU arm of
     * that function asserts a host is present. */
    int passthrough = -1;
#define COLLECT_PASSTHROUGH()                                                                      \
    (passthrough >= 0 ? passthrough                                                                \
                      : (passthrough = UITree_ComponentIsPassThrough(tree, component, host) ? 1 : 0))

    struct FrameInputEvent event = { .node_plus_one = node_index + 1 };
    event.barrier = point_in_self && UITree_CompNoClickThrough(tree, component);
    event.world = node_index == tree->world_index && point_in_self;
    event.geometric = point_in_self && UITree_CompType(tree, component) != UIELEM_RS_LAYER;
    event.interactive = point_in_self &&
                        !COLLECT_PASSTHROUGH() &&
                        gate.hit_visible;
    if( (point_in_self || inv_slot_hit) && gate.hit_visible )
    {
        bool const inv_grid =
            UITree_CompType(tree, component) == UIELEM_RS_INV || UITree_CompType(tree, component) == UIELEM_RS_INV_TEXT;
        /* Op-bearing containers (e.g. an IF3 layer with cache ops but no CS2
         * hook yet) are menu targets even though the click path treats them as
         * pass-through (reference collects any widget with option strings).
         * Chat panels carry social-op templates in their chat config. */
        bool const has_ops = UITree_MenuHasOpText(tree, component) ||
                             UITree_CompType(tree, component) == UIELEM_BUILTIN_CHAT;
        /* A script-created cell holding an obj is a menu target on the strength
         * of the obj alone. It carries no ops and no hook of its own — the
         * rev-230 worn tab puts "Remove" on the slot LAYER, not on the item
         * child — so every other test here calls it pass-through chrome and
         * drops it, and the equipment slots become unclickable. */
        bool const has_obj = UITree_CompItemId(tree, component) >= 0; /* obj 0 is an item */
        event.menu = inv_grid || has_ops || has_obj || !COLLECT_PASSTHROUGH();
        if( event.menu && !ctx->events && ctx->count < ctx->max )
            ctx->out[ctx->count++] = node_index;
    }
#undef COLLECT_PASSTHROUGH

    /* An event with every flag clear is inert to each scan that reads the
     * list (frame_ordered_hit, UITree_PointQuery, UITree_PointBlocksWorld,
     * UITree_CollectNodesAt), and leaving it out is exact for the reorder as
     * well -- see the same rule in find_hovered_recursive. */
    if( ctx->events && ctx->count < ctx->max &&
        (event.menu || event.interactive || event.geometric || event.barrier || event.world) )
        ctx->events[ctx->count++] = event;

    int child_scroll_x = scroll_off_x;
    int child_scroll_y = scroll_off_y;
    struct UITreeScrollClip child_clip = clip ? *clip : (struct UITreeScrollClip){ 0 };
    struct UITreeScrollClip child_surface = surface ? *surface : (struct UITreeScrollClip){ 0 };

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

    /* Keep menu traversal in the same mount-last order and coordinate space as
     * rendering. At the type-0 boundary, slice away the host and everything
     * below/inside its ordinary subtree; mounted entries appended afterwards
     * remain eligible. */
    int const mount_rec = UITree_InterfaceParentFind(tree, UITree_CompComponentId(tree, component));
    int const has_mounts = mount_rec >= 0;
    int const mount_type = has_mounts ? tree->interface_parents[mount_rec].type : -1;
    /* Children through the reachable-children sidecar: the hidden ones are
     * never entered. Re-read per step; a host callback can append. */
    { int32_t vis_count; (void)UITree_VisibleChildren(tree, node_index, &vis_count); }
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        if( mount_sweep == 1 && mount_type == 0 && point_in_self )
        {
            if( ctx->events && ctx->count < ctx->max )
                ctx->events[ctx->count++] = (struct FrameInputEvent){ .node_plus_one = node_index + 1, .barrier = 1 };
            else ctx->barrier = ctx->count;
        }

        for( int32_t vi = 0; vi < UITree_CompVisibleChildCount(tree, node_index); vi++ )
        {
            int32_t const child = UITree_CompVisibleChildren(tree, node_index)[vi];
            int const is_mount =
                has_mounts &&
                UITree_ChildMountType(
                    tree, UITree_CompComponentId(tree, component), child) >= 0;
            if( is_mount != mount_sweep )
                continue;
            collect_nodes_recursive(
                tree,
                host,
                child,
                px,
                py,
                is_mount ? scroll_off_x : child_scroll_x,
                is_mount ? scroll_off_y : child_scroll_y,
                &child_clip,
                &child_surface,
                ctx,
                gate.children_input);
        }
    }
}

/*
 * The ordered event collection every depth-path entry point shares.
 *
 * The buffer is the tree's own walk scratch, borrowed for the length of the
 * walk and handed back by frame_input_events_done — NOT malloc'd and freed per
 * call, which is what six of these a frame used to cost (1,037,160 bytes a
 * frame on rev239 root 548). Its contents are undefined on entry; every entry
 * up to ctx.count is fully assigned before anything reads it.
 */
static struct FrameInputEvent*
frame_input_events(struct UITree const* tree, struct UITreeHost const* host,
                   int px, int py, int* count)
{
    struct collect_nodes_ctx ctx = { .max = (int)tree->component_count * 2 + 1 };
    ctx.events = UITree_WalkScratchAcquire(
        tree, UITREE_WALK_SCRATCH_INPUT, (size_t)ctx.max * sizeof(*ctx.events));
    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
        if( UITree_RootIsDisplayable(tree, root) )
            collect_nodes_recursive(
                tree, host, root, px, py, 0, 0, NULL, NULL, &ctx,
                /* A root's chain is normally empty, so this costs nothing; it is
                 * here because "root" means "walk start", not "parentless". */
                UITree_NodeNativeChainPresent(
                    tree, host, UITree_CompParent(tree, root), -1, true));
    *count = UITree_FrameReorder(tree, host, ctx.events, ctx.count, sizeof(*ctx.events),
                                offsetof(struct FrameInputEvent, node_plus_one));
    return ctx.events;
}

static void
frame_input_events_done(struct UITree const* tree)
{
    UITree_WalkScratchRelease(tree, UITREE_WALK_SCRATCH_INPUT);
}

static int32_t
frame_ordered_hit(struct UITree const* tree, struct UITreeHost const* host,
                  int px, int py, int geometric)
{
    int count;
    int32_t hit = -1;
    struct FrameInputEvent* events = frame_input_events(tree, host, px, py, &count);
    for( int i = 0; i < count; i++ )
    {
        if( events[i].barrier || events[i].world ) hit = -1;
        if( geometric ? events[i].geometric : events[i].interactive ) hit = events[i].node_plus_one - 1;
    }
    frame_input_events_done(tree);
    return hit;
}

int
UITree_CollectNodesAt(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int32_t* out_nodes,
    int max_nodes)
{
    struct collect_nodes_ctx ctx = { .out = out_nodes, .max = max_nodes };

    assert(tree);
    assert(out_nodes);

    if( UITree_FrameHasDepth(tree) )
    {
        int count, barrier = 0, kept = 0;
        struct FrameInputEvent* events = frame_input_events(tree, host, px, py, &count);
        for( int i = 0; i < count; i++ )
            if( events[i].barrier || events[i].world ) barrier = i;
        for( int i = count - 1; i >= barrier && kept < max_nodes; i-- )
            if( events[i].menu ) out_nodes[kept++] = events[i].node_plus_one - 1;
        frame_input_events_done(tree);
        return kept;
    }

    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        collect_nodes_recursive(
            tree, host, root, px, py, 0, 0, NULL, NULL, &ctx,
            UITree_NodeNativeChainPresent(tree, host, UITree_CompParent(tree, root), -1, true));
    }

    /* Slice below the top-most blocking panel, then reverse to top-most-first. */
    {
        int kept = ctx.count - ctx.barrier;
        for( int i = 0; i < kept / 2; i++ )
        {
            int32_t tmp = out_nodes[ctx.barrier + i];
            out_nodes[ctx.barrier + i] = out_nodes[ctx.count - 1 - i];
            out_nodes[ctx.count - 1 - i] = tmp;
        }
        if( ctx.barrier > 0 && kept > 0 )
            memmove(out_nodes, out_nodes + ctx.barrier, (size_t)kept * sizeof(out_nodes[0]));
        return kept;
    }
}

int32_t
UITree_HitTestInteractive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py)
{
    assert(tree);
    if( UITree_FrameHasDepth(tree) ) return frame_ordered_hit(tree, host, px, py, 0);
    if( tree->root_index < 0 )
        return -1;

    int32_t hit = -1;
    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        int root_blocks = 0;
        int32_t root_hit;
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        root_hit = hit_test_interactive_recursive(
            tree, host, root, px, py, 0, 0, NULL, NULL, &root_blocks, NULL,
            UITree_NodeNativeChainPresent(tree, host, UITree_CompParent(tree, root), -1, true));
        /* Later roots render on top. A no_click_through root captures the point
         * and discards hits from roots underneath (even if it has no hit itself). */
        if( root_blocks )
            hit = root_hit;
        else if( root_hit >= 0 )
            hit = root_hit;
    }

    return hit;
}

int
UITree_PointBlocksWorld(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py)
{
    assert(tree);
    if( tree->root_index < 0 )
        return 0;

    if( UITree_FrameHasDepth(tree) )
    {
        int count, blocked = 0;
        struct FrameInputEvent* events = frame_input_events(tree, host, px, py, &count);
        for( int i = 0; i < count; i++ )
        {
            if( events[i].world ) blocked = 0;
            else if( events[i].barrier ) blocked = 1;
        }
        frame_input_events_done(tree);
        return blocked;
    }

    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        int root_blocks = 0;
        int root_blocks_world = 0;
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        (void)hit_test_interactive_recursive(
            tree, host, root, px, py, 0, 0, NULL, NULL, &root_blocks, &root_blocks_world,
            UITree_NodeNativeChainPresent(tree, host, UITree_CompParent(tree, root), -1, true));
        if( root_blocks_world )
            return 1;
    }

    return 0;
}

void
UITree_PointQuery(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int* out_blocks_world,
    int32_t* out_interactive_hit)
{
    assert(tree);
    assert(out_blocks_world);
    assert(out_interactive_hit);

    *out_blocks_world = 0;
    *out_interactive_hit = -1;

    if( UITree_FrameHasDepth(tree) )
    {
        int count;
        int blocked = 0;
        int32_t hit = -1;
        struct FrameInputEvent* events = frame_input_events(tree, host, px, py, &count);
        /* Byte for byte the two loops UITree_PointBlocksWorld and
         * UITree_HitTestInteractive each ran over their own copy of this list. */
        for( int i = 0; i < count; i++ )
        {
            if( events[i].barrier || events[i].world ) hit = -1;
            if( events[i].interactive ) hit = events[i].node_plus_one - 1;
            if( events[i].world ) blocked = 0;
            else if( events[i].barrier ) blocked = 1;
        }
        frame_input_events_done(tree);
        *out_blocks_world = blocked;
        *out_interactive_hit = hit;
        return;
    }

    if( tree->root_index < 0 )
        return;

    for( int32_t root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        int root_blocks = 0;
        int root_blocks_world = 0;
        int32_t root_hit;
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        root_hit = hit_test_interactive_recursive(
            tree, host, root, px, py, 0, 0, NULL, NULL, &root_blocks, &root_blocks_world,
            UITree_NodeNativeChainPresent(tree, host, UITree_CompParent(tree, root), -1, true));
        /* Later roots render on top; a no_click_through root captures the point
         * and discards hits from roots underneath. */
        if( root_blocks )
            *out_interactive_hit = root_hit;
        else if( root_hit >= 0 )
            *out_interactive_hit = root_hit;
        /* PointBlocksWorld returned on the first blocking root. Blocking only
         * ever accumulates, so finishing the loop gives the same answer. */
        if( root_blocks_world )
            *out_blocks_world = 1;
    }
}

static int
input_gesture_target_display_hidden(
    struct UIInputState const* state,
    struct UITree const* tree)
{
    assert(state);
    assert(tree);

    if( state->pressed >= 0 )
    {
        if( (uint32_t)state->pressed >= tree->component_count ||
            UITree_CompFreed(tree, state->pressed) || state->pressed_incarnation == 0 ||
            UITree_CompIncarnation(tree, state->pressed) != state->pressed_incarnation )
            return 1;
        if( UITree_NodeOrAncestorDisplayHidden(tree, state->pressed) )
            return 1;
    }
    /* UIInputState predates an explicit initializer, so callers which only
     * initialize hovered/pressed leave this scalar at C's zero default. A
     * source index has ownership only while a deferred or active drag says it
     * does; index 0 by itself is not a latent gesture. */
    if( state->drag_source_idx < 0 ||
        (!state->deferred_click && !state->drag_active) )
        return 0;
    if( (uint32_t)state->drag_source_idx >= tree->component_count )
        return 1;
    if( UITree_CompFreed(tree, state->drag_source_idx) ||
        state->drag_source_incarnation == 0 ||
        UITree_CompIncarnation(tree, state->drag_source_idx) !=
            state->drag_source_incarnation ||
        UITree_CompComponentId(tree, state->drag_source_idx) != state->drag_source_id )
        return 1;
    return UITree_NodeOrAncestorDisplayHidden(tree, state->drag_source_idx);
}

static void
input_cancel_gesture(
    struct UIInputState* state,
    struct UITree* tree)
{
    assert(state);
    assert(tree);

    /* Only mutate render state when the saved incarnation still names this
     * component; a reclaimed index belongs to its new node. */
    if( state->drag_source_idx >= 0 &&
        (uint32_t)state->drag_source_idx < tree->component_count &&
        !UITree_CompFreed(tree, state->drag_source_idx) &&
        state->drag_source_incarnation != 0 &&
        UITree_CompIncarnation(tree, state->drag_source_idx) ==
            state->drag_source_incarnation &&
        UITree_CompComponentId(tree, state->drag_source_idx) == state->drag_source_id )
    {
        UITree_SetComponentDragActive(tree, state->drag_source_idx, 0);
        UITree_CompSetDragVisualTrans(tree, state->drag_source_idx, -1);
    }
    state->pressed = -1;
    state->pressed_incarnation = 0;
    state->drag_active = 0;
    state->drag_source_idx = -1;
    state->drag_source_incarnation = 0;
    state->drag_source_id = -1;
    state->drag_target_id = -1;
    state->drag_target_idx = -1;
    state->drag_target_incarnation = 0;
    state->deferred_click = 0;
    state->release_click_suppressed = 0;
    state->drag_duration = 0;
    state->thresholds_set = 0;
    state->cancelled_press = 1;
}

int
UITree_InputCancelDisplayHidden(
    struct UIInputState* state,
    struct UITree* tree)
{
    assert(state);
    assert(tree);
    if( !input_gesture_target_display_hidden(state, tree) )
        return 0;
    input_cancel_gesture(state, tree);
    return 1;
}

/* The dragged component goes where the pointer has it, no further than its drag
 * parent. Returns 1 if it moved. */
static int
input_place_dragged(
    struct UIInputState const* state,
    struct UITree* tree,
    int src,
    int mouse_x,
    int mouse_y)
{
    int changed;
    int target_x;
    int target_y;

    assert(state);
    assert(tree);
    target_x = mouse_x - state->drag_pickup_x;
    target_y = mouse_y - state->drag_pickup_y;

    /* Clamp only with explicit drag parent (flag depth or drag_render_area). */
    {
        int depth = UITree_ClickMaskDragDepth(UITree_CompClickMask(tree, src));
        int32_t clamp_idx = -1;
        if( UITree_CompDragRenderAreaUid(tree, src) >= 0 )
        {
            int32_t area = UITree_ResolveDragRenderArea(tree, src);
            if( area >= 0 )
                clamp_idx = area;
        }
        else if( depth > 0 )
        {
            int d;
            clamp_idx = UITree_CompParent(tree, src);
            for( d = 1; d < depth && clamp_idx >= 0; d++ )
                clamp_idx = UITree_CompParent(tree, clamp_idx);
        }
        if( clamp_idx >= 0 && (uint32_t)clamp_idx < tree->component_count )
        {
            int cx, cy, cw, ch;
            int sw = 0, sh = 0;
            int coffx = 0, coffy = 0;
            UITree_LayoutGetBounds(tree, clamp_idx, &cx, &cy, &cw, &ch);
            UITree_LayoutGetBounds(tree, src, NULL, NULL, &sw, &sh);
            /* Clamp rect in screen space: the render area itself may sit
             * inside a scrolled layer. */
            UITree_AccumScrollOffset(tree, clamp_idx, &coffx, &coffy);
            cx -= coffx;
            cy -= coffy;
            /* Keep the whole widget inside the area (reference: targetAbs +
             * widget size <= parentAbs + parent size) — a full-width dragger
             * then cannot wiggle horizontally at all. */
            if( cw > 0 && target_x + sw > cx + cw )
                target_x = cx + cw - sw;
            if( ch > 0 && target_y + sh > cy + ch )
                target_y = cy + ch - sh;
            if( target_x < cx )
                target_x = cx;
            if( target_y < cy )
                target_y = cy;
        }
    }

    changed = UITree_CompDragVisualX(tree, src) != target_x ||
              UITree_CompDragVisualY(tree, src) != target_y;
    UITree_CompSetDragVisualX(tree, src, target_x);
    UITree_CompSetDragVisualY(tree, src, target_y);
    return changed;
}

struct UIInputResult
UITree_InputUpdate(
    struct UIInputState* state,
    struct UITree* tree,
    struct UITreeHost const* host,
    struct UIInputEvent event)
{
    struct UIInputResult result;
    int32_t const prev_hovered = state ? state->hovered : -1;

    memset(&result, 0, sizeof(result));
    result.hovered = state ? state->hovered : -1;
    result.prev_hovered = prev_hovered;
    result.clicked = -1;
    result.drag_source_idx = -1;
    result.drag_source_incarnation = 0;
    result.drag_source_id = -1;
    result.drag_target_id = -1;
    result.drag_target_idx = -1;
    result.drag_target_incarnation = 0;
    result.released_source_idx = -1;
    result.released_source_incarnation = 0;
    result.released_source_id = -1;

    assert(state);
    assert(tree);

    /* A frame replacement can become active between input frames. Treat its
     * native subtree exactly like CSS display:none: retire any pointer
     * ownership before hold/repeat/drag/release code gets another chance to
     * dispatch into it. Keep a small latch until mouse-up so the same physical
     * press cannot be retargeted to the plugin or world underneath. */
    (void)UITree_InputCancelDisplayHidden(state, tree);

    switch( event.kind )
    {
    case UI_INPUT_MOVE:
        state->hovered = UITree_HitTestInteractive(tree, host, event.x, event.y);
        break;

    case UI_INPUT_DOWN:
        /* A new physical press cannot belong to an older cancelled gesture
         * whose release was lost to focus loss. */
        state->cancelled_press = 0;
        state->hovered = UITree_HitTestInteractive(tree, host, event.x, event.y);
        state->pressed = state->hovered;
        state->pressed_incarnation =
            state->pressed >= 0 && (uint32_t)state->pressed < tree->component_count
                ? UITree_CompIncarnation(tree, state->pressed)
                : 0;
        state->drag_active = 0;
        state->drag_source_idx = -1;
        state->drag_source_incarnation = 0;
        state->drag_source_id = -1;
        state->drag_target_id = -1;
        state->drag_target_idx = -1;
        state->drag_target_incarnation = 0;
        state->deferred_click = 0;
        state->release_click_suppressed = 0;
        state->drag_duration = 0;
        state->drag_click_x = event.x;
        state->drag_click_y = event.y;
        state->thresholds_set = 0;
        if( state->pressed >= 0 && (uint32_t)state->pressed < tree->component_count )
        {
            int c = state->pressed;
            int bx = 0, by = 0, bw = 0, bh = 0;
            int offx = 0, offy = 0;
            UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
            /* Pickup offset is against the DRAWN position: ancestor scroll
             * offsets shift the widget on screen while abs_* stays in content
             * space. Without this, grabbing a widget inside a scrolled layer
             * makes it jump by the scroll amount (reference records
             * _dragPickupOffset against screen coords, OsrsClient ~7407). */
            UITree_AccumScrollOffset(tree, state->pressed, &offx, &offy);
            state->drag_pickup_x = event.x - (bx - offx);
            state->drag_pickup_y = event.y - (by - offy);
            if( !tree->anti_drag && UITree_ComponentIsDraggable(tree, c) )
            {
                /* Defer click until mouseup if drag never starts. */
                state->deferred_click = 1;
                state->drag_source_idx = state->pressed;
                state->drag_source_incarnation = UITree_CompIncarnation(tree, c);
                state->drag_source_id = UITree_CompComponentId(tree, c);
            }
            else
            {
                /* Non-draggable with on_click/on_op: fire on press (Jagex
                 * Client loopLayer field1871 / xrsps widgetClickInput).
                 * Scrollbar tracks call cc_dragpickup from onclick — that must
                 * run while the button is still held. Hold-only chrome (arrow
                 * on_hold) must not get a synthetic click here. */
                uint64_t const hooks = UITree_HookMask(tree, c);
                if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK)) || (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_OP)) )
                {
                    result.clicked = state->pressed;
                    result.press_click = 1;
                    state->release_click_suppressed = 1;
                }
            }
        }
        break;

    case UI_INPUT_UP:
    {
        int const cancelled_press = state->cancelled_press;
        int32_t const up_hit = UITree_HitTestInteractive(tree, host, event.x, event.y);
        state->hovered = up_hit;
        result.released_source_idx = state->pressed;
        result.released_source_incarnation = state->pressed_incarnation;
        if( state->pressed >= 0 && (uint32_t)state->pressed < tree->component_count )
            result.released_source_id = UITree_CompComponentId(tree, state->pressed);
        if( state->drag_active )
        {
            result.drag_ended = 1;
            result.drag_source_idx = state->drag_source_idx;
            result.drag_source_incarnation = state->drag_source_incarnation;
            result.drag_source_id = state->drag_source_id;
            result.drag_target_id = state->drag_target_id;
            result.drag_target_idx = state->drag_target_idx;
            result.drag_target_incarnation = state->drag_target_incarnation;
            if( state->drag_source_idx >= 0 &&
                (uint32_t)state->drag_source_idx < tree->component_count )
            {
                /* The complete hook is told where it was let go, which may be
                 * further than the last tick of the drag saw it. */
                (void)input_place_dragged(state, tree, state->drag_source_idx, event.x, event.y);
                UITree_SetComponentDragActive(tree, state->drag_source_idx, 0);
                UITree_CompSetDragVisualTrans(tree, state->drag_source_idx, -1);
            }
            /* Cancel deferred click. */
            state->deferred_click = 0;
        }
        else if( state->deferred_click && state->pressed >= 0 && state->pressed == up_hit )
        {
            result.clicked = up_hit;
            result.deferred_click_fired = 1;
        }
        else if(
            !state->deferred_click && !state->release_click_suppressed && state->pressed >= 0 &&
            state->pressed == up_hit )
        {
            result.clicked = up_hit;
        }
        state->pressed = -1;
        state->pressed_incarnation = 0;
        state->deferred_click = 0;
        state->release_click_suppressed = 0;
        state->drag_active = 0;
        state->drag_duration = 0;
        /* End of gesture: drop the source so a stale idx cannot resume drag. */
        state->drag_source_idx = -1;
        state->drag_source_incarnation = 0;
        state->drag_source_id = -1;
        state->drag_target_id = -1;
        state->drag_target_idx = -1;
        state->drag_target_incarnation = 0;
        state->cancelled_press = 0;
        result.cancelled_press = cancelled_press;
        break;
    }
    }

    if( event.kind != UI_INPUT_UP )
        result.cancelled_press = state->cancelled_press;

    result.hovered = state->hovered;
    result.prev_hovered = prev_hovered;
    result.hover_changed = state->hovered != prev_hovered;
    return result;
}

int
UITree_InputDragTick(
    struct UIInputState* state,
    struct UITree* tree,
    struct UITreeHost const* host,
    int mouse_x,
    int mouse_y,
    int left_held)
{
    int src;
    int changed = 0;
    int dist;
    int zone;
    int threshold;

    assert(state);
    assert(tree);
    (void)host;

    /* Direct callers may tick a drag without first delivering a MOVE event.
     * Apply the same display:none cancellation invariant here as InputUpdate. */
    if( UITree_InputCancelDisplayHidden(state, tree) )
        return 1;

    if( !left_held || state->drag_source_idx < 0 ||
        (uint32_t)state->drag_source_idx >= tree->component_count )
    {
        return 0;
    }

    src = state->drag_source_idx;
    if( tree->anti_drag && !state->drag_active )
        return 0;

    zone = UITree_CompDragDeadZone(tree, src);
    threshold = UITree_CompDragDeadTime(tree, src);
    state->drag_duration++;

    {
        int dx = mouse_x - state->drag_click_x;
        int dy = mouse_y - state->drag_click_y;
        if( dx < 0 )
            dx = -dx;
        if( dy < 0 )
            dy = -dy;
        dist = dx > dy ? dx : dy;
    }

    if( !state->drag_active )
    {
        if( state->drag_duration > threshold && dist > zone )
        {
            state->drag_active = 1;
            UITree_SetComponentDragActive(tree, state->drag_source_idx, 1);
            UITree_CompSetDragVisualTrans(tree, src, (UITree_CompDragBehavior(tree, src) == 1) ? -1 : 128);
            changed = 1;
        }
        else
            return 0;
    }

    changed |= input_place_dragged(state, tree, src, mouse_x, mouse_y);

    /* With the host: a component the server armed as a drag target
     * (IF_SETEVENTS bit 20) is a drop target as the reference names one --
     * the Portal Nexus slots' scroll layer, which its drop script requires. */
    state->drag_target_idx = UITree_FindDropTargetNodeHost(
        tree, host, mouse_x, mouse_y, state->drag_source_id, &state->drag_target_id);
    state->drag_target_incarnation =
        state->drag_target_idx >= 0 &&
                (uint32_t)state->drag_target_idx < tree->component_count
            ? UITree_CompIncarnation(tree, state->drag_target_idx)
            : 0;

    return changed || state->drag_active;
}
