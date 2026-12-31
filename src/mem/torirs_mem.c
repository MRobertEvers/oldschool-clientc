#include "mem/torirs_mem.h"
#include "torirs_mem_system.h"

#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if (defined(__APPLE__) || defined(__linux__)) && !defined(__ANDROID__)
#include <execinfo.h>
#define TORIMEM_HAVE_BACKTRACE 1
#endif

#if defined(__APPLE__) || defined(__linux__) || defined(__ANDROID__)
#include <dlfcn.h>
#define TORIMEM_HAVE_DLADDR 1
#endif

/* A block a library hook allocated has no __FILE__: its site is the code
 * address that called the hook (the library's own call, since the
 * RSCACHE_MALLOC-style macros call the hook directly), stored in `file` with
 * this line. The report symbolizes it. */
#define LIB_SITE_LINE 0xFFFFFFFFu
/* Only the memory-profiling lanes pay for a library hook's site: MEMTRACE=1,
 * MEMPROF=1, or TORIRS_MEM_SITES=1 at run time. Not a debug build by itself.
 * The read is not free everywhere -- wasm has no readable return address, so
 * emscripten answers __builtin_return_address by leaving wasm, stringifying a
 * new Error().stack and parsing one line of it. Paid on every library
 * allocation, that was 97% of a world rebuild on the web lane (2.0 of 2.1 s
 * climbing the Tutorial Island quest-guide ladder). A NULL site reports as
 * "(library hook; run with TORIRS_MEM_SITES=1)". */
#if defined(TORIRS_MEMTRACE) || defined(TORIRS_MEMPROF)
#define TORIMEM_LIB_SITES_BUILD 1
#else
#define TORIMEM_LIB_SITES_BUILD 0
#endif
#define LIB_SITE() (s_lib_sites ? (const char*)__builtin_return_address(0) : (const char*)0)

/*
 * The allocator's own memory (chunks, the dump's scratch) comes straight from
 * malloc: it is what the groups are built on, so it cannot belong to one.
 *
 * Checks that must hold in every build -- OPT=1 compiles out assert() -- go
 * through die() (always aborts) or violation() (aborts in a debug build or
 * under TORIRS_MEM_STRICT=1, otherwise prints a torimem: line).
 */

/* ---- Block layout -------------------------------------------------------
 *
 *   malloc'd, no prefix   [ hdr 16 ][ data ............ ]
 *   malloc'd, prefix      [ prefix 32 ][ hdr 16 ][ data ]   on its group's list
 *   in an arena chunk     [ prefix 32, debug only ][ hdr 16 ][ data, rounded to 16 ]
 *
 * Both structs are padded to a fixed size on 32-bit targets, so the data
 * keeps malloc's alignment there and a chunk's 16-byte alignment everywhere.
 */
#define F_PREFIX 0x1u
#define F_CHUNK 0x2u
#define F_FREED 0x4u
#define F_PAGE 0x8u
/* Allocated on a thread counting against the worker cap (ToriMem_CapEnterThread):
 * its free, on any thread, gives the bytes back to that cap. */
#define F_CAPPED 0x10u

#define HDR_MAGIC 0x7A11u
#define HDR_DEAD 0xDEADu

struct ToriMem_Hdr
{
    struct ToriMem_Group* group;
    uint32_t size;
    uint16_t flags;
    uint16_t magic;
#if UINTPTR_MAX == 0xFFFFFFFFu
    uint32_t pad;
#endif
};

struct ToriMem_Prefix
{
    struct ToriMem_Prefix* prev;
    struct ToriMem_Prefix* next;
    const char* file;
    uint32_t line;
    uint32_t seq;
#if UINTPTR_MAX == 0xFFFFFFFFu
    uint32_t pad[3];
#endif
};

_Static_assert(sizeof(struct ToriMem_Hdr) == 16, "header must be 16 bytes on every target");
_Static_assert(sizeof(struct ToriMem_Prefix) == 32, "prefix must be 32 bytes on every target");

#define HDR_BYTES ((size_t)sizeof(struct ToriMem_Hdr))
#define PREFIX_BYTES ((size_t)sizeof(struct ToriMem_Prefix))

/* An arena block carries a prefix only when sites are on (a debug build, or
 * TORIRS_MEM_SITES=1): the site the walk names. With arenas off every block
 * is malloc'd and always has one. Fixed before the first allocation. */
#define CHUNK_PREFIX_BYTES (s_sites ? PREFIX_BYTES : (size_t)0)

struct ToriMem_Chunk
{
    struct ToriMem_Chunk* next;
    size_t cap;
    size_t used;
    unsigned char* data;
    int oversize; /* made for one request larger than a chunk */
    /* Charged to the worker cap by the thread that took it into an arena
     * (cap_charge): given back when the arena lets it go. */
    int capped;
    struct ToriMem_Block* block; /* a pool's: NULL when it is malloc's own */
};

/* What a pool asks malloc for: some chunks behind one header. */
struct ToriMem_Block
{
    struct ToriMem_Block* prev;
    struct ToriMem_Block* next;
    struct ToriMem_Chunk* free;
    int free_count;
};

#define ALIGN16(n) (((n) + 15u) & ~(size_t)15u)
#define CHUNK_STRIDE(cap) ALIGN16(sizeof(struct ToriMem_Chunk) + (cap))

_Static_assert(
    sizeof(struct ToriMem_Block) + 15 +
            TORIMEM_WORLD_BLOCK_CHUNKS * CHUNK_STRIDE(TORIMEM_WORLD_CHUNK_BYTES) <=
        (size_t)64 * 1024,
    "a block of the WORLDS pool is 64 KB to malloc");

#define FRAME_CHUNK_BYTES ((size_t)256 * 1024)
#define REPORT_SITES 16

/* ---- Process state ------------------------------------------------------ */

static int s_started;
static int s_any_alloc;
static int s_arenas_on = TORIMEM_ARENAS;
static int s_strict;
static int s_stats;
static int s_sites = TORIMEM_DEBUG;
static int s_lib_sites = TORIMEM_LIB_SITES_BUILD;
static int s_at_exit;

static struct ToriMem_Group s_process;
static struct ToriMem_Group s_tasks;
static struct ToriMem_Group s_vms;
static struct ToriMem_Group s_worlds;

#define TASKS_CHUNK_BYTES ((size_t)4 * 1024)
#define VMS_CHUNK_BYTES ((size_t)16 * 1024)

static int s_registry_lock;
static struct ToriMem_Group* s_registry;

static _Thread_local char s_thread_anchor;

/* The worker program's cap (ToriMem_WorkerCap) and the cap this thread counts
 * against (NULL: none). One cap per process: a block's F_CAPPED names it. */
static struct ToriMem_Cap s_worker_cap = { "worker", 0, 0, 0, 0, NULL };
static _Thread_local struct ToriMem_Cap* t_cap;
static _Thread_local struct ToriMem_Group* s_scope;
static _Thread_local struct ToriMem_Group s_frame;

#define THREAD_ID ((void const*)&s_thread_anchor)

/* ---- Small helpers ------------------------------------------------------ */

static void
spin_lock(int* lock)
{
    while( __atomic_exchange_n(lock, 1, __ATOMIC_ACQUIRE) )
    {
    }
}

static void
spin_unlock(int* lock)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
}

static size_t
round16(size_t n)
{
    return (n + 15u) & ~(size_t)15u;
}

/* Name the call that broke the rule: a finding without the caller is a hunt. */
static void
print_stack(void)
{
#ifdef TORIMEM_HAVE_BACKTRACE
    void* frames[24];
    int n = backtrace(frames, 24);
    fprintf(stderr, "torimem: stack:\n");
    fflush(stderr);
    backtrace_symbols_fd(frames, n, 2);
#endif
}

static void
die(
    const char* what,
    const struct ToriMem_Group* group)
{
    fprintf(stderr, "torimem: FATAL: %s (group %s)\n", what, group && group->name ? group->name : "-");
    print_stack();
    fflush(stderr);
    abort();
}

/* An allocation the system refused. The size is the evidence: a 90 MB block
 * that will not fit and a 4 KB one are different failures, and the line is
 * all that survives a browser tab (the web page's black box keeps stderr). */
static void
die_oom(
    const struct ToriMem_Group* group,
    size_t size)
{
    fprintf(
        stderr,
        "torimem: FATAL: out of memory (group %s): %zu bytes refused, the group holds %ld\n",
        group && group->name ? group->name : "-",
        size,
        group ? (long)__atomic_load_n(&group->live_bytes, __ATOMIC_RELAXED) : 0L);
    print_stack();
    fflush(stderr);
    abort();
}

static void
violation_end(void)
{
    /* At exit nothing can act on a finding any more except the reader: the
     * report is the work list, and only TORIRS_MEM_STRICT makes it fatal. */
    if( s_strict || (TORIMEM_DEBUG && !s_at_exit) )
    {
        print_stack();
        fflush(stderr);
        abort();
    }
}

static void
counters_alloc(
    struct ToriMem_Group* g,
    size_t size)
{
    __atomic_add_fetch(&g->live_blocks, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g->total_allocs, 1, __ATOMIC_RELAXED);
    intptr_t live = __atomic_add_fetch(&g->live_bytes, (intptr_t)size, __ATOMIC_RELAXED);
    intptr_t peak = __atomic_load_n(&g->peak_bytes, __ATOMIC_RELAXED);
    while( live > peak &&
           !__atomic_compare_exchange_n(
               &g->peak_bytes, &peak, live, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED) )
    {
    }
}

static void
counters_free(
    struct ToriMem_Group* g,
    size_t size)
{
    __atomic_sub_fetch(&g->live_blocks, 1, __ATOMIC_RELAXED);
    __atomic_sub_fetch(&g->live_bytes, (intptr_t)size, __ATOMIC_RELAXED);
}

static void
counters_resize(
    struct ToriMem_Group* g,
    size_t old_size,
    size_t new_size)
{
    intptr_t live = __atomic_add_fetch(
        &g->live_bytes, (intptr_t)new_size - (intptr_t)old_size, __ATOMIC_RELAXED);
    intptr_t peak = __atomic_load_n(&g->peak_bytes, __ATOMIC_RELAXED);
    while( live > peak &&
           !__atomic_compare_exchange_n(
               &g->peak_bytes, &peak, live, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED) )
    {
    }
}

static struct ToriMem_Hdr*
hdr_of(const void* ptr)
{
    struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)ptr - HDR_BYTES);
    if( h->magic == HDR_DEAD )
        die("double free, or a block used after it was freed", NULL);
    if( h->magic != HDR_MAGIC )
        die("pointer did not come from a ToriMem group (libc, SDL, stb, Lua, or a library with no hooks installed?)",
            NULL);
    return h;
}

static struct ToriMem_Prefix*
prefix_of(struct ToriMem_Hdr* h)
{
    return (struct ToriMem_Prefix*)((unsigned char*)h - PREFIX_BYTES);
}

static void
check_live(const struct ToriMem_Group* g)
{
    if( !g )
        die("NULL group", NULL);
    if( !g->live )
        die("group used before Init or after End", g);
}

static void
check_owner(const struct ToriMem_Group* g)
{
#if TORIMEM_DEBUG
    if( g->kind == TORIMEM_ARENA && g->owner_thread != THREAD_ID )
        die("an arena is single-threaded; this thread does not own it", g);
#else
    (void)g;
#endif
}

static int
group_uses_list(const struct ToriMem_Group* g)
{
    if( g->kind == TORIMEM_HEAP )
        return s_sites;
    return g->kind == TORIMEM_ARENA && !s_arenas_on;
}

static int
group_uses_chunks(const struct ToriMem_Group* g)
{
    return g->kind == TORIMEM_ARENA && s_arenas_on;
}

/* Whether an arena's reset, end and checked rewind visit its blocks to prove
 * each was freed: a debug build, TORIRS_MEM_STRICT=1, or arenas off (every
 * block on the list, which the reset frees anyway). A release build's reset
 * rewinds the chunks without reading a block. */
static int
arena_checks(const struct ToriMem_Group* g)
{
    return TORIMEM_DEBUG || s_strict || !group_uses_chunks(g);
}

static void
group_path(
    const struct ToriMem_Group* g,
    char* out,
    size_t out_size)
{
    const struct ToriMem_Group* chain[16];
    int n = 0;
    for( const struct ToriMem_Group* p = g; p && n < 16; p = p->parent )
        chain[n++] = p;
    size_t at = 0;
    out[0] = '\0';
    for( int i = n - 1; i >= 0; i-- )
    {
        int w = snprintf(
            out + at, out_size - at, "%s%s", i == n - 1 ? "" : "/", chain[i]->name ? chain[i]->name : "?");
        if( w < 0 || (size_t)w >= out_size - at )
            break;
        at += (size_t)w;
    }
}

/* ---- Process start ------------------------------------------------------ */

