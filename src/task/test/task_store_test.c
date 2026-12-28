/* One read a key, answered to every loop that asked, what is waited for first. */
#include "task/task_store.h"

#include "task/test/task_test.h"

static void
ask(
    struct CoopStore* store,
    int loop,
    int urgent,
    uint64_t a,
    uint64_t b)
{
    uint64_t const keys[2] = { a, b };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(keys));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, keys, sizeof(keys));
    CoopStore_Ask(store, loop, (struct CoopMsg){ .type = COOP_MSG_ASK, .arg = 2, .urgent = urgent, .parcel = parcel });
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

/* The key read next, or 0. */
static int
next(
    struct CoopStore* store,
    int urgent)
{
    uint64_t key;

    return CoopStore_NextRead(store, urgent, &key) ? (int)key : 0;
}

int
main(void)
{
    struct CoopStore store;

    CoopStore_Init(&store);
    ask(&store, 0, 0, 1, 2);
    ask(&store, 1, 0, 2, 3);
    ask(&store, 2, 0, 2, 2);
    CHECK(CoopStore_Unread(&store, 0) == 3 && CoopStore_Unread(&store, 1) == 0, "three keys, three reads");
    CHECK(next(&store, 0) == 1 && next(&store, 0) == 2 && next(&store, 0) == 3 && next(&store, 0) == 0,
        "in the order asked");
    CoopStore_Arrive(&store, 1, COOP_OK, number(1));
    CHECK(answered(&store) == 1, "to who asked");
    CoopStore_LoopLost(&store, 1);
    CoopStore_Arrive(&store, 2, COOP_OK, number(2));
    CHECK(answered(&store) == (1 | 4), "to every one that asked and lives");
    CoopStore_Arrive(&store, 3, COOP_ABSENT, NULL);
    CHECK(answered(&store) == 0 && store.asked.count == 0, "nobody is left for the third");
    ask(&store, 0, 0, 1, 1);
    CHECK(next(&store, 0) == 1, "asked again, read again: the book keeps no bytes");
    ask(&store, 0, 0, 4, 5);
    ask(&store, 0, 0, 6, 7);
    ask(&store, 2, 1, 5, 1);
    CHECK(next(&store, 1) == 5 && next(&store, 1) == 0, "what is waited for is moved, unless it is being read");
    ask(&store, 2, 0, 5, 7);
    CHECK(CoopStore_Unread(&store, 0) == 3, "and nothing is asked for twice");
    CHECK(next(&store, 0) == 4 && next(&store, 0) == 6 && next(&store, 0) == 7, "the rest keep their order");
    CHECK(store.reads == 8, "each read counted once");

    CoopStore_Shelve(&store, COOP_KEY_SHELF | 1, number(11));
    ask(&store, 0, 0, COOP_KEY_SHELF | 1, 8);
    ask(&store, 1, 0, COOP_KEY_SHELF | 1, COOP_KEY_SHELF | 1);
    CHECK(answered(&store) == (1 | 2), "what is on the shelf is there at once, for every loop");
    CHECK(next(&store, 0) == 8 && next(&store, 0) == 0, "and is never read");
    CoopStore_Unshelve(&store, COOP_KEY_SHELF | 1);
    ask(&store, 0, 0, COOP_KEY_SHELF | 1, COOP_KEY_SHELF | 1);
    {
        struct CoopMsg msg;

        CHECK(
            CoopPort_Take(&store.to_loop, &msg) && msg.status == COOP_ABSENT && !msg.parcel,
            "taken down, it is absent");
    }
    CHECK(next(&store, 0) == 0, "and still not read");
    CoopStore_Clear(&store);
    return test_end("coop_store");
}
