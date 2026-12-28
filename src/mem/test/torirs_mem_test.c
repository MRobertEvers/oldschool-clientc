/* torirs_mem: groups, arenas, pools, marks, scopes, moves, and the walk.
 *
 *   torirs_mem_test            every case, plus each death case in a child
 *                              process that must ABORT (a failure that
 *                              returns is the bug this allocator exists to
 *                              catch)
 *   torirs_mem_test <case>     run one death case in this process
 *
 * Run it three ways: as built, with TORIRS_ARENAS=off, and built -DNDEBUG.
 * The death cases that only abort in a debug build are skipped under NDEBUG.
 */
#include "mem/torirs_mem.h"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static void
check_aligned(
    const void* p,
    uintptr_t align)
{
    CHECK(((uintptr_t)p & (align - 1)) == 0);
}

/* ---- Cases that must pass ------------------------------------------------ */

static void
test_heap(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "heap", ToriMem_Process());
    char* a = ToriMem_Alloc(&g, 100);
    int* b = ToriMem_Calloc(&g, 10, sizeof(int));
    for( int i = 0; i < 10; i++ )
        CHECK(b[i] == 0);
    char* s = ToriMem_Strndup(&g, "abcdef", 3);
    CHECK(strcmp(s, "abc") == 0);
    CHECK(g.live_blocks == 3);
    a = ToriMem_Realloc(&g, a, 5000);
    memset(a, 1, 5000);
    CHECK(g.live_blocks == 3);
    CHECK(g.live_bytes == 5000 + 40 + 4);
    CHECK(ToriMem_GroupOf(a) == &g);
    ToriMem_Free(&g, a);
    ToriMem_Free(&g, b);
    ToriMem_Free(&g, s);
    ToriMem_Free(&g, NULL);
    CHECK(g.live_blocks == 0);
    CHECK(ToriMem_Realloc(&g, ToriMem_Alloc(&g, 8), 0) == NULL);
    ToriMem_GroupEnd(&g);
}

static void
test_arena(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "arena", ToriMem_Process(), 1024);
    void* a = ToriMem_Alloc(&g, 24);
    void* b = ToriMem_Alloc(&g, 40);
    void* c = ToriMem_Alloc(&g, 8);
    check_aligned(a, 16);
    check_aligned(b, 16);
    check_aligned(c, 16);
    CHECK(g.live_blocks == 3);
    ToriMem_Free(&g, b); /* not last: marked freed */
    ToriMem_Free(&g, c); /* last: space given back */
    void* d = ToriMem_Alloc(&g, 8);
    if( ToriMem_ArenasOn() )
        CHECK(d == c); /* the popped space is reused */
    ToriMem_Free(&g, d);
    ToriMem_Free(&g, a);
    CHECK(g.live_blocks == 0);

    /* A request larger than a chunk gets a chunk of its own, and a reset does
     * not keep it. */
    unsigned char* big = ToriMem_Alloc(&g, 5000);
    memset(big, 7, 5000);
    ToriMem_Free(&g, big);
    if( ToriMem_ArenasOn() )
    {
        intptr_t held = g.chunk_bytes;
        CHECK(held >= 5000);
        ToriMem_GroupReset(&g);
        CHECK(g.chunk_bytes < held);
        CHECK(g.chunk_bytes <= 1024);
    }

    /* Many small blocks span chunks. */
    void* many[200];
    for( int i = 0; i < 200; i++ )
        many[i] = ToriMem_Calloc(&g, 1, 33);
    for( int i = 0; i < 200; i++ )
        ToriMem_Free(&g, many[i]);
    CHECK(g.live_blocks == 0);
    ToriMem_GroupReset(&g);
    void* again = ToriMem_Alloc(&g, 16);
    ToriMem_Free(&g, again);
    ToriMem_GroupEnd(&g);
}

static void
test_arena_realloc(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "vec", ToriMem_Process(), 4096);
    int* v = NULL;
    int n = 0;
    int cap = 0;
    for( int i = 0; i < 1000; i++ )
    {
        if( n == cap )
        {
            cap = cap ? cap * 2 : 4;
            v = ToriMem_Realloc(&g, v, (size_t)cap * sizeof(int));
        }
        v[n++] = i;
    }
    for( int i = 0; i < 1000; i++ )
        CHECK(v[i] == i);
    CHECK(g.live_blocks == 1);
    /* A block that is not last moves. */
    void* other = ToriMem_Alloc(&g, 8);
    v = ToriMem_Realloc(&g, v, 2000 * sizeof(int));
    for( int i = 0; i < 1000; i++ )
        CHECK(v[i] == i);
    ToriMem_Free(&g, other);
    ToriMem_Free(&g, v);
    ToriMem_GroupEnd(&g);
}

