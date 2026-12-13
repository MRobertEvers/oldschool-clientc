/**
 * The painter's index ceilings, held to four claims.
 *
 * 1. Past the old int16 ceiling nothing wraps. A 4x4-square editor window
 *    around Lumbridge registers 45,243 elements; with an int16 index the
 *    elements past 32,767 were named by negative numbers, a dynamic element
 *    could no longer be found to unlink, its node stayed linked above the
 *    static high-water, the next cycle's append handed that index out again
 *    and the chain was a cycle: the editor hung in tile_unlink_scenery_element
 *    the moment "Show spawns in the world" registered its first preview
 *    (2026-12-13). Here 40,000 static locs (as many nodes and tile records)
 *    then dynamics on their tiles, cycle after cycle: every tile names its
 *    own element, every reset unlinks every dynamic, no chain grows.
 *
 * 2. At a ceiling the painter refuses. An add past the element list, the
 *    scenery pool or the tile records returns -1, links nothing and is
 *    counted (painter_refused_count names the store); the scene it did take
 *    stays intact, and the count clears when the dynamics fit again.
 *
 * 3. A corrupt chain does not hang the reset (release builds; a debug build
 *    asserts at the cut): a chain made into a cycle is cut, the frame ends.
 *
 * 4. Built narrow (-DPAINTER_INDEX_WIDE=0, the phone's index) the same
 *    40,000 adds stop at 32,767 with the rest refused, not wrapped.
 *
 * Bare painter, no cache, no world. Build/run: make -C src test-painters-index-ceiling
 * (runs the wide and the narrow build).
 */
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

/* The editor's 4x4 window: 256 x 256 tiles, four levels. */
#define SCENE 256
#define LEVELS 4
#define STATICS 40000
#define DYNAMICS 300

static int32_t* g_terrain;
static int16_t* g_heights;

static struct Painter*
make_painter(void)
{
    struct Painter* p = painter_new(SCENE, SCENE, LEVELS, PAINTER_NEW_CTX_BUCKET);

    assert(p);
    if( !g_terrain )
    {
        g_terrain = malloc((size_t)SCENE * SCENE * LEVELS * sizeof(*g_terrain));
        assert(g_terrain);
        for( int i = 0; i < SCENE * SCENE * LEVELS; i++ )
            g_terrain[i] = -1;
        g_heights = calloc((size_t)(SCENE + 1) * (SCENE + 1) * LEVELS, sizeof(*g_heights));
        assert(g_heights);
    }
    painter_bind_terrain(p, g_terrain, g_heights, SCENE + 1, SCENE + 1);
    painter_set_draw_distance(p, 25);
    return p;
}

/* The tile of static loc `i`: one a tile, level 0 then 1. */
static void
static_tile(
    int i,
    int* x,
    int* z,
    int* level)
{
    *x = i % SCENE;
    *z = (i / SCENE) % SCENE;
    *level = i / (SCENE * SCENE);
}

/* Nodes in the tile's chain, or -1 when the walk runs longer than the pool
 * (a cycle) or names a node past it. */
static int
chain_length(
    struct Painter* p,
    int x,
    int z,
    int level)
{
    struct PaintersTileView view;
    int n = 0;

    painter_tile_view(p, x, z, level, &view);
    for( int32_t sn = view.scenery_head; sn != -1; sn = p->scenery_pool[sn].next )
    {
        if( sn < 0 || sn >= p->scenery_pool_count || ++n > p->scenery_pool_count )
            return -1;
    }
    return n;
}

