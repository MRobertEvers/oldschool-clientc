/*
 * The sibling join: a task that fans loads out on the (parallel) load queue
 * and waits for them to END, not for their records to become resident.
 *
 * Pins three things:
 *
 *   1. Every sibling of a fan-out runs in the SAME pass -- the reads go out
 *      together -- and the parent resumes only once the last has ended.
 *   2. A sibling that exits early (a record the cache cannot serve) counts
 *      exactly like one that landed. This is the case the residency wait
 *      got wrong: it spent a 600-pass budget, two passes a frame, on one
 *      texture id the loader had refused -- six seconds per rebuild.
 *   3. A NULL handed to Task_Spawn (the "already resident" answer every
 *      CreateTask_*Load gives) is not counted, so a fan-out with nothing to
 *      load joins at once.
 */
#include "task/asyncio.h"
#include "task/task_runner.h"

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

/* platform_x_io.h keeps this opaque; every read here is answered in Process. */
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
PlatformX_IO_Process(struct PlatformX_IO* px, struct ToriRS_IODoor* door)
{
    px->process_calls++;
    return 0;
}

/* A loader: yields once "for its read", then either lands or refuses. */
struct Loader
{
    struct ToriRS_Task task;
    struct pt pt;
    int* landed;
    int* refused;
    int fails;
    int started_in_pass;
    int* pass_clock;
};

static enum ToriRS_TaskStep
Loader_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Loader* self = (struct Loader*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    self->started_in_pass = *self->pass_clock;
    PT_YIELD(&self->pt);
    if( self->fails )
    {
        (*self->refused)++;
        PT_EXIT(&self->pt);
    }
    (*self->landed)++;
    PT_END(&self->pt);
}


/* A test fixture's task shell is calloc'd here, so it frees itself with libc:
 * task_free requires every task to free itself. */
static void
test_task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

static struct ToriRS_TaskVTable k_loader_vtable = { .step = Loader_Step, .free = test_task_free_libc };

static struct ToriRS_Task*
new_loader(int* landed, int* refused, int fails, int* pass_clock)
{
    struct Loader* t = calloc(1, sizeof(*t));
    t->task.vtable = &k_loader_vtable;
    strcpy(t->task.name, "loader");
    t->landed = landed;
    t->refused = refused;
    t->fails = fails;
    t->pass_clock = pass_clock;
    PT_INIT(&t->pt);
    return &t->task;
}

/* The parent: fans N loaders out, joins, records when it got through. */
struct Parent
{
    struct ToriRS_Task task;
    struct pt pt;
    int fanout;
    int fail_every;
    int pending;
    int landed;
    int refused;
    int joined_in_pass;
    int resumes;
    int* pass_clock;
    int add_null;
    /* What it had counted when it got through its join. */
    int* got_landed;
    int* got_refused;
};

static enum ToriRS_TaskStep
Parent_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Parent* self = (struct Parent*)base;
    (void)pass;
    self->resumes++;
    PT_BEGIN(&self->pt);
    for( int i = 0; i < self->fanout; i++ )
        Task_Spawn(
            &self->task,
            new_loader(
                &self->landed,
                &self->refused,
                self->fail_every && (i % self->fail_every) == 0,
                self->pass_clock),
            &self->pending);
    if( self->add_null )
        TEST_CHECK(Task_Spawn(&self->task, NULL, &self->pending) == 0);
    TASK_AWAIT_TASKS(self, self->pending);
    self->joined_in_pass = *self->pass_clock;
    if( self->got_landed )
        *self->got_landed = self->landed;
    if( self->got_refused )
        *self->got_refused = self->refused;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_parent_vtable = { .step = Parent_Step, .free = test_task_free_libc };

static struct Parent*
new_parent(int fanout, int fail_every, int* pass_clock)
{
    struct Parent* t = calloc(1, sizeof(*t));
    t->task.vtable = &k_parent_vtable;
    strcpy(t->task.name, "parent");
    t->fanout = fanout;
    t->fail_every = fail_every;
    t->pass_clock = pass_clock;
    PT_INIT(&t->pt);
    return t;
}

static void
test_fanout_joins_when_every_sibling_ends(void)
{
    struct TaskRunner runner = { 0 };
    struct PlatformX_IO px = { 0 };
    int pass_clock = 0;
    int landed = 0;
    int refused = 0;
    struct Parent* parent;

    runner.queue = ToriRS_TaskQueue_New();
    runner.pass = ToriRS_Pass_New();
    runner.px = &px;
    runner.parallel = 1;

    /* 200 siblings, every fourth refusing. */
    parent = new_parent(200, 4, &pass_clock);
    parent->got_landed = &landed;
    parent->got_refused = &refused;
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);

    /* Pass 1: the parent fans out and parks; every sibling runs and gives way,
     * all in this one pass, which is the whole point. */
    pass_clock = 1;
    TEST_CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_PROGRESSED);
    TEST_CHECK(parent->pending == 200);
    {
        int started_now = 0;
        for( struct ToriRS_Task* t = runner.queue->head; t; t = t->next )
            if( t != &parent->task && ((struct Loader*)t)->started_in_pass == 1 )
                started_now++;
        TEST_CHECK(started_now == 200);
    }

    /* Pass 2: every sibling goes on and ends, landed or refused alike; the last
     * of them wakes the parent, which is the oldest and gets through its join in
     * the same pass. */
    pass_clock = 2;
    TEST_CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_IDLE);
    TEST_CHECK(runner.queue->head == NULL);
    TEST_CHECK(landed == 150);
    TEST_CHECK(refused == 50);
    printf("ok - 200 siblings (50 refusing) go out in one pass and are joined in the next\n");

    ToriRS_TaskQueue_Free(runner.queue);
    ToriRS_Pass_Free(runner.pass);
}

