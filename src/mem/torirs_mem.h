#ifndef TORIRS_MEM_H
#define TORIRS_MEM_H

/*
 * Every allocation belongs to a lifetime GROUP: the set of allocations that
 * die at the same event. Groups nest: a child never outlives its parent.
 * Every allocation is freed explicitly, from the group it came from. Every
 * group is reset or ended at one call site, and the reset WALKS the group to
 * prove the frees already happened.
 *
 *   PROCESS (heap) --+-- FRAME[thread] (arena)          reset: MainFrame_Step end
 *   ends at exit     +-- TASKS (pool) -- task:* (arena)  end: task_free
 *                    +-- VMS   (pool) -- vm:*   (arena)  reset: script done
 *                    +-- WORLDS (pool) -- zone (arena, recycling, sealed)
 *                    |          end: the zone's last model freed (ToriMem_ArenaSeal)
 *                    +-- render (heap) -- renderer (heap)  end: renderer stop
 *                    +-- mixer, plugin:*, iface:*, cacheprovider (heap)
 *                    +-- lib:rscache, lib:toridraw, lib:trspk, ...      end: exit
 *                    +-- SESSION (heap) --+-- SCENE (arena)  reset: region rebuild
 *                        end: App_Logout  +-- transport, the game stores
 *
 * THE RULE: a pointer may only target memory whose group resets no earlier
 * than the group holding the pointer. An ancestor always qualifies. A sibling
 * branch qualifies only where a safe point guarantees the order.
 *
 * THE DISCIPLINE: free what you allocate, from the group you allocated it in.
 * The reset is the check, not the free.
 *
 * ---- Kinds ----------------------------------------------------------------
 *
 *   HEAP    every block is its own malloc, with a header naming its group.
 *           Free really frees. End asserts the group is empty.
 *
 *   ARENA   blocks are bumped inside chunks. Free marks the block freed and
 *           counts it down; freeing the LAST block gives its space back.
 *           Mark/Rewind release everything allocated since the mark. Reset
 *           rewinds the chunks (kept for the next cycle); End returns them.
 *           Where the arena checks (below) both first walk every block to
 *           prove it was freed.
 *
 *   POOL    holds chunks for its ARENA children: a child takes chunks on first
 *           use and returns them when it ends. A pool allocates no blocks.
 *
 * ---- Failure policy -------------------------------------------------------
 *
 *   An ARENA's reset, end and CheckedRewind walk its blocks to prove every
 *   one was freed only where the arena CHECKS: a debug build (no NDEBUG),
 *   TORIRS_MEM_STRICT=1, or arenas off (ASan, MEMTRACE, MEMPROF,
 *   TORIRS_ARENAS=off). A release build does not walk: a reset rewinds the
 *   chunks and an end returns them without reading a block, so a block that
 *   was never freed goes with them unreported -- the debug build and the
 *   strict and off-switch lanes are where a leak in an arena is caught. A
 *   HEAP group's reset or end checks in every build (its live-block count).
 *
 *   A reset or end that finds live blocks names the group (and, with sites
 *   on -- a debug build, or TORIRS_MEM_SITES=1 -- every live block's
 *   allocation site), then:
 *     debug build (no NDEBUG) ............ aborts
 *     TORIRS_MEM_STRICT=1 ................ aborts, any build
 *     release, ARENA, arenas off ......... prints a torimem: line, frees
 *     release, ARENA, arenas on .......... not looked for (no walk)
 *     release, PROCESS at exit ........... prints a torimem: line
 *     release, other HEAP ................ aborts: its live blocks still name
 *                                          a group about to be destroyed, so
 *                                          a later free would be a use after
 *                                          free
 *   Allocation failure, a bad header, a double free, and misuse of a kind
 *   abort in every build.
 *
 *   What an arena block still carries in a release build, and why (its 16
 *   byte header, the same in every build; the 32-byte site prefix only with
 *   sites on):
 *     group ... a library's free and realloc (ToriMem_LibFree, a block made
 *               inside a scope) name no group; ToriMem_GroupOf, ToriMem_Move
 *               and ToriMem_Adopt start from the block
 *     size .... realloc copies it, Move copies it, and "freeing the LAST
 *               block gives its space back" needs the block's end
 *     flags ... F_CHUNK sends a free or realloc to the arena path instead of
 *               free(); F_FREED makes a double free abort in every build
 *     magic ... a pointer that did not come from a group aborts, every build
 *   The walk itself, its per-site report and the 0xDD poisoning of freed and
 *   rewound bytes are debug or strict only.
 *
 * ---- Off switch (ASan, MEMTRACE, MEMPROF) ---------------------------------
 *
 *   -DTORIMEM_ARENAS=0 (forced by ENABLE_ASAN=1, MEMTRACE=1, MEMPROF=1), or
 *   TORIRS_ARENAS=off at runtime: every ARENA block becomes its own malloc on
 *   the group's list. Free frees, Rewind frees everything since the mark,
 *   Reset checks and frees what is left. The lifetimes do not change, so
 *   ASan reports a pointer kept past its reset as heap-use-after-free.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifndef TORIMEM_ARENAS
#define TORIMEM_ARENAS 1
#endif

#if !defined(NDEBUG)
#define TORIMEM_DEBUG 1
#else
#define TORIMEM_DEBUG 0
#endif

enum ToriMem_Kind
{
    TORIMEM_HEAP = 0,
    TORIMEM_ARENA = 1,
    TORIMEM_POOL = 2,
};

struct ToriMem_Chunk;
struct ToriMem_Block;
struct ToriMem_Prefix;

struct ToriMem_Group
{
    const char* name;
    struct ToriMem_Group* parent;
    int kind;
    int live; /* 1 between Init and End */

    /* Counters. Atomic: a HEAP group may be touched from the audio thread
     * under the device lock while the frame thread holds it too. */
    intptr_t live_blocks;
    intptr_t live_bytes;
    intptr_t peak_bytes;
    intptr_t total_allocs;
    intptr_t live_children;
    intptr_t chunk_bytes; /* ARENA/POOL: bytes of chunk memory held */

    /* Registry of every live group, for the stats tree. */
    struct ToriMem_Group* reg_prev;
    struct ToriMem_Group* reg_next;

    /* Blocks that are their own malloc and carry a prefix: HEAP blocks in a
     * debug build, ARENA blocks with arenas off. Newest first. */
    struct ToriMem_Prefix* list;
    uint32_t next_seq;
    int lock;

    /* ARENA */
    struct ToriMem_Chunk* chunks;
    struct ToriMem_Chunk* cur;
    struct ToriMem_Chunk* floor_chunk; /* innermost open mark */
    size_t floor_off;
    int open_marks;
    size_t chunk_size; /* ARENA without a POOL parent, and POOL */
    void const* owner_thread;

    /* ARENA made recycling (ToriMem_ArenaRecycle): a free list per 16-byte
     * size class up to TORIMEM_RECYCLE_MAX_BYTES, NULL otherwise. */
    unsigned char** recycle;
    int recycling; /* ToriMem_ArenaRecycle was called (with arenas off too) */
    int sealed;    /* ToriMem_ArenaSeal: ends with its last block */

    /* POOL: its chunks come in blocks of `block_chunks`. Those with a free chunk, by
     * whether one is taken; a block with none free is on neither list. */
    struct ToriMem_Block* pool_part;
    struct ToriMem_Block* pool_whole;
    int block_chunks;
    uint64_t pool_last_used; /* frame count when a chunk was last taken or given back */

    /* Made by ToriMem_ArenaNew: the struct (and its name) are the
     * allocator's, released by ToriMem_GroupDelete. */
    int heap_struct;
};