static void
test_marks(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "scratch", ToriMem_Process(), 512);
    void* keep = ToriMem_Alloc(&g, 32);
    struct ToriMem_Mark outer = ToriMem_Mark(&g);
    for( int i = 0; i < 50; i++ )
        ToriMem_Alloc(&g, 40); /* released by the rewind, not freed one by one */
    struct ToriMem_Mark inner = ToriMem_Mark(&g);
    void* x = ToriMem_Alloc(&g, 16);
    ToriMem_Free(&g, x);
    void* y = ToriMem_Alloc(&g, 16);
    ToriMem_Free(&g, y);
    ToriMem_CheckedRewind(&g, inner); /* everything since inner was freed */
    ToriMem_Rewind(&g, outer);
    CHECK(g.live_blocks == 1);
    ToriMem_Free(&g, keep);
    ToriMem_GroupReset(&g);
    ToriMem_GroupEnd(&g);
}

static void
test_pool(void)
{
    struct ToriMem_Group pool;
    ToriMem_PoolInit(&pool, "tasks", ToriMem_Process(), 1024);
    struct ToriMem_Group t1;
    ToriMem_ArenaInit(&t1, "task:a", &pool, 0);
    void* a = ToriMem_Alloc(&t1, 100);
    CHECK(pool.live_children == 1);
    ToriMem_Free(&t1, a);
    ToriMem_GroupEnd(&t1);
    CHECK(pool.live_children == 0);
    if( ToriMem_ArenasOn() )
        CHECK(pool.chunk_bytes == 1024); /* the chunk came back to the pool */

    struct ToriMem_Group t2;
    ToriMem_ArenaInit(&t2, "task:b", &pool, 0);
    void* b = ToriMem_Alloc(&t2, 100);
    if( ToriMem_ArenasOn() )
    {
        CHECK(pool.chunk_bytes == 0); /* and was reused */
        CHECK(b == a);
    }
    ToriMem_Free(&t2, b);
    ToriMem_GroupEnd(&t2);
    ToriMem_GroupEnd(&pool);
}

static void
test_scope_and_lib(void)
{
    struct ToriMem_Group lib;
    struct ToriMem_Group task;
    ToriMem_GroupInit(&lib, "lib:test", ToriMem_Process());
    ToriMem_ArenaInit(&task, "task", ToriMem_Process(), 1024);

    void* outside = ToriMem_LibMalloc(16, &lib);
    CHECK(ToriMem_GroupOf(outside) == &lib);

    struct ToriMem_Scope s = ToriMem_ScopeEnter(&task);
    void* inside = ToriMem_LibCalloc(4, 4, &lib);
    void* grown = ToriMem_LibRealloc(ToriMem_LibMalloc(8, &lib), 64, &lib);
    ToriMem_ScopeLeave(s);
    CHECK(ToriMem_GroupOf(inside) == &task);
    CHECK(ToriMem_GroupOf(grown) == &task);

    /* A library frees outside the scope: the header names the group. */
    ToriMem_LibFree(inside, &lib);
    ToriMem_LibFree(grown, &lib);
    ToriMem_LibFree(outside, &lib);
    ToriMem_LibFree(NULL, &lib);
    CHECK(task.live_blocks == 0);
    CHECK(lib.live_blocks == 0);
    ToriMem_GroupEnd(&task);
    ToriMem_GroupEnd(&lib);
}

