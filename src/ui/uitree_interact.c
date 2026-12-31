#include "telemetry/telemetry.h"
#include "uitree_interact.h"

#include "platform/platform_web_telemetry.h"
#include "uitree_hover.h"
#include "uitree_layout.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

static int
torirs_trace_drag(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* e = ToriTelemetry_DebugEnv("TORIRS_TRACE_DRAG");
        cached = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    return cached;
}

/*
 * TORIRS_SCROLLBAR_DEBUG=1: one line per left-press that the IF1 scrollbar path
 * claims, naming the layer that claimed it and the strip it claimed it with.
 *
 * This path runs before the generic hit/drag/click machinery and, when it
 * answers, zeroes it (UITree_InteractFrame's `sb_owns_mouse` branch) — so a
 * layer answering for a point that is not visibly its scrollbar makes the
 * widget actually under the cursor dead, with no menu, no hook and no hover to
 * show for it. UITree_FindScrollbarAt deliberately applies no clip and no
 * ancestor-visibility test, so the claimant can be a layer that is scrolled
 * out, clipped away or behind whatever the player is looking at, which is
 * exactly the case this line is here to name.
 */
static int
torirs_trace_scrollbar(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* e = ToriTelemetry_DebugEnv("TORIRS_SCROLLBAR_DEBUG");
        cached = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    return cached;
}

static void
scrollbar_trace_claim(
    struct UITree const* tree,
    struct UITreeScrollbarHitInfo const* hit,
    int mx,
    int my)
{
    int layer;

    assert(tree);
    assert(hit);
    if( hit->layer_index < 0 || (uint32_t)hit->layer_index >= tree->component_count )
        return;
    layer = hit->layer_index;
    TORIRS_LOG("scrollbardbg: press %d,%d claimed by com=0x%08x (%d|%d) kind=%d "
        "layer=%d,%d %dx%d scroll=%dx%d\n",
        mx,
        my,
        (unsigned)UITree_CompComponentId(tree, layer),
        (UITree_CompComponentId(tree, layer) >> 16) & 0xFFFF,
        UITree_CompComponentId(tree, layer) & 0xFFFF,
        (int)hit->kind,
        hit->layer_x,
        hit->layer_y,
        hit->layer_w,
        hit->layer_h,
        hit->scroll_width,
        hit->scroll_height);
}

static int
scrollbar_capture_live(
    struct UITree const* tree,
    struct UITreeScrollbarHitInfo const* hit)
{
    assert(tree);
    assert(hit);
    if( hit->kind == UITREE_SCROLLBAR_NONE || hit->layer_index < 0 ||
        (uint32_t)hit->layer_index >= tree->component_count )
        return 0;
    if( UITree_CompFreed(tree, hit->layer_index) || hit->layer_incarnation == 0 ||
        UITree_CompIncarnation(tree, hit->layer_index) != hit->layer_incarnation )
        return 0;
    return !UITree_NodeOrAncestorDisplayHidden(tree, hit->layer_index);
}

void
UIInteraction_Init(struct UIInteraction* interact)
{
    assert(interact);
    memset(interact, 0, sizeof(*interact));
    /* After the memset, not before it: zero is a valid node index, and a
     * swipe owner of 0 makes the first frame swallow its click. */
    interact->ts_layer = -1;
    interact->input_state.hovered = -1;
    interact->input_state.pressed = -1;
    interact->input_state.pressed_incarnation = 0;
    interact->input_state.drag_source_idx = -1;
    interact->input_state.drag_source_incarnation = 0;
    interact->input_state.drag_source_id = -1;
    interact->input_state.drag_target_id = -1;
    interact->input_state.drag_target_idx = -1;
    interact->input_state.drag_target_incarnation = 0;
    interact->hover_com_id = -1;
    interact->prev_hover_com_id = -1;
    interact->hover_node_index = -1;
    interact->hover_node_incarnation = 0;
    interact->prev_hover_node_index = -1;
    interact->prev_hover_node_incarnation = 0;
    interact->last_repeat_cycle = UINT64_MAX;
    interact->published_hover_com_id = -1;
    UIMinimenu_Reset(&interact->minimenu);
}

void
UIInteraction_Publish(
    struct UIInteraction* interact,
    struct UIInteractOut const* out)
{
    assert(interact);
    assert(out);
    interact->published_hover_com_id = out->hover_com_id;
}

static void
intent_bind_node(
    struct UITree const* tree,
    struct UIIntent* intent,
    int32_t node_index)
{
    assert(tree);
    assert(intent);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count ||
        UITree_CompFreed(tree, node_index) )
        return;
    intent->has_node_identity = 1;
    intent->node_index = node_index;
    intent->node_incarnation = UITree_CompIncarnation(tree, node_index);
}

static void
intent_bind_drag_target(
    struct UITree const* tree,
    struct UIIntent* intent,
    int32_t node_index)
{
    assert(tree);
    assert(intent);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count ||
        UITree_CompFreed(tree, node_index) )
        return;
    intent->has_drag_target_identity = 1;
    intent->drag_target_node_index = node_index;
    intent->drag_target_node_incarnation = UITree_CompIncarnation(tree, node_index);
}

static void
intent_push(
    struct UITree const* tree,
    struct UIInteractOut* out,
    struct UIIntent const* intent)
{
    struct UIIntent stamped;
    int32_t idx;

    if( out->intent_count >= UI_INTENT_MAX )
        return;
    stamped = *intent;
    /* Most authored components have unique ids, so callers which only know
     * the id still receive an incarnation fence. Callers holding the exact
     * node bind it before this fallback (important for dynamic same-id cells). */
    if( !stamped.has_node_identity && stamped.component_id >= 0 )
    {
        idx = UITree_FindByComponentId(tree, stamped.component_id);
        intent_bind_node(tree, &stamped, idx);
    }
    if( stamped.has_drag_target && !stamped.has_drag_target_identity &&
        stamped.drag_target_id >= 0 )
    {
        idx = UITree_FindByComponentId(tree, stamped.drag_target_id);
        intent_bind_drag_target(tree, &stamped, idx);
    }
    out->intents[out->intent_count++] = stamped;
}

/* The node and kind of the click hook for `leaf_index`: UITREE_HOOK_NONE when
 * no node up the parent chain has one. */
static enum UITreeHookKind
resolve_click_hook(
    struct UITree* tree,
    int32_t leaf_index,
    int* out_component_id,
    int32_t* out_node_index)
{
    int32_t idx;

    assert(tree);
    assert(out_component_id);
    assert(out_node_index);

    *out_component_id = -1;
    *out_node_index = -1;

    if( leaf_index < 0 || (uint32_t)leaf_index >= tree->component_count )
        return UITREE_HOOK_NONE;

    for( idx = leaf_index; idx >= 0; idx = UITree_CompParent(tree, idx) )
    {
        uint64_t const hooks = UITree_HookMask(tree, idx);
        if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_OP)) )
        {
            *out_component_id = UITree_CompComponentId(tree, idx);
            *out_node_index = idx;
            return UITREE_HOOK_ON_OP;
        }
        if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK)) )
        {
            *out_component_id = UITree_CompComponentId(tree, idx);
            *out_node_index = idx;
            return UITREE_HOOK_ON_CLICK;
        }
    }
    return UITREE_HOOK_NONE;
}

void
UIIntent_SetHook(
    struct UITree const* tree,
    struct UIIntent* intent,
    int32_t node,
    enum UITreeHookKind kind)
{
    assert(tree);
    assert(intent);
    assert(node >= 0);
    assert((uint32_t)node < tree->component_count);
    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT);
    intent->has_hook = 1;
    intent->hook_kind = kind;
    intent->hook_node = node;
    intent->hook_incarnation = UITree_CompIncarnation(tree, node);
}

struct UITreeRuntimeScriptHook
UIIntent_Hook(
    struct UITree const* tree,
    struct UIIntent const* intent)
{
    struct UITreeRuntimeScriptHook none;

    assert(tree);
    assert(intent);
    if( intent->has_hook && (uint32_t)intent->hook_node < tree->component_count &&
        !UITree_CompFreed(tree, intent->hook_node) &&
        UITree_CompIncarnation(tree, intent->hook_node) == intent->hook_incarnation )
        return UITree_Hook(tree, intent->hook_node, (enum UITreeHookKind)intent->hook_kind);
    memset(&none, 0, sizeof(none));
    return none;
}

struct UITreeRuntimeScriptHook
UITree_ResolveClickHook(
    struct UITree* tree,
    int32_t leaf_index,
    int* out_component_id)
{
    struct UITreeRuntimeScriptHook none;
    int32_t node;
    enum UITreeHookKind const kind = resolve_click_hook(tree, leaf_index, out_component_id, &node);

    if( kind != UITREE_HOOK_NONE )
        return UITree_Hook(tree, node, kind);
    memset(&none, 0, sizeof(none));
    return none;
}

/* Innermost vertically-scrollable IF1 RS_LAYER whose bounds contain (mx,my), by
 * smallest area (most specific). Wheel scrolls whatever layer is under the
 * cursor even over empty content, unlike the geometric leaf hit-test.
 * IF1-only: reference handleIf1Scrollbars gates native wheel on isIf3===false. */
static int32_t
find_wheel_scroll_layer(
    struct UITree const* tree,
    int mx,
    int my)
{
    int32_t best = -1;
    int best_area = 0;
    int si;

    assert(tree);
    for( si = 0; si < tree->scroll_layers.count; si++ )
    {
        int32_t i = tree->scroll_layers.slots[si];
        int c;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int offx = 0, offy = 0;
        assert(i >= 0);
        assert((uint32_t)i < tree->component_count);
        c = i;
        if( UITree_CompType(tree, c) != UIELEM_RS_LAYER || UITree_CompIf3(tree, c) || UITree_CompFreed(tree, c) || UITree_CompComponentId(tree, c) < 0 )
            continue;
        if( UITree_NodeOrAncestorDisplayHidden(tree, i) )
            continue;
        if( !UITree_ScrollLayerNeedsVertical(tree, c) )
            continue;
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        if( bw <= 0 || bh <= 0 )
            continue;
        /* Native wheel handling uses the layer's drawn rectangle. This is not
         * always abs_x/y: ordinary descendants inherit ancestor scroll, while
         * an InterfaceParent root deliberately ignores its mount host's local
         * scroll. The shared accumulator encodes exactly that boundary. */
        UITree_AccumScrollOffset(tree, i, &offx, &offy);
        if( !UITree_PointInScrolledBounds(mx, my, bx, by, bw, bh, offx, offy) )
            continue;
        {
            int area = bw * bh;
            if( best < 0 || area < best_area )
            {
                best = i;
                best_area = area;
            }
        }
    }
    return best;
}

/* Innermost component under (mx,my) with a CS2 onScroll handler (reference
 * OsrsClient wheel dispatch: top-most hit widget with an onScroll handler).
 * Screen-space test: ancestor scroll offsets shift drawn positions. */