struct ToriMem_Mark
{
    struct ToriMem_Chunk* chunk;
    size_t off;
    uint32_t seq;
    intptr_t live_blocks; /* the group's counters at the mark: a release */
    intptr_t live_bytes;  /* Rewind restores them instead of walking */
    struct ToriMem_Chunk* prev_floor_chunk;
    size_t prev_floor_off;
    int depth;
};

/* ---- The worker cap ------------------------------------------------------- */

/*
 * What a worker program may hold, counted where it allocates. A thread that
 * enters the cap (ToriMem_CapEnterThread: the native worker thread, the
 * browser's worker module) has every heap block and page it allocates charged
 * to it BEFORE the memory is taken; the block remembers (F_CAPPED), so its
 * free gives the bytes back on whichever thread frees it (a reply block the
 * game thread frees). An arena's blocks are not charged: an arena is its
 * owner thread's and is given back in bulk.
 *
 * At the limit the allocation does not happen: the cap's `over` hook runs on
 * the allocating thread and must not return (the native worker thread jumps
 * out of its turn and dies: a worker LOST, the session goes on); with no hook
 * the process dies, as out of memory does. One cap per process: the worker's.
 */
struct ToriMem_Cap
{
    char const* name;
    /* Bytes it may hold; 0: no limit (only counted). */
    size_t limit;
    intptr_t live;
    intptr_t peak;
    /* Allocations refused at the limit. */
    intptr_t refused;
    /* Runs at the limit, on the allocating thread; must not return. */
    void (*over)(struct ToriMem_Cap* cap, size_t asked);
};

