/**
 * The painter's per-cycle dynamic pass, held to two claims.
 *
 * 1. The scenery pool does not grow. world_cycle re-registers every actor,
 *    projectile and graphic each cycle, and painter_reset_to_static unlinks
 *    their chain nodes -- but until the static high-water was recorded it never
 *    gave the nodes back, so scenery_pool_count climbed by the dynamic count
 *    every frame (measured on this harness before the fix: 212 after the first
 *    frame, 108,032 after 600, capacity 131,072).
 *
 * 2. The journal (TORIRS_PAINTER_DYN_SKIP) is invisible to the paint. A cycle
 *    whose registrations equal the previous cycle's is skipped; the command
 *    stream it paints must be byte-identical to the one a rebuild produces,
 *    and any difference -- an entity moved, one added, a static loc released,
 *    a re-mark -- must force the rebuild.
 *
 * Build/run: make -C src test-painters-dynamic-pool
 */
#include "painters/test/painters_test_planes.h"
#include "painters/painters.h"
#include "painters_i.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

static void
expect(
    int cond,
    const char* msg)
{
    if( !cond )
    {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_failures++;
    }
    else
    {
        printf("  ok   %s\n", msg);
    }
}

#define SCENE 32
#define LEVELS 4
#define DYNAMICS 20