static int
env_on(const char* name)
{
    const char* v = getenv(name);
    return v && v[0] && v[0] != '0';
}

static void
registry_add(struct ToriMem_Group* g)
{
    spin_lock(&s_registry_lock);
    g->reg_prev = NULL;
    g->reg_next = s_registry;
    if( s_registry )
        s_registry->reg_prev = g;
    s_registry = g;
    spin_unlock(&s_registry_lock);
}

static void
registry_remove(struct ToriMem_Group* g)
{
    spin_lock(&s_registry_lock);
    if( g->reg_prev )
        g->reg_prev->reg_next = g->reg_next;
    else
        s_registry = g->reg_next;
    if( g->reg_next )
        g->reg_next->reg_prev = g->reg_prev;
    g->reg_prev = NULL;
    g->reg_next = NULL;
    spin_unlock(&s_registry_lock);
}

static void
start_process(void)
{
    if( s_started )
        return;
    const char* arenas = getenv("TORIRS_ARENAS");
    s_arenas_on = TORIMEM_ARENAS;
    if( arenas && (strcmp(arenas, "off") == 0 || strcmp(arenas, "0") == 0) )
        s_arenas_on = 0;
    s_strict = env_on("TORIRS_MEM_STRICT");
    s_stats = env_on("TORIRS_MEM_STATS");
    s_sites = TORIMEM_DEBUG || env_on("TORIRS_MEM_SITES");
    s_lib_sites = TORIMEM_LIB_SITES_BUILD || env_on("TORIRS_MEM_SITES");

    memset(&s_process, 0, sizeof(s_process));
    s_process.name = "process";
    s_process.kind = TORIMEM_HEAP;
    s_process.live = 1;
    s_process.owner_thread = THREAD_ID;
    registry_add(&s_process);
    s_started = 1;
}

/* A second client run in the same process: Android's activity recreation and
 * its renderer switch (ClientActivity.restartClient) end main() with
 * ToriMem_Shutdown and call main() again on a new frame thread. The exit walk
 * has ended every group but PROCESS, so the process is back where it began,
 * except for the blocks the first run never freed: they keep their layout, so
 * the arena mode and site tracking must come out the same, and they stay
 * counted in their group (PROCESS, or an ended group a free of them names). */
static void
restart_after_shutdown(void)
{
    const char* arenas = getenv("TORIRS_ARENAS");
    int arenas_on = TORIMEM_ARENAS;
    if( arenas && (strcmp(arenas, "off") == 0 || strcmp(arenas, "0") == 0) )
        arenas_on = 0;
    if( arenas_on != s_arenas_on )
        die("ToriMem_Init after a shutdown with another TORIRS_ARENAS", NULL);
    if( (TORIMEM_DEBUG || env_on("TORIRS_MEM_SITES")) != s_sites )
        die("ToriMem_Init after a shutdown with another TORIRS_MEM_SITES", NULL);

    spin_lock(&s_registry_lock);
    struct ToriMem_Group* left = NULL;
    for( struct ToriMem_Group* g = s_registry; g && !left; g = g->reg_next )
        if( g != &s_process )
            left = g;
    spin_unlock(&s_registry_lock);
    /* Another thread's FRAME the exit walk could not end: that thread outlived
     * the run, and its arena would be the second run's too. */
    if( left )
        die("ToriMem_Init after a shutdown that left a group live", left);

    s_strict = env_on("TORIRS_MEM_STRICT");
    s_stats = env_on("TORIRS_MEM_STATS");
    s_process.owner_thread = THREAD_ID;
    s_at_exit = 0;
}

void
ToriMem_Init(void)
{
    if( __atomic_load_n(&s_at_exit, __ATOMIC_RELAXED) )
    {
        restart_after_shutdown();
        return;
    }
    /* The arena mode decides every block's layout; it cannot change under
     * blocks that already exist. */
    if( __atomic_load_n(&s_any_alloc, __ATOMIC_RELAXED) )
        die("ToriMem_Init after the first allocation", NULL);
    if( s_started && (s_registry != &s_process || s_process.reg_next) )
        die("ToriMem_Init after a group was made: call it first thing in main()", NULL);
    if( s_started )
    {
        registry_remove(&s_process);
        s_started = 0;
    }
    start_process();
}

struct ToriMem_Group*
ToriMem_Process(void)
{
    start_process();
    return &s_process;
}

struct ToriMem_Group*
ToriMem_Tasks(void)
{
    if( !s_tasks.live )
        ToriMem_PoolInit(&s_tasks, "tasks", ToriMem_Process(), TASKS_CHUNK_BYTES);
    return &s_tasks;
}

struct ToriMem_Group*
ToriMem_Vms(void)
{
    if( !s_vms.live )
        ToriMem_PoolInit(&s_vms, "vms", ToriMem_Process(), VMS_CHUNK_BYTES);
    return &s_vms;
}

static void
pool_init(
    struct ToriMem_Group* g,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes,
    int block_chunks);

static int s_worlds_lock;
/* Frames counted by ToriMem_FrameEnd, for the pools' idle hand-back. */
static uint64_t s_pool_frame;

struct ToriMem_Group*
ToriMem_Worlds(void)
{
    if( __atomic_load_n(&s_worlds.live, __ATOMIC_ACQUIRE) )
        return &s_worlds;
    struct ToriMem_Group* process = ToriMem_Process();
    spin_lock(&s_worlds_lock);
    if( !s_worlds.live )
        pool_init(
            &s_worlds, "worlds", process, TORIMEM_WORLD_CHUNK_BYTES, TORIMEM_WORLD_BLOCK_CHUNKS);
    spin_unlock(&s_worlds_lock);
    return &s_worlds;
}

/* A subsystem's heap group under PROCESS, made on first use from any thread
 * (the audio callback and the IO and render workers reach theirs first
 * sometimes), ended by ToriMem_Shutdown's exit walk. */
static int s_lazy_lock;

static struct ToriMem_Group*
lazy_heap(
    struct ToriMem_Group* g,
    const char* name)
{
    if( __atomic_load_n(&g->live, __ATOMIC_ACQUIRE) )
        return g;
    struct ToriMem_Group* process = ToriMem_Process();
    spin_lock(&s_lazy_lock);
    if( !g->live )
        ToriMem_GroupInit(g, name, process);
    spin_unlock(&s_lazy_lock);
    return g;
}

#define TORIMEM_SUBSYSTEM(fn, name)                                                                \
    struct ToriMem_Group* fn(void)                                                                 \
    {                                                                                              \
        static struct ToriMem_Group g;                                                             \
        return lazy_heap(&g, name);                                                                \
    }

TORIMEM_SUBSYSTEM(ToriMem_Assets, "assets")
TORIMEM_SUBSYSTEM(ToriMem_Ui, "ui")
TORIMEM_SUBSYSTEM(ToriMem_Render, "render")
TORIMEM_SUBSYSTEM(ToriMem_Audio, "audio")
TORIMEM_SUBSYSTEM(ToriMem_Net, "net")
TORIMEM_SUBSYSTEM(ToriMem_Session, "session")
TORIMEM_SUBSYSTEM(ToriMem_Scene, "scene")
TORIMEM_SUBSYSTEM(ToriMem_Plugins, "plugins")
TORIMEM_SUBSYSTEM(ToriMem_Script, "script")
TORIMEM_SUBSYSTEM(ToriMem_Editor, "editor")
TORIMEM_SUBSYSTEM(ToriMem_ServerContent, "server:content")
TORIMEM_SUBSYSTEM(ToriMem_ServerWorld, "server:world")
TORIMEM_SUBSYSTEM(ToriMem_ServerPlayers, "server:players")
TORIMEM_SUBSYSTEM(ToriMem_ServerScripts, "server:scripts")
TORIMEM_SUBSYSTEM(ToriMem_ServerNet, "server:net")
TORIMEM_SUBSYSTEM(ToriMem_Compiler, "compiler")

/* The running renderer, under render: one at a time, begun and ended by the
 * host's renderer start and stop. A renderer's worker thread (the GLES2 dual
 * core lane) allocates here too, between the same two calls. */
static struct ToriMem_Group s_renderer;

struct ToriMem_Group*
ToriMem_Renderer(void)
{
    if( !__atomic_load_n(&s_renderer.live, __ATOMIC_ACQUIRE) )
        die("renderer memory asked for with no renderer running", ToriMem_Render());
    return &s_renderer;
}

void
ToriMem_RendererBegin(void)
{
    if( s_renderer.live )
        die("a renderer began while another was running", &s_renderer);
    ToriMem_GroupInit(&s_renderer, "renderer", ToriMem_Render());
}

void
ToriMem_RendererEnd(void)
{
    if( !s_renderer.live )
        die("a renderer ended that never began", ToriMem_Render());
    ToriMem_GroupEnd(&s_renderer);
    /* Its pages are all back in the pool now (the end checked), in sizes the
     * next renderer may never ask for: kind 7's 1.75 MB vertex pages held
     * 128 MB a software session could not use (logs/taskq/heap512). */
    ToriMem_PagePoolRelease();
}

int
ToriMem_ArenasOn(void)
{
    start_process();
    return s_arenas_on;
}

/* ---- Groups ------------------------------------------------------------- */

static void
group_init(
    struct ToriMem_Group* g,
    const char* name,
    struct ToriMem_Group* parent,
    int kind,
    size_t chunk_size,
    int block_chunks)
{
    start_process();
    if( !g )
        die("NULL group", NULL);
    if( !name )
        die("group needs a name", NULL);
    if( !parent )
        die("group needs a parent (ToriMem_Process() at the root)", NULL);
    check_live(parent);
    if( parent->kind == TORIMEM_POOL && kind != TORIMEM_ARENA )
        die("a pool's children are arenas", parent);

    memset(g, 0, sizeof(*g));
    g->name = name;
    g->parent = parent;
    g->kind = kind;
    g->live = 1;
    g->chunk_size = chunk_size;
    g->block_chunks = block_chunks;
    g->owner_thread = THREAD_ID;
    __atomic_add_fetch(&parent->live_children, 1, __ATOMIC_RELAXED);
    registry_add(g);
}

void
ToriMem_GroupInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent)
{
    group_init(group, name, parent, TORIMEM_HEAP, 0, 0);
}

void
ToriMem_ArenaInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes)
{
    if( parent && parent->kind == TORIMEM_POOL )
    {
        /* Pooled chunks are handed between children, so every child of a pool
         * uses the pool's size: a smaller one would be handed a request it
         * cannot hold. */
        if( chunk_bytes != 0 && chunk_bytes != parent->chunk_size )
            die("an arena under a pool uses the pool's chunk size (pass 0)", parent);
        chunk_bytes = parent->chunk_size;
    }
    else if( chunk_bytes == 0 )
    {
        die("an arena outside a pool needs a chunk size", parent);
    }
    if( chunk_bytes < 256 )
        die("arena chunk size below 256 bytes", parent);
    group_init(group, name, parent, TORIMEM_ARENA, chunk_bytes, 0);
}

void
ToriMem_ArenaRecycle(struct ToriMem_Group* group)
{
    check_live(group);
    if( group->kind != TORIMEM_ARENA )
        die("ToriMem_ArenaRecycle is for arenas", group);
    if( group->open_marks != 0 )
        die("ToriMem_ArenaRecycle on an arena with an open mark", group);
    /* Its free lists are made when a block first goes on one (free_block).
     * Arenas off: every block is its own malloc and free frees it. */
    group->recycling = 1;
}

void
ToriMem_ArenaSeal(struct ToriMem_Group* group)
{
    check_live(group);
    if( group->kind != TORIMEM_ARENA || !group->heap_struct )
        die("ToriMem_ArenaSeal is for arenas made by ToriMem_ArenaNew", group);
    if( group->open_marks != 0 )
        die("ToriMem_ArenaSeal on an arena with an open mark", group);
    if( group->sealed )
        die("an arena sealed twice", group);
    group->sealed = 1;
    system_free(group->recycle);
    group->recycle = NULL;
    if( group->live_blocks == 0 )
        ToriMem_GroupDelete(group);
}

static void
pool_init(
    struct ToriMem_Group* g,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes,
    int block_chunks)
{
    if( chunk_bytes < 256 )
        die("pool chunk size below 256 bytes", parent);
    group_init(g, name, parent, TORIMEM_POOL, chunk_bytes, block_chunks);
}

static void
block_link(
    struct ToriMem_Block** list,
    struct ToriMem_Block* b)
{
    b->prev = NULL;
    b->next = *list;
    if( *list )
        (*list)->prev = b;
    *list = b;
}

static void
block_unlink(
    struct ToriMem_Block** list,
    struct ToriMem_Block* b)
{
    if( b->prev )
        b->prev->next = b->next;
    else
        *list = b->next;
    if( b->next )
        b->next->prev = b->prev;
}

