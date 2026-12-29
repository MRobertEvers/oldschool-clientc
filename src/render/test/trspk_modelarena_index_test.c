/* The indexed find must answer exactly what the old scan answered.
 *
 * trspk_modelarena_find used to walk every slot; it is now a hash bucket
 * chained through the slots. That is a real data structure with real ways to
 * be wrong -- a stale bucket head after a free, an entry lost when the table
 * grows and rehashes, a slot still reachable after clear() -- and every one of
 * those shows up as a model drawn with another model's geometry rather than as
 * a crash.
 *
 * So every check here is against a brute-force scan of the slots performed in
 * this file. Whatever the index says, the scan is the truth.
 *
 *   make test-trspk-modelarena-index
 */
#include "core/trspk_bake.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_pose.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ELEMENTS 64
#define POSES 8

static int g_failures = 0;

static void
check(
    int ok,
    const char* what)
{
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if( !ok )
        g_failures++;
}

/* What the old implementation did, kept as the oracle. */
static uint32_t
reference_find(const struct TRSPK_ModelArena* arena, int element_id, int pose_id)
{
    uint32_t i;
    for( i = 0u; i < arena->slot_count; ++i )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[i];
        if( (slot->flags & TRSPK_MODELSLOT_FLAG_ALIVE) != 0u &&
            slot->element_id == element_id && slot->pose_id == pose_id )
            return i;
    }
    return TRSPK_MODELSLOT_NULL_IDX;
}

static void
check_all(const struct TRSPK_ModelArena* arena, const char* what)
{
    int e;
    int p;
    for( e = 0; e < ELEMENTS; e++ )
    {
        for( p = 0; p < POSES; p++ )
        {
            uint32_t want = reference_find(arena, e, p);
            uint32_t got = trspk_modelarena_find(arena, e, p);
            if( want != got )
            {
                printf("  FAIL %s: (%d,%d) index says %u, scan says %u\n",
                    what, e, p, (unsigned)got, (unsigned)want);
                g_failures++;
                return;
            }
        }
    }
    /* Keys that were never inserted must miss. */
    if( trspk_modelarena_find(arena, ELEMENTS + 5, 0) != TRSPK_MODELSLOT_NULL_IDX ||
        trspk_modelarena_find(arena, 0, POSES + 5) != TRSPK_MODELSLOT_NULL_IDX )
    {
        printf("  FAIL %s: absent key was found\n", what);
        g_failures++;
    }
}

/* Every vertex of a live slot carries its slot's mark (written at load): a
 * move that lost or crossed data shows here. */
static void
mark_slot(
    struct TRSPK_ModelArena* arena,
    uint32_t slot_index)
{
    const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
    for( uint32_t k = 0u; k < slot->vertex_count; k++ )
    {
        uint32_t const mark = 0x5a000000u | slot_index;
        memcpy(trspk_vbo_at(arena->vbo, slot->vertex_base + k), &mark, sizeof(mark));
    }
}

static int
marks_whole(const struct TRSPK_ModelArena* arena)
{
    for( uint32_t i = 0u; i < arena->slot_count; i++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[i];
        if( !trspk_modelslot_is_alive(slot) )
            continue;
        for( uint32_t k = 0u; k < slot->vertex_count; k++ )
        {
            uint32_t mark;
            memcpy(&mark, trspk_vbo_at(arena->vbo, slot->vertex_base + k), sizeof(mark));
            if( mark != (0x5a000000u | i) )
                return 0;
        }
    }
    return 1;
}

/* A compaction a step at a time (trspk_modelarena_gc_budget): each step moves
 * about its budget, the arena is whole after every step, the next step goes on
 * though the holes are under a quarter by then, and the end is the packing one
 * whole gc makes. Run twice, stepped and whole, from the same arena. */
