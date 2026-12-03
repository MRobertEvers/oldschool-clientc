#include "uitree_layout.h"
#include "mem/torirs_mem.h"

#include "log/torirs_log.h"
#include "perf/torirs_perf.h"
#include "ui_if3_layout.h"
#include "uitree_frame.h"
#include "perf_audit.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fixed-mode client canvas — the historical default. */
int UITree_LayoutRootWidth = 765;
int UITree_LayoutRootHeight = 503;

/* Nothing covers the canvas until a platform says so. */
int UITree_LayoutSafeBottomInset = 0;

/* No field is being lifted clear of a keyboard. */
int UITree_LayoutPanY = 0;

int
UITree_LayoutSetPanY(int rows)
{
    assert(rows >= 0);
    if( rows == UITree_LayoutPanY )
        return 0;
    UITree_LayoutPanY = rows;
    return 1;
}

void
UITree_LayoutSetRootSize(int width, int height)
{
    if( width > 0 )
        UITree_LayoutRootWidth = width;
    if( height > 0 )
        UITree_LayoutRootHeight = height;
}

void
UITree_LayoutSetSafeBottomInset(int inset)
{
    /* Stored as reported. UITree_LayoutSafeBottomEdge does the clamping, so a
     * canvas that shrinks AFTER the platform reported the band is still
     * answered sanely -- and both readers get the same answer. */
    UITree_LayoutSafeBottomInset = inset < 0 ? 0 : inset;
}

/*
 * Who invalidated the layout, and how often did it cost a walk?
 *
 * TORIRS_LAYOUT_BLAME=1 only. The question this answers is not "how many
 * invalidations happen" -- redundant ones are free, because the second
 * invalidation of a frame costs nothing. It is "which call site raised
 * layout_stale from 0, i.e. which one is responsible for the full-tree walk
 * that follows". So the histogram keys on the 0->1 transition and nothing
 * else.
 *
 * The caller is identified by return address rather than by threading a
 * __LINE__ through every setter: the interesting invalidators all funnel
 * through uitree_note_mutation, which does not know which typed setter called
 * it, and the ones that do not funnel are reached from a dozen places. Build
 * this at OPT=0 to read it -- with LTO the frame that returns here is often
 * not the frame you wanted named.
 */
/* The floor of the seed limit. Past half the tree's nodes, and never below
 * this many, the full sweep is taken instead of the worklist
 * (UITree_LayoutInvalidateNode). */
#define UITREE_LAYOUT_DIRTY_MAX 256

/* Debug builds only. OPT=1 defines NDEBUG and links with LTO, and under LTO
 * the frame that returns here is often not the frame worth naming, so a
 * release build would keep a histogram nobody can read. The wasm build has a
 * second reason: emscripten routes __builtin_return_address through
 * convertFrameToPC, which aborts the module unless it was linked with
 * -sUSE_OFFSET_CONVERTER -- and did, on the first layout invalidation of a
 * browser boot (2026-09-17). */
#if !defined(NDEBUG) && !defined(__EMSCRIPTEN__)
#define UITREE_LAYOUT_BLAME_ON 1
#else
#define UITREE_LAYOUT_BLAME_ON 0
#endif

#if UITREE_LAYOUT_BLAME_ON
#define UITREE_LAYOUT_BLAME_SLOTS 512

static struct
{
    void* ra;
    uint32_t count;
} g_layout_blame[UITREE_LAYOUT_BLAME_SLOTS];

static uint32_t g_layout_blame_total;
static uint32_t g_layout_blame_lost;
static int g_layout_blame_on = -1;

static void
uitree_layout_blame_dump(void)
{
    uint32_t i;
    fprintf(stderr, "layout-blame: %u stale 0->1 transitions", g_layout_blame_total);
    if( g_layout_blame_lost )
        fprintf(stderr, ", %u unattributed (table full)", g_layout_blame_lost);
    fprintf(stderr, "\n");
    for( i = 0; i < UITREE_LAYOUT_BLAME_SLOTS; i++ )
    {
        if( !g_layout_blame[i].count )
            continue;
        fprintf(stderr, "layout-blame: %8u  anchor%+lld\n",
            g_layout_blame[i].count,
            (long long)((char*)g_layout_blame[i].ra
                        - (char*)(void*)uitree_layout_blame_dump));
    }
}

static void
uitree_layout_blame(void* ra)
{
    uintptr_t h;
    uint32_t i;

    if( g_layout_blame_on < 0 )
    {
        g_layout_blame_on = getenv("TORIRS_LAYOUT_BLAME") ? 1 : 0;
        if( g_layout_blame_on )
            atexit(uitree_layout_blame_dump);
    }
    if( !g_layout_blame_on )
        return;

    g_layout_blame_total++;
    h = (uintptr_t)ra;
    h = (h >> 4) ^ (h >> 12);
    for( i = 0; i < 64; i++ )
    {
        uint32_t slot = (uint32_t)((h + i) & (UITREE_LAYOUT_BLAME_SLOTS - 1));
        if( g_layout_blame[slot].ra == ra )
        {
            g_layout_blame[slot].count++;
            return;
        }
        if( !g_layout_blame[slot].ra )
        {
            g_layout_blame[slot].ra = ra;
            g_layout_blame[slot].count = 1;
            return;
        }
    }
    g_layout_blame_lost++;
}
#endif /* UITREE_LAYOUT_BLAME_ON */