/* The list of `pool` (its lock held) that `b` is on; NULL, none of it is free. */
static struct ToriMem_Block**
block_list(
    struct ToriMem_Group* pool,
    struct ToriMem_Block const* b)
{
    if( b->free_count == 0 )
        return NULL;
    return b->free_count == pool->block_chunks ? &pool->pool_whole : &pool->pool_part;
}

/* `by` chunks of `b` become free, or are taken: it goes on the list it is for now. */
static void
block_count(
    struct ToriMem_Group* pool,
    struct ToriMem_Block* b,
    int by)
{
    struct ToriMem_Block** const from = block_list(pool, b);
    struct ToriMem_Block** to;
    b->free_count += by;
    to = block_list(pool, b);
    pool->chunk_bytes += (intptr_t)by * (intptr_t)pool->chunk_size;
    if( from == to )
        return;
    if( from )
        block_unlink(from, b);
    if( to )
        block_link(to, b);
}

/* A free chunk of the pool, its lock held; NULL, it has none. One of a block that is
 * part taken first, so that whole ones stay whole and can be given back. */
static struct ToriMem_Chunk*
pool_take(struct ToriMem_Group* pool)
{
    struct ToriMem_Block* const b = pool->pool_part ? pool->pool_part : pool->pool_whole;
    struct ToriMem_Chunk* c;
    if( !b )
        return NULL;
    c = b->free;
    b->free = c->next;
    block_count(pool, b, -1);
    return c;
}

static void
pool_give(
    struct ToriMem_Group* pool,
    struct ToriMem_Chunk* c)
{
    c->next = c->block->free;
    c->block->free = c;
    block_count(pool, c->block, 1);
}

bool
ToriMem_PoolTrimSome(
    struct ToriMem_Group* pool,
    size_t keep_bytes,
    int most)
{
    check_live(pool);
    if( pool->kind != TORIMEM_POOL )
        die("ToriMem_PoolTrimSome is for pools", pool);
    struct ToriMem_Block* out = NULL;
    bool more;
    spin_lock(&pool->lock);
    for( ; most > 0 && pool->pool_whole && (size_t)pool->chunk_bytes > keep_bytes;
         most -= pool->block_chunks )
    {
        struct ToriMem_Block* const b = pool->pool_whole;
        block_count(pool, b, -pool->block_chunks);
        b->next = out;
        out = b;
    }
    more = pool->pool_whole && (size_t)pool->chunk_bytes > keep_bytes;
    spin_unlock(&pool->lock);
    while( out )
    {
        struct ToriMem_Block* next = out->next;
        system_free(out);
        out = next;
    }
    return more;
}

void
ToriMem_PoolTrim(
    struct ToriMem_Group* pool,
    size_t keep_bytes)
{
    (void)ToriMem_PoolTrimSome(pool, keep_bytes, INT_MAX);
}

void
ToriMem_PoolInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes)
{
    pool_init(group, name, parent, chunk_bytes, 1);
}

/* ---- Chunks ------------------------------------------------------------- */

static int
cap_charge(size_t size);

static void
chunk_init(
    struct ToriMem_Chunk* c,
    size_t cap,
    struct ToriMem_Block* block)
{
    memset(c, 0, sizeof(*c));
    c->cap = cap;
    c->data = (unsigned char*)ALIGN16((uintptr_t)(c + 1));
    c->block = block;
}

static struct ToriMem_Block*
block_new(struct ToriMem_Group const* pool)
{
    size_t const stride = CHUNK_STRIDE(pool->chunk_size);
    struct ToriMem_Block* const b = system_alloc(sizeof(*b) + 15 + (size_t)pool->block_chunks * stride);
    unsigned char* at;
    if( !b )
        die("out of memory allocating a pool's block", pool);
    memset(b, 0, sizeof(*b));
    /* The data of each is at 16, not its header: the stride is a multiple of it. */
    at = (unsigned char*)ALIGN16((uintptr_t)(b + 1) + sizeof(struct ToriMem_Chunk)) -
         sizeof(struct ToriMem_Chunk);
    for( int i = pool->block_chunks - 1; i >= 0; i-- )
    {
        struct ToriMem_Chunk* const c = (struct ToriMem_Chunk*)(at + (size_t)i * stride);
        chunk_init(c, pool->chunk_size, b);
        c->next = b->free;
        b->free = c;
    }
    return b;
}

static struct ToriMem_Chunk*
chunk_new(size_t cap)
{
    /* +15: a 32-bit malloc only promises 8, and the data must start at 16. */
    unsigned char* raw = system_alloc(sizeof(struct ToriMem_Chunk) + 15 + cap);
    if( !raw )
        die("out of memory allocating an arena chunk", NULL);
    struct ToriMem_Chunk* c = (struct ToriMem_Chunk*)raw;
    chunk_init(c, cap, NULL);
    return c;
}

/* An arena's chunk leaves it (back to its pool, or to malloc): what the
 * thread that took it charged to the worker cap goes back. */
static void
chunk_uncap(struct ToriMem_Chunk* c)
{
    if( c->capped )
        __atomic_sub_fetch(&s_worker_cap.live, (intptr_t)c->cap, __ATOMIC_RELAXED);
    c->capped = 0;
}

static struct ToriMem_Chunk*
arena_take_chunk(
    struct ToriMem_Group* g,
    size_t need)
{
    struct ToriMem_Group* pool =
        (g->parent && g->parent->kind == TORIMEM_POOL) ? g->parent : NULL;
    struct ToriMem_Chunk* c = NULL;
    /* An arena on a capped thread (the worker's world, its task arenas) holds
     * its chunks against the cap like any heap block: charged before the
     * chunk is taken, at the limit the cap's hook. A world built in an arena
     * was invisible to the worker's cap before this. */
    int const capped = cap_charge(need <= g->chunk_size ? g->chunk_size : need);
    if( need <= g->chunk_size )
    {
        if( pool )
        {
            spin_lock(&pool->lock);
            c = pool_take(pool);
            if( !c )
            {
                struct ToriMem_Block* b;
                spin_unlock(&pool->lock);
                b = block_new(pool);
                spin_lock(&pool->lock);
                block_count(pool, b, pool->block_chunks);
                c = pool_take(pool);
            }
            pool->pool_last_used = __atomic_load_n(&s_pool_frame, __ATOMIC_RELAXED);
            spin_unlock(&pool->lock);
        }
        else
        {
            c = chunk_new(g->chunk_size);
        }
    }
    else
    {
        /* Larger than a chunk: a chunk of its own, never pooled, and not kept
         * past the next reset. */
        c = chunk_new(need);
        c->oversize = 1;
    }
    c->next = NULL;
    c->used = 0;
    c->capped = capped;
    g->chunk_bytes += (intptr_t)c->cap;
    return c;
}

static void
arena_release_chunks(struct ToriMem_Group* g)
{
    struct ToriMem_Group* pool =
        (g->parent && g->parent->kind == TORIMEM_POOL) ? g->parent : NULL;
    struct ToriMem_Chunk* c = g->chunks;
    while( c )
    {
        struct ToriMem_Chunk* next = c->next;
        chunk_uncap(c);
        if( c->block )
        {
            c->used = 0;
            spin_lock(&pool->lock);
            pool_give(pool, c);
            pool->pool_last_used = __atomic_load_n(&s_pool_frame, __ATOMIC_RELAXED);
            spin_unlock(&pool->lock);
        }
        else
        {
            system_free(c);
        }
        c = next;
    }
    g->chunks = NULL;
    g->cur = NULL;
    g->chunk_bytes = 0;
}

/* Visit every block in chunk order, starting at (chunk, off); NULL chunk is
 * the very start. Chunks after `cur` are always empty. */
typedef void (*block_visit_fn)(struct ToriMem_Hdr* h, void* ctx);

/* Blocks visited by arena_walk since the process started: how a test proves a
 * release reset reads none (ToriMem_ArenaWalkedBlocks). */
static intptr_t s_walked_blocks;

static void
arena_walk(
    struct ToriMem_Group* g,
    struct ToriMem_Chunk* start_chunk,
    size_t start_off,
    block_visit_fn visit,
    void* ctx)
{
    size_t p = CHUNK_PREFIX_BYTES;
    intptr_t visited = 0;
    for( struct ToriMem_Chunk* c = start_chunk ? start_chunk : g->chunks; c; c = c->next )
    {
        size_t pos = (c == start_chunk) ? start_off : 0;
        while( pos < c->used )
        {
            struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(c->data + pos + p);
            if( h->magic != HDR_MAGIC )
                die("arena chunk corrupted: a block header was overwritten", g);
            size_t step = p + HDR_BYTES + round16(h->size ? h->size : 1);
            visit(h, ctx);
            visited++;
            pos += step;
        }
    }
    __atomic_add_fetch(&s_walked_blocks, visited, __ATOMIC_RELAXED);
}

intptr_t
ToriMem_ArenaWalkedBlocks(void)
{
    return __atomic_load_n(&s_walked_blocks, __ATOMIC_RELAXED);
}

/* ---- Live-block reports ------------------------------------------------- */

/* "file:line", or for a library hook's block the function that called the
 * hook ("RSCache_BandRecordAppendTuple+0x58 (librscache)"). */
static void
site_name(
    const char* file,
    uint32_t line,
    char* out,
    size_t cap)
{
    if( !file && line == LIB_SITE_LINE && !s_lib_sites )
    {
        snprintf(out, cap, "%s", "(library hook; run with TORIRS_MEM_SITES=1)");
        return;
    }
    /* null-sentinel: an unknown allocation site */
    if( !file )
    {
        snprintf(out, cap, "%s", s_sites ? "(no site)" : "(run with TORIRS_MEM_SITES=1)");
        return;
    }
    if( line != LIB_SITE_LINE )
    {
        snprintf(out, cap, "%s:%u", file, line);
        return;
    }
#ifdef TORIMEM_HAVE_DLADDR
    Dl_info info;
    if( dladdr(file, &info) && info.dli_sname )
    {
        const char* obj = info.dli_fname ? strrchr(info.dli_fname, '/') : NULL;
        snprintf(
            out,
            cap,
            "%s+0x%lx (library hook, %s)",
            info.dli_sname,
            (unsigned long)((uintptr_t)file - (uintptr_t)info.dli_saddr),
            obj ? obj + 1 : "?");
        return;
    }
#endif
    snprintf(out, cap, "%p (library hook)", (const void*)file);
}

struct site_tally
{
    const char* file;
    uint32_t line;
    intptr_t blocks;
    intptr_t bytes;
};

/* 256: a library group's live bytes spread over hundreds of call sites (a
 * model's dozen arrays each), and a tally that stops at 64 drops the tail the
 * site dump is asked to explain. */
#define REPORT_SITES_MAX 256

struct report_ctx
{
    struct site_tally sites[REPORT_SITES_MAX];
    int n_sites;
    intptr_t blocks;
    intptr_t bytes;
};

static void
tally(
    struct report_ctx* r,
    const char* file,
    uint32_t line,
    size_t size)
{
    r->blocks++;
    r->bytes += (intptr_t)size;
    for( int i = 0; i < r->n_sites; i++ )
    {
        if( r->sites[i].file == file && r->sites[i].line == line )
        {
            r->sites[i].blocks++;
            r->sites[i].bytes += (intptr_t)size;
            return;
        }
    }
    if( r->n_sites < REPORT_SITES_MAX )
    {
        struct site_tally* s = &r->sites[r->n_sites++];
        s->file = file;
        s->line = line;
        s->blocks = 1;
        s->bytes = (intptr_t)size;
    }
}

static void
tally_chunk_block(
    struct ToriMem_Hdr* h,
    void* ctx)
{
    if( h->flags & F_FREED )
        return;
    const char* file = NULL;
    uint32_t line = 0;
    if( h->flags & F_PREFIX )
    {
        struct ToriMem_Prefix* pre = prefix_of(h);
        file = pre->file;
        line = pre->line;
    }
    tally((struct report_ctx*)ctx, file, line, h->size);
}

static int
site_cmp(
    const void* a,
    const void* b)
{
    const struct site_tally* x = a;
    const struct site_tally* y = b;
    return (y->bytes > x->bytes) - (y->bytes < x->bytes);
}

/* Print the live blocks of `g` (all of them, or those after a mark). Returns
 * how many there were. */