static void
test_move(void)
{
    struct ToriMem_Group cache;
    struct ToriMem_Group other;
    struct ToriMem_Group task;
    ToriMem_GroupInit(&cache, "cache", ToriMem_Process());
    ToriMem_GroupInit(&other, "other", ToriMem_Process());
    ToriMem_ArenaInit(&task, "task", ToriMem_Process(), 1024);

    /* heap -> heap: same address */
    char* h = ToriMem_Strdup(&other, "hello");
    char* moved = ToriMem_Move(h, &other, &cache);
    CHECK(moved == h);
    CHECK(ToriMem_GroupOf(moved) == &cache);
    CHECK(other.live_blocks == 0);
    CHECK(cache.live_blocks == 1);

    /* arena -> heap: copied */
    char* t = ToriMem_Strdup(&task, "decoded");
    char* kept = ToriMem_Move(t, &task, &cache);
    CHECK(strcmp(kept, "decoded") == 0);
    CHECK(ToriMem_GroupOf(kept) == &cache);
    CHECK(task.live_blocks == 0);

    /* adopt: the source group is read from the block */
    char* stolen = ToriMem_Adopt(ToriMem_Strdup(&other, "stolen"), &cache);
    CHECK(ToriMem_GroupOf(stolen) == &cache);
    ToriMem_Free(&cache, stolen);

    ToriMem_Free(&cache, moved);
    ToriMem_Free(&cache, kept);
    ToriMem_GroupEnd(&task);
    ToriMem_GroupEnd(&other);
    ToriMem_GroupEnd(&cache);
}

static void
test_frame(void)
{
    struct ToriMem_Group* f = ToriMem_Frame();
    for( int frame = 0; frame < 3; frame++ )
    {
        struct ToriMem_Mark m = ToriMem_Mark(f);
        int* route = ToriMem_Alloc(f, 104 * 104 * sizeof(int));
        route[0] = 1;
        ToriMem_Rewind(f, m);
        char* s = ToriMem_Strdup(f, "per-op string");
        ToriMem_Free(f, s);
        ToriMem_FrameEnd();
    }
}

static void
test_nested_groups(void)
{
    struct ToriMem_Group session;
    struct ToriMem_Group scene;
    ToriMem_GroupInit(&session, "session", ToriMem_Process());
    ToriMem_ArenaInit(&scene, "scene", &session, 4096);
    void* tile = ToriMem_Alloc(&scene, 64);
    void* store = ToriMem_Alloc(&session, 64);
    ToriMem_Free(&scene, tile);
    ToriMem_GroupReset(&scene); /* region rebuild */
    ToriMem_GroupEnd(&scene);   /* logout: scene first */
    ToriMem_Free(&session, store);
    ToriMem_GroupEnd(&session);
}

/* Pages: charged to the group that takes them, handed out again by size once
 * given back -- the same memory, not new -- and an ended group proves they
 * all came back. With arenas off a give-back frees, for ASan. */
static void
test_pages(void)
{
    struct ToriMem_Group g;
    size_t const page = (size_t)256 * 1024;
    size_t const other = (size_t)512 * 1024;
    ToriMem_GroupInit(&g, "paged", ToriMem_Process());
    size_t const pool_before = ToriMem_PagePoolBytes();

    unsigned char* a = ToriMem_PageAlloc(&g, page);
    unsigned char* b = ToriMem_PageAlloc(&g, page);
    unsigned char* c = ToriMem_PageAlloc(&g, other);
    check_aligned(a, 16);
    memset(a, 1, page);
    memset(b, 2, page);
    memset(c, 3, other);
    CHECK(g.live_blocks == 3);
    CHECK(g.live_bytes == (intptr_t)(2 * page + other));
    CHECK(ToriMem_GroupOf(a) == &g);

    ToriMem_PageFree(&g, a);
    ToriMem_PageFree(&g, c);
    CHECK(g.live_blocks == 1);
    if( ToriMem_ArenasOn() )
    {
        CHECK(ToriMem_PagePoolBytes() == pool_before + page + other);
        /* The next page of a size is the one given back; the other size's
         * page waits for its own. */
        unsigned char* again = ToriMem_PageAlloc(&g, page);
        CHECK(again == a);
        CHECK(ToriMem_PagePoolBytes() == pool_before + other);
        unsigned char* again_other = ToriMem_PageAlloc(&g, other);
        CHECK(again_other == c);
        ToriMem_PageFree(&g, again);
        ToriMem_PageFree(&g, again_other);

        /* A class kept busy keeps its free pages; one left idle for
         * TORIMEM_PAGE_IDLE_FRAMES frames gives them back to malloc. */
        CHECK(ToriMem_PagePoolBytes() >= page + other);
        for( unsigned f = 0; f + 1u < TORIMEM_PAGE_IDLE_FRAMES; f++ )
        {
            ToriMem_PageFree(&g, ToriMem_PageAlloc(&g, page));
            ToriMem_FrameEnd();
        }
        CHECK(ToriMem_PagePoolBytes() >= page + other);
        ToriMem_FrameEnd();
        /* `other` has now been idle the whole span; `page` was used a frame ago. */
        CHECK(ToriMem_PagePoolBytes() >= page);
        CHECK(ToriMem_PagePoolBytes() < page + other);
        for( unsigned f = 0; f < TORIMEM_PAGE_IDLE_FRAMES; f++ )
            ToriMem_FrameEnd();
        CHECK(ToriMem_PagePoolBytes() == 0);

        /* An explicit release (a renderer's end) gives back every free page. */
        ToriMem_PageFree(&g, ToriMem_PageAlloc(&g, page));
        CHECK(ToriMem_PagePoolBytes() == page);
        ToriMem_PagePoolRelease();
        CHECK(ToriMem_PagePoolBytes() == 0);
    }
    else
    {
        CHECK(ToriMem_PagePoolBytes() == pool_before);
    }
    ToriMem_PageFree(&g, b);
    ToriMem_PageFree(&g, NULL);
    CHECK(g.live_blocks == 0);
    CHECK(g.live_bytes == 0);
    ToriMem_GroupEnd(&g);

    /* A big ordinary block is counted; pages are not. */
    {
        struct ToriMem_Group big;
        intptr_t const before = ToriMem_BigBlocks();
        ToriMem_GroupInit(&big, "big", ToriMem_Process());
        void* block = ToriMem_Alloc(&big, TORIMEM_BIG_BLOCK_BYTES + 1);
        void* small = ToriMem_Alloc(&big, TORIMEM_BIG_BLOCK_BYTES);
        void* pg = ToriMem_PageAlloc(&big, TORIMEM_BIG_BLOCK_BYTES * 2);
        CHECK(ToriMem_BigBlocks() == before + 1);
        ToriMem_Free(&big, block);
        ToriMem_Free(&big, small);
        ToriMem_PageFree(&big, pg);
        ToriMem_GroupEnd(&big);
    }
}

