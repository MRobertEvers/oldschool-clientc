/*
 * Task_Spawn: an awaited child goes where its parent's children go, and
 * records its parent.
 *
 * Pins:
 *
 *   1. The queue rule. A task on a queue whose children queue is named
 *      (the client's main queue names the parallel queue) puts its children
 *      there; a task on any other queue keeps them on its own (parallel ->
 *      parallel, background -> background). No call site names a queue.
 *   2. A child run INLINE (PT_TASK_AWAITSELF) is on no queue: its children go
 *      where the queued task at the top of its inline chain would put them,
 *      and record the inline child as their parent.
 *   3. Every task knows its queue (ToriRS_Task::queue, set by Add), and every
 *      spawned child its parent (ToriRS_Task::join_parent); a NULL child (the
 *      "already resident" answer) is not counted.
 *   4. Task_DropSpawned lets the children go: no count, no parent, and the
 *      parent's count is 0. Task_SpawnOn keeps the caller's queue and still
 *      links the parent; a parentless counted add (a job's root) links none.
 *   5. The count drops as a child ends, and the parent resumes past its join.
 *   6. TaskRunner_PrintTree prints the main head, its inline child and the
 *      children counted on either, wherever they are queued.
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

/* platform_x_io.h keeps this opaque; nothing here reads. */
struct PlatformX_IO
{
    int process_calls;
};

void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    (void)px;
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IOBatch* io)
{
    px->process_calls++;
    ToriRS_IOBatch_Reset(io);
    return 0;
}

static void
test_task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

/* A child: yields once, then ends. */
struct Leaf
{
    struct ToriRS_Task task;
    struct pt pt;
};

static enum ToriRS_TaskStep
Leaf_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Leaf* self = (struct Leaf*)base;
    (void)io;
    PT_BEGIN(&self->pt);
    PT_YIELD(&self->pt);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_leaf_vtable = { .step = Leaf_Step, .free = test_task_free_libc };

static struct ToriRS_Task*
new_leaf(char const* name)
{
    struct Leaf* t = calloc(1, sizeof(*t));
    assert(t);
    t->task.vtable = &k_leaf_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "%s", name);
    PT_INIT(&t->pt);
    return &t->task;
}

/* A parent: spawns two leaves (and a NULL) and joins them. With `inline_` it
 * first awaits a copy of itself inline, which does the spawning instead. */
struct Parent
{
    struct ToriRS_Task task;
    struct pt pt;
    int inline_;
    int pending;
    int spawned;
    int joined;
    struct ToriRS_Task* children[2];
};

static struct ToriRS_Task* new_parent(char const* name, int inline_);

static enum ToriRS_TaskStep
Parent_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Parent* self = (struct Parent*)base;

    PT_BEGIN(&self->pt);
    if( self->inline_ )
    {
        PT_TASK_AWAITSELF(new_parent("inline", 0));
        self->joined = 1;
        PT_EXIT(&self->pt);
    }
    self->children[0] = new_leaf("leaf0");
    self->children[1] = new_leaf("leaf1");
    self->spawned += Task_Spawn(&self->task, self->children[0], &self->pending);
    self->spawned += Task_Spawn(&self->task, NULL, &self->pending);
    self->spawned += Task_Spawn(&self->task, self->children[1], &self->pending);
    PT_TASK_JOIN(pending);
    self->joined = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_parent_vtable = { .step = Parent_Step, .free = test_task_free_libc };

static struct ToriRS_Task*
new_parent(
    char const* name,
    int inline_)
{
    struct Parent* t = calloc(1, sizeof(*t));
    assert(t);
    t->task.vtable = &k_parent_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "%s", name);
    t->inline_ = inline_;
    PT_INIT(&t->pt);
    return &t->task;
}

/* The three queues of the client, linked as App_Init links them. */
struct Queues
{
    struct PlatformX_IO px;
    struct TaskRunner main;
    struct TaskRunner parallel;
    struct TaskRunner background;
    /* The three are one runner, as the App's are: one trigger state. */
    struct ToriRS_TriggerState triggers;
};

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int parallel)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = (Platform_IO*)px;
    runner->parallel = parallel;
}