/* The worker program's cap (process-wide). */
struct ToriMem_Cap*
ToriMem_WorkerCap(void);

/* Count this thread's heap allocations against `cap` from now on (NULL:
 * none). Only the worker cap. */
void
ToriMem_CapEnterThread(struct ToriMem_Cap* cap);

/* The cap this thread counts against, or NULL. */
struct ToriMem_Cap*
ToriMem_CapOfThread(void);

void
ToriMem_CapSetLimit(
    struct ToriMem_Cap* cap,
    size_t limit);

/* Bytes held now, and the most ever held. */
size_t
ToriMem_CapLive(struct ToriMem_Cap const* cap);

size_t
ToriMem_CapPeak(struct ToriMem_Cap const* cap);

/* Start a new peak from what is held now (a measurement's start). */
void
ToriMem_CapResetPeak(struct ToriMem_Cap* cap);

/* ---- Process setup ------------------------------------------------------ */

/** First thing in main(): reads TORIRS_ARENAS, TORIRS_MEM_STRICT and
 *  TORIRS_MEM_STATS and starts PROCESS. Aborts if any group allocated before
 *  it. A binary that never calls it still works: the first allocation starts
 *  PROCESS with the defaults. */
void
ToriMem_Init(void);

/** Last thing before exit: ends this thread's FRAME, then PROCESS, which
 *  reports anything still live at exit. Prints the stats tree first if
 *  TORIRS_MEM_STATS is set. */
void
ToriMem_Shutdown(void);

/** The root group. Children: FRAME, the pools, every object group. */
struct ToriMem_Group*
ToriMem_Process(void);

/** The pool every task's arena draws its chunks from (4 KB chunks). */
struct ToriMem_Group*
ToriMem_Tasks(void);

/** The pool every script VM's arena draws its chunks from (16 KB chunks). */
struct ToriMem_Group*
ToriMem_Vms(void);

/** WORLDS: the pool every zone's arena draws its chunks from
 *  (TORIMEM_WORLD_CHUNK_BYTES). It keeps every chunk given back, so the
 *  next zones are built in the last ones' chunks: it holds at most what the
 *  most zones alive at once ever used -- a scene's, and those made and not
 *  shown yet. Like the page pool, it does not keep them
 *  idle: once no chunk has been taken or given back for
 *  TORIMEM_PAGE_IDLE_FRAMES frames (ToriMem_FrameEnd counts them; a build
 *  takes chunks every frame it runs), its free chunks go back to malloc,
 *  some a frame, for anything to use until the next rebuild. */
struct ToriMem_Group*
ToriMem_Worlds(void);

/** ASSET: everything the cache provider keeps -- decoded types, models,
 *  sprites, fonts, sounds -- and every ToriRS_* destructor frees from it. A
 *  heap group under PROCESS; entries leave one at a time on eviction. */
struct ToriMem_Group*
ToriMem_Assets(void);

/* ---- Subsystem groups ----------------------------------------------------
 *
 * Every allocation in src/ belongs to exactly one of these, or to FRAME, a
 * task's arena (ToriRS_TaskMem), ASSET, or a lib:* group. Each is a HEAP
 * group under PROCESS, made on first use from any thread. Its blocks are
 * freed one at a time by the subsystem that owns them; the exit walk
 * (ToriMem_Shutdown) proves each subsystem freed everything it allocated.
 *
 *   PROCESS (heap) -- app, boot, config, prefs: lives until exit
 *   |
 *   |-- client ----------------------------------------------------------
 *   |   ui        the UI tree, interfaces, layout, chrome, revconfig
 *   |   render    painters, Soft3D raster state, procedural textures:
 *   |   |         what outlives any one renderer
 *   |   +-- renderer  the running GPU renderer and every trspk block it
 *   |             asked for (atlases, batches, model arenas); ended by
 *   |             renderer stop, so a renderer switch proves it all freed
 *   |   audio     mixer, sound bank, audio backends   (audio thread too)
 *   |   net       transports, IO, protocol buffers    (IO thread too)
 *   |   session   game state from login to logout: varps, varcs, invs,
 *   |             chat, clan, loot, social, entity state
 *   |   scene     the built region: world builder output, collision,
 *   |             minimap, world entities' scene data
 *   |   plugins   the plugin host and every plugin
 *   |   script    the CS2 VM and client script queue
 *   |   editor    the map editor and its daemon
 *   |   assets    the cache provider's decoded types (ToriMem_Assets)
 *   |
 *   |-- server ----------------------------------------------------------
 *   |   server:content   packs, configs, db tables, content text
 *   |   server:world     zones, npcs, locs, objs, scene, instances
 *   |   server:players   sessions, players, banks, containers
 *   |   server:scripts   the ServerScript VM and its states
 *   |   server:net       links, pipes, websocket, js5 serving
 *   |
 *   +-- compiler  the ServerScript / CS2 compilers (build-time tools too)
 *
 * Today each ends at exit, except renderer, which ends at renderer stop.
 * Session and scene are the next to get their own checked ends: logout and
 * region rebuild.
 */
