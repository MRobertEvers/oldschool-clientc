/* What an owner is told, whatever order things finish in. */
#include "coop/coop_desk.h"

#include "coop/test/coop_test.h"

#define SESSION 1
#define PANEL 2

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

/* The next landing's `what`, or 0. */
static int
land(struct CoopDesk* desk)
{
    struct CoopLanding landing;

    if( !CoopDesk_Land(desk, &landing) )
        return 0;
    CoopParcel_Free(landing.parcel);
    return landing.what;
}

static void
detach(
    struct CoopDesk* desk,
    uint64_t share,
    int scope,
    uint64_t target,
    int what)
{
    CoopDesk_Detach(desk, 0, share, number(0), scope, target, what, 0);
}

static void
test_landings(struct CoopDesk* desk)
{
    struct CoopLanding landing;

    detach(desk, 0, SESSION, 1, 10);
    detach(desk, 0, SESSION, 2, 11);
    CHECK(said(desk, COOP_MSG_RUN) == 2, "two starts, two messages");
    part(desk, 2, 0, 1);
    part(desk, 1, 0, 0);
    part(desk, 1, 1, 1);
    CHECK(land(desk) == 10 && land(desk) == 10 && land(desk) == 11, "in the order started, not finished");
    CHECK(!land(desk) && CoopDesk_Idle(desk), "and no more");

    detach(desk, 0, SESSION, 77, 1);
    part(desk, 3, 0, 0);
    detach(desk, 0, SESSION, 77, 2);
    CHECK(said(desk, COOP_MSG_CANCEL) == 1, "the same target: the older is cancelled");
    CHECK(!land(desk), "and what of it had come is dropped");
    part(desk, 3, 1, 1);
    part(desk, 4, 0, 1);
    detach(desk, 0, SESSION, 77, 3);
    CHECK(!land(desk), "even one that is finished and not landed");
    part(desk, 5, 0, 1);
    CHECK(land(desk) == 3, "the newest lands");

    detach(desk, 0, SESSION, 1, 1);
    detach(desk, 0, SESSION, 2, 2);
    part(desk, 6, 0, 1);
    part(desk, 7, 0, 1);
    CHECK(CoopDesk_LandExactly(desk, desk->next_order - 1, 0, &landing) && landing.what == 2, "a replay picks its landing");
    CoopParcel_Free(landing.parcel);
    CHECK(!CoopDesk_LandExactly(desk, desk->next_order - 1, 0, &landing), "once");
    CHECK(land(desk) == 1, "the other stays");
    (void)said(desk, 0);
}

static void
test_shared(struct CoopDesk* desk)
{
    struct CoopAwait await = { 0 };
    struct CoopParcel* got;
    int id;

    detach(desk, 5, PANEL, 1, 1);
    detach(desk, 5, SESSION, 2, 2);
    CHECK(said(desk, COOP_MSG_RUN) == 1, "shared work is one run");
    id = CoopDesk_Find(desk, 0, 5);
    CHECK(id != 0 && !CoopDesk_Find(desk, 1, 5), "found by kind and share");
    CoopDesk_Await(desk, 0, 5, number(0), SESSION, 1, &await);
    CoopDesk_Await(desk, 0, 5, number(0), SESSION, 1, &await);
    CHECK(said(desk, COOP_MSG_URGENT) == 1, "urgent is said once");
    CoopDesk_Close(desk, PANEL);
    CHECK(said(desk, COOP_MSG_CANCEL) == 0, "one waiter leaving does not stop the others");
    part(desk, id, 0, 1);
    CHECK(await.waiting == 0 && CoopDesk_NextWoken(desk) == &await && !CoopDesk_NextWoken(desk), "the awaiter is told, once");
    for( int slot = 0; slot < 2; slot++ )
    {
        got = CoopAwait_TakePart(&await, slot);
        CHECK(got && number_of(got) == (uint32_t)id, "its result");
        CoopParcel_Free(got);
    }
    CHECK(land(desk) == 2 && !land(desk), "and the detached one that stayed");
    CHECK(!CoopDesk_Find(desk, 0, 5), "no longer under way");
    CoopDesk_LetGo(desk, &await);
}

static void
test_awaits(struct CoopDesk* desk)
{
    struct CoopAwait await = { 0 };
    struct CoopParcel* got;
    int id;

    CoopDesk_Await(desk, 0, 0, number(0), PANEL, 0, &await);
    id = desk->next_id - 1;
    part(desk, id, 0, 0);
    CHECK(await.waiting == 1 && CoopDesk_NextWoken(desk) == &await, "each part wakes");
    got = CoopAwait_TakePart(&await, 0);
    CHECK(got && !CoopAwait_TakePart(&await, 0), "a part as it comes");
    CoopParcel_Free(got);
    CoopDesk_Close(desk, SESSION);
    CHECK(await.waiting == 0 && await.slots[0].status == COOP_CANCELLED, "an outer scope closing says CANCELLED");
    CHECK(said(desk, COOP_MSG_CANCEL) == 1, "and stops the work");
    part(desk, id, 1, 1);
    CHECK(!CoopAwait_TakePart(&await, 0), "a late part is dropped");
    CoopDesk_LetGo(desk, &await);
    CHECK(!CoopDesk_NextWoken(desk), "let go: not woken again");

    CoopDesk_Await(desk, 0, 0, number(0), SESSION, 0, &await);
    part(desk, desk->next_id - 1, 0, 0);
    CoopDesk_LetGo(desk, &await);
    CHECK(said(desk, COOP_MSG_CANCEL) == 1 && CoopDesk_Idle(desk), "an awaiter that ends cancels what it waited for");
}

/* As many as a world rebuild has, finished backwards: this test is quick or
 * something walks a list. */
static void
test_many(struct CoopDesk* desk)
{
    int const count = 20000;
    int const first = desk->next_id;
    int wrong = 0;

    for( int i = 0; i < count; i++ )
        detach(desk, 0, SESSION, 1000u + (uint64_t)i, i + 1);
    for( int i = count - 1; i >= 0; i-- )
        part(desk, first + i, 0, 1);
    for( int i = 0; i < count; i++ )
        wrong += land(desk) != i + 1;
    CHECK(wrong == 0 && CoopDesk_Idle(desk), "in order");
}

int
main(void)
{
    struct CoopDesk desk;

    CoopDesk_Init(&desk, 0);
    CoopDesk_SetParent(&desk, SESSION, COOP_SCOPE_ROOT);
    CoopDesk_SetParent(&desk, PANEL, SESSION);
    test_landings(&desk);
    test_shared(&desk);
    test_awaits(&desk);
    test_many(&desk);
    detach(&desk, 0, SESSION, 1, 1);
    part(&desk, desk.next_id - 1, 0, 0);
    CoopDesk_Clear(&desk);
    return test_end("coop_desk");
}