static void
test_stepped_compaction(void)
{
    uint32_t end_whole = 0u;
    printf("  stepped compaction\n");
    for( int stepped = 0; stepped < 2; stepped++ )
    {
        struct TRSPK_VBO* svbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_D3D9);
        struct TRSPK_Triangles stri;
        struct TRSPK_ModelArena* sarena;
        uint32_t ids[400];
        int steps = 0;
        int whole_each = 1;
        int over = 0;
        memset(&stri, 0, sizeof(stri));
        sarena = trspk_modelarena_create(svbo, &stri, TRSPK_PAGE_VERTICES, 64u);
        /* Past a page, so the quarter rule is in play: 400 slots of 600. */
        for( int i = 0; i < 400; i++ )
        {
            ids[i] = trspk_modelarena_load(sarena, i, 0, 600u);
            mark_slot(sarena, ids[i]);
        }
        /* A third of them go, spread through the arena: past the quarter. */
        for( int i = 0; i < 400; i += 3 )
            trspk_modelarena_unload(sarena, ids[i]);
        if( !stepped )
        {
            (void)trspk_modelarena_gc(sarena);
            end_whole = sarena->write_cursor;
            check(marks_whole(sarena) && !sarena->compacting, "a whole gc packs and keeps every slot's data");
        }
        else
        {
            do
            {
                uint32_t bases[400];
                uint32_t moved = 0u;
                for( uint32_t i = 0u; i < sarena->slot_count; i++ )
                    bases[i] = sarena->slots[i].vertex_base;
                (void)trspk_modelarena_gc_budget(sarena, 6000u);
                for( uint32_t i = 0u; i < sarena->slot_count; i++ )
                    if( trspk_modelslot_is_alive(&sarena->slots[i]) && sarena->slots[i].vertex_base != bases[i] )
                        moved += sarena->slots[i].vertex_count;
                over += moved > 6000u + 600u ? 1 : 0;
                whole_each &= marks_whole(sarena);
                steps++;
            } while( sarena->compacting && steps < 1000 );
            check(steps > 3, "the compaction took several steps");
            check(over == 0, "no step moved more than its budget and one slot");
            check(whole_each, "every step left every live slot's data whole");
            check(!sarena->compacting && sarena->orphaned_vertices == 0u, "the last step ended the compaction");
            check(sarena->write_cursor == end_whole, "the stepped end packs as a whole gc does");
            /* Nothing left to move: a further gc moves nothing. */
            check(!trspk_modelarena_gc_budget(sarena, 6000u).did_compact, "a packed arena does not move");
        }
        trspk_modelarena_free(sarena);
        trspk_triangles_free(&stri);
        trspk_vbo_free(svbo);
    }
}

/* A field of swaying locs: every frame each of them is baked in its next pose, and its
 * oldest one goes. More is loaded and unloaded a frame than a step moves; the arena
 * stays within twice what lives in it all the same, and whole. */
static void
test_compaction_keeps_up(void)
{
    enum { LOCS = 130, KEPT = 5, VERTICES = 804, FRAMES = 300 };
    struct TRSPK_VBO* vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_D3D9);
    struct TRSPK_Triangles triangles;
    struct TRSPK_ModelArena* arena;
    uint64_t span = 0u;
    int bounded = 1;
    int whole = 1;
    printf("  compaction keeps up\n");
    memset(&triangles, 0, sizeof(triangles));
    arena = trspk_modelarena_create(vbo, &triangles, TRSPK_PAGE_VERTICES, 64u);
    for( int frame = 0; frame < FRAMES; frame++ )
    {
        for( int loc = 0; loc < LOCS; loc++ )
        {
            if( frame >= KEPT )
                trspk_modelarena_unload(arena, trspk_modelarena_find(arena, loc, frame - KEPT));
            mark_slot(arena, trspk_modelarena_load(arena, loc, frame, VERTICES));
        }
        (void)trspk_modelarena_gc_budget(arena, TRSPK_MODELARENA_GC_STEP_VERTICES);
        bounded &= arena->write_cursor <= TRSPK_PAGE_VERTICES || arena->write_cursor <= arena->live_vertices * 2u;
        whole &= frame % 50 != 0 || marks_whole(arena);
        span = arena->write_cursor > span ? arena->write_cursor : span;
    }
    printf("    %u live, %u at most\n", (unsigned)arena->live_vertices, (unsigned)span);
    check(bounded, "after a gc the arena spans twice its live vertices at most");
    check(whole, "every live slot's data stays whole");
    check(span / TRSPK_PAGE_VERTICES < TRSPK_BAKE_POSE_PAGE_MAX / 4u, "it stays far under the page list");
    trspk_modelarena_free(arena);
    trspk_triangles_free(&triangles);
    trspk_vbo_free(vbo);
}

