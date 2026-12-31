#include "game/cs2_records.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* The first block a list takes. */
#define CS2_RECORDS_FIRST_CAP ((size_t)16 * 1024)

/* In front of every record; eight bytes, so that what follows is aligned. */
struct CS2RecordHeader
{
    uint64_t bytes; /* this header, the record and its padding */
};

static struct CS2RecordHeader*
cs2_records_header(
    struct RS_CS2Records const* records,
    size_t at)
{
    return (struct CS2RecordHeader*)(void*)(records->bytes + at);
}

static void
cs2_records_reserve(
    struct RS_CS2Records* records,
    size_t need)
{
    size_t cap = records->cap ? records->cap : CS2_RECORDS_FIRST_CAP;

    if( records->tail + need <= records->cap )
        return;
    while( cap < records->tail + need )
        cap *= 2;
    records->bytes = ToriMem_Realloc(ToriMem_Script(), records->bytes, cap);
    assert(records->bytes);
    records->cap = cap;
}

void*
RS_CS2Records_Push(
    struct RS_CS2Records* records,
    size_t size)
{
    size_t const need = (sizeof(struct CS2RecordHeader) + size + 7u) & ~(size_t)7u;
    struct CS2RecordHeader* header;

    assert(records);
    if( records->count == 0 )
        records->head = records->tail = 0;
    cs2_records_reserve(records, need);
    header = cs2_records_header(records, records->tail);
    memset(header, 0, need);
    header->bytes = need;
    records->tail += need;
    records->count++;
    return header + 1;
}

void*
RS_CS2Records_Head(struct RS_CS2Records const* records)
{
    assert(records);
    assert(records->count > 0);
    return cs2_records_header(records, records->head) + 1;
}

void
RS_CS2Records_Drop(struct RS_CS2Records* records)
{
    assert(records);
    assert(records->count > 0);
    records->head += (size_t)cs2_records_header(records, records->head)->bytes;
    records->count--;
}

void*
RS_CS2Records_Next(
    struct RS_CS2Records const* records,
    void const* record)
{
    struct CS2RecordHeader const* header;
    size_t at;

    assert(records);
    assert(record);
    header = (struct CS2RecordHeader const*)record - 1;
    at = (size_t)((uint8_t const*)header - records->bytes) + (size_t)header->bytes;
    return at < records->tail ? cs2_records_header(records, at) + 1 : NULL;
}

void*
RS_CS2Records_At(
    struct RS_CS2Records const* records,
    int index)
{
    void* record;

    assert(records);
    assert(index >= 0);
    assert(index < records->count);
    record = RS_CS2Records_Head(records);
    while( index-- > 0 )
        record = RS_CS2Records_Next(records, record);
    return record;
}

void
RS_CS2Records_Clear(struct RS_CS2Records* records)
{
    assert(records);
    records->head = records->tail = 0;
    records->count = 0;
}

void
RS_CS2Records_Free(struct RS_CS2Records* records)
{
    assert(records);
    ToriMem_Free(ToriMem_Script(), records->bytes);
    memset(records, 0, sizeof(*records));
}

struct RS_CS2Records
RS_CS2Records_Copy(struct RS_CS2Records const* records)
{
    struct RS_CS2Records copy = { 0 };

    assert(records);
    if( records->count == 0 )
        return copy;
    copy.cap = copy.tail = records->tail - records->head;
    copy.count = records->count;
    copy.bytes = ToriMem_Calloc(ToriMem_Script(), 1, copy.cap);
    assert(copy.bytes);
    memcpy(copy.bytes, records->bytes + records->head, copy.cap);
    return copy;
}

int
RS_CS2Records_Equal(
    struct RS_CS2Records const* a,
    struct RS_CS2Records const* b)
{
    size_t const bytes = a->tail - a->head;

    if( a->count != b->count )
        return 0;
    if( a->count == 0 )
        return 1;
    return bytes == b->tail - b->head && memcmp(a->bytes + a->head, b->bytes + b->head, bytes) == 0;
}
