/*
 * A task can ask for the screen, and say what should be on it.
 *
 * The default is the opposite and stays the opposite: a cooperative yield is
 * not a frame boundary, and the runner settles as many of them as it likes
 * before publishing anything. That is what keeps one frame from being torn
 * into pieces by whatever incidental IO a task happens to do -- and it is also
 * why a long load used to finish entirely inside a single frame, with the
 * progress bar it was updating never drawn below 100.
 *
 * So the interruption is opt-in, and the request carries the picture: the task
 * knows which stage it is at, and the render step obeys rather than guessing.
 * These tests pin both halves -- that an ordinary yield still settles straight
 * through, and that a render yield stops the settle with its request intact.
 */
#include "task/asyncio.h"
#include "task/task_runner.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define TEST_ASSERT(cond, msg)                                                                     \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);                        \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* Three stages, each announcing itself before doing its (imaginary) work. */
static char const* const k_captions[] = { "Loading config", "Loading interfaces", "Preparing" };
static int const k_percents[] = { 10, 60, 90 };

struct StagedTask
{
    struct ToriRS_Task task;
    struct pt pt;
    int stage;
    /* How many stages actually ran, so a test can tell "stopped" from
     * "silently ran to the end". */
    int completed;
};

static enum ToriRS_TaskStep
StagedTask_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct StagedTask* self = (struct StagedTask*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    for( self->stage = 0; self->stage < 3; self->stage++ )
    {
        TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, k_percents[self->stage], k_captions[self->stage]);
        self->completed++;
    }
    PT_END(&self->pt);
}

/* The same shape without the opt-in: yields, but asks for nothing. */
struct QuietTask
{
    struct ToriRS_Task task;
    struct pt pt;
    int completed;
};

static enum ToriRS_TaskStep
QuietTask_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct QuietTask* self = (struct QuietTask*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    for( self->completed = 0; self->completed < 3; )
    {
        PT_YIELD(&self->pt);
        self->completed++;
    }
    PT_END(&self->pt);
}

static void
task_free_noop(struct ToriRS_Task* task)
{
    (void)task;
}

static struct ToriRS_TaskVTable k_staged_vtable = {
    .step = StagedTask_Step,
    .free = task_free_noop,
};

static struct ToriRS_TaskVTable k_quiet_vtable = {
    .step = QuietTask_Step,
    .free = task_free_noop,
};

/*
 * A task that asks for a frame waits for it, and its picture is named.
 *
 * Asserted on the queue rather than the runner so the contract is pinned where
 * it is implemented; queue_contract_test covers the runner's half.
 */
static void
test_a_frame_asked_for_is_waited_for(void)
{
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    static struct StagedTask staged;

    memset(&staged, 0, sizeof(staged));
    staged.task.vtable = &k_staged_vtable;
    snprintf(staged.task.name, sizeof(staged.task.name), "staged");
    ToriRS_TaskQueue_Add(queue, &staged.task);

    for( int i = 0; i < 3; i++ )
    {
        TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "a frame asked for is a wait");
        TEST_ASSERT(queue->head == &staged.task, "the task stays queued across the request");
        TEST_ASSERT(staged.task.parked != 0, "it is parked");
        TEST_ASSERT(staged.task.park.kind == TORIRS_TASK_WAIT_FRAME, "on the frame");
        TEST_ASSERT(pass->frame.percent == k_percents[i], "the request carries this stage's bar");
        TEST_ASSERT(strcmp(pass->frame.caption, k_captions[i]) == 0, "and this stage's words");
        TEST_ASSERT(pass->frame.intent == TORIRS_RENDER_BOOT_BAR, "and what to draw them on");
        TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "stepping the queue shows no frame");
        TEST_ASSERT(staged.completed == i, "the stage's work has not run yet");
        ToriRS_Trigger_Fire(&pass->frame.shown);
    }

    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_DONE, "then the task finishes");
    TEST_ASSERT(staged.completed == 3, "every stage ran");
    TEST_ASSERT(pass->frame.percent == k_percents[2], "what was asked for last stays on the screen");

    ToriRS_TaskQueue_Free(queue);
    ToriRS_Pass_Free(pass);
}

/*
 * A plain yield is still not a frame boundary.
 *
 * This is the half that must NOT change: without the opt-in the queue drains
 * straight through, whatever the task does in between.
 */
static void
test_a_plain_yield_still_settles_through(void)
{
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    static struct QuietTask quiet;
    enum ToriRS_TaskStep step;
    int passes = 0;

    memset(&quiet, 0, sizeof(quiet));
    quiet.task.vtable = &k_quiet_vtable;
    snprintf(quiet.task.name, sizeof(quiet.task.name), "quiet");
    ToriRS_TaskQueue_Add(queue, &quiet.task);

    do
    {
        step = ToriRS_TaskQueue_Run(queue, pass);
        passes++;
        TEST_ASSERT(step != TORIRS_STEP_WAIT, "a task that asks for nothing waits for nothing");
    } while( step == TORIRS_STEP_MORE && passes < 8 );

    TEST_ASSERT(quiet.completed == 3, "the quiet task ran every step");

    ToriRS_TaskQueue_Free(queue);
    ToriRS_Pass_Free(pass);
}

