/* A parcel is laid out before it is made, copied and carried whole. */
#include "task/task_parcel.h"

#include "task/test/task_test.h"

#include <string.h>

int
main(void)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const head = CoopLayout_Add(&layout, 5);
    CoopOffset const text = CoopLayout_Add(&layout, 11);
    struct CoopParcel* parcel = CoopParcel_New(&layout);
    struct CoopParcel* copy;
    struct CoopParcel* carried;
    void* block;
    size_t bytes;

    CHECK(head == sizeof(struct CoopParcel), "the first piece is the root");
    CHECK(text % 8 == 0 && text >= head + 5, "pieces are 8-aligned and apart");
    memset(parcel + 1, 0xAA, parcel->size - sizeof(*parcel));
    CoopParcel_Write(parcel, head, "abcd", 5);
    CoopParcel_Write(parcel, text, "0123456789", 11);
    CHECK(COOP_PARCEL_AT(parcel, head, char)[7] == 0, "the room up to the next piece is zeroed");
    copy = CoopParcel_Copy(parcel);
    CHECK(memcmp(parcel + 1, copy + 1, parcel->size - sizeof(*parcel)) == 0, "a copy is the same bytes");
    CHECK(strcmp(COOP_PARCEL_READ_AT(copy, text, char), "0123456789") == 0, "offsets hold in the copy");

    CHECK(CoopParcel_Hold(parcel) == parcel && parcel->holders == 2u, "a second holder");
    CoopParcel_Free(parcel);
    CHECK(parcel->holders == 1u, "one holder left");
    block = CoopParcel_ToBlock(parcel, &bytes);
    CHECK(bytes == COOP_PARCEL_HEADROOM + parcel->size, "the block is the headroom and the parcel");
    memset(block, 0xEE, COOP_PARCEL_HEADROOM);
    /* Another address, as a block that crossed to another heap has. */
    carried = CoopParcel_Copy(parcel);
    memcpy(carried, (char*)block + COOP_PARCEL_HEADROOM, parcel->size);
    carried = CoopParcel_FromBlock((char*)carried - COOP_PARCEL_HEADROOM, bytes);
    CHECK(strcmp(COOP_PARCEL_READ_AT(carried, text, char), "0123456789") == 0, "whole after being carried");
    CoopParcel_Free(carried);
    CoopParcel_Free(parcel);
    CoopParcel_Free(copy);
    CoopParcel_Free(NULL);

    /* The sizes on either side of a page. */
    for( size_t size = (size_t)1 << 19; size <= (size_t)1 << 23; size *= 2 )
    {
        struct CoopLayout big = { 0 };

        CoopLayout_Add(&big, size);
        parcel = CoopParcel_New(&big);
        COOP_PARCEL_ROOT(parcel, char)[size - 1] = 1;
        CoopParcel_Free(parcel);
    }
    return test_end("coop_parcel");
}