/* The 0->1 transition is the whole signal; see uitree_layout_blame. */
#if UITREE_LAYOUT_BLAME_ON
#define UITREE_LAYOUT_BLAME_HERE(tree)     do     {         if( !(tree)->layout_stale )             uitree_layout_blame(__builtin_return_address(0));     } while( 0 )
#else
#define UITREE_LAYOUT_BLAME_HERE(tree) ((void)(tree))
#endif

void
UITree_LayoutInvalidate(struct UITree* tree)
{
    assert(tree);

    UITREE_LAYOUT_BLAME_HERE(tree);
    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
        tree->components[i].position.layout_resolved = 0;
    /* Every box is now unresolved, so there is no useful seed set. */
    tree->layout_dirty_overflow = 1;
    tree->layout_stale = 1;
    tree->layout_resolved_valid = 0;
}

void
UITree_LayoutInvalidateBoxes(struct UITree* tree)
{
    assert(tree);
    UITREE_LAYOUT_BLAME_HERE(tree);
    /* No node named, so the next resolve cannot know where to start. */
    tree->layout_dirty_overflow = 1;
    tree->layout_stale = 1;
    tree->layout_resolved_valid = 0;
}

void
UITree_LayoutRequestPass(struct UITree* tree)
{
    assert(tree);
    UITREE_LAYOUT_BLAME_HERE(tree);
    /* No seed and no overflow: the pass this asks for walks an empty
     * worklist. */
    tree->layout_stale = 1;
    tree->layout_resolved_valid = 0;
}

void
UITree_LayoutInvalidateNode(struct UITree* tree, int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);

    UITREE_LAYOUT_BLAME_HERE(tree);
    tree->layout_stale = 1;
    tree->layout_resolved_valid = 0;

    if( tree->layout_dirty_overflow )
        return;
    {
        /* More seeds than half the tree (and never fewer than the floor): the
         * sweep wins. The rule used to be "the buffer is full", and the
         * buffer's size was whatever an earlier resolve had grown it to, so
         * the same edits swept on a fresh tree and did not on a warm one. */
        uint32_t const half = tree->component_count / 2u;
        uint32_t const limit = half > UITREE_LAYOUT_DIRTY_MAX ? half : UITREE_LAYOUT_DIRTY_MAX;
        if( tree->layout_dirty_count >= limit )
        {
            tree->layout_dirty_overflow = 1;
            return;
        }
    }
    if( tree->layout_dirty_count == tree->layout_dirty_cap )
    {
        uint32_t const cap = tree->layout_dirty_cap ? tree->layout_dirty_cap * 2u : 32u;
        int32_t* grown;
        grown = ToriMem_Realloc(ToriMem_Ui(), tree->layout_dirty, (size_t)cap * sizeof(*grown));
        assert(grown);
        tree->layout_dirty = grown;
        tree->layout_dirty_cap = cap;
    }
    tree->layout_dirty[tree->layout_dirty_count++] = idx;
}

void
UITree_LayoutInvalidateChildrenOf(struct UITree* tree, int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);

    /* The node and its direct children read as unresolved, and the node is
     * the seed: recomputing an unresolved node always counts as a move, so
     * both resolves go on to its children, and from each one that moves to
     * theirs. No other box in the tree is touched. */
    tree->components[idx].position.layout_resolved = 0;
    for( int32_t child = tree->components[idx].first_child;
         child >= 0 && (uint32_t)child < tree->component_count;
         child = tree->components[child].next_sibling )
        tree->components[child].position.layout_resolved = 0;
    UITree_LayoutInvalidateNode(tree, idx);
}

