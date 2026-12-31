#include "uitree_scroll.h"

#include "uitree_layout.h"

#include <assert.h>
#include <string.h>

bool
UITree_ComponentClipsChildren(struct UITree const* tree, int component)
{
    assert(component >= 0);
    switch( UITree_CompType(tree, component) )
    {
    case UIELEM_RS_LAYER:
    case UIELEM_BUILTIN_SIDEBAR:
    case UIELEM_BUILTIN_CHAT:
    case UIELEM_RS_INV:
        return true;
    default:
        return false;
    }
}

bool
UITree_ComponentEstablishesSurface(struct UITree const* tree, int component)
{
    assert(component >= 0);
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_CHAT || UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR )
        return true;

    /* A scroll viewport is a surface too. On a tree that does not compound
     * layer clips (the 2004 rule, see UITree_LayerChildClip) that is right
     * for plain nested layers but wrong here: an IF3 scroll area is a viewport
     * layer holding a content layer sized to the *scroll extent*, so the content
     * layer's own box is taller/wider than what may be shown. Without the
     * viewport as its surface the content clips only to the screen and spills out
     * of the panel (rev-230 emote tab: 171x691 of content escaping a 171x261
     * viewport and drawing over the tab stones below).
     *
     * Clipping to the viewport is what scrolling *means*, and it is what the
     * reference does — it sets the clip to the scrolling layer's bounds before
     * drawing that layer's children. */
    return UITree_ScrollLayerNeedsVertical(tree, component) ||
           UITree_ScrollLayerNeedsHorizontal(tree, component);
}

bool
UITree_LayerCullsChildren(
    struct UITree const* tree,
    int component,
    int box_w,
    int box_h)
{
    assert(component >= 0);
    return UITree_ComponentClipsChildren(tree, component) && (box_w <= 0 || box_h <= 0);
}

enum UITreeChildClip
UITree_LayerChildClip(
    struct UITree const* tree,
    int component,
    struct UITreeScrollClip const* enclosing,
    struct UITreeScrollClip const* surface,
    int box_x,
    int box_y,
    int box_w,
    int box_h,
    struct UITreeScrollClip* out_child,
    struct UITreeScrollClip* out_surface)
{
    struct UITreeScrollClip const empty = { 0, 0, 0, 0 };

    assert(tree);
    /* A collapsed clipping layer cannot be answered with a rect: an empty rect
     * means "unbounded" in this API, which is the opposite of what a zero-sized
     * clip means. Callers must ask UITree_LayerCullsChildren first and prune the
     * subtree; reaching here with a degenerate box and taking the inherited clip
     * is what drew the orb "empty" overlays at full size over the fills, so
     * every minimap orb was a black circle. */
    if( !UITree_ComponentClipsChildren(tree, component) || box_w <= 0 || box_h <= 0 )
        return UITREE_CHILD_CLIP_INHERIT;

    if( tree->layer_clip_compounds )
    {
        /* Own box ∩ the clip this layer was drawn under (rev 239
         * class163.method5467). Disjoint is not a rect this API can say. */
        *out_child = enclosing ? *enclosing : empty;
        UITree_ScrollIntersectClip(out_child, box_x, box_y, box_w, box_h);
        if( out_child->clip_w <= 0 || out_child->clip_h <= 0 )
            return UITREE_CHILD_CLIP_EMPTY;
    }
    else
    {
        /* Own box ∩ enclosing surface -- NOT compounded with ancestor layers
         * (2004 Pix2D.setBounds overwrites, clamping only to the surface). */
        *out_child = surface ? *surface : empty;
        UITree_ScrollIntersectClip(out_child, box_x, box_y, box_w, box_h);
    }

    *out_surface =
        UITree_ComponentEstablishesSurface(tree, component) ? *out_child : (surface ? *surface : empty);
    return UITREE_CHILD_CLIP_SET;
}

bool
UITree_ScrollLayerNeedsVertical(struct UITree const* tree, int layer)
{
    assert(layer >= 0);
    if( UITree_CompType(tree, layer) != UIELEM_RS_LAYER )
        return false;
    int h = 0;
    UITree_LayoutGetBounds(tree, layer, NULL, NULL, NULL, &h);
    return UITree_CompRsLayer(tree, layer)->scroll_height > h;
}

