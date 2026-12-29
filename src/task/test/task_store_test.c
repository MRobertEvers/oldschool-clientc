/* One read a key, answered to every loop that asked, what is waited for first. */
#include "task/task_store.h"

#include "task/test/task_test.h"

static void
ask(
    struct TaskStore* store,
    int loop,
    int urgent,
    uint64_t a,
    uint64_t b)
{
    uint64_t const keys[2] = { a, b };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(keys));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, keys, sizeof(keys));
    TaskStore_Ask(store, loop, (struct TaskMsg){ .type = TASK_MSG_ASK, .arg = 2, .urgent = urgent, .parcel = parcel });
}

/* The loops answered, a bit each. */
static int
answered(struct TaskStore* store)
{
    struct TaskMsg msg;
    int loops = 0;

    while( TaskPort_Take(&store->to_loop, &msg) )
    {
        loops |= 1 << msg.loop;
        TaskParcel_Free(msg.parcel);
    }
    return loops;
}

/* The key read next, or 0. */
static int
next(
    struct TaskStore* store,
    int urgent)
{
    uint64_t key;

    return TaskStore_NextRead(store, urgent, &key) ? (int)key : 0;
}

int
main(void)
{
    struct TaskStore store;

    TaskStore_Init(&store);
    ask(&store, 0, 0, 1, 2);
    ask(&store, 1, 0, 2, 3);
    ask(&store, 2, 0, 2, 2);
    CHECK(TaskStore_Unread(&store, 0) == 3 && TaskStore_Unread(&store, 1) == 0, "three keys, three reads");
    CHECK(next(&store, 0) == 1 && next(&store, 0) == 2 && next(&store, 0) == 3 && next(&store, 0) == 0,
        "in the order asked");
    TaskStore_Arrive(&store, 1, TASK_OK, number(1));
    CHECK(answered(&store) == 1, "to who asked");
    TaskStore_LoopLost(&store, 1);
    TaskStore_Arrive(&store, 2, TASK_OK, number(2));
    CHECK(answered(&store) == (1 | 4), "to every one that asked and lives");
    TaskStore_Arrive(&store, 3, TASK_ABSENT, NULL);
    CHECK(answered(&store) == 0 && store.asked.count == 0, "nobody is left for the third");
    ask(&store, 0, 0, 1, 1);
    CHECK(next(&store, 0) == 1, "asked again, read again: the book keeps no bytes");
    ask(&store, 0, 0, 4, 5);
    ask(&store, 0, 0, 6, 7);
    ask(&store, 2, 1, 5, 1);
    CHECK(next(&store, 1) == 5 && next(&store, 1) == 0, "what is waited for is moved, unless it is being read");
    ask(&store, 2, 0, 5, 7);
    CHECK(TaskStore_Unread(&store, 0) == 3, "and nothing is asked for twice");
    CHECK(next(&store, 0) == 4 && next(&store, 0) == 6 && next(&store, 0) == 7, "the rest keep their order");
    CHECK(store.reads == 8, "each read counted once");

    TaskStore_Shelve(&store, TASK_KEY_SHELF | 1, number(11));
    ask(&store, 0, 0, TASK_KEY_SHELF | 1, 8);
    ask(&store, 1, 0, TASK_KEY_SHELF | 1, TASK_KEY_SHELF | 1);
    CHECK(answered(&store) == (1 | 2), "what is on the shelf is there at once, for every loop");
    CHECK(next(&store, 0) == 8 && next(&store, 0) == 0, "and is never read");
    TaskStore_Unshelve(&store, TASK_KEY_SHELF | 1);
    ask(&store, 0, 0, TASK_KEY_SHELF | 1, TASK_KEY_SHELF | 1);
    {
        struct TaskMsg msg;

        CHECK(
            TaskPort_Take(&store.to_loop, &msg) && msg.status == TASK_ABSENT && !msg.parcel,
            "taken down, it is absent");
    }
    CHECK(next(&store, 0) == 0, "and still not read");
    TaskStore_Clear(&store);
    return test_end("task_store");
}