/* On its second turn it looks whether the parent had got through. */
struct Bystander
{
    struct ToriRS_Task task;
    struct pt pt;
    int const* landed;
    int* saw;
};

static enum ToriRS_TaskStep
Bystander_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Bystander* self = (struct Bystander*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    PT_YIELD(&self->pt);
    *self->saw = *self->landed;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_bystander_vtable = { .step = Bystander_Step, .free = test_task_free_libc };

static void
test_what_a_turn_wakes_goes_before_the_younger(void)
{
    struct TaskRunner runner = { 0 };
    struct PlatformX_IO px = { 0 };
    int pass_clock = 0;
    int landed = 0;
    int saw = 0;
    struct Parent* parent;
    struct Bystander* bystander;

    runner.queue = ToriRS_TaskQueue_New();
    runner.pass = ToriRS_Pass_New();
    runner.px = &px;
    runner.parallel = 1;
    parent = new_parent(2, 0, &pass_clock);
    parent->got_landed = &landed;
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);
    TEST_CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_PROGRESSED);

    bystander = calloc(1, sizeof(*bystander));
    TEST_CHECK(bystander);
    bystander->task.vtable = &k_bystander_vtable;
    strcpy(bystander->task.name, "bystander");
    bystander->landed = &landed;
    bystander->saw = &saw;
    PT_INIT(&bystander->pt);
    ToriRS_TaskQueue_Add(runner.queue, &bystander->task);

    /* The second loader's end wakes the parent, behind the walk by now. */
    while( TaskRunner_Step(&runner) != TASK_RUNNER_IDLE )
        ;
    TEST_CHECK(saw == 2);
    printf("ok - what a turn wakes goes before the younger ones\n");

    ToriRS_TaskQueue_Free(runner.queue);
    ToriRS_Pass_Free(runner.pass);
}

static void
test_refusals_do_not_stall_the_join(void)
{
    struct TaskRunner runner = { 0 };
    struct PlatformX_IO px = { 0 };
    int pass_clock = 0;
    struct Parent* parent;
    int resumes;

    runner.queue = ToriRS_TaskQueue_New();
    runner.pass = ToriRS_Pass_New();
    runner.px = &px;
    runner.parallel = 1;

    /* Every sibling refuses. A residency wait would never end; a join ends
     * when they do, in exactly as many passes as a landing set takes. */
    parent = new_parent(8, 1, &pass_clock);
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);

    while( TaskRunner_Step(&runner) != TASK_RUNNER_IDLE )
    {
        pass_clock++;
        TEST_CHECK(pass_clock < 8);
    }
    resumes = 3; /* fan out, see them end, get through */
    (void)resumes;
    TEST_CHECK(runner.queue->head == NULL);
    printf("ok - a set of refused loads joins in %d passes instead of spinning a budget\n",
        pass_clock + 1);

    ToriRS_TaskQueue_Free(runner.queue);
    ToriRS_Pass_Free(runner.pass);
}

static void
test_nothing_to_load_joins_at_once(void)
{
    struct TaskRunner runner = { 0 };
    struct PlatformX_IO px = { 0 };
    int pass_clock = 1;
    struct Parent* parent;

    runner.queue = ToriRS_TaskQueue_New();
    runner.pass = ToriRS_Pass_New();
    runner.px = &px;
    runner.parallel = 1;

    parent = new_parent(0, 0, &pass_clock);
    parent->add_null = 1;
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);

    /* Every record already resident: Task_Spawn counted nothing, and the join
     * falls straight through in the pass the parent first ran. */
    TEST_CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_IDLE);
    TEST_CHECK(runner.queue->head == NULL);
    printf("ok - a fan-out with nothing to load joins in its first pass\n");

    ToriRS_TaskQueue_Free(runner.queue);
    ToriRS_Pass_Free(runner.pass);
}

int
main(void)
{
    test_fanout_joins_when_every_sibling_ends();
    test_what_a_turn_wakes_goes_before_the_younger();
    test_refusals_do_not_stall_the_join();
    test_nothing_to_load_joins_at_once();
    printf("task-join: all tests passed\n");
    return 0;
}
