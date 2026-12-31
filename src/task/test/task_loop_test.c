/* Sealed tasks in one loop: asks in one message, order, urgency, cancel, and
 * what a task held is freed however it ends. */
#include "task/task_loop.h"

#include "task/test/task_test.h"

enum
{
    SUM,
    PARTS,
    FAILS,
    NEEDS,
    RECORDS,
    KEEPS,
    SIZES,
    KINDS,
};

struct SumState
{
    void* held;
};

/* Asks for keys 1..4 at once, then their sum; an absent one counts 1000. */
static enum ToriRS_TaskStep
sum_begin(struct TaskSealed* self)
{
    ((struct SumState*)self->state)->held = ToriMem_Alloc(ToriMem_Assets(), 64);
    for( uint64_t key = 1; key <= 4; key++ )
        TaskSealed_Ask(self, key);
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
sum_step(struct TaskSealed* self)
{
    uint32_t sum = number_of(self->in);

    for( int i = 0; i < self->answer_count; i++ )
        sum += self->answers[i].status == TASK_OK ? number_of(self->answers[i].parcel) : 1000u;
    self->emit = number(sum);
    return TORIRS_STEP_DONE;
}

static void
sum_free(void* state)
{
    ToriMem_Free(ToriMem_Assets(), ((struct SumState*)state)->held);
}

static enum ToriRS_TaskStep
parts_step(struct TaskSealed* self)
{
    int* const step = self->state;

    self->emit = number((uint32_t)*step);
    return ++*step == 3 ? TORIRS_STEP_DONE : TORIRS_STEP_MORE;
}

static enum ToriRS_TaskStep
fails_begin(struct TaskSealed* self)
{
    return TaskSealed_Fail(self);
}

/* Cannot go on without key 7. */
static enum ToriRS_TaskStep
needs_begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, 7);
    TaskSealed_Ask(self, 8);
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
needs_step(struct TaskSealed* self)
{
    return self->answers[0].status == TASK_OK ? TORIRS_STEP_DONE : TaskSealed_Fail(self);
}

static int g_library;

/* Its input's worth of records, in two rounds: what its library says of them,
 * and that they are the library's own. */
static enum ToriRS_TaskStep
records_step(struct TaskSealed* self)
{
    int* const round = self->state;

    if( *round > 0 )
        CHECK(
            self->library == &g_library && number_of(self->have) == 100u + (uint32_t)*round,
            "its records, and what is said of them");
    if( ++*round > 2 )
        return TORIRS_STEP_DONE;
    self->need = number(number_of(self->in) + (uint32_t)*round);
    return TORIRS_STEP_WAIT;
}

/* What is kept with key 9 is made by one of them, in three steps; it is what
 * each then gives, over ten times its input. */
static int g_making;
static int g_made;

static void
keeps_free(void* value)
{
    ToriMem_Free(ToriMem_Assets(), value);
}

static enum ToriRS_TaskStep
keeps_begin(struct TaskSealed* self)
{
    *(int*)self->state = 1;
    TaskSealed_Ask(self, 9);
    return TORIRS_STEP_WAIT;
}

static enum ToriRS_TaskStep
keeps_step(struct TaskSealed* self)
{
    int* const step = self->state;

    if( self->answers[0].kept->value )
    {
        self->emit =
            number(number_of(self->in) * 10u + *(uint32_t const*)self->answers[0].kept->value);
        return TORIRS_STEP_DONE;
    }
    if( self->answers[0].making )
        return TaskSealed_WaitForKept(self);
    if( *step == 1 )
    {
        g_making++;
        self->making = 1;
    }
    if( ++*step == 4 )
    {
        uint32_t* const value = ToriMem_Alloc(ToriMem_Assets(), sizeof(*value));

        *value = 7;
        g_made++;
        *self->answers[0].kept = (struct TaskKept){ value, sizeof(*value), keeps_free };
    }
    return TORIRS_STEP_MORE;
}

/* As much work as its input says, one a step. */
static enum ToriRS_TaskStep
sizes_step(struct TaskSealed* self)
{
    int* const done = self->state;

    self->left = number_of(self->in) - (uint32_t)++*done;
    return self->left > 0u ? TORIRS_STEP_MORE : TORIRS_STEP_DONE;
}

static struct TaskSealedKind const k_kinds[KINDS] = {
    [SUM] = { .name = "sum",
             .state_bytes = sizeof(struct SumState),
             .rounds_max = 1,
             .begin = sum_begin,
             .step = sum_step,
             .free = sum_free },
    [PARTS] = { .name = "parts", .state_bytes = sizeof(int), .begin = parts_step, .step = parts_step },
    [FAILS] = { .name = "fails", .begin = fails_begin },
    [NEEDS] = { .name = "needs", .rounds_max = 1, .begin = needs_begin, .step = needs_step },
    [RECORDS] = { .name = "records",
             .state_bytes = sizeof(int),
             .rounds_max = 2,
             .begin = records_step,
             .step = records_step },
    [KEEPS] = { .name = "keeps",
             .state_bytes = sizeof(int),
             .rounds_max = 1,
             .begin = keeps_begin,
             .step = keeps_step },
    [SIZES] = { .name = "sizes",
             .state_bytes = sizeof(int),
             .small_first = 1,
             .begin = sizes_step,
             .step = sizes_step },
};

