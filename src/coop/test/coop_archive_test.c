/* One fetch a key, kept while pinned, then within a budget of bytes. */
#include "coop/coop_archive.h"

#include "coop/test/coop_test.h"

int
main(void)
{
    struct CoopArchive archive;
    struct CoopArchiveEntry* a;
    struct CoopArchiveEntry* b;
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
    CoopArchive_Clear(&archive);

    CoopArchive_Init(&archive, 0);
    a = CoopArchive_Pin(&archive, 1, &fetch);
    (void)CoopArchive_Land(&archive, 1, COOP_OK, number(1));
    CoopArchive_Unpin(&archive, a);
    CHECK(archive.entries.count == 0, "no budget: nothing stays");
    CoopArchive_Clear(&archive);
    return test_end("coop_archive");
}