static int32_t
find_wheel_hook_component(
    struct UITree const* tree,
    int mx,
    int my)
{
    int32_t best = -1;
    int best_area = 0;
    int wi;

    assert(tree);
    for( wi = 0; wi < tree->wheel_hooks.count; wi++ )
    {
        int32_t idx = tree->wheel_hooks.slots[wi];
        int c;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int offx = 0, offy = 0;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompFreed(tree, c) || UITree_CompComponentId(tree, c) < 0 )
            continue;
        if( !UITree_HasHook(tree, c, UITREE_HOOK_ON_SCROLL_WHEEL) )
            continue;
        if( UITree_NodeOrAncestorDisplayHidden(tree, idx) )
            continue;
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        if( bw <= 0 || bh <= 0 )
            continue;
        UITree_AccumScrollOffset(tree, idx, &offx, &offy);
        if( !UITree_PointInScrolledBounds(mx, my, bx, by, bw, bh, offx, offy) )
            continue;
        {
            int area = bw * bh;
            if( best < 0 || area < best_area )
            {
                best = idx;
                best_area = area;
            }
        }
    }
    return best;
}

/* Clipped to nothing: the component's drawn box, intersected with the box of
 * every ancestor that clips its children, is empty -- its own box is
 * zero-sized, or a layer scrolled or cut it out of view. The rev-239 update
 * walk (class415.java method9488, lines 291-307) skips such an IF3 component
 * before any of its events, onKey (line 1096) among them, unless it carries op
 * keys under the active key-input mode (var35, from field4114 -- set by
 * if_setopkey -- and field6270; opkey_component_eligible). Only asked on a frame with keys, once per onKey member. */
/* May this op-key component answer a key under the key input mode? The deob's
 * var35 (class415.java method9488, the switch on field6270): all; none; its
 * group is the target interface; its address (a dynamic child's is its
 * parent's, field4035) is the target component. */
static int
opkey_component_eligible(
    struct UITree const* tree,
    int32_t idx)
{
    int c;
    int address;

    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    c = idx;
    if( !UITree_OpKeysBound(tree, c) )
        return 0;
    address = UITree_CompComponentId(tree, c);
    if( UITree_CompDynamic(tree, c) && UITree_CompParent(tree, c) >= 0 )
        address = UITree_CompComponentId(tree, UITree_CompParent(tree, c));
    switch( tree->key_input_mode )
    {
    case UITREE_KEY_INPUT_ALL:
        return 1;
    case UITREE_KEY_INPUT_INTERFACE:
        return ((unsigned)address >> 16) == (unsigned)tree->key_input_target;
    case UITREE_KEY_INPUT_COMPONENT:
        return address == tree->key_input_target;
    default:
        return 0;
    }
}

static int
key_target_clipped_out(
    struct UITree* tree,
    int32_t idx)
{
    int bx = 0, by = 0, bw = 0, bh = 0;
    int offx = 0, offy = 0;
    int x0, y0, x1, y1;
    int32_t cur;

    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    if( opkey_component_eligible(tree, idx) )
        return 0;
    UITree_LayoutGetBounds(tree, idx, &bx, &by, &bw, &bh);
    UITree_AccumScrollOffset(tree, idx, &offx, &offy);
    x0 = bx - offx;
    y0 = by - offy;
    x1 = x0 + bw;
    y1 = y0 + bh;
    for( cur = UITree_CompParent(tree, idx); cur >= 0 && x0 < x1 && y0 < y1;
         cur = UITree_CompParent(tree, cur) )
    {
        int px = 0, py = 0, pw = 0, ph = 0;
        int poffx = 0, poffy = 0;

        assert((uint32_t)cur < tree->component_count);
        if( !UITree_ComponentClipsChildren(tree, cur) )
            continue;
        UITree_LayoutGetBounds(tree, cur, &px, &py, &pw, &ph);
        UITree_AccumScrollOffset(tree, cur, &poffx, &poffy);
        px -= poffx;
        py -= poffy;
        if( px > x0 )
            x0 = px;
        if( py > y0 )
            y0 = py;
        if( px + pw < x1 )
            x1 = px + pw;
        if( py + ph < y1 )
            y1 = py + ph;
    }
    return x0 >= x1 || y0 >= y1;
}

/* Every visible component carrying a CS2 onKey handler, with its screen-space
 * drawn origin. Reference collectWidgetsWithKeyHandlers plus the OsrsClient key
 * block: a BROADCAST, not a hit test. There is no focused-widget concept for
 * onKey, so unlike find_wheel_hook_component above there is no point-in-bounds
 * test: an off-cursor handler still receives keys, and scripts self-gate on
 * varcs. A handler clipped to nothing does not (key_target_clipped_out).
 *
 * The flat array scan is equivalent to the reference's DFS for membership:
 * UITree_ComponentOrAncestorDisplayHidden encodes the same hidden-subtree
 * rule; mounted sub-interfaces are reparented into this same array (so they need
 * no separate pass as they do in the reference), and an array scan cannot
 * produce the duplicates the reference has to dedupe. Only enumeration ORDER
 * differs -- build order rather than DFS pre-order, diverging once CC_CREATE
 * appends or reuses slots -- so onKey scripts must not depend on relative
 * ordering. tree->layout_order is the cached pre-order if exact parity is ever
 * needed. Returns the number collected, clamped to max_targets. */
static int
collect_key_targets(
    struct UITree const* tree,
    struct UIKeyTarget* out_targets,
    int max_targets)
{
    int count = 0;
    int i;
    struct UITree* t;

    assert(tree);
    assert(out_targets);

    t = (struct UITree*)tree;


    for( i = 0; i < t->key_hooks.count && count < max_targets; i++ )
    {
        int32_t idx = t->key_hooks.slots[i];
        int c;
        uint64_t h;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int offx = 0, offy = 0;
        int mask = 0;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompFreed(tree, c) )
            continue;
        h = UITree_HookMask(tree, c);
        if( (h & UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY)) )
            mask |= UI_KEY_HOOK_TYPED;
        if( (h & UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY_DOWN)) )
            mask |= UI_KEY_HOOK_DOWN;
        if( (h & UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY_UP)) )
            mask |= UI_KEY_HOOK_UP;
        if( !mask )
            continue;
        if( UITree_NodeOrAncestorDisplayHidden(tree, idx) )
            continue;
        if( key_target_clipped_out(t, idx) )
            continue;
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        UITree_AccumScrollOffset(tree, idx, &offx, &offy);
        out_targets[count].component_id = UITree_CompComponentId(tree, c);
        out_targets[count].node_index = idx;
        out_targets[count].node_incarnation = UITree_CompIncarnation(tree, c);
        out_targets[count].abs_x = bx - offx;
        out_targets[count].abs_y = by - offy;
        out_targets[count].hooks = mask;
        count++;
    }
    return count;
}

/* Reference event ctx passes mouse coords relative to the component's drawn
 * (screen) position (OsrsClient hover dispatch, coords relative to _absX/Y). */
static void
hover_event_coords_node(
    struct UITree* tree,
    int32_t idx,
    int mouse_x,
    int mouse_y,
    struct UIIntent* intent)
{
    int bx = 0, by = 0, bw = 0, bh = 0;
    int offx = 0, offy = 0;

    if( idx < 0 || (uint32_t)idx >= tree->component_count ||
        UITree_CompFreed(tree, idx) )
        return;
    UITree_LayoutGetBounds(tree, idx, &bx, &by, &bw, &bh);
    UITree_AccumScrollOffset(tree, idx, &offx, &offy);
    intent->has_event_mouse = 1;
    intent->event_mouse_x = mouse_x - (bx - offx);
    intent->event_mouse_y = mouse_y - (by - offy);
}

static void
hover_event_coords(
    struct UITree* tree,
    int component_id,
    int mouse_x,
    int mouse_y,
    struct UIIntent* intent)
{
    hover_event_coords_node(
        tree, UITree_FindByComponentId(tree, component_id), mouse_x, mouse_y, intent);
}

/* The node `component_id` names, or -1 when there is none or it is hidden. */
static int32_t
hook_node_by_component_id(
    struct UITree* tree,
    int component_id)
{
    int32_t idx;
    if( component_id < 0 )
        return -1;
    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return -1;
    if( UITree_NodeOrAncestorDisplayHidden(tree, idx) )
        return -1;
    return idx;
}

static struct UIInputResult
bridge_input_to_uitree(
    struct UIInputState* ui_state,
    struct UITree* tree,
    struct UITreeHost const* host,
    struct LibToriRS_Input* input)
{
    struct UIInputResult last;
    struct UIInputResult pressed;
    int press_clicked = 0;
    struct UIInputEvent move = {
        .kind = UI_INPUT_MOVE,
        .x = input->curr.mouse_x,
        .y = input->curr.mouse_y,
        .button = 0,
    };

    last = UITree_InputUpdate(ui_state, tree, host, move);

    if( LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) )
    {
        struct UIInputEvent down = {
            .kind = UI_INPUT_DOWN,
            .x = input->curr.mouse_x,
            .y = input->curr.mouse_y,
            .button = TORIRSM_LEFT,
        };
        last = UITree_InputUpdate(ui_state, tree, host, down);
        pressed = last;
        press_clicked = last.press_click && last.clicked >= 0;
    }

    if( LibToriRS_Input_IsClick(input, TORIRSM_LEFT) )
    {
        struct UIInputEvent up = {
            .kind = UI_INPUT_UP,
            .x = input->last_click_x[TORIRSM_LEFT],
            .y = input->last_click_y[TORIRSM_LEFT],
            .button = TORIRSM_LEFT,
        };
        last = UITree_InputUpdate(ui_state, tree, host, up);
        /* The press and its release in ONE frame: a finger (the touch layer
         * pushes move, down and up together), or a mouse clicked faster
         * than a frame. The DOWN already fired the component's press-edge
         * click and told the UP to stay quiet about it, so the UP's result
         * says "clicked nothing" -- and returning only the last result lost
         * the click. Carry the press-edge click across; the release's own
         * fields (drag end, released source) are the UP's. A mouse spread
         * over frames never takes this branch: its DOWN result was returned
         * on its own frame. */
        if( press_clicked && last.clicked < 0 )
        {
            last.clicked = pressed.clicked;
            last.press_click = 1;
        }
        /* TORIRS_LOGIN_DEBUG=1: where a click landed and what it hit.
         *
         * The pair of questions a dead button raises -- did the click reach
         * the tree at all, and did the tree resolve it to a component -- and
         * the only place both are answerable at once. `clicked` is -1 for a
         * press the tree hit-tested to nothing, which is what a component that
         * takes no clicks (a login field) reports too. */
        if( ToriTelemetry_DebugEnv("TORIRS_LOGIN_DEBUG") )
            fprintf(stderr, "ui_click: x=%d y=%d hovered=%d clicked=%d\n",
                up.x, up.y, (int)last.hovered, (int)last.clicked);
        /* The same answer for the web black box, beside the `touch` event
         * that made the click (the page keeps it only on a touch device). `com`
         * is the component id (0xIIIICCCC) of what was clicked, or of what was
         * under the click when nothing took it; -1 is no node at all. */
        {
            int const idx = last.clicked >= 0 ? (int)last.clicked : (int)last.hovered;
            int const com = idx >= 0 && (uint32_t)idx < tree->component_count
                                ? UITree_CompComponentId(tree, idx)
                                : -1;
            TORI_TELEM_EVENT(WEB_EVENTS, 
                "ui_click",
                "{\"x\":%d,\"y\":%d,\"hovered\":%d,\"clicked\":%d,\"com\":%d}",
                up.x, up.y, (int)last.hovered, (int)last.clicked, com);
        }
    }
    else if( LibToriRS_Input_IsDragEnd(input, TORIRSM_LEFT) )
    {
        /* Fallback for a drag_end that carries no is_click (a release the input
         * layer never saw pressed). The UP must still reach the UI state
         * machine: it fires onDragComplete and clears the source's drag_active —
         * otherwise the widget keeps rendering at its stale drag visual
         * (scrollbar body frozen while the CS2 script moves the caps). */
        struct UIInputEvent up = {
            .kind = UI_INPUT_UP,
            .x = input->curr.mouse_x,
            .y = input->curr.mouse_y,
            .button = TORIRSM_LEFT,
        };
        last = UITree_InputUpdate(ui_state, tree, host, up);
    }

    return last;
}