static void
queues_init(struct Queues* q)
{
    memset(q, 0, sizeof(*q));
    runner_init(&q->main, &q->px, 0);
    runner_init(&q->parallel, &q->px, 1);
    runner_init(&q->background, &q->px, 1);
    q->main.role = TASK_RUNNER_ROLE_MAIN;
    q->parallel.role = TASK_RUNNER_ROLE_PARALLEL;
    q->background.role = TASK_RUNNER_ROLE_BACKGROUND;
    ToriRS_TaskQueue_SetTriggers(q->main.queue, &q->triggers);
    ToriRS_TaskQueue_SetTriggers(q->parallel.queue, &q->triggers);
    ToriRS_TaskQueue_SetTriggers(q->background.queue, &q->triggers);
    ToriRS_TaskQueue_SetChildren(q->main.queue, q->parallel.queue);
}

static void
queues_free(struct Queues* q)
{
    ToriRS_TaskQueue_Free(q->main.queue);
    ToriRS_TaskQueue_Free(q->parallel.queue);
    ToriRS_TaskQueue_Free(q->background.queue);
    ToriRS_IOBatch_Free(q->main.io);
    ToriRS_IOBatch_Free(q->parallel.io);
    ToriRS_IOBatch_Free(q->background.io);
}

/* Add a parent to `on`, step it once (it spawns and parks on its join), and
 * check where its two children went and what they record. */
static void
check_rule(
    struct TaskRunner* on,
    struct ToriRS_TaskQueue* expect_children_on)
{
    struct Parent* parent = (struct Parent*)new_parent("parent", 0);

    ToriRS_TaskQueue_Add(on->queue, &parent->task);
    TEST_CHECK(parent->task.queue == on->queue);
    TEST_CHECK(Task_QueueOf(&parent->task) == on->queue);
    TEST_CHECK(TaskRunner_Step(on) == TASK_RUNNER_PROGRESSED);
    TEST_CHECK(parent->spawned == 2);
    TEST_CHECK(parent->pending == 2);
    TEST_CHECK(parent->task.parked);
    for( int i = 0; i < 2; i++ )
    {
        TEST_CHECK(parent->children[i]->queue == expect_children_on);
        TEST_CHECK(parent->children[i]->join_parent == &parent->task);
        TEST_CHECK(parent->children[i]->join == &parent->pending);
    }
}

/* 1, 3, 5: the rule on each queue, and the join completing. */
static void
test_queue_rule(void)
{
    struct Queues q;
    int steps = 0;

    queues_init(&q);

    /* main -> parallel */
    check_rule(&q.main, q.parallel.queue);
    TEST_CHECK(q.main.queue->head != NULL);
    TaskRunner_PumpToStandstill(&q.parallel, 64, &steps);
    TEST_CHECK(q.parallel.queue->head == NULL);
    TEST_CHECK(!q.main.queue->head->parked);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_IDLE);

    /* parallel -> parallel */
    check_rule(&q.parallel, q.parallel.queue);
    TaskRunner_PumpToStandstill(&q.parallel, 64, &steps);
    TEST_CHECK(q.parallel.queue->head == NULL);

    /* background -> background */
    check_rule(&q.background, q.background.queue);
    TEST_CHECK(q.parallel.queue->head == NULL);
    TEST_CHECK(TaskRunner_RunUntil(&q.background, 0) == TASK_RUNNER_IDLE);
    TEST_CHECK(q.background.queue->head == NULL);

    queues_free(&q);
    printf("  queue rule: main->parallel, parallel->parallel, background->background\n");
}

/* 2: an inline child's children go where its queued ancestor's would. */
static void
test_inline_parent(void)
{
    struct Queues q;
    struct Parent* outer = (struct Parent*)new_parent("outer", 1);
    struct Parent* inner;
    int steps = 0;

    queues_init(&q);
    ToriRS_TaskQueue_Add(q.main.queue, &outer->task);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_PROGRESSED);
    inner = (struct Parent*)outer->task.inline_child;
    TEST_CHECK(inner != NULL);
    TEST_CHECK(inner->task.queue == NULL);
    TEST_CHECK(inner->task.inline_parent == &outer->task);
    TEST_CHECK(Task_QueueOf(&inner->task) == q.main.queue);
    TEST_CHECK(Task_ChildQueue(&inner->task) == q.parallel.queue);
    for( int i = 0; i < 2; i++ )
    {
        TEST_CHECK(inner->children[i]->queue == q.parallel.queue);
        TEST_CHECK(inner->children[i]->join_parent == &inner->task);
    }
    TaskRunner_PumpToStandstill(&q.parallel, 64, &steps);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_IDLE);
    queues_free(&q);
    printf("  an inline child spawns where its queued ancestor would\n");
}