void
UITree_EnsureLayout(struct UITree const* tree)
{
    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_ENSURE_LAYOUT, 1);
    /* Lazy JIT re-layout for CS2 getters (reference ensureLayout). The resolve
     * does not change logical state, so mutate through the const handle. */
    struct UITree* t = (struct UITree*)tree;
    if( !t || !t->layout_stale )
        return;
    UITree_LayoutResolve(t, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

static int
dim_from_parent_mode(
    int8_t mode,
    int orig,
    int parent_dim)
{
    return UITree_If3DimFromParentMode(mode, orig, parent_dim);
}

static int
axis_from_position_mode(
    int8_t mode,
    int base,
    int parent_origin,
    int parent_dim,
    int self_dim)
{
    return UITree_If3AxisFromPositionMode(mode, base, parent_origin, parent_dim, self_dim);
}

static void
resolve_relative(
    struct UITreeElemPosition const* spec,
    struct UITreeElemPosition* out,
    int parent_x,
    int parent_y,
    int parent_w,
    int parent_h,
    bool exact_size)
{
    int x = parent_x;
    int y = parent_y;
    int w = exact_size || spec->width > 0 ? spec->width : parent_w;
    int h = exact_size || spec->height > 0 ? spec->height : parent_h;

    if( spec->relative_flags & UITREE_RELATIVE_FLAG_LEFT )
        x = parent_x + spec->left;
    else if( spec->relative_flags & UITREE_RELATIVE_FLAG_RIGHT )
        x = parent_x + parent_w - spec->right - w;

    if( spec->relative_flags & UITREE_RELATIVE_FLAG_TOP )
        y = parent_y + spec->top;
    else if( spec->relative_flags & UITREE_RELATIVE_FLAG_BOTTOM )
        y = parent_y + parent_h - spec->bottom - h;

    if( !(spec->relative_flags & (UITREE_RELATIVE_FLAG_LEFT | UITREE_RELATIVE_FLAG_RIGHT)) )
        x = parent_x + (parent_w - w) / 2;
    if( !(spec->relative_flags & (UITREE_RELATIVE_FLAG_TOP | UITREE_RELATIVE_FLAG_BOTTOM)) )
        y = parent_y + (parent_h - h) / 2;

    out->abs_x = x;
    out->abs_y = y;
    out->abs_w = w;
    out->abs_h = h;
    out->layout_resolved = 1;
}

/*
 * Slide a resolved box clear of the safe area its profile named, if it named
 * one. The OS one is the only area this resolves today.
 *
 * Only the bottom edge exists to dodge (see UITREE_SAFE_AREA_FLAG_BOTTOM), and
 * the move is a pure translation: the box keeps its size and gives up exactly
 * the overlap plus the margin it asked for, so with the keyboard away -- which
 * is every desktop frame ever drawn -- the shift is zero and the row sits where
 * its coordinates put it.
 *
 * Written onto abs_y and nothing else. The authored y is never touched, so the
 * keyboard going away is undone by the next resolve rather than by remembering
 * how far something was displaced -- which is what made the old role-specific
 * version need a tree-generation stamp to tell an un-lifted rebuild from a
 * lifted one.
 *
 * Canvas coordinates, not the parent's: the band belongs to the WINDOW, and a
 * panel three parents deep is under the keyboard on exactly the same rows as
 * one hung off the root.
 */
static void
apply_safe_area(struct UITreeElemPosition* pos)
{
    int visible_bottom;
    int shift;

    assert(pos);
    if( pos->safe_area_source == UITREE_SAFE_AREA_SOURCE_NONE )
        return;
    if( pos->safe_area_source != UITREE_SAFE_AREA_SOURCE_OS )
    {
        /* A profile written against a client that cannot resolve the area it
         * named. Saying so beats placing the row as though it had asked for
         * nothing, which is indistinguishable from a working layout until
         * somebody raises a keyboard. */
        TORIRS_ERR(
            "layout: safe area source %d is not one this client resolves\n",
            pos->safe_area_source);
        return;
    }
    if( !(pos->safe_area_flags & UITREE_SAFE_AREA_FLAG_BOTTOM) )
        return;
    if( UITree_LayoutSafeBottomInset <= 0 )
        return;

    visible_bottom = UITree_LayoutSafeBottomEdge();
    shift = pos->abs_y + pos->abs_h + pos->safe_area_margin - visible_bottom;
    if( shift <= 0 )
        return;
    /* Off the top is not a rescue. A box taller than what the keyboard leaves
     * cannot fit whatever it does, and the top of it is the half that names
     * what the player is looking at. */
    if( shift > pos->abs_y )
        shift = pos->abs_y;
    pos->abs_y -= shift;
}

/*
 * Parent box a child lays out against: the parent's resolved box, with an
 * RS_LAYER's scroll extent standing in for its visible size. Falls back to the
 * root box when there is no parent.
 */
static void
layout_parent_box(
    struct UITree const* tree,
    int32_t parent,
    int root_x,
    int root_y,
    int root_w,
    int root_h,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    struct UITreeComponent const* p;

    *out_x = root_x;
    *out_y = root_y;
    *out_w = root_w;
    *out_h = root_h;

    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return;

    p = &tree->components[parent];
    *out_x = p->position.abs_x;
    *out_y = p->position.abs_y;
    *out_w = p->position.abs_w;
    *out_h = p->position.abs_h;
    if( p->type == UIELEM_RS_LAYER )
    {
        if( p->u.rs_layer.scroll_width > 0 )
            *out_w = p->u.rs_layer.scroll_width;
        if( p->u.rs_layer.scroll_height > 0 )
            *out_h = p->u.rs_layer.scroll_height;
    }
}

/*
 * Resolve one node against an already-resolved parent box.
 *
 * A node's box is a pure function of its own fields and its parent's box —
 * never its siblings or children. That is the property UITree_EnsureLayoutFor
 * relies on to resolve a single root->node chain instead of the whole tree.
 */
static bool
layout_compute_node(
    struct UITree* tree,
    uint32_t i,
    int px,
    int py,
    int pw,
    int ph)
{
    struct UITreeComponent* c = &tree->components[i];
    struct UITreeElemPosition* pos = &c->position;
    struct UITreeElemPosition override;
    struct UITreeElemPosition const* spec = pos;
    int const was_resolved = pos->layout_resolved;
    int const old_x = pos->abs_x;
    int const old_y = pos->abs_y;
    int const old_w = pos->abs_w;
    int const old_h = pos->abs_h;

    /* Sampled 1-in-64 so the two clock reads do not dominate what they
     * measure; override_ns is therefore a 64x-scaled estimate. */
    static uint32_t pa_ov_tick;
    int const pa_ov_sample = ((pa_ov_tick++ & 63u) == 0);
    uint64_t const pa_ov0 = pa_ov_sample ? PerfAudit_Now() : 0;
    override = *spec;
    int const widget_override = UITree_WidgetPositionOverride(tree, (int32_t)i, &override);
    if( pa_ov_sample ) PA_ADD(override_ns, (PerfAudit_Now() - pa_ov0) * 64);
    if( widget_override ) spec = &override;

    if( spec->kind == UIPOS_RELATIVE )
    {
        resolve_relative(spec, pos, px, py, pw, ph, (widget_override & 2) != 0);
        apply_safe_area(pos);
        return !was_resolved || pos->abs_x != old_x || pos->abs_y != old_y ||
               pos->abs_w != old_w || pos->abs_h != old_h;
    }

    int w = spec->width;
    int h = spec->height;
    if( spec->width_mode >= 0 || spec->height_mode >= 0 )
    {
        int8_t wm = spec->width_mode >= 0 ? spec->width_mode : 0;
        int8_t hm = spec->height_mode >= 0 ? spec->height_mode : 0;
        if( wm == 4 || hm == 4 )
        {
            UITree_If3ComputeSize(
                wm,
                hm,
                spec->width,
                spec->height,
                pw,
                ph,
                spec->aspect_w > 0 ? spec->aspect_w : 1,
                spec->aspect_h > 0 ? spec->aspect_h : 1,
                &w,
                &h);
        }
        else
        {
            w = dim_from_parent_mode(wm, spec->width, pw);
            h = dim_from_parent_mode(hm, spec->height, ph);
        }
    }

    if( c->parent < 0 && w == 0 && h == 0 && !(widget_override & 2) )
    {
        w = pw;
        h = ph;
    }

    int rx = spec->x;
    int ry = spec->y;
    if( spec->x_mode >= 0 || spec->y_mode >= 0 )
    {
        int8_t ym = spec->y_mode >= 0 ? spec->y_mode : 0;
        int8_t xm = spec->x_mode >= 0 ? spec->x_mode : 0;
        rx = axis_from_position_mode(xm, spec->x, 0, pw, w);
        ry = axis_from_position_mode(ym, spec->y, 0, ph, h);
    }

    pos->abs_x = px + rx;
    pos->abs_y = py + ry;
    /* Still a pure function of the node's own fields: a pinned control's
     * origin is its own, not its parent's. @see UITree_WidgetSetCanvasPosition */
    if( c->plugin_canvas_pinned )
    {
        pos->abs_x = c->plugin_canvas_x;
        pos->abs_y = c->plugin_canvas_y;
    }
    pos->abs_w = w;
    pos->abs_h = h;
    apply_safe_area(pos);
    pos->layout_resolved = 1;
    return !was_resolved || pos->abs_x != old_x || pos->abs_y != old_y || pos->abs_w != old_w ||
           pos->abs_h != old_h;
}

/* Deepest root->node chain UITree_EnsureLayoutFor will walk before giving up
 * and doing a full resolve. Real interface trees nest far shallower than this. */
#define UITREE_LAYOUT_MAX_CHAIN 64

/* Depth not computed yet, as distinct from -1 (a freed slot, excluded from the
 * resolve order entirely). */
#define UITREE_LAYOUT_DEPTH_UNKNOWN (-2)

void
UITree_EnsureLayoutFor(
    struct UITree const* tree,
    int32_t idx)
{
    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_ENSURE_LAYOUT, 1);
    /* Lazy JIT re-layout for a single CS2 getter. `layout_stale` is one
     * tree-wide flag set by every CC_SETPOSITION/CC_SETSIZE, so servicing a
     * getter with the full resolve made an interleaved set/get script cost
     * O(components) per get. Only ancestors can affect this node's box, so
     * resolving the root->node chain (O(depth), typically well under 10) is
     * both equivalent and vastly cheaper.
     *
     * Deliberately does NOT clear layout_stale: the rest of the tree is still
     * unresolved, and the once-per-frame full resolve still has to run. */
    struct UITree* t = (struct UITree*)tree;
    int32_t chain[UITREE_LAYOUT_MAX_CHAIN];
    int chain_len = 0;
    int32_t cur;

    if( !t || !t->layout_stale )
        return;
    if( idx < 0 || (uint32_t)idx >= t->component_count )
        return;

    for( cur = idx; cur >= 0 && (uint32_t)cur < t->component_count;
         cur = t->components[cur].parent )
    {
        /* Over-deep (or a cycle in the parent links): fall back to the full
         * resolve rather than produce a half-laid-out node. */
        if( chain_len >= UITREE_LAYOUT_MAX_CHAIN )
        {
            UITree_LayoutResolve(t, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            return;
        }
        chain[chain_len++] = cur;
    }

    while( chain_len-- > 0 )
    {
        int32_t node = chain[chain_len];
        int px;
        int py;
        int pw;
        int ph;
        layout_parent_box(
            t,
            t->components[node].parent,
            0,
            0,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            &px,
            &py,
            &pw,
            &ph);
        if( !layout_compute_node(t, (uint32_t)node, px, py, pw, ph) )
            continue;
        /* This node's box moved, and it now reads as resolved — so the full
         * resolve would skip it and its still-stale descendants. Hand the
         * change over to the resolve's propagation, or make it walk everything
         * if there is nowhere to record it yet. */
        if( t->layout_changed && (uint32_t)node < t->layout_cap )
            t->layout_changed[node] = 1;
        else
            t->layout_force_full = 1;
    }
}

/* Growth gauges only. Counting the free list means walking it, and a resolve
 * runs several times per frame inside the CS2 settle loop, so this is gated on
 * the perf module actually wanting a sample rather than run on every resolve. */
static void
uitree_perf_snapshot(struct UITree const* tree)
{
    int free_len = 0;
    if( !TorirsPerf_GaugeSampleDue(TORIRS_PERF_GAUGE_SITE_UITREE_LAYOUT) )
        return;
    for( int32_t i = tree->free_head; i >= 0; i = tree->components[i].free_next )
        free_len++;
    TORIRS_PERF_COUNT_SET(TORIRS_PERF_CTR_UITREE_COMPONENTS, (int64_t)tree->component_count);
    TORIRS_PERF_COUNT_SET(TORIRS_PERF_CTR_UITREE_CAPACITY, (int64_t)tree->component_capacity);
    TORIRS_PERF_COUNT_SET(TORIRS_PERF_CTR_UITREE_FREE_LIST, free_len);
    TORIRS_PERF_COUNT_SET(
        TORIRS_PERF_CTR_UITREE_NODE_BYTES,
        (int64_t)sizeof(struct UITreeComponent) * tree->component_capacity);
}

/* Depth of `idx` from the root, by walking parents. Only ever called on a
 * seed, and a UI tree is a dozen deep, so this is cheaper than keeping a
 * depth array in step with every reparent. */
static int
layout_depth_of(struct UITree const* tree, int32_t idx)
{
    int d = 0;
    while( idx >= 0 && (uint32_t)idx < tree->component_count )
    {
        idx = tree->components[idx].parent;
        d++;
    }
    return d;
}

/* layout_depth_of(idx), remembering the last parent asked about. Seeds come in
 * runs of siblings -- a script that builds a grid creates every cell under one
 * layer -- so nearly every seed past the first of a run answers from the memo
 * instead of walking the same ancestors again. Same value as layout_depth_of:
 * a node's depth is its parent's plus one. */
struct UITreeLayoutDepthMemo
{
    int32_t parent;
    int parent_depth;
};

static int
layout_depth_of_memo(
    struct UITree const* tree,
    int32_t idx,
    struct UITreeLayoutDepthMemo* memo)
{
    int32_t parent;

    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return 0;
    parent = tree->components[idx].parent;
    if( parent != memo->parent )
    {
        memo->parent = parent;
        memo->parent_depth = layout_depth_of(tree, parent);
    }
    return memo->parent_depth + 1;
}

/* Deepest seed the counting sort below files; real trees nest far shallower. */
#define UITREE_LAYOUT_SEED_DEPTH_MAX 63

/* Sort the seeds by depth into the buffer's scratch run and back. The caller
 * has sized the buffer for it. false when a seed is deeper than the table. */
static bool
layout_sort_seeds_by_depth(struct UITree* tree)
{
    uint32_t const k = tree->layout_dirty_count;
    int32_t* const seeds = tree->layout_dirty;
    int32_t* const scratch = seeds + k;
    uint32_t start[UITREE_LAYOUT_SEED_DEPTH_MAX + 2] = { 0 };
    struct UITreeLayoutDepthMemo memo = { -2, 0 };

    if( k < 2 )
        return true;
    assert(tree->layout_dirty_cap >= 2u * k);
    for( uint32_t i = 0; i < k; i++ )
    {
        int const d = layout_depth_of_memo(tree, seeds[i], &memo);
        if( d > UITREE_LAYOUT_SEED_DEPTH_MAX )
            return false;
        start[d + 1]++;
    }
    for( int d = 1; d <= UITREE_LAYOUT_SEED_DEPTH_MAX + 1; d++ )
        start[d] += start[d - 1];
    memo.parent = -2;
    for( uint32_t i = 0; i < k; i++ )
        scratch[start[layout_depth_of_memo(tree, seeds[i], &memo)]++] = seeds[i];
    memcpy(seeds, scratch, (size_t)k * sizeof(*seeds));
    return true;
}

/*
 * Resolve only what the seeds can reach.
 *
 * A node's box depends on its own fields and its parent's box and nothing
 * else, so a node whose parent was NOT recomputed already holds the value the
 * sweep would give it -- layout_parent_box reads that box directly. What has
 * to be visited is therefore each seed, plus the descendants of every node
 * whose box actually moved.
 *
 * Seeds are processed shallowest first so an ancestor seed is recomputed
 * before a descendant seed reads its box; children are appended as they are
 * discovered and are always deeper than the node that pushed them, so the
 * queue stays in a valid order without a sort.
 *
 * Returns the number of nodes visited, for the counter the sweep also feeds.
 */
static int64_t
layout_resolve_dirty(
    struct UITree* tree,
    int root_x,
    int root_y,
    int root_w,
    int root_h)
{
    uint32_t const n = tree->component_count;
    uint32_t head = 0;
    int64_t visited = 0;

    assert(tree);
    assert(!tree->layout_dirty_overflow);

    /* The seed list doubles as the work queue: children are appended past
     * layout_dirty_count.  A node can enter it twice -- once as a seed, once
     * because its parent moved and pushed it -- and every node has exactly
     * one parent, so n + seeds is the ceiling and cannot be exceeded.  Which
     * is what makes the append below an assertion rather than a drop: a
     * dropped append is a subtree silently left on last frame's box.  A
     * second run of `seeds` slots past that is the sort's scratch. */
    {
        uint32_t const need = n + 2u * tree->layout_dirty_count + 1u;
        if( tree->layout_dirty_cap < need )
        {
            int32_t* grown =
                ToriMem_Realloc(ToriMem_Ui(), tree->layout_dirty, (size_t)need * sizeof(*grown));
            assert(grown);
            tree->layout_dirty = grown;
            tree->layout_dirty_cap = need;
        }
    }

    /* Shallowest first. A counting sort, stable, so the order is the one the
     * insertion sort it replaces gave: that one was written for a handful of
     * seeds and is quadratic, and an interface that builds itself in one
     * script (the bank creates 1,494 children) leaves thousands. A chain
     * deeper than the table falls back to it. */
    if( !layout_sort_seeds_by_depth(tree) )
    {
        for( uint32_t i = 1; i < tree->layout_dirty_count; i++ )
        {
            int32_t const v = tree->layout_dirty[i];
            int const dv = layout_depth_of(tree, v);
            uint32_t j = i;
            while( j > 0 && layout_depth_of(tree, tree->layout_dirty[j - 1]) > dv )
            {
                tree->layout_dirty[j] = tree->layout_dirty[j - 1];
                j--;
            }
            tree->layout_dirty[j] = v;
        }
    }

    while( head < tree->layout_dirty_count )
    {
        int32_t const i = tree->layout_dirty[head++];
        int px;
        int py;
        int pw;
        int ph;
        int jit_moved;

        if( i < 0 || (uint32_t)i >= n || tree->components[i].freed )
            continue;

        /*
         * A box this walk finds unmoved may still have moved THIS frame.
         *
         * UITree_EnsureLayoutFor services a CS2 getter by resolving one
         * root->node chain, which applies the new box and leaves the node
         * reading as resolved. It records that in layout_changed[] precisely
         * because the node's descendants have not read the new box yet -- but
         * only the full sweep below ever consulted that array, so on the
         * incremental path layout_compute_node answered "unmoved" (the JIT had
         * already stored the value), the children were never appended, and the
         * whole subtree stayed on last frame's box.
         *
         * That is a set-then-get script leaving half a gameframe behind: the
         * CS2 popout strip widens its container, `if_getwidth` on the way past
         * JIT-resolves it, and the minimap, tab strip and inventory under it
         * keep their old boxes until something forces a full pass -- which is
         * why a window resize "fixed" it.
         *
         * Consume the mark: the propagation it was asking for happens here.
         */
        jit_moved = tree->layout_changed && (uint32_t)i < tree->layout_cap &&
                    tree->layout_changed[i];
        if( jit_moved )
            tree->layout_changed[i] = 0;

        visited++;
        layout_parent_box(
            tree, tree->components[i].parent, root_x, root_y, root_w, root_h,
            &px, &py, &pw, &ph);
        if( !layout_compute_node(tree, (uint32_t)i, px, py, pw, ph) && !jit_moved )
            continue;

        /* The box moved, so every descendant reads a different parent box.
         * Appending only the direct children is enough: each one that moves
         * in turn appends its own. */
        for( int32_t c = tree->components[i].first_child; c >= 0 && (uint32_t)c < n;
             c = tree->components[c].next_sibling )
        {
            assert(tree->layout_dirty_count < tree->layout_dirty_cap);
            tree->layout_dirty[tree->layout_dirty_count++] = c;
        }
    }
    return visited;
}

void
UITree_LayoutResolve(
    struct UITree* tree,
    int root_x,
    int root_y,
    int root_w,
    int root_h)
{
    assert(tree);
    /* The whole interface rides up with a keyboard pan: every box, and so
     * every hit test, moves with it, and the change of root box is what makes
     * the walk below re-resolve everything. */
    root_y -= UITree_LayoutPanY;
    uitree_perf_snapshot(tree);
    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_RESOLVE, 1);
    if( tree->component_count == 0 )
        return;

    /* Nothing invalidated, same topology, same root box: every box already
     * holds the value this walk would recompute. The per-frame callers run
     * whenever CS2 ran, which on an idle frame is every frame, and an idle
     * frame changes no layout input at all. */
    if( tree->layout_resolved_valid && !tree->layout_stale && !tree->layout_force_full &&
        tree->layout_resolved_gen == tree->generation &&
        tree->layout_resolved_root_x == root_x && tree->layout_resolved_root_y == root_y &&
        tree->layout_resolved_root_w == root_w && tree->layout_resolved_root_h == root_h )
    {
        TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_SKIP, 1);
        return;
    }

    /* Past the skip check: this call is going to recompute boxes, so any of them
     * may move. See UITree.layout_resolve_seq — the emit retention gate reads it. */
    tree->layout_resolve_seq++;

    /* The seeds already say where the change was, so the sweep below is only
     * needed when something invalidated without naming a node, when a JIT
     * chain resolve left the per-node flags no longer describing the tree
     * (layout_force_full), or when the root box moved -- which every box
     * depends on. */
    if( !tree->layout_dirty_overflow && !tree->layout_force_full &&
        tree->layout_resolved_root_valid &&
        tree->layout_resolved_root_x == root_x &&
        tree->layout_resolved_root_y == root_y &&
        tree->layout_resolved_root_w == root_w &&
        tree->layout_resolved_root_h == root_h )
    {
        int64_t const visited =
            layout_resolve_dirty(tree, root_x, root_y, root_w, root_h);
        TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_NODES, visited);
        tree->layout_dirty_count = 0;
        tree->layout_stale = 0;
        tree->layout_resolved_valid = 1;
        tree->layout_resolved_gen = tree->generation;
        return;
    }

    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_NODES, (int64_t)tree->component_count);

    uint32_t const n = tree->component_count;

    /* Grow the cached scratch buffers if needed. component_count only ever grows,
     * and any growth bumps `generation`, so a larger n always forces the order
     * recompute below. */
    if( tree->layout_cap < n )
    {
        uint32_t cap = tree->layout_cap ? tree->layout_cap : 16;
        while( cap < n )
            cap <<= 1;
        int* new_order = ToriMem_Realloc(ToriMem_Ui(), tree->layout_order, (size_t)cap * sizeof(int));
        int* new_depth = ToriMem_Realloc(ToriMem_Ui(), tree->layout_depth, (size_t)cap * sizeof(int));
        uint8_t* new_changed = ToriMem_Realloc(ToriMem_Ui(), tree->layout_changed, (size_t)cap);
        tree->layout_order = new_order;
        tree->layout_depth = new_depth;
        tree->layout_changed = new_changed;
        tree->layout_cap = cap;
        tree->layout_order_valid = 0;
    }

    int* const depth = tree->layout_depth;
    int* const order = tree->layout_order;
    uint8_t* const changed = tree->layout_changed;

    /* depth/order are a pure function of tree topology (parent links). Recompute
     * only when the topology changed; otherwise reuse the cached ordering. The
     * parent-before-child order is built with an O(n) counting sort by depth
     * (within a depth level order is irrelevant: a node only reads its parent's
     * abs box, and parents always have strictly smaller depth). Freed
     * (reclaimed) slots are excluded entirely. */
    if( !tree->layout_order_valid || tree->layout_order_gen != tree->generation )
    {
        TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_DEPTH_RECOMPUTE, 1);
        int max_depth = 0;
        for( uint32_t i = 0; i < n; i++ )
        {
            if( tree->components[i].freed )
            {
                depth[i] = -1;
                /* Freed slots are excluded from `order`, so nothing writes their
                 * `changed` in the walk below — but a live child of a freed
                 * parent still reads it. Freeing a slot bumps `generation`, so
                 * this branch runs whenever the set of freed slots changes. */
                changed[i] = 0;
                continue;
            }
            depth[i] = UITREE_LAYOUT_DEPTH_UNKNOWN;
        }

        /* Each node's depth is its parent's plus one, so walking the parent chain
         * per node re-walks shared ancestors over and over — O(n * depth) random
         * reads into 1.7 KB structs, which measured as the most expensive thing
         * in the resolve. Instead take each chain only as far as the first
         * ancestor whose depth is already known and fill the run in from there,
         * so every node's parent link is followed once. `order` doubles as the
         * scratch stack: it is about to be overwritten anyway. */
        for( uint32_t i = 0; i < n; i++ )
        {
            if( depth[i] != UITREE_LAYOUT_DEPTH_UNKNOWN )
                continue;

            uint32_t run = 0;
            int32_t cur = (int32_t)i;
            while( cur >= 0 && (uint32_t)cur < n && depth[cur] == UITREE_LAYOUT_DEPTH_UNKNOWN )
            {
                /* Only reachable if the parent links contain a cycle. */
                if( run >= n )
                    break;
                order[run++] = cur;
                cur = tree->components[cur].parent;
            }

            /* A parent that is out of range, absent or freed makes its child a
             * root as far as ordering is concerned. */
            int d = (cur >= 0 && (uint32_t)cur < n && depth[cur] >= 0) ? depth[cur] : -1;
            while( run-- > 0 )
            {
                depth[order[run]] = ++d;
                if( d > max_depth )
                    max_depth = d;
            }
        }

        /* Per-recompute scratch on the frame thread. */
        int* counts = ToriMem_Calloc(ToriMem_Frame(), (size_t)max_depth + 1, sizeof(int));
        assert(counts);
        for( uint32_t i = 0; i < n; i++ )
            if( depth[i] >= 0 )
                counts[depth[i]]++;
        int total = 0;
        for( int d = 0; d <= max_depth; d++ )
        {
            int const c = counts[d];
            counts[d] = total;
            total += c;
        }
        for( uint32_t i = 0; i < n; i++ )
            if( depth[i] >= 0 )
                order[counts[depth[i]]++] = (int)i;
        ToriMem_Free(ToriMem_Frame(), counts);

        tree->layout_order_count = (uint32_t)total;
        tree->layout_order_gen = tree->generation;
        tree->layout_order_valid = 1;
    }

    /* A node's box is a pure function of its own fields and its parent's box, so
     * it only needs recomputing when one of those two changed: the mutators
     * clear `layout_resolved` on the node they touch, and `changed` propagates a
     * parent's new box down. One CC_CREATE bumps `generation` and so reaches
     * here, but it must not drag the other few thousand nodes with it.
     *
     * Depth order guarantees a parent is visited (and its `changed` written)
     * before any of its children read it. */
    bool const force = tree->layout_force_full != 0;
    bool const root_changed = !tree->layout_resolved_root_valid ||
                              tree->layout_resolved_root_x != root_x ||
                              tree->layout_resolved_root_y != root_y ||
                              tree->layout_resolved_root_w != root_w ||
                              tree->layout_resolved_root_h != root_h;
    int64_t skipped = 0;
    for( uint32_t k = 0; k < tree->layout_order_count; k++ )
    {
        int const i = order[k];
        int32_t const parent = tree->components[i].parent;
        bool const parent_changed = (parent >= 0 && (uint32_t)parent < n) ? changed[parent] != 0
                                                                         : root_changed;
        int px;
        int py;
        int pw;
        int ph;

        if( !force && !parent_changed && tree->components[i].position.layout_resolved )
        {
            /* changed[i] is left alone: a JIT chain resolve may have set it, and
             * this node's children have not read it yet. */
            skipped++;
            continue;
        }

        layout_parent_box(tree, parent, root_x, root_y, root_w, root_h, &px, &py, &pw, &ph);
        if( layout_compute_node(tree, (uint32_t)i, px, py, pw, ph) )
            changed[i] = 1;
    }
    /* Accumulated rather than counted per node: at a few thousand skips a frame
     * the counter call was costing more than the work it was measuring. */
    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_UITREE_LAYOUT_NODE_SKIP, skipped);
    /* The marks only describe this pass; children have consumed them by now. */
    memset(changed, 0, n);
    tree->layout_force_full = 0;
    tree->layout_dirty_count = 0;
    tree->layout_dirty_overflow = 0;
    tree->layout_stale = 0;
    tree->layout_resolved_valid = 1;
    tree->layout_resolved_gen = tree->generation;
    tree->layout_resolved_root_valid = 1;
    tree->layout_resolved_root_x = root_x;
    tree->layout_resolved_root_y = root_y;
    tree->layout_resolved_root_w = root_w;
    tree->layout_resolved_root_h = root_h;
    /* Scratch buffers are owned by the tree and reused; freed in UITree_Free. */
}

