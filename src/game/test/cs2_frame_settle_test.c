/*
 * CS2 frame-settle barrier regression.
 *
 * A CS2 task may change several widget fields around one or more cache yields.
 * Those changes are one visual transaction: the display list must never be
 * rebuilt from the intermediate tree.  Ready work is therefore drained to
 * completion without a per-frame step cap.  A genuine asynchronous wait is
 * the only reason to return to the frame loop, and that path retains both the
 * last published frame and the pending redraw request.
 *
 * This test is deliberately cache- and renderer-free.  Its tiny frame model
 * makes publication observable, while the real TaskRunner settle helper drives
 * fake protothread tasks through synchronous and externally-pending yields.
 */

#include "asyncio.h"
#include "task_runner.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_CHECK(cond)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                     \
            abort();                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    READY_YIELDS = 129,
};

/*
 * platform_x_io.h intentionally keeps this type opaque.  A test-local backend
 * models the seam exactly as the real ones honour it: Process answers an item
 * on the spot or parks it (item->pending = 1), and Pump lands a parked item
 * once the wire has answered -- without starting SDL, JS5, or a cache server.
 */
struct PlatformX_IO
{
    /** The wire: 1 while nothing answers. Flipped by the test. */
    int pending;
    /** The one item parked on the wire, or NULL. */
    struct ToriRS_IOItem* parked;
    int process_calls;
    int pump_calls;
};

void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    assert(px);
    px->pump_calls++;
    if( px->parked && !px->pending )
    {
        px->parked->error_code = 0;
        px->parked->pending = 0;
        px->parked = NULL;
    }
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IODoor* door)
{
    assert(px);
    assert(door);
    px->process_calls++;
    for( int i = 0; i < door->active_count; i++ )
    {
        struct ToriRS_IOItem* item = door->active[i];
        if( px->pending )
        {
            assert(px->parked == NULL);
            item->pending = 1;
            px->parked = item;
        }
        else
            item->error_code = 0;
    }
    return 0;
}

struct WidgetState
{
    int equipment_visible;
    int familiar_visible;
    int mutation_count;
    int completed;
};

struct PublishedFrame
{
    int equipment_visible;
    int familiar_visible;
    int commit_count;
    int need_redraw;
};

struct MutateTask
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct WidgetState* widgets;
    struct PlatformX_IO* px;
    int ready_yields;
    int wait_external;
};

static enum ToriRS_TaskStep
MutateTask_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct MutateTask* self = (struct MutateTask*)base;

    PT_BEGIN(&self->pt);

    /* Intermediate summoning-sidebar state: the equipment elements are gone,
     * but the replacement familiar elements do not exist yet. */
    self->widgets->equipment_visible = 0;
    self->widgets->mutation_count++;

    if( self->wait_external )
    {
        /* A real read, which the wire will not answer until the test says. */
        self->px->pending = 1;
        ToriRS_IO_QueueConfigFile(io->door, &self->ask, "sidebar.if");
        PT_TASK_AWAIT_READ(&self->ask);
        ToriRS_IO_ClearItem(&self->ask.item);
    }
    else
    {
        while( self->ready_yields < READY_YIELDS )
        {
            self->ready_yields++;
            /* Nothing was asked for: it gives way and can go on at once
             * (TORIRS_STEP_MORE), which is what a ready yield is. */
            PT_YIELD(&self->pt);
        }
    }

    /* Final state: only now is the alternate sidebar complete. */
    self->widgets->familiar_visible = 1;
    self->widgets->mutation_count++;
    self->widgets->completed = 1;

    PT_END(&self->pt);
}


/* A test fixture's task shell is calloc'd here, so it frees itself with libc:
 * task_free requires every task to free itself. */
static void
test_task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

static void
mutate_task_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct MutateTask*)task)->ask, task->completed);
    free(task);
}

static struct ToriRS_TaskVTable k_mutate_vtable = {
    .step = MutateTask_Step,
    .free = mutate_task_free,
};