static intptr_t
report_live(
    struct ToriMem_Group* g,
    const char* event,
    struct ToriMem_Chunk* from_chunk,
    size_t from_off,
    uint32_t from_seq,
    int whole_group)
{
    struct report_ctx r;
    memset(&r, 0, sizeof(r));

    if( group_uses_chunks(g) )
    {
        if( whole_group )
            arena_walk(g, NULL, 0, tally_chunk_block, &r);
        else
            arena_walk(g, from_chunk, from_off, tally_chunk_block, &r);
    }
    else if( group_uses_list(g) )
    {
        spin_lock(&g->lock);
        for( struct ToriMem_Prefix* pre = g->list; pre; pre = pre->next )
        {
            if( !whole_group && pre->seq < from_seq )
                break;
            struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)pre + PREFIX_BYTES);
            tally(&r, pre->file, pre->line, h->size);
        }
        spin_unlock(&g->lock);
    }
    else if( whole_group )
    {
        /* A release HEAP group keeps no list: the counter is the answer. */
        r.blocks = __atomic_load_n(&g->live_blocks, __ATOMIC_RELAXED);
        r.bytes = __atomic_load_n(&g->live_bytes, __ATOMIC_RELAXED);
    }

    if( r.blocks == 0 )
        return 0;

    char path[256];
    group_path(g, path, sizeof(path));
    fprintf(
        stderr,
        "torimem: group %s %s with %ld live block(s), %ld bytes -- each should have been freed\n",
        path,
        event,
        (long)r.blocks,
        (long)r.bytes);
    qsort(r.sites, (size_t)r.n_sites, sizeof(r.sites[0]), site_cmp);
    for( int i = 0; i < r.n_sites && i < REPORT_SITES; i++ )
    {
        char where[320];
        site_name(r.sites[i].file, r.sites[i].line, where, sizeof(where));
        fprintf(
            stderr,
            "torimem:   %ld block(s), %ld bytes  allocated at %s\n",
            (long)r.sites[i].blocks,
            (long)r.sites[i].bytes,
            where);
    }
    if( r.n_sites > REPORT_SITES )
        fprintf(stderr, "torimem:   ... %d more site(s)\n", r.n_sites - REPORT_SITES);
    return r.blocks;
}

static void
report_live_children(struct ToriMem_Group* g)
{
    char path[256];
    group_path(g, path, sizeof(path));
    fprintf(
        stderr,
        "torimem: group %s reset with %ld live child group(s) -- children end first:\n",
        path,
        (long)__atomic_load_n(&g->live_children, __ATOMIC_RELAXED));
    spin_lock(&s_registry_lock);
    int shown = 0;
    for( struct ToriMem_Group* c = s_registry; c && shown < REPORT_SITES; c = c->reg_next )
    {
        if( c->parent == g )
        {
            fprintf(stderr, "torimem:   %s\n", c->name);
            shown++;
        }
    }
    spin_unlock(&s_registry_lock);
}

/* ---- Allocation --------------------------------------------------------- */

static void
big_block_note(
    struct ToriMem_Group* g,
    size_t size,
    const char* file,
    int line);

#define BIG_BLOCK_CHECK(g, size, file, line)                                                        \
    do                                                                                             \
    {                                                                                              \
        if( (size) > TORIMEM_BIG_BLOCK_BYTES )                                                     \
            big_block_note((g), (size), (file), (line));                                           \
    } while( 0 )

static void
check_size(
    size_t size,
    const struct ToriMem_Group* g)
{
    if( size > (size_t)UINT32_MAX - 64u )
        die("single allocation over 4 GB", g);
}

/* ---- The worker cap ------------------------------------------------------ */

/* Charge `size` to this thread's cap, before the memory is taken: at the
 * limit, the cap's hook (which does not return), or the process dies. 1 when
 * charged (the block gets F_CAPPED). */
static int
cap_charge(size_t size)
{
    struct ToriMem_Cap* cap = t_cap;
    intptr_t live;
    intptr_t peak;

    if( !cap )
        return 0;
    live = __atomic_add_fetch(&cap->live, (intptr_t)size, __ATOMIC_RELAXED);
    if( cap->limit && (size_t)live > cap->limit )
    {
        __atomic_sub_fetch(&cap->live, (intptr_t)size, __ATOMIC_RELAXED);
        __atomic_add_fetch(&cap->refused, 1, __ATOMIC_RELAXED);
        if( cap->over )
            cap->over(cap, size);
        fprintf(stderr, "torimem: the %s cap of %zu bytes is reached (%zu more asked, %zu held)\n", cap->name,
            cap->limit, size, (size_t)(live - (intptr_t)size));
        die_oom(NULL, size);
    }
    peak = __atomic_load_n(&cap->peak, __ATOMIC_RELAXED);
    while( live > peak &&
           !__atomic_compare_exchange_n(&cap->peak, &peak, live, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED) )
    {
    }
    return 1;
}

static void
cap_release(
    struct ToriMem_Hdr const* h,
    size_t size)
{
    if( h->flags & F_CAPPED )
        __atomic_sub_fetch(&s_worker_cap.live, (intptr_t)size, __ATOMIC_RELAXED);
}

struct ToriMem_Cap*
ToriMem_WorkerCap(void)
{
    return &s_worker_cap;
}

void
ToriMem_CapEnterThread(struct ToriMem_Cap* cap)
{
    /* One cap per process (a block's flag names it). */
    if( cap && cap != &s_worker_cap )
        die("ToriMem_CapEnterThread: the worker cap is the only cap", NULL);
    t_cap = cap;
}

struct ToriMem_Cap*
ToriMem_CapOfThread(void)
{
    return t_cap;
}

void
ToriMem_CapSetLimit(
    struct ToriMem_Cap* cap,
    size_t limit)
{
    if( !cap )
        die("ToriMem_CapSetLimit: no cap", NULL);
    cap->limit = limit;
}

size_t
ToriMem_CapLive(struct ToriMem_Cap const* cap)
{
    if( !cap )
        die("ToriMem_CapLive: no cap", NULL);
    return (size_t)__atomic_load_n(&cap->live, __ATOMIC_RELAXED);
}

void
ToriMem_CapResetPeak(struct ToriMem_Cap* cap)
{
    if( !cap )
        die("ToriMem_CapResetPeak: no cap", NULL);
    __atomic_store_n(&cap->peak, __atomic_load_n(&cap->live, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
}

size_t
ToriMem_CapPeak(struct ToriMem_Cap const* cap)
{
    if( !cap )
        die("ToriMem_CapPeak: no cap", NULL);
    return (size_t)__atomic_load_n(&cap->peak, __ATOMIC_RELAXED);
}

static void*
plain_alloc(
    struct ToriMem_Group* g,
    size_t size,
    int zero,
    int capped)
{
    struct ToriMem_Hdr* h = zero ? system_calloc(1, HDR_BYTES + size) : system_alloc(HDR_BYTES + size);
    if( !h )
        die_oom(g, size);
    h->group = g;
    h->size = (uint32_t)size;
    h->flags = (uint16_t)(capped ? F_CAPPED : 0u);
    h->magic = HDR_MAGIC;
    counters_alloc(g, size);
    return h + 1;
}

static void*
list_alloc(
    struct ToriMem_Group* g,
    size_t size,
    int zero,
    int capped,
    const char* file,
    int line)
{
    size_t total = PREFIX_BYTES + HDR_BYTES + size;
    struct ToriMem_Prefix* pre = zero ? system_calloc(1, total) : system_alloc(total);
    if( !pre )
        die_oom(g, size);
    struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)pre + PREFIX_BYTES);
    pre->file = file;
    pre->line = (uint32_t)line;
    h->group = g;
    h->size = (uint32_t)size;
    h->flags = (uint16_t)(F_PREFIX | (capped ? F_CAPPED : 0u));
    h->magic = HDR_MAGIC;

    spin_lock(&g->lock);
    pre->seq = g->next_seq++;
    pre->prev = NULL;
    pre->next = g->list;
    if( g->list )
        g->list->prev = pre;
    g->list = pre;
    spin_unlock(&g->lock);

    counters_alloc(g, size);
    return h + 1;
}

static void
list_unlink(
    struct ToriMem_Group* g,
    struct ToriMem_Prefix* pre)
{
    if( pre->prev )
        pre->prev->next = pre->next;
    else
        g->list = pre->next;
    if( pre->next )
        pre->next->prev = pre->prev;
}

/* A recycling arena's free list for a block of `size`: blocks of one class
 * have the same span (round16), so a reused block steps the walk exactly as
 * the one freed there did. -1: not recycled (too big). */
static int
recycle_class(size_t size)
{
    size_t span = round16(size ? size : 1);
    if( span > TORIMEM_RECYCLE_MAX_BYTES )
        return -1;
    return (int)(span >> 4) - 1;
}

static void*
recycle_take(
    struct ToriMem_Group* g,
    size_t size,
    int zero,
    const char* file,
    int line)
{
    int cls = recycle_class(size);
    if( cls < 0 || !g->recycle[cls] )
        return NULL;
    unsigned char* user = g->recycle[cls];
    struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(user - HDR_BYTES);
    if( h->magic != HDR_MAGIC || !(h->flags & F_FREED) || h->group != g )
        die("a recycled arena block was written after it was freed", g);
    g->recycle[cls] = *(unsigned char**)user;
    h->size = (uint32_t)size;
    h->flags = (uint16_t)(h->flags & ~F_FREED);
    if( h->flags & F_PREFIX )
    {
        struct ToriMem_Prefix* pre = prefix_of(h);
        pre->file = file;
        pre->line = (uint32_t)line;
        pre->seq = g->next_seq++;
    }
    if( zero )
        memset(user, 0, size);
    counters_alloc(g, size);
    return user;
}

static void*
chunk_alloc(
    struct ToriMem_Group* g,
    size_t size,
    int zero,
    const char* file,
    int line)
{
    if( g->recycle )
    {
        void* again = recycle_take(g, size, zero, file, line);
        if( again )
            return again;
    }
    size_t p = CHUNK_PREFIX_BYTES;
    size_t need = p + HDR_BYTES + round16(size ? size : 1);
    struct ToriMem_Chunk* c = g->cur;
    if( !c || c->cap - c->used < need )
    {
        /* Chunks after `cur` are empty, kept from an earlier cycle. Skip any
         * too small for this request; append a new one if none fits. */
        struct ToriMem_Chunk* next = c ? c->next : g->chunks;
        while( next && next->cap < need )
            next = next->next;
        if( !next )
        {
            next = arena_take_chunk(g, need);
            if( !g->chunks )
            {
                g->chunks = next;
            }
            else
            {
                struct ToriMem_Chunk* last = g->chunks;
                while( last->next )
                    last = last->next;
                last->next = next;
            }
        }
        g->cur = next;
        c = next;
    }

    unsigned char* pos = c->data + c->used;
    c->used += need;
    if( p )
    {
        struct ToriMem_Prefix* pre = (struct ToriMem_Prefix*)pos;
        pre->prev = NULL;
        pre->next = NULL;
        pre->file = file;
        pre->line = (uint32_t)line;
        pre->seq = g->next_seq++;
    }
    struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(pos + p);
    h->group = g;
    h->size = (uint32_t)size;
    h->flags = (uint16_t)(F_CHUNK | (p ? F_PREFIX : 0u));
    h->magic = HDR_MAGIC;
    if( zero )
        memset(h + 1, 0, size);
    counters_alloc(g, size);
    return h + 1;
}

static void*
alloc_impl(
    struct ToriMem_Group* g,
    size_t size,
    int zero,
    const char* file,
    int line)
{
    check_live(g);
    check_size(size, g);
    if( g->kind == TORIMEM_POOL )
        die("a pool hands out chunks to its arena children; allocate from a child", g);
    /* Atomic: a heap group allocates from any thread (a worker thread, the
     * audio callback), and a plain store from two of them is a data race. */
    __atomic_store_n(&s_any_alloc, 1, __ATOMIC_RELAXED);
    BIG_BLOCK_CHECK(g, size, file, line);
    if( g->sealed )
        die("an allocation from a sealed arena", g);
    if( group_uses_chunks(g) )
    {
        check_owner(g);
        return chunk_alloc(g, size, zero, file, line);
    }
    /* A heap block on a thread with a cap is charged to it first (an arena's
     * blocks are its owner thread's and go back in bulk: not capped). */
    {
        int const capped = cap_charge(size);

        if( group_uses_list(g) )
            return list_alloc(g, size, zero, capped, file, line);
        return plain_alloc(g, size, zero, capped);
    }
}

void*
ToriMem_AllocAt(
    struct ToriMem_Group* group,
    size_t size,
    const char* file,
    int line)
{
    return alloc_impl(group, size, 0, file, line);
}

void*
ToriMem_CallocAt(
    struct ToriMem_Group* group,
    size_t count,
    size_t size,
    const char* file,
    int line)
{
    if( size != 0 && count > SIZE_MAX / size )
        die("calloc size overflows", group);
    return alloc_impl(group, count * size, 1, file, line);
}

char*
ToriMem_StrdupAt(
    struct ToriMem_Group* group,
    const char* str,
    const char* file,
    int line)
{
    if( !str )
        die("strdup of NULL", group);
    size_t len = strlen(str);
    char* out = alloc_impl(group, len + 1, 0, file, line);
    memcpy(out, str, len + 1);
    return out;
}

