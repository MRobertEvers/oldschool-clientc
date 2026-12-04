#ifndef SRC_UI_UITREE_POOL_H
#define SRC_UI_UITREE_POOL_H

/*
 * THE UI TREE'S OWN POOLS.
 *
 * A container rebuild reclaims every row and creates it again. Opening the
 * bank used to cost about 3,500 trips to the allocator for the per-node data
 * those rows carry: 2,000 option and handler blocks of 900 to 1,300 bytes,
 * 1,000 handler argument lists, 200 short strings. A tree keeps what a
 * reclaimed row releases and hands it to the next row, in two pools of its
 * own. Both belong to one tree, are emptied when it is torn down, and start
 * empty in a checkpoint's copy.
 *
 * Under AddressSanitizer neither keeps anything (UITREE_POOLS_ON is 0): a
 * recycled block would hide the use after free the sanitizer reports.
 */

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__SANITIZE_ADDRESS__)
#define UITREE_POOLS_ON 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define UITREE_POOLS_ON 0
#endif
#endif
#ifndef UITREE_POOLS_ON
#define UITREE_POOLS_ON 1
#endif

/*
 * UITreeBlockPool: released blocks of ONE size.
 *
 * For a node's handler block and a handler's int argument list. These stay ordinary ToriMem_Ui() blocks, each its own
 * allocation, because code that holds only a component (a copy of a handler,
 * a test, a checkpoint) frees them with ToriMem_Free; a pooled one is simply
 * a block nobody has freed yet.
 */
struct UITreeBlockPool
{
    /** Released blocks, linked through their first pointer-sized bytes. */
    void* head;
    uint32_t count;
};

/** A released block AS IT WAS RELEASED (not zeroed), or NULL when the pool
 *  is empty. UITreeBlockPool_Take zeroes what this returns. The caller must
 *  make every field it reads valid before anyone reads it. */
static inline void*
UITreeBlockPool_TakeUncleared(struct UITreeBlockPool* pool)
{
    void* block;
    assert(pool);
    block = pool->head;
    if( !block )
        return NULL;
    memcpy(&pool->head, block, sizeof(void*));
    pool->count--;
    /* A released block has not been touched since, so it is cold, and a
     * rebuild takes hundreds in a row: ask for the next one now. */
    if( pool->head )
        __builtin_prefetch(pool->head, 1);
    return block;
}

/** A zeroed block of `size` bytes, or NULL when the pool is empty. */
static inline void*
UITreeBlockPool_Take(struct UITreeBlockPool* pool, size_t size)
{
    void* block;
    assert(size >= sizeof(void*));
    block = UITreeBlockPool_TakeUncleared(pool);
    if( block )
        memset(block, 0, size);
    return block;
}

/** Keep `block` for reuse. False when the pool already holds `max`: the
 *  caller frees it. The block must own nothing by now. */
static inline bool
UITreeBlockPool_Give(struct UITreeBlockPool* pool, void* block, uint32_t max)
{
    assert(pool);
    assert(block);
    if( !UITREE_POOLS_ON || pool->count >= max )
        return false;
    memcpy(block, &pool->head, sizeof(void*));
    pool->head = block;
    pool->count++;
    return true;
}

/** Free every pooled block. */
static inline void
UITreeBlockPool_Drain(struct UITreeBlockPool* pool)
{
    assert(pool);
    while( pool->head )
    {
        void* const block = pool->head;
        memcpy(&pool->head, block, sizeof(void*));
        ToriMem_Free(ToriMem_Ui(), block);
    }
    pool->count = 0;
}

/*
 * UITreeStringPool: short strings, in cells the tree owns.
 *
 * A node's text is nearly always a short label. A string that fits a cell
 * (UITREE_STRING_CELL bytes with its terminator) is stored in one, carved
 * from chunks of UITREE_STRING_CHUNK_CELLS cells; a released cell goes on a
 * free list for the next string. So a short string costs the allocator
 * nothing, new or recycled, beyond one chunk per thousand strings. A longer
 * string is an ordinary allocation.
 *
 * A cell is not an allocation of its own: it must come back through
 * UITreeStringPool_Free, which answers false for a string that is not the
 * pool's (a long one, or one a checkpoint copied) so the caller frees that.
 * Every free of a node's text is in ui/uitree.c and has the tree in hand.
 */