static void
start(
    struct TaskLoop* loop,
    int id,
    int kind,
    uint32_t in)
{
    TaskLoop_Take(loop, (struct TaskMsg){ .type = TASK_MSG_RUN, .id = id, .kind = kind, .parcel = number(in) });
}

static void
control(
    struct TaskLoop* loop,
    int type,
    int id)
{
    TaskLoop_Take(loop, (struct TaskMsg){ .type = type, .id = id });
}

static void
answer(
    struct TaskLoop* loop,
    uint64_t key,
    int status)
{
    TaskLoop_Take(loop,
        (struct TaskMsg){ .type = TASK_MSG_ANSWER,
            .key = key,
            .status = status,
            .parcel = status == TASK_OK ? number((uint32_t)key * 10u) : NULL });
}

static struct TaskRun*
next(struct TaskLoop* loop)
{
    return TaskLoop_Next(loop, 0, 0);
}

/* A large one and small ones behind it: they do not wait for it, nor, however many
 * come, does it for them. */
static void
test_small_first(void)
{
    struct TaskLoop loop;
    struct TaskRun* run;
    int steps[4] = { 0 };
    int order[4] = { 0 };
    int ended = 0;

    TaskLoop_Init(&loop, k_kinds, KINDS, 0u);
    start(&loop, 1, SIZES, 20);
    start(&loop, 2, SIZES, 3);
    start(&loop, 3, SIZES, 5);
    for( int step = 0; (run = next(&loop)); step++ )
    {
        int const id = run->id;

        TaskLoop_Step(&loop, run);
        steps[id]++;
        if( !TaskLoop_Find(&loop, 0, id) )
            order[ended++] = id;
        TaskPort_Clear(&loop.out);
        if( ended == 2 && order[2] == 0 )
        {
            CHECK(steps[1] >= 6, "the large one had every other turn");
            order[2] = -1;
        }
    }
    CHECK(ended == 3 && order[0] == 2 && order[1] == 3, "the smallest ends first, the large one last");
    CHECK(steps[1] == 20 && steps[2] == 3 && steps[3] == 5, "each did its work once");
    TaskLoop_Clear(&loop);
}

/* One that waited goes on before a younger one, however long that has been ready. */
static void
test_oldest_first(void)
{
    struct TaskLoop loop;

    TaskLoop_Init(&loop, k_kinds, KINDS, 0u);
    start(&loop, 1, NEEDS, 1);
    start(&loop, 2, PARTS, 2);
    TaskLoop_Step(&loop, next(&loop));
    CHECK(next(&loop)->id == 2, "the older one waits");
    answer(&loop, 7, TASK_OK);
    answer(&loop, 8, TASK_OK);
    CHECK(next(&loop)->id == 1, "and is next when it is answered");
    TaskLoop_Clear(&loop);
}

/* Four tasks want what only one of them is to make; that one is let go half way,
 * and so is one that waits. */
static void
test_made_once(void)
{
    struct TaskLoop loop;
    struct TaskMsg msg;
    int given = 0;

    TaskLoop_Init(&loop, k_kinds, KINDS, 1024);
    for( int id = 1; id <= 4; id++ )
    {
        start(&loop, id, KEEPS, (uint32_t)id);
        TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, id));
    }
    answer(&loop, 9, TASK_OK);
    for( int id = 1; id <= 4; id++ )
        TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, id));
    CHECK(
        g_making == 1 && loop.ready[0].count == 1,
        "one makes it, and the others do not run");
    control(&loop, TASK_MSG_CANCEL, 3);
    control(&loop, TASK_MSG_CANCEL, next(&loop)->id);
    CHECK(loop.ready[0].count > 1, "it is let go: the others go on");
    while( next(&loop) )
        TaskLoop_Step(&loop, next(&loop));
    CHECK(g_making == 2 && g_made == 1, "one of them made it");
    while( TaskPort_Take(&loop.out, &msg) )
    {
        if( msg.type == TASK_MSG_PART )
        {
            given++;
            CHECK(number_of(msg.parcel) == (uint32_t)msg.id * 10u + 7u, "each gives its own of it");
        }
        TaskParcel_Free(msg.parcel);
    }
    CHECK(given == 2, "the two that were left");
    start(&loop, 5, KEEPS, 5);
    TaskLoop_Step(&loop, next(&loop));
    TaskLoop_Step(&loop, next(&loop));
    CHECK(
        TaskPort_Take(&loop.out, &msg) && msg.last && g_made == 1, "and it is there for the next");
    TaskParcel_Free(msg.parcel);
    TaskLoop_Clear(&loop);
}