static int
touch_scroll_debug(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = ToriTelemetry_DebugEnv("TORIRS_TOUCH_DEBUG") ? 1 : 0;
    return armed;
}

/*
 * Swipe-to-scroll (UIInteraction::touch_scroll). Returns 1 while the finger
 * owns the pointer; the caller then keeps the generic press/click/drag path
 * from seeing it, as it does for a scrollbar grip.
 *
 * Only a HELD left press claims: the touch layer sends a press on its own
 * when the finger has already travelled past its slop (a drag), and a tap
 * as press-and-release in one frame, which IsClick tells apart. The layer
 * is the nearest scrollable ancestor of whatever is under the finger --
 * a row, or the layer's own blank space -- so a list scrolls from anywhere
 * inside it, which is what a phone expects. A layer that does not need to
 * scroll claims nothing, and neither does a press on something draggable
 * (touch_press_is_drag): a bank item drags, and the bank scrolls under it
 * only at its edges, by its own onDrag script.
 */
/*
 * The layer a swipe scrolls: the innermost one that can scroll vertically and
 * whose box holds the point.
 *
 * Deliberately NOT a hit test. The hit test answers "what is on top here",
 * and what is on top of a finger is the touch marker -- which follows the
 * finger by construction, so every swipe would find it and nothing else. It
 * also answers -1 over the blank space between a list's rows, which is
 * exactly where a thumb lands. The question here is containment, not
 * occlusion, so it is asked directly.
 *
 * Innermost wins by area, so a list inside a panel takes the gesture from the
 * panel. Hidden layers are not there to be scrolled.
 */
static int32_t
touch_scroll_layer_at(
    struct UITree* tree,
    int x,
    int y)
{
    int32_t best = -1;
    int64_t best_area = 0;
    int si;

    assert(tree);
    for( si = 0; si < tree->scroll_layers.count; si++ )
    {
        int32_t const i = tree->scroll_layers.slots[si];
        int c;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int64_t area;

        assert(i >= 0);
        assert((uint32_t)i < tree->component_count);
        c = i;
        if( UITree_CompFreed(tree, c) || UITree_CompType(tree, c) != UIELEM_RS_LAYER )
            continue;
        if( !UITree_ScrollLayerNeedsVertical(tree, c) )
            continue;
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        if( bw <= 0 || bh <= 0 )
            continue;
        if( x < bx || x >= bx + bw || y < by || y >= by + bh )
            continue;
        if( UITree_NodeOrAncestorDisplayHidden(tree, (int32_t)i) )
            continue;
        area = (int64_t)bw * (int64_t)bh;
        if( best < 0 || area < best_area )
        {
            best = (int32_t)i;
            best_area = area;
        }
    }
    return best;
}

static int
touch_scroll_capture_live(
    struct UIInteraction const* interact,
    struct UITree const* tree)
{
    assert(interact);
    assert(tree);
    if( interact->ts_layer < 0 ||
        (uint32_t)interact->ts_layer >= tree->component_count )
        return 0;
    return !UITree_CompFreed(tree, interact->ts_layer) &&
           interact->ts_incarnation != 0 &&
           UITree_CompIncarnation(tree, interact->ts_layer) ==
               interact->ts_incarnation &&
           !UITree_NodeOrAncestorDisplayHidden(tree, interact->ts_layer);
}

static void
interact_cancel_hidden_touch_capture(
    struct UIInteraction* interact,
    struct UITree const* tree)
{
    assert(interact);
    assert(tree);
    if( interact->ts_layer < 0 || touch_scroll_capture_live(interact, tree) )
        return;
    interact->ts_layer = -1;
    interact->ts_incarnation = 0;
    interact->ts_press_cancelled = 1;
}

/*
 * A finger that lands on something that can be picked up is dragging THAT,
 * not swiping the list it sits in.
 *
 * The reference client has no swipe; a list moves under a dragged object only
 * because the interface asks it to. The dragged component is clamped to its
 * drag parent and never scrolls anything itself (class163.method5491 /
 * class415's drag update against class549's parent box), and the bank's edge
 * scroll is CS2: bankmain_drawitem hangs `cc_setondrag(bankmain_dragscroll)`
 * on every item, and that handler scrolls only while the pointer is within
 * 15 px of the list's top or 20 px of its bottom. Claiming the press here took
 * it from the drag path, so in a scrollable bank an item could not be picked
 * up at all -- every attempt moved the bank instead.
 *
 * Asked of the interactive hit, the same question and the same node the drag
 * path's press asks (UITree_InputUpdate's UI_INPUT_DOWN), so the two cannot
 * disagree about who owns the finger.
 */
static int
touch_press_is_drag(
    struct UITree const* tree,
    struct UITreeHost const* ui_host,
    int x,
    int y)
{
    int32_t hit;

    assert(tree);
    assert(ui_host);
    if( tree->anti_drag )
        return 0;
    hit = UITree_HitTestInteractive(tree, ui_host, x, y);
    if( hit < 0 || (uint32_t)hit >= tree->component_count )
        return 0;
    return UITree_ComponentIsDraggable(tree, hit);
}

static int
interact_touch_scroll(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int const mx = input->curr.mouse_x;
    int const my = input->curr.mouse_y;

    if( !interact->touch_scroll )
        return 0;
    if( interact->ts_press_cancelled )
    {
        out->cancelled_pointer_click = 1;
        if( LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
            return 1;
        interact->ts_press_cancelled = 0;
        return 1;
    }
    /* TORIRS_TOUCH_DEBUG=1: why a swipe did or did not take. The press edge
     * is the only interesting frame -- what was under the finger, and which
     * ancestor (if any) was a layer with somewhere to scroll. */
    if( LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) && touch_scroll_debug() )
    {
        int32_t probe = touch_scroll_layer_at(tree, mx, my);
        TORIRS_REPORT("swipe: press at %d,%d layer=%d click=%d\n", mx, my, (int)probe,
            (int)LibToriRS_Input_IsClick(input, TORIRSM_LEFT));
        if( probe >= 0 )
        {
            int c = probe;
            int bx = 0, by = 0, bw = 0, bh = 0;
            UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
            TORIRS_REPORT("swipe:   com=0x%x box=%d,%d %dx%d scroll_h=%d at %d\n",
                (unsigned)UITree_CompComponentId(tree, c), bx, by, bw, bh, UITree_CompRsLayer(tree, c)->scroll_height,
                UITree_CompScrollY(tree, c));
        }
    }
    if( LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) &&
        !LibToriRS_Input_IsClick(input, TORIRSM_LEFT) )
    {
        int32_t node = touch_press_is_drag(tree, ui_host, mx, my)
                           ? -1
                           : touch_scroll_layer_at(tree, mx, my);
        if( touch_scroll_debug() && node < 0 )
            TORIRS_REPORT("swipe:   not claimed (%s)\n",
                touch_press_is_drag(tree, ui_host, mx, my) ? "draggable under the finger"
                                                            : "no scrollable layer");
        interact->ts_layer = node;
        if( node >= 0 )
        {
            interact->ts_incarnation = UITree_CompIncarnation(tree, node);
            interact->ts_press_y = my;
            interact->ts_start_scroll_y = UITree_CompScrollY(tree, node);
        }
    }
    if( interact->ts_layer < 0 )
        return 0;
    if( (uint32_t)interact->ts_layer >= tree->component_count ||
        UITree_CompIncarnation(tree, interact->ts_layer) != interact->ts_incarnation ||
        !touch_scroll_capture_live(interact, tree) )
    {
        interact->ts_layer = -1;
        interact->ts_incarnation = 0;
        interact->ts_press_cancelled = 1;
        out->cancelled_pointer_click = 1;
        return 1;
    }
    if( !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
    {
        /* The finger lifted: the release is the gesture's, not a click. */
        interact->ts_layer = -1;
        interact->ts_incarnation = 0;
        out->cancelled_pointer_click = 1;
        return 1;
    }
    {
        int layer = interact->ts_layer;
        int const before = UITree_CompScrollY(tree, layer);
        UITree_SetScrollPosAt(
            tree, interact->ts_layer, UITree_CompScrollX(tree, layer),
            interact->ts_start_scroll_y - (my - interact->ts_press_y));
        /*
         * Tell the interface its list moved, so a script-drawn scrollbar
         * follows the finger.
         *
         * These scrollbars are CS2, not chrome: the bar and its dragger are
         * components the cache builds, and the ONLY thing that repositions the
         * dragger is `~scrollbar_vertical_setdragger`, reached through the
         * content layer's own onScrollWheel hook. Moving `scroll_y` from here
         * scrolled the list and left the dragger where it was.
         *
         * The wheel delta is ZERO on purpose. The handler is
         * `pos + step * 45` -> `doscroll` -> reposition the dragger: a zero
         * step re-applies the position this gesture just set (so the finger
         * keeps its 1:1 travel, rather than the wheel's notches) and still
         * runs the half that moves the dragger.
         */
        if( UITree_CompScrollY(tree, layer) != before &&
            UITree_HasHook(tree, layer, UITREE_HOOK_ON_SCROLL_WHEEL) )
        {
            int bx = 0, by = 0, bw = 0, bh = 0;
            int offx = 0, offy = 0;
            struct UIIntent intent = {
                .component_id = UITree_CompComponentId(tree, layer),
            };
            UIIntent_SetHook(tree, &intent, layer, UITREE_HOOK_ON_SCROLL_WHEEL);
            intent_bind_node(tree, &intent, interact->ts_layer);
            UITree_LayoutGetBounds(tree, layer, &bx, &by, &bw, &bh);
            UITree_AccumScrollOffset(tree, interact->ts_layer, &offx, &offy);
            intent.has_event_mouse = 1;
            intent.event_mouse_x = mx - (bx - offx);
            intent.event_mouse_y = 0;
            intent_push(tree, out, &intent);
        }
    }
    out->cancelled_pointer_click = 1;
    return 1;
}

/* IF1 scrollbars are emit-drawn (not draggable components), so they have no
 * place in the generic input path. Intercept the bar strip before the pointer
 * bridge can hand the press to the object-drag system; the scrollbar helper
 * publishes its result through the typed setter. Returns 1 while the bar owns
 * the mouse. */
