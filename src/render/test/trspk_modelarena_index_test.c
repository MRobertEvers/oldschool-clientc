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

/* The holes wait until they are more than what lives, and are then all closed. */
static void
test_compaction_waits(void)
{
    struct TRSPK_VBO* vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_D3D9);
    struct TRSPK_Triangles triangles;
    struct TRSPK_ModelArena* arena;
    uint32_t ids[400];
    printf("  compaction waits\n");
    memset(&triangles, 0, sizeof(triangles));
    arena = trspk_modelarena_create(vbo, &triangles, TRSPK_PAGE_VERTICES, 64u);
    for( int i = 0; i < 400; i++ )
    {
        ids[i] = trspk_modelarena_load(arena, i, 0, 600u);
        mark_slot(arena, ids[i]);
    }
    for( int i = 0; i < 400; i += 3 )
        trspk_modelarena_unload(arena, ids[i]);
    check(!trspk_modelarena_gc(arena).did_compact, "a third of it holes: nothing moves");
    for( int i = 1; i < 400; i += 3 )
        trspk_modelarena_unload(arena, ids[i]);
    check(trspk_modelarena_gc(arena).did_compact, "two thirds: it is packed");
    check(marks_whole(arena) && arena->orphaned_vertices == 0u, "and every live slot's data is whole");
    check(arena->write_cursor <= arena->live_vertices + 2u * 600u, "with no hole left");
    check(!trspk_modelarena_gc(arena).did_compact, "a packed arena does not move");
    trspk_modelarena_free(arena);
    trspk_triangles_free(&triangles);
    trspk_vbo_free(vbo);
}

/* What a VBO says is dirty: every vertex marked, few that were not, each once, in order. */
static void
test_dirty_spans(void)
{
    enum { PAGES = 7, VERTICES = PAGES * TRSPK_PAGE_VERTICES };
    struct TRSPK_VBO* vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_GLES2_OS1);
    uint8_t* marked = (uint8_t*)calloc(VERTICES, 1u);
    struct TRSPK_VBOSpan span = { 0u, 0u };
    int missed = 0;
    int twice = 0;
    printf("  dirty spans\n");
    for( int i = 0; i < PAGES; i++ )
        trspk_vbo_growby(vbo, TRSPK_PAGE_VERTICES);
    check(trspk_vbo_next_dirty(vbo, 0u, &span) && span.first == 0u && span.end == vbo->vertex_count, "all of it is new, one span");
    trspk_vbo_clear_dirty(vbo);
    check(!trspk_vbo_next_dirty(vbo, 0u, &span), "cleared: none");
    srand(7);
    for( int round = 0; round < 200; round++ )
    {
        uint64_t sent = 0u;
        uint64_t most = 0u;
        uint32_t last = 0u;
        memset(marked, 0, VERTICES);
        for( int m = 0; m < 1 + round % 5; m++ )
        {
            uint32_t const count = 1u + (uint32_t)rand() % (round % 7 == 0 ? 2u * TRSPK_PAGE_VERTICES : 900u);
            uint32_t const first = (uint32_t)rand() % (VERTICES - count);
            trspk_vbo_mark_dirty_range(vbo, first, count);
            memset(marked + first, 1, count);
        }
        for( uint32_t at = 0u; trspk_vbo_next_dirty(vbo, at, &span); at = span.end )
        {
            twice += span.first < last || span.end <= span.first;
            last = span.end;
            sent += span.end - span.first;
            memset(marked + span.first, 0, span.end - span.first);
        }
        for( uint32_t v = 0u; v < VERTICES; v++ )
            missed += marked[v];
        /* A span a page: no more than the pages that were touched. */
        for( uint32_t page = 0u; page < vbo->dirty_pages; page++ )
            most += vbo->dirty[page].end > vbo->dirty[page].first ? vbo->dirty[page].end - vbo->dirty[page].first : 0u;
        twice += sent != most;
        trspk_vbo_clear_dirty(vbo);
    }
    check(missed == 0, "every marked vertex is in a span");
    check(twice == 0, "each once, and no more than its page's span");
    trspk_vbo_mark_dirty_range(vbo, 10u, 5u);
    trspk_vbo_mark_dirty_range(vbo, 6u * TRSPK_PAGE_VERTICES + 100u, 804u);
    check(trspk_vbo_next_dirty(vbo, 0u, &span) && span.first == 10u && span.end == 15u, "a write at the start");
    check(trspk_vbo_next_dirty(vbo, span.end, &span) && span.end - span.first == 804u, "and one at the end send nothing between");
    trspk_vbo_set_dirty(vbo);
    check(trspk_vbo_next_dirty(vbo, 0u, &span) && span.first == 0u && span.end == vbo->vertex_count, "all of it");
    free(marked);
    trspk_vbo_free(vbo);
}