bool
UITree_ScrollLayerNeedsHorizontal(struct UITree const* tree, int layer)
{
    assert(layer >= 0);
    if( UITree_CompType(tree, layer) != UIELEM_RS_LAYER )
        return false;
    int w = 0;
    UITree_LayoutGetBounds(tree, layer, NULL, NULL, &w, NULL);
    return UITree_CompRsLayer(tree, layer)->scroll_width > w;
}

int
UITree_ScrollMaxX(struct UITree const* tree, int layer)
{
    assert(layer >= 0);
    int w = 0;
    UITree_LayoutGetBounds(tree, layer, NULL, NULL, &w, NULL);
    int max = UITree_CompRsLayer(tree, layer)->scroll_width - w;
    return max > 0 ? max : 0;
}

int
UITree_ScrollMaxY(struct UITree const* tree, int layer)
{
    assert(layer >= 0);
    int h = 0;
    UITree_LayoutGetBounds(tree, layer, NULL, NULL, NULL, &h);
    int max = UITree_CompRsLayer(tree, layer)->scroll_height - h;
    return max > 0 ? max : 0;
}

void
UITree_ScrollGetClamped(
    struct UITree const* tree,
    int layer,
    int* out_x,
    int* out_y)
{
    int sx;
    int sy;
    int max_x;
    int max_y;

    assert(layer >= 0);
    assert(UITree_CompType(tree, layer) == UIELEM_RS_LAYER);

    max_x = UITree_ScrollMaxX(tree, layer);
    max_y = UITree_ScrollMaxY(tree, layer);
    sx = UITree_CompScrollX(tree, layer);
    sy = UITree_CompScrollY(tree, layer);
    if( sx < 0 )
        sx = 0;
    if( sx > max_x )
        sx = max_x;
    if( sy < 0 )
        sy = 0;
    if( sy > max_y )
        sy = max_y;
    if( out_x )
        *out_x = sx;
    if( out_y )
        *out_y = sy;
}

void
UITree_ScrollIntersectClip(
    struct UITreeScrollClip* clip,
    int x,
    int y,
    int w,
    int h)
{
    if( w <= 0 || h <= 0 )
        return;
    assert(clip);
    if( clip->clip_w <= 0 || clip->clip_h <= 0 )
    {
        clip->clip_x = x;
        clip->clip_y = y;
        clip->clip_w = w;
        clip->clip_h = h;
        return;
    }

    int x0 = clip->clip_x > x ? clip->clip_x : x;
    int y0 = clip->clip_y > y ? clip->clip_y : y;
    int x1 = clip->clip_x + clip->clip_w;
    int x1n = x + w;
    if( x1 > x1n )
        x1 = x1n;
    int y1 = clip->clip_y + clip->clip_h;
    int y1n = y + h;
    if( y1 > y1n )
        y1 = y1n;
    clip->clip_x = x0;
    clip->clip_y = y0;
    clip->clip_w = x1 > x0 ? x1 - x0 : 0;
    clip->clip_h = y1 > y0 ? y1 - y0 : 0;
}

bool
UITree_PointInClip(int px, int py, struct UITreeScrollClip const* clip)
{
    assert(clip);
    if( clip->clip_w <= 0 || clip->clip_h <= 0 )
        return true;
    return px >= clip->clip_x && px < clip->clip_x + clip->clip_w &&
           py >= clip->clip_y && py < clip->clip_y + clip->clip_h;
}

bool
UITree_PointInScrolledBounds(
    int px,
    int py,
    int bx,
    int by,
    int bw,
    int bh,
    int scroll_off_x,
    int scroll_off_y)
{
    if( bw <= 0 || bh <= 0 )
        return false;
    return px >= bx - scroll_off_x && px < bx - scroll_off_x + bw &&
           py >= by - scroll_off_y && py < by - scroll_off_y + bh;
}