/* Whether this run's arenas walk at reset: what ToriMem's failure policy says
 * (a debug build, TORIRS_MEM_STRICT=1, or arenas off). */
static int
expect_walk(void)
{
    char const* strict = getenv("TORIRS_MEM_STRICT");
    return TORIMEM_DEBUG || !ToriMem_ArenasOn() || (strict && strict[0] && strict[0] != '0');
}

static double
now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* The walk at Reset/End/CheckedRewind is a debug, strict or off-switch check.
 * Proved by count: every block the walk visits is counted
 * (ToriMem_ArenaWalkedBlocks), and a release reset of 200,000 freed blocks
 * must visit none, while a checking one visits each exactly once. */
static void
test_walk_modes(void)
{
    enum { N = 200000 };
    static void* blocks[N];
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "walked", ToriMem_Process(), 64 * 1024);

    for( int i = 0; i < N; i++ )
        blocks[i] = ToriMem_Alloc(&g, 40);
    /* Oldest first, so only the very last free is the chunk's last and gives
     * its space back: the reset is left 199,999 headers to read, if it reads
     * any. */
    for( int i = 0; i < N; i++ )
        ToriMem_Free(&g, blocks[i]);
    intptr_t before = ToriMem_ArenaWalkedBlocks();
    double t0 = now_ms();
    ToriMem_GroupReset(&g);
    double reset_ms = now_ms() - t0;
    intptr_t walked = ToriMem_ArenaWalkedBlocks() - before;
    if( expect_walk() )
        CHECK(walked == (ToriMem_ArenasOn() ? N - 1 : 0)); /* arenas off: the list, not a walk */
    else
        CHECK(walked == 0);
    CHECK(g.live_blocks == 0);
    CHECK(g.live_bytes == 0);

    /* A rewind walks only where the arena checks; its counters come back to
     * the mark's either way. */
    void* keep = ToriMem_Alloc(&g, 16);
    struct ToriMem_Mark m = ToriMem_Mark(&g);
    for( int i = 0; i < 1000; i++ )
        ToriMem_Alloc(&g, 24);
    before = ToriMem_ArenaWalkedBlocks();
    ToriMem_Rewind(&g, m);
    walked = ToriMem_ArenaWalkedBlocks() - before;
    CHECK(walked == ((expect_walk() && ToriMem_ArenasOn()) ? 1000 : 0));
    CHECK(g.live_blocks == 1);
    CHECK(g.live_bytes == 16);
    ToriMem_Free(&g, keep);

    /* Release: a block left live is not looked for, and the reset still
     * rewinds the chunks and zeroes the counters. (Debug and strict abort
     * here: die_arena_leak, die_arena_leak_strict.) */
    if( !expect_walk() )
    {
        void* leaked = ToriMem_Alloc(&g, 32);
        (void)leaked;
        ToriMem_GroupReset(&g);
        CHECK(g.live_blocks == 0);
        void* next = ToriMem_Alloc(&g, 32);
        CHECK(next == leaked); /* the chunk was rewound */
        ToriMem_Free(&g, next);
    }
    ToriMem_GroupEnd(&g);
    printf("torirs_mem_test: reset of %d freed arena blocks: %.3f ms, walked=%s\n", N, reset_ms,
        expect_walk() ? "yes" : "no");
}

