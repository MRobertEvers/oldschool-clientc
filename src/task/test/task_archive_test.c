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
    struct CoopArchive archive;
    struct CoopArchiveEntry* a;
    struct CoopArchiveEntry* b;
    struct CoopArchiveEntry* entries[4];
    struct CoopArchiveWait first = { 0 };
    struct CoopArchiveWait second = { 0 };
    struct CoopArchiveWait* told;
    struct CoopParcel* const sample = number(0);
    size_t const one = sample->size;
    int fetch;

    CoopParcel_Free(sample);
    CoopArchive_Init(&archive, one * 2);
    a = CoopArchive_Pin(&archive, 1, &fetch);
    CHECK(fetch, "the first to want a key fetches it");
    b = CoopArchive_Pin(&archive, 1, &fetch);
    CHECK(!fetch && a == b, "the second does not");
    CoopArchive_Wait(a, &first);
    CoopArchive_Wait(a, &second);
    CoopArchive_WaitDrop(a, &first);
    told = CoopArchive_Land(&archive, 1, COOP_OK, number(10));
    CHECK(told == &second && !told->next, "who waits is told, who stopped is not");
    CHECK(a->here && number_of(a->parcel) == 10u, "here");
    CHECK(!CoopArchive_Land(&archive, 1, COOP_OK, number(11)) && number_of(a->parcel) == 10u, "answered once");
    CHECK(!CoopArchive_Land(&archive, 9, COOP_OK, number(9)), "nobody asked");
    CoopArchive_Unpin(&archive, a);
    CoopArchive_Unpin(&archive, a);
    (void)CoopArchive_Pin(&archive, 1, &fetch);
    CHECK(!fetch, "unpinned, it stays");
    CoopArchive_Unpin(&archive, a);

    /* Two more: the budget holds two, and 1 was used longest ago. */
    for( uint64_t key = 2; key <= 3; key++ )
    {
        a = CoopArchive_Pin(&archive, key, &fetch);
        (void)CoopArchive_Land(&archive, key, COOP_OK, number((uint32_t)key));
        CoopArchive_Unpin(&archive, a);
    }
    CHECK(archive.entries.count == 2 && archive.unpinned_bytes == one * 2, "within the budget");
    CHECK(!CoopIdMap_Get(&archive.entries, 1), "the longest unused went");

    a = CoopArchive_Pin(&archive, 5, &fetch);
    (void)CoopArchive_Land(&archive, 5, COOP_ABSENT, NULL);
    CHECK(a->status == COOP_ABSENT, "a failure is told to whoever asked");
    CoopArchive_Unpin(&archive, a);
    a = CoopArchive_Pin(&archive, 5, &fetch);
    CHECK(fetch, "and not remembered");
    CoopArchive_Unpin(&archive, a);
    (void)CoopArchive_Land(&archive, 5, COOP_OK, number(5));
    CHECK(archive.unpinned_bytes == one * 2, "an answer nobody waits for is kept as any other");
    a = CoopArchive_Pin(&archive, 5, &fetch);
    a->kept = (struct CoopKept){ &archive, one, free_kept };
    CoopArchive_Unpin(&archive, a);
    CHECK(archive.unpinned_bytes == one * 2 && archive.entries.count == 1, "what is kept with it counts");
    a = CoopArchive_Pin(&archive, 5, &fetch);
    CHECK(!fetch && a->kept.value == &archive && g_kept_freed == 0, "and is there for the next");
    CoopArchive_Unpin(&archive, a);
    CoopArchive_Clear(&archive);
    CHECK(g_kept_freed == 1, "freed with the bytes");

    CoopArchive_Init(&archive, one * 2);
    for( uint64_t key = 1; key <= 3; key++ )
        entries[key] = CoopArchive_Pin(&archive, key, &fetch);
    (void)CoopArchive_Land(&archive, 1, COOP_OK, number(1));
    (void)CoopArchive_Land(&archive, 2, COOP_OK, number(2));
    CoopArchive_Unpin(&archive, entries[1]);
    CoopArchive_Forget(&archive);
    CHECK(archive.entries.count == 1 && archive.unpinned_bytes == 0, "forgotten: only the one on its way is left");
    CHECK(number_of(entries[2]->parcel) == 2u, "a pinned one stays for who has it");
    a = CoopArchive_Pin(&archive, 2, &fetch);
    CHECK(fetch && a != entries[2], "and is fetched again for the next");
    CoopArchive_Unpin(&archive, a);
    CoopArchive_Unpin(&archive, entries[2]);
    CoopArchive_Unpin(&archive, entries[3]);
    CoopArchive_Clear(&archive);

    CoopArchive_Init(&archive, 0);
    a = CoopArchive_Pin(&archive, 1, &fetch);
    (void)CoopArchive_Land(&archive, 1, COOP_OK, number(1));
    CoopArchive_Unpin(&archive, a);
    CHECK(archive.entries.count == 0, "no budget: nothing stays");
    a = CoopArchive_Pin(&archive, COOP_KEY_SHELF | 1, &fetch);
    (void)CoopArchive_Land(&archive, COOP_KEY_SHELF | 1, COOP_OK, number(1));
    a->kept = (struct CoopKept){ &archive, 1u << 20, free_kept };
    CoopArchive_Unpin(&archive, a);
    CoopArchive_Forget(&archive);
    a = CoopArchive_Pin(&archive, COOP_KEY_SHELF | 1, &fetch);
    CHECK(
        !fetch && a->kept.value == &archive && g_kept_freed == 1,
        "but what came off a shelf, whatever its size");
    CoopArchive_ForgetKey(&archive, COOP_KEY_SHELF | 1);
    CHECK(
        archive.entries.count == 0 && g_kept_freed == 1, "taken down: a task that has it keeps it");
    CoopArchive_Unpin(&archive, a);
    CHECK(g_kept_freed == 2, "to its end");
    CoopArchive_ForgetKey(&archive, COOP_KEY_SHELF | 7);
    CoopArchive_Clear(&archive);
    return test_end("coop_archive");
}