static void
test_past_the_old_ceiling(void)
{
    struct Painter* p = make_painter();
    int* element_of = malloc(STATICS * sizeof(*element_of));
    int added = 0;
    int named_right = 1;
    int chains_right = 1;
    int unlinked = 1;
    int pool_flat = 1;
    struct PaintersBuffer* buf = painter_buffer_new();

    assert(element_of);
    printf("PAINTER_INDEX_WIDE=%d (PAINTER_INDEX_MAX %d, records %d)\n", PAINTER_INDEX_WIDE, (int)PAINTER_INDEX_MAX,
        SCENEGRID_CONTENT_MAX);
    for( int i = 0; i < STATICS; i++ )
    {
        int x, z, level;
        static_tile(i, &x, &z, &level);
        element_of[i] = painter_add_normal_scenery(p, x, z, level, 1000 + i, 1, 1, 100);
        added += element_of[i] >= 0;
    }
    painter_mark_static_count(p);

#if PAINTER_INDEX_WIDE
    expect(added == STATICS, "40,000 static locs past the old 32,767 are all taken");
    expect(p->element_count == STATICS, "the element list holds every one");
    expect(p->scenery_pool_count == STATICS, "and the pool a node for each");
    expect(painter_refused_count(p, NULL, NULL, NULL) == 0, "nothing is refused");
#else
    expect(added == PAINTER_INDEX_MAX, "narrow: the adds stop at 32,767");
    {
        enum PainterPool pool;
        int used, limit;
        int const refused = painter_refused_count(p, &pool, &used, &limit);
        expect(refused == STATICS - PAINTER_INDEX_MAX, "and every one past it is refused, counted");
        expect(pool == PAINTER_POOL_ELEMENTS, "by the element list");
        expect(used == PAINTER_INDEX_MAX && limit == PAINTER_INDEX_MAX, "which says how full it is");
    }
#endif

    /* Every tile names its own element: no index came back negative or as
     * another element. */
    for( int i = 0; i < STATICS; i++ )
    {
        int x, z, level;
        struct PaintersTileView view;
        static_tile(i, &x, &z, &level);
        painter_tile_view(p, x, z, level, &view);
        if( element_of[i] < 0 )
        {
            if( view.scenery_head != -1 )
                named_right = 0;
            continue;
        }
        if( view.scenery_head < 0 || p->scenery_pool[view.scenery_head].element_idx != element_of[i] )
            named_right = 0;
    }
    expect(named_right, "every tile's chain names its own element (none wrapped)");

    /* Cycles of dynamics on the highest-numbered statics' tiles: their
     * elements and nodes are all past 32,767, where the int16 index lost
     * them. Each reset must unlink every one and give the pool back. */
    for( int cycle = 0; cycle < 6; cycle++ )
    {
        painter_reset_to_static(p);
        for( int d = 0; d < DYNAMICS; d++ )
        {
            int x, z, level;
            static_tile(added - 1 - d, &x, &z, &level);
            painter_add_normal_scenery(p, x, z, level, 90000 + d + cycle, 1, 1, 200);
        }
        for( int d = 0; d < DYNAMICS; d++ )
        {
            int x, z, level;
            static_tile(added - 1 - d, &x, &z, &level);
            /* Narrow, the statics filled the list: every dynamic is refused. */
            if( chain_length(p, x, z, level) != (PAINTER_INDEX_WIDE ? 2 : 1) )
                chains_right = 0;
        }
        /* The sort a paint does permutes payloads between a chain's nodes
         * (the unlink's hard case): paint from the dynamics' corner. */
        {
            int x, z, level;
            static_tile(added - 1, &x, &z, &level);
            buf->command_count = 0;
            painter_paint_bucket(p, buf, x, z, level);
        }
    }
    painter_reset_to_static(p);
    for( int d = 0; d < DYNAMICS; d++ )
    {
        int x, z, level;
        static_tile(added - 1 - d, &x, &z, &level);
        if( chain_length(p, x, z, level) != 1 )
            unlinked = 0;
    }
    pool_flat = p->scenery_pool_count == p->static_scenery_pool_count && p->element_count == p->static_element_count;
    expect(chains_right, "each cycle links one dynamic behind each static (no cycle, no leftover)");
    expect(unlinked, "the last reset unlinks every dynamic past the old ceiling");
    expect(pool_flat, "and hands the pool and the element list back to the static high-water");

    painter_buffer_free(buf);
    free(element_of);
    painter_free(p);
}

