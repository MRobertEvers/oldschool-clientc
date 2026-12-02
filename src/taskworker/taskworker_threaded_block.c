/*
 * TaskWorker_Threaded's blocks: every message, reply and start that crosses
 * to a worker thread is one, a header in front of its payload. See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <string.h>

/* ---- blocks --------------------------------------------------------------- */

struct TaskWorker_Wire*
TaskWorker_Threaded_WireNew(int size)
{
    struct TaskWorker_Wire* wire;

    assert(size >= (int)sizeof(struct TaskWorker_Wire));
    /* NET: a block is an IO payload, a heap group's, so either thread may free
     * the one it was handed. */
    wire = ToriMem_Calloc(ToriMem_Net(), 1, (size_t)size);
    assert(wire);
    wire->size = size - (int)sizeof(struct TaskWorker_Wire);
    return wire;
}

void*
TaskWorker_Threaded_BlockNew(int size)
{
    assert(size >= 0);
    return TaskWorker_Threaded_WireBlock(TaskWorker_Threaded_WireNew((int)sizeof(struct TaskWorker_Wire) + size));
}

void*
TaskWorker_Threaded_BlockCopy(
    void const* bytes,
    int size)
{
    void* block;

    assert(bytes || size == 0);
    block = TaskWorker_Threaded_BlockNew(size);
    if( size > 0 )
        memcpy(block, bytes, (size_t)size);
    return block;
}

void
TaskWorker_Threaded_BlockFree(void* block)
{
    if( !block )
        return;
    ToriMem_Free(ToriMem_Net(), TaskWorker_Threaded_BlockWire(block));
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