void
UITree_LayoutGetBounds(
    struct UITreeElemPosition const* position,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    assert(position);

    int x = position->x;
    int y = position->y;
    int w = position->width;
    int h = position->height;
    if( position->layout_resolved )
    {
        x = position->abs_x;
        y = position->abs_y;
        w = position->abs_w;
        h = position->abs_h;
    }
    if( out_x )
        *out_x = x;
    if( out_y )
        *out_y = y;
    if( out_w )
        *out_w = w;
    if( out_h )
        *out_h = h;
}

int
UITree_SnapshotResizeHooks(
    struct UITree const* tree,
    struct UITreeResizeHookSnapshot* out_entries,
    int max_entries)
{
    int count = 0;

    assert(tree);
    if( max_entries <= 0 )
        return 0;
    assert(out_entries);

    for( int i = 0; i < tree->resize_hooks.count && count < max_entries; i++ )
    {
        int32_t const idx = tree->resize_hooks.slots[i];
        struct UITreeComponent const* c;

        assert(idx >= 0 && (uint32_t)idx < tree->component_count);
        c = &tree->components[idx];
        if( c->freed || c->component_id < 0 )
            continue;
        if( UITree_Hooks(c)->on_resize.script_id <= 0 )
            continue;

        out_entries[count].node_index = idx;
        out_entries[count].component_id = c->component_id;
        out_entries[count].width = c->position.abs_w;
        out_entries[count].height = c->position.abs_h;
        count++;
    }
    return count;
}

