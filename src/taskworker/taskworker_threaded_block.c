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

static struct TaskWorker_Wire*
taskworker_wire_alloc(
    int size,
    int zeroed)
{
    struct TaskWorker_Wire* wire;

    assert(size >= (int)sizeof(struct TaskWorker_Wire));
    wire = ToriMem_HandoverAlloc((size_t)size);
    assert(wire);
    memset(wire, 0, zeroed ? (size_t)size : sizeof(*wire));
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
    ToriMem_HandoverFree(wire, sizeof(*wire) + (size_t)wire->size);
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