char*
ToriMem_StrndupAt(
    struct ToriMem_Group* group,
    const char* str,
    size_t max_len,
    const char* file,
    int line)
{
    if( !str )
        die("strndup of NULL", group);
    size_t len = 0;
    while( len < max_len && str[len] )
        len++;
    char* out = alloc_impl(group, len + 1, 0, file, line);
    memcpy(out, str, len);
    out[len] = '\0';
    return out;
}

void*
ToriMem_MemdupAt(
    struct ToriMem_Group* group,
    const void* src,
    size_t size,
    const char* file,
    int line)
{
    if( !src && size )
        die("memdup of NULL", group);
    void* out = alloc_impl(group, size, 0, file, line);
    if( size )
        memcpy(out, src, size);
    return out;
}

/* ---- Free ---------------------------------------------------------------- */

static int
chunk_block_is_last(
    struct ToriMem_Group* g,
    struct ToriMem_Hdr* h)
{
    struct ToriMem_Chunk* c = g->cur;
    if( !c )
        return 0;
    unsigned char* end = (unsigned char*)(h + 1) + round16(h->size ? h->size : 1);
    return end == c->data + c->used;
}

/* Freeing the last block in the current chunk gives its space back, unless an
 * open mark sits above it: the mark's rewind owns that space. 1: popped. */
static int
chunk_try_pop(
    struct ToriMem_Group* g,
    struct ToriMem_Hdr* h)
{
    if( !chunk_block_is_last(g, h) )
        return 0;
    struct ToriMem_Chunk* c = g->cur;
    unsigned char* start = (unsigned char*)h - CHUNK_PREFIX_BYTES;
    if( g->open_marks > 0 && g->floor_chunk == c && start < c->data + g->floor_off )
        return 0;
    c->used = (size_t)(start - c->data);
    return 1;
}

static void
free_block_of(
    struct ToriMem_Group* g,
    struct ToriMem_Hdr* h)
{
    check_live(g);
    if( h->flags & F_PAGE )
        die("a page goes back through ToriMem_PageFree, not a free", g);
    if( h->flags & F_CHUNK )
    {
        check_owner(g);
        if( h->flags & F_FREED )
            die("double free of an arena block", g);
        h->flags = (uint16_t)(h->flags | F_FREED);
        counters_free(g, h->size);
#if TORIMEM_DEBUG
        memset(h + 1, 0xDD, h->size);
#endif
        if( !chunk_try_pop(g, h) && g->recycling && !g->sealed )
        {
            /* Not the last block: a recycling arena keeps it for the next
             * request of its class. The link is the block's first word. */
            int cls = recycle_class(h->size);
            if( cls >= 0 && !g->recycle )
            {
                /* The allocator's own memory, like a chunk. */
                g->recycle = system_calloc(TORIMEM_RECYCLE_CLASSES, sizeof(*g->recycle));
                if( !g->recycle )
                    die("out of memory allocating an arena's free lists", g);
            }
            if( cls >= 0 )
            {
                *(unsigned char**)(h + 1) = g->recycle[cls];
                g->recycle[cls] = (unsigned char*)(h + 1);
            }
        }
        return;
    }

    counters_free(g, h->size);
    cap_release(h, h->size);
    void* base = h;
    if( h->flags & F_PREFIX )
    {
        struct ToriMem_Prefix* pre = prefix_of(h);
        spin_lock(&g->lock);
        list_unlink(g, pre);
        spin_unlock(&g->lock);
        base = pre;
    }
    h->magic = HDR_DEAD;
    system_free(base);
}

static void
free_block(struct ToriMem_Hdr* h)
{
    struct ToriMem_Group* const g = h->group;

    free_block_of(g, h);
    /* An arena is its thread's: nobody else frees this one's last. */
    if( g->sealed && g->live_blocks == 0 )
        ToriMem_GroupDelete(g);
}

void
ToriMem_Free(
    struct ToriMem_Group* group,
    void* ptr)
{
    if( !ptr )
        return;
    struct ToriMem_Hdr* h = hdr_of(ptr);
    if( h->group != group )
    {
        char want[256];
        char have[256];
        group_path(group, want, sizeof(want));
        group_path(h->group, have, sizeof(have));
        fprintf(
            stderr,
            "torimem: block of group %s freed through group %s -- a missing ToriMem_Move, or the wrong owner freeing it\n",
            have,
            want);
        violation_end();
    }
    free_block(h);
}

/* ---- Realloc ------------------------------------------------------------- */

void*
ToriMem_ReallocAt(
    struct ToriMem_Group* group,
    void* ptr,
    size_t size,
    const char* file,
    int line)
{
    /* null-sentinel: realloc(NULL) allocates */
    if( !ptr )
        return alloc_impl(group, size, 0, file, line);
    if( size == 0 )
    {
        ToriMem_Free(group, ptr);
        return NULL;
    }
    struct ToriMem_Hdr* h = hdr_of(ptr);
    if( h->group != group )
    {
        char want[256];
        char have[256];
        group_path(group, want, sizeof(want));
        group_path(h->group, have, sizeof(have));
        fprintf(stderr, "torimem: block of group %s realloc'd through group %s\n", have, want);
        violation_end();
    }
    struct ToriMem_Group* g = h->group;
    check_live(g);
    check_size(size, g);
    if( h->flags & F_PAGE )
        die("a page has one size: it cannot be realloc'd", g);
    BIG_BLOCK_CHECK(g, size, file, line);
    size_t old = h->size;

    if( h->flags & F_CHUNK )
    {
        check_owner(g);
        /* The last block grows in place; anything else moves. A doubling
         * vector wastes at most one copy per cycle; the reset reclaims it. */
        if( chunk_block_is_last(g, h) )
        {
            struct ToriMem_Chunk* c = g->cur;
            size_t old_span = round16(old ? old : 1);
            size_t new_span = round16(size);
            if( new_span <= old_span || c->cap - c->used >= new_span - old_span )
            {
                c->used = c->used - old_span + new_span;
                h->size = (uint32_t)size;
                counters_resize(g, old, size);
                return ptr;
            }
        }
        void* np = chunk_alloc(g, size, 0, file, line);
        memcpy(np, ptr, old < size ? old : size);
        free_block(h);
        return np;
    }

    /* A capped block's growth is charged to the cap (on whatever thread),
     * its shrinking given back. */
    if( (h->flags & F_CAPPED) && size > old )
    {
        struct ToriMem_Cap* saved = t_cap;

        t_cap = &s_worker_cap;
        (void)cap_charge(size - old);
        t_cap = saved;
    }
    else if( h->flags & F_CAPPED )
        cap_release(h, old - size);
    if( h->flags & F_PREFIX )
    {
        /* Keep the block's place on the list: a rewind of an arena-off
         * group depends on the list staying in allocation order. */
        spin_lock(&g->lock);
        struct ToriMem_Prefix* pre = prefix_of(h);
        struct ToriMem_Prefix* prev = pre->prev;
        struct ToriMem_Prefix* next = pre->next;
        struct ToriMem_Prefix* np = system_realloc(pre, PREFIX_BYTES + HDR_BYTES + size);
        if( !np )
            die_oom(g, size);
        if( prev )
            prev->next = np;
        else
            g->list = np;
        if( next )
            next->prev = np;
        spin_unlock(&g->lock);
        struct ToriMem_Hdr* nh = (struct ToriMem_Hdr*)((unsigned char*)np + PREFIX_BYTES);
        nh->size = (uint32_t)size;
        counters_resize(g, old, size);
        return nh + 1;
    }

    struct ToriMem_Hdr* nh = system_realloc(h, HDR_BYTES + size);
    if( !nh )
        die_oom(g, size);
    nh->size = (uint32_t)size;
    counters_resize(g, old, size);
    return nh + 1;
}

/* ---- Pages and the big-block census ------------------------------------- */

/*
 * A page is an ordinary malloc'd block -- [prefix if the group keeps a list]
 * [hdr][data] -- whose header says F_PAGE, charged to the group that took it.
 * Given back, it goes on its size class's free list here instead of to free():
 * the next page of that size is this one. While it waits, its header names
 * the pool's group and says F_FREED, and its first data word links the list.
 *
 * The prefix is decided once per process (s_sites), so every page of a class
 * has the same layout and any one of them can be handed to any group.
 */
struct page_class
{
    size_t bytes;
    unsigned char* free_head; /* base of the first free page, NULL when none */
    intptr_t live;            /* taken and not given back */
    intptr_t peak;
    intptr_t made;            /* malloc'd: the rest were reused */
    intptr_t released;        /* free pages given back to malloc */
    uint64_t last_used;       /* s_page_frame when one was last taken or given back */
};

static struct page_class s_page_classes[TORIMEM_PAGE_CLASSES];
static int s_page_class_count;
static int s_page_lock;
static struct ToriMem_Group s_pages;
/* ToriMem_FrameEnd's count: the clock a class's idleness is read on. */
static uint64_t s_page_frame;

static size_t
page_prefix_bytes(void)
{
    return s_sites ? PREFIX_BYTES : (size_t)0;
}

/* Called with s_page_lock held. */
static struct page_class*
page_class_of(
    size_t bytes,
    int add,
    struct ToriMem_Group* g)
{
    for( int i = 0; i < s_page_class_count; i++ )
        if( s_page_classes[i].bytes == bytes )
            return &s_page_classes[i];
    if( !add )
        die("a page of a size the pool never handed out", g);
    if( s_page_class_count == TORIMEM_PAGE_CLASSES )
        die("more page sizes than TORIMEM_PAGE_CLASSES: pages are a few fixed sizes, not any size", g);
    struct page_class* c = &s_page_classes[s_page_class_count++];
    memset(c, 0, sizeof(*c));
    c->bytes = bytes;
    return c;
}

/* Called with s_page_lock held. */
static struct ToriMem_Group*
pages_group(void)
{
    if( !s_pages.live )
        ToriMem_GroupInit(&s_pages, "pages", ToriMem_Process());
    return &s_pages;
}

void*
ToriMem_PageAllocAt(
    struct ToriMem_Group* group,
    size_t bytes,
    const char* file,
    int line)
{
    check_live(group);
    if( group->kind != TORIMEM_HEAP )
        die("pages belong to a heap group: an arena's reset would never see them", group);
    if( bytes < TORIMEM_PAGE_MIN_BYTES )
        die("a page smaller than TORIMEM_PAGE_MIN_BYTES: allocate a block", group);
    check_size(bytes, group);
    __atomic_store_n(&s_any_alloc, 1, __ATOMIC_RELAXED);
    int const capped = cap_charge(bytes);

    size_t const pre = page_prefix_bytes();
    unsigned char* base = NULL;
    if( s_arenas_on )
    {
        spin_lock(&s_page_lock);
        struct page_class* c = page_class_of(bytes, 1, group);
        if( c->free_head )
        {
            base = c->free_head;
            struct ToriMem_Hdr* fh = (struct ToriMem_Hdr*)(base + pre);
            c->free_head = *(unsigned char**)(fh + 1);
            counters_free(pages_group(), bytes);
        }
        else
            c->made++;
        if( ++c->live > c->peak )
            c->peak = c->live;
        c->last_used = s_page_frame;
        spin_unlock(&s_page_lock);
    }
    if( !base )
    {
        base = system_alloc(pre + HDR_BYTES + bytes);
        if( !base )
            die_oom(group, bytes);
    }

    struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(base + pre);
    h->group = group;
    h->size = (uint32_t)bytes;
    h->flags = (uint16_t)(F_PAGE | (pre ? F_PREFIX : 0u) | (capped ? F_CAPPED : 0u));
    h->magic = HDR_MAGIC;
    if( pre )
    {
        struct ToriMem_Prefix* p = (struct ToriMem_Prefix*)base;
        p->file = file;
        p->line = (uint32_t)line;
        spin_lock(&group->lock);
        p->seq = group->next_seq++;
        p->prev = NULL;
        p->next = group->list;
        if( group->list )
            group->list->prev = p;
        group->list = p;
        spin_unlock(&group->lock);
    }
    counters_alloc(group, bytes);
    return h + 1;
}