/* 4: dropping children, Task_SpawnOn, and the parentless add. */
static void
test_drop_and_explicit(void)
{
    struct Queues q;
    struct Parent* parent = (struct Parent*)new_parent("parent", 0);
    struct ToriRS_Task* on_bg = new_leaf("compute");
    struct ToriRS_Task* root = new_leaf("jobroot");
    int other = 0;
    int job = 0;
    int steps = 0;

    queues_init(&q);
    ToriRS_TaskQueue_Add(q.main.queue, &parent->task);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_PROGRESSED);
    TEST_CHECK(parent->pending == 2);

    TEST_CHECK(Task_SpawnOn(&parent->task, q.background.queue, on_bg, &other) == 1);
    TEST_CHECK(on_bg->queue == q.background.queue);
    TEST_CHECK(on_bg->join_parent == &parent->task);
    TEST_CHECK(other == 1);

    TEST_CHECK(ToriRS_TaskQueue_AddParallelPoolSubTask(q.background.queue, root, &job) == 1);
    TEST_CHECK(root->join_parent == NULL);
    TEST_CHECK(root->join == &job);

    Task_DropSpawned(&parent->task, &parent->pending);
    TEST_CHECK(parent->pending == 0);
    for( int i = 0; i < 2; i++ )
    {
        TEST_CHECK(parent->children[i]->join == NULL);
        TEST_CHECK(parent->children[i]->join_parent == NULL);
    }
    /* The parent's count reached 0 by the drop: it is ready, and the dropped
     * children run on to their own end, counted by nothing. */
    TEST_CHECK(!parent->task.parked);
    TaskRunner_PumpToStandstill(&q.parallel, 64, &steps);
    TEST_CHECK(q.parallel.queue->head == NULL);
    ToriRS_TaskQueue_DetachJoin(q.background.queue, &other);
    TEST_CHECK(on_bg->join_parent == NULL);
    TEST_CHECK(TaskRunner_RunUntil(&q.background, 0) == TASK_RUNNER_IDLE);
    TEST_CHECK(job == 0);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_IDLE);
    queues_free(&q);
    printf("  drop, explicit queue, parentless add\n");
}

/* 6: the stall report's tree. */
static void
test_print_tree(void)
{
    struct Queues q;
    struct ToriRS_Task* outer = new_parent("outer", 1);
    struct TaskRunner const* const others[2] = { &q.parallel, &q.background };
    FILE* out = tmpfile();
    char line[256];
    int lines = 0;
    int saw_outer = 0;
    int saw_inline = 0;
    int saw_leaf = 0;
    int steps = 0;

    TEST_CHECK(out != NULL);
    queues_init(&q);
    TEST_CHECK(TaskRunner_PrintTree(&q.main, others, 2, out) == 0);
    ToriRS_TaskQueue_Add(q.main.queue, outer);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_PROGRESSED);
    TEST_CHECK(TaskRunner_PrintTree(&q.main, others, 2, out) == 4);
    rewind(out);
    while( fgets(line, sizeof(line), out) )
    {
        lines++;
        TEST_CHECK(strncmp(line, "queue_contract: tree ", 21) == 0);
        if( strstr(line, "tree outer [main] parked: ") )
            saw_outer = 1;
        if( strstr(line, "tree   inline [inline]") )
            saw_inline = 1;
        if( strstr(line, "tree     leaf") && strstr(line, "[parallel]") )
            saw_leaf++;
    }
    TEST_CHECK(lines == 4);
    TEST_CHECK(saw_outer);
    TEST_CHECK(saw_inline);
    TEST_CHECK(saw_leaf == 2);
    fclose(out);
    TaskRunner_PumpToStandstill(&q.parallel, 64, &steps);
    TEST_CHECK(TaskRunner_Step(&q.main) == TASK_RUNNER_IDLE);
    queues_free(&q);
    printf("  the main head's tree: head, inline child, its spawned children\n");
}

int
main(void)
{
    printf("task_spawn_test\n");
    test_queue_rule();
    test_inline_parent();
    test_drop_and_explicit();
    test_print_tree();
    printf("task_spawn_test: PASS\n");
    return 0;
}