static int
interact_scrollbars(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int mx = input->curr.mouse_x;
    int my = input->curr.mouse_y;
    int left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    int left_down = LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT);
    int consumed = 0;

    if( interact->sb_press_cancelled )
    {
        /* display:none cancels capture, but the press remains owned until its
         * release.  Otherwise a housing hidden halfway through a grip drag
         * hands the still-held button to the new control underneath. */
        out->cancelled_pointer_click = 1;
        if( left_held )
            return 1;
        interact->sb_press_cancelled = 0;
        return 1;
    }

    if( interact->sb_arrow_held &&
        !scrollbar_capture_live(tree, &interact->sb_drag_hit) )
    {
        interact->sb_arrow_held = 0;
        interact->sb_press_cancelled = 1;
        out->cancelled_pointer_click = 1;
        return 1;
    }

    if( interact->sb_dragging )
    {
        consumed = 1;
        if( !scrollbar_capture_live(tree, &interact->sb_drag_hit) )
        {
            interact->sb_dragging = 0;
            interact->sb_arrow_held = 0;
            interact->sb_press_cancelled = 1;
            out->cancelled_pointer_click = 1;
            return 1;
        }
        if( left_held )
        {
            if( UITree_ScrollbarHandle(
                    tree, &interact->sb_drag_hit, mx, my,
                    UITREE_SCROLLBAR_ACTION_GRIP_DRAG, 0) )
                out->need_redraw = 1;
        }
        else
            interact->sb_dragging = 0;
    }
    else if( left_held )
    {
        /* Arrows scroll continuously while the button is held (not just on the
         * press edge). Re-hittest the current pointer every frame — as in TS
         * doScrollbar, moving off the arrow stops the step and moving back on
         * resumes it. The grip drag can only be *started* on the press edge. */
        struct UITreeScrollbarHitInfo hit;
        if( UITree_FindScrollbarAt(tree, ui_host, mx, my, &hit) )
        {
            /* One physical press keeps one capture. Moving a held arrow onto
             * another bar must not transfer the gesture, especially when the
             * original disappeared under a plugin replacement. */
            if( interact->sb_arrow_held &&
                hit.layer_index != interact->sb_drag_hit.layer_index )
                return 1;
            if( left_down && torirs_trace_scrollbar() )
                scrollbar_trace_claim(tree, &hit, mx, my);
            /* Never let this press become an object-drag source. */
            interact->input_state.drag_source_idx = -1;
            interact->input_state.drag_source_incarnation = 0;
            interact->input_state.drag_source_id = -1;
            interact->input_state.pressed = -1;
            interact->input_state.pressed_incarnation = 0;
            consumed = 1;
            if( UITree_ScrollbarIsArrowKind(hit.kind) )
            {
                if( left_down )
                    interact->sb_drag_hit = hit;
                interact->sb_arrow_held = 1;
                if( UITree_ScrollbarHandle(
                        tree, &hit, mx, my, UITREE_SCROLLBAR_ACTION_ARROW_STEP, 0) )
                    out->need_redraw = 1;
            }
            else if( left_down && UITree_ScrollbarIsGripKind(hit.kind) )
            {
                interact->sb_arrow_held = 0;
                interact->sb_drag_hit = hit;
                interact->sb_dragging = 1;
                if( UITree_ScrollbarHandle(
                        tree, &interact->sb_drag_hit, mx, my,
                        UITREE_SCROLLBAR_ACTION_GRIP_DRAG, 0) )
                    out->need_redraw = 1;
            }
        }
        else if( interact->sb_arrow_held )
        {
            /* Held off the arrow after latching: keep owning the mouse (so the
             * eventual release cannot leak into a world walk-click) but stop
             * stepping until the pointer returns to the arrow. */
            consumed = 1;
        }
    }
    else if( interact->sb_arrow_held )
    {
        /* Release frame of an arrow hold: consume it so IsClick does not fall
         * through to left_click_miss (the yellow "Walk here" cross), then retire
         * the latch. */
        consumed = 1;
        interact->sb_arrow_held = 0;
    }

    if( !left_held )
        interact->sb_arrow_held = 0;

    return interact->sb_dragging || interact->sb_arrow_held || consumed;
}

static void
interact_cancel_hidden_scrollbar_capture(
    struct UIInteraction* interact,
    struct UITree const* tree,
    struct LibToriRS_Input* input)
{
    (void)input;
    assert(interact);
    assert(tree);
    assert(input);

    if( !interact->sb_dragging && !interact->sb_arrow_held )
        return;
    if( scrollbar_capture_live(tree, &interact->sb_drag_hit) )
        return;
    interact->sb_dragging = 0;
    interact->sb_arrow_held = 0;
    /* Keep a one-frame cancellation token even when this is the mouse-up
     * frame. `held` is already false then, but the release still belongs to
     * the scrollbar that just disappeared. interact_scrollbars consumes and
     * retires the token below. */
    interact->sb_press_cancelled = 1;
}

/* Mouse wheel. IF1: natively step scroll_y of the layer under the cursor.
 * IF3: dispatch the innermost CS2 onScroll handler under the cursor with
 * event mouse = (mx relative to the component, +/-1 wheel step) — reference
 * OsrsClient wheel dispatch, scrollCtx mouseY = wheelStep. */
static void
interact_wheel(
    struct UITree* tree,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int const mx = input->curr.mouse_x;
    int const my = input->curr.mouse_y;
    int32_t layer_idx;
    int32_t hook_idx;

    if( input->curr.mouse_wheel_y == 0 )
        return;

    /* IF1 native wheel first (reference order: handleIf1Scrollbars, then the
     * onScroll dispatch over remaining wheel delta). */
    layer_idx = find_wheel_scroll_layer(tree, mx, my);
    if( layer_idx >= 0 )
    {
        int sx;
        int sy;
        int const max_y = UITree_ScrollMaxY(tree, layer_idx);
        UITree_ScrollGetClamped(tree, layer_idx, &sx, &sy);
        /* Wheel up (positive) scrolls content up -> scroll_y down. */
        sy -= input->curr.mouse_wheel_y * UITREE_SCROLLBAR_WHEEL_STEP;
        if( sy < 0 )
            sy = 0;
        if( sy > max_y )
            sy = max_y;
        (void)UITree_SetScrollPosAt(tree, layer_idx, sx, sy);
        out->wheel_consumed = 1;
        out->need_redraw = 1;
        return;
    }

    hook_idx = find_wheel_hook_component(tree, mx, my);
    if( hook_idx < 0 )
        return;

    {
        int c = hook_idx;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int offx = 0, offy = 0;
        struct UIIntent intent = {
            .component_id = UITree_CompComponentId(tree, c),
        };
        UIIntent_SetHook(tree, &intent, c, UITREE_HOOK_ON_SCROLL_WHEEL);
        intent_bind_node(tree, &intent, hook_idx);
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        UITree_AccumScrollOffset(tree, hook_idx, &offx, &offy);
        intent.has_event_mouse = 1;
        intent.event_mouse_x = mx - (bx - offx);
        /* Our wheel-up is positive; reference wheelStep is +1 for wheel-down
         * (browser deltaY > 0). */
        intent.event_mouse_y = input->curr.mouse_wheel_y > 0 ? -1 : 1;
        intent_push(tree, out, &intent);
        /* A targeted onScroll handler owns the wheel just like a native IF1
         * scroll layer. Letting the same notch continue to app-level gestures
         * makes an interface over the viewport scroll and zoom the world at
         * once. */
        out->wheel_consumed = 1;
        out->need_redraw = 1;
    }
}

/* The event mouse of a drag's hooks: where the dragged component is, in the
 * space of its drag parent (the track of a scrollbar's thumb, of a volume's
 * knob), or of its parent when it has none -- folded back into content space
 * by that one's scroll. on_drag and on_drag_complete are told the same (deob
 * class415.method9501, var19 and var20). Returns that parent's node. */
static int32_t
drag_event_mouse(
    struct UITree* tree,
    int src,
    int* out_x,
    int* out_y)
{
    int32_t parent_idx;
    int parent_x = 0;
    int parent_y = 0;
    int scroll_x = 0;
    int scroll_y = 0;

    assert(tree);
    assert(out_x);
    assert(out_y);
    parent_idx = UITree_CompParent(tree, src);
    if( UITree_CompDragRenderAreaUid(tree, src) >= 0 )
    {
        int32_t area = UITree_ResolveDragRenderArea(tree, src);
        /* Miss must not wipe the widget parent: absolute screen coords
         * (parent_y=0) make event_mousey huge and pin scroll to max. */
        if( area >= 0 )
            parent_idx = area;
    }
    if( parent_idx >= 0 )
    {
        int offset_x = 0;
        int offset_y = 0;

        UITree_LayoutGetBounds(tree, parent_idx, &parent_x, &parent_y, NULL, NULL);
        /* Screen-space origin of the coordinate space: the area may
         * itself sit inside a scrolled layer (reference uses the
         * render area's _absX/_absY). */
        UITree_AccumScrollOffset(tree, parent_idx, &offset_x, &offset_y);
        parent_x -= offset_x;
        parent_y -= offset_y;
        if( UITree_CompType(tree, parent_idx) == UIELEM_RS_LAYER )
            UITree_ScrollGetClamped(tree, parent_idx, &scroll_x, &scroll_y);
    }
    *out_x = UITree_CompDragVisualX(tree, src) - parent_x + scroll_x;
    *out_y = UITree_CompDragVisualY(tree, src) - parent_y + scroll_y;
    return parent_idx;
}

/* Emit one on_drag intent for the current drag source. */
static void
interact_drag_push_ondrag(
    struct UITree* tree,
    struct UIInputState* st,
    struct UIInteractOut* out)
{
    int src;
    int32_t parent_idx;
    struct UIIntent intent;

    assert(tree);
    assert(st);
    assert(out);
    assert(st->drag_source_idx >= 0);
    assert((uint32_t)st->drag_source_idx < tree->component_count);

    src = st->drag_source_idx;
    intent = (struct UIIntent){
        .component_id = st->drag_source_id,
        .has_drag_target = 1,
        .drag_target_id = st->drag_target_id,
    };
    UIIntent_SetHook(tree, &intent, src, UITREE_HOOK_ON_DRAG);
    intent_bind_node(tree, &intent, st->drag_source_idx);
    if( st->drag_target_idx >= 0 && st->drag_target_incarnation != 0 )
    {
        intent.has_drag_target_identity = 1;
        intent.drag_target_node_index = st->drag_target_idx;
        intent.drag_target_node_incarnation = st->drag_target_incarnation;
    }
    intent.has_event_mouse = 1;
    parent_idx = drag_event_mouse(tree, src, &intent.event_mouse_x, &intent.event_mouse_y);
    if( torirs_trace_drag() )
        TORIRS_LOG(
            "TORIRS_TRACE_DRAG on_drag src=%d area=%d area_uid=%d visual=%d,%d event=%d,%d "
            "hook=%d\n",
            st->drag_source_id,
            parent_idx >= 0 ? UITree_CompComponentId(tree, parent_idx) : -1,
            UITree_CompDragRenderAreaUid(tree, src),
            UITree_CompDragVisualX(tree, src),
            UITree_CompDragVisualY(tree, src),
            intent.event_mouse_x,
            intent.event_mouse_y,
            intent.has_hook ? UIIntent_Hook(tree, &intent).script_id : -1);
    intent_push(tree, out, &intent);
    out->need_redraw = 1;
}

/* Apply a CS2 cc/if_dragpickup that the host staged on the tree. Returns 1 if a
 * pickup was consumed (an on_drag was pushed for it this frame). */
static int
interact_drag_consume_pending(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    int left_held,
    struct UIInteractOut* out)
{
    struct UIInputState* st;
    int32_t idx;
    int src;
    int mx;
    int my;
    int pending_x;
    int pending_y;