void
ToriMem_PageFree(
    struct ToriMem_Group* group,
    void* page)
{
    if( !page )
        return;
    struct ToriMem_Hdr* h = hdr_of(page);
    if( !(h->flags & F_PAGE) )
        die("ToriMem_PageFree of a block that is not a page", group);
    if( h->flags & F_FREED )
        die("a page given back twice", group);
    if( h->group != group )
    {
        char want[256];
        char have[256];
        group_path(group, want, sizeof(want));
        group_path(h->group, have, sizeof(have));
        fprintf(stderr, "torimem: page of group %s given back through group %s\n", have, want);
        violation_end();
        group = h->group;
    }
    check_live(group);
    size_t const bytes = h->size;
    counters_free(group, bytes);
    cap_release(h, bytes);
    unsigned char* base = (unsigned char*)h;
    if( h->flags & F_PREFIX )
    {
        struct ToriMem_Prefix* p = prefix_of(h);
        spin_lock(&group->lock);
        list_unlink(group, p);
        spin_unlock(&group->lock);
        base = (unsigned char*)p;
    }
    if( !s_arenas_on )
    {
        h->magic = HDR_DEAD;
        system_free(base);
        return;
    }
#if TORIMEM_DEBUG
    memset(page, 0xDD, bytes);
#endif
    spin_lock(&s_page_lock);
    struct page_class* c = page_class_of(bytes, 0, group);
    struct ToriMem_Group* pool = pages_group();
    c->live--;
    c->last_used = s_page_frame;
    h->group = pool;
    h->flags = (uint16_t)(h->flags | F_FREED);
    *(unsigned char**)(h + 1) = c->free_head;
    c->free_head = base;
    counters_alloc(pool, bytes);
    spin_unlock(&s_page_lock);
}

#define HANDOVER_PAGE_BYTES ((size_t)4 * 1024 * 1024 + (size_t)64 * 1024)
#define HANDOVER_PAGE_FROM ((size_t)1024 * 1024)

static int
handover_paged(size_t bytes)
{
    return bytes > HANDOVER_PAGE_FROM && bytes <= HANDOVER_PAGE_BYTES;
}

void*
ToriMem_HandoverAlloc(size_t bytes)
{
    assert(bytes > 0u);
    if( handover_paged(bytes) )
        return ToriMem_PageAlloc(ToriMem_Net(), HANDOVER_PAGE_BYTES);
    return ToriMem_Alloc(ToriMem_Net(), bytes);
}

void
ToriMem_HandoverTaken(void* block)
{
    struct ToriMem_Hdr* h;

    assert(block);
    h = hdr_of(block);
    cap_release(h, h->size);
    h->flags &= (uint16_t)~F_CAPPED;
}

void
ToriMem_HandoverFree(
    void* block,
    size_t bytes)
{
    if( !block )
        return;
    if( handover_paged(bytes) )
        ToriMem_PageFree(ToriMem_Net(), block);
    else
        ToriMem_Free(ToriMem_Net(), block);
}

size_t
ToriMem_PagePoolBytes(void)
{
    if( !s_pages.live )
        return 0u;
    return (size_t)__atomic_load_n(&s_pages.live_bytes, __ATOMIC_RELAXED);
}

/* Give free pages back to malloc: every class's (`all`), or only the classes
 * idle for TORIMEM_PAGE_IDLE_FRAMES. The lists are cut under the lock and the
 * pages freed after it, so a page request on another thread waits for list
 * work only. */
static void
page_pool_trim(int all)
{
    unsigned char* chain = NULL;
    size_t const pre = page_prefix_bytes();

    spin_lock(&s_page_lock);
    for( int i = 0; i < s_page_class_count; i++ )
    {
        struct page_class* c = &s_page_classes[i];
        if( !c->free_head )
            continue;
        if( !all && s_page_frame - c->last_used < TORIMEM_PAGE_IDLE_FRAMES )
            continue;
        while( c->free_head )
        {
            unsigned char* base = c->free_head;
            struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(base + pre);
            c->free_head = *(unsigned char**)(h + 1);
            counters_free(&s_pages, c->bytes);
            c->released++;
            /* The link word moves to the release chain. */
            *(unsigned char**)(h + 1) = chain;
            chain = base;
        }
    }
    spin_unlock(&s_page_lock);

    while( chain )
    {
        unsigned char* base = chain;
        struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)(base + pre);
        chain = *(unsigned char**)(h + 1);
        h->magic = HDR_DEAD;
        system_free(base);
    }
}

void
ToriMem_PagePoolRelease(void)
{
    page_pool_trim(1);
}

/* Free every page the pool holds: at exit, so the process's end is clean. */
static void
page_pool_release(void)
{
    page_pool_trim(1);
}

/* The WORLDS pool's idle hand-back (ToriMem_Worlds): its free chunks, once none has
 * been taken or given back for TORIMEM_PAGE_IDLE_FRAMES frames. A MB a frame: malloc
 * gives what empties back to the system, which takes its time. */
#define WORLDS_IDLE_CHUNKS 256

static void
worlds_pool_trim(void)
{
    uint64_t const now = __atomic_add_fetch(&s_pool_frame, 1, __ATOMIC_RELAXED);
    uint64_t last;
    if( !__atomic_load_n(&s_worlds.live, __ATOMIC_ACQUIRE) )
        return;
    spin_lock(&s_worlds.lock);
    last = s_worlds.pool_last_used;
    spin_unlock(&s_worlds.lock);
    if( now - last >= TORIMEM_PAGE_IDLE_FRAMES )
        (void)ToriMem_PoolTrimSome(&s_worlds, 0, WORLDS_IDLE_CHUNKS);
}

/* One frame has passed: classes idle long enough give their pages back. */
static void
page_pool_frame(void)
{
    if( !s_arenas_on )
        return;
    spin_lock(&s_page_lock);
    s_page_frame++;
    spin_unlock(&s_page_lock);
    page_pool_trim(0);
    worlds_pool_trim();
}

void*
ToriMem_LibPageAlloc(
    size_t bytes,
    void* user)
{
    struct ToriMem_Group* g = s_scope ? s_scope : (struct ToriMem_Group*)user;
    return ToriMem_PageAllocAt(g, bytes, LIB_SITE(), (int)LIB_SITE_LINE);
}

void
ToriMem_LibPageFree(
    void* page,
    void* user)
{
    (void)user;
    if( !page )
        return;
    ToriMem_PageFree(hdr_of(page)->group, page);
}

#define BIG_BLOCK_SITES 128

static intptr_t s_big_blocks;
static int s_big_lock;
static struct
{
    const char* file;
    int line;
    intptr_t count;
    size_t largest;
} s_big_sites[BIG_BLOCK_SITES];
static int s_big_site_count;
static ToriMem_BigBlockHook s_big_hook;

void
ToriMem_SetBigBlockHook(ToriMem_BigBlockHook hook)
{
    __atomic_store_n(&s_big_hook, hook, __ATOMIC_RELEASE);
}

void
ToriMem_SetStatsDump(int on)
{
    s_stats = on ? 1 : 0;
}

intptr_t
ToriMem_BigBlocks(void)
{
    return __atomic_load_n(&s_big_blocks, __ATOMIC_RELAXED);
}

/*
 * A big block is named the first time its site makes one. That alone is not
 * the harm: a table made once at boot and kept never leaves a hole. The harm
 * is CHURN -- the same site making big blocks again, at new sizes, while the
 * last is live or after it went back -- which is what grew the iPhone's heap
 * a hole at a time. The second big block from a site is named as churn, and
 * TORIRS_MEM_STRICT=1 aborts on it. Every one is counted
 * (ToriMem_BigBlocks), and TORIRS_MEM_STATS prints the sites at exit.
 */
static void
big_block_note(
    struct ToriMem_Group* g,
    size_t size,
    const char* file,
    int line)
{
    __atomic_add_fetch(&s_big_blocks, 1, __ATOMIC_RELAXED);
    intptr_t count = 0;
    spin_lock(&s_big_lock);
    int i;
    for( i = 0; i < s_big_site_count; i++ )
        if( s_big_sites[i].file == file && s_big_sites[i].line == line )
            break;
    if( i == s_big_site_count && s_big_site_count < BIG_BLOCK_SITES )
    {
        s_big_sites[i].file = file;
        s_big_sites[i].line = line;
        s_big_sites[i].count = 0;
        s_big_sites[i].largest = 0;
        s_big_site_count++;
    }
    if( i < s_big_site_count )
    {
        count = ++s_big_sites[i].count;
        if( size > s_big_sites[i].largest )
            s_big_sites[i].largest = size;
    }
    spin_unlock(&s_big_lock);
    if( count == 1 || count == 2 )
    {
        char where[320];
        char path[256];
        site_name(file, (uint32_t)line, where, sizeof(where));
        group_path(g, path, sizeof(path));
        ToriMem_BigBlockHook const hook = __atomic_load_n(&s_big_hook, __ATOMIC_ACQUIRE);
        /* A host with a hook says it (ToriMem_BigBlockHook); otherwise the
         * line is ToriMem's. */
        if( hook )
            hook(path, size, where, count == 2);
        else
            fprintf(stderr, count == 1 ? TORIMEM_BIG_BLOCK_LINE : TORIMEM_BIG_BLOCK_CHURN_LINE, (unsigned long)size,
                path, where);
    }
    if( count >= 2 && s_strict )
        die("big-block churn under TORIRS_MEM_STRICT (see the torimem: line above)", g);
}

static void
page_report(FILE* out)
{
    spin_lock(&s_page_lock);
    for( int i = 0; i < s_page_class_count; i++ )
    {
        struct page_class const* c = &s_page_classes[i];
        fprintf(
            out,
            "torimem: pages of %8lu bytes: %5ld live, peak %5ld (%lu MB), %5ld made, %5ld released\n",
            (unsigned long)c->bytes,
            (long)c->live,
            (long)c->peak,
            (unsigned long)(((size_t)c->peak * c->bytes) >> 20),
            (long)c->made,
            (long)c->released);
    }
    spin_unlock(&s_page_lock);
}

static void
big_block_report(FILE* out)
{
    spin_lock(&s_big_lock);
    int n = s_big_site_count;
    spin_unlock(&s_big_lock);
    if( n == 0 )
        return;
    fprintf(out, "torimem: big blocks (over %lu bytes), by site:\n", (unsigned long)TORIMEM_BIG_BLOCK_BYTES);
    for( int i = 0; i < n; i++ )
    {
        char where[320];
        site_name(s_big_sites[i].file, (uint32_t)s_big_sites[i].line, where, sizeof(where));
        fprintf(
            out,
            "torimem:   %6ld x  largest %10lu  %s%s\n",
            (long)s_big_sites[i].count,
            (unsigned long)s_big_sites[i].largest,
            where,
            s_big_sites[i].count > 1 ? "  CHURN" : "");
    }
}

/* ---- Move ----------------------------------------------------------------- */

static int
is_descendant(
    const struct ToriMem_Group* g,
    const struct ToriMem_Group* ancestor)
{
    for( const struct ToriMem_Group* p = g->parent; p; p = p->parent )
        if( p == ancestor )
            return 1;
    return 0;
}

void*
ToriMem_Move(
    void* ptr,
    struct ToriMem_Group* from,
    struct ToriMem_Group* to)
{
    if( !ptr )
        die("Move of NULL", from);
    check_live(from);
    check_live(to);
    if( to->kind == TORIMEM_POOL )
        die("cannot Move a block into a pool", to);
    struct ToriMem_Hdr* h = hdr_of(ptr);
    if( h->flags & F_PAGE )
        die("a page stays with the group that took it: give it back and take another", from);
    if( h->group != from )
    {
        fprintf(stderr, "torimem: Move from %s of a block that belongs to %s\n", from->name, h->group->name);
        violation_end();
        from = h->group;
    }
    if( from == to )
        return ptr;
    if( is_descendant(to, from) )
    {
        fprintf(
            stderr,
            "torimem: Move from %s into its own descendant %s -- memory moves to a longer-lived group\n",
            from->name,
            to->name);
        violation_end();
    }

    /* A block can change groups in place only if its layout fits the new
     * group: not inside a chunk, and with a prefix exactly when the
     * destination keeps a list. Otherwise it is copied. */
    int has_prefix = (h->flags & F_PREFIX) != 0;
    if( (h->flags & F_CHUNK) || group_uses_chunks(to) || has_prefix != group_uses_list(to) )
    {
        const char* file = NULL;
        int line = 0;
        if( has_prefix )
        {
            file = prefix_of(h)->file;
            line = (int)prefix_of(h)->line;
        }
        void* np = alloc_impl(to, h->size, 0, file, line);
        memcpy(np, ptr, h->size);
        free_block(h);
        return np;
    }

    counters_free(from, h->size);
    if( has_prefix )
    {
        struct ToriMem_Prefix* pre = prefix_of(h);
        spin_lock(&from->lock);
        list_unlink(from, pre);
        spin_unlock(&from->lock);
        spin_lock(&to->lock);
        pre->seq = to->next_seq++;
        pre->prev = NULL;
        pre->next = to->list;
        if( to->list )
            to->list->prev = pre;
        to->list = pre;
        spin_unlock(&to->lock);
    }
    h->group = to;
    counters_alloc(to, h->size);
    __atomic_sub_fetch(&to->total_allocs, 1, __ATOMIC_RELAXED);
    return ptr;
}

