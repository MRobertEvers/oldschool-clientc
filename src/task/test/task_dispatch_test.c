/* Where work goes, what a worker is given, and what happens when it dies. */
#include "task/task_dispatch.h"

#include "task/test/task_test.h"

enum
{
    SMALL,
    BIG,
    KEEPER,
    FEEDER,
    KINDS,
};

static struct TaskSealedKind const k_kinds[KINDS] = {
    [SMALL] = { .name = "small", .peak_bytes = 10 },
    [BIG] = { .name = "big", .peak_bytes = 100 },
    [KEEPER] = { .name = "keeper", .peak_bytes = 10, .loop_bytes = 100, .else_here = 1 },
    [FEEDER] = { .name = "feeder", .peak_bytes = 60, .feeds_tasks = 1 },
};

static void
run(
    struct TaskDispatch* dispatch,
    int id,
    int kind,
    int urgent)
{
    TaskDispatch_FromOwner(dispatch,
        (struct TaskMsg){ .type = TASK_MSG_RUN, .id = id, .kind = kind, .urgent = urgent, .parcel = number((uint32_t)id) });
}

static void
part(
    struct TaskDispatch* dispatch,
    int loop,
    int id,
    int run_number,
    int part_number,
    int last)
{
    TaskDispatch_FromLoop(dispatch, loop,
        (struct TaskMsg){ .type = TASK_MSG_PART,
            .id = id,
            .run = run_number,
            .part = part_number,
            .last = last,
            .parcel = number(0) });
}

/* Assign, then say what was sent: `*loop_of` by id for a RUN, and how many
 * other messages. */
static int
sent(
    struct TaskDispatch* dispatch,
    int* loop_of)
{
    struct TaskMsg msg;
    int others = 0;

    TaskDispatch_Assign(dispatch);
    while( TaskPort_Take(&dispatch->to_loop, &msg) )
    {
        if( msg.type == TASK_MSG_RUN )
        {
            CHECK(number_of(msg.parcel) == (uint32_t)msg.id, "its own input");
            loop_of[msg.id] = msg.loop;
        }
        else
            others++;
        TaskParcel_Free(msg.parcel);
    }
    return others;
}

static int
passed_on(struct TaskDispatch* dispatch)
{
    struct TaskMsg msg;
    int count = 0;

    while( TaskPort_Take(&dispatch->to_owner, &msg) )
    {
        count++;
        TaskParcel_Free(msg.parcel);
    }
    return count;
}

static void
test_where(void)
{
    struct TaskDispatch dispatch;
    int loop_of[16] = { 0 };

    for( int i = 0; i < 16; i++ )
        loop_of[i] = -1;
    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 115);
    run(&dispatch, 1, BIG, 0);
    run(&dispatch, 2, SMALL, 0);
    run(&dispatch, 3, SMALL, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == 0 && loop_of[2] == -1, "no worker: here, while there is room");
    CHECK(loop_of[3] == 0, "what is waited for is let in");
    part(&dispatch, 0, 1, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[2] == 0, "and the rest as room comes");

    TaskDispatch_SetRoom(&dispatch, 1, 105);
    TaskDispatch_SetRoom(&dispatch, 2, 50);
    run(&dispatch, 4, SMALL, 0);
    run(&dispatch, 5, SMALL, 0);
    run(&dispatch, 6, SMALL, 1);
    run(&dispatch, 7, BIG, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[4] == 1 && loop_of[5] == 2, "the least loaded worker");
    CHECK(loop_of[6] == 0, "what is waited for stays here");
    CHECK(loop_of[7] == -1, "a big one waits for a worker that could hold it");
    part(&dispatch, 1, 4, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[7] == 1, "and gets it");
    run(&dispatch, 8, BIG, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[8] == -1, "the next big one waits");
    TaskDispatch_SetRoom(&dispatch, 1, 60);
    part(&dispatch, 0, 2, 1, 0, 1);
    part(&dispatch, 0, 3, 1, 0, 1);
    part(&dispatch, 0, 6, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[8] == 0, "until no worker could ever hold it: here");
    TaskDispatch_Clear(&dispatch);
}