/* A zone's arena: sealed, it ends with its last block, whoever frees it. */
static void
test_sealed_arena(void)
{
    struct ToriMem_Group* pool = ToriMem_Worlds();
    intptr_t const children = pool->live_children;
    struct ToriMem_Group* a = ToriMem_ArenaNew("zone", pool, 0);
    void* blocks[40];

    ToriMem_ArenaRecycle(a);
    CHECK(pool->live_children == children + 1);
    for( int i = 0; i < 40; i++ )
        blocks[i] = ToriMem_Alloc(a, 700);
    ToriMem_ArenaSeal(a);
    for( int i = 39; i >= 0; i -= 2 )
        ToriMem_Free(a, blocks[i]);
    CHECK(pool->live_children == children + 1);
    CHECK(a->live_blocks == 20);
    for( int i = 0; i < 40; i += 2 )
        ToriMem_Free(a, blocks[i]);
    CHECK(pool->live_children == children);

    /* With nothing in it, at once. */
    a = ToriMem_ArenaNew("zone", pool, 0);
    ToriMem_ArenaSeal(a);
    CHECK(pool->live_children == children);
    ToriMem_PoolTrim(pool, 0);
}

/* A world's arena: chunks from the WORLDS pool, freed blocks recycled by size
 * class, and the next world built in the last one's chunks. */