void
UITree_AccumScrollOffset(
    struct UITree const* tree,
    int32_t node_index,
    int* off_x,
    int* off_y)
{
    assert(tree);
    if( off_x )
        *off_x = 0;
    if( off_y )
        *off_y = 0;
    /* Every caller resolves its node first: an index outside the tree is the
     * caller's bug, not "no scroll". */
    assert(node_index >= 0);
    assert((uint32_t)node_index < tree->component_count);

    int32_t cur = UITree_CompParent(tree, node_index);
    int32_t child = node_index;
    while( cur >= 0 && (uint32_t)cur < tree->component_count )
    {
        int layer = cur;

        /* An InterfaceParent mount lives in its container's viewport space:
         * the container's own scroll does not apply to it, but outer
         * ancestors' offsets still do (matches emit_walk_node's
         * child_is_interface_parent_mount rule). */
        int mounted = 0;
        {
            int const child_group = (UITree_CompComponentId(tree, child) >> 16) & 0xffff;
            for( int mi = 0; mi < tree->interface_parent_count; mi++ )
            {
                if( tree->interface_parents[mi].container_uid == UITree_CompComponentId(tree, layer) &&
                    tree->interface_parents[mi].group_id == child_group )
                {
                    mounted = 1;
                    break;
                }
            }
        }

        if( !mounted && UITree_CompType(tree, layer) == UIELEM_RS_LAYER )
        {
            int effective_scroll_x;
            int effective_scroll_y;
            UITree_ScrollGetClamped(tree, layer, &effective_scroll_x, &effective_scroll_y);
            if( off_x && UITree_ScrollLayerNeedsHorizontal(tree, layer) )
                *off_x += effective_scroll_x;
            if( off_y && UITree_ScrollLayerNeedsVertical(tree, layer) )
                *off_y += effective_scroll_y;
        }
        child = cur;
        cur = UITree_CompParent(tree, layer);
    }
}

int
UITree_NodeDrawnBounds(
    struct UITree const* tree,
    int32_t node_index,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    int node;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int scroll_x = 0;
    int scroll_y = 0;
    int drag_dx = 0;
    int drag_dy = 0;

    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return 0;
    node = node_index;
    if( UITree_CompFreed(tree, node) )
        return 0;

    UITree_LayoutGetBounds(tree, node, &x, &y, &w, &h);

    /* These three surfaces are positioned directly by their host descriptors.
     * emit_walk_node explicitly exempts them from scroll and drag translation. */
    if( UITree_CompType(tree, node) != UIELEM_BUILTIN_WORLD &&
        UITree_CompType(tree, node) != UIELEM_BUILTIN_MINIMAP &&
        UITree_CompType(tree, node) != UIELEM_BUILTIN_COMPASS )
    {
        int32_t cur;

        UITree_AccumScrollOffset(tree, node_index, &scroll_x, &scroll_y);

        /* Start at the target and take the first active source in its ancestry.
         * That is the deepest one. The emit walk traverses root-to-leaf and a
         * nested active source replaces the inherited delta, so this produces
         * the identical result without rebuilding the whole DFS state. */
        for( cur = node_index;
             cur >= 0 && (uint32_t)cur < tree->component_count;
             cur = UITree_CompParent(tree, cur) )
        {
            int drag = cur;
            int drag_x = 0;
            int drag_y = 0;
            int drag_scroll_x = 0;
            int drag_scroll_y = 0;

            if( !UITree_CompDragActive(tree, drag) )
                continue;
            UITree_LayoutGetBounds(tree, drag, &drag_x, &drag_y, NULL, NULL);
            UITree_AccumScrollOffset(tree, cur, &drag_scroll_x, &drag_scroll_y);
            drag_dx = UITree_CompDragVisualX(tree, drag) - (drag_x - drag_scroll_x);
            drag_dy = UITree_CompDragVisualY(tree, drag) - (drag_y - drag_scroll_y);
            break;
        }

        x = x - scroll_x + drag_dx;
        y = y - scroll_y + drag_dy;
    }

    if( out_x )
        *out_x = x;
    if( out_y )
        *out_y = y;
    if( out_w )
        *out_w = w;
    if( out_h )
        *out_h = h;
    return 1;
}