    assert(interact);
    assert(tree);
    assert(input);
    assert(out);

    if( !tree->pending_drag_pickup )
        return 0;

    /* Snapshot then clear only after accept — a refuse must not drop the
     * request when a live drag blocks it (next frame may be free). */
    pending_x = tree->pending_drag_pickup_x;
    pending_y = tree->pending_drag_pickup_y;

    /* Reference dragTryPickup refuses when a drag is already live or anti_drag
     * is set. An already-active source from a real press wins. Drop the pending
     * — retrying mid-drag would stomp the live gesture. */
    st = &interact->input_state;
    if( tree->anti_drag || st->drag_active )
    {
        tree->pending_drag_pickup = 0;
        return 0;
    }

    idx = UITree_ResolveRef(tree, tree->pending_drag_pickup_ref);
    if( idx < 0 || UITree_NodeOrAncestorDisplayHidden(tree, idx) )
    {
        tree->pending_drag_pickup = 0;
        return 0;
    }

    src = idx;
    /* getDragLayer null → no-op (Client.dragTryPickup). Without a render area
     * the track/list itself must not become a drag source. */
    if( UITree_CompDragRenderAreaUid(tree, src) < 0 &&
        UITree_ClickMaskDragDepth(UITree_CompClickMask(tree, src)) == 0 )
    {
        tree->pending_drag_pickup = 0;
        return 0;
    }

    tree->pending_drag_pickup = 0;
    mx = input->curr.mouse_x;
    my = input->curr.mouse_y;

    st->drag_source_idx = idx;
    st->drag_source_incarnation = UITree_CompIncarnation(tree, src);
    st->drag_source_id = UITree_CompComponentId(tree, src);
    st->drag_pickup_x = pending_x;
    st->drag_pickup_y = pending_y;
    st->drag_click_x = mx;
    st->drag_click_y = my;
    st->drag_duration = 0;
    st->drag_target_id = -1;
    st->drag_target_idx = -1;
    st->drag_target_incarnation = 0;
    st->deferred_click = 0;
    /* Force active immediately: scripted pickup (scrollbar track jump) has
     * already chosen the grab offset; there is no deadzone to wait out. */
    st->drag_active = 1;
    UITree_SetComponentDragActive(tree, idx, 1);
    UITree_CompSetDragVisualTrans(tree, src, (UITree_CompDragBehavior(tree, src) == 1) ? -1 : 128);

    /* Seed visual + clamp via the normal tick path. */
    (void)UITree_InputDragTick(st, tree, ui_host, mx, my, 1);
    interact_drag_push_ondrag(tree, st, out);

    if( torirs_trace_drag() )
    {
        TORIRS_LOG("TORIRS_TRACE_DRAG pickup id=%d pickup_xy=%d,%d held=%d visual_y=%d\n",
            UITree_CompComponentId(tree, src),
            pending_x,
            pending_y,
            left_held,
            UITree_CompDragVisualY(tree, src));
    }

    /* Held is the normal case: `scrollbar_vertical_jump` picks the dragger up
     * with the cursor at its centre and the gesture continues from there
     * (reference setDragSource makes the picked-up widget the live drag
     * source). Only a press already released this frame completes at once. */
    if( !left_held )
    {
        struct UIIntent complete = {
            .component_id = st->drag_source_id,
            .has_drag_target = 1,
            .is_drag_complete = 1,
            .drag_target_id = st->drag_target_id,
            .has_event_mouse = 1,
            .event_mouse_x = 0,
            .event_mouse_y = 0,
        };
        UIIntent_SetHook(tree, &complete, src, UITREE_HOOK_ON_DRAG_COMPLETE);
        intent_bind_node(tree, &complete, idx);
        if( st->drag_target_idx >= 0 && st->drag_target_incarnation != 0 )
        {
            complete.has_drag_target_identity = 1;
            complete.drag_target_node_index = st->drag_target_idx;
            complete.drag_target_node_incarnation = st->drag_target_incarnation;
        }
        if( out->intent_count > 0 )
        {
            complete.event_mouse_x = out->intents[out->intent_count - 1].event_mouse_x;
            complete.event_mouse_y = out->intents[out->intent_count - 1].event_mouse_y;
        }
        intent_push(tree, out, &complete);
        UITree_SetComponentDragActive(tree, idx, 0);
        st->drag_active = 0;
        st->drag_source_idx = -1;
        st->drag_source_incarnation = 0;
        st->drag_source_id = -1;
        st->drag_target_id = -1;
        st->drag_target_idx = -1;
        st->drag_target_incarnation = 0;
    }
    return 1;
}

int
UITree_InteractConsumePendingDragPickup(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int left_held;

    assert(interact);
    assert(tree);
    assert(input);
    assert(out);

    memset(out, 0, sizeof(*out));
    /* 0 is a real filter (public), so the empty state has to be stated. */
    out->chat_button_filter = -1;
    out->hover_com_id = -1;
    out->clicked_com_id = -1;
    out->clicked_node = -1;
    out->minimenu_select = -1;

    left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    (void)interact_drag_consume_pending(interact, tree, ui_host, input, left_held, out);
    return out->intent_count;
}

/* Drag tick while held (deadzone+deadtime); emits onDrag / onDragComplete
 * intents with drag-target and script-space mouse context. */
static void
interact_drag(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    int sb_owns_mouse,
    struct UIInputResult const* ui_result,
    struct UIInteractOut* out)
{
    struct UIInputState* st = &interact->input_state;
    /* Hold, not press-edge or input-level IsDragging: the input layer's 5px
     * deadzone must not gate UITree drag ticks. Scrollbar thumbs use
     * drag_behavior==1 with their own (usually 0) deadzone/deadtime; waiting
     * on IsDragging left on_drag silent while drag_visual still moved once
     * the input threshold finally tripped. Same gate as interact_hold. */
    int left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
    int picked_up = 0;

    if( !sb_owns_mouse )
        picked_up = interact_drag_consume_pending(
            interact, tree, ui_host, input, left_held, out);

    if( !sb_owns_mouse && !picked_up && st->drag_source_idx >= 0 && left_held )
    {
        int drag_ch = UITree_InputDragTick(
            st, tree, ui_host, input->curr.mouse_x, input->curr.mouse_y, 1);
        if( st->drag_active )
            interact_drag_push_ondrag(tree, st, out);
        else if( drag_ch )
            out->need_redraw = 1;
    }

    if( ui_result->drag_ended )
    {
        if( ui_result->drag_source_id >= 0 )
        {
            int32_t const hook_node = hook_node_by_component_id(tree, ui_result->drag_source_id);
            struct UIIntent intent = {
                .component_id = ui_result->drag_source_id,
                .has_drag_target = 1,
                .is_drag_complete = 1,
                .drag_target_id = ui_result->drag_target_id,
            };
            if( hook_node >= 0 )
                UIIntent_SetHook(tree, &intent, hook_node, UITREE_HOOK_ON_DRAG_COMPLETE);
            if( ui_result->drag_source_idx >= 0 &&
                ui_result->drag_source_incarnation != 0 )
            {
                /* Bind the historical identity even if it went stale after
                 * InputUpdate. intent_push must not resolve a rebuilt same-id
                 * node and transfer drag completion to it. */
                intent.has_node_identity = 1;
                intent.node_index = ui_result->drag_source_idx;
                intent.node_incarnation = ui_result->drag_source_incarnation;
                if( (uint32_t)ui_result->drag_source_idx < tree->component_count &&
                    UITree_CompIncarnation(tree, ui_result->drag_source_idx) ==
                        ui_result->drag_source_incarnation )
                {
                    intent.has_event_mouse = 1;
                    (void)drag_event_mouse(
                        tree,
                        ui_result->drag_source_idx,
                        &intent.event_mouse_x,
                        &intent.event_mouse_y);
                }
            }
            if( ui_result->drag_target_idx >= 0 &&
                ui_result->drag_target_incarnation != 0 )
            {
                intent.has_drag_target_identity = 1;
                intent.drag_target_node_index = ui_result->drag_target_idx;
                intent.drag_target_node_incarnation =
                    ui_result->drag_target_incarnation;
            }
            intent_push(tree, out, &intent);
        }
        out->need_redraw = 1;
    }
}

/* onHold/onClickRepeat fire every tick while a widget stays pressed and no drag is active
 * (reference OsrsClient: clickedWidget && isHolding && !isDraggingWidget;
 * holdCtx mouse is relative to the widget's drawn position). Scrollbar arrows
 * hold-scroll through this. */
static void
interact_hold(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct LibToriRS_Input* input,
    int sb_owns_mouse,
    struct UIInteractOut* out)
{
    struct UIInputState* st = &interact->input_state;
    int left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);

    if( sb_owns_mouse || !left_held || st->drag_active )
        return;
    if( st->pressed < 0 || (uint32_t)st->pressed >= tree->component_count )
        return;
    if( UITree_NodeOrAncestorDisplayHidden(tree, st->pressed) )
        return;

    {
        int c = st->pressed;
        int bx = 0, by = 0, bw = 0, bh = 0;
        int offx = 0, offy = 0;
        uint64_t const hooks = UITree_HookMask(tree, c);
        UITree_LayoutGetBounds(tree, c, &bx, &by, &bw, &bh);
        UITree_AccumScrollOffset(tree, st->pressed, &offx, &offy);
        if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_HOLD)) )
        {
            struct UIIntent intent = {
                .component_id = UITree_CompComponentId(tree, c),
                .has_event_mouse = 1,
                .event_mouse_x = input->curr.mouse_x - (bx - offx),
                .event_mouse_y = input->curr.mouse_y - (by - offy),
            };
            UIIntent_SetHook(tree, &intent, c, UITREE_HOOK_ON_HOLD);
            intent_bind_node(tree, &intent, st->pressed);
            intent_push(tree, out, &intent);
            out->need_redraw = 1;
        }
        if( (hooks & UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK_REPEAT)) )
        {
            struct UIIntent intent = {
                .component_id = UITree_CompComponentId(tree, c),
                .has_event_mouse = 1,
                .event_mouse_x = input->curr.mouse_x - (bx - offx),
                .event_mouse_y = input->curr.mouse_y - (by - offy),
            };
            UIIntent_SetHook(tree, &intent, c, UITREE_HOOK_ON_CLICK_REPEAT);
            intent_bind_node(tree, &intent, st->pressed);
            intent_push(tree, out, &intent);
            out->need_redraw = 1;
        }
    }
}

/* onRelease belongs to the widget that received mouse-down, not whatever is
 * under the pointer on mouse-up. It fires after drag completion, too. */
static void
interact_release(
    struct UITree* tree,
    struct LibToriRS_Input* input,
    struct UIInputResult const* ui_result,
    struct UIInteractOut* out)
{
    int32_t idx = ui_result->released_source_idx;
    int c;
    struct UIIntent intent;

    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return;
    c = idx;
    if( UITree_CompFreed(tree, c) || UITree_CompIncarnation(tree, c) != ui_result->released_source_incarnation ||
        UITree_CompComponentId(tree, c) != ui_result->released_source_id ||
        UITree_NodeOrAncestorDisplayHidden(tree, idx) )
        return;
    if( !UITree_HasHook(tree, c, UITREE_HOOK_ON_RELEASE) )
        return;
    memset(&intent, 0, sizeof(intent));
    intent.component_id = UITree_CompComponentId(tree, c);
    UIIntent_SetHook(tree, &intent, c, UITREE_HOOK_ON_RELEASE);
    intent_bind_node(tree, &intent, idx);
    hover_event_coords(
        tree, UITree_CompComponentId(tree, c), input->curr.mouse_x, input->curr.mouse_y, &intent);
    intent_push(tree, out, &intent);
    out->need_redraw = 1;
}