/* What waits for a feeder keeps its room until the feeder is done. */
static void
test_feeding(void)
{
    struct TaskDispatch dispatch;
    int loop_of[16] = { 0 };

    for( int i = 0; i < 16; i++ )
        loop_of[i] = -1;
    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 100);
    run(&dispatch, 1, BIG, 0);
    run(&dispatch, 2, SMALL, 0);
    run(&dispatch, 3, FEEDER, 0);
    run(&dispatch, 4, FEEDER, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == -1 && loop_of[2] == -1, "a feeder before the rest");
    CHECK(loop_of[3] == 0 && loop_of[4] == -1, "one, and no more than the room for its sort");
    part(&dispatch, 0, 3, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    part(&dispatch, 0, 4, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[4] == 0 && loop_of[1] == 0 && loop_of[2] == -1, "then the rest, as they fit");
    run(&dispatch, 5, FEEDER, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[5] == 0, "a full loop lets a feeder in");

    TaskDispatch_SetRoom(&dispatch, 1, 110);
    run(&dispatch, 6, BIG, 0);
    run(&dispatch, 7, FEEDER, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[7] == 1 && loop_of[6] == -1, "on a worker with room for it");
    part(&dispatch, 1, 7, 1, 0, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[6] == 1, "and a big one after it");
    part(&dispatch, 0, 5, 1, 0, 1);
    run(&dispatch, 8, FEEDER, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[8] == 0, "and here when the worker is full of what may wait for it");
    TaskDispatch_Clear(&dispatch);
}

static void
test_control(void)
{
    struct TaskDispatch dispatch;
    int loop_of[16] = { 0 };

    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 1000);
    TaskDispatch_SetRoom(&dispatch, 1, 1000);
    run(&dispatch, 1, SMALL, 0);
    run(&dispatch, 2, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    TaskDispatch_FromOwner(&dispatch, (struct TaskMsg){ .type = TASK_MSG_URGENT, .id = 1 });
    TaskDispatch_FromOwner(&dispatch, (struct TaskMsg){ .type = TASK_MSG_URGENT, .id = 1 });
    CHECK(sent(&dispatch, loop_of) == 1 && dispatch.urgent_sent == 1, "urgent is passed on once");
    TaskDispatch_FromOwner(&dispatch, (struct TaskMsg){ .type = TASK_MSG_CANCEL, .id = 1 });
    CHECK(sent(&dispatch, loop_of) == 1, "a cancel reaches the worker");
    part(&dispatch, 1, 1, 1, 0, 1);
    CHECK(passed_on(&dispatch) == 0, "its late result does not reach the owner");
    TaskDispatch_BringHere(&dispatch, 0, 2);
    CHECK(sent(&dispatch, loop_of) == 1 && loop_of[2] == 0, "brought here: stopped there, started here");
    part(&dispatch, 1, 2, 1, 0, 1);
    CHECK(passed_on(&dispatch) == 0, "the worker's own answer is an earlier run's");
    part(&dispatch, 0, 2, 2, 0, 1);
    CHECK(passed_on(&dispatch) == 1 && dispatch.jobs.count == 0, "this one's is it");
    TaskDispatch_Clear(&dispatch);
}