static struct ToriRS_Task*
new_mutate_task(
    struct WidgetState* widgets,
    struct PlatformX_IO* px,
    int wait_external)
{
    struct MutateTask* task = calloc(1, sizeof(*task));
    assert(task);
    task->task.vtable = &k_mutate_vtable;
    strcpy(task->task.name, "cs2-frame-settle");
    task->widgets = widgets;
    task->px = px;
    task->wait_external = wait_external;
    PT_INIT(&task->pt);
    return &task->task;
}

/* App_RunOnce's publication contract reduced to the part under test.  A
 * pending CS2 transaction returns no redraw, leaving the retained frame and
 * redraw latch exactly as they were. */
static int
settle_and_commit(
    struct TaskRunner* runner,
    struct WidgetState const* widgets,
    struct PublishedFrame* frame)
{
    if( TaskRunner_SettleFrame(runner) != TASK_RUNNER_IDLE )
        return 0;
    if( !frame->need_redraw )
        return 0;

    frame->equipment_visible = widgets->equipment_visible;
    frame->familiar_visible = widgets->familiar_visible;
    frame->commit_count++;
    frame->need_redraw = 0;
    return 1;
}

static void
fixture_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    struct WidgetState* widgets,
    struct PublishedFrame* frame)
{
    memset(px, 0, sizeof(*px));
    memset(widgets, 0, sizeof(*widgets));
    memset(frame, 0, sizeof(*frame));
    /* The runner is a stack local in every test, and its telemetry table's
     * count is read on the first step. */
    memset(runner, 0, sizeof(*runner));

    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = px;

    widgets->equipment_visible = 1;
    frame->equipment_visible = 1;
    frame->commit_count = 1; /* The stable frame already on screen. */
    frame->need_redraw = 1;
}

static void
fixture_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_IOBatch_Free(runner->io);
}

static void
test_ready_work_drains_without_cap(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px;
    struct WidgetState widgets;
    struct PublishedFrame frame;

    fixture_init(&runner, &px, &widgets, &frame);
    TaskRunner_Post(&runner, new_mutate_task(&widgets, &px, 0));

    /* One initiating frame must cross every ready yield, including the old
     * 64-step boundary, and may publish only the completed tree. A task that
     * yields N times is stepped N + 1 times: the last pass is the one that
     * runs it to its end. */
    TEST_CHECK(settle_and_commit(&runner, &widgets, &frame) == 1);
    assert(px.process_calls == READY_YIELDS + 1);
    assert(runner.queue->head == NULL);
    assert(widgets.completed == 1);
    assert(widgets.mutation_count == 2);
    assert(frame.commit_count == 2);
    assert(frame.equipment_visible == 0);
    assert(frame.familiar_visible == 1);
    assert(frame.need_redraw == 0);

    fixture_free(&runner);
    printf("ok - >64 ready CS2 yields settle before one final frame commit\n");
}

static void
test_external_wait_retains_last_frame(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px;
    struct WidgetState widgets;
    struct PublishedFrame frame;
    struct ToriRS_Task* task;

    fixture_init(&runner, &px, &widgets, &frame);
    task = new_mutate_task(&widgets, &px, 1);
    TaskRunner_Post(&runner, task);

    /* The task has already hidden Equipment when the external wait begins.
     * That partial state must not replace the stable published frame -- and
     * the settle ends after TWO passes, the same shape as the cross-queue
     * wait below: the pass that ran the task and sent its read, then one that
     * lands what the wire answered (Pump) and finds the read still out. A
     * settle steps while a pass PROGRESSED (TaskRunner_SettleFrame), and the
     * pass that ran the task did; only the next can see it waiting. On the
     * desktop that second Pump is what lands a read answered in Process, so
     * the task goes on in the same frame. */
    TEST_CHECK(settle_and_commit(&runner, &widgets, &frame) == 0);
    assert(px.pending == 1);
    assert(px.parked == &((struct MutateTask*)task)->ask.item);
    assert(((struct MutateTask*)task)->ask.item.pending == 1);
    assert(px.process_calls == 2);
    assert(runner.queue->head == task);
    assert(widgets.equipment_visible == 0);
    assert(widgets.familiar_visible == 0);
    assert(widgets.completed == 0);
    assert(frame.commit_count == 1);
    assert(frame.equipment_visible == 1);
    assert(frame.familiar_visible == 0);
    assert(frame.need_redraw == 1);

    /* Delivery resumes the same transaction.  Its first settled frame is the
     * final familiar view, published once; no mixed state was committed. */
    px.pending = 0;
    TEST_CHECK(settle_and_commit(&runner, &widgets, &frame) == 1);
    assert(px.parked == NULL);
    assert(px.process_calls == 3);
    assert(runner.queue->head == NULL);
    assert(widgets.completed == 1);
    assert(widgets.mutation_count == 2);
    assert(frame.commit_count == 2);
    assert(frame.equipment_visible == 0);
    assert(frame.familiar_visible == 1);
    assert(frame.need_redraw == 0);

    fixture_free(&runner);
    printf("ok - external wait retains the prior frame until final CS2 state\n");
}

