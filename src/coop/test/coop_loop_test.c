/* Sealed tasks in one loop: asks in one message, order, urgency, cancel, and
 * what a task held is freed however it ends. */
#include "coop/coop_loop.h"

#include "coop/test/coop_test.h"

enum
{
    SUM,
    PARTS,
    FAILS,
    NEEDS,
    KINDS,
};

struct SumState
{
    int asked;
    void* held;
};

/* Asks for keys 1..4 at once, then their sum; an absent one counts 1000. */
static enum CoopStep
sum_step(struct CoopSealed* self)
{
    struct SumState* const state = self->state;
    uint32_t sum = number_of(self->in);

    if( !state->asked )
    {
        state->asked = 1;
        state->held = ToriMem_Alloc(ToriMem_Assets(), 64);
        for( uint64_t key = 1; key <= 4; key++ )
            CoopSealed_Ask(self, key);
        return COOP_STEP_WAIT;
    }
    for( int i = 0; i < self->answer_count; i++ )
        sum += self->answers[i].status == COOP_OK ? number_of(self->answers[i].parcel) : 1000u;
    self->emit = number(sum);
    return COOP_STEP_DONE;
}

static void
sum_drop(void* state)
{
    ToriMem_Free(ToriMem_Assets(), ((struct SumState*)state)->held);
}

static enum CoopStep
parts_step(struct CoopSealed* self)
{
    int* const step = self->state;

    self->emit = number((uint32_t)*step);
    return ++*step == 3 ? COOP_STEP_DONE : COOP_STEP_MORE;
}

static enum CoopStep
fails_step(struct CoopSealed* self)
{
    (void)self;
    return COOP_STEP_FAIL;
}

/* Cannot go on without key 7. */
static enum CoopStep
needs_step(struct CoopSealed* self)
{
    int* const asked = self->state;

    if( !*asked )
    {
        *asked = 1;
        CoopSealed_Ask(self, 7);
        CoopSealed_Ask(self, 8);
        return COOP_STEP_WAIT;
    }
    return self->answers[0].status == COOP_OK ? COOP_STEP_DONE : COOP_STEP_FAIL;
}

static struct CoopSealedKind const k_kinds[KINDS] = {
    [SUM] = { .name = "sum", .state_bytes = sizeof(struct SumState), .rounds_max = 1, .step = sum_step, .drop = sum_drop },
    [PARTS] = { .name = "parts", .state_bytes = sizeof(int), .step = parts_step },
    [FAILS] = { .name = "fails", .step = fails_step },
    [NEEDS] = { .name = "needs", .state_bytes = sizeof(int), .rounds_max = 1, .step = needs_step },
};

static void
start(
    struct CoopLoop* loop,
    int id,
    int kind,
    uint32_t in)
{
    CoopLoop_Take(loop, (struct CoopMsg){ .type = COOP_MSG_RUN, .id = id, .kind = kind, .parcel = number(in) });
}

static void
control(
    struct CoopLoop* loop,
    int type,
    int id)
{
    CoopLoop_Take(loop, (struct CoopMsg){ .type = type, .id = id });
}

static void
answer(
    struct CoopLoop* loop,
    uint64_t key,
    int status)
{
    CoopLoop_Take(loop,
        (struct CoopMsg){ .type = COOP_MSG_ANSWER,
            .key = key,
            .status = status,
            .parcel = status == COOP_OK ? number((uint32_t)key * 10u) : NULL });
}

static struct CoopRun*
next(struct CoopLoop* loop)
{
    return CoopLoop_Next(loop, 0, 0);
}

int
main(void)
{
    struct CoopLoop loop;
    struct CoopMsg msg;

    CoopLoop_Init(&loop, k_kinds, KINDS, 0);
    start(&loop, 1, SUM, 1);
    start(&loop, 2, SUM, 2);
    CoopLoop_Step(&loop, next(&loop));
    CoopLoop_Step(&loop, next(&loop));
    CHECK(loop.asks_sent == 1 && loop.keys_asked == 4, "two tasks, the same four keys: one message of four");
    CHECK(!next(&loop), "both wait");
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.type == COOP_MSG_ASK && msg.arg == 4, "the ask");
    CoopParcel_Free(msg.parcel);
    control(&loop, COOP_MSG_CANCEL, 2);
    for( uint64_t key = 4; key >= 1; key-- )
        answer(&loop, key, key == 3 ? COOP_ABSENT : COOP_OK);
    CHECK(next(&loop) && next(&loop)->id == 1, "the one not cancelled is ready");
    CoopLoop_Step(&loop, next(&loop));
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.last && msg.status == COOP_OK, "done");
    CHECK(number_of(msg.parcel) == 1u + 10u + 20u + 1000u + 40u, "its input and the answers, the absent one named");
    CoopParcel_Free(msg.parcel);
    CHECK(!next(&loop) && loop.archive.entries.count == 0, "nothing left of either");

    start(&loop, 3, PARTS, 0);
    start(&loop, 4, PARTS, 0);
    start(&loop, 5, FAILS, 0);
    CHECK(next(&loop)->id == 3, "first come, first stepped");
    CHECK(CoopLoop_Next(&loop, 0, 1u << PARTS)->id == 5, "a kind can be passed over");
    control(&loop, COOP_MSG_URGENT, 4);
    CHECK(next(&loop)->id == 4 && CoopLoop_Next(&loop, 1, 0)->id == 4, "an urgent one first");
    for( int part = 0; part < 3; part++ )
    {
        CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 4));
        CHECK(CoopPort_Take(&loop.out, &msg) && msg.part == part && msg.last == (part == 2), "its parts, numbered");
        CoopParcel_Free(msg.parcel);
    }
    CHECK(!CoopLoop_Next(&loop, 1, 0), "no urgent one is left");
    CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 5));
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.last && msg.status == COOP_FAILED && !msg.parcel, "a failure is said");
    control(&loop, COOP_MSG_CANCEL, 99);

    /* What it waits for becomes urgent with it, and is said once more. */
    start(&loop, 7, NEEDS, 0);
    CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 7));
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.arg == 2 && !msg.urgent, "asked for");
    CoopParcel_Free(msg.parcel);
    answer(&loop, 8, COOP_OK);
    control(&loop, COOP_MSG_URGENT, 7);
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.type == COOP_MSG_ASK && msg.arg == 1 && msg.urgent &&
              *COOP_PARCEL_READ_ROOT(msg.parcel, uint64_t) == 7,
        "the one not here yet, urgently");
    CoopParcel_Free(msg.parcel);
    answer(&loop, 7, COOP_NOT_RESIDENT);
    CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 7));
    CHECK(CoopPort_Take(&loop.out, &msg) && msg.last && msg.status == COOP_NOT_RESIDENT,
        "a task that lacks what is not here has not failed");

    /* One left in the middle, one waiting. */
    CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 3));
    start(&loop, 6, SUM, 0);
    CoopLoop_Step(&loop, CoopLoop_Find(&loop, 0, 6));
    CoopLoop_Clear(&loop);
    return test_end("coop_loop");
}