static void
test_world_arena(void)
{
    enum
    {
        N = 20000,
        BLOCK_BYTES = TORIMEM_WORLD_BLOCK_CHUNKS * TORIMEM_WORLD_CHUNK_BYTES,
    };
    static void* blocks[N];
    struct ToriMem_Group* pool = ToriMem_Worlds();
    intptr_t pooled0 = pool->chunk_bytes;

    struct ToriMem_Group* a = ToriMem_ArenaNew("world", pool, 0);
    ToriMem_ArenaRecycle(a);
    for( int i = 0; i < N; i++ )
        blocks[i] = ToriMem_Alloc(a, 64 + (size_t)(i % 7) * 48);

    /* Recycling: a freed block that is not the last is the next block of its
     * class; another class does not take it. */
    void* x = blocks[10];
    ToriMem_Free(a, x);
    void* other = ToriMem_Alloc(a, 64 + 48 * 3); /* blocks[10] was class 64+48*3 */
    if( ToriMem_ArenasOn() )
        CHECK(other == x);
    void* far = ToriMem_Alloc(a, 3000);
    if( ToriMem_ArenasOn() )
        CHECK(far != x);
    blocks[10] = other;
    ToriMem_Free(a, far);

    /* A scratch pattern: make and free as much as is kept, in no order. The
     * arena must not grow by what was freed: fifty rounds take what one does,
     * whose blocks are 14 KB with their headers. */
    enum
    {
        ROUND_CHUNKS = 14 * 1024 / TORIMEM_WORLD_CHUNK_BYTES + 1
    };
    intptr_t held = a->chunk_bytes;
    for( int round = 0; round < 50; round++ )
    {
        void* t[64];
        for( int i = 0; i < 64; i++ )
            t[i] = ToriMem_Alloc(a, 64 + (size_t)(i % 7) * 48);
        for( int i = 0; i < 64; i += 2 )
            ToriMem_Free(a, t[i]);
        for( int i = 1; i < 64; i += 2 )
            ToriMem_Free(a, t[i]);
    }
    if( ToriMem_ArenasOn() )
        CHECK(a->chunk_bytes <= held + ROUND_CHUNKS * (intptr_t)TORIMEM_WORLD_CHUNK_BYTES);

    for( int i = N - 1; i >= 0; i-- )
        ToriMem_Free(a, blocks[i]);
    intptr_t a_chunks = a->chunk_bytes;
    intptr_t walked0 = ToriMem_ArenaWalkedBlocks();
    ToriMem_GroupDelete(a);
    if( ToriMem_ArenasOn() )
    {
        /* Given back in one step, and kept for the next world. */
        CHECK(pool->chunk_bytes >= pooled0 + a_chunks);
        CHECK(pool->pool_whole && !pool->pool_part);
        if( !expect_walk() )
            CHECK(ToriMem_ArenaWalkedBlocks() == walked0);
    }

    intptr_t const pooled = pool->chunk_bytes;
    struct ToriMem_Group* b = ToriMem_ArenaNew("world", pool, 0);
    ToriMem_ArenaRecycle(b);
    void* first = ToriMem_Alloc(b, 100);
    if( ToriMem_ArenasOn() )
    {
        CHECK(pool->chunk_bytes == pooled - (intptr_t)TORIMEM_WORLD_CHUNK_BYTES);
        /* The next arena's comes from the block that one is taken of, and a trim leaves
         * that block. */
        struct ToriMem_Block* const part = pool->pool_part;
        struct ToriMem_Group* c = ToriMem_ArenaNew("world", pool, 0);
        CHECK(part);
        void* second = ToriMem_Alloc(c, 100);
        CHECK(pool->pool_part == part);
        ToriMem_PoolTrim(pool, 0);
        CHECK(!pool->pool_whole && pool->pool_part == part);
        CHECK(pool->chunk_bytes == BLOCK_BYTES - 2 * (intptr_t)TORIMEM_WORLD_CHUNK_BYTES);
        ToriMem_Free(c, second);
        ToriMem_GroupDelete(c);
    }
    ToriMem_Free(b, first);
    ToriMem_GroupDelete(b);

    /* Idle, the pool gives its chunks back (like the page pool): not before
     * TORIMEM_PAGE_IDLE_FRAMES frames without a take or a give-back. */
    if( ToriMem_ArenasOn() )
    {
        /* A trim keeps at most what it is told to. */
        b = ToriMem_ArenaNew("world", pool, 0);
        for( int i = 0; i < 40; i++ )
            blocks[i] = ToriMem_Alloc(b, TORIMEM_WORLD_CHUNK_BYTES - 64);
        for( int i = 0; i < 40; i++ )
            ToriMem_Free(b, blocks[i]);
        ToriMem_GroupDelete(b);
        CHECK(pool->chunk_bytes == 3 * BLOCK_BYTES);
        ToriMem_PoolTrim(pool, (size_t)BLOCK_BYTES);
        CHECK(pool->chunk_bytes == BLOCK_BYTES);
        for( unsigned f = 0; f + 1 < TORIMEM_PAGE_IDLE_FRAMES; f++ )
            ToriMem_FrameEnd();
        CHECK(pool->chunk_bytes > 0);
        ToriMem_FrameEnd();
        ToriMem_FrameEnd();
        CHECK(pool->chunk_bytes == 0);
    }
}

/* ---- Cases that must abort ----------------------------------------------- */

static void
die_heap_leak(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "leaky", ToriMem_Process());
    ToriMem_Alloc(&g, 10);
    ToriMem_GroupEnd(&g);
}

static void
die_arena_leak(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "leaky_arena", ToriMem_Process(), 1024);
    ToriMem_Alloc(&g, 10);
    ToriMem_GroupReset(&g);
}

/* Run with TORIRS_MEM_STRICT=1: a release build walks again and aborts. */
static void
die_arena_leak_strict(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "leaky_arena_strict", ToriMem_Process(), 1024);
    ToriMem_Alloc(&g, 10);
    ToriMem_GroupEnd(&g);
}

/* A world arena that ends with a block still live: debug and strict abort
 * (the block would dangle in the next world's chunks). */
static void
die_world_leak(void)
{
    struct ToriMem_Group* w = ToriMem_ArenaNew("world_leaky", ToriMem_Worlds(), 0);
    ToriMem_ArenaRecycle(w);
    ToriMem_Free(w, ToriMem_Alloc(w, 40));
    ToriMem_Alloc(w, 40);
    ToriMem_Alloc(w, 24);
    ToriMem_GroupDelete(w);
}