struct ToriMem_Group* ToriMem_Ui(void);
struct ToriMem_Group* ToriMem_Render(void);

/** The running renderer's group, a child of render. Aborts when no renderer
 *  is running: a renderer's memory has nowhere else to go. */
struct ToriMem_Group* ToriMem_Renderer(void);

/** Begin and end the renderer group: the host's renderer start and stop, one
 *  renderer at a time. End checks every block the renderer allocated was
 *  freed, then gives the page pool's free pages back to malloc
 *  (ToriMem_PagePoolRelease): the next renderer's sizes are not this one's. */
void
ToriMem_RendererBegin(void);

void
ToriMem_RendererEnd(void);
struct ToriMem_Group* ToriMem_Audio(void);
struct ToriMem_Group* ToriMem_Net(void);
struct ToriMem_Group* ToriMem_Session(void);
struct ToriMem_Group* ToriMem_Scene(void);
struct ToriMem_Group* ToriMem_Plugins(void);
struct ToriMem_Group* ToriMem_Script(void);
struct ToriMem_Group* ToriMem_Editor(void);
struct ToriMem_Group* ToriMem_ServerContent(void);
struct ToriMem_Group* ToriMem_ServerWorld(void);
struct ToriMem_Group* ToriMem_ServerPlayers(void);
struct ToriMem_Group* ToriMem_ServerScripts(void);
struct ToriMem_Group* ToriMem_ServerNet(void);
struct ToriMem_Group* ToriMem_Compiler(void);

int
ToriMem_ArenasOn(void);

/* ---- Groups ------------------------------------------------------------- */

void
ToriMem_GroupInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent);

/*
 * A zone arena's chunk. A zone of the world is 0.02 to 0.5 MB in some hundreds
 * of blocks, 99% of them under 4 KB, and up to 300 zones are held at once: half a
 * chunk is lost at the end of each (with 8 KB, 0.3 MB of the 64 MB client). A
 * zone's chunks go back to the pool with it, and the next zone takes them. The 80
 * bytes are the chunk's header and its part of the block's.
 */
#define TORIMEM_WORLD_CHUNK_BYTES ((size_t)4 * 1024 - 80)

/*
 * They come from malloc, and go back, 64 KB at a time. Given back 4 KB at a time,
 * one free() in some thousands is the one that empties a region of malloc's, and
 * macOS takes 3-10 ms inside it to hand the region to the system: once or twice in a
 * minute of travel. In blocks of this size that was once in six such minutes, 2.8 ms.
 */
#define TORIMEM_WORLD_BLOCK_CHUNKS 16

/* A recycling arena reuses freed blocks of up to this size, by exact 16-byte
 * class; a larger freed block waits for the reset like any arena block. */
#define TORIMEM_RECYCLE_MAX_BYTES ((size_t)4096)
#define TORIMEM_RECYCLE_CLASSES ((int)(TORIMEM_RECYCLE_MAX_BYTES / 16))

/** An ARENA. `chunk_bytes` 0 takes the chunk size of a POOL parent. */
void
ToriMem_ArenaInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes);

/** Make an ARENA recycling: a block freed while the arena lives (not the
 *  last block, which gives its space back as in any arena) goes on a free
 *  list for its 16-byte size class, up to TORIMEM_RECYCLE_MAX_BYTES, and the
 *  next request of that class takes it. For an arena whose blocks are freed
 *  in no order during a long life -- a world, whose build makes and frees as
 *  much scratch as it keeps, and whose locs change while it is drawn. No
 *  marks (they abort): a reused block below a mark would outlive its rewind.
 *  With arenas off this does nothing: every block is its own malloc. */
void
ToriMem_ArenaRecycle(struct ToriMem_Group* group);

/** Nothing more will be allocated from `group` (one of ToriMem_ArenaNew): it
 *  ends, and its struct goes, when its last block is freed -- now, when it has
 *  none. For memory many hands free, none of them knowing it is the last: a
 *  zone of the world. The caller forgets the pointer. */
void
ToriMem_ArenaSeal(struct ToriMem_Group* group);

