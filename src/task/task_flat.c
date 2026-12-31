#include "task/task_flat.h"

#include <assert.h>
#include <string.h>

/* The parcel's root: then the body, then where its pointers are. */
struct FlatHead
{
    uint32_t bytes;
    int32_t pointer_count;
    TaskOffset body;
    TaskOffset pointers;
};

static uint32_t
aligned(size_t bytes)
{
    assert(bytes < (size_t)1 << 31);
    return ((uint32_t)bytes + 15u) & ~15u;
}

void
TaskFlat_Point(
    struct TaskFlat* flat,
    void* place,
    void* target)
{
    uintptr_t offset;

    if( !flat->body )
    {
        flat->pointer_count++;
        return;
    }
    offset = (uintptr_t)((char*)target - flat->body);
    assert(offset < flat->bytes);
    memcpy(place, &offset, sizeof(offset));
    flat->pointers[flat->pointer_count++] = (TaskOffset)((char*)place - flat->body);
}

void*
TaskFlat_Room(
    struct TaskFlat* flat,
    void* place,
    size_t bytes)
{
    char* const room = flat->body ? flat->body + flat->bytes : NULL;

    /* A piece of nothing still has a place of its own. */
    flat->bytes += aligned(bytes > 0u ? bytes : 1u);
    if( room )
        memset(room + bytes, 0, aligned(bytes > 0u ? bytes : 1u) - bytes);
    if( place )
        TaskFlat_Point(flat, place, room);
    return room;
}

void*
TaskFlat_Put(
    struct TaskFlat* flat,
    void* place,
    void const* from,
    size_t bytes)
{
    void* room;

    assert(place);
    if( !from )
    {
        assert(!flat->body || !*(void**)place);
        return NULL;
    }
    room = TaskFlat_Room(flat, place, bytes);
    if( !room )
        return (void*)from;
    memcpy(room, from, bytes);
    return room;
}

struct TaskParcel*
TaskFlat_New(
    void (*put)(
        struct TaskFlat* flat,
        void* to,
        void const* from),
    void const* root,
    size_t bytes)
{
    struct TaskFlat flat = { .bytes = aligned(bytes) };
    struct TaskLayout layout = { 0 };
    struct FlatHead head = { 0 };
    struct TaskParcel* parcel;
    TaskOffset at;

    assert(put);
    assert(root);
    put(&flat, (void*)root, root);
    head.bytes = flat.bytes;
    head.pointer_count = flat.pointer_count;
    at = TaskLayout_Add(&layout, sizeof(head));
    head.body = TaskLayout_Add(&layout, head.bytes);
    head.pointers = TaskLayout_Add(&layout, (size_t)head.pointer_count * sizeof(TaskOffset));
    parcel = TaskParcel_New(&layout);
    TaskParcel_Write(parcel, at, &head, sizeof(head));
    flat = (struct TaskFlat){ .body = TASK_PARCEL_AT(parcel, head.body, char),
        .bytes = aligned(bytes),
        .pointers = TASK_PARCEL_AT(parcel, head.pointers, TaskOffset) };
    memcpy(flat.body, root, bytes);
    memset(flat.body + bytes, 0, aligned(bytes) - bytes);
    put(&flat, flat.body, root);
    assert(flat.bytes == head.bytes);
    assert(flat.pointer_count == head.pointer_count);
    return parcel;
}

size_t
TaskFlat_Bytes(struct TaskParcel const* parcel)
{
    assert(parcel);
    return TASK_PARCEL_READ_ROOT(parcel, struct FlatHead)->bytes;
}

void*
TaskFlat_Open(
    struct TaskParcel const* parcel,
    void* memory)
{
    struct FlatHead const* head;
    TaskOffset const* pointers;
    char* const block = memory;

    assert(parcel);
    assert(memory);
    head = TASK_PARCEL_READ_ROOT(parcel, struct FlatHead);
    pointers = TASK_PARCEL_READ_AT(parcel, head->pointers, TaskOffset);
    memcpy(block, TASK_PARCEL_READ_AT(parcel, head->body, char), head->bytes);
    for( int i = 0; i < head->pointer_count; i++ )
    {
        uintptr_t offset;
        char* at;

        memcpy(&offset, block + pointers[i], sizeof(offset));
        at = block + offset;
        memcpy(block + pointers[i], &at, sizeof(at));
    }
    return block;
}
