/*
 * The node array and the ext array are bounded by what is open, not by what
 * was ever open.
 *
 * Opens and closes interfaces of different sizes, with cold state on their
 * nodes (ext records) and CC_CREATE / CC_DELETEALL churn under them, a few
 * thousand times. After the largest single open has been seen once, neither
 * array's capacity nor the ui group's live bytes may grow again, and a close
 * gives the arrays back down to what is still open.
 */
#include "test_harness.h"

#include "mem/torirs_mem.h"

#include <stdio.h>
#include <string.h>

#define BOUNDED_ROOT_GROUP 161
#define BOUNDED_CYCLES 3000

static int32_t
bounded_push(
    struct UITree* tree,
    int32_t parent,
    enum UITreeComponentType type,
    int component_id)
{
    struct UITreeNodeSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.type = type;
    spec.component_id = component_id;
    spec.width = 16;
    spec.height = 16;
    return UITree_Push(tree, parent, &spec);
}

/* Open interface `group` with `nodes` static children under the root, half of
 * them carrying cold state, and `dynamic` CC children rebuilt twice. */
static void
bounded_open(
    struct UITree* tree,
    int32_t root,
    int group,
    int nodes,
    int dynamic)
{
    int32_t const top = bounded_push(tree, root, UIELEM_RS_LAYER, group << 16);
    TEST_ASSERT(top >= 0, "group root push");
    for( int i = 1; i <= nodes; i++ )
    {
        int const id = (group << 16) | i;
        int32_t const idx = bounded_push(tree, top, i % 3 ? UIELEM_RS_RECT : UIELEM_RS_TEXT, id);
        TEST_ASSERT(idx >= 0, "leaf push");
        if( i % 2 == 0 )
        {
            UITree_CompSetFillColour(tree, idx, 0x123456);
            TEST_ASSERT(UITree_ApplyComponentParam(tree, id, 7, i, NULL), "param");
        }
    }
    for( int pass = 0; pass < 2; pass++ )
    {
        UITree_CcDeleteAll(tree, top);
        for( int i = 0; i < dynamic; i++ )
        {
            int32_t const idx = UITree_CcCreate(tree, top, group << 16, 5, i);
            TEST_ASSERT(idx >= 0, "cc_create");
            if( i % 4 == 0 )
                UITree_CompSetDragRenderAreaUid(tree, idx, group << 16);
        }
    }
}

static uint32_t
bounded_live_nodes(struct UITree const* tree)
{
    uint32_t live = 0;
    /* tree-walk-exempt: test bookkeeping */
    for( uint32_t i = 0; i < tree->component_count; i++ )
        live += !UITree_CompFreed(tree, (int)i);
    return live;
}

void
test_tree_arrays_bounded(void)
{
    struct UITree* tree = UITree_New(0);
    int32_t root;
    uint32_t cap_bound = 0;
    uint32_t ext_cap_bound = 0;
    intptr_t bytes_bound = 0;
    uint32_t closed_cap = 0;
    uint32_t closed_ext_cap = 0;
    intptr_t closed_bytes = 0;

    printf("TEST: node and ext arrays stay bounded across open/close\n");

    root = bounded_push(tree, -1, UIELEM_RS_LAYER, BOUNDED_ROOT_GROUP << 16);
    TEST_ASSERT(root >= 0, "root push");

    for( int cycle = 0; cycle < BOUNDED_CYCLES; cycle++ )
    {
        /* The largest single open is 700 static and 300 dynamic nodes beside
         * a small group. Each of the five large groups gets one in the first
         * five cycles and every 97th after; the rest open smaller ones, in a
         * different order, so the free list is reused out of order. */
        int const big = cycle < 5 || cycle % 97 == 0;
        int const a = 300 + (cycle % 5);
        int const b = 400 + (cycle % 7);
        bounded_open(tree, root, a, big ? 700 : 40 + (cycle % 13) * 10, big ? 300 : 20 + cycle % 50);
        bounded_open(tree, root, b, 30 + (cycle % 11), 10);
        if( cycle % 2 )
        {
            UITree_ReclaimInterfaceGroup(tree, a);
            UITree_ReclaimInterfaceGroup(tree, b);
        }
        else
        {
            UITree_ReclaimInterfaceGroup(tree, b);
            UITree_ReclaimInterfaceGroup(tree, a);
        }
        TEST_ASSERT(bounded_live_nodes(tree) == 1, "only the root is left open");
        /* The root keeps one: appending children keeps its last-child hint. */
        TEST_ASSERT(tree->ext_live == (tree->components[root].ext ? 1u : 0u),
                    "every closed node gave its ext record back");

        if( cycle < 12 )
            continue;
        if( cycle == 12 )
        {
            /* The steady state after a close, measured once every group has
             * been open (a group's bucket in the id and group maps stays) and
             * the id map has seen the largest open. */
            closed_cap = tree->component_capacity;
            closed_ext_cap = tree->ext_capacity;
            closed_bytes = ToriMem_Ui()->live_bytes;
            TEST_ASSERT(closed_cap < 64u, "a close trims the node array to what is open");
            TEST_ASSERT(closed_ext_cap <= 16u, "a close trims the ext array to what is open");
        }
        TEST_ASSERT(tree->component_capacity <= closed_cap, "a close trims the node array");
        TEST_ASSERT(tree->ext_capacity <= closed_ext_cap, "a close trims the ext array");
        TEST_ASSERT(ToriMem_Ui()->live_bytes <= closed_bytes, "a close gives the ui group's bytes back");
    }

    /* And while open: no open needs more than the largest open did. */
    for( int cycle = 0; cycle < 200; cycle++ )
    {
        bounded_open(tree, root, 300, cycle % 2 ? 700 : 100, cycle % 2 ? 300 : 50);
        if( cycle == 1 )
        {
            ext_cap_bound = tree->ext_capacity;
            cap_bound = tree->component_capacity;
            bytes_bound = ToriMem_Ui()->live_bytes;
        }
        if( cycle > 1 )
        {
            TEST_ASSERT(tree->component_capacity <= cap_bound, "an open needs no more than the largest open");
            TEST_ASSERT(tree->ext_capacity <= ext_cap_bound, "ext records: no more than the largest open");
            TEST_ASSERT(ToriMem_Ui()->live_bytes <= bytes_bound, "ui bytes: no more than the largest open");
        }
        UITree_ReclaimInterfaceGroup(tree, 300);
        TEST_ASSERT(tree->component_capacity <= closed_cap, "close after a large open trims");
        TEST_ASSERT(tree->ext_capacity <= closed_ext_cap, "ext array trimmed after a large open");
    }
    printf("  closed: %u node slots, %u ext records, %ld ui bytes; largest open: %u / %u, %ld bytes\n",
           closed_cap, closed_ext_cap, (long)closed_bytes, cap_bound, ext_cap_bound, (long)bytes_bound);

    UITree_Free(tree);
}
