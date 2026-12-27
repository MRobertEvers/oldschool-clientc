#include "coop/coop_parcel.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

_Static_assert(sizeof(struct CoopParcel) % 8 == 0, "the root is 8-aligned");
_Static_assert(COOP_PARCEL_HEADROOM % 16 == 0, "a parcel is as aligned as its block");

static uint32_t
round_up_8(uint32_t size)
{
    return (size + 7u) & ~7u;
}

CoopOffset
CoopLayout_Add(
    struct CoopLayout* layout,
    size_t bytes)
{
    CoopOffset at;

    assert(layout);
    assert(bytes < UINT32_MAX / 2u);
    if( layout->size == 0u )
        layout->size = (uint32_t)sizeof(struct CoopParcel);
    at = layout->size;
    assert(at < UINT32_MAX / 2u);
    layout->size = round_up_8(at + (uint32_t)bytes);
    return at;
}

struct CoopParcel*
CoopParcel_New(struct CoopLayout const* layout)
{
    struct CoopParcel* parcel;
    char* block;
    uint32_t size;

    assert(layout);
    size = layout->size ? layout->size : (uint32_t)sizeof(struct CoopParcel);
    block = ToriMem_HandoverAlloc((size_t)COOP_PARCEL_HEADROOM + size);
    assert(block);
    memset(block, 0, COOP_PARCEL_HEADROOM);
    parcel = (struct CoopParcel*)(block + COOP_PARCEL_HEADROOM);
    /* The last piece's rounding is nobody's to write. */
    memset((char*)parcel + size - 8u, 0, 8u);
    parcel->size = size;
    parcel->holders = 1u;
    parcel->lent = (struct CoopLent){ 0 };
    return parcel;
}

void
CoopParcel_Lend(
    struct CoopParcel* parcel,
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
CoopParcel_Write(
    struct CoopParcel* parcel,
    CoopOffset at,
    void const* from,
    size_t bytes)
{
    size_t const padded = round_up_8((uint32_t)bytes);

    assert(parcel);
    assert(parcel->holders == 1u);
    assert(at >= sizeof(struct CoopParcel));
    assert(at + padded <= parcel->size);
    if( bytes == 0u )
        return;
    assert(from);
    memcpy(COOP_PARCEL_AT(parcel, at, char), from, bytes);
    memset(COOP_PARCEL_AT(parcel, at + bytes, char), 0, padded - bytes);
}

struct CoopParcel*
CoopParcel_Copy(struct CoopParcel const* parcel)
{
    struct CoopLayout layout;
    struct CoopParcel* copy;

    assert(parcel);
    assert(!parcel->lent.free);
    layout.size = parcel->size;
    copy = CoopParcel_New(&layout);
    memcpy(copy + 1, parcel + 1, parcel->size - sizeof(*parcel));
    return copy;
}

struct CoopParcel*
CoopParcel_Hold(struct CoopParcel* parcel)
{
    assert(parcel);
    assert(parcel->holders > 0u);
    parcel->holders++;
    return parcel;
}

void
CoopParcel_Free(struct CoopParcel* parcel)
{
    if( !parcel )
        return;
    assert(parcel->holders > 0u);
    if( --parcel->holders > 0u )
        return;
    if( parcel->lent.free )
        parcel->lent.free(parcel->lent.memory);
    ToriMem_HandoverFree((char*)parcel - COOP_PARCEL_HEADROOM, (size_t)COOP_PARCEL_HEADROOM + parcel->size);
}

void*
CoopParcel_ToBlock(
    struct CoopParcel* parcel,
    size_t* bytes)
{
    assert(parcel);
    assert(bytes);
    assert(parcel->holders == 1u);
    assert(!parcel->lent.free);
    *bytes = (size_t)COOP_PARCEL_HEADROOM + parcel->size;
    return (char*)parcel - COOP_PARCEL_HEADROOM;
}

struct CoopParcel*
CoopParcel_FromBlock(
    void* block,
    size_t bytes)
{
    struct CoopParcel* parcel;

    assert(block);
    parcel = (struct CoopParcel*)((char*)block + COOP_PARCEL_HEADROOM);
    assert(bytes == (size_t)COOP_PARCEL_HEADROOM + parcel->size);
    (void)bytes;
    parcel->holders = 1u;
    return parcel;
}
