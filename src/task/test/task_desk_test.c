/* What an owner is told, whatever order things finish in. */
#include "task/task_desk.h"

#include "task/test/task_test.h"

#include <assert.h>

static void
part(
    struct TaskDesk* desk,
    int id,
    int number_in,
    int last)
{
    TaskDesk_Take(desk,
        (struct TaskMsg){ .type = TASK_MSG_PART, .id = id, .part = number_in, .last = last, .parcel = number((uint32_t)id) });
}

/* Take what the desk said and count the messages of `type`. */
static int
said(
    struct TaskDesk* desk,
    int type)
{
    struct TaskMsg msg;
    int count = 0;

    while( TaskPort_Take(&desk->out, &msg) )
    {
        count += msg.type == type;
        TaskParcel_Free(msg.parcel);
    }
    return count;
}

static void
await_one(
    struct TaskDesk* desk,
    uint64_t share,
    int urgent,
    struct TaskAwait* await)
{
    (void)TaskDesk_Await(desk, 0, share, number(0), urgent, await);
}

static void
test_shared(struct TaskDesk* desk)
{
    struct TaskAwait leaves = { 0 };
    struct TaskAwait stays = { 0 };
    struct TaskAwait twice = { 0 };
    struct TaskParcel* got;
    int id;

    await_one(desk, 5, 0, &leaves);
    await_one(desk, 5, 0, &stays);
    CHECK(said(desk, TASK_MSG_RUN) == 1, "shared work is one run");
    id = TaskDesk_Find(desk, 0, 5);
    CHECK(id != 0 && !TaskDesk_Find(desk, 1, 5), "found by kind and share");
    await_one(desk, 5, 1, &twice);
    await_one(desk, 5, 1, &twice);
    CHECK(said(desk, TASK_MSG_URGENT) == 1, "urgent is said once");
    TaskDesk_LetGo(desk, &leaves);
    CHECK(said(desk, TASK_MSG_CANCEL) == 0, "one waiter leaving does not stop the others");
    part(desk, id, 0, 1);
    CHECK(twice.waiting == 0 && stays.waiting == 0, "it is over for each");
    for( int n = 0; n < 2; n++ )
    {
        struct TaskAwait* const woken = TaskDesk_NextWoken(desk);

        CHECK(woken == &twice || woken == &stays, "each is told");
    }
    CHECK(!TaskDesk_NextWoken(desk), "once");
    for( int slot = 0; slot < 2; slot++ )
    {
        got = TaskAwait_TakePart(&twice, slot);
        CHECK(got && number_of(got) == (uint32_t)id, "its result");
        TaskParcel_Free(got);
    }
    CHECK(!TaskDesk_Find(desk, 0, 5), "no longer under way");
    TaskDesk_LetGo(desk, &twice);
    TaskDesk_LetGo(desk, &stays);
}

static void
test_awaits(struct TaskDesk* desk)
{
    struct TaskAwait await = { 0 };
    struct TaskParcel* got;
    int id;

    await_one(desk, 0, 0, &await);
    id = desk->next_id - 1;
    part(desk, id, 0, 0);
    CHECK(await.waiting == 1 && TaskDesk_NextWoken(desk) == &await, "each part wakes");
    got = TaskAwait_TakePart(&await, 0);
    CHECK(got && !TaskAwait_TakePart(&await, 0), "a part as it comes");
    TaskParcel_Free(got);
    part(desk, id, 1, 0);
    TaskDesk_LetGo(desk, &await);
    CHECK(said(desk, TASK_MSG_CANCEL) == 1 && TaskDesk_Idle(desk), "an awaiter that ends cancels what it waited for");
    CHECK(!TaskDesk_NextWoken(desk), "and is not woken again");
    part(desk, id, 2, 1);
    CHECK(TaskDesk_Idle(desk), "a late part is dropped");
}

/* As many as a world rebuild has, ended backwards: this test is quick or
 * something walks a list. */
static void
test_many(struct TaskDesk* desk)
{
    int const count = 20000;
    int const first = desk->next_id;
    struct TaskAwait* const awaits = ToriMem_Calloc(ToriMem_Assets(), (size_t)count, sizeof(*awaits));
    int wrong = 0;

    assert(awaits);
    for( int i = 0; i < count; i++ )
        await_one(desk, 0, 0, &awaits[i]);
    for( int i = count - 1; i >= 0; i-- )
        part(desk, first + i, 0, 1);
    for( int i = 0; i < count; i++ )
    {
        struct TaskParcel* const got = TaskAwait_TakePart(&awaits[i], 0);

        wrong += !got || number_of(got) != (uint32_t)(first + i);
        TaskParcel_Free(got);
        TaskDesk_LetGo(desk, &awaits[i]);
    }
    CHECK(wrong == 0 && TaskDesk_Idle(desk), "each has its own");
    ToriMem_Free(ToriMem_Assets(), awaits);
}

int
main(void)
{
    struct TaskDesk desk;

    TaskDesk_Init(&desk, 0);
    test_shared(&desk);
    test_awaits(&desk);
    test_many(&desk);
    TaskDesk_Clear(&desk);
    return test_end("task_desk");
}