#define UITREE_STRING_CELL 32u
#define UITREE_STRING_CHUNK_CELLS 1024u

struct UITreeStringChunk
{
    struct UITreeStringChunk* next;
    char cells[UITREE_STRING_CHUNK_CELLS * UITREE_STRING_CELL];
};

struct UITreeStringPool
{
    struct UITreeStringChunk* chunks;
    /** Released cells, linked through their first pointer-sized bytes. */
    void* free_cells;
    /** Cells of the newest chunk not handed out yet. */
    uint32_t fresh;
    uint32_t live;
};

/** A copy of `text` in a cell, or NULL when it does not fit one (the caller
 *  allocates it). */
char*
UITreeStringPool_Dup(struct UITreeStringPool* pool, char const* text);

/** Release a string. False when it is not one of the pool's cells. */
bool
UITreeStringPool_Free(struct UITreeStringPool* pool, char* text);

/** Free every chunk. No cell may still be in use. */
void
UITreeStringPool_Release(struct UITreeStringPool* pool);

/*
 * UITreeRuns: variable-length records in one arena the tree owns, each reached
 * by a 16-bit handle (0 = none).
 *
 * For what a node only sometimes carries and reads only on the event that
 * needs it: its menu options (a counted, length-prefixed run of the texts it
 * has, ui/uitree_component_options.c) and its op-key bindings. The fixed
 * blocks they replace held all thirteen 64-byte texts and all ten bindings
 * whether a node had one or none: 896 and 484 bytes. A run holds what is
 * there.
 *
 * A handle indexes a slot table (offset and length), so a run can move: an
 * edit that grows a run appends it and leaves the old bytes dead, and when
 * the dead bytes outweigh the live ones the arena is compacted. A pointer
 * into the arena (UITreeRuns_At, a menu view) is therefore valid only until
 * the next write to the same tree's runs. A handle is valid until it is
 * dropped.
 */
struct UITreeRuns
{
    uint8_t* bytes;
    uint32_t used;
    uint32_t cap;
    /** Bytes of dropped or outgrown runs not compacted away yet. */
    uint32_t dead;
    /** Per handle: the run's offset in `bytes`; for a free handle, the next
     *  free handle. */
    uint32_t* off;
    /** Per handle: the run's length; 0 marks a free handle. */
    uint16_t* len;
    /** Handles made (slot 0 is never one), and the table's capacity. */
    uint32_t handles;
    uint32_t handle_cap;
    uint32_t free_head;
    /** Bumped by every write that can move a run's bytes or change them under
     *  a pointer already handed out (a compaction, a replace, a drop, a
     *  release). A menu view records it, so a view kept past one is caught
     *  (UITree_MenuViewCheck). Never reset. */
    uint32_t moves;
};

/** A new run holding `len` bytes (1..65535) of `data`. */
uint16_t
UITreeRuns_Put(
    struct UITreeRuns* runs,
    void const* data,
    size_t len);

/** Replace run `handle`'s bytes; the handle stays the same. */
void
UITreeRuns_Replace(
    struct UITreeRuns* runs,
    uint16_t handle,
    void const* data,
    size_t len);

/** A new run with the same bytes as `handle` (a node copied). */
uint16_t
UITreeRuns_Dup(
    struct UITreeRuns* runs,
    uint16_t handle);

/** Drop run `handle`. */
void
UITreeRuns_Drop(
    struct UITreeRuns* runs,
    uint16_t handle);

/** Free the arena and the slot table. */
void
UITreeRuns_Release(struct UITreeRuns* runs);

/** `dst` (empty) becomes a copy of `src`, every handle the same. */
void
UITreeRuns_CopyFrom(
    struct UITreeRuns* dst,
    struct UITreeRuns const* src);

/** Bytes the arena and its table hold. */
size_t
UITreeRuns_Bytes(struct UITreeRuns const* runs);

/** Run `handle`'s bytes and length. Valid until the next write to `runs`. */
static inline uint8_t const*
UITreeRuns_At(
    struct UITreeRuns const* runs,
    uint16_t handle,
    size_t* len_out)
{
    assert(runs);
    assert(handle != 0);
    assert(handle < runs->handles);
    assert(runs->len[handle] != 0);
    assert(len_out);
    *len_out = runs->len[handle];
    return runs->bytes + runs->off[handle];
}

#endif