/* A pointer used after its world: freeing it once the world's chunks went
 * back to the pool (debug: they were poisoned) aborts. */
static void
die_world_stale_free(void)
{
    struct ToriMem_Group* w = ToriMem_ArenaNew("world_stale", ToriMem_Worlds(), 0);
    ToriMem_ArenaRecycle(w);
    void* kept = ToriMem_Alloc(w, 40);
    void* last = ToriMem_Alloc(w, 40);
    ToriMem_Free(w, kept);
    ToriMem_Free(w, last);
    ToriMem_GroupDelete(w);
    struct ToriMem_Group* next = ToriMem_ArenaNew("world_next", ToriMem_Worlds(), 0);
    ToriMem_Free(next, kept);
}

static void
die_recycle_mark(void)
{
    struct ToriMem_Group* w = ToriMem_ArenaNew("world_marked", ToriMem_Worlds(), 0);
    ToriMem_ArenaRecycle(w);
    ToriMem_Mark(w);
}

static void
die_wrong_group(void)
{
    struct ToriMem_Group a;
    struct ToriMem_Group b;
    ToriMem_GroupInit(&a, "a", ToriMem_Process());
    ToriMem_GroupInit(&b, "b", ToriMem_Process());
    ToriMem_Free(&b, ToriMem_Alloc(&a, 10));
}

static void
die_double_free(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "df", ToriMem_Process(), 1024);
    void* p = ToriMem_Alloc(&g, 10);
    ToriMem_Alloc(&g, 10); /* keep p from being popped */
    ToriMem_Free(&g, p);
    ToriMem_Free(&g, p);
}

static void
die_foreign_pointer(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "g", ToriMem_Process());
    unsigned char* raw = calloc(1, 64);
    ToriMem_Free(&g, raw + 32);
}

static void
die_live_child(void)
{
    struct ToriMem_Group parent;
    struct ToriMem_Group child;
    ToriMem_GroupInit(&parent, "parent", ToriMem_Process());
    ToriMem_GroupInit(&child, "child", &parent);
    ToriMem_GroupEnd(&parent);
}

static void
die_checked_rewind(void)
{
    struct ToriMem_Group* f = ToriMem_Frame();
    struct ToriMem_Mark tick = ToriMem_Mark(f);
    ToriMem_Alloc(f, 32); /* the tick forgot to free this */
    ToriMem_CheckedRewind(f, tick);
}

static void
die_move_down(void)
{
    struct ToriMem_Group parent;
    struct ToriMem_Group child;
    ToriMem_GroupInit(&parent, "parent", ToriMem_Process());
    ToriMem_GroupInit(&child, "child", &parent);
    ToriMem_Move(ToriMem_Alloc(&parent, 8), &parent, &child);
}

static void
die_pool_alloc(void)
{
    struct ToriMem_Group pool;
    ToriMem_PoolInit(&pool, "pool", ToriMem_Process(), 1024);
    ToriMem_Alloc(&pool, 8);
}

static void
die_pool_chunk_size(void)
{
    struct ToriMem_Group pool;
    struct ToriMem_Group child;
    ToriMem_PoolInit(&pool, "pool", ToriMem_Process(), 4096);
    ToriMem_ArenaInit(&child, "child", &pool, 1024);
}

static void
die_page_leak(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "page_leak", ToriMem_Process());
    ToriMem_PageAlloc(&g, (size_t)64 * 1024);
    ToriMem_GroupEnd(&g);
}

static void
die_page_freed_as_block(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "page_as_block", ToriMem_Process());
    ToriMem_Free(&g, ToriMem_PageAlloc(&g, (size_t)64 * 1024));
}

static void
die_page_too_small(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "tiny_page", ToriMem_Process());
    ToriMem_PageAlloc(&g, 4096);
}

static void
die_page_in_arena(void)
{
    struct ToriMem_Group g;
    ToriMem_ArenaInit(&g, "paged_arena", ToriMem_Process(), 1024);
    ToriMem_PageAlloc(&g, (size_t)64 * 1024);
}

static void
die_page_double_give_back(void)
{
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "page_twice", ToriMem_Process());
    void* page = ToriMem_PageAlloc(&g, (size_t)64 * 1024);
    void* keep = ToriMem_PageAlloc(&g, (size_t)64 * 1024);
    (void)keep;
    ToriMem_PageFree(&g, page);
    ToriMem_PageFree(&g, page);
}