int
main(void)
{
    struct TRSPK_VBO* vbo;
    struct TRSPK_Triangles triangles;
    struct TRSPK_ModelArena* arena;
    uint32_t slots[ELEMENTS][POSES];
    int e;
    int p;

    printf("trspk-modelarena-index\n");
    test_compaction_keeps_up();

    vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_D3D9);
    if( !vbo )
    {
        fprintf(stderr, "no vbo\n");
        return 1;
    }
    memset(&triangles, 0, sizeof(triangles));
    /* A small initial capacity on purpose: the table has to grow and rehash
     * several times over the loop below, which is where entries get lost. */
    arena = trspk_modelarena_create(vbo, &triangles, 3u, 4u);
    if( !arena )
    {
        fprintf(stderr, "no arena\n");
        return 1;
    }

    for( e = 0; e < ELEMENTS; e++ )
        for( p = 0; p < POSES; p++ )
            slots[e][p] = trspk_modelarena_load(arena, e, p, 3u);
    check_all(arena, "after loading every key");

    /* Every slot must still be findable at its own index. */
    for( e = 0; e < ELEMENTS; e++ )
    {
        for( p = 0; p < POSES; p++ )
        {
            if( trspk_modelarena_find(arena, e, p) != slots[e][p] )
            {
                printf("  FAIL (%d,%d) does not resolve to the slot load returned\n", e, p);
                g_failures++;
                e = ELEMENTS;
                break;
            }
        }
    }
    printf("  ok   every loaded key resolves to its own slot\n");

    /* Unload a scattered third, including bucket heads and chain interiors. */
    for( e = 0; e < ELEMENTS; e++ )
        for( p = 0; p < POSES; p++ )
            if( ((e * POSES) + p) % 3 == 0 )
                trspk_modelarena_unload(arena, slots[e][p]);
    check_all(arena, "after a scattered unload");
    printf("  ok   unloaded keys miss, survivors still hit\n");

    /* Reload them, which reuses freed slots off the free list. */
    for( e = 0; e < ELEMENTS; e++ )
        for( p = 0; p < POSES; p++ )
            if( ((e * POSES) + p) % 3 == 0 )
                slots[e][p] = trspk_modelarena_load(arena, e, p, 3u);
    check_all(arena, "after reloading into freed slots");
    printf("  ok   reload through the free list stays consistent\n");

    /* Whole elements at once, the path the renderer uses on despawn. */
    for( e = 0; e < ELEMENTS; e += 7 )
        trspk_modelarena_unload_element(arena, e);
    check_all(arena, "after unload_element");
    printf("  ok   unload_element removes every pose of the element\n");

    /* Reload those elements before any gc: every load takes a freed slot
     * off the free list and a new range at write_cursor, and the old range
     * is described by no slot at all. gc must still find and reclaim it --
     * GL3's static arena leaked 30M vertices this way in Ocellus phase 2. */
    {
        uint32_t alive_vertices = 0u;
        uint32_t i;
        struct TRSPK_ModelArenaGCResult gc;

        for( e = 0; e < ELEMENTS; e += 7 )
            for( p = 0; p < POSES; p++ )
                slots[e][p] = trspk_modelarena_load(arena, e, p, 3u);
        for( i = 0u; i < arena->slot_count; ++i )
            if( (arena->slots[i].flags & TRSPK_MODELSLOT_FLAG_ALIVE) != 0u )
                alive_vertices += arena->slots[i].vertex_count;
        if( arena->write_cursor <= alive_vertices )
        {
            printf("  FAIL the reload left no orphaned range to reclaim (cursor %u, alive %u)\n",
                (unsigned)arena->write_cursor, (unsigned)alive_vertices);
            g_failures++;
        }
        gc = trspk_modelarena_gc(arena);
        if( !gc.did_compact || arena->write_cursor != alive_vertices ||
            arena->orphaned_vertices != 0u )
        {
            printf("  FAIL gc left %u vertices for %u alive (compacted %d)\n",
                (unsigned)arena->write_cursor, (unsigned)alive_vertices, (int)gc.did_compact);
            g_failures++;
        }
        else
            printf("  ok   gc reclaims ranges orphaned by free-list reuse\n");
        check_all(arena, "after gc of orphaned ranges");
    }

    trspk_modelarena_clear(arena);
    for( e = 0; e < ELEMENTS; e++ )
    {
        for( p = 0; p < POSES; p++ )
        {
            if( trspk_modelarena_find(arena, e, p) != TRSPK_MODELSLOT_NULL_IDX )
            {
                printf("  FAIL (%d,%d) still found after clear\n", e, p);
                g_failures++;
                e = ELEMENTS;
                break;
            }
        }
    }
    printf("  ok   clear leaves nothing reachable\n");

    /* And the arena is still usable afterwards. */
    slots[0][0] = trspk_modelarena_load(arena, 11, 3, 3u);
    if( trspk_modelarena_find(arena, 11, 3) != slots[0][0] )
    {
        printf("  FAIL reload after clear\n");
        g_failures++;
    }
    else
        printf("  ok   the arena still works after clear\n");

    trspk_modelarena_free(arena);
    trspk_triangles_free(&triangles);
    trspk_vbo_free(vbo);

    /* The pose cache's cap (trspk_pose_cache_trim): a region's animated
     * scenery bakes a pose per frame drawn. Past the cap the least recently
     * drawn go, slot and table entry both; what was drawn this frame or the
     * last never does; under the cap nothing is touched; and the order
     * survives a compaction's relocate. */
    {
        struct TRSPK_PoseTable table;
        struct TRSPK_VBO* pvbo = trspk_vbo_create(0u, TRSPK_VERTEX_FORMAT_D3D9);
        struct TRSPK_Triangles ptri;
        struct TRSPK_ModelArena* parena;
        uint32_t base;
        int ok = 1;
        memset(&ptri, 0, sizeof(ptri));
        memset(&table, 0, sizeof(table));
        trspk_pose_table_init(&table);
        parena = trspk_modelarena_create(pvbo, &ptri, TRSPK_PAGE_VERTICES, 64u);
        /* 40 frames of one loc, 300 vertices each, one baked per frame drawn. */
        for( int f = 0; f < 40; f++ )
        {
            uint32_t const slot = trspk_modelarena_load(parena, 5, f * TRSPK_POSE_TRACK_COUNT + 1, 300u);
            trspk_pose_table_set(&table, 5, 1, f, trspk_modelarena_get(parena, slot)->vertex_base);
            trspk_pose_table_tick(&table);
        }
        if( parena->live_vertices != 40u * 300u )
            ok = 0;
        if( trspk_pose_cache_trim(&table, parena, 40u * 300u) != 0u )
            ok = 0;
        check(ok, "under the cap the cache is left alone");

        /* Frame 3 drawn again now: it is the newest, not the fourth oldest. */
        ok = trspk_pose_table_get(&table, 5, 1, 3, &base);
        {
            uint32_t const evicted = trspk_pose_cache_trim(&table, parena, 20u * 300u);
            uint64_t const cap = 20u * 300u;
            ok = ok && evicted > 0u && parena->live_vertices <= cap - cap / 4u;
        }
        ok = ok && trspk_pose_table_get(&table, 5, 1, 3, &base);  /* drawn this frame: kept */
        ok = ok && trspk_pose_table_get(&table, 5, 1, 39, &base); /* the newest bake: kept */
        ok = ok && !trspk_pose_table_get(&table, 5, 1, 0, &base); /* the oldest: gone */
        ok = ok && trspk_modelarena_find(parena, 5, 0 * TRSPK_POSE_TRACK_COUNT + 1) == TRSPK_MODELSLOT_NULL_IDX;
        check(ok, "past the cap the least recently drawn go, slot and pose");

        /* A compaction's relocate keeps each pose's age. */
        {
            uint32_t stamp_before = table.elements[5].tracks[1].stamp[39];
            trspk_modelarena_gc(parena);
            trspk_pose_table_clear(&table);
            for( uint32_t i = 0u; i < parena->slot_count; i++ )
            {
                const struct TRSPK_ModelSlot* slot = &parena->slots[i];
                if( trspk_modelslot_is_alive(slot) )
                    trspk_pose_table_relocate(&table, slot->element_id,
                        slot->pose_id % TRSPK_POSE_TRACK_COUNT, slot->pose_id / TRSPK_POSE_TRACK_COUNT,
                        slot->vertex_base);
            }
            check(table.elements[5].tracks[1].stamp[39] == stamp_before,
                  "a compaction's relocate keeps the order");
        }
        trspk_modelarena_free(parena);
        trspk_triangles_free(&ptri);
        trspk_vbo_free(pvbo);
        trspk_pose_table_free(&table);
    }

    test_stepped_compaction();

    if( g_failures )
    {
        printf("%d failures\n", g_failures);
        return 1;
    }
    printf("All trspk model arena index tests passed.\n");
    return 0;
}