static void
interact_hover(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    int pointer_owned,
    struct UIInteractOut* out)
{
    int mx = input->curr.mouse_x;
    int my = input->curr.mouse_y;
    int exact_changed;

    (void)now_ms;

    /* The host is load-bearing, not optional: without it the hover walk cannot
     * ask which sidebar tab is selected, so it descends into EVERY tab's
     * subtree. Because the walk is last-match-wins (reference
     * addComponentOptions), components from tabs that are not even on screen
     * then override the visible ones — which showed up as stat cells having a
     * hover box a few pixels tall. */
    /* An overlay above the tree owns this point, so nothing under it is
     * hovered. Run the walk anyway -- with no hit -- rather than returning
     * early: the component that WAS hovered has an onMouseLeave owed to it,
     * and skipping the pass would leave it lit under the panel. */
    interact->hover_com_id =
        pointer_owned ? -1
                      : UITree_FindHoveredComponentIdForRegion(
                            tree, ui_host, -1, mx, my, 0, 0, UITREE_LAYOUT_ROOT_W,
                            UITREE_LAYOUT_ROOT_H);

    interact->hover_node_index = -1;
    interact->hover_node_incarnation = 0;
    if( interact->hover_com_id >= 0 )
    {
        int32_t const idx = UITree_FindByComponentId(tree, interact->hover_com_id);
        if( idx >= 0 && (uint32_t)idx < tree->component_count &&
            !UITree_CompFreed(tree, idx) &&
            !UITree_NodeOrAncestorDisplayHidden(tree, idx) )
        {
            interact->hover_node_index = idx;
            interact->hover_node_incarnation = UITree_CompIncarnation(tree, idx);
        }
    }

    exact_changed = interact->hover_com_id != interact->prev_hover_com_id ||
                    interact->hover_node_index != interact->prev_hover_node_index ||
                    interact->hover_node_incarnation != interact->prev_hover_node_incarnation;
    if( exact_changed )
    {
        int32_t const prev = interact->prev_hover_node_index;
        if( interact->prev_hover_com_id >= 0 && prev >= 0 &&
            (uint32_t)prev < tree->component_count && !UITree_CompFreed(tree, prev) &&
            UITree_CompIncarnation(tree, prev) == interact->prev_hover_node_incarnation &&
            UITree_CompComponentId(tree, prev) == interact->prev_hover_com_id &&
            !UITree_NodeOrAncestorDisplayHidden(tree, prev) )
        {
            struct UIIntent intent = {
                .component_id = interact->prev_hover_com_id,
            };
            UIIntent_SetHook(tree, &intent, prev, UITREE_HOOK_ON_MOUSE_LEAVE);
            intent_bind_node(tree, &intent, prev);
            hover_event_coords_node(tree, prev, mx, my, &intent);
            intent_push(tree, out, &intent);
        }
        if( interact->hover_com_id >= 0 && interact->hover_node_index >= 0 )
        {
            int32_t const curr = interact->hover_node_index;
            struct UIIntent intent = {
                .component_id = interact->hover_com_id,
            };
            UIIntent_SetHook(tree, &intent, curr, UITREE_HOOK_ON_MOUSE_OVER);
            intent_bind_node(tree, &intent, curr);
            hover_event_coords_node(tree, curr, mx, my, &intent);
            intent_push(tree, out, &intent);
        }
        interact->prev_hover_com_id = interact->hover_com_id;
        interact->prev_hover_node_index = interact->hover_node_index;
        interact->prev_hover_node_incarnation = interact->hover_node_incarnation;
        out->need_redraw = 1;
    }

    /* onMouseRepeat fires for the still-hovered component once per client
     * cycle (reference gates on cycleCntr; 20ms game tick). Keyed on the cycle
     * the app is in, NOT on elapsed milliseconds — see client_cycle in the
     * header for why the difference is visible. */
    if( interact->hover_com_id >= 0 && interact->hover_node_index >= 0 &&
        interact->client_cycle != interact->last_repeat_cycle )
    {
        int32_t const curr = interact->hover_node_index;
        interact->last_repeat_cycle = interact->client_cycle;
        if( UITree_HasHook(tree, curr, UITREE_HOOK_ON_MOUSE_REPEAT) )
        {
            struct UIIntent intent = {
                .component_id = interact->hover_com_id,
            };
            UIIntent_SetHook(tree, &intent, curr, UITREE_HOOK_ON_MOUSE_REPEAT);
            intent_bind_node(tree, &intent, curr);
            hover_event_coords_node(tree, curr, mx, my, &intent);
            intent_push(tree, out, &intent);
        }
    }

    out->hover_com_id = interact->hover_com_id;
}

/** Rows a second the held finger scrolls at, against the window's edge. */
#define UI_MINIMENU_EDGE_ROWS_PER_SEC 10
/** Rows one wheel notch scrolls. */
#define UI_MINIMENU_WHEEL_ROWS 3

/*
 * A popup taller than the screen (UIMinimenu_ShowAt cuts it to the viewport)
 * scrolls its rows. Returns 1 when a touch swipe owns this frame -- nothing
 * under the finger is hovered or pressed -- and 0 to let the popup's ordinary
 * hover / select / close run on the rows where they now are.
 *
 *  wheel   a notch moves UI_MINIMENU_WHEEL_ROWS rows; a trackpad its own
 *          pixels. Taken from the input so the chat under the popup does not
 *          scroll with it. A wheel while a finger is down is a pinch, not a
 *          scroll, and is left alone.
 *  swipe   the touch layer's one-finger drag on the popup: a left press that
 *          is not also a release (a tap arrives as both at once), while a
 *          finger is down. The rows follow the finger 1:1 from where it
 *          landed, and the release selects nothing.
 *  edge    the long press that opened the popup, still down and sliding over
 *          the rows, held within a row of the window's top or bottom.
 *
 * A popup that fits never moves (ScrollBy clamps to 0), but a swipe on it is
 * still a swipe: a drag is never a press, here as everywhere on touch.
 */
static int
interact_minimenu_scroll(
    struct UIInteraction* interact,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    struct UIMinimenu* menu = &interact->minimenu;
    int const mx = input->curr.mouse_x;
    int const my = input->curr.mouse_y;
    int const stride = menu->layout.row_stride > 0 ? menu->layout.row_stride : 1;
    int const left_down = LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT);
    int const left_click = LibToriRS_Input_IsClick(input, TORIRSM_LEFT);

    if( !interact->mm_anchor_set )
    {
        interact->mm_anchor_set = 1;
        interact->mm_anchor_y = my;
        interact->mm_hold = input->touch_down ? 1 : 0;
        interact->mm_edge_armed = 0;
    }
    if( left_down || left_click )
        interact->mm_hold = 0;

    if( interact->mm_swipe )
    {
        if( !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
        {
            /* The finger lifted: the release is the swipe's, not a press. */
            interact->mm_swipe = 0;
            return 1;
        }
        if( UIMinimenu_ScrollBy(
                menu,
                interact->mm_swipe_start_scroll - (my - interact->mm_swipe_press_y) -
                    menu->scroll_y) )
            out->need_redraw = 1;
        if( menu->hovered_option != -1 )
        {
            menu->hovered_option = -1;
            out->need_redraw = 1;
        }
        return 1;
    }

    if( input->touch_down && left_down && !left_click )
    {
        int const px = input->press_origin_x[TORIRSM_LEFT];
        int const py = input->press_origin_y[TORIRSM_LEFT];
        if( px >= menu->x && px < menu->x + menu->width && py >= menu->y &&
            py < menu->y + menu->height )
        {
            interact->mm_swipe = 1;
            interact->mm_swipe_press_y = py;
            interact->mm_swipe_start_scroll = menu->scroll_y;
            if( UIMinimenu_ScrollBy(menu, -(my - py)) )
                out->need_redraw = 1;
            if( menu->hovered_option != -1 )
            {
                menu->hovered_option = -1;
                out->need_redraw = 1;
            }
            return 1;
        }
    }

    if( UIMinimenu_ScrollMax(menu) <= 0 )
        return 0;

    if( !input->touch_down &&
        (input->curr.mouse_wheel_y != 0 || input->curr.scroll_dy != 0.0f) )
    {
        int dy;
        if( input->curr.scroll_trackpad && input->curr.scroll_dy != 0.0f )
            dy = -(int)input->curr.scroll_dy;
        else
            dy = -input->curr.mouse_wheel_y * UI_MINIMENU_WHEEL_ROWS * stride;
        if( UIMinimenu_ScrollBy(menu, dy) )
            out->need_redraw = 1;
        input->curr.mouse_wheel_y = 0;
        input->curr.scroll_dx = 0.0f;
        input->curr.scroll_dy = 0.0f;
        out->wheel_consumed = 1;
    }

    if( interact->mm_hold && !LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) &&
        mx > menu->x && mx < menu->x + menu->width )
    {
        int rows_top;
        int rows_bottom;
        int dy = 0;

        if( my - interact->mm_anchor_y >= stride || interact->mm_anchor_y - my >= stride )
            interact->mm_edge_armed = 1;
        UIMinimenu_RowsWindow(menu, &rows_top, &rows_bottom);
        if( interact->mm_edge_armed )
        {
            uint64_t dt = input->curr.time > input->prev.time
                              ? input->curr.time - input->prev.time
                              : 0;
            int step;
            if( dt > 100 )
                dt = 100;
            step = (int)((uint64_t)stride * UI_MINIMENU_EDGE_ROWS_PER_SEC * dt / 1000);
            if( step < 1 )
                step = 1;
            if( my >= rows_bottom - stride )
                dy = step;
            else if( my < rows_top + stride )
                dy = -step;
        }
        if( dy != 0 && UIMinimenu_ScrollBy(menu, dy) )
            out->need_redraw = 1;
    }
    return 0;
}

/*
 * Right-click minimenu gesture (reference choose-option): while the popup is
 * visible it owns the mouse completely — rows select on MOUSEDOWN (either
 * button), pressing outside closes (and a right press reopens at the new
 * point), and no other interaction runs. When no menu is open, a right press
 * asks the app to build + show one. Returns 1 while the menu owns the mouse.
 */
static int
interact_minimenu(
    struct UIInteraction* interact,
    struct LibToriRS_Input* input,
    int pointer_owned,
    struct UIInteractOut* out)
{
    struct UIMinimenu* menu = &interact->minimenu;