static void
die_big_block_churn(void)
{
    /* Run with TORIRS_MEM_STRICT=1: the second big block from one site. */
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "churn", ToriMem_Process());
    for( int i = 0; i < 2; i++ )
        ToriMem_Free(&g, ToriMem_Alloc(&g, TORIMEM_BIG_BLOCK_BYTES + 16 * (size_t)i + 1));
}

static void
die_strict_exit(void)
{
    /* Run with TORIRS_MEM_STRICT=1: an exit finding is fatal. */
    struct ToriMem_Group g;
    ToriMem_GroupInit(&g, "left_at_exit", ToriMem_Process());
    ToriMem_Alloc(&g, 10);
    ToriMem_Shutdown();
}

struct death_case
{
    const char* name;
    void (*fn)(void);
    int every_build; /* aborts under NDEBUG too */
    const char* env;
};

static const struct death_case DEATHS[] = {
    { "heap_leak", die_heap_leak, 1, NULL },
    { "arena_leak", die_arena_leak, 0, NULL },
    { "arena_leak_strict", die_arena_leak_strict, 1, "TORIRS_MEM_STRICT=1" },
    { "world_leak", die_world_leak, 0, NULL },
    { "world_leak_strict", die_world_leak, 1, "TORIRS_MEM_STRICT=1" },
    { "world_stale_free", die_world_stale_free, 0, NULL },
    { "recycle_mark", die_recycle_mark, 1, NULL },
    { "wrong_group", die_wrong_group, 0, NULL },
    { "double_free", die_double_free, 1, NULL },
    { "foreign_pointer", die_foreign_pointer, 1, NULL },
    { "live_child", die_live_child, 0, NULL },
    { "checked_rewind", die_checked_rewind, 0, NULL },
    { "move_down", die_move_down, 0, NULL },
    { "pool_alloc", die_pool_alloc, 1, NULL },
    { "pool_chunk_size", die_pool_chunk_size, 1, NULL },
    { "strict_exit", die_strict_exit, 1, "TORIRS_MEM_STRICT=1" },
    { "page_leak", die_page_leak, 1, NULL },
    { "page_freed_as_block", die_page_freed_as_block, 1, NULL },
    { "page_too_small", die_page_too_small, 1, NULL },
    { "page_in_arena", die_page_in_arena, 1, NULL },
    { "page_double_give_back", die_page_double_give_back, 1, NULL },
    { "big_block_churn", die_big_block_churn, 1, "TORIRS_MEM_STRICT=1" },
};

static int
run_death(
    const char* self,
    const struct death_case* d)
{
    pid_t pid = fork();
    if( pid == 0 )
    {
        if( d->env )
            putenv((char*)d->env);
        execl(self, self, d->name, (char*)NULL);
        _exit(99);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

int
main(
    int argc,
    char** argv)
{
    ToriMem_Init();
    if( argc > 1 )
    {
        for( size_t i = 0; i < sizeof(DEATHS) / sizeof(DEATHS[0]); i++ )
        {
            if( strcmp(argv[1], DEATHS[i].name) == 0 )
            {
                DEATHS[i].fn();
                fprintf(stderr, "death case %s returned\n", argv[1]);
                return 0;
            }
        }
        fprintf(stderr, "unknown case %s\n", argv[1]);
        return 2;
    }

    test_heap();
    test_arena();
    test_arena_realloc();
    test_marks();
    test_pool();
    test_scope_and_lib();
    test_move();
    test_frame();
    test_nested_groups();
    test_pages();
    test_walk_modes();
    test_sealed_arena();
    test_world_arena();

    int failed = 0;
    for( size_t i = 0; i < sizeof(DEATHS) / sizeof(DEATHS[0]); i++ )
    {
        if( !TORIMEM_DEBUG && !DEATHS[i].every_build )
            continue;
        if( !run_death(argv[0], &DEATHS[i]) )
        {
            fprintf(stderr, "FAIL: death case %s did not abort\n", DEATHS[i].name);
            failed = 1;
        }
    }
    if( failed )
        return 1;

    ToriMem_Shutdown();
    printf(
        "torirs_mem_test: OK (%s, arenas %s)\n",
        TORIMEM_DEBUG ? "debug" : "release",
        ToriMem_ArenasOn() ? "on" : "off");
    return 0;
}