/*
 * Cross-queue wait: the layout-switch deadlock.
 *
 * IF_OPENTOP starts a tree rebuild on app->frame_runner and flips the app into
 * APP_STATE_BOOTING; the IF_OPENSUB mounts that follow it in the same packet
 * burst land on app->packet_runner and must wait for that rebuild. Only the
 * frame loop steps app->frame_runner, so the exec settle has to END rather than keep
 * stepping — a ready-yield loop here is a busy-wait no amount of stepping can
 * break, and it froze the client on every Display-panel layout change.
 *
 * The mount PARKS on a trigger the rebuild primed (task_trigger.h) and is not
 * stepped again until it fires, and process_calls is what proves the settle
 * stopped: before the fix this test would not fail, it would hang.
 */
struct BootState
{
    int booting;
    int mounted;
    /* Primed by `rebuild` while booting; fired when it ends. */
    struct ToriRS_Trigger built;
    struct ToriRS_TriggerOwner rebuild;
    /* Runs of the waiting task. */
    int runs;
};

/* The rebuild on the other queue begins (BOOTING) and ends (fired). */
static void
boot_begin(struct BootState* boot)
{
    boot->booting = 1;
    if( boot->rebuild.kind == TORIRS_OWNER_NONE )
        ToriRS_TriggerOwner_Init(&boot->rebuild, TORIRS_OWNER_EXTERNAL, "the other queue's rebuild");
    ToriRS_Trigger_Init(&boot->built, "the tree is built");
    ToriRS_Trigger_Prime(&boot->built, &boot->rebuild);
}

static void
boot_end(struct BootState* boot)
{
    boot->booting = 0;
    ToriRS_Trigger_Fire(&boot->built);
}

struct AwaitStateTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct BootState* boot;
};

static enum ToriRS_TaskStep
AwaitStateTask_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct AwaitStateTask* self = (struct AwaitStateTask*)base;
    (void)io;

    self->boot->runs++;
    PT_BEGIN(&self->pt);
    while( self->boot->booting )
        TASK_AWAIT_TRIGGER(base, &self->pt, TORIRS_TASK_WAIT_TRIGGER, &self->boot->built);
    self->boot->mounted = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_await_state_vtable = {
    .step = AwaitStateTask_Step,
    .free = test_task_free_libc,
};

static void
test_cross_queue_wait_ends_the_settle(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px;
    struct WidgetState widgets;
    struct PublishedFrame frame;
    struct BootState boot;
    struct AwaitStateTask* task;

    memset(&boot, 0, sizeof(boot));
    boot_begin(&boot);
    fixture_init(&runner, &px, &widgets, &frame);

    task = calloc(1, sizeof(*task));
    assert(task);
    task->task.vtable = &k_await_state_vtable;
    strcpy(task->task.name, "await-state");
    task->boot = &boot;
    PT_INIT(&task->pt);
    TaskRunner_Post(&runner, &task->task);

    /* Parked: the pass that ran it, then one that finds it parked and runs
     * nothing. No read is outstanding; the settle ends rather than going
     * straight back into the same task. */
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_WAITING);
    assert(px.pending == 0);
    /* Two passes, one run. This is the anti-spin assertion. */
    assert(px.process_calls == 2);
    assert(boot.runs == 1);
    assert(runner.queue->head == &task->task);
    assert(runner.queue->head->parked);
    assert(boot.mounted == 0);

    /* A parked task is not re-tested at all: a settle while the rebuild is
     * under way costs one pass that runs nothing. */
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_WAITING);
    assert(px.process_calls == 3);
    assert(boot.runs == 1);
    assert(boot.mounted == 0);

    /* The other queue got its turn back and finished the rebuild. */
    boot_end(&boot);
    assert(!runner.queue->head->parked);
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_IDLE);
    assert(runner.queue->head == NULL);
    assert(boot.mounted == 1);

    fixture_free(&runner);
    printf("ok - cross-queue wait ends the settle instead of spinning\n");
}