/** Give a POOL's free chunks back to malloc until it holds at most
 *  `keep_bytes` of them, or none but in blocks that are part taken. */
void
ToriMem_PoolTrim(
    struct ToriMem_Group* pool,
    size_t keep_bytes);

/** At most `most` chunks of that: true, there is more to give back. */
bool
ToriMem_PoolTrimSome(
    struct ToriMem_Group* pool,
    size_t keep_bytes,
    int most);

void
ToriMem_PoolInit(
    struct ToriMem_Group* group,
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes);

/** The one place a group's blocks are released, for a group that is used
 *  again (FRAME, SCENE, CONTENT, vm:*). Checks every block was freed and that
 *  no child group is live, then (ARENA) rewinds the chunks. */
void
ToriMem_GroupReset(struct ToriMem_Group* group);

/** Reset, then retire the group: chunks back to the parent pool or malloc,
 *  out of the registry. The struct may be Init'ed again afterwards. */
void
ToriMem_GroupEnd(struct ToriMem_Group* group);

/** An ARENA whose struct the allocator owns, for an object that is itself
 *  freed before its group can be checked (a task's shell is freed by its own
 *  vtable). The name is copied. */
struct ToriMem_Group*
ToriMem_ArenaNew(
    const char* name,
    struct ToriMem_Group* parent,
    size_t chunk_bytes);

/** End a group made by ToriMem_ArenaNew and release its struct. NULL ok. */
void
ToriMem_GroupDelete(struct ToriMem_Group* group);

/* ---- Blocks ------------------------------------------------------------- */

/* Always passed; stored only when sites are on (a debug build, or
 * TORIRS_MEM_SITES=1 in any build). OPT=1 is the default lane here, so the
 * walk naming sites cannot be a debug-only feature. */
#define TORIMEM_SITE __FILE__, __LINE__

void*
ToriMem_AllocAt(
    struct ToriMem_Group* group,
    size_t size,
    const char* file,
    int line);

void*
ToriMem_CallocAt(
    struct ToriMem_Group* group,
    size_t count,
    size_t size,
    const char* file,
    int line);

void*
ToriMem_ReallocAt(
    struct ToriMem_Group* group,
    void* ptr,
    size_t size,
    const char* file,
    int line);

char*
ToriMem_StrdupAt(
    struct ToriMem_Group* group,
    const char* str,
    const char* file,
    int line);

char*
ToriMem_StrndupAt(
    struct ToriMem_Group* group,
    const char* str,
    size_t max_len,
    const char* file,
    int line);

void*
ToriMem_MemdupAt(
    struct ToriMem_Group* group,
    const void* src,
    size_t size,
    const char* file,
    int line);

/** Never returns NULL. Size 0 still returns a distinct block. */
#define ToriMem_Alloc(group, size) ToriMem_AllocAt((group), (size), TORIMEM_SITE)
#define ToriMem_Calloc(group, count, size)                                                         \
    ToriMem_CallocAt((group), (count), (size), TORIMEM_SITE)
/** `ptr` may be NULL. Size 0 frees and returns NULL. */
#define ToriMem_Realloc(group, ptr, size) ToriMem_ReallocAt((group), (ptr), (size), TORIMEM_SITE)
#define ToriMem_Strdup(group, str) ToriMem_StrdupAt((group), (str), TORIMEM_SITE)
#define ToriMem_Strndup(group, str, max_len)                                                       \
    ToriMem_StrndupAt((group), (str), (max_len), TORIMEM_SITE)
#define ToriMem_Memdup(group, src, size) ToriMem_MemdupAt((group), (src), (size), TORIMEM_SITE)

/** NULL is accepted. Aborts if the block belongs to another group. */
void
ToriMem_Free(
    struct ToriMem_Group* group,
    void* ptr);

/** Hand a block to a longer-lived group. Returns the block's new address:
 *  an ARENA block is copied. Aborts if `to` is a descendant of `from`. */
void*
ToriMem_Move(
    void* ptr,
    struct ToriMem_Group* from,
    struct ToriMem_Group* to);

/** `to` takes ownership of a block, from whichever group holds it now: the
 *  one statement at a steal ("this decoded array is the cache's now"). Same
 *  rules and return value as ToriMem_Move. */
void*
ToriMem_Adopt(
    void* ptr,
    struct ToriMem_Group* to);

/** The group a block belongs to. Aborts on a block not from a group. */
struct ToriMem_Group*
ToriMem_GroupOf(const void* ptr);