static struct Painter*
make_painter(void)
{
    struct Painter* p = painter_new(SCENE, SCENE, LEVELS, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(p, SCENE);
    assert(p);
    painter_set_draw_distance(p, 25);
    for( int i = 0; i < 8; i++ )
        painter_add_normal_scenery(p, 2 + i * 3, 4, 0, 100 + i, 2, 2, 100);
    painter_add_wall(p, 20, 20, 0, 300, WALL_A, 0);
    painter_mark_static_count(p);
    return p;
}

/* One cycle's worth of registrations; `shift` moves every mover by a tile. */
static void
register_dynamics(
    struct Painter* p,
    int shift)
{
    for( int i = 0; i < DYNAMICS; i++ )
        painter_add_normal_scenery(p, 1 + i + shift, 10 + (i & 3), 0, 1000 + i, 3, 3, 200);
    painter_add_wall(p, 5, 5, 0, 2000, WALL_A, 0);
    painter_add_ground_decor_dynamic(p, 6, 6, 0, 2001);
}

static int
paint_into(
    struct Painter* p,
    struct PaintersBuffer* buf)
{
    buf->command_count = 0;
    return painter_paint_bucket(p, buf, 16, 16, 0);
}

static int
buffers_equal(
    const struct PaintersBuffer* a,
    const struct PaintersBuffer* b)
{
    if( a->command_count != b->command_count )
        return 0;
    /* Field by field, not memcmp: a command's word is a union of bitfields
     * that use 26 or 28 of its 32 bits, and the emitter's compound literal
     * leaves the rest unspecified -- a reused buffer carries whatever an
     * earlier command left there (0x6c in the top byte of the first command
     * here at OPT=0), so two identical streams compared unequal. */
    for( int i = 0; i < a->command_count; i++ )
    {
        const struct PaintersElementCommand* x = &a->commands[i];
        const struct PaintersElementCommand* y = &b->commands[i];

        if( x->_bf_kind != y->_bf_kind || x->_element_id != y->_element_id )
            return 0;
        if( x->_bf_kind == PNTR_CMD_TERRAIN || x->_bf_kind == PNTR_CMD_TERRAIN_PICK_ONLY )
        {
            if( x->_terrain._bf_terrain_x != y->_terrain._bf_terrain_x ||
                x->_terrain._bf_terrain_z != y->_terrain._bf_terrain_z ||
                x->_terrain._bf_terrain_y != y->_terrain._bf_terrain_y )
                return 0;
        }
        else if( x->_entity._bf_entity != y->_entity._bf_entity ||
                 x->_entity._bf_entity_kind != y->_entity._bf_entity_kind )
            return 0;
    }
    return 1;
}

/*
 * 3. A permuted chain survives the reset. The paint's scenery_chain_sort_once
 *    swaps (element, span) PAYLOADS between a tile's nodes and leaves the links
 *    alone, so after a sort a dynamic element's payload can sit in a static
 *    node and a static payload in the node the dynamic add appended above the
 *    high-water. The reset must still retire an above-high-water node -- or
 *    the truncation hands that node's index out again and the next append
 *    turns the chain into a cycle the paint walks forever. This is the
 *    2026-09-01 freeze, reduced to one tile: it hung the phone in
 *    bucket_paint_world while walking, and it fails here without the fix.
 */
static int
chain_length_bounded(
    struct Painter* p,
    int32_t head,
    int limit)
{
    int n = 0;
    for( int32_t sn = head; sn != -1; sn = p->scenery_pool[sn].next )
        if( ++n > limit )
            return -1; /* a cycle */
    return n;
}

static void
test_permuted_chain_survives_reset(void)
{
    struct Painter* p = painter_new(SCENE, SCENE, LEVELS, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(p, SCENE);
    int high_water;
    int static_element;
    int32_t static_node;
    int32_t dynamic_node;
    int length;

    assert(p);
    painter_set_draw_distance(p, 25);
    printf("a payload-permuted chain survives reset_to_static without cycling\n");

    static_element = painter_add_normal_scenery(p, 5, 5, 0, 100, 1, 1, 100);
    painter_mark_static_count(p);
    high_water = p->static_scenery_pool_count;
    static_node = painters_test_tile(p, 5, 5, 0).scenery_head;
    expect(static_node != -1 && static_node < high_water, "the static loc sits in a static node");

    /* A dynamic on the same tile appends a node above the high-water... */
    painter_add_normal_scenery(p, 5, 5, 0, 1000, 1, 1, 200);
    dynamic_node = p->scenery_pool[static_node].next;
    expect(dynamic_node >= high_water, "the dynamic's node is above the high-water");

    /* ...and the paint's sort moves the payloads across: the dynamic's
     * element now sits in the static node and the static loc's in the
     * dynamic node, exactly what scenery_chain_sort_once does when the
     * dynamic sorts first. */
    {
        struct SceneryNode tmp = p->scenery_pool[static_node];
        p->scenery_pool[static_node].element_idx = p->scenery_pool[dynamic_node].element_idx;
        p->scenery_pool[static_node].span = p->scenery_pool[dynamic_node].span;
        p->scenery_pool[dynamic_node].element_idx = tmp.element_idx;
        p->scenery_pool[dynamic_node].span = tmp.span;
    }

    painter_reset_to_static(p);
    expect(p->scenery_pool_count == high_water, "the reset truncated the pool to the high-water");
    length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
    expect(length == 1, "the tile keeps exactly one node");
    expect(painters_test_tile(p, 5, 5, 0).scenery_head == static_node, "and it is the static node");
    expect(
        painters_test_tile(p, 5, 5, 0).scenery_head != -1 &&
            p->scenery_pool[painters_test_tile(p, 5, 5, 0).scenery_head].element_idx == static_element,
        "holding the static loc's payload");

    /* The next cycle's dynamic reuses the truncated index: without the fix
     * the stale link makes the chain a cycle right here. */
    painter_add_normal_scenery(p, 5, 5, 0, 1000, 1, 1, 200);
    length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
    expect(length == 2, "re-adding the dynamic gives a two-node chain, not a cycle");
    /* A cyclic chain would hang the reset itself (tile_recalculate_spans
     * walks it), so the second reset runs only on a chain that terminates:
     * the failure above is the verdict, not a hung test binary. */
    if( length == 2 )
    {
        painter_reset_to_static(p);
        length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
        expect(length == 1, "and the second reset is clean too");
    }

    painter_free(p);
}

static void
test_static_release_after_payload_permutation(void)
{
    struct Painter* p = painter_new(SCENE, SCENE, LEVELS, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(p, SCENE);
    int high_water;
    int dynamic_element;
    int32_t static_node;
    int32_t dynamic_node;

    assert(p);
    painter_set_draw_distance(p, 25);
    printf("a static release may retire the dynamic node before reset\n");

    painter_add_normal_scenery(p, 5, 5, 0, 100, 1, 1, 100);
    painter_mark_static_count(p);
    high_water = p->static_scenery_pool_count;
    static_node = painters_test_tile(p, 5, 5, 0).scenery_head;
    dynamic_element = painter_add_normal_scenery(p, 5, 5, 0, 1000, 1, 1, 200);
    dynamic_node = p->scenery_pool[static_node].next;

    /* Match a completed paint: the dynamic payload occupies the static node,
     * and the static payload occupies the appended node. */
    {
        struct SceneryNode tmp = p->scenery_pool[static_node];
        p->scenery_pool[static_node].element_idx = p->scenery_pool[dynamic_node].element_idx;
        p->scenery_pool[static_node].span = p->scenery_pool[dynamic_node].span;
        p->scenery_pool[dynamic_node].element_idx = tmp.element_idx;
        p->scenery_pool[dynamic_node].span = tmp.span;
    }

    painter_release_scenery(p, 5, 5, 0, 100);
    expect(
        painters_test_tile(p, 5, 5, 0).scenery_head == static_node &&
            p->scenery_pool[static_node].element_idx == dynamic_element &&
            p->scenery_pool[static_node].next == -1,
        "releasing the static payload removes its above-high-water node");

    painter_reset_to_static(p);
    expect(painters_test_tile(p, 5, 5, 0).scenery_head == -1, "reset unlinks the stranded dynamic payload");
    expect(
        p->scenery_pool_count == high_water,
        "reset restores the pool high-water without reading before its allocation");

    painter_free(p);
}

/*
 * 4. A DYNAMIC element released mid-frame after the sort. A zone loc change
 *    releases whatever element carries the old loc's scene id, and for a
 *    runtime-spawned loc that is this cycle's dynamic registration. Its
 *    payload may sit in the static node by then; unlinking by payload alone
 *    took the STATIC node out and left the above-high-water node linked with
 *    the static loc's payload, which the next reset cannot see (its element is
 *    gone), so the truncation handed the index out again and the next append
 *    made the chain a cycle. That froze the whole client in
 *    bucket_paint_world when Dondakan's %dwarfrock_gold_cannonball write
 *    changed the dwarf rock (Between a Rock, 2026-09-23); it fails here
 *    without the fix.
 */
static void
test_dynamic_release_after_payload_permutation(void)
{
    struct Painter* p = painter_new(SCENE, SCENE, LEVELS, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(p, SCENE);
    int high_water;
    int static_element;
    int32_t static_node;
    int32_t dynamic_node;
    int length;

    assert(p);
    painter_set_draw_distance(p, 25);
    printf("a dynamic release after a sort keeps the static node in the chain\n");

    static_element = painter_add_normal_scenery(p, 5, 5, 0, 100, 1, 1, 100);
    painter_mark_static_count(p);
    high_water = p->static_scenery_pool_count;
    static_node = painters_test_tile(p, 5, 5, 0).scenery_head;
    painter_add_normal_scenery(p, 5, 5, 0, 1000, 1, 1, 200);
    dynamic_node = p->scenery_pool[static_node].next;
    expect(dynamic_node >= high_water, "the runtime loc's node is above the high-water");

    /* A completed paint: the dynamic payload in the static node, the static
     * payload in the appended one. */
    {
        struct SceneryNode tmp = p->scenery_pool[static_node];
        p->scenery_pool[static_node].element_idx = p->scenery_pool[dynamic_node].element_idx;
        p->scenery_pool[static_node].span = p->scenery_pool[dynamic_node].span;
        p->scenery_pool[dynamic_node].element_idx = tmp.element_idx;
        p->scenery_pool[dynamic_node].span = tmp.span;
    }

    /* The loc change releases the runtime loc's scene id (entity 1000). */
    painter_release_scenery(p, 5, 5, 0, 1000);
    length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
    expect(length == 1, "the release leaves one node on the tile");
    expect(painters_test_tile(p, 5, 5, 0).scenery_head == static_node, "and it is the static node, not the appended one");
    expect(
        painters_test_tile(p, 5, 5, 0).scenery_head != -1 &&
            p->scenery_pool[painters_test_tile(p, 5, 5, 0).scenery_head].element_idx == static_element,
        "holding the static loc's payload");

    painter_reset_to_static(p);
    length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
    expect(length == 1 && painters_test_tile(p, 5, 5, 0).scenery_head == static_node, "the reset keeps the static node");

    /* The next cycle re-registers a dynamic: the truncated index is handed
     * out again, and a stale link to it would close the chain on itself. */
    painter_add_normal_scenery(p, 5, 5, 0, 1001, 1, 1, 200);
    length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
    expect(length == 2, "the next cycle's dynamic gives a two-node chain, not a cycle");
    if( length == 2 )
    {
        painter_reset_to_static(p);
        length = chain_length_bounded(p, painters_test_tile(p, 5, 5, 0).scenery_head, 8);
        expect(length == 1, "and the reset after it is clean");
    }

    painter_free(p);
}

static void
test_pool_does_not_grow(void)
{
    struct Painter* p = make_painter();
    int static_nodes = p->scenery_pool_count;
    int first = -1;
    int capacity_first = -1;

    printf("the scenery pool is flat across frames (reset_to_static)\n");
    for( int f = 0; f < 600; f++ )
    {
        painter_reset_to_static(p);
        register_dynamics(p, 0);
        if( f == 0 )
        {
            first = p->scenery_pool_count;
            capacity_first = p->scenery_pool_capacity;
        }
    }
    printf("       static=%d frame0=%d frame599=%d capacity=%d\n",
           static_nodes, first, p->scenery_pool_count, p->scenery_pool_capacity);
    expect(static_nodes == p->static_scenery_pool_count, "the mark recorded the static high-water");
    expect(first > static_nodes, "a frame's dynamics do append nodes");
    expect(p->scenery_pool_count == first, "600 frames later the count is what it was after frame 0");
    expect(p->scenery_pool_capacity == capacity_first, "and the pool never reallocated");
    painter_reset_to_static(p);
    expect(p->scenery_pool_count == static_nodes, "a reset hands every dynamic node back");
    painter_free(p);
}

/*
 * 4. A long session of doors and movers leaves the scenegrid's records where
 *    the static build put them. A tile holds a record (GridContent) only when
 *    something stands on it; the build's records are the static set, and a
 *    frame's dynamics give a tile that held nothing a record of its own,
 *    which painter_reset_to_static hands back -- the per-frame records are
 *    freed together, so the array needs no free list, only that every frame
 *    truncates to the static mark. Five thousand frames with the movers
 *    walking over empty tiles and a door opening and closing (the baked door
 *    released, its runtime replacement registered per frame on its own tile
 *    or the next one) must leave the count at the static mark after every
 *    reset, and the capacity at what the first cycle of each shape needed.
 */
static void
test_scenegrid_records_churn(void)
{
    struct Painter* p = make_painter();
    int const static_records = p->grid.content_count;
    int capacity = -1;
    int owner_capacity = -1;
    int flat = 1;

    printf("the scenegrid's records stay at the static mark over a long session\n");
    expect(p->grid.static_content_count == static_records, "the mark recorded the static records");
    /* The door: the baked wall at (20,20) is released, as a LOC_DEL does. */
    painter_release_wall(p, 20, 20, 0, 300);
    expect(p->grid.content_count == static_records, "a static release keeps its tile's record, adds none");
    for( int f = 0; f < 5000; f++ )
    {
        int const open = (f / 10) & 1;

        painter_reset_to_static(p);
        if( p->grid.content_count != static_records )
            flat = 0;
        register_dynamics(p, f % 7);
        /* Closed: the runtime door on the baked door's tile (a static
         * record). Open: on the tile beside it, which holds nothing. */
        painter_add_wall(p, 20, open ? 21 : 20, 0, 3000, WALL_A, 0);
        if( f == 20 )
        {
            capacity = p->grid.content_capacity;
            owner_capacity = p->grid.dynamic_owner_capacity;
        }
    }
    expect(flat, "every reset left exactly the static records");
    expect(p->grid.content_count > static_records, "a frame's dynamics do make records");
    expect(p->grid.content_capacity == capacity, "the records array never grew after the first cycles");
    expect(p->grid.dynamic_owner_capacity == owner_capacity, "nor the owner list");
    painter_reset_to_static(p);
    expect(p->grid.content_count == static_records, "and the last reset hands every one back");
    painter_free(p);
}

static void
test_journal_is_invisible_to_the_paint(void)
{
    struct Painter* p = make_painter();
    struct PaintersBuffer* rebuilt = painter_buffer_new();
    struct PaintersBuffer* skipped = painter_buffer_new();
    int static_nodes = p->scenery_pool_count;
    int rebuilt_count;
    int r;

    printf("the journal skips identical cycles and paints the same stream\n");
    painter_set_dynamics_skip(p, 1);

    painter_dynamics_begin(p);
    register_dynamics(p, 0);
    r = painter_dynamics_commit(p);
    expect(r == 1, "the first cycle has nothing to compare against and rebuilds");
    expect(p->element_count > p->static_element_count, "and the dynamics are registered");
    rebuilt_count = p->element_count;
    paint_into(p, rebuilt);
    expect(rebuilt->command_count > 0, "the rebuilt registration paints something");

    painter_dynamics_begin(p);
    register_dynamics(p, 0);
    r = painter_dynamics_commit(p);
    expect(r == 0, "an identical cycle is skipped");
    expect(p->dyn_skipped_count == 1, "and counted");
    expect(p->element_count == rebuilt_count, "the elements from the previous cycle are still registered");
    paint_into(p, skipped);
    expect(buffers_equal(rebuilt, skipped), "a skipped cycle paints the identical command stream");

    for( int f = 0; f < 600; f++ )
    {
        painter_dynamics_begin(p);
        register_dynamics(p, 0);
        painter_dynamics_commit(p);
    }
    expect(p->scenery_pool_count == static_nodes + (DYNAMICS * 9 + 0),
           "600 skipped cycles leave the pool at static + one cycle of dynamics");

    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    r = painter_dynamics_commit(p);
    expect(r == 1, "moving every actor a tile forces a rebuild");
    paint_into(p, skipped);
    expect(!buffers_equal(rebuilt, skipped), "and the paint changed with it");

    /* Rebuild on demand must equal a from-scratch registration of the same
     * list: reset explicitly, register directly, compare. */
    {
        struct PaintersBuffer* direct = painter_buffer_new();
        painter_set_dynamics_skip(p, 0);
        painter_dynamics_begin(p); /* control arm: this resets */
        register_dynamics(p, 1);
        painter_dynamics_commit(p);
        paint_into(p, direct);
        expect(buffers_equal(direct, skipped), "the replayed registration paints like a direct one");
        painter_set_dynamics_skip(p, 1);
        painter_buffer_free(direct);
    }

    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    r = painter_dynamics_commit(p);
    expect(r == 1, "the first journaled cycle after the control arm rebuilds (no previous list)");
    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    r = painter_dynamics_commit(p);
    expect(r == 0, "and the next identical one skips again");

    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    painter_add_normal_scenery(p, 30, 30, 0, 5000, 1, 1, 50);
    r = painter_dynamics_commit(p);
    expect(r == 1, "one more registration forces a rebuild");

    painter_release_scenery(p, 2, 4, 0, 100);
    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    painter_add_normal_scenery(p, 30, 30, 0, 5000, 1, 1, 50);
    r = painter_dynamics_commit(p);
    expect(r == 1, "a static loc released between cycles forces a rebuild");

    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    painter_add_normal_scenery(p, 30, 30, 0, 5000, 1, 1, 50);
    r = painter_dynamics_commit(p);
    expect(r == 0, "then it settles again");

    /* A re-mark records the statics, as the client's does after a build: the
     * dynamics are taken off first. Marking with them registered would make
     * this cycle's dynamic wall at 5,5 static, and the next cycle's add of it
     * would find its tile's wall slot taken (painter_add_wall_apply asserts). */
    painter_reset_to_static(p);
    painter_mark_static_count(p);
    painter_dynamics_begin(p);
    register_dynamics(p, 1);
    painter_add_normal_scenery(p, 30, 30, 0, 5000, 1, 1, 50);
    r = painter_dynamics_commit(p);
    expect(r == 1, "a re-mark of the static set forces a rebuild");

    painter_dynamics_begin(p);
    r = painter_dynamics_commit(p);
    expect(r == 1, "an empty cycle after a full one rebuilds (to nothing)");
    expect(p->element_count == p->static_element_count, "and leaves only the statics");
    painter_dynamics_begin(p);
    r = painter_dynamics_commit(p);
    expect(r == 0, "two empty cycles in a row skip");

    painter_buffer_free(rebuilt);
    painter_buffer_free(skipped);
    painter_free(p);
}

int
main(void)
{
    test_permuted_chain_survives_reset();
    test_static_release_after_payload_permutation();
    test_dynamic_release_after_payload_permutation();
    test_pool_does_not_grow();
    test_scenegrid_records_churn();
    test_journal_is_invisible_to_the_paint();
    if( g_failures )
    {
        fprintf(stderr, "FAILED: painters_dynamic_pool_test (%d)\n", g_failures);
        return 1;
    }
    printf("OK: painters_dynamic_pool_test\n");
    return 0;
}