void*
ToriMem_Adopt(
    void* ptr,
    struct ToriMem_Group* to)
{
    if( !ptr )
        die("Adopt of NULL", to);
    return ToriMem_Move(ptr, hdr_of(ptr)->group, to);
}

struct ToriMem_Group*
ToriMem_GroupOf(const void* ptr)
{
    if( !ptr )
        die("GroupOf NULL", NULL);
    return hdr_of(ptr)->group;
}

/* ---- Mark / rewind ------------------------------------------------------- */

struct ToriMem_Mark
ToriMem_Mark(struct ToriMem_Group* group)
{
    check_live(group);
    if( group->kind != TORIMEM_ARENA )
        die("Mark is for arenas", group);
    if( group->recycling )
        die("a recycling arena has no marks: a reused block below the mark would outlive its rewind", group);
    check_owner(group);
    struct ToriMem_Mark m;
    memset(&m, 0, sizeof(m));
    m.chunk = group->cur;
    m.off = group->cur ? group->cur->used : 0;
    m.seq = group->next_seq;
    m.live_blocks = group->live_blocks;
    m.live_bytes = group->live_bytes;
    m.prev_floor_chunk = group->floor_chunk;
    m.prev_floor_off = group->floor_off;
    group->floor_chunk = m.chunk;
    group->floor_off = m.off;
    group->open_marks++;
    m.depth = group->open_marks;
    return m;
}

static void
release_chunk_block(
    struct ToriMem_Hdr* h,
    void* ctx)
{
    if( h->flags & F_FREED )
        return;
    h->flags = (uint16_t)(h->flags | F_FREED);
    counters_free((struct ToriMem_Group*)ctx, h->size);
}

static void
rewind_impl(
    struct ToriMem_Group* g,
    struct ToriMem_Mark m,
    int checked)
{
    check_live(g);
    if( g->kind != TORIMEM_ARENA )
        die("Rewind is for arenas", g);
    check_owner(g);
    if( m.depth != g->open_marks )
        die("marks rewound out of order: rewind the innermost mark first", g);

    if( checked && arena_checks(g) && report_live(g, "rewound", m.chunk, m.off, m.seq, 0) )
        violation_end();

    if( group_uses_chunks(g) )
    {
        if( arena_checks(g) )
        {
            arena_walk(g, m.chunk, m.off, release_chunk_block, g);
        }
        else
        {
            /* No walk: the counters go back to the mark's. A block from
             * before the mark freed since then is counted again until the
             * next reset -- the stats tree's figure, never a check's. */
            g->live_blocks = m.live_blocks;
            g->live_bytes = m.live_bytes;
        }
        for( struct ToriMem_Chunk* c = m.chunk ? m.chunk->next : g->chunks; c; c = c->next )
        {
#if TORIMEM_DEBUG
            memset(c->data, 0xDD, c->used);
#endif
            c->used = 0;
        }
        if( m.chunk )
        {
#if TORIMEM_DEBUG
            memset(m.chunk->data + m.off, 0xDD, m.chunk->used - m.off);
#endif
            m.chunk->used = m.off;
        }
        g->cur = m.chunk;
    }
    else
    {
        spin_lock(&g->lock);
        while( g->list && g->list->seq >= m.seq )
        {
            struct ToriMem_Prefix* pre = g->list;
            struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)pre + PREFIX_BYTES);
            list_unlink(g, pre);
            counters_free(g, h->size);
            h->magic = HDR_DEAD;
            system_free(pre);
        }
        spin_unlock(&g->lock);
    }

    g->floor_chunk = m.prev_floor_chunk;
    g->floor_off = m.prev_floor_off;
    g->open_marks--;
}

void
ToriMem_Rewind(
    struct ToriMem_Group* group,
    struct ToriMem_Mark mark)
{
    rewind_impl(group, mark, 0);
}

void
ToriMem_CheckedRewind(
    struct ToriMem_Group* group,
    struct ToriMem_Mark mark)
{
    rewind_impl(group, mark, 1);
}

/* ---- Reset / end ---------------------------------------------------------- */

static void
reset_impl(
    struct ToriMem_Group* g,
    const char* event)
{
    check_live(g);
    if( __atomic_load_n(&g->live_children, __ATOMIC_RELAXED) != 0 )
    {
        report_live_children(g);
        violation_end();
    }
    if( g->kind == TORIMEM_POOL )
        return;
    if( g->kind == TORIMEM_ARENA )
    {
        check_owner(g);
        if( g->open_marks != 0 )
        {
            fprintf(stderr, "torimem: group %s %s with %d open mark(s)\n", g->name, event, g->open_marks);
            violation_end();
        }
    }

    /* A release arena does not walk: its reset rewinds the chunks, and
     * whatever was not freed goes with them, unreported. */
    if( (g->kind != TORIMEM_ARENA || arena_checks(g)) && report_live(g, event, NULL, 0, 0, 1) )
    {
        /* An arena reclaims its live blocks below, so carrying on is safe. A
         * heap group's live blocks would keep naming this group after it is
         * gone; at exit nothing can free them any more. */
        if( g->kind == TORIMEM_HEAP && !s_at_exit )
            die("heap group reset or ended with live blocks (see above)", g);
        violation_end();
    }

    if( g->kind != TORIMEM_ARENA )
        return;

    if( group_uses_chunks(g) )
    {
        /* Keep the regular chunks for the next cycle. An oversize chunk was
         * made for one request; keeping it would pin that high-water mark. */
        struct ToriMem_Chunk** link = &g->chunks;
        while( *link )
        {
            struct ToriMem_Chunk* c = *link;
            if( c->oversize )
            {
                *link = c->next;
                g->chunk_bytes -= (intptr_t)c->cap;
                chunk_uncap(c);
                system_free(c);
                continue;
            }
#if TORIMEM_DEBUG
            memset(c->data, 0xDD, c->used);
#endif
            c->used = 0;
            link = &c->next;
        }
        g->cur = NULL;
        if( g->recycle )
            memset(g->recycle, 0, TORIMEM_RECYCLE_CLASSES * sizeof(*g->recycle));
    }
    else
    {
        spin_lock(&g->lock);
        while( g->list )
        {
            struct ToriMem_Prefix* pre = g->list;
            struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)pre + PREFIX_BYTES);
            list_unlink(g, pre);
            h->magic = HDR_DEAD;
            system_free(pre);
        }
        spin_unlock(&g->lock);
    }
    g->live_blocks = 0;
    g->live_bytes = 0;
    g->floor_chunk = NULL;
    g->floor_off = 0;
}

void
ToriMem_GroupReset(struct ToriMem_Group* group)
{
    reset_impl(group, "reset");
}

void
ToriMem_GroupEnd(struct ToriMem_Group* group)
{
    reset_impl(group, "ended");
    if( group->kind == TORIMEM_ARENA )
        arena_release_chunks(group);
    system_free(group->recycle);
    group->recycle = NULL;
    if( group->kind == TORIMEM_POOL )
    {
        /* No child lives, so every block is whole. */
        ToriMem_PoolTrim(group, 0);
        if( group->pool_part )
            die("a pool ended with a chunk of it taken", group);
    }
    registry_remove(group);
    if( group->parent )
        __atomic_sub_fetch(&group->parent->live_children, 1, __ATOMIC_RELAXED);
    group->live = 0;
}

struct ToriMem_Group*
ToriMem_ArenaNew(
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes)
{
    if( !name )
        die("group needs a name", parent);
    size_t len = strlen(name);
    /* The allocator's own memory: the struct is not a block of any group. */
    struct ToriMem_Group* g = system_alloc(sizeof(*g) + len + 1);
    if( !g )
        die("out of memory allocating a group", parent);
    char* copy = (char*)(g + 1);
    memcpy(copy, name, len + 1);
    ToriMem_ArenaInit(g, copy, parent, chunk_bytes);
    g->heap_struct = 1;
    return g;
}

void
ToriMem_GroupDelete(struct ToriMem_Group* group)
{
    /* null-sentinel: a deallocator, like free(NULL) */
    if( !group )
        return;
    if( !group->heap_struct )
        die("GroupDelete of a group not made by ToriMem_ArenaNew", group);
    ToriMem_GroupEnd(group);
    system_free(group);
}

/* ---- FRAME ---------------------------------------------------------------- */

struct ToriMem_Group*
ToriMem_Frame(void)
{
    if( !s_frame.live )
        ToriMem_ArenaInit(&s_frame, "frame", ToriMem_Process(), FRAME_CHUNK_BYTES);
    return &s_frame;
}

void
ToriMem_FrameEnd(void)
{
    if( s_frame.live )
        ToriMem_GroupReset(&s_frame);
    page_pool_frame();
}

void
ToriMem_ThreadExit(void)
{
    if( s_frame.live )
        ToriMem_GroupEnd(&s_frame);
}

/* ---- Library hooks --------------------------------------------------------- */

struct ToriMem_Group*
ToriMem_LibRSCache(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:rscache", ToriMem_Process());
    return &g;
}

struct ToriMem_Group*
ToriMem_LibToriDraw(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:toridraw", ToriMem_Process());
    return &g;
}

struct ToriMem_Group*
ToriMem_LibTRSPK(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:trspk", ToriMem_Process());
    return &g;
}

struct ToriMem_Group*
ToriMem_LibHMap(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:hmap", ToriMem_Process());
    return &g;
}

struct ToriMem_Group*
ToriMem_LibRSProt(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:rsprot", ToriMem_Process());
    return &g;
}

struct ToriMem_Group*
ToriMem_LibBZip(void)
{
    static struct ToriMem_Group g;
    if( !g.live )
        ToriMem_GroupInit(&g, "lib:bzip", ToriMem_Process());
    return &g;
}


struct ToriMem_Scope
ToriMem_ScopeEnter(struct ToriMem_Group* group)
{
    check_live(group);
    if( group->kind == TORIMEM_POOL )
        die("scope a call to a group that allocates, not a pool", group);
    struct ToriMem_Scope s;
    s.prev = s_scope;
    s_scope = group;
    return s;
}

struct ToriMem_Scope
ToriMem_ScopeLibraries(void)
{
    struct ToriMem_Scope s;
    s.prev = s_scope;
    s_scope = NULL;
    return s;
}

void
ToriMem_ScopeLeave(struct ToriMem_Scope scope)
{
    s_scope = scope.prev;
}

void*
ToriMem_LibMalloc(
    size_t size,
    void* user)
{
    struct ToriMem_Group* g = s_scope ? s_scope : (struct ToriMem_Group*)user;
    return alloc_impl(g, size, 0, LIB_SITE(), (int)LIB_SITE_LINE);
}

void*
ToriMem_LibCalloc(
    size_t count,
    size_t size,
    void* user)
{
    struct ToriMem_Group* g = s_scope ? s_scope : (struct ToriMem_Group*)user;
    if( size != 0 && count > SIZE_MAX / size )
        die("calloc size overflows", g);
    return alloc_impl(g, count * size, 1, LIB_SITE(), (int)LIB_SITE_LINE);
}

void*
ToriMem_LibRealloc(
    void* ptr,
    size_t size,
    void* user)
{
    /* null-sentinel: realloc(NULL) allocates */
    if( !ptr )
    {
        struct ToriMem_Group* g = s_scope ? s_scope : (struct ToriMem_Group*)user;
        return alloc_impl(g, size, 0, LIB_SITE(), (int)LIB_SITE_LINE);
    }
    struct ToriMem_Hdr* h = hdr_of(ptr);
    if( size == 0 )
    {
        free_block(h);
        return NULL;
    }
    return ToriMem_ReallocAt(h->group, ptr, size, LIB_SITE(), (int)LIB_SITE_LINE);
}

void
ToriMem_LibFree(
    void* ptr,
    void* user)
{
    (void)user;
    if( !ptr )
        return;
    free_block(hdr_of(ptr));
}

/* ---- Shutdown and the stats tree ------------------------------------------ */

struct dump_node
{
    struct ToriMem_Group* g;
    int parent;
    intptr_t sub_live;
    intptr_t sub_blocks;
    intptr_t sub_chunks;
    int printed;
};

static void
dump_print(
    FILE* out,
    struct dump_node* nodes,
    int n,
    int idx,
    int depth)
{
    for( int i = 0; i < n; i++ )
    {
        if( nodes[i].parent != idx || nodes[i].printed )
            continue;
        /* Fold siblings with the same name: four hundred tasks are one row. */
        intptr_t live = 0;
        intptr_t blocks = 0;
        intptr_t chunks = 0;
        intptr_t peak = 0;
        int count = 0;
        for( int j = i; j < n; j++ )
        {
            if( nodes[j].parent != idx || nodes[j].printed )
                continue;
            if( strcmp(nodes[j].g->name, nodes[i].g->name) != 0 )
                continue;
            live += nodes[j].sub_live;
            blocks += nodes[j].sub_blocks;
            chunks += nodes[j].sub_chunks;
            intptr_t pk = __atomic_load_n(&nodes[j].g->peak_bytes, __ATOMIC_RELAXED);
            if( pk > peak )
                peak = pk;
            if( j != i )
                nodes[j].printed = 1;
            count++;
        }
        nodes[i].printed = 1;
        char label[96];
        if( count > 1 )
            snprintf(label, sizeof(label), "%*s%s x%d", depth * 2, "", nodes[i].g->name, count);
        else
            snprintf(label, sizeof(label), "%*s%s", depth * 2, "", nodes[i].g->name);
        fprintf(
            out,
            "torimem: %-40s %12ld %9ld %12ld %12ld\n",
            label,
            (long)live,
            (long)blocks,
            (long)chunks,
            (long)peak);
        if( count == 1 )
            dump_print(out, nodes, n, i, depth + 1);
    }
}