/*
 * A task freed while its frame is owed takes nothing with it: the next to ask
 * asks as the first did.
 */
static void
test_a_task_freed_while_a_frame_is_owed(void)
{
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    static struct StagedTask first;
    static struct StagedTask second;

    memset(&first, 0, sizeof(first));
    first.task.vtable = &k_staged_vtable;
    snprintf(first.task.name, sizeof(first.task.name), "first");
    ToriRS_TaskQueue_Add(queue, &first.task);
    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "it waits for its frame");
    ToriRS_TaskQueue_Free(queue);
    TEST_ASSERT(ToriRS_Trigger_Subscribers(&pass->frame.shown) == 0, "nobody waits for it any more");

    queue = ToriRS_TaskQueue_New();
    memset(&second, 0, sizeof(second));
    second.task.vtable = &k_staged_vtable;
    snprintf(second.task.name, sizeof(second.task.name), "second");
    ToriRS_TaskQueue_Add(queue, &second.task);
    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "the next asks as well");
    ToriRS_Trigger_Fire(&pass->frame.shown);
    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "goes on, and asks for its second");
    TEST_ASSERT(second.completed == 1, "having done its first stage");

    ToriRS_TaskQueue_Free(queue);
    ToriRS_Pass_Free(pass);
}

/* A child awaited by a parent, which asks for the screen from down there. */
struct ChildTask
{
    struct ToriRS_Task task;
    struct pt pt;
};

static enum ToriRS_TaskStep
ChildTask_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct ChildTask* self = (struct ChildTask*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_FRAME(self, TORIRS_RENDER_BOOT_BAR, 42, "from the child");
    PT_END(&self->pt);
}

static void
ChildTask_Free(struct ToriRS_Task* task)
{
    free(task);
}

static struct ToriRS_TaskVTable k_child_vtable = {
    .step = ChildTask_Step,
    .free = ChildTask_Free,
};

static struct ToriRS_Task*
make_child(void)
{
    struct ChildTask* child = calloc(1, sizeof(*child));
    assert(child);
    child->task.vtable = &k_child_vtable;
    snprintf(child->task.name, sizeof(child->task.name), "child");
    return &child->task;
}

struct ParentTask
{
    struct ToriRS_Task task;
    struct pt pt;
    int done;
};

static enum ToriRS_TaskStep
ParentTask_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct ParentTask* self = (struct ParentTask*)base;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, make_child());
    self->done = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_parent_vtable = {
    .step = ParentTask_Step,
    .free = task_free_noop,
};

/*
 * A request made by a child reaches the runner.
 *
 * Only the QUEUED task is ever looked at, and that is the parent -- so a
 * child's request has to be carried up as the await unwinds. Without this a
 * nested loader could ask for the screen as loudly as it liked and nothing
 * would ever read it, which is precisely the shape the boot's own loaders
 * have.
 */
static void
test_a_child_can_ask_for_the_screen(void)
{
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    static struct ParentTask parent;

    memset(&parent, 0, sizeof(parent));
    parent.task.vtable = &k_parent_vtable;
    snprintf(parent.task.name, sizeof(parent.task.name), "parent");
    ToriRS_TaskQueue_Add(queue, &parent.task);

    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_WAIT, "the child's request unwinds the queue");
    TEST_ASSERT(parent.task.parked != 0, "the task the runner can see waits");
    TEST_ASSERT(pass->frame.percent == 42, "for the child's frame");
    TEST_ASSERT(strcmp(pass->frame.caption, "from the child") == 0, "with the child's own words");
    TEST_ASSERT(parent.done == 0, "the parent has not run past the await");

    ToriRS_Trigger_Fire(&pass->frame.shown);
    TEST_ASSERT(ToriRS_TaskQueue_Run(queue, pass) == TORIRS_STEP_DONE, "then both finish");
    TEST_ASSERT(parent.done == 1, "the parent ran on");

    ToriRS_TaskQueue_Free(queue);
    ToriRS_Pass_Free(pass);
}

int
main(void)
{
    g_failures = 0;
    g_checks = 0;

    test_a_frame_asked_for_is_waited_for();
    test_a_plain_yield_still_settles_through();
    test_a_task_freed_while_a_frame_is_owed();
    test_a_child_can_ask_for_the_screen();

    if( g_failures )
    {
        fprintf(stderr, "%d failure(s) of %d check(s)\n", g_failures, g_checks);
        return 1;
    }
    printf("task_render_yield_test: ok (%d checks)\n", g_checks);
    return 0;
}