int
main(void)
{
    test_small_first();
    test_oldest_first();
    struct TaskLoop loop;
    struct TaskMsg msg;

    TaskLoop_Init(&loop, k_kinds, KINDS, 0);
    start(&loop, 1, SUM, 1);
    start(&loop, 2, SUM, 2);
    TaskLoop_Step(&loop, next(&loop));
    TaskLoop_Step(&loop, next(&loop));
    CHECK(loop.asks_sent == 1 && loop.keys_asked == 4, "two tasks, the same four keys: one message of four");
    CHECK(!next(&loop), "both wait");
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_ASK && msg.arg == 4, "the ask");
    TaskParcel_Free(msg.parcel);
    control(&loop, TASK_MSG_CANCEL, 2);
    for( uint64_t key = 4; key >= 1; key-- )
        answer(&loop, key, key == 3 ? TASK_ABSENT : TASK_OK);
    CHECK(next(&loop) && next(&loop)->id == 1, "the one not cancelled is ready");
    TaskLoop_Step(&loop, next(&loop));
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.last && msg.status == TASK_OK, "done");
    CHECK(number_of(msg.parcel) == 1u + 10u + 20u + 1000u + 40u, "its input and the answers, the absent one named");
    TaskParcel_Free(msg.parcel);
    CHECK(!next(&loop) && loop.archive.entries.count == 0, "nothing left of either");

    start(&loop, 3, PARTS, 0);
    start(&loop, 4, PARTS, 0);
    start(&loop, 5, FAILS, 0);
    CHECK(next(&loop)->id == 3, "first come, first stepped");
    CHECK(TaskLoop_Next(&loop, 0, 1u << PARTS)->id == 5, "a kind can be passed over");
    control(&loop, TASK_MSG_URGENT, 4);
    CHECK(next(&loop)->id == 4 && TaskLoop_Next(&loop, 1, 0)->id == 4, "an urgent one first");
    for( int part = 0; part < 3; part++ )
    {
        TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 4));
        CHECK(TaskPort_Take(&loop.out, &msg) && msg.part == part && msg.last == (part == 2), "its parts, numbered");
        TaskParcel_Free(msg.parcel);
    }
    CHECK(!TaskLoop_Next(&loop, 1, 0), "no urgent one is left");
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 5));
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.last && msg.status == TASK_FAILED && !msg.parcel, "a failure is said");
    control(&loop, TASK_MSG_CANCEL, 99);

    /* What it waits for becomes urgent with it, and is said once more. */
    start(&loop, 7, NEEDS, 0);
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 7));
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.arg == 2 && !msg.urgent, "asked for");
    TaskParcel_Free(msg.parcel);
    answer(&loop, 8, TASK_OK);
    control(&loop, TASK_MSG_URGENT, 7);
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_ASK && msg.arg == 1 && msg.urgent &&
              *TASK_PARCEL_READ_ROOT(msg.parcel, uint64_t) == 7,
        "the one not here yet, urgently");
    TaskParcel_Free(msg.parcel);
    answer(&loop, 7, TASK_NOT_RESIDENT);
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 7));
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.last && msg.status == TASK_NOT_RESIDENT,
        "a task that lacks what is not here has not failed");

    /* Records of the loop's library: held from the first to the task's end. */
    loop.library = &g_library;
    start(&loop, 8, RECORDS, 50);
    for( uint32_t round = 1; round <= 2; round++ )
    {
        TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 8));
        CHECK(
            TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_NEED && msg.id == 8 &&
                number_of(msg.parcel) == 50u + round,
            "what it needs, to its library");
        TaskParcel_Free(msg.parcel);
        CHECK(!TaskPort_Take(&loop.out, &msg), "and nothing is let go between");
        CHECK(!TaskLoop_Next(&loop, 0, ~(1u << RECORDS)), "it waits");
        msg = (struct TaskMsg){ .type = TASK_MSG_HAVE,
                                .id = 8,
                                .run = TaskLoop_Find(&loop, 0, 8)->run };
        msg.parcel = number(100u + round);
        TaskLoop_Take(&loop, msg);
    }
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 8));
    CHECK(TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_PART && msg.last, "done");
    CHECK(
        TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_LET_GO && msg.id == 8,
        "then its records are let go");
    start(&loop, 9, RECORDS, 0);
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 9));
    CHECK(
        TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_NEED,
        "one that is let go before its answer");
    TaskParcel_Free(msg.parcel);
    control(&loop, TASK_MSG_CANCEL, 9);
    TaskLoop_Take(
        &loop,
        (struct TaskMsg){ .type = TASK_MSG_HAVE, .id = 9, .run = msg.run, .parcel = number(1) });
    CHECK(
        TaskPort_Take(&loop.out, &msg) && msg.type == TASK_MSG_LET_GO && msg.id == 9,
        "the answer is let go when it comes");

    /* One left in the middle, one waiting. */
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 3));
    start(&loop, 6, SUM, 0);
    TaskLoop_Step(&loop, TaskLoop_Find(&loop, 0, 6));
    TaskLoop_Clear(&loop);
    test_made_once();
    return test_end("task_loop");
}
