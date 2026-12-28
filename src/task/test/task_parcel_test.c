/* A parcel is laid out before it is made, copied and carried whole. */
#include "task/task_parcel.h"

#include "task/test/task_test.h"

#include <string.h>

int
main(void)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const head = TaskLayout_Add(&layout, 5);
    TaskOffset const text = TaskLayout_Add(&layout, 11);
    struct TaskParcel* parcel = TaskParcel_New(&layout);
    struct TaskParcel* copy;
    struct TaskParcel* carried;
    void* block;
    size_t bytes;

    CHECK(head == sizeof(struct TaskParcel), "the first piece is the root");
    CHECK(text % 8 == 0 && text >= head + 5, "pieces are 8-aligned and apart");
    memset(parcel + 1, 0xAA, parcel->size - sizeof(*parcel));
    TaskParcel_Write(parcel, head, "abcd", 5);
    TaskParcel_Write(parcel, text, "0123456789", 11);
    CHECK(TASK_PARCEL_AT(parcel, head, char)[7] == 0, "the room up to the next piece is zeroed");
    copy = TaskParcel_Copy(parcel);
    CHECK(memcmp(parcel + 1, copy + 1, parcel->size - sizeof(*parcel)) == 0, "a copy is the same bytes");
    CHECK(strcmp(TASK_PARCEL_READ_AT(copy, text, char), "0123456789") == 0, "offsets hold in the copy");

    CHECK(TaskParcel_Hold(parcel) == parcel && parcel->holders == 2u, "a second holder");
    TaskParcel_Free(parcel);
    CHECK(parcel->holders == 1u, "one holder left");
    block = TaskParcel_ToBlock(parcel, &bytes);
    CHECK(bytes == TASK_PARCEL_HEADROOM + parcel->size, "the block is the headroom and the parcel");
    memset(block, 0xEE, TASK_PARCEL_HEADROOM);
    /* Another address, as a block that crossed to another heap has. */
    carried = TaskParcel_Copy(parcel);
    memcpy(carried, (char*)block + TASK_PARCEL_HEADROOM, parcel->size);
    carried = TaskParcel_FromBlock((char*)carried - TASK_PARCEL_HEADROOM, bytes);
    CHECK(strcmp(TASK_PARCEL_READ_AT(carried, text, char), "0123456789") == 0, "whole after being carried");
    TaskParcel_Free(carried);
    TaskParcel_Free(parcel);
    TaskParcel_Free(copy);
    TaskParcel_Free(NULL);

    /* The sizes on either side of a page. */
    for( size_t size = (size_t)1 << 19; size <= (size_t)1 << 23; size *= 2 )
    {
        struct TaskLayout big = { 0 };

        TaskLayout_Add(&big, size);
        parcel = TaskParcel_New(&big);
        TASK_PARCEL_ROOT(parcel, char)[size - 1] = 1;
        TaskParcel_Free(parcel);
    }
    return test_end("task_parcel");
}