/* ---- Pages ----------------------------------------------------------------
 *
 * Storage that outgrows one ordinary block comes as PAGES: fixed-size blocks
 * of a handful of sizes (a renderer's vertex page, its triangle page). A page
 * of one size is interchangeable with every other page of that size, so a
 * freed page always fits the next request for one: the heap holds the most
 * pages ever live at once, never a hole the next request is too big for.
 *
 * That is the point. The web heap can grow and never shrink, and one block per
 * world build -- 75 MB, then 235 MB, then 170 MB, each at a fresh address while
 * the last was still live -- left holes no later build fit: an iPhone's tab
 * grew from 768 MB to 1.3 GB with half of it free, and was killed
 * (2026-11-28). The same bytes in pages are reused exactly.
 *
 * A page is charged to the group that took it, like a block: its end checks
 * every page was given back. A page given back is kept, per size, in the
 * process's page pool ("pages" in the stats tree) for the next request. With
 * arenas off (ASan, MEMTRACE) a page is a plain malloc and a give-back frees
 * it, so a page used after it went back is a heap-use-after-free.
 *
 * The pool does not keep a size's high-water mark for ever. A size class that
 * has neither handed out nor taken back a page for TORIMEM_PAGE_IDLE_FRAMES
 * frames (ToriMem_FrameEnd counts them) gives all its free pages back to
 * malloc, and a renderer's end (ToriMem_RendererEnd) gives back every free
 * page at once: the renderer that took them is gone. Measured on the web
 * (logs/taskq/heap512): kept for ever, the pool held 50-127 MB of free pages
 * at the heap's peak, and a renderer's 128-151 MB after switching to another
 * renderer that could use none of it. A whole idle class goes back at once,
 * so what malloc gets is a run of same-size blocks: the next build's pages fit
 * the holes they leave exactly, and until then malloc can lend them out.
 *
 * Sizes: at least TORIMEM_PAGE_MIN_BYTES, and at most TORIMEM_PAGE_CLASSES
 * distinct sizes per process (a renderer's formats, its triangle table, one
 * per entity pool kind) -- a caller asking for arbitrary sizes would only
 * have moved the fragmentation here, so a new size past that aborts.
 *
 * And the other half of the rule: no site that keeps making ordinary blocks
 * over TORIMEM_BIG_BLOCK_BYTES. A table made once and kept is harmless; a site
 * that makes them again -- a buffer regrown, a build's storage remade -- is
 * what leaves holes. The first big block from a site prints a
 * `torimem: big block` line, the second a `torimem: big block CHURN` line
 * (TORIRS_MEM_STRICT=1 aborts there), every one is counted
 * (ToriMem_BigBlocks), and TORIRS_MEM_STATS lists the sites at exit. Storage
 * that is remade at that size belongs in pages.
 */
#define TORIMEM_PAGE_MIN_BYTES ((size_t)64 * 1024)
#define TORIMEM_PAGE_CLASSES 32
/* Frames a size class must sit unused before its free pages go back to
 * malloc: 5 s at 60 Hz. A world build takes and gives back pages every frame
 * it runs, so a build never loses its own pages mid-way. */
#define TORIMEM_PAGE_IDLE_FRAMES 300u
#define TORIMEM_BIG_BLOCK_BYTES ((size_t)4 * 1024 * 1024)

void*
ToriMem_PageAllocAt(
    struct ToriMem_Group* group,
    size_t bytes,
    const char* file,
    int line);

#define ToriMem_PageAlloc(group, bytes) ToriMem_PageAllocAt((group), (bytes), TORIMEM_SITE)

/** Give a page back to the pool. NULL is accepted. Aborts on a block that is
 *  not a page, or a page of another group. */
void
ToriMem_PageFree(
    struct ToriMem_Group* group,
    void* page);

/** Bytes of free pages the pool holds for reuse. */
size_t
ToriMem_PagePoolBytes(void);

/*
 * A HANDOVER BLOCK: `bytes` that one thread makes and another frees (a wire to
 * a worker, a parcel). NET's, whose blocks any thread may free. One over 1 MB,
 * up to a 4 MB part with its headers, is a page of one size, so the same bytes
 * serve part after part instead of fragmenting the heap. The free is told the
 * size the block was made with: its owner keeps it in the block's own header.
 * Not zeroed.
 */
void*
ToriMem_HandoverAlloc(size_t bytes);

/** Another thread has been handed `block` and may keep it: it no longer counts
 *  against the worker's cap. */
void
ToriMem_HandoverTaken(void* block);

/** NULL is accepted. */
void
ToriMem_HandoverFree(
    void* block,
    size_t bytes);

/** Give every free page the pool holds back to malloc now (ToriMem_RendererEnd
 *  does). Pages still taken are untouched. */
void
ToriMem_PagePoolRelease(void);