/* The registry as nodes, each with its own and its descendants' numbers
 * rolled up. Called with s_registry_lock held; the caller frees the array. */
static struct dump_node*
dump_nodes_build(int* out_n)
{
    int n = 0;
    for( struct ToriMem_Group* g = s_registry; g; g = g->reg_next )
        n++;
    struct dump_node* nodes = system_calloc((size_t)(n ? n : 1), sizeof(*nodes));
    if( !nodes )
        die("out of memory for the stats dump", NULL);
    int i = 0;
    for( struct ToriMem_Group* g = s_registry; g; g = g->reg_next )
    {
        nodes[i].g = g;
        nodes[i].parent = -1;
        i++;
    }
    for( i = 0; i < n; i++ )
    {
        for( int j = 0; j < n; j++ )
            if( nodes[i].g->parent == nodes[j].g )
                nodes[i].parent = j;
        /* Roll this group's own numbers into it and every ancestor. */
        intptr_t live = __atomic_load_n(&nodes[i].g->live_bytes, __ATOMIC_RELAXED);
        intptr_t blocks = __atomic_load_n(&nodes[i].g->live_blocks, __ATOMIC_RELAXED);
        intptr_t chunks = nodes[i].g->chunk_bytes;
        for( const struct ToriMem_Group* p = nodes[i].g; p; p = p->parent )
        {
            for( int j = 0; j < n; j++ )
            {
                if( nodes[j].g == p )
                {
                    nodes[j].sub_live += live;
                    nodes[j].sub_blocks += blocks;
                    nodes[j].sub_chunks += chunks;
                }
            }
        }
    }
    *out_n = n;
    return nodes;
}

void
ToriMem_DumpTree(FILE* out)
{
    if( !out )
        die("DumpTree to NULL", NULL);
    spin_lock(&s_registry_lock);
    int n = 0;
    struct dump_node* nodes = dump_nodes_build(&n);
    fprintf(
        out,
        "torimem: %-40s %12s %9s %12s %12s  (arenas %s)\n",
        "group",
        "live_bytes",
        "blocks",
        "chunk_bytes",
        "own_peak",
        s_arenas_on ? "on" : "off");
    dump_print(out, nodes, n, -1, 0);
    spin_unlock(&s_registry_lock);
    system_free(nodes);
}

void
ToriMem_DumpSites(
    FILE* out,
    intptr_t min_live)
{
    struct ToriMem_Group* groups[512];
    int count = 0;

    if( !out )
        die("DumpSites to NULL", NULL);
    /* Held for the whole walk, so no group ends under it; a group's own lock
     * nests inside it, as ToriMem_TreeJson's does. */
    spin_lock(&s_registry_lock);
    for( struct ToriMem_Group* g = s_registry; g && count < 512; g = g->reg_next )
    {
        if( __atomic_load_n(&g->live_bytes, __ATOMIC_RELAXED) >= min_live )
            groups[count++] = g;
    }
    for( int k = 0; k < count; k++ )
    {
        struct ToriMem_Group* g = groups[k];
        /* Static: 64 sites is too much stack for a thread this may run on. */
        static struct report_ctx r;
        char path[256];
        int walked = 1;

        memset(&r, 0, sizeof(r));
        if( group_uses_chunks(g) && g->owner_thread == THREAD_ID )
            arena_walk(g, NULL, 0, tally_chunk_block, &r);
        else if( group_uses_list(g) )
        {
            spin_lock(&g->lock);
            for( struct ToriMem_Prefix* pre = g->list; pre; pre = pre->next )
            {
                struct ToriMem_Hdr* h = (struct ToriMem_Hdr*)((unsigned char*)pre + PREFIX_BYTES);
                tally(&r, pre->file, pre->line, h->size);
            }
            spin_unlock(&g->lock);
        }
        else
            walked = 0;
        qsort(r.sites, (size_t)r.n_sites, sizeof(r.sites[0]), site_cmp);
        group_path(g, path, sizeof(path));
        fprintf(
            out,
            "torimem-sites: %s  live %ld  peak %ld  blocks %ld%s\n",
            path,
            (long)__atomic_load_n(&g->live_bytes, __ATOMIC_RELAXED),
            (long)__atomic_load_n(&g->peak_bytes, __ATOMIC_RELAXED),
            (long)__atomic_load_n(&g->live_blocks, __ATOMIC_RELAXED),
            walked ? "" : "  (another thread's arena: not walked)");
        for( int i = 0; i < r.n_sites && i < 48; i++ )
        {
            char where[320];
            site_name(r.sites[i].file, r.sites[i].line, where, sizeof(where));
            fprintf(
                out,
                "torimem-sites:     %10ld  %7ld x  %s\n",
                (long)r.sites[i].bytes,
                (long)r.sites[i].blocks,
                where);
        }
    }
    spin_unlock(&s_registry_lock);
}

/* The rollup's row for `g`'s subsystem: its name, folded for the families
 * that come one group per instance. -1 when the table is full. */
static int
rollup_row(
    struct ToriMem_Rollup* out,
    struct ToriMem_Group const* g)
{
    char name[TORIMEM_ROLLUP_NAME_MAX];
    char const* from = g->name;
    size_t len = strlen(g->name);
    char const* colon = strchr(g->name, ':');

    /* A family that comes one group per instance or per part is one row:
     * plugin:xp-tracker and iface:bank are "plugin" and "iface", and the
     * embedded server's server:world and server:content are "server". A
     * library is the part after the colon: lib:rscache is "rscache". */
    if( colon && strncmp(g->name, "lib:", 4) == 0 )
    {
        from = colon + 1;
        len = strlen(from);
    }
    else if( colon )
        len = (size_t)(colon - g->name);
    if( len >= sizeof(name) )
        len = sizeof(name) - 1;
    memcpy(name, from, len);
    name[len] = '\0';
    for( int i = 0; i < out->count; i++ )
        if( strcmp(out->entries[i].name, name) == 0 )
            return i;
    if( out->count >= TORIMEM_ROLLUP_MAX )
        return -1;
    memcpy(out->entries[out->count].name, name, len + 1);
    out->entries[out->count].live_bytes = 0;
    return out->count++;
}

void
ToriMem_Rollup(struct ToriMem_Rollup* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    start_process();
    spin_lock(&s_registry_lock);
    for( struct ToriMem_Group const* g = s_registry; g; g = g->reg_next )
    {
        intptr_t const live = __atomic_load_n(&g->live_bytes, __ATOMIC_RELAXED);
        struct ToriMem_Group const* top = g;
        out->groups++;
        out->live_bytes += live;
        if( g == &s_process )
            continue;
        /* A parent outlives its children, so the chain is whole while the
         * registry is held. */
        while( top->parent && top->parent != &s_process )
            top = top->parent;
        {
            int const row = rollup_row(out, top);
            if( row >= 0 )
                out->entries[row].live_bytes += live;
        }
    }
    spin_unlock(&s_registry_lock);
}

intptr_t
ToriMem_LiveTotal(void)
{
    intptr_t total = 0;

    start_process();
    spin_lock(&s_registry_lock);
    for( struct ToriMem_Group const* g = s_registry; g; g = g->reg_next )
        total += __atomic_load_n(&g->live_bytes, __ATOMIC_RELAXED);
    spin_unlock(&s_registry_lock);
    return total;
}

/* A growing text buffer for ToriMem_TreeJson; bare malloc, like the dump's
 * own node array: the string leaves through a page that frees it with _free. */
struct tree_json
{
    char* text;
    size_t len;
    size_t cap;
};

static void
tree_json_printf(
    struct tree_json* out,
    const char* fmt,
    ...)
{
    va_list ap;
    int need;

    va_start(ap, fmt);
    need = vsnprintf(out->text + out->len, out->cap - out->len, fmt, ap);
    va_end(ap);
    assert(need >= 0);
    if( out->len + (size_t)need + 1 > out->cap )
    {
        size_t cap = out->cap * 2;
        while( out->len + (size_t)need + 1 > cap )
            cap *= 2;
        out->text = realloc(out->text, cap);
        if( !out->text )
            die("out of memory for the tree json", NULL);
        out->cap = cap;
        va_start(ap, fmt);
        vsnprintf(out->text + out->len, out->cap - out->len, fmt, ap);
        va_end(ap);
    }
    out->len += (size_t)need;
}

static void
tree_json_print(
    struct tree_json* out,
    struct dump_node* nodes,
    int n,
    int idx,
    int depth,
    int max_depth,
    intptr_t min_live,
    const char* prefix)
{
    for( int i = 0; i < n; i++ )
    {
        if( nodes[i].parent != idx || nodes[i].printed )
            continue;
        intptr_t live = 0;
        intptr_t peak = 0;
        int count = 0;
        for( int j = i; j < n; j++ )
        {
            if( nodes[j].parent != idx || nodes[j].printed )
                continue;
            if( strcmp(nodes[j].g->name, nodes[i].g->name) != 0 )
                continue;
            live += nodes[j].sub_live;
            intptr_t pk = __atomic_load_n(&nodes[j].g->peak_bytes, __ATOMIC_RELAXED);
            if( pk > peak )
                peak = pk;
            if( j != i )
                nodes[j].printed = 1;
            count++;
        }
        nodes[i].printed = 1;
        if( live < min_live )
            continue;
        char path[160];
        snprintf(path, sizeof(path), "%s%s%s", prefix, prefix[0] ? "/" : "", nodes[i].g->name);
        /* Group names are code identifiers ("task:WorldStage"); a quote or a
         * backslash in one would be a bug there, and is dropped here rather
         * than breaking the page's parse. */
        for( char* c = path; *c; c++ )
            if( *c == '"' || *c == '\\' || (unsigned char)*c < 0x20 )
                *c = '_';
        tree_json_printf(
            out, "%s\"%s\":[%ld,%ld,%d]", out->len > 1 ? "," : "", path, (long)live, (long)peak,
            count);
        if( count == 1 && depth + 1 < max_depth )
            tree_json_print(out, nodes, n, i, depth + 1, max_depth, min_live, path);
    }
}

char*
ToriMem_TreeJson(
    int max_depth,
    intptr_t min_live)
{
    struct tree_json out;

    assert(max_depth > 0);
    out.cap = 4096;
    out.len = 0;
    out.text = malloc(out.cap);
    if( !out.text )
        die("out of memory for the tree json", NULL);
    out.text[0] = '\0';
    tree_json_printf(&out, "{");
    spin_lock(&s_registry_lock);
    int n = 0;
    struct dump_node* nodes = dump_nodes_build(&n);
    tree_json_print(&out, nodes, n, -1, 0, max_depth, min_live, "");
    spin_unlock(&s_registry_lock);
    system_free(nodes);
    tree_json_printf(&out, "}");
    return out.text;
}

void
ToriMem_Shutdown(void)
{
    start_process();
    if( s_stats )
    {
        ToriMem_DumpTree(stderr);
        page_report(stderr);
        big_block_report(stderr);
    }
    /* From here a heap group's live blocks can never be freed again, so they
     * are reported, not fatal, unless TORIRS_MEM_STRICT is set. */
    s_at_exit = 1;
    page_pool_release();
    if( s_frame.live )
        ToriMem_GroupEnd(&s_frame);

    /* End whatever is still live, leaves first, so its findings are named by
     * group rather than folded into PROCESS. The library groups end here.
     * Another thread's FRAME cannot be ended from this one: it is named. */
    for( ;; )
    {
        struct ToriMem_Group* leaf = NULL;
        spin_lock(&s_registry_lock);
        for( struct ToriMem_Group* g = s_registry; g; g = g->reg_next )
        {
            if( g == &s_process || __atomic_load_n(&g->live_children, __ATOMIC_RELAXED) != 0 )
                continue;
            if( g->kind == TORIMEM_ARENA && g->owner_thread != THREAD_ID )
                continue;
            leaf = g;
            break;
        }
        spin_unlock(&s_registry_lock);
        if( !leaf )
            break;
        ToriMem_GroupEnd(leaf);
    }
    reset_impl(&s_process, "ended at exit");
}
