/*
 * TaskWorker_Threaded's blocks: every message, reply and start that crosses
 * to a worker thread is one, a header in front of its payload. See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
#include <string.h>

/* ---- blocks --------------------------------------------------------------- */

/* Every block made, on any thread (a relaxed 32-bit atomic, lock-free on every
 * lane, win32 included: only ever read as a total). */
static uint32_t s_blocks_made;

uint64_t
TaskWorker_Threaded_BlocksMade(void)
{
    return (uint64_t)__atomic_load_n(&s_blocks_made, __ATOMIC_RELAXED);
}

/*
 * A big block (a world rebuild's part: 4 MB, made and freed every part of
 * every rebuild, on both sides) is a PAGE of one size class: the same bytes
 * reused part after part, where a heap block that size each time fragmented
 * the heap (`torimem: big block CHURN` at this site). Whether a wire is a
 * page follows from its size alone, which travels in its header, so either
 * side frees it right (TaskWorker_Threaded_WireFree).
 */
#define TASKWORKER_WIRE_PAGE_BYTES ((size_t)4 * 1024 * 1024 + (size_t)64 * 1024)
#define TASKWORKER_WIRE_PAGE_FROM ((size_t)1024 * 1024)

static int
taskworker_wire_paged(size_t total)
{
    return total > TASKWORKER_WIRE_PAGE_FROM && total <= TASKWORKER_WIRE_PAGE_BYTES;
}

static struct TaskWorker_Wire*
taskworker_wire_alloc(
    int size,
    int zeroed)
{
    struct TaskWorker_Wire* wire;

    assert(size >= (int)sizeof(struct TaskWorker_Wire));
    /* NET: a block is an IO payload, a heap group's, so either thread may free
     * the one it was handed (pages too: the page pool is locked). */
    if( taskworker_wire_paged((size_t)size) )
    {
        wire = ToriMem_PageAlloc(ToriMem_Net(), TASKWORKER_WIRE_PAGE_BYTES);
        assert(wire);
        if( zeroed )
            memset(wire, 0, (size_t)size);
        else
            memset(wire, 0, sizeof(*wire));
    }
    else if( zeroed )
        wire = ToriMem_Calloc(ToriMem_Net(), 1, (size_t)size);
    else
    {
        wire = ToriMem_Alloc(ToriMem_Net(), (size_t)size);
        assert(wire);
        memset(wire, 0, sizeof(*wire));
    }
    assert(wire);
    wire->size = size - (int)sizeof(struct TaskWorker_Wire);
    __atomic_fetch_add(&s_blocks_made, 1, __ATOMIC_RELAXED);
    return wire;
}

struct TaskWorker_Wire*
TaskWorker_Threaded_WireNew(int size)
{
    return taskworker_wire_alloc(size, 1);
}

struct TaskWorker_Wire*
TaskWorker_Threaded_WireNewUninit(int size)
{
    return taskworker_wire_alloc(size, 0);
}

#if defined(__EMSCRIPTEN__)
EMSCRIPTEN_KEEPALIVE
#endif
void
TaskWorker_Threaded_WireFree(struct TaskWorker_Wire* wire)
{
    if( !wire )
        return;
    assert(wire->size >= 0);
    if( taskworker_wire_paged(sizeof(*wire) + (size_t)wire->size) )
        ToriMem_PageFree(ToriMem_Net(), wire);
    else
        ToriMem_Free(ToriMem_Net(), wire);
}

void*
TaskWorker_Threaded_BlockNew(int size)
{
    assert(size >= 0);
    return TaskWorker_Threaded_WireBlock(TaskWorker_Threaded_WireNew((int)sizeof(struct TaskWorker_Wire) + size));
}

void*
TaskWorker_Threaded_BlockNewUninit(int size)
{
    assert(size >= 0);
    return TaskWorker_Threaded_WireBlock(TaskWorker_Threaded_WireNewUninit((int)sizeof(struct TaskWorker_Wire) + size));
}

void*
TaskWorker_Threaded_BlockCopy(
    void const* bytes,
    int size)
{
    void* block;

    assert(bytes || size == 0);
    block = TaskWorker_Threaded_BlockNewUninit(size);
    if( size > 0 )
        memcpy(block, bytes, (size_t)size);
    return block;
}

void
TaskWorker_Threaded_BlockFree(void* block)
{
    if( !block )
        return;
    TaskWorker_Threaded_WireFree(TaskWorker_Threaded_BlockWire(block));
}

int
TaskWorker_Threaded_BlockSize(void const* block)
{
    assert(block);
    return ((struct TaskWorker_Wire const*)block - 1)->size;
}

struct TaskWorker_Wire*
TaskWorker_Threaded_BlockWire(void* block)
{
    assert(block);
    return (struct TaskWorker_Wire*)block - 1;
}

void*
TaskWorker_Threaded_WireBlock(struct TaskWorker_Wire* wire)
{
    assert(wire);
    return wire + 1;
}

/* The whole of a wire block, header included: what a platform posts. */
int
taskworker_wire_total(struct TaskWorker_Wire const* wire)
{
    return (int)sizeof(struct TaskWorker_Wire) + wire->size;
}