/** Ordinary blocks over TORIMEM_BIG_BLOCK_BYTES allocated so far. */
intptr_t
ToriMem_BigBlocks(void);

/** Told of each big block ToriMem names (the first from a site, and the
 *  second: `churn`). With a hook installed the HOST says it -- the client
 *  through its telemetry (main.c: the torimem: line and the black box's
 *  big_block event, telemetry source `mem`); with none, ToriMem prints the
 *  torimem: line itself. The count and TORIRS_MEM_STRICT's abort on churn are
 *  ToriMem's either way. `group` is the group's path, `site` the site as the
 *  line names it. Called on the allocating thread, inside the allocation: the
 *  hook must not allocate from a group. NULL removes it. */
typedef void (*ToriMem_BigBlockHook)(
    char const* group,
    size_t bytes,
    char const* site,
    int churn);

void
ToriMem_SetBigBlockHook(ToriMem_BigBlockHook hook);

/** The line ToriMem_BigBlockHook's host says, for a host that says it itself:
 *  "torimem: big block ..." with its newline. */
#define TORIMEM_BIG_BLOCK_LINE "torimem: big block %lu bytes in %s at %s\n"
#define TORIMEM_BIG_BLOCK_CHURN_LINE                                                               \
    "torimem: big block CHURN %lu bytes in %s at %s -- a site that keeps making blocks "            \
    "this big fragments the heap; its storage belongs in pages (ToriMem_PageAlloc)\n"

/** TORIRS_MEM_STATS's dump at ToriMem_Shutdown (the tree, the pages, the big
 *  blocks), on or off: a host with its own switches (the client's telemetry,
 *  source `mem`) sets it after ToriMem_Init; ToriMem_Init reads the variable
 *  for every other host. */
void
ToriMem_SetStatsDump(int on);

/* ---- Scratch inside an ARENA -------------------------------------------- */

/** Marks nest; rewind them innermost first. */
struct ToriMem_Mark
ToriMem_Mark(struct ToriMem_Group* group);

/* Blocks visited by an arena walk (reset, end, rewind, checked rewind) since
 * the process started. A release build's arenas visit none. */
intptr_t
ToriMem_ArenaWalkedBlocks(void);

/** Release everything allocated since the mark: the rewind IS the free. */
void
ToriMem_Rewind(
    struct ToriMem_Group* group,
    struct ToriMem_Mark mark);

/** A nested reset: check everything allocated since the mark was freed,
 *  then rewind. A server tick inside the client's frame ends with this. */
void
ToriMem_CheckedRewind(
    struct ToriMem_Group* group,
    struct ToriMem_Mark mark);

/* ---- FRAME -------------------------------------------------------------- */

/** This thread's FRAME arena, created on first use. */
struct ToriMem_Group*
ToriMem_Frame(void);

/** Reset this thread's FRAME. Called at the end of one loop iteration:
 *  MainFrame_Step (client), the host loop (standalone server). It is also the
 *  page pool's frame count: a size class idle for TORIMEM_PAGE_IDLE_FRAMES of
 *  these gives its free pages back to malloc. */
void
ToriMem_FrameEnd(void);

/** A thread other than main that used FRAME ends it before it exits. */
void
ToriMem_ThreadExit(void);

/* ---- Library allocations ------------------------------------------------ */

/*
 * One group per library, under PROCESS, ended at exit. A library's allocation
 * lands here unless the calling thread is inside a scope. Host code that frees
 * library memory names the library's group; host code that builds memory a
 * library will free (a sprite's pixels, a model's arrays) allocates it here,
 * in its final owner's group. src/mem/torirs_mem_libs.h installs the hooks.
 */
struct ToriMem_Group*
ToriMem_LibRSCache(void);

struct ToriMem_Group*
ToriMem_LibToriDraw(void);

struct ToriMem_Group*
ToriMem_LibTRSPK(void);

struct ToriMem_Group*
ToriMem_LibHMap(void);

struct ToriMem_Group*
ToriMem_LibRSProt(void);

struct ToriMem_Group*
ToriMem_LibBZip(void);


struct ToriMem_Scope
{
    struct ToriMem_Group* prev;
};

/** Route this thread's library allocations to `group` until the matching
 *  Leave. Scopes nest. Outside any scope a library allocates from the group
 *  it was installed with (its lib:* group). */
struct ToriMem_Scope
ToriMem_ScopeEnter(struct ToriMem_Group* group);

/** Inside a scope, send this thread's library allocations back to their own
 *  lib:* groups until the matching Leave: for a call inside a world's build
 *  that makes something the scene or the cache keeps past the world (a scene
 *  element, a cache entry). */
