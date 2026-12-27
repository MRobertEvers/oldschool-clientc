/* One fetch a key, answered to every loop that asked. */
#include "coop/coop_store.h"

#include "coop/test/coop_test.h"

static void
ask(
    struct CoopStore* store,
    int loop,
    uint64_t a,
    uint64_t b)
{
    uint64_t const keys[2] = { a, b };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(keys));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, keys, sizeof(keys));
    CoopStore_Ask(store, loop, (struct CoopMsg){ .type = COOP_MSG_ASK, .arg = 2, .parcel = parcel });
}

/* The loops answered, a bit each. */
static int
answered(struct CoopStore* store)
{
    struct CoopMsg msg;
    int loops = 0;

    while( CoopPort_Take(&store->to_loop, &msg) )
    {
        loops |= 1 << msg.loop;
        CoopParcel_Free(msg.parcel);
    }
    return loops;
}

int
main(void)
{
    struct CoopStore store;
    struct CoopMsg msg;
    int fetches = 0;

    CoopStore_Init(&store);
    ask(&store, 0, 1, 2);
    ask(&store, 1, 2, 3);
    ask(&store, 2, 2, 2);
    while( CoopPort_Take(&store.to_platform, &msg) )
        fetches++;
    CHECK(fetches == 3, "three keys, three fetches");
    CoopStore_Arrive(&store, 1, COOP_OK, number(1));
    CHECK(answered(&store) == 1, "to who asked");
    CoopStore_LoopLost(&store, 1);
    CoopStore_Arrive(&store, 2, COOP_OK, number(2));
    CHECK(answered(&store) == (1 | 4), "to every one that asked and lives");
    CoopStore_Arrive(&store, 3, COOP_ABSENT, NULL);
    CHECK(answered(&store) == 0 && store.asked.count == 0, "nobody is left for the third");
    ask(&store, 0, 1, 1);
    CHECK(store.to_platform.count == 1, "asked again, fetched again: the book keeps no bytes");
    CoopStore_Clear(&store);
    return test_end("coop_store");
}