static enum UITreeScrollbarHitKind
hit_vertical_scrollbar(
    struct UITree const* tree,
    int layer,
    int lx,
    int ly,
    int lw,
    int lh,
    int px,
    int py)
{
    /* Native scrollbar chrome is IF1-only (reference handleIf1Scrollbars gates
     * on isIf3 === false); IF3 scrollbars are CS2-built child components that
     * take input through the generic hit/drag path. */
    if( UITree_CompIf3(tree, layer) || !UITree_ScrollLayerNeedsVertical(tree, layer) )
        return UITREE_SCROLLBAR_NONE;

    int sb_x = lx + lw;
    if( px < sb_x || px >= sb_x + UITREE_SCROLLBAR_THICKNESS || py < ly || py >= ly + lh )
        return UITREE_SCROLLBAR_NONE;

    int hscroll = UITree_ScrollLayerNeedsHorizontal(tree, layer);
    int vh = hscroll ? lh - UITREE_SCROLLBAR_THICKNESS : lh;
    if( py < ly + UITREE_SCROLLBAR_THICKNESS )
        return UITREE_SCROLLBAR_V_UP;
    if( py >= ly + vh - UITREE_SCROLLBAR_THICKNESS )
        return UITREE_SCROLLBAR_V_DOWN;

    /* Canonical scroll offset lives on the component (emit + CS2 opcodes use it).
     * Grip math must mirror the drawn grip in torirs_frame.c
     * vertical_scrollbar_grip. */
    int sy;
    UITree_ScrollGetClamped(tree, layer, NULL, &sy);
    int track_h = vh - 32;
    if( track_h <= 0 )
        return UITREE_SCROLLBAR_V_GRIP;
    int grip_size = (track_h * vh) / UITree_CompRsLayer(tree, layer)->scroll_height;
    if( grip_size < 8 )
        grip_size = 8;
    if( grip_size > track_h )
        grip_size = track_h;
    int range = UITree_CompRsLayer(tree, layer)->scroll_height - vh;
    int grip_y = range > 0 ? ((track_h - grip_size) * sy) / range : 0;
    int grip_y0 = ly + UITREE_SCROLLBAR_THICKNESS + grip_y;
    if( py >= grip_y0 && py < grip_y0 + grip_size )
        return UITREE_SCROLLBAR_V_GRIP;
    return UITREE_SCROLLBAR_V_TRACK;
}

static enum UITreeScrollbarHitKind
hit_horizontal_scrollbar(
    struct UITree const* tree,
    int layer,
    int lx,
    int ly,
    int lw,
    int lh,
    int px,
    int py)
{
    /* IF1-only, as above. */
    if( UITree_CompIf3(tree, layer) || !UITree_ScrollLayerNeedsHorizontal(tree, layer) )
        return UITREE_SCROLLBAR_NONE;

    int vscroll = UITree_ScrollLayerNeedsVertical(tree, layer);
    int sb_y = ly + lh - UITREE_SCROLLBAR_THICKNESS;
    int sw = vscroll ? lw - UITREE_SCROLLBAR_THICKNESS : lw;
    if( py < sb_y || py >= sb_y + UITREE_SCROLLBAR_THICKNESS || px < lx || px >= lx + sw )
        return UITREE_SCROLLBAR_NONE;

    if( px < lx + UITREE_SCROLLBAR_THICKNESS )
        return UITREE_SCROLLBAR_H_LEFT;
    if( px >= lx + sw - UITREE_SCROLLBAR_THICKNESS )
        return UITREE_SCROLLBAR_H_RIGHT;

    /* Canonical scroll offset on the component; mirror horizontal_scrollbar_grip. */
    int sx;
    UITree_ScrollGetClamped(tree, layer, &sx, NULL);
    int track_w = sw - 32;
    if( track_w <= 0 )
        return UITREE_SCROLLBAR_H_GRIP;
    int grip_size = (track_w * sw) / UITree_CompRsLayer(tree, layer)->scroll_width;
    if( grip_size < 8 )
        grip_size = 8;
    if( grip_size > track_w )
        grip_size = track_w;
    int range = UITree_CompRsLayer(tree, layer)->scroll_width - sw;
    int grip_x = range > 0 ? ((track_w - grip_size) * sx) / range : 0;
    int grip_x0 = lx + UITREE_SCROLLBAR_THICKNESS + grip_x;
    if( px >= grip_x0 && px < grip_x0 + grip_size )
        return UITREE_SCROLLBAR_H_GRIP;
    return UITREE_SCROLLBAR_H_TRACK;
}

