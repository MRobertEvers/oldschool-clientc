#include "task/task_parcel.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

_Static_assert(sizeof(struct TaskParcel) % 8 == 0, "the root is 8-aligned");
_Static_assert(TASK_PARCEL_HEADROOM % 16 == 0, "a parcel is as aligned as its block");

static uint32_t
round_up_8(uint32_t size)
{
    return (size + 7u) & ~7u;
}

TaskOffset
TaskLayout_Add(
    struct TaskLayout* layout,
    size_t bytes)
{
    TaskOffset at;

    assert(layout);
    assert(bytes < UINT32_MAX / 2u);
    if( layout->size == 0u )
        layout->size = (uint32_t)sizeof(struct TaskParcel);
    at = layout->size;
    assert(at < UINT32_MAX / 2u);
    layout->size = round_up_8(at + (uint32_t)bytes);
    return at;
}

struct TaskParcel*
TaskParcel_New(struct TaskLayout const* layout)
{
    struct TaskParcel* parcel;
    char* block;
    uint32_t size;

    assert(layout);
    size = layout->size ? layout->size : (uint32_t)sizeof(struct TaskParcel);
    block = ToriMem_HandoverAlloc((size_t)TASK_PARCEL_HEADROOM + size);
    assert(block);
    memset(block, 0, TASK_PARCEL_HEADROOM);
    parcel = (struct TaskParcel*)(block + TASK_PARCEL_HEADROOM);
    /* The last piece's rounding is nobody's to write. */
    memset((char*)parcel + size - 8u, 0, 8u);
    parcel->size = size;
    parcel->holders = 1u;
    parcel->lent = (struct TaskLent){ 0 };
    return parcel;
}

void
TaskParcel_Lend(
    struct TaskParcel* parcel,
    void* memory,
    size_t bytes,
    void (*free)(void* memory))
{
    assert(parcel);
    assert(memory);
    assert(free);
    assert(!parcel->lent.free);
    parcel->lent.memory = memory;
    parcel->lent.free = free;
    parcel->lent.bytes = bytes;
}

void
TaskParcel_Write(
    struct TaskParcel* parcel,
    TaskOffset at,
    void const* from,
    size_t bytes)
{
    size_t const padded = round_up_8((uint32_t)bytes);

    assert(parcel);
    assert(parcel->holders == 1u);
    assert(at >= sizeof(struct TaskParcel));
    assert(at + padded <= parcel->size);
    if( bytes == 0u )
        return;
    assert(from);
    memcpy(TASK_PARCEL_AT(parcel, at, char), from, bytes);
    memset(TASK_PARCEL_AT(parcel, at + bytes, char), 0, padded - bytes);
}

struct TaskParcel*
TaskParcel_Copy(struct TaskParcel const* parcel)
{
    struct TaskLayout layout;
    struct TaskParcel* copy;

    assert(parcel);
    assert(!parcel->lent.free);
    layout.size = parcel->size;
    copy = TaskParcel_New(&layout);
    memcpy(copy + 1, parcel + 1, parcel->size - sizeof(*parcel));
    return copy;
}

struct TaskParcel*
TaskParcel_Hold(struct TaskParcel* parcel)
{
    assert(parcel);
    assert(parcel->holders > 0u);
    parcel->holders++;
    return parcel;
}

void
TaskParcel_Free(struct TaskParcel* parcel)
{
    if( !parcel )
        return;
    assert(parcel->holders > 0u);
    if( --parcel->holders > 0u )
        return;
    if( parcel->lent.free )
        parcel->lent.free(parcel->lent.memory);
    ToriMem_HandoverFree((char*)parcel - TASK_PARCEL_HEADROOM, (size_t)TASK_PARCEL_HEADROOM + parcel->size);
}

void*
TaskParcel_ToBlock(
    struct TaskParcel* parcel,
    size_t* bytes)
{
    assert(parcel);
    assert(bytes);
    assert(parcel->holders == 1u);
    assert(!parcel->lent.free);
    *bytes = (size_t)TASK_PARCEL_HEADROOM + parcel->size;
    return (char*)parcel - TASK_PARCEL_HEADROOM;
}

struct TaskParcel*
TaskParcel_FromBlock(
    void* block,
    size_t bytes)
{
    struct TaskParcel* parcel;

    assert(block);
    parcel = (struct TaskParcel*)((char*)block + TASK_PARCEL_HEADROOM);
    assert(bytes == (size_t)TASK_PARCEL_HEADROOM + parcel->size);
    (void)bytes;
    parcel->holders = 1u;
    return parcel;
}