static void
test_loss(void)
{
    struct TaskDispatch dispatch;
    int loop_of[16] = { 0 };

    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 1000);
    TaskDispatch_SetRoom(&dispatch, 1, 1000);
    TaskDispatch_SetRoom(&dispatch, 2, 1000);
    run(&dispatch, 1, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == 1, "on a worker");
    part(&dispatch, 1, 1, 1, 0, 0);
    part(&dispatch, 1, 1, 1, 1, 0);
    CHECK(passed_on(&dispatch) == 2, "two parts came");
    TaskDispatch_Lost(&dispatch, 1);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == 0 && dispatch.run_again == 1, "its worker died: again, here");
    part(&dispatch, 0, 1, 2, 0, 0);
    part(&dispatch, 0, 1, 2, 1, 0);
    CHECK(passed_on(&dispatch) == 0, "the parts that came are not passed on twice");
    part(&dispatch, 0, 1, 2, 2, 1);
    CHECK(passed_on(&dispatch) == 1, "the last is");
    run(&dispatch, 2, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[2] == 2, "the dead one gets nothing more");
    TaskDispatch_Withdraw(&dispatch, 2);
    CHECK(sent(&dispatch, loop_of) == 1 && loop_of[2] == 0, "one taken away is told to stop");
    TaskDispatch_Clear(&dispatch);
}

/* A worker that has not got what a task needs: its last word is not passed on,
 * and the task runs here. Only a kind that may, and only once. */
static void
test_lacking(void)
{
    struct TaskDispatch dispatch;
    struct TaskMsg msg = { .type = TASK_MSG_PART,
        .run = 1,
        .part = 1,
        .last = 1,
        .status = TASK_NOT_RESIDENT };
    int loop_of[16] = { 0 };

    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 1000);
    TaskDispatch_SetRoom(&dispatch, 1, 1000);
    run(&dispatch, 1, KEEPER, 0);
    run(&dispatch, 2, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == 1 && loop_of[2] == 1, "both on the worker");
    part(&dispatch, 1, 1, 1, 0, 0);
    CHECK(passed_on(&dispatch) == 1, "a part of the first");
    msg.id = 1;
    TaskDispatch_FromLoop(&dispatch, 1, msg);
    CHECK(passed_on(&dispatch) == 0, "its owner is not told");
    CHECK(sent(&dispatch, loop_of) == 0 && loop_of[1] == 0, "it runs here, and the worker has nothing to stop");
    CHECK(dispatch.loops[1].job_count == 1, "nor any room taken by it");
    part(&dispatch, 0, 1, 2, 0, 0);
    CHECK(passed_on(&dispatch) == 0, "the part that came is not passed on twice");
    msg.run = 2;
    TaskDispatch_FromLoop(&dispatch, 0, msg);
    CHECK(passed_on(&dispatch) == 1 && dispatch.jobs.count == 1, "lacking here too, that is how it ended");
    msg.id = 2;
    msg.run = 1;
    msg.part = 0;
    TaskDispatch_FromLoop(&dispatch, 1, msg);
    CHECK(passed_on(&dispatch) == 1 && dispatch.jobs.count == 0, "a kind that reads nothing here has ended");
    TaskDispatch_Clear(&dispatch);
}

/* What is told where, by its kind, or what the loop has to keep. */
static void
test_kept_here(void)
{
    struct TaskDispatch dispatch;
    int loop_of[16] = { 0 };

    TaskDispatch_Init(&dispatch, k_kinds, KINDS, 1000);
    TaskDispatch_SetRoom(&dispatch, 1, 50);
    run(&dispatch, 1, KEEPER, 0);
    run(&dispatch, 2, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[1] == 0 && loop_of[2] == 1, "no room for what it keeps: here");
    TaskDispatch_SetRoom(&dispatch, 1, 100);
    run(&dispatch, 3, KEEPER, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[3] == 1, "room for it");
    dispatch.here_kinds = 1u << SMALL;
    run(&dispatch, 5, SMALL, 0);
    (void)sent(&dispatch, loop_of);
    CHECK(loop_of[5] == 0, "a kind that is kept here");
    TaskDispatch_Clear(&dispatch);
}

int
main(void)
{
    test_where();
    test_kept_here();
    test_feeding();
    test_control();
    test_loss();
    test_lacking();
    return test_end("task_dispatch");
}
