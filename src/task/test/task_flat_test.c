/* A structure with pointers to pointers, there and back, in one block. */
#include "task/task_flat.h"

#include "task/test/task_test.h"
#include "mem/torirs_mem.h"

#include <string.h>

struct Row
{
    int count;
    short* values;
};

struct Table
{
    char name[5];
    int row_count;
    struct Row* rows;
    char** words;
    double* nothing;
};

static void
put_table(
    struct TaskFlat* flat,
    void* to,
    void const* from)
{
    struct Table* const table = to;
    struct Table const* const made = from;
    struct Row* const rows = TaskFlat_Put(flat, &table->rows, made->rows, (size_t)made->row_count * sizeof(*rows));
    char** const words = TaskFlat_Put(flat, &table->words, made->words, 2 * sizeof(*words));

    for( int i = 0; i < made->row_count; i++ )
        TaskFlat_Put(flat, &rows[i].values, made->rows[i].values, (size_t)made->rows[i].count * sizeof(short));
    for( int i = 0; i < 2; i++ )
        TaskFlat_Put(flat, &words[i], made->words[i], made->words[i] ? strlen(made->words[i]) + 1u : 0u);
    TaskFlat_Put(flat, &table->nothing, made->nothing, 8);
}

int
main(void)
{
    short a[3] = { 1, 2, 3 };
    short b[1] = { -4 };
    struct Row rows[3] = { { 3, a }, { 0, NULL }, { 1, b } };
    char* words[2] = { NULL, "word" };
    struct Table const made = { "abcd", 3, rows, words, NULL };
    struct TaskParcel* const parcel = TaskFlat_New(put_table, &made, sizeof(made));
    struct TaskParcel* const moved = TaskParcel_Copy(parcel);
    struct Table* first = TaskFlat_Open(moved, ToriMem_Alloc(ToriMem_Assets(), TaskFlat_Bytes(moved)));
    struct Table* const second = TaskFlat_Open(moved, ToriMem_Alloc(ToriMem_Assets(), TaskFlat_Bytes(moved)));

    TaskParcel_Free(parcel);
    TaskParcel_Free(moved);
    ToriMem_Free(ToriMem_Assets(), first);
    first = second;
    CHECK(strcmp(first->name, "abcd") == 0 && first->row_count == 3 && !first->nothing, "the root");
    CHECK(first->rows != rows && first->rows[0].values != a, "a copy");
    CHECK(first->rows[0].values[2] == 3 && !first->rows[1].values && first->rows[2].values[0] == -4, "what it points to");
    CHECK(!first->words[0] && strcmp(first->words[1], "word") == 0, "and what that points to");
    ToriMem_Free(ToriMem_Assets(), first);
    return test_end("task_flat");
}