/*
 * The same wait, one level down.
 *
 * The runner only ever looks at the QUEUED task, so a child that blocks has to
 * say so through its parent (TASK_AWAITEX). While it did not, the parent read
 * as an ordinary io yield, the settle loop resumed it immediately, and the
 * child's wait spun to the end of its budget inside ONE frame -- before the
 * queue that owns the reads it is waiting for had a turn.
 *
 * That is not a hypothetical: every asset wait in the client is one level
 * down. Task_NpcMultiLoad is awaited by the NPC_INFO packet task on the serial
 * exec queue, as the world load once was by the REBUILD_NORMAL one, and they
 * queue their reads onto the FRAME queue. A cold region rebuild reported
 * every map square "unavailable (missing archive)" and every npc in it
 * "models failed to load" out of a cache that held all of them.
 *
 * The budget is what makes the regression visible rather than a hang, and it
 * is the real shape: these waits give up rather than strand the npc forever.
 */
enum
{
    CHILD_WAIT_BUDGET = 64,
};

struct ChildWaitState
{
    int booting;
    int mounted;
    struct BootState trigger;
    /* Passes of the budget the child has spent. One per frame is the whole
     * contract; the budget in one go is the bug. */
    int passes;
    int gave_up;
    /* On the shared state, not on the parent: the runner frees a task the
     * moment it ends, so the parent is gone by the time this is read. */
    int parent_done;
};

struct AwaitStateChildTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ChildWaitState* st;
    int i;
};

static enum ToriRS_TaskStep
AwaitStateChildTask_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct AwaitStateChildTask* self = (struct AwaitStateChildTask*)base;
    (void)io;

    PT_BEGIN(&self->pt);
    for( self->i = 0; self->i < CHILD_WAIT_BUDGET && self->st->booting; self->i++ )
    {
        self->st->passes++;
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, &self->st->trigger.built);
    }
    if( self->st->booting )
        self->st->gave_up = 1;
    else
        self->st->mounted = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_await_state_child_vtable = {
    .step = AwaitStateChildTask_Step,
    .free = test_task_free_libc,
};

static struct ToriRS_Task*
make_await_state_child(struct ChildWaitState* st)
{
    struct AwaitStateChildTask* child = calloc(1, sizeof(*child));
    assert(child);
    child->task.vtable = &k_await_state_child_vtable;
    strcpy(child->task.name, "await-state-child");
    child->st = st;
    PT_INIT(&child->pt);
    return &child->task;
}

struct AwaitStateParentTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ChildWaitState* st;
};

static enum ToriRS_TaskStep
AwaitStateParentTask_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct AwaitStateParentTask* self = (struct AwaitStateParentTask*)base;

    PT_BEGIN(&self->pt);
    PT_TASK_AWAITSELF(make_await_state_child(self->st));
    self->st->parent_done = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_await_state_parent_vtable = {
    .step = AwaitStateParentTask_Step,
    .free = test_task_free_libc,
};