static bool
find_scrollbar_recursive(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node_index,
    int scroll_off_x,
    int scroll_off_y,
    int px,
    int py,
    struct UITreeScrollbarHitInfo* out)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return false;

    int component = node_index;
    /* A hidden subtree is display:none, not merely unpainted.  Prune it
     * exactly as emit/hit/menu do, or an invisible IF1 bar can capture the
     * pointer before generic hit-testing gets a say. */
    if( UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) ||
        (UITree_CompProjectionHidden(tree, component) || UITree_CompWidgetHidden(tree, component)) )
        return false;
    int bx = 0;
    int by = 0;
    int bw = 0;
    int bh = 0;
    UITree_LayoutGetBounds(tree, component, &bx, &by, &bw, &bh);

    if( UITree_CompType(tree, component) == UIELEM_RS_LAYER )
    {
        int const hit_bx = bx - scroll_off_x;
        int const hit_by = by - scroll_off_y;

        enum UITreeScrollbarHitKind vhit =
            hit_vertical_scrollbar(tree, component, hit_bx, hit_by, bw, bh, px, py);
        if( vhit != UITREE_SCROLLBAR_NONE )
        {
            out->kind = vhit;
            out->layer_index = node_index;
            out->layer_incarnation = UITree_CompIncarnation(tree, component);
            out->layer_x = hit_bx;
            out->layer_y = hit_by;
            out->layer_w = bw;
            out->layer_h = bh;
            out->scroll_height = UITree_CompRsLayer(tree, component)->scroll_height;
            out->scroll_width = UITree_CompRsLayer(tree, component)->scroll_width;
            return true;
        }

        enum UITreeScrollbarHitKind hhit =
            hit_horizontal_scrollbar(tree, component, hit_bx, hit_by, bw, bh, px, py);
        if( hhit != UITREE_SCROLLBAR_NONE )
        {
            out->kind = hhit;
            out->layer_index = node_index;
            out->layer_incarnation = UITree_CompIncarnation(tree, component);
            out->layer_x = hit_bx;
            out->layer_y = hit_by;
            out->layer_w = bw;
            out->layer_h = bh;
            out->scroll_height = UITree_CompRsLayer(tree, component)->scroll_height;
            out->scroll_width = UITree_CompRsLayer(tree, component)->scroll_width;
            return true;
        }

        int child_scroll_x = scroll_off_x;
        int child_scroll_y = scroll_off_y;
        int effective_scroll_x;
        int effective_scroll_y;
        UITree_ScrollGetClamped(tree, component, &effective_scroll_x, &effective_scroll_y);
        /* Descend using the same effective offset as emit. */
        if( UITree_ScrollLayerNeedsHorizontal(tree, component) )
            child_scroll_x += effective_scroll_x;
        if( UITree_ScrollLayerNeedsVertical(tree, component) )
            child_scroll_y += effective_scroll_y;

        /* Accumulate in render order: ordinary children, then InterfaceParent
         * roots. A later hit overwrites `out`, so mounted/sibling content drawn
         * on top wins. Mounted roots use the raw host origin; ordinary children
         * keep the host's accumulated local scroll. */
        int const has_mounts = UITree_ContainerHasMounts(tree, UITree_CompComponentId(tree, component));
        bool found = false;
        for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
        {
            for( int32_t child = UITree_CompFirstChild(tree, component); child >= 0;
                 child = UITree_CompNextSibling(tree, child) )
            {
                int const is_mount =
                    has_mounts &&
                    UITree_ChildMountType(
                        tree, UITree_CompComponentId(tree, component), child) >= 0;
                if( is_mount != mount_sweep )
                    continue;
                if( find_scrollbar_recursive(
                        tree,
                        host,
                        child,
                        is_mount ? scroll_off_x : child_scroll_x,
                        is_mount ? scroll_off_y : child_scroll_y,
                        px,
                        py,
                        out) )
                    found = true;
            }
        }
        return found;
    }

    if( !UITree_PointInScrolledBounds(px, py, bx, by, bw, bh, scroll_off_x, scroll_off_y) )
        return false;

    bool recurse_children = true;
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR && host )
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        if( UITree_Host(host, &req) != UITree_CompSidebar(tree, component)->tabno )
            recurse_children = false;
    }

    if( !recurse_children )
        return false;

    int const has_mounts = UITree_ContainerHasMounts(tree, UITree_CompComponentId(tree, component));
    bool found = false;
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        for( int32_t child = UITree_CompFirstChild(tree, component); child >= 0;
             child = UITree_CompNextSibling(tree, child) )
        {
            int const is_mount =
                has_mounts &&
                UITree_ChildMountType(
                    tree, UITree_CompComponentId(tree, component), child) >= 0;
            if( is_mount != mount_sweep )
                continue;
            if( find_scrollbar_recursive(
                    tree, host, child, scroll_off_x, scroll_off_y, px, py, out) )
                found = true;
        }
    }
    return found;
}