int
UITree_CollectResizedHookIds(
    struct UITree const* tree,
    struct UITreeResizeHookSnapshot const* entries,
    int entry_count,
    int trigger_resize,
    int* out_component_ids,
    int max_ids)
{
    int count = 0;

    assert(tree);
    if( !trigger_resize || !entries || entry_count <= 0 || !out_component_ids ||
        max_ids <= 0 )
        return 0;

    for( int i = 0; i < entry_count && count < max_ids; i++ )
    {
        struct UITreeResizeHookSnapshot const* before = &entries[i];
        int32_t idx = before->node_index;
        struct UITreeComponent const* c;

        /* Component ids are the durable identity. The slot is only a fast
         * hint: topology work can move/reuse storage between the two phases. */
        if( idx < 0 || (uint32_t)idx >= tree->component_count ||
            tree->components[idx].freed ||
            tree->components[idx].component_id != before->component_id )
            idx = UITree_FindByComponentId(tree, before->component_id);
        if( idx < 0 )
            continue;
        c = &tree->components[idx];
        if( UITree_Hooks(c)->on_resize.script_id <= 0 )
            continue;
        if( c->position.abs_w == before->width && c->position.abs_h == before->height )
            continue;

        out_component_ids[count++] = before->component_id;
    }
    return count;
}