static void
test_refusal_at_the_ceiling(void)
{
    struct Painter* p = make_painter();
    enum PainterPool pool;
    int used, limit;
    int got = 0;
    int refused_returns = 1;

    /* 100 elements, 150 nodes, 400 records: low enough to reach. */
    painter_set_limits(p, 100, 150, 400);
    for( int i = 0; i < 90; i++ )
        got += painter_add_normal_scenery(p, i, 0, 0, 10 + i, 1, 1, 50) >= 0;
    painter_mark_static_count(p);
    expect(got == 90 && painter_refused_count(p, NULL, NULL, NULL) == 0, "under the ceiling nothing is refused");

    /* A dynamic cycle of 20 on the statics' tiles: 10 fit. */
    painter_reset_to_static(p);
    for( int d = 0; d < 20; d++ )
        if( painter_add_normal_scenery(p, d, 0, 0, 500 + d, 1, 1, 50) < 0 )
            ;
        else if( d >= 10 )
            refused_returns = 0;
    expect(refused_returns, "the adds past the element ceiling return -1");
    expect(p->element_count == 100, "the element list stops at its ceiling");
    painter_reset_to_static(p);
    expect(painter_refused_count(p, &pool, &used, &limit) == 10, "the cycle's 10 refusals are counted at its end");
    expect(pool == PAINTER_POOL_ELEMENTS && used == 100 && limit == 100, "named: the element list, 100 of 100");
    {
        int ok = 1;
        for( int d = 0; d < 20; d++ )
            ok &= chain_length(p, d, 0, 0) == 1;
        expect(ok, "the reset leaves every static chain as it was");
    }

    /* A 4x4 loc needs 16 nodes: past the pool's 150 it is refused whole. */
    painter_add_normal_scenery(p, 40, 40, 0, 900, 4, 4, 50);
    painter_add_normal_scenery(p, 50, 40, 0, 901, 4, 4, 50);
    painter_add_normal_scenery(p, 60, 40, 0, 902, 4, 4, 50);
    painter_add_normal_scenery(p, 70, 40, 0, 903, 4, 4, 50);
    {
        int ok = 1;
        for( int x = 70; x < 74; x++ )
            for( int z = 40; z < 44; z++ )
                ok &= chain_length(p, x, z, 0) == 0;
        expect(ok && chain_length(p, 60, 40, 0) == 1, "none of the refused footprint's tiles is linked");
    }
    painter_reset_to_static(p);
    expect(painter_refused_count(p, &pool, NULL, NULL) == 1, "a footprint past the scenery pool is refused whole");
    expect(pool == PAINTER_POOL_SCENERY, "named: the scenery pool");

    /* A wall on a tile that holds nothing needs a record: past 400 refused. */
    painter_set_limits(p, 0, 0, p->grid.content_count + 2);
    painter_add_wall(p, 100, 100, 0, 1200, WALL_A, 0);
    painter_add_wall(p, 101, 100, 0, 1201, WALL_A, 0);
    painter_add_wall(p, 102, 100, 0, 1202, WALL_A, 0);
    /* Its own tile already has a record: a second slot there needs none. */
    painter_add_wall(p, 100, 100, 0, 1203, WALL_B, 0);
    {
        struct PaintersTileView view;
        painter_tile_view(p, 102, 100, 0, &view);
        expect(view.wall_a == -1, "a wall past the tile records is refused, its tile left empty");
        painter_tile_view(p, 100, 100, 0, &view);
        expect(view.wall_b >= 0, "a slot on a tile that has its record is not");
    }
    painter_reset_to_static(p);
    expect(painter_refused_count(p, &pool, NULL, NULL) == 1, "one refused");
    expect(pool == PAINTER_POOL_RECORDS, "named: the tile records");

    /* The next cycle fits: the count clears. */
    painter_add_normal_scenery(p, 1, 0, 0, 700, 1, 1, 50);
    painter_reset_to_static(p);
    expect(painter_refused_count(p, NULL, NULL, NULL) == 0, "a cycle that fits clears the count");

    painter_free(p);
}

#if defined(NDEBUG)
static void
test_corrupt_chain_does_not_hang(void)
{
    struct Painter* p = make_painter();
    struct PaintersTileView view;

    painter_add_normal_scenery(p, 3, 3, 0, 10, 1, 1, 50);
    painter_add_normal_scenery(p, 3, 3, 0, 11, 1, 1, 50);
    painter_mark_static_count(p);
    painter_add_normal_scenery(p, 3, 3, 0, 12, 1, 1, 50);
    /* Make the chain a cycle, as the int16 wrap did: the tail points back at
     * the head. */
    painter_tile_view(p, 3, 3, 0, &view);
    p->scenery_pool[p->scenery_pool_count - 1].next = view.scenery_head;
    painter_reset_to_static(p);
    expect(p->chains_cut == 1, "a cycle is cut, not walked forever");
    painter_tile_view(p, 3, 3, 0, &view);
    expect(view.scenery_head == -1, "the corrupt tile's chain is emptied");
    painter_free(p);
}
#endif

int
main(void)
{
    printf("painters index ceiling:\n");
    test_past_the_old_ceiling();
    test_refusal_at_the_ceiling();
#if defined(NDEBUG)
    test_corrupt_chain_does_not_hang();
#else
    printf("  (the corrupt-chain cut asserts in this debug build; release builds test it)\n");
#endif
    if( g_failures )
    {
        fprintf(stderr, "FAILED: %d check(s)\n", g_failures);
        return 1;
    }
    printf("OK: painters_test_index_ceiling (PAINTER_INDEX_WIDE=%d)\n", PAINTER_INDEX_WIDE);
    return 0;
}