    if( !menu->visible )
    {
        interact->mm_swipe = 0;
        interact->mm_anchor_set = 0;
        interact->mm_hold = 0;
        interact->mm_edge_armed = 0;
        /* A left press the popup never saw starts a fresh gesture: drop any
         * stale latch so a swallowed press whose release went missing (focus
         * loss, drag) cannot eat this click. */
        if( LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) )
            interact->swallow_left_click = 0;
        /* No menu for a right press an overlay owns: the rows would describe
         * whatever the panel is drawn over. */
        if( !pointer_owned && LibToriRS_Input_IsMouseDown(input, TORIRSM_RIGHT) )
        {
            out->right_click = 1;
            /* Where the button went down, not where the pointer is by the end of the
             * frame (class497.mousePressed keeps it, client.method1893 opens there). */
            out->right_click_x = input->press_origin_x[TORIRSM_RIGHT];
            out->right_click_y = input->press_origin_y[TORIRSM_RIGHT];
        }
        return 0;
    }

    /* Keep ownership observable after a selected option synchronously hides
     * the menu in the app. App-level gestures also poll the raw input state,
     * so visibility alone cannot stop this press propagating to them. */
    out->minimenu_consumed_pointer = 1;

    if( interact_minimenu_scroll(interact, input, out) )
        return 1;

    if( UIMinimenu_UpdateHover(menu, input->curr.mouse_x, input->curr.mouse_y) )
        out->need_redraw = 1;

    {
        int const left_down = LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT);
        int const right_down = LibToriRS_Input_IsMouseDown(input, TORIRSM_RIGHT);
        if( left_down || right_down )
        {
            int const mx = input->curr.mouse_x;
            int const my = input->curr.mouse_y;
            int const hit = UIMinimenu_HitOption(menu, mx, my);
            /* Whatever this press does — select, close, or bounce off chrome —
             * the popup consumed it, so its release belongs to the popup too. */
            if( left_down )
                interact->swallow_left_click = 1;
            if( hit >= 0 )
            {
                /* App dispatches, then hides. */
                out->minimenu_select = hit;
            }
            else if( hit == -2 )
            {
                UIMinimenu_Hide(menu);
                /* A right press reopens a new popup this same frame: its
                 * scroll gestures start over. */
                interact->mm_anchor_set = 0;
                interact->mm_hold = 0;
                out->minimenu_closed = 1;
                out->need_redraw = 1;
                if( right_down )
                {
                    out->right_click = 1;
                    out->right_click_x = input->press_origin_x[TORIRSM_RIGHT];
                    out->right_click_y = input->press_origin_y[TORIRSM_RIGHT];
                }
            }
            /* hit == -1: chrome / close margin — swallow the press. */
        }
        else if(
            UIMinimenu_HitOption(menu, input->curr.mouse_x, input->curr.mouse_y) == -2 )
        {
            /* Reference close-on-leave (Client.ts:8559): the menu rect plus a
             * 10px margin is a hover deadzone — moving the mouse beyond it
             * dismisses the popup without a click. Only on press-less frames;
             * a press that lands outside goes through the branch above so its
             * swallow/reopen semantics stay intact. */
            UIMinimenu_Hide(menu);
            out->minimenu_closed = 1;
            out->need_redraw = 1;
        }
    }
    return 1;
}

static void
interact_click(
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    struct UIInputResult const* ui_result,
    struct UIInteractOut* out)
{
    enum UITreeHookKind click_kind = UITREE_HOOK_NONE;
    int hook_com_id = -1;
    int32_t hook_node_index = -1;
    int32_t ihit;
    int click_x;
    int click_y;

    if( ui_result->clicked < 0 || (uint32_t)ui_result->clicked >= tree->component_count )
        return;

    /* Press-edge clicks happen before last_click_* is written (that is set on
     * release). Use the live pointer so hit re-tests and chrome gestures land
     * on the press position. */
    if( ui_result->press_click )
    {
        click_x = input->curr.mouse_x;
        click_y = input->curr.mouse_y;
    }
    else
    {
        click_x = input->last_click_x[TORIRSM_LEFT];
        click_y = input->last_click_y[TORIRSM_LEFT];
    }
    ihit = UITree_HitTestInteractive(tree, ui_host, click_x, click_y);

    /* Gameframe chrome gestures resolve here, before hooks: a click on a tab
     * icon (or its redstone) switches the sidebar tab (reference tab hit-boxes
     * in gameLoop; ours come from the INI layout), and a privacy-bar button
     * cycles its chat filter mode. Both consume the click. */
    if( ihit >= 0 && (uint32_t)ihit < tree->component_count && ui_host )
    {
        int tabno = -1;
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_TAB_ICONS )
            tabno = UITree_CompTabIcon(tree, ihit)->tabno;
        else if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_REDSTONE_TAB )
            tabno = UITree_CompRedstoneTab(tree, ihit)->tabno;
        if( tabno >= 0 )
        {
            struct UITreeHostRequest enabled_req = {
                .kind = UITREE_HOST_GET_TAB_ENABLED,
                .u.tab_enabled.tabno = tabno,
            };
            if( UITree_Host(ui_host, &enabled_req) )
            {
                struct UITreeHostRequest set_req = {
                    .kind = UITREE_HOST_SET_SELECTED_TAB,
                    .u.set_selected_tab.tabno = tabno,
                };
                UITree_Host(ui_host, &set_req);
                out->need_redraw = 1;
            }
            return;
        }
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_CHAT_BUTTON )
        {
            /* Reported, not cycled. @see UITreeInteractOut::chat_button_filter
             * -- a plugin layout may own this rectangle, and a filter cycled
             * here is one nothing downstream can put back. */
            out->chat_button_filter = (int)UITree_ChatButton(tree, ihit)->filter;
            out->need_redraw = 1;
            return;
        }
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_LOGIN_TOGGLE )
        {
            /* Same dispatch as the button below -- the action is resolved on
             * the node and the host owns what it changes. */
            struct UITreeHostRequest action_req = {
                .kind = UITREE_HOST_TITLE_ACTION,
                .u.title_action.action = UITree_CompLoginToggle(tree, ihit)->action,
            };
            UITree_Host(ui_host, &action_req);
            out->need_redraw = 1;
            return;
        }
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_LOGIN_BUTTON )
        {
            /* Dispatched here rather than reported like the chat button: the
             * title screen has no plugin layer that could own this rectangle,
             * and the action is already resolved on the node. The hit box is
             * the node's own layout box, which is what keeps click and draw
             * from drifting -- both references compute the two from different
             * origins and only agree by arithmetic coincidence. */
            struct UITreeHostRequest action_req = {
                .kind = UITREE_HOST_TITLE_ACTION,
                .u.title_action.action = UITree_CompLoginButton(tree, ihit)->action,
                .u.title_action.index = UITree_CompLoginButton(tree, ihit)->index,
            };
            UITree_Host(ui_host, &action_req);
            out->need_redraw = 1;
            return;
        }
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_LOGIN_INPUT )
        {
            /* Click-to-focus. The reference tests only the y band and never
             * the x, so a click anywhere on the row lands -- reproduced by
             * making the row's own box the target. */
            struct UITreeHostRequest action_req = {
                .kind = UITREE_HOST_TITLE_ACTION,
                .u.title_action.action = UITree_LoginInput(tree, ihit)->field == 1
                                             ? UITREE_TITLE_ACTION_FOCUS_PASSWORD
                                             : UITREE_TITLE_ACTION_FOCUS_USERNAME,
            };
            UITree_Host(ui_host, &action_req);
            out->need_redraw = 1;
            return;
        }
        if( UITree_CompType(tree, ihit) == UIELEM_BUILTIN_MINIMAP )
        {
            /* Minimap click-to-walk: the widget has no component id, so it
             * cannot travel through clicked_com_id; report it as a chrome
             * gesture and let the app do the tile math. */
            out->minimap_click = 1;
            out->minimap_click_x = click_x;
            out->minimap_click_y = click_y;
            out->need_redraw = 1;
            return;
        }
    }

    /* Prefer interactive hit so clickMask targets beat decorative overlays. */
    if( ihit >= 0 && (uint32_t)ihit < tree->component_count )
        click_kind = resolve_click_hook(tree, ihit, &hook_com_id, &hook_node_index);
    if( click_kind == UITREE_HOOK_NONE )
        click_kind = resolve_click_hook(
            tree, ui_result->clicked, &hook_com_id, &hook_node_index);

    out->clicked_com_id =
        hook_com_id >= 0 ? hook_com_id
        : (ihit >= 0 && (uint32_t)ihit < tree->component_count
               ? UITree_CompComponentId(tree, ihit)
               : UITree_CompComponentId(tree, ui_result->clicked));
    out->clicked_node = hook_com_id >= 0 && hook_node_index >= 0 ? hook_node_index
        : (ihit >= 0 && (uint32_t)ihit < tree->component_count ? ihit : ui_result->clicked);
    out->clicked_incarnation = out->clicked_node >= 0 ? UITree_CompIncarnation(tree, out->clicked_node) : 0;
    out->clicked_x = click_x;
    out->clicked_y = click_y;

    {
        struct UIIntent intent = {
            .component_id = hook_com_id,
            .is_click = 1,
        };
        if( click_kind != UITREE_HOOK_NONE )
            UIIntent_SetHook(tree, &intent, hook_node_index, click_kind);
        intent_bind_node(tree, &intent, hook_node_index);
        /* onClick event_mouse is relative to the component whose hook is
         * dispatched, just like hover/repeat. Slider tracks consume that value
         * directly to turn the click position into a percentage; leaving it
         * unset reused the host's previous event coordinates and made the
         * thumb jump somewhere unrelated to the pointer. */
        if( hook_com_id >= 0 )
            hover_event_coords(tree, hook_com_id, click_x, click_y, &intent);
        intent_push(tree, out, &intent);
    }
    out->need_redraw = 1;
}

/* Does this key event trigger the binding in `slot`?
 *
 * A binding stores up to five (keychar, keycode) alternatives, and an event
 * carries exactly one of the two forms, so compare against whichever the event
 * actually has. */
static int
opkey_slot_matches(
    struct UITreeOpKeyBinding const* slot,
    struct LibToriRS_KeyEvent const* event,
    struct LibToriRS_Input const* input)
{
    assert(slot);
    assert(event);
    assert(input);
    if( !slot->bound )
        return 0;
    /* SETOPKEYIGNOREHELD: fire once per physical press, ignoring OS repeat. */
    if( slot->ignore_held && event->is_repeat )
        return 0;
    if( event->key_typed < 0 )
        return 0;
    for( int i = 0; i < slot->pair_count; i++ )
    {
        int const mods = slot->key_mods[i];
        int const alt = input->osrs_key_held[TORIRS_OSRSKEY_ALT] != 0;
        int const ctrl = input->osrs_key_held[TORIRS_OSRSKEY_CTRL] != 0;
        int const shift = input->osrs_key_held[TORIRS_OSRSKEY_SHIFT] != 0;

        if( slot->key_codes[i] != event->key_typed )
            continue;
        /* The deob's flag tests, in its order (class415.java op-key block). */
        if( mods == 0 )
            return 1;
        if( (mods & 0x8) && (alt || ctrl || shift) )
            continue;
        if( (mods & 0x2) && !alt )
            continue;
        if( (mods & 0x1) && !ctrl )
            continue;
        if( (mods & 0x4) && !shift )
            continue;
        return 1;
    }
    return 0;
}

/* Op-key bindings: fire a component's op as if it had been picked from the
 * menu -- the rev-239 deob's op-key block (class415.java, before line 560:
 * key code pressed + modifier flags -> method3750 -> method3476, the on_op
 * listener and then IF_BUTTON when the op is armed). The intent carries the
 * op index and is_op_key, and the dispatcher sends the armed op
 * (app_cs2_send_widget_op). */