struct ToriMem_Scope
ToriMem_ScopeLibraries(void);

void
ToriMem_ScopeLeave(struct ToriMem_Scope scope);

/* The hook signature every library's SetAllocator takes; `user` is the
 * library's lib:* group. A library's free and realloc credit the group in
 * the block's header, whichever scope they run in. */
void*
ToriMem_LibMalloc(
    size_t size,
    void* user);

void*
ToriMem_LibCalloc(
    size_t count,
    size_t size,
    void* user);

void*
ToriMem_LibRealloc(
    void* ptr,
    size_t size,
    void* user);

void
ToriMem_LibFree(
    void* ptr,
    void* user);

/* A library's page hooks (trspk's TRSPK_Allocator.page_alloc_fn): a page from
 * the calling scope's group, else `user`'s; given back through the group in
 * its header. */
void*
ToriMem_LibPageAlloc(
    size_t bytes,
    void* user);

void
ToriMem_LibPageFree(
    void* page,
    void* user);

/* ---- Audit -------------------------------------------------------------- */

/** Subsystems one rollup reports. Thirty-two: PROCESS has about twenty
 *  children in a client, and a fold keeps the plugin and interface heaps one
 *  row each. */
#define TORIMEM_ROLLUP_MAX 32
#define TORIMEM_ROLLUP_NAME_MAX 24

struct ToriMem_RollupEntry
{
    /** The child of PROCESS; for a family named `family:part` the family
     *  (plugin:*, iface:*, server:* are one row each), and for a library the
     *  part (lib:rscache is "rscache"). */
    char name[TORIMEM_ROLLUP_NAME_MAX];
    /** Live bytes of it and of every group under it. */
    intptr_t live_bytes;
};

struct ToriMem_Rollup
{
    /** Live bytes of every group, PROCESS's own included. */
    intptr_t live_bytes;
    /** Groups walked: what the read cost. */
    int groups;
    int count;
    struct ToriMem_RollupEntry entries[TORIMEM_ROLLUP_MAX];
};

/**
 * Every group's live bytes in one walk of the registry, rolled into the
 * subsystem (the child of PROCESS) it lives under. Asked by the Client
 * Settings Status page twice a second while it is open, and by nothing else:
 * it reads the counters every allocation already keeps, and adds none. A
 * subsystem past TORIMEM_ROLLUP_MAX is counted in the total only.
 */
void
ToriMem_Rollup(struct ToriMem_Rollup* out);

/** Every group's live bytes summed (ToriMem_Rollup's `live_bytes`) in one walk
 *  of the registry, without the rows: the tracked heap in use, cheap enough to
 *  read every frame of a world rebuild (the background stage's decision and
 *  its peaks, app_world_job.c). */
intptr_t
ToriMem_LiveTotal(void);

/** The group tree with live and peak bytes per node, children rolled into
 *  their parents. Siblings with the same name are folded ("task:x  x12"). */
void
ToriMem_DumpTree(FILE* out);

/** Every group holding `min_live` bytes or more, with its largest allocation
 *  sites by live bytes (TORIRS_MEM_SITES=1, or a debug build, names them;
 *  otherwise they fold into one "(run with ...)" row). For finding what a
 *  budget is spent on: TORIRS_MEM_DUMP_FRAMES prints it at chosen frames. An
 *  arena another thread owns is listed by its totals, not walked. */
void
ToriMem_DumpSites(
    FILE* out,
    intptr_t min_live);

/** The same tree as one JSON object for the web page's black box:
 *  `{"path/to/group":[live_bytes,peak_bytes,folded_count],...}`, down to
 *  `max_depth` levels, leaving out nodes whose live bytes (with their
 *  children's) are under `min_live`. malloc'd; the caller frees it. */
char*
ToriMem_TreeJson(
    int max_depth,
    intptr_t min_live);


/* Point a library's own allocator interface (struct <Type>_Allocator, set by
 * its <set_fn>) at a lib:* group. The libraries know nothing of ToriMem: each
 * defaults to malloc/free, and a binary that never installs keeps them that
 * way. See mem/torirs_mem_libs.h. */
#define TORIMEM_INSTALL_LIB(Type, set_fn, group_fn)                                                \
    do                                                                                             \
    {                                                                                              \
        struct Type##_Allocator a = {                                                              \
            ToriMem_LibMalloc, ToriMem_LibCalloc, ToriMem_LibRealloc, ToriMem_LibFree, group_fn(), \
        };                                                                                         \
        set_fn(&a);                                                                                \
    } while( 0 )

#endif /* TORIRS_MEM_H */
