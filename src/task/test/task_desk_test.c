/* What an owner is told, whatever order things finish in. */
#include "task/task_desk.h"

#include "task/test/task_test.h"

#include <assert.h>

static void
part(
    struct CoopDesk* desk,
    int id,
    int number_in,
    int last)
{
    CoopDesk_Take(desk,
        (struct CoopMsg){ .type = COOP_MSG_PART, .id = id, .part = number_in, .last = last, .parcel = number((uint32_t)id) });
}

/* Take what the desk said and count the messages of `type`. */
static int
said(
    struct CoopDesk* desk,
    int type)
{
    struct CoopMsg msg;
    int count = 0;

    while( CoopPort_Take(&desk->out, &msg) )
    {
        count += msg.type == type;
        CoopParcel_Free(msg.parcel);
    }
    return count;
}

static void
await_one(
    struct CoopDesk* desk,
    uint64_t share,
    int urgent,
    struct CoopAwait* await)
{
    (void)CoopDesk_Await(desk, 0, share, number(0), urgent, await);
}

static void
test_shared(struct CoopDesk* desk)
{
    struct CoopAwait leaves = { 0 };
    struct CoopAwait stays = { 0 };
    struct CoopAwait twice = { 0 };
    struct CoopParcel* got;
    int id;

    await_one(desk, 5, 0, &leaves);
    await_one(desk, 5, 0, &stays);
    CHECK(said(desk, COOP_MSG_RUN) == 1, "shared work is one run");
    id = CoopDesk_Find(desk, 0, 5);
    CHECK(id != 0 && !CoopDesk_Find(desk, 1, 5), "found by kind and share");
    await_one(desk, 5, 1, &twice);
    await_one(desk, 5, 1, &twice);
    CHECK(said(desk, COOP_MSG_URGENT) == 1, "urgent is said once");
    CoopDesk_LetGo(desk, &leaves);
    CHECK(said(desk, COOP_MSG_CANCEL) == 0, "one waiter leaving does not stop the others");
    part(desk, id, 0, 1);
    CHECK(twice.waiting == 0 && stays.waiting == 0, "it is over for each");
    for( int n = 0; n < 2; n++ )
    {
        struct CoopAwait* const woken = CoopDesk_NextWoken(desk);

        CHECK(woken == &twice || woken == &stays, "each is told");
    }
    CHECK(!CoopDesk_NextWoken(desk), "once");
    for( int slot = 0; slot < 2; slot++ )
    {
        got = CoopAwait_TakePart(&twice, slot);
        CHECK(got && number_of(got) == (uint32_t)id, "its result");
        CoopParcel_Free(got);
    }
    CHECK(!CoopDesk_Find(desk, 0, 5), "no longer under way");
    CoopDesk_LetGo(desk, &twice);
    CoopDesk_LetGo(desk, &stays);
}

static void
test_awaits(struct CoopDesk* desk)
{
    struct CoopAwait await = { 0 };
    struct CoopParcel* got;
    int id;

    await_one(desk, 0, 0, &await);
    id = desk->next_id - 1;
    part(desk, id, 0, 0);
    CHECK(await.waiting == 1 && CoopDesk_NextWoken(desk) == &await, "each part wakes");
    got = CoopAwait_TakePart(&await, 0);
    CHECK(got && !CoopAwait_TakePart(&await, 0), "a part as it comes");
    CoopParcel_Free(got);
    part(desk, id, 1, 0);
    CoopDesk_LetGo(desk, &await);
    CHECK(said(desk, COOP_MSG_CANCEL) == 1 && CoopDesk_Idle(desk), "an awaiter that ends cancels what it waited for");
    CHECK(!CoopDesk_NextWoken(desk), "and is not woken again");
    part(desk, id, 2, 1);
    CHECK(CoopDesk_Idle(desk), "a late part is dropped");
}

/* As many as a world rebuild has, ended backwards: this test is quick or
 * something walks a list. */
static void
test_many(struct CoopDesk* desk)
{
    int const count = 20000;
    int const first = desk->next_id;
    struct CoopAwait* const awaits = ToriMem_Calloc(ToriMem_Assets(), (size_t)count, sizeof(*awaits));
    int wrong = 0;

    assert(awaits);
    for( int i = 0; i < count; i++ )
        await_one(desk, 0, 0, &awaits[i]);
    for( int i = count - 1; i >= 0; i-- )
        part(desk, first + i, 0, 1);
    for( int i = 0; i < count; i++ )
    {
        struct CoopParcel* const got = CoopAwait_TakePart(&awaits[i], 0);

        wrong += !got || number_of(got) != (uint32_t)(first + i);
        CoopParcel_Free(got);
        CoopDesk_LetGo(desk, &awaits[i]);
    }
    CHECK(wrong == 0 && CoopDesk_Idle(desk), "each has its own");
    ToriMem_Free(ToriMem_Assets(), awaits);
}

int
main(void)
{
    struct CoopDesk desk;

    CoopDesk_Init(&desk, 0);
    test_shared(&desk);
    test_awaits(&desk);
    test_many(&desk);
    CoopDesk_Clear(&desk);
    return test_end("coop_desk");
}