static void
interact_op_keys(
    struct UITree* tree,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int oi;

    for( oi = 0; oi < tree->opkeys.count; oi++ )
    {
        int32_t idx = tree->opkeys.slots[oi];
        int node;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        node = idx;
        if( UITree_CompFreed(tree, node) || UITree_CompComponentId(tree, node) < 0 || !UITree_HasOpKeys(tree, node) )
            continue;
        if( !opkey_component_eligible(tree, idx) )
            continue;
        /* No on_op is no reason to skip: the deob's match (class415, op keys:
         * method3750 -> method3476) runs the listener if there is one and
         * sends the armed op either way. */
        if( UITree_ComponentOrAncestorDisplayHidden(tree, UITree_CompComponentId(tree, node)) )
            continue;

        for( int ev = 0; ev < input->key_event_count; ev++ )
        {
            for( int slot = 0; slot < UITREE_OPKEY_SLOTS; slot++ )
            {
                struct UITreeOpKeyBinding binding;
                (void)UITree_OpKeySlot(tree, node, slot, &binding);
                if( !opkey_slot_matches(&binding, &input->key_events[ev], input) )
                    continue;
                {
                    struct UIIntent intent = {
                        .component_id = UITree_CompComponentId(tree, node),
                        .op_index = slot + 1,
                        .is_op_key = 1,
                    };
                    UIIntent_SetHook(tree, &intent, node, UITREE_HOOK_ON_OP);
                    intent_bind_node(tree, &intent, idx);
                    intent_push(tree, out, &intent);
                    out->need_redraw = 1;
                }
                break; /* one op per component per event */
            }
        }
    }
}

/* Keyboard. The reference dispatches keys LAST, at the tail of handleUiInput
 * after all mouse handling, broadcasting every event to every visible onKey
 * handler. Emits component ids plus snapshotted screen origins rather than
 * UIIntents -- see UI_KEY_TARGET_MAX in uitree_interact.h for why. */
static void
interact_keys(
    struct UITree* tree,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    int target_count;
    int event_count;
    int code;

    assert(tree);
    assert(input);
    assert(out);

    /* A key-UP produces no typed event, so key_event_count alone cannot gate
     * this: the release edges have to be scanned too or on_key_up never fires
     * (shift-drop would latch on at the first press and never come off). */
    for( code = 0; code < TORIRS_OSRSKEY_COUNT; code++ )
    {
        if( input->osrs_key_pressed[code] && out->key_down_count < LIBTORIRS_KEY_EVENT_MAX )
            out->key_down_codes[out->key_down_count++] = code;
        if( input->osrs_key_released[code] && out->key_up_count < LIBTORIRS_KEY_EVENT_MAX )
            out->key_up_codes[out->key_up_count++] = code;
    }

    if( input->key_event_count <= 0 && out->key_down_count <= 0 && out->key_up_count <= 0 )
        return;

    /* Op-key bindings resolve to on_op intents, so they run through the normal
     * intent list rather than the key broadcast below. */
    interact_op_keys(tree, input, out);

    target_count = collect_key_targets(tree, out->key_targets, UI_KEY_TARGET_MAX);
    if( target_count <= 0 )
    {
        out->key_down_count = 0;
        out->key_up_count = 0;
        return;
    }

    event_count = input->key_event_count;
    if( event_count > LIBTORIRS_KEY_EVENT_MAX )
        event_count = LIBTORIRS_KEY_EVENT_MAX;

    out->key_target_count = target_count;
    out->key_event_count = event_count;
    memcpy(out->key_events, input->key_events, (size_t)event_count * sizeof(out->key_events[0]));
    out->key_mouse_x = input->curr.mouse_x;
    out->key_mouse_y = input->curr.mouse_y;
    out->need_redraw = 1;
}

static void
interact_cancel_external_left_capture(
    struct UIInteraction* interact,
    struct UITree* tree)
{
    struct UIInputState* state = &interact->input_state;

    /* Retire only render state still owned by the saved exact occupant. */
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
    state->drag_pickup_x = 0;
    state->drag_pickup_y = 0;
    state->drag_click_x = 0;
    state->drag_click_y = 0;
    state->drag_duration = 0;
    state->deferred_click = 0;
    state->release_click_suppressed = 0;
    state->cancelled_press = 0;
    state->thresholds_set = 0;
    interact->sb_dragging = 0;
    interact->sb_arrow_held = 0;
    interact->sb_press_cancelled = 0;
    interact->ts_layer = -1;
    interact->ts_incarnation = 0;
    interact->ts_press_cancelled = 0;
    /* cc_dragpickup is meaningful only for the press whose native hook staged
     * it; an externally owned press cannot inherit an older pending pickup. */
    tree->pending_drag_pickup = 0;
}

void
UITree_InteractFrameWithPointerOwner(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    int left_pointer_captured,
    int pointer_owned,
    struct UIInteractOut* out)
{
    struct UIInputResult ui_result;
    int sb_owns_mouse;
    int swallow_click;

    assert(interact);
    assert(tree);
    assert(input);
    assert(out);

    memset(out, 0, sizeof(*out));
    /* 0 is a real filter (public), so the empty state has to be stated. */
    out->chat_button_filter = -1;
    out->hover_com_id = -1;
    out->clicked_com_id = -1;
    out->clicked_node = -1;
    out->minimenu_select = -1;

    /* A popup normally freezes the tree input bridge, but display:none is a
     * structural transition rather than pointer motion. Cancel an underlying
     * gesture even while the popup owns the frame so it cannot resume against
     * a replacement after the popup closes. */
    (void)UITree_InputCancelDisplayHidden(&interact->input_state, tree);
    interact_cancel_hidden_scrollbar_capture(interact, tree, input);
    interact_cancel_hidden_touch_capture(interact, tree);

    /* An open minimenu owns the whole pointer: no scrollbars, drags, hover, or
     * clicks reach the tree until it closes (reference choose-option). */
    if( interact_minimenu(interact, input, pointer_owned, out) )
    {
        /* The pointer alone: a chat line is typed on (class415, where class74.method2590 clears only
         * what is said of the mouse; the op keys at :433 and onKey at :1096 ask for no menu). */
        interact_keys(tree, input, out);
        return;
    }

    /*
     * An overlay drawn above the tree owns this pointer position outright --
     * a chrome window rasterised into the same canvas, say. Stronger than the
     * capture below: there the surface owns the PRESS and the tree still
     * hovers and scrolls under it, here nothing about the pointer reaches the
     * tree at all. Keys stay live; they are not aimed with the mouse.
     */
    if( pointer_owned )
    {
        interact_cancel_external_left_capture(interact, tree);
        out->cancelled_pointer_click = 1;
        interact_hover(interact, tree, ui_host, input, now_ms, 1, out);
        interact_keys(tree, input, out);
        return;
    }

    if( left_pointer_captured )
    {
        /* The external hit surface owns the complete physical press. Keep
         * hover/wheel/keys (and the right-click request above) live, while no
         * native left gesture is allowed to survive or begin underneath it. */
        interact_cancel_external_left_capture(interact, tree);
        out->cancelled_pointer_click = 1;
        interact_wheel(tree, input, out);
        interact_hover(interact, tree, ui_host, input, now_ms, 0, out);
        interact_keys(tree, input, out);
        return;
    }

    /* The popup closed on the press edge of a click it consumed; this is the
     * matching release. Retire the latch and let nothing downstream treat it
     * as a click — the action already ran on the press. */
    swallow_click =
        interact->swallow_left_click && LibToriRS_Input_IsClick(input, TORIRSM_LEFT);
    if( swallow_click )
        interact->swallow_left_click = 0;
    if( swallow_click )
        out->cancelled_pointer_click = 1;

    sb_owns_mouse = interact_scrollbars(interact, tree, ui_host, input, out);
    if( !sb_owns_mouse )
        sb_owns_mouse = interact_touch_scroll(interact, tree, ui_host, input, out);

    /* While a scrollbar (or a swiping finger) owns the mouse, keep the generic
     * hover/click/drag path from seeing this press at all. */
    if( sb_owns_mouse )
    {
        memset(&ui_result, 0, sizeof(ui_result));
        ui_result.hovered = interact->input_state.hovered;
        ui_result.prev_hovered = interact->input_state.hovered;
        ui_result.clicked = -1;
        ui_result.drag_source_idx = -1;
        ui_result.drag_source_id = -1;
        ui_result.drag_target_id = -1;
        ui_result.drag_target_idx = -1;
        ui_result.drag_target_incarnation = 0;
        ui_result.released_source_idx = -1;
        ui_result.released_source_id = -1;
    }
    else
        ui_result = bridge_input_to_uitree(&interact->input_state, tree, ui_host, input);

    if( ui_result.cancelled_press )
        out->cancelled_pointer_click = 1;

    /* Keep ownership of a cancelled physical press through mouse-up. The
     * target itself is already gone from the gesture state; this latch only
     * prevents the exposed plugin/world layer from receiving its tail. */
    if( ui_result.cancelled_press &&
        LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
        interact->swallow_left_click = 1;

    /* A component action may synchronously remount or close the interface on
     * its press edge.  Its matching release must remain owned by that UI
     * gesture even when the component no longer exists by then; otherwise the
     * release falls through as a fresh world click. Only while the button is
     * still held: a release that arrived in this same frame (a finger's tap)
     * was already the matching one, and a latch left armed would swallow the
     * NEXT tap instead. */
    if( ui_result.press_click && LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
        interact->swallow_left_click = 1;

    interact_wheel(tree, input, out);
    interact_drag(interact, tree, ui_host, input, sb_owns_mouse, &ui_result, out);
    interact_release(tree, input, &ui_result, out);
    interact_hold(interact, tree, input, sb_owns_mouse, out);
    interact_hover(interact, tree, ui_host, input, now_ms, 0, out);
    if( !swallow_click )
        interact_click(tree, ui_host, input, &ui_result, out);
    interact_keys(tree, input, out);

    /* Left click that hit no component at all: pass-through elements (the
     * world viewport) sit under it, so the app runs its world hittest. The
     * minimenu early-return above already swallows clicks while a menu is
     * open, and scrollbar ownership zeroes ui_result.
     *
     * drag_ended is the *UITree* drag machine, not the input layer's 5px
     * pointer deadzone: a widget that was actually picked up and dropped owns
     * its release, so letting go of a dragged scrollbar/item over the viewport
     * must not also walk there. The input deadzone deliberately no longer
     * speaks to this (see LibToriRS_Input_PushMouseUp) — a click made while the
     * hand is still moving is a click. */
    if( !sb_owns_mouse && !swallow_click && !ui_result.cancelled_press &&
        !ui_result.drag_ended && ui_result.clicked < 0 &&
        LibToriRS_Input_IsClick(input, TORIRSM_LEFT) )
    {
        out->left_click_miss = 1;
        out->left_click_miss_x = input->last_click_x[TORIRSM_LEFT];
        out->left_click_miss_y = input->last_click_y[TORIRSM_LEFT];
    }
}

void
UITree_InteractFrameWithPointerCapture(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    int left_pointer_captured,
    struct UIInteractOut* out)
{
    UITree_InteractFrameWithPointerOwner(
        interact, tree, ui_host, input, now_ms, left_pointer_captured, 0, out);
}

void
UITree_InteractFrame(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* ui_host,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    struct UIInteractOut* out)
{
    UITree_InteractFrameWithPointerOwner(
        interact, tree, ui_host, input, now_ms, 0, 0, out);
}