bool
UITree_FindScrollbarAt(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    struct UITreeScrollbarHitInfo* out)
{
    assert(tree);
    assert(out);
    if( tree->root_index < 0 )
        return false;

    memset(out, 0, sizeof(*out));
    bool found = false;
    for( int32_t root = tree->root_index; root >= 0;
         root = UITree_CompNextSibling(tree, root) )
    {
        if( !UITree_RootIsDisplayable(tree, root) )
            continue;
        if( find_scrollbar_recursive(tree, host, root, 0, 0, px, py, out) )
            found = true;
    }
    return found;
}

static bool
scrollbar_apply_vertical_grip(
    struct UITree const* tree,
    int layer,
    struct UITreeScrollbarHitInfo const* hit,
    int py,
    int max_y,
    int* sy)
{
    int vh = hit->layer_h;
    if( UITree_ScrollLayerNeedsHorizontal(tree, layer) )
        vh -= UITREE_SCROLLBAR_THICKNESS;
    int track_h = vh - 32;
    if( track_h <= 0 )
        return false;
    int grip_size = (track_h * vh) / hit->scroll_height;
    if( grip_size < 8 )
        grip_size = 8;
    if( grip_size > track_h )
        grip_size = track_h;
    int rel_y = py - hit->layer_y - UITREE_SCROLLBAR_THICKNESS - grip_size / 2;
    int max_rel = track_h - grip_size;
    if( max_rel < 0 )
        max_rel = 0;
    if( rel_y < 0 )
        rel_y = 0;
    if( rel_y > max_rel )
        rel_y = max_rel;
    *sy = max_rel > 0 ? (rel_y * max_y) / max_rel : 0;
    return true;
}

static bool
scrollbar_apply_horizontal_grip(
    struct UITree const* tree,
    int layer,
    struct UITreeScrollbarHitInfo const* hit,
    int px,
    int max_x,
    int* sx)
{
    int sw = hit->layer_w;
    if( UITree_ScrollLayerNeedsVertical(tree, layer) )
        sw -= UITREE_SCROLLBAR_THICKNESS;
    int track_w = sw - 32;
    if( track_w <= 0 )
        return false;
    int grip_size = (track_w * sw) / hit->scroll_width;
    if( grip_size < 8 )
        grip_size = 8;
    if( grip_size > track_w )
        grip_size = track_w;
    int rel_x = px - hit->layer_x - UITREE_SCROLLBAR_THICKNESS - grip_size / 2;
    int max_rel = track_w - grip_size;
    if( max_rel < 0 )
        max_rel = 0;
    if( rel_x < 0 )
        rel_x = 0;
    if( rel_x > max_rel )
        rel_x = max_rel;
    *sx = max_rel > 0 ? (rel_x * max_x) / max_rel : 0;
    return true;
}

