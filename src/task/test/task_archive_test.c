/* One fetch a key, kept while pinned, then within a budget of bytes. */
#include "task/task_archive.h"

#include "task/test/task_test.h"

static int g_kept_freed;

static void
free_kept(void* value)
{
    (void)value;
    g_kept_freed++;
}

int
main(void)
{
    struct TaskArchive archive;
    struct TaskArchiveEntry* a;
    struct TaskArchiveEntry* b;
    struct TaskArchiveEntry* entries[4];
    struct TaskArchiveWait first = { 0 };
    struct TaskArchiveWait second = { 0 };
    struct TaskArchiveWait* told;
    struct TaskParcel* const sample = number(0);
    size_t const one = sample->size;
    int fetch;

    TaskParcel_Free(sample);
    TaskArchive_Init(&archive, one * 2);
    a = TaskArchive_Pin(&archive, 1, &fetch);
    CHECK(fetch, "the first to want a key fetches it");
    b = TaskArchive_Pin(&archive, 1, &fetch);
    CHECK(!fetch && a == b, "the second does not");
    TaskArchive_Wait(a, &first);
    TaskArchive_Wait(a, &second);
    TaskArchive_WaitDrop(a, &first);
    told = TaskArchive_Land(&archive, 1, TASK_OK, number(10));
    CHECK(told == &second && !told->next, "who waits is told, who stopped is not");
    CHECK(a->here && number_of(a->parcel) == 10u, "here");
    CHECK(!TaskArchive_Land(&archive, 1, TASK_OK, number(11)) && number_of(a->parcel) == 10u, "answered once");
    CHECK(!TaskArchive_Land(&archive, 9, TASK_OK, number(9)), "nobody asked");
    TaskArchive_Unpin(&archive, a);
    TaskArchive_Unpin(&archive, a);
    (void)TaskArchive_Pin(&archive, 1, &fetch);
    CHECK(!fetch, "unpinned, it stays");
    TaskArchive_Unpin(&archive, a);

    /* Two more: the budget holds two, and 1 was used longest ago. */
    for( uint64_t key = 2; key <= 3; key++ )
    {
        a = TaskArchive_Pin(&archive, key, &fetch);
        (void)TaskArchive_Land(&archive, key, TASK_OK, number((uint32_t)key));
        TaskArchive_Unpin(&archive, a);
    }
    CHECK(archive.entries.count == 2 && archive.unpinned_bytes == one * 2, "within the budget");
    CHECK(!TaskIdMap_Get(&archive.entries, 1), "the longest unused went");

    a = TaskArchive_Pin(&archive, 5, &fetch);
    (void)TaskArchive_Land(&archive, 5, TASK_ABSENT, NULL);
    CHECK(a->status == TASK_ABSENT, "a failure is told to whoever asked");
    TaskArchive_Unpin(&archive, a);
    a = TaskArchive_Pin(&archive, 5, &fetch);
    CHECK(fetch, "and not remembered");
    TaskArchive_Unpin(&archive, a);
    (void)TaskArchive_Land(&archive, 5, TASK_OK, number(5));
    CHECK(archive.unpinned_bytes == one * 2, "an answer nobody waits for is kept as any other");
    a = TaskArchive_Pin(&archive, 5, &fetch);
    a->kept = (struct TaskKept){ &archive, one, free_kept };
    TaskArchive_Unpin(&archive, a);
    CHECK(archive.unpinned_bytes == one * 2 && archive.entries.count == 1, "what is kept with it counts");
    a = TaskArchive_Pin(&archive, 5, &fetch);
    CHECK(!fetch && a->kept.value == &archive && g_kept_freed == 0, "and is there for the next");
    TaskArchive_Unpin(&archive, a);
    TaskArchive_Clear(&archive);
    CHECK(g_kept_freed == 1, "freed with the bytes");

    TaskArchive_Init(&archive, one * 2);
    for( uint64_t key = 1; key <= 3; key++ )
        entries[key] = TaskArchive_Pin(&archive, key, &fetch);
    (void)TaskArchive_Land(&archive, 1, TASK_OK, number(1));
    (void)TaskArchive_Land(&archive, 2, TASK_OK, number(2));
    TaskArchive_Unpin(&archive, entries[1]);
    TaskArchive_Forget(&archive);
    CHECK(archive.entries.count == 1 && archive.unpinned_bytes == 0, "forgotten: only the one on its way is left");
    CHECK(number_of(entries[2]->parcel) == 2u, "a pinned one stays for who has it");
    a = TaskArchive_Pin(&archive, 2, &fetch);
    CHECK(fetch && a != entries[2], "and is fetched again for the next");
    TaskArchive_Unpin(&archive, a);
    TaskArchive_Unpin(&archive, entries[2]);
    TaskArchive_Unpin(&archive, entries[3]);
    TaskArchive_Clear(&archive);

    TaskArchive_Init(&archive, 0);
    a = TaskArchive_Pin(&archive, 1, &fetch);
    (void)TaskArchive_Land(&archive, 1, TASK_OK, number(1));
    TaskArchive_Unpin(&archive, a);
    CHECK(archive.entries.count == 0, "no budget: nothing stays");
    a = TaskArchive_Pin(&archive, TASK_KEY_SHELF | 1, &fetch);
    (void)TaskArchive_Land(&archive, TASK_KEY_SHELF | 1, TASK_OK, number(1));
    a->kept = (struct TaskKept){ &archive, 1u << 20, free_kept };
    TaskArchive_Unpin(&archive, a);
    TaskArchive_Forget(&archive);
    a = TaskArchive_Pin(&archive, TASK_KEY_SHELF | 1, &fetch);
    CHECK(
        !fetch && a->kept.value == &archive && g_kept_freed == 1,
        "but what came off a shelf, whatever its size");
    TaskArchive_ForgetKey(&archive, TASK_KEY_SHELF | 1);
    CHECK(
        archive.entries.count == 0 && g_kept_freed == 1, "taken down: a task that has it keeps it");
    TaskArchive_Unpin(&archive, a);
    CHECK(g_kept_freed == 2, "to its end");
    TaskArchive_ForgetKey(&archive, TASK_KEY_SHELF | 7);
    TaskArchive_Clear(&archive);
    return test_end("task_archive");
}