/* A loc has one baked pose: its cycle leaves the arena with one slot, whatever its
 * length, and a pose drawn in this frame stays until the next bake. */
static void
test_one_pose_a_loc(void)
{
    enum { LOCS = 235, DRAWN = 130, CYCLE = 26, VERTICES = 804, FRAMES = 400 };
    struct TRSPK_VBO* vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_GLES2_OS1);
    struct TRSPK_Triangles triangles;
    struct TRSPK_ModelArena* arena;
    struct TRSPK_PoseTable table;
    uint32_t span = 0u;
    uint32_t base = 0u;
    int baked = 0;
    int changes = 0;
    int slots = 0;
    int whole = 1;
    printf("  one baked pose a loc\n");
    memset(&triangles, 0, sizeof(triangles));
    memset(&table, 0, sizeof(table));
    arena = trspk_modelarena_create(vbo, &triangles, TRSPK_PAGE_VERTICES, 64u);
    trspk_pose_table_init(&table);
    for( int frame = 0; frame < FRAMES; frame++ )
    {
        trspk_pose_table_tick(&table);
        (void)trspk_pose_cache_trim(&table, arena, TRSPK_POSE_CACHE_LOW_VERTICES);
        if( trspk_modelarena_gc(arena).did_compact )
        {
            trspk_pose_table_clear(&table);
            for( uint32_t i = 0u; i < arena->slot_count; i++ )
                if( trspk_modelslot_is_alive(&arena->slots[i]) )
                    trspk_pose_table_relocate(&table, arena->slots[i].element_id, 0,
                        arena->slots[i].pose_id / TRSPK_POSE_TRACK_COUNT, arena->slots[i].vertex_base);
        }
        for( int d = 0; d < DRAWN; d++ )
        {
            /* Each moves on every fifth frame, all at their own time. */
            int const loc = (d + frame / 50) % LOCS;
            int const pose = ((frame + loc) / 5) % CYCLE;
            changes += (frame + loc) % 5 == 0;
            if( trspk_pose_table_get(&table, loc, 0, pose, &base) )
                continue;
            trspk_pose_replace(&table, arena, loc, 0, pose);
            {
                uint32_t const slot = trspk_modelarena_load(arena, loc, pose * TRSPK_POSE_TRACK_COUNT, VERTICES);
                mark_slot(arena, slot);
                trspk_pose_table_set(&table, loc, 0, pose, arena->slots[slot].vertex_base);
            }
            baked++;
        }
        span = arena->write_cursor > span ? arena->write_cursor : span;
        whole &= frame % 40 != 0 || marks_whole(arena);
    }
    for( uint32_t i = 0u; i < arena->slot_count; i++ )
        slots += trspk_modelslot_is_alive(&arena->slots[i]);
    printf("    %d bakes for %d changes, %d slots, %u vertices at most\n", baked, changes, slots, (unsigned)span);
    check(baked <= changes + LOCS, "a pose is baked when it changes, and not otherwise");
    check(slots <= LOCS, "one slot a loc");
    check(span <= 2u * LOCS * VERTICES + DRAWN * VERTICES, "the arena is no longer than they need");
    check(whole, "every slot's data stays whole");
    /* Two poses of one loc in one frame: both stand. */
    {
        uint32_t other = 0u;
        trspk_pose_table_tick(&table);
        for( int pose = 100; pose < 102; pose++ )
        {
            trspk_pose_replace(&table, arena, 0, 0, pose);
            trspk_pose_table_set(&table, 0, 0, pose,
                arena->slots[trspk_modelarena_load(arena, 0, pose * TRSPK_POSE_TRACK_COUNT, VERTICES)].vertex_base);
        }
        check(trspk_pose_table_get(&table, 0, 0, 100, &base) && trspk_pose_table_get(&table, 0, 0, 101, &other) &&
                base != other,
            "a pose this frame has drawn is not written over");
    }
    trspk_pose_table_free(&table);
    trspk_modelarena_free(arena);
    trspk_triangles_free(&triangles);
    trspk_vbo_free(vbo);
}

/* A field of swaying locs: every frame each of them is baked in its next pose, and its
 * oldest one goes. The arena stays within twice what lives in it, and whole. */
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
        (void)trspk_modelarena_gc(arena);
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
    test_dirty_spans();
    test_one_pose_a_loc();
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
        /* And all of them once more: now the ranges are more than what lives. */
        for( e = 0; e < ELEMENTS; e++ )
            trspk_modelarena_unload_element(arena, e);
        for( e = 0; e < ELEMENTS; e++ )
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

    test_compaction_waits();

    if( g_failures )
    {
        printf("%d failures\n", g_failures);
        return 1;
    }
    printf("All trspk model arena index tests passed.\n");
    return 0;
}
