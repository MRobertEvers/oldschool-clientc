#ifndef SRC_UITREE_INPUT_H
#define SRC_UITREE_INPUT_H

#include "uitree.h"
#include "uitree_host.h"
#include "uitree_scroll.h"

#include <stdbool.h>
#include <stdint.h>

struct UIInputState
{
    int32_t hovered;
    int32_t pressed;
    /** Exact array occupant which received mouse-down. Component ids and
     * array slots are both reused by CC_DELETEALL/CC_CREATE. */
    uint64_t pressed_incarnation;
    /** Drag gesture (TS OsrsClient widget drag). */
    int drag_active;
    int32_t drag_source_idx;
    uint64_t drag_source_incarnation;
    int drag_source_id;
    int drag_target_id;
    int32_t drag_target_idx;
    uint64_t drag_target_incarnation;
    int drag_pickup_x;
    int drag_pickup_y;
    int drag_click_x;
    int drag_click_y;
    int drag_duration;
    int deferred_click; /* 1 = fire click on mouseup if drag never started */
    /* Non-draggable press already fired result.clicked (Jagex/xrsps onclick on
     * mousedown). Suppress the matching release so on_click runs once. */
    int release_click_suppressed;
    /* The widget which owned the current physical press became effectively
     * display:none.  Its UI ownership is cancelled immediately, but the
     * release still belongs to that cancelled gesture and must not fall
     * through to the world or a newly exposed widget. */
    int cancelled_press;
    int thresholds_set;
};

enum UIInputEventKind
{
    UI_INPUT_MOVE = 0,
    UI_INPUT_DOWN,
    UI_INPUT_UP,
};

struct UIInputEvent
{
    enum UIInputEventKind kind;
    int x;
    int y;
    int button;
};

struct UIInputResult
{
    int32_t hovered;
    int32_t prev_hovered;
    int32_t clicked;
    bool hover_changed;
    int drag_started;
    int drag_moved;
    int drag_ended;
    int32_t drag_source_idx;
    uint64_t drag_source_incarnation;
    int drag_source_id;
    int drag_target_id;
    int32_t drag_target_idx;
    uint64_t drag_target_incarnation;
    int deferred_click_fired;
    /** Widget that owned this frame's mouse-up, even when the release was not
     * also a click (pointer moved away or a drag completed). */
    int32_t released_source_idx;
    uint64_t released_source_incarnation;
    int released_source_id;
    /* 1 = clicked was armed on the press edge (non-draggable). interact_click
     * must use the current pointer, not last_click_* (set only on release). */
    int press_click;
    /** This event belongs to a press whose target disappeared under an
     * effective display:none transition. No widget hook or world click may be
     * synthesized from it. */
    int cancelled_press;
};

bool
UITree_PointInComponent(
    struct UITreeElemPosition const* position,
    int px,
    int py);

int32_t
UITree_HitTestRecursive(
    struct UITree const* tree,
    int32_t node_index,
    int px,
    int py);

int32_t
UITree_HitTest(
    struct UITree const* tree,
    int px,
    int py);

bool
UITree_ComponentIsPassThrough(
    struct UITree const* tree,
    struct UITreeComponent const* component,
    struct UITreeHost const* host);

int32_t
UITree_HitTestInteractive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py);

/**
 * Does the interface stop input reaching the world at this point?
 *
 * This is the reference's `isPointOverWidget` — "should the UI consume a world
 * click here" — and it is a *different* question from
 * `UITree_HitTestInteractive`, which asks "is there a widget that wants the
 * click". A bank's dark background wants nothing and must still swallow the
 * click, the hover text and the wheel; a hovered chat line wants the click and
 * must not swallow the wheel. Gating the world on the interactive hit alone is
 * why "Walk here" appeared over an open bank and why scrolling the bank's item
 * pane also zoomed the camera behind it.
 *
 * Two things block: a `noClickThrough` layer covering the point, and the root
 * of any mounted sub-interface. The latter is deliberately independent of the
 * mount type and of click hooks/menu ops: visible, actionless panel space still
 * belongs to the interface and must not leak a click to the world underneath.
 */
int
UITree_PointBlocksWorld(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py);

/**
 * Both of the above, from ONE tree collection.
 *
 * The world gate asks them back to back at the same point, and on the plugin
 * path (any widget anchor at all -> UITree_FrameHasDepth) each one is a whole
 * ordered walk of the tree. Sharing the collection is free: the two answers are
 * independent reductions of the same event list, and both entry points remain
 * for the callers that want only one.
 *
 * `*out_blocks_world` gets UITree_PointBlocksWorld's answer, `*out_interactive_hit`
 * UITree_HitTestInteractive's (a node index, or -1).
 */
void
UITree_PointQuery(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int* out_blocks_world,
    int32_t* out_interactive_hit);

/**
 * Collect every menu-relevant node under (px,py), TOP-MOST FIRST: interactive
 * nodes plus RS_INV/RS_INV_TEXT grids (whose rows come from inventory slots).
 * Applies the same visibility / clip / scroll / no_click_through rules as
 * UITree_HitTestInteractive (a blocking panel discards nodes drawn under it —
 * reference collectWidgetsAtPoint noClickThrough slice). Returns the count
 * written to out_nodes (node indices), clamped to max_nodes.
 */
int
UITree_CollectNodesAt(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int32_t* out_nodes,
    int max_nodes);

struct UIInputResult
UITree_InputUpdate(
    struct UIInputState* state,
    struct UITree* tree,
    struct UITreeHost const* host,
    struct UIInputEvent event);

/** Cancel a stored press/drag whose node (or ancestor) became effectively
 * display:none. Returns non-zero when ownership was retired. The physical
 * press remains latched as cancelled until mouse-up so it cannot retarget. */
int
UITree_InputCancelDisplayHidden(
    struct UIInputState* state,
    struct UITree* tree);

/**
 * Advance drag while left button held. Call each frame after InputUpdate.
 * Uses per-component deadzone/deadtime; sets visual overrides on source.
 * Returns non-zero if drag state changed (started/moved/ended visuals).
 */
int
UITree_InputDragTick(
    struct UIInputState* state,
    struct UITree* tree,
    struct UITreeHost const* host,
    int mouse_x,
    int mouse_y,
    int left_held);

#endif