static void
test_a_childs_block_is_the_parents_block(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px;
    struct WidgetState widgets;
    struct PublishedFrame frame;
    struct ChildWaitState st;
    struct AwaitStateParentTask* task;

    memset(&st, 0, sizeof(st));
    st.booting = 1;
    boot_begin(&st.trigger);
    fixture_init(&runner, &px, &widgets, &frame);

    task = calloc(1, sizeof(*task));
    TEST_CHECK(task);
    task->task.vtable = &k_await_state_parent_vtable;
    strcpy(task->task.name, "await-state-parent");
    task->st = &st;
    PT_INIT(&task->pt);
    TaskRunner_Post(&runner, &task->task);

    /* The parent is what the runner sees, and the child's park is its own:
     * the parent is the task parked. */
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_WAITING);
    TEST_CHECK(px.process_calls == 2);
    TEST_CHECK(runner.queue->head == &task->task);
    TEST_CHECK(task->task.parked);
    /* The anti-spin assertion: ONE pass of the child's budget, not all of it. */
    TEST_CHECK(st.passes == 1);
    TEST_CHECK(st.gave_up == 0);
    TEST_CHECK(st.parent_done == 0);

    /* Parked, so not stepped: the budget does not move at all now. */
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_WAITING);
    TEST_CHECK(px.process_calls == 3);
    TEST_CHECK(st.passes == 1);
    TEST_CHECK(st.gave_up == 0);

    /* The other queue got its turn back, which is the whole point of ending
     * the settle: the wait ends on the trigger firing, not on the budget. */
    st.booting = 0;
    boot_end(&st.trigger);
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_IDLE);
    TEST_CHECK(runner.queue->head == NULL);
    TEST_CHECK(st.mounted == 1);
    TEST_CHECK(st.gave_up == 0);
    TEST_CHECK(st.parent_done == 1);
    TEST_CHECK(st.passes == 1);

    /* No free(task): the runner frees a task when it ends (TaskQueue_Remove). */
    fixture_free(&runner);
    printf("ok - a child's block reaches the runner instead of spinning its budget\n");
}

/*
 * A task that is NOT part of the transaction -- a music track, a sound, an
 * npc's body landing -- must not hold the frame. Once it shared the queue
 * with the CS2 tasks, and the settle waited for the whole queue to go idle: a
 * 44-read music chain kept the last frame on screen for 1.6 s at the
 * Inferno's door with no script anywhere near the tree. Now the scripts are
 * on the main queue and a stream is never posted there: it is on the
 * parallel queue, which the settle of the main queue does not wait for.
 */
static void
test_a_stream_does_not_hold_the_frame(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px;
    struct WidgetState widgets;
    struct PublishedFrame frame;
    struct ToriRS_Task* stream;

    struct TaskRunner parallel;

    fixture_init(&runner, &px, &widgets, &frame);
    memset(&parallel, 0, sizeof(parallel));
    parallel.queue = ToriRS_TaskQueue_New();
    parallel.io = ToriRS_IOBatch_New();
    parallel.px = &px;
    parallel.parallel = 1;
    /* On the parallel queue, like every asset load. The same task posted on
     * the main queue is test_external_wait_retains_last_frame, which gets
     * WAITING out of the identical read -- the queue is the difference. */
    stream = new_mutate_task(&widgets, &px, 1);
    ToriRS_TaskQueue_Add(parallel.queue, stream);
    (void)TaskRunner_Step(&parallel);
    TEST_CHECK(((struct MutateTask*)stream)->ask.item.pending == 1);
    runner.frame_settle_pending = 1;

    /* The main queue holds nothing, so its settle reports IDLE at once: the
     * frame publishes over the stream's outstanding read, which stays
     * outstanding. */
    TEST_CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_IDLE);
    TEST_CHECK(px.pending == 1);
    TEST_CHECK(((struct MutateTask*)stream)->ask.item.pending == 1);
    TEST_CHECK(parallel.queue->head == stream);
    TEST_CHECK(widgets.completed == 0);

    fixture_free(&runner);
    ToriRS_TaskQueue_Free(parallel.queue);
    ToriRS_IOBatch_Free(parallel.io);
    printf("ok - an asset stream on the queue does not hold the frame\n");
}

int
main(void)
{
    test_ready_work_drains_without_cap();
    test_external_wait_retains_last_frame();
    test_cross_queue_wait_ends_the_settle();
    test_a_childs_block_is_the_parents_block();
    test_a_stream_does_not_hold_the_frame();
    printf("cs2-frame-settle: all tests passed\n");
    return 0;
}