bool
UITree_ScrollbarHandle(
    struct UITree* tree,
    struct UITreeScrollbarHitInfo const* hit,
    int px,
    int py,
    enum UITreeScrollbarAction action,
    int step)
{
    assert(tree);
    assert(hit);
    if( hit->kind == UITREE_SCROLLBAR_NONE || hit->layer_index < 0 )
        return false;
    if( (uint32_t)hit->layer_index >= tree->component_count ||
        UITree_CompFreed(tree, hit->layer_index) || hit->layer_incarnation == 0 ||
        UITree_CompIncarnation(tree, hit->layer_index) != hit->layer_incarnation ||
        UITree_NodeOrAncestorDisplayHidden(tree, hit->layer_index) )
        return false;

    /* The hit was collected from this tree. Publish the resulting canonical
     * offset through the typed setter so a retained emit cannot reuse the old
     * child translation. */
    if( UITree_CompComponentId(tree, hit->layer_index) < 0 )
        return false;

    int sx;
    int sy;
    UITree_ScrollGetClamped(tree, hit->layer_index, &sx, &sy);
    int max_x = UITree_ScrollMaxX(tree, hit->layer_index);
    int max_y = UITree_ScrollMaxY(tree, hit->layer_index);
    int const delta = step > 0 ? step : UITREE_SCROLLBAR_ARROW_DELTA;

    switch( hit->kind )
    {
    case UITREE_SCROLLBAR_V_UP:
        if( action != UITREE_SCROLLBAR_ACTION_ARROW_STEP )
            return false;
        sy -= delta;
        break;
    case UITREE_SCROLLBAR_V_DOWN:
        if( action != UITREE_SCROLLBAR_ACTION_ARROW_STEP )
            return false;
        sy += delta;
        break;
    case UITREE_SCROLLBAR_H_LEFT:
        if( action != UITREE_SCROLLBAR_ACTION_ARROW_STEP )
            return false;
        sx -= delta;
        break;
    case UITREE_SCROLLBAR_H_RIGHT:
        if( action != UITREE_SCROLLBAR_ACTION_ARROW_STEP )
            return false;
        sx += delta;
        break;
    case UITREE_SCROLLBAR_V_GRIP:
    case UITREE_SCROLLBAR_V_TRACK:
        if( action != UITREE_SCROLLBAR_ACTION_GRIP_DRAG )
            return false;
        if( !scrollbar_apply_vertical_grip(tree, hit->layer_index, hit, py, max_y, &sy) )
            return false;
        break;
    case UITREE_SCROLLBAR_H_GRIP:
    case UITREE_SCROLLBAR_H_TRACK:
        if( action != UITREE_SCROLLBAR_ACTION_GRIP_DRAG )
            return false;
        if( !scrollbar_apply_horizontal_grip(tree, hit->layer_index, hit, px, max_x, &sx) )
            return false;
        break;
    default:
        return false;
    }

    if( sx < 0 )
        sx = 0;
    if( sy < 0 )
        sy = 0;
    if( sx > max_x )
        sx = max_x;
    if( sy > max_y )
        sy = max_y;
    return UITree_SetScrollPosAt(tree, hit->layer_index, sx, sy);
}

bool
UITree_ScrollbarIsGripKind(enum UITreeScrollbarHitKind kind)
{
    switch( kind )
    {
    case UITREE_SCROLLBAR_V_GRIP:
    case UITREE_SCROLLBAR_V_TRACK:
    case UITREE_SCROLLBAR_H_GRIP:
    case UITREE_SCROLLBAR_H_TRACK:
        return true;
    default:
        return false;
    }
}

bool
UITree_ScrollbarIsArrowKind(enum UITreeScrollbarHitKind kind)
{
    switch( kind )
    {
    case UITREE_SCROLLBAR_V_UP:
    case UITREE_SCROLLBAR_V_DOWN:
    case UITREE_SCROLLBAR_H_LEFT:
    case UITREE_SCROLLBAR_H_RIGHT:
        return true;
    default:
        return false;
    }
}
