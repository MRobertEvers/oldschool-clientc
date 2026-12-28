/*
 * Triggers, counts and clocks: what a parked task waits on (task_trigger.h),
 * held by the task layer itself and checked here with no App.
 *
 * Pins:
 *
 *   1. PRIME, AWAIT, FIRE. A task parks on a primed trigger and is not
 *      stepped (counted in runs over many pumps); FIRE makes every
 *      subscriber ready -- one or many -- and runs none of them inline; their
 *      queue runs them at its next pass, and each reads how the wait ended.
 *   2. AN UNPRIMED TRIGGER. Awaiting one aborts, naming it and the task.
 *   3. THE OWNER ENDS. A task or a job that ends with a trigger still primed
 *      has it fired ABANDONED: a dropped owner (a queue freed, a job
 *      cancelled) quietly; one that ran to its end forgot to fire it, which
 *      asserts in a debug build. Every task's own `ended` trigger fires when
 *      it is freed, however it ends.
 *   4. PRIMED AGAIN. A second owner priming a primed trigger abandons the
 *      older prime: its subscribers wake ABANDONED and wait again. The same
 *      owner priming twice aborts.
 *   6. LOOPS. A wait that closes a loop -- two tasks, or three, each waiting
 *      on the next one's end -- aborts when it is made, with the chain.
 *   8. COUNTS. A task joined on several siblings parks on the count and is
 *      made ready by the decrement that takes it to zero, not before.
 *   9. CYCLES. Tasks parked on a clock wake in due order as it advances.
 *  10. THE REBUILD. A view's built trigger, primed by the view's
 *      rebuild (the owner is a job, which ends at its commit or cancel): waiters on the parallel queue wake at the commit,
 *      or ABANDONED at a cancel.
 *  11. CHILDREN. A child run inline (TASK_AWAITEX) that parks parks its
 *      parent, and is told how the wait ended.
 *  12. THE CHAIN. What a parked task waits on prints down to what it bottoms
 *      out in: a read, a count, a cycle, a running owner, a job.
 *
 * The death checks run in a forked child and pass when it dies by SIGABRT,
 * which is how an assert is proved to fire without changing the code under
 * test. Built without NDEBUG (the Makefile target), so the asserts are live.
 *
 *   make -C src test-task-trigger
 */
#include "asyncio.h"
#include "engine/asset_requests.h"
#include "task_runner.h"
#include "task_trigger.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                     \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* platform_x_io.h keeps this opaque. A read of "never" stays on the wire. */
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
    for( int i = 0; i < door->active_count; i++ )
        if( door->active[i]->kind == TORIRS_IOK_FILE_READ && strcmp(door->active[i]->u.file.path, "never") == 0 )
            door->active[i]->pending = 1;
    return 0;
}

/* Every runner a test here makes is one runner with the others it makes, as
 * the App's three queues are: one trigger state (task_trigger.h). */
static struct ToriRS_TriggerState g_triggers;

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(runner->queue, &g_triggers);
    runner->pass = ToriRS_Pass_New();
    runner->px = px;
    runner->role = role;
    runner->parallel = role != TASK_RUNNER_ROLE_MAIN;
}

static void
runner_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_Pass_Free(runner->pass);
}

static enum TaskRunnerStat
pump(struct TaskRunner* runner)
{
    int steps = 0;
    return TaskRunner_PumpToStandstill(runner, 1000, &steps);
}

/* Runs `body` in a forked child: 1 when it died by SIGABRT. Its stderr goes
 * to `out` (up to out_size - 1 bytes) when `out` is given. */
static int
dies_by_abort_saying(
    void (*body)(void),
    char* out,
    size_t out_size)
{
    int fds[2];
    pid_t pid;
    int status = 0;

    fflush(stdout);
    fflush(stderr);
    assert(pipe(fds) == 0);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        close(fds[0]);
        dup2(fds[1], 2);
        body();
        _exit(0);
    }
    close(fds[1]);
    {
        /* Read to EOF either way: a child writing into a closed pipe dies by
         * SIGPIPE, not by the abort under test. */
        char sink[256];
        size_t len = 0;
        ssize_t n;
        for( ;; )
        {
            if( out && len + 1 < out_size )
                n = read(fds[0], out + len, out_size - 1 - len);
            else
                n = read(fds[0], sink, sizeof(sink));
            if( n <= 0 )
                break;
            if( out && len + 1 < out_size )
                len += (size_t)n;
        }
        if( out )
            out[len] = '\0';
    }
    close(fds[0]);
    (void)waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static int
dies_by_abort(void (*body)(void))
{
    return dies_by_abort_saying(body, NULL, 0);
}

static void
task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

/* --- a task that waits on one trigger, `waits` times ------------------------ */

struct Sub
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* trigger;
    /* Wait while the trigger is primed, or exactly once. */
    int while_primed;
    int runs;
    int woke;
    int done;
    int* order;
    int* order_len;
    int id;
    /* Where to say how the wait ended, for a Sub freed when it ends. */
    int* woke_out;
};

static enum ToriRS_TaskStep
Sub_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Sub* self = (struct Sub*)base;
    (void)pass;
    self->runs++;
    PT_BEGIN(&self->pt);
    if( self->while_primed )
    {
        while( ToriRS_Trigger_Primed(self->trigger) )
            TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, self->trigger);
    }
    else
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, self->trigger);
    self->woke = self->task.woke;
    if( self->woke_out )
        *self->woke_out = self->task.woke;
    self->done = 1;
    if( self->order )
        self->order[(*self->order_len)++] = self->id;
    PT_END(&self->pt);
}

/* Shared by the tests, so a Sub outlives its queue's free in the checks
 * below: freed by hand at the end of each. */
static void
sub_free_keep(struct ToriRS_Task* task)
{
    (void)task;
}

static struct ToriRS_TaskVTable k_sub_vtable = { .step = Sub_Step, .free = sub_free_keep };

/* A Sub on the heap, freed by its queue when it ends. */
static void
sibling_free(struct ToriRS_Task* task)
{
    free(task);
}

static struct ToriRS_TaskVTable k_sibling_vtable = { .step = Sub_Step, .free = sibling_free };

static void
sub_init(
    struct Sub* sub,
    char const* name,
    struct ToriRS_Trigger* trigger)
{
    memset(sub, 0, sizeof(*sub));
    sub->task.vtable = &k_sub_vtable;
    snprintf(sub->task.name, sizeof(sub->task.name), "%s", name);
    sub->trigger = trigger;
    PT_INIT(&sub->pt);
}

/* --- 1. prime, await, fire -------------------------------------------------- */

static void
test_prime_await_fire(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner owner = { 0 };
    struct Sub subs[5];

    printf("TEST: a primed trigger parks its subscribers until it fires, and a fire runs none of them\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the test trigger");
    ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the test owner");
    ToriRS_Trigger_Prime(&trigger, &owner);
    CHECK(ToriRS_Trigger_Primed(&trigger));

    /* One subscriber, then four more. */
    for( int i = 0; i < 5; i++ )
    {
        char name[16];
        snprintf(name, sizeof(name), "sub%d", i);
        sub_init(&subs[i], name, &trigger);
        ToriRS_TaskQueue_Add(runner.queue, &subs[i].task);
        if( i == 0 )
        {
            CHECK(pump(&runner) == TASK_RUNNER_WAITING);
            CHECK(subs[0].task.parked);
            CHECK(ToriRS_Trigger_Subscribers(&trigger) == 1);
        }
    }
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(ToriRS_Trigger_Subscribers(&trigger) == 5);

    /* A parked task costs a pump nothing: a hundred pumps run it 0 times. */
    {
        int const before = subs[0].runs + subs[4].runs;
        int const calls = px.process_calls;
        for( int i = 0; i < 100; i++ )
            CHECK(pump(&runner) == TASK_RUNNER_WAITING);
        CHECK(subs[0].runs + subs[4].runs == before);
        /* One pass a pump, each finding nothing to run. */
        CHECK(px.process_calls == calls + 100);
    }

    /* Fire: every subscriber ready, none run. */
    {
        uint32_t const wakes = ToriRS_TaskWakes(&g_triggers);
        int runs = 0;
        for( int i = 0; i < 5; i++ )
            runs += subs[i].runs;
        ToriRS_Trigger_Fire(&trigger);
        CHECK(!ToriRS_Trigger_Primed(&trigger));
        CHECK(ToriRS_Trigger_Outcome(&trigger) == TORIRS_TRIGGER_FIRED);
        CHECK(ToriRS_TaskWakes(&g_triggers) == wakes + 5);
        CHECK(TaskRunner_HasReady(&runner));
        for( int i = 0; i < 5; i++ )
        {
            CHECK(!subs[i].task.parked);
            runs -= subs[i].runs;
            CHECK(!subs[i].done);
        }
        CHECK(runs == 0);
    }
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    for( int i = 0; i < 5; i++ )
    {
        CHECK(subs[i].done);
        CHECK(subs[i].woke == TORIRS_WAKE_FIRED);
    }
    runner_free(&runner);
}

/* --- 2. an unprimed trigger -------------------------------------------------- */

static void
await_unprimed(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct Sub sub;

    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "a trigger nobody primed");
    sub_init(&sub, "lonely", &trigger);
    ToriRS_TaskQueue_Add(runner.queue, &sub.task);
    (void)pump(&runner);
}

static void
test_an_unprimed_trigger_cannot_be_awaited(void)
{
    char said[512];

    printf("TEST: awaiting a trigger nothing primed aborts, naming the trigger and the task\n");
    CHECK(dies_by_abort_saying(await_unprimed, said, sizeof(said)));
    CHECK(strstr(said, "a trigger nobody primed") != NULL);
    CHECK(strstr(said, "lonely") != NULL);
}

/* --- 3. the owner ends ------------------------------------------------------ */

/* Primes the test's trigger as itself, then waits on a trigger nothing
 * fires: it ends only when its queue is freed (a dropped owner). */
struct Primer
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* trigger;
    struct ToriRS_Trigger* hold;
    /* 1: end at once, forgetting to fire it. */
    int forget;
};

static enum ToriRS_TaskStep
Primer_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Primer* self = (struct Primer*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    ToriRS_Trigger_Prime(self->trigger, ToriRS_TaskOwner(&self->task));
    if( !self->forget )
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, self->hold);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_primer_vtable = { .step = Primer_Step, .free = task_free_libc };

static struct Primer*
new_primer(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_Trigger* hold,
    int forget)
{
    struct Primer* t = calloc(1, sizeof(*t));
    assert(t);
    t->task.vtable = &k_primer_vtable;
    strcpy(t->task.name, forget ? "forgetful" : "primer");
    t->trigger = trigger;
    t->hold = hold;
    t->forget = forget;
    PT_INIT(&t->pt);
    return t;
}

static void
owner_forgets(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };

    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the forgotten trigger");
    ToriRS_TaskQueue_Add(runner.queue, &new_primer(&trigger, NULL, 1)->task);
    (void)pump(&runner);
}

static void
job_forgets(void)
{
    struct ToriRS_TriggerOwner job = { 0 };
    struct ToriRS_Trigger trigger = { 0 };

    ToriRS_Trigger_Init(&trigger, "the job's trigger");
    ToriRS_TriggerOwner_Init(&job, TORIRS_OWNER_JOB, "a job");
        ToriRS_Trigger_Prime(&trigger, &job);
    ToriRS_TriggerOwner_End(&job, 1);
}

static void
test_the_owner_ending_abandons(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_Trigger hold = { 0 };
    struct ToriRS_TriggerOwner hold_owner = { 0 };
    struct ToriRS_TriggerOwner job = { 0 };
    struct Sub sub;
    struct Sub ender;
    struct Primer* primer;
    char said[512];

    printf("TEST: an owner that ends with a trigger primed abandons it; one that completed forgot, and "
           "asserts\n");
    /* A task owner dropped with its queue: abandoned, quietly. */
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the primer's trigger");
    ToriRS_Trigger_Init(&hold, "hold");
    ToriRS_TriggerOwner_Init(&hold_owner, TORIRS_OWNER_EXTERNAL, "nobody");
    ToriRS_Trigger_Prime(&hold, &hold_owner);
    primer = new_primer(&trigger, &hold, 0);
    ToriRS_TaskQueue_Add(runner.queue, &primer->task);
    sub_init(&sub, "waits on the primer", &trigger);
    ToriRS_TaskQueue_Add(runner.queue, &sub.task);
    /* And one that waits for the primer to END. */
    sub_init(&ender, "waits for the end", ToriRS_TaskEnded(&primer->task));
    ToriRS_TaskQueue_Add(runner.queue, &ender.task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(sub.task.parked);
    CHECK(ender.task.parked);
    /* The primer is taken off its queue without running to its end (a
     * cancel): its trigger is abandoned and its end fires. */
    ToriRS_TaskQueue_Remove(runner.queue, &primer->task);
    CHECK(!ToriRS_Trigger_Primed(&trigger));
    CHECK(ToriRS_Trigger_Outcome(&trigger) == TORIRS_TRIGGER_ABANDONED);
    CHECK(!sub.task.parked);
    CHECK(sub.task.woke == TORIRS_WAKE_ABANDONED);
    CHECK(!ender.task.parked);
    CHECK(ender.task.woke == TORIRS_WAKE_FIRED);
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    CHECK(sub.done && ender.done);
    runner_free(&runner);
    ToriRS_TriggerOwner_End(&hold_owner, 0);

    /* A job cancelled: abandoned, quietly. */
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the job's trigger");
    ToriRS_TriggerOwner_Init(&job, TORIRS_OWNER_JOB, "a cancelled job");
        ToriRS_Trigger_Prime(&trigger, &job);
    sub_init(&sub, "waits on the job", &trigger);
    ToriRS_TaskQueue_Add(runner.queue, &sub.task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    ToriRS_TriggerOwner_End(&job, 0);
    CHECK(sub.task.woke == TORIRS_WAKE_ABANDONED);
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    runner_free(&runner);

    /* A task or a job that ran to its end without firing: a debug build stops
     * there, naming both. */
    CHECK(dies_by_abort_saying(owner_forgets, said, sizeof(said)));
    CHECK(strstr(said, "forgetful") != NULL);
    CHECK(strstr(said, "the forgotten trigger") != NULL);
    CHECK(dies_by_abort(job_forgets));

    /* A deallocator's trigger: retired with nobody priming it is fine;
     * retired while primed abandons. */
    memset(&trigger, 0, sizeof(trigger));
    ToriRS_Trigger_Retire(&trigger);
}

/* --- 4. primed again --------------------------------------------------------- */

static void
same_owner_twice(void)
{
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner owner = { 0 };

    ToriRS_Trigger_Init(&trigger, "primed twice");
    ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "one owner");
    ToriRS_Trigger_Prime(&trigger, &owner);
    ToriRS_Trigger_Prime(&trigger, &owner);
}

static void
test_priming_again(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner first = { 0 };
    struct ToriRS_TriggerOwner second = { 0 };
    struct Sub sub;

    printf("TEST: a second owner's prime abandons the first (waiters wait again); the same owner twice "
           "aborts\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the rebuild");
    ToriRS_TriggerOwner_Init(&first, TORIRS_OWNER_EXTERNAL, "the first rebuild");
    ToriRS_TriggerOwner_Init(&second, TORIRS_OWNER_EXTERNAL, "the second rebuild");
    ToriRS_Trigger_Prime(&trigger, &first);
    sub_init(&sub, "waits it out", &trigger);
    sub.while_primed = 1;
    ToriRS_TaskQueue_Add(runner.queue, &sub.task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    ToriRS_Trigger_Prime(&trigger, &second);
    CHECK(!sub.task.parked);
    CHECK(sub.task.woke == TORIRS_WAKE_ABANDONED);
    CHECK(trigger.owner == &second);
    CHECK(first.primed == NULL);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(sub.task.parked);
    CHECK(!sub.done);
    ToriRS_Trigger_Fire(&trigger);
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    CHECK(sub.done);
    CHECK(sub.woke == TORIRS_WAKE_FIRED);
    runner_free(&runner);
    CHECK(dies_by_abort(same_owner_twice));
}

static void
test_passing_it_on(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner first = { 0 };
    struct ToriRS_TriggerOwner second = { 0 };
    struct Sub sub;

    printf("TEST: a primed trigger passed to another owner wakes nobody, and is that one's to fire\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&trigger, "the bytes");
    ToriRS_TriggerOwner_Init(&first, TORIRS_OWNER_EXTERNAL, "the first read");
    ToriRS_TriggerOwner_Init(&second, TORIRS_OWNER_EXTERNAL, "the second read");
    ToriRS_Trigger_Prime(&trigger, &first);
    sub_init(&sub, "waits for both", &trigger);
    ToriRS_TaskQueue_Add(runner.queue, &sub.task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    ToriRS_Trigger_Pass(&trigger, &second);
    CHECK(sub.task.parked);
    CHECK(trigger.owner == &second);
    ToriRS_TriggerOwner_End(&first, 1);
    CHECK(sub.task.parked);
    ToriRS_Trigger_Fire(&trigger);
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    CHECK(sub.woke == TORIRS_WAKE_FIRED);
    runner_free(&runner);
}

/* --- 6. loops --------------------------------------------------------------- */

/* Waits on the end of `other` (a join on one task). */
struct EndWaiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Task* other;
};

static enum ToriRS_TaskStep
EndWaiter_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct EndWaiter* self = (struct EndWaiter*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, ToriRS_TaskEnded(self->other));
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_end_waiter_vtable = { .step = EndWaiter_Step, .free = task_free_libc };

static void
loop_of(int n)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct EndWaiter* t[3];

    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    for( int i = 0; i < n; i++ )
    {
        t[i] = calloc(1, sizeof(*t[i]));
        assert(t[i]);
        t[i]->task.vtable = &k_end_waiter_vtable;
        snprintf(t[i]->task.name, sizeof(t[i]->task.name), "looper%c", 'A' + i);
        PT_INIT(&t[i]->pt);
    }
    for( int i = 0; i < n; i++ )
        t[i]->other = &t[(i + 1) % n]->task;
    for( int i = 0; i < n; i++ )
        ToriRS_TaskQueue_Add(runner.queue, &t[i]->task);
    (void)pump(&runner);
}

static void
loop_of_two(void)
{
    loop_of(2);
}

static void
loop_of_three(void)
{
    loop_of(3);
}

static void
test_loops_assert_with_the_chain(void)
{
    char said[1024];

    printf("TEST: a wait that closes a loop of two, or of three, aborts when it is made, printing the "
           "chain\n");
    CHECK(dies_by_abort_saying(loop_of_two, said, sizeof(said)));
    CHECK(strstr(said, "closes a loop") != NULL);
    CHECK(strstr(said, "looperA") != NULL);
    CHECK(strstr(said, "looperB") != NULL);
    CHECK(dies_by_abort_saying(loop_of_three, said, sizeof(said)));
    CHECK(strstr(said, "closes a loop") != NULL);
    CHECK(strstr(said, "looperA") != NULL);
    CHECK(strstr(said, "looperB") != NULL);
    CHECK(strstr(said, "looperC") != NULL);
    /* A chain that does not close is a wait like any other. */
    {
        struct TaskRunner runner;
        struct PlatformX_IO px = { 0 };
        struct EndWaiter* a = calloc(1, sizeof(*a));
        struct EndWaiter* b = calloc(1, sizeof(*b));
        struct Sub c;
        struct ToriRS_Trigger gate = { 0 };
        struct ToriRS_TriggerOwner gate_owner = { 0 };

        assert(a && b);
        runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
        ToriRS_Trigger_Init(&gate, "the gate");
        ToriRS_TriggerOwner_Init(&gate_owner, TORIRS_OWNER_EXTERNAL, "the outside");
        ToriRS_Trigger_Prime(&gate, &gate_owner);
        a->task.vtable = b->task.vtable = &k_end_waiter_vtable;
        strcpy(a->task.name, "chainA");
        strcpy(b->task.name, "chainB");
        PT_INIT(&a->pt);
        PT_INIT(&b->pt);
        sub_init(&c, "chainC", &gate);
        a->other = &b->task;
        b->other = &c.task;
        ToriRS_TaskQueue_Add(runner.queue, &a->task);
        ToriRS_TaskQueue_Add(runner.queue, &b->task);
        ToriRS_TaskQueue_Add(runner.queue, &c.task);
        CHECK(pump(&runner) == TASK_RUNNER_WAITING);
        /* 12. The chain, down to the outside owner it bottoms out in. */
        CHECK(ToriRS_TaskChainFormat(&a->task, said, sizeof(said)) == TORIRS_CHAIN_EXTERNAL);
        CHECK(strstr(said, "chainA") && strstr(said, "chainB") && strstr(said, "chainC") &&
              strstr(said, "the outside"));
        ToriRS_Trigger_Fire(&gate);
        CHECK(pump(&runner) == TASK_RUNNER_IDLE);
        runner_free(&runner);
    }
}

/* --- 8. counts ---------------------------------------------------------------- */

struct Joins
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_Trigger* gates;
    int pending;
    int runs;
    int done;
};

static enum ToriRS_TaskStep
Joins_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Joins* self = (struct Joins*)base;
    (void)pass;
    self->runs++;
    PT_BEGIN(&self->pt);
    for( int i = 0; i < 4; i++ )
    {
        struct Sub* s = calloc(1, sizeof(*s));
        assert(s);
        sub_init(s, "sibling", &self->gates[i]);
        s->task.vtable = &k_sibling_vtable;
        ToriRS_TaskQueue_AddParallelPoolSubTask(self->queue, &s->task, &self->pending);
    }
    PT_TASK_JOIN(pending);
    self->done = 1;
    PT_END(&self->pt);
}

static void
joins_free(struct ToriRS_Task* task)
{
    (void)task;
}

static struct ToriRS_TaskVTable k_joins_vtable = { .step = Joins_Step, .free = joins_free };


static void
test_a_count_join(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger gates[4];
    struct ToriRS_TriggerOwner owner = { 0 };
    struct Joins joins;

    printf("TEST: a join over several siblings parks on the count and is made ready by the decrement "
           "that takes it to zero\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the siblings' loads");
    memset(gates, 0, sizeof(gates));
    for( int i = 0; i < 4; i++ )
    {
        ToriRS_Trigger_Init(&gates[i], "a sibling's load");
        ToriRS_Trigger_Prime(&gates[i], &owner);
    }
    memset(&joins, 0, sizeof(joins));
    joins.task.vtable = &k_joins_vtable;
    strcpy(joins.task.name, "joins");
    joins.queue = runner.queue;
    joins.gates = gates;
    PT_INIT(&joins.pt);
    ToriRS_TaskQueue_Add(runner.queue, &joins.task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(joins.pending == 4);
    CHECK(joins.task.parked);
    CHECK(joins.task.park.on == TORIRS_PARK_COUNT);
    CHECK(ToriRS_CountParked(&g_triggers) >= 1);
    /* The siblings end one by one; the joiner is not made ready, and not run,
     * until the last of them has. */
    {
        int const runs = joins.runs;

        for( int i = 0; i < 4; i++ )
        {
            ToriRS_Trigger_Fire(&gates[i]);
            CHECK(pump(&runner) == (i < 3 ? TASK_RUNNER_WAITING : TASK_RUNNER_IDLE));
            CHECK(joins.pending == 3 - i);
            if( i < 3 )
            {
                CHECK(joins.task.parked);
                CHECK(joins.runs == runs);
            }
        }
        CHECK(joins.task.woke == TORIRS_WAKE_COUNT);
        CHECK(joins.runs == runs + 1);
    }
    CHECK(joins.done);
    runner_free(&runner);
    ToriRS_TriggerOwner_End(&owner, 0);
}

/* --- 9. cycles ----------------------------------------------------------------- */

struct Sleeper
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Clock* clock;
    uint32_t due;
    int id;
    int* order;
    int* order_len;
};

static enum ToriRS_TaskStep
Sleeper_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Sleeper* self = (struct Sleeper*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_CYCLE(&self->task, &self->pt, self->clock, self->due);
    self->order[(*self->order_len)++] = self->id;
    PT_END(&self->pt);
}

static void
Sleeper_Free(struct ToriRS_Task* base)
{
    (void)base;
}

static struct ToriRS_TaskVTable k_sleeper_vtable = { .step = Sleeper_Step, .free = Sleeper_Free };

static void
test_cycle_waits(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Clock clock = { 0 };
    struct Sleeper sleepers[4];
    /* Added out of due order; two share a cycle. */
    uint32_t const due[4] = { 30, 10, 20, 20 };
    int order[4];
    int order_len = 0;

    printf("TEST: cycle waits wake in due order as the clock advances\n");
    /* Only deferred work waits on the clock (task_runner.h). */
    runner_init(&runner, &px, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_Clock_Init(&clock, "the test cycle", 0);
    for( int i = 0; i < 4; i++ )
    {
        struct Sleeper* s = &sleepers[i];
        memset(s, 0, sizeof(*s));
        s->task.vtable = &k_sleeper_vtable;
        snprintf(s->task.name, sizeof(s->task.name), "Sleeper%d", i);
        s->clock = &clock;
        s->due = due[i];
        s->id = i;
        s->order = order;
        s->order_len = &order_len;
        PT_INIT(&s->pt);
        ToriRS_TaskQueue_Add(runner.queue, &s->task);
    }
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(ToriRS_Clock_Parked(&clock) == 4);
    /* The list is in due order: 10, 20 (added first), 20, 30. */
    CHECK(clock.head == &sleepers[1].task);
    CHECK(clock.head->park_next == &sleepers[2].task);
    CHECK(clock.head->park_next->park_next == &sleepers[3].task);
    ToriRS_Clock_Advance(&clock, 9);
    CHECK(ToriRS_Clock_Parked(&clock) == 4);
    ToriRS_Clock_Advance(&clock, 20);
    CHECK(ToriRS_Clock_Parked(&clock) == 1);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(order_len == 3);
    CHECK(order[0] == 1 && order[1] == 2 && order[2] == 3);
    ToriRS_Clock_Advance(&clock, 30);
    CHECK(pump(&runner) == TASK_RUNNER_IDLE);
    CHECK(order_len == 4);
    runner_free(&runner);
}

/* --- 10. the rebuild trigger ------------------------------------------------- */

/* A task waiting out the view's rebuild. */
struct ViewWaiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* view_built;
    int applied;
    int woke;
};

static enum ToriRS_TaskStep
ViewWaiter_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct ViewWaiter* self = (struct ViewWaiter*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    while( ToriRS_Trigger_Primed(self->view_built) )
        PT_TASK_AWAIT_TRIGGER(self->view_built);
    self->woke = self->task.woke;
    self->applied = 1;
    PT_END(&self->pt);
}

static void
ViewWaiter_Free(struct ToriRS_Task* base)
{
    (void)base;
}

static struct ToriRS_TaskVTable k_view_waiter_vtable = { .step = ViewWaiter_Step, .free = ViewWaiter_Free };

static void
view_waiter_add(
    struct ViewWaiter* w,
    struct TaskRunner* parallel,
    struct ToriRS_Trigger* view_built)
{
    memset(w, 0, sizeof(*w));
    w->task.vtable = &k_view_waiter_vtable;
    strcpy(w->task.name, "ViewWaiter");
    w->view_built = view_built;
    PT_INIT(&w->pt);
    ToriRS_TaskQueue_Add(parallel->queue, &w->task);
}

static void
test_the_rebuild_trigger(void)
{
    struct TaskRunner parallel;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger view_built = { 0 };
    struct ViewWaiter w;

    printf("TEST: the view's built trigger, wakes its waiters at the commit or ABANDONED at a cancel\n");
    runner_init(&parallel, &px, TASK_RUNNER_ROLE_PARALLEL);
    ToriRS_Trigger_Init(&view_built, "view 0 built");

    /* The job primes at its start and its owner commits: the fire, then the
     * job's end. */
    {
        struct ToriRS_TriggerOwner job = { 0 };

        ToriRS_TriggerOwner_Init(&job, TORIRS_OWNER_JOB, "the world job");
        ToriRS_Trigger_Prime(&view_built, &job);
        view_waiter_add(&w, &parallel, &view_built);
        CHECK(pump(&parallel) == TASK_RUNNER_WAITING);
        CHECK(w.task.parked);
        {
            char chain[512];
            CHECK(ToriRS_TaskChainFormat(&w.task, chain, sizeof(chain)) == TORIRS_CHAIN_JOB);
            CHECK(strstr(chain, "the world job") != NULL);
        }
        /* The commit. */
        ToriRS_Trigger_Fire(&view_built);
        ToriRS_TriggerOwner_End(&job, 1);
        CHECK(pump(&parallel) == TASK_RUNNER_IDLE);
        CHECK(w.applied);

        /* A cancelled job: its end abandons, the waiter goes on against the
         * old scene. */
        ToriRS_TriggerOwner_Init(&job, TORIRS_OWNER_JOB, "the world job");
        ToriRS_Trigger_Prime(&view_built, &job);
        view_waiter_add(&w, &parallel, &view_built);
        CHECK(pump(&parallel) == TASK_RUNNER_WAITING);
        ToriRS_TriggerOwner_End(&job, 0);
        CHECK(pump(&parallel) == TASK_RUNNER_IDLE);
        CHECK(w.applied);
        CHECK(w.woke == TORIRS_WAKE_ABANDONED);
    }

    runner_free(&parallel);
}

/* --- 11. a child's park is its parent's ------------------------------------- */

struct Parent
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* trigger;
    int* done_out;
    int* child_woke_out;
};

static enum ToriRS_TaskStep
Parent_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Parent* self = (struct Parent*)base;
    PT_BEGIN(&self->pt);
    {
        struct Sub* child = calloc(1, sizeof(*child));
        assert(child);
        sub_init(child, "child", self->trigger);
        child->task.vtable = &k_sibling_vtable;
        child->woke_out = self->child_woke_out;
        self->pt.user = &child->task;
    }
    PT_TASK_AWAITSELF(self->pt.user);
    *self->done_out = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_parent_vtable = { .step = Parent_Step, .free = task_free_libc };

static void
test_a_childs_park_is_the_parents(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner owner = { 0 };
    struct Parent* parent = calloc(1, sizeof(*parent));
    int done = 0;
    int child_woke = -1;

    printf("TEST: a child run inline that parks parks its parent, and learns how the wait ended\n");
    assert(parent);
    runner_init(&runner, &px, TASK_RUNNER_ROLE_MAIN);
    ToriRS_Trigger_Init(&trigger, "what the child waits on");
    ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the outside");
    ToriRS_Trigger_Prime(&trigger, &owner);
    parent->task.vtable = &k_parent_vtable;
    strcpy(parent->task.name, "parent");
    parent->trigger = &trigger;
    parent->done_out = &done;
    parent->child_woke_out = &child_woke;
    PT_INIT(&parent->pt);
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);
    CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_PROGRESSED);
    CHECK(parent->task.parked);
    CHECK(ToriRS_Trigger_Subscribers(&trigger) == 1);
    CHECK(trigger.subs == &parent->task);
    CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_WAITING);
    ToriRS_TriggerOwner_End(&owner, 0);
    CHECK(parent->task.woke == TORIRS_WAKE_ABANDONED);
    /* The parent is freed when it ends: read through what it set. */
    CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_IDLE);
    CHECK(done == 1);
    CHECK(child_woke == TORIRS_WAKE_ABANDONED);
    CHECK(runner.queue->head == NULL);
    runner_free(&runner);
}

/* A child run inline that the queue never sees: when its parent is freed
 * mid-await -- a queue freed whole at client exit, with the parent parked on
 * the child's behalf -- the child is freed with it, or every block it holds is
 * left for ToriMem's end report (and its owner's triggers never end). */
static int g_inline_child_frees;

static void
inline_child_free(struct ToriRS_Task* task)
{
    g_inline_child_frees++;
    free(task);
}

static struct ToriRS_TaskVTable k_inline_child_vtable = { .step = Sub_Step, .free = inline_child_free };

struct InlineParent
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* trigger;
    int nested;
};

static enum ToriRS_TaskStep
InlineParent_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass);

static struct ToriRS_TaskVTable k_inline_parent_vtable = { .step = InlineParent_Step, .free = task_free_libc };

static struct ToriRS_Task*
new_inline_child(struct ToriRS_Trigger* trigger, int nested)
{
    if( nested )
    {
        /* A parent that is itself awaited inline: the chain is freed whole. */
        struct InlineParent* p = calloc(1, sizeof(*p));

        assert(p);
        p->task.vtable = &k_inline_parent_vtable;
        strcpy(p->task.name, "inline middle");
        p->trigger = trigger;
        PT_INIT(&p->pt);
        return &p->task;
    }
    {
        struct Sub* child = calloc(1, sizeof(*child));

        assert(child);
        sub_init(child, "inline child", trigger);
        child->task.vtable = &k_inline_child_vtable;
        return &child->task;
    }
}

static enum ToriRS_TaskStep
InlineParent_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct InlineParent* self = (struct InlineParent*)base;
    PT_BEGIN(&self->pt);
    PT_TASK_AWAITSELF(new_inline_child(self->trigger, self->nested));
    PT_END(&self->pt);
}

static void
test_a_freed_parent_frees_its_inline_child(void)
{
    printf("TEST: a parent freed mid-await (a queue freed whole) frees the child it ran inline, nested "
           "ones too\n");
    for( int nested = 0; nested < 2; nested++ )
    {
        struct TaskRunner runner;
        struct PlatformX_IO px = { 0 };
        struct ToriRS_Trigger trigger = { 0 };
        struct ToriRS_TriggerOwner owner = { 0 };
        struct InlineParent* parent = calloc(1, sizeof(*parent));

        assert(parent);
        g_inline_child_frees = 0;
        runner_init(&runner, &px, TASK_RUNNER_ROLE_MAIN);
        ToriRS_Trigger_Init(&trigger, "what the child waits on");
        ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the outside");
        ToriRS_Trigger_Prime(&trigger, &owner);
        parent->task.vtable = &k_inline_parent_vtable;
        strcpy(parent->task.name, "inline parent");
        parent->trigger = &trigger;
        parent->nested = nested;
        PT_INIT(&parent->pt);
        ToriRS_TaskQueue_Add(runner.queue, &parent->task);
        CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_PROGRESSED);
        CHECK(parent->task.parked);
        CHECK(g_inline_child_frees == 0);
        /* The client exits with the parent still waiting. */
        runner_free(&runner);
        if( g_inline_child_frees != 1 )
            fprintf(stderr, "FAIL: nested=%d: the inline child was freed %d time(s)\n", nested,
                    g_inline_child_frees);
        CHECK(g_inline_child_frees == 1);
        /* Nothing is left parked on what the child waited on. */
        CHECK(ToriRS_Trigger_Subscribers(&trigger) == 0);
        ToriRS_TriggerOwner_End(&owner, 0);
    }
    /* An await that ends frees its child once, as before. */
    {
        struct TaskRunner runner;
        struct PlatformX_IO px = { 0 };
        struct ToriRS_Trigger trigger = { 0 };
        struct ToriRS_TriggerOwner owner = { 0 };
        struct InlineParent* parent = calloc(1, sizeof(*parent));

        assert(parent);
        g_inline_child_frees = 0;
        runner_init(&runner, &px, TASK_RUNNER_ROLE_MAIN);
        ToriRS_Trigger_Init(&trigger, "what the child waits on");
        ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the outside");
        ToriRS_Trigger_Prime(&trigger, &owner);
        parent->task.vtable = &k_inline_parent_vtable;
        strcpy(parent->task.name, "inline parent");
        parent->trigger = &trigger;
        PT_INIT(&parent->pt);
        ToriRS_TaskQueue_Add(runner.queue, &parent->task);
        CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_PROGRESSED);
        ToriRS_Trigger_Fire(&trigger);
        CHECK(TaskRunner_Step(&runner) == TASK_RUNNER_IDLE);
        CHECK(g_inline_child_frees == 1);
        runner_free(&runner);
        CHECK(g_inline_child_frees == 1);
        ToriRS_TriggerOwner_End(&owner, 0);
    }
}

/* --- 12. the chain bottoms out ----------------------------------------------- */

struct Reader
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
};

static enum ToriRS_TaskStep
Reader_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Reader* self = (struct Reader*)base;
    PT_BEGIN(&self->pt);
    ToriRS_IO_QueueFileRead(pass->door, &self->ask, "never");
    PT_TASK_AWAIT_READ(&self->ask);
    PT_END(&self->pt);
}

static void
reader_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Reader*)task)->ask, task->completed);
    free(task);
}

static struct ToriRS_TaskVTable k_reader_vtable = { .step = Reader_Step, .free = reader_free };

static void
test_the_chain_bottoms_out_in_a_read(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct Reader* reader = calloc(1, sizeof(*reader));
    struct EndWaiter* waiter = calloc(1, sizeof(*waiter));
    char chain[512];

    printf("TEST: the chain of a task waiting on a reader's end bottoms out in the read\n");
    assert(reader && waiter);
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    reader->task.vtable = &k_reader_vtable;
    strcpy(reader->task.name, "reader");
    PT_INIT(&reader->pt);
    waiter->task.vtable = &k_end_waiter_vtable;
    strcpy(waiter->task.name, "after the reader");
    waiter->other = &reader->task;
    PT_INIT(&waiter->pt);
    ToriRS_TaskQueue_Add(runner.queue, &reader->task);
    ToriRS_TaskQueue_Add(runner.queue, &waiter->task);
    CHECK(pump(&runner) == TASK_RUNNER_WAITING);
    CHECK(ToriRS_TaskChainFormat(&waiter->task, chain, sizeof(chain)) == TORIRS_CHAIN_READ);
    CHECK(strstr(chain, "after the reader") && strstr(chain, "reader (reading)"));
    CHECK(TaskRunner_PrintParked(&runner, stdout) == 2);
    runner_free(&runner);
}

/* --- 12b. a long chain is a chain, not a loop --------------------------------- */

/*
 * `n` tasks in a line behind one reader, each waiting on the end of the one
 * before it (the turn behind an earlier task, n deep): every wait is on a
 * primed trigger whose owner is alive, and the line bottoms out in a read.
 * Nothing about its length makes it a loop. Returns the chain's end for the
 * last task; the tasks are left on `runner`.
 */
static int
long_chain(
    struct TaskRunner* runner,
    int n,
    char* chain,
    size_t chain_size)
{
    struct Reader* reader = calloc(1, sizeof(*reader));
    struct ToriRS_Task* prev;
    struct ToriRS_Task* last = NULL;

    assert(reader);
    reader->task.vtable = &k_reader_vtable;
    strcpy(reader->task.name, "reader");
    PT_INIT(&reader->pt);
    ToriRS_TaskQueue_Add(runner->queue, &reader->task);
    prev = &reader->task;
    for( int i = 0; i < n; i++ )
    {
        struct EndWaiter* w = calloc(1, sizeof(*w));

        assert(w);
        w->task.vtable = &k_end_waiter_vtable;
        snprintf(w->task.name, sizeof(w->task.name), "turn%d", i);
        w->other = prev;
        PT_INIT(&w->pt);
        ToriRS_TaskQueue_Add(runner->queue, &w->task);
        prev = &w->task;
        last = &w->task;
    }
    CHECK(pump(runner) == TASK_RUNNER_WAITING);
    CHECK(last->parked);
    return ToriRS_TaskChainFormat(last, chain, chain_size);
}

/* Parks 5000 tasks in one line: each wait walks the owners behind it. */
static void
park_a_line_of_5000(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    char chain[256];

    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    (void)long_chain(&runner, 5000, chain, sizeof(chain));
    _exit(0);
}

static void
test_a_long_chain_is_not_a_loop(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    char chain[512];
    char said[1024];

    printf("TEST: a line of 100 turns behind a read bottoms out in the read; 5000 park without a loop\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    /* What the strict audit (TaskRunner_PumpEnd) reads: UNSOUND here aborts
     * a TORIRS_QUEUE_CONTRACT_STRICT run over a state that is legitimate. */
    CHECK(long_chain(&runner, 100, chain, sizeof(chain)) == TORIRS_CHAIN_READ);
    CHECK(strstr(chain, "turn99") != NULL);
    /* The text is bounded by its buffer, not by refusing to look further. */
    CHECK(strlen(chain) < sizeof(chain));
    runner_free(&runner);
    /* A wait is refused as a loop only when it closes one. */
    CHECK(!dies_by_abort_saying(park_a_line_of_5000, said, sizeof(said)));
    CHECK(strstr(said, "closes a loop") == NULL);
    if( said[0] )
        fprintf(stderr, "  the line of 5000 said: %.200s\n", said);
}

/* --- 6b. a loop through a join's count ----------------------------------------
 *
 * A fan-out's parent parks on its count; each child ends the count by ending.
 * A child that waits on something the parent ends -- the parent's own end,
 * here, or a third task's end that waits on the parent -- can never end, and
 * neither can the parent: a loop, though one of its links is a count. Caught
 * when it is made, in either order (the parent parked first, or the child),
 * with the chain naming every task in it. */
struct CountLooper
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* queue;
    /* 0: the child waits on the parent's end. 1: it waits on `middle`'s,
     * which waits on the parent's. */
    int via_middle;
    /* Yield once before the join, so the child parks first. */
    int child_first;
    struct EndWaiter* middle;
    int pending;
};

static enum ToriRS_TaskStep
CountLooper_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct CountLooper* self = (struct CountLooper*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    {
        struct EndWaiter* child = calloc(1, sizeof(*child));

        assert(child);
        child->task.vtable = &k_end_waiter_vtable;
        strcpy(child->task.name, "loopchild");
        PT_INIT(&child->pt);
        if( self->via_middle )
        {
            self->middle = calloc(1, sizeof(*self->middle));
            assert(self->middle);
            self->middle->task.vtable = &k_end_waiter_vtable;
            strcpy(self->middle->task.name, "loopmiddle");
            PT_INIT(&self->middle->pt);
            self->middle->other = &self->task;
            ToriRS_TaskQueue_Add(self->queue, &self->middle->task);
            child->other = &self->middle->task;
        }
        else
            child->other = &self->task;
        ToriRS_TaskQueue_AddParallelPoolSubTask(self->queue, &child->task, &self->pending);
    }
    if( self->child_first )
        PT_YIELD(&self->pt);
    PT_TASK_JOIN(pending);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_count_looper_vtable = { .step = CountLooper_Step, .free = task_free_libc };

static void
count_loop(int via_middle, int child_first)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct CountLooper* parent = calloc(1, sizeof(*parent));

    assert(parent);
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    parent->task.vtable = &k_count_looper_vtable;
    strcpy(parent->task.name, "loopparent");
    parent->queue = runner.queue;
    parent->via_middle = via_middle;
    parent->child_first = child_first;
    PT_INIT(&parent->pt);
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);
    (void)pump(&runner);
    /* Every task parked and none can wake: that is the hang this must not
     * be. Say so, so a missed loop is told apart from a crash. */
    fprintf(stderr, "count_loop: no abort; parent parked=%d on=%d\n", parent->task.parked,
            parent->task.park.on);
    _exit(0);
}

static void
count_loop_parent_first(void)
{
    count_loop(0, 0);
}

static void
count_loop_child_first(void)
{
    count_loop(0, 1);
}

static void
count_loop_via_middle(void)
{
    count_loop(1, 0);
}

static void
count_loop_via_middle_child_first(void)
{
    count_loop(1, 1);
}

static void
test_a_loop_through_a_count_asserts(void)
{
    char said[1024];
    void (*cases[])(void) = { count_loop_parent_first, count_loop_child_first, count_loop_via_middle,
                              count_loop_via_middle_child_first };
    char const* names[] = { "parent first", "child first", "through a third task",
                            "through a third task, child first" };

    printf("TEST: a wait that closes a loop through a join's count aborts when it is made, printing the "
           "chain\n");
    for( int i = 0; i < 4; i++ )
    {
        int died = dies_by_abort_saying(cases[i], said, sizeof(said));

        if( !died || i == 3 )
            fprintf(stderr, "  %s: %.300s\n", names[i], said);
        CHECK(died);
        CHECK(strstr(said, "closes a loop") != NULL);
        CHECK(strstr(said, "loopparent") != NULL);
        CHECK(strstr(said, "loopchild") != NULL);
        if( i >= 2 )
            CHECK(strstr(said, "loopmiddle") != NULL);
    }
    /* A join whose child waits on something else is no loop: test_a_count_join. */
}

/* --- 6c. a loop through a child run inline ------------------------------------
 *
 * A parent awaiting a child INLINE (PT_TASK_AWAITSELF) is the task the queue
 * parks on the child's behalf; the child itself is never parked and never
 * queued. When the child owns a trigger (it primed it) and the chain from what
 * the parent parks on leads back to that trigger, nothing can ever fire it:
 * the child runs only when its parent is stepped, and its parent waits on the
 * chain. Here the child primes `held`, queues `inlineQ`, which waits on
 * `held`, and then waits on inlineQ's end: inlineParent -> inlineQ -> the
 * child, run inline by inlineParent. Caught when it is made, in either order
 * (the parent's park first, or inlineQ's), with every task in it named. */
struct InlineLoopChild
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_Trigger held;
    struct Sub* q;
    /* Yield once after queueing inlineQ, so inlineQ parks first. */
    int q_first;
};

static enum ToriRS_TaskStep
InlineLoopChild_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct InlineLoopChild* self = (struct InlineLoopChild*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    ToriRS_Trigger_Init(&self->held, "the child's commit");
    ToriRS_Trigger_Prime(&self->held, ToriRS_TaskOwner(&self->task));
    self->q = calloc(1, sizeof(*self->q));
    assert(self->q);
    sub_init(self->q, "inlineQ", &self->held);
    self->q->task.vtable = &k_sibling_vtable;
    ToriRS_TaskQueue_Add(self->queue, &self->q->task);
    if( self->q_first )
        PT_YIELD(&self->pt);
    TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, ToriRS_TaskEnded(&self->q->task));
    ToriRS_Trigger_Fire(&self->held);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_inline_loop_child_vtable = { .step = InlineLoopChild_Step,
                                                               .free = task_free_libc };

struct InlineLoopParent
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* queue;
    int q_first;
};

static struct ToriRS_Task*
new_inline_loop_child(struct InlineLoopParent* parent)
{
    struct InlineLoopChild* child = calloc(1, sizeof(*child));

    assert(child);
    child->task.vtable = &k_inline_loop_child_vtable;
    strcpy(child->task.name, "inlineChild");
    child->queue = parent->queue;
    child->q_first = parent->q_first;
    PT_INIT(&child->pt);
    return &child->task;
}

static enum ToriRS_TaskStep
InlineLoopParent_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct InlineLoopParent* self = (struct InlineLoopParent*)base;
    PT_BEGIN(&self->pt);
    PT_TASK_AWAITSELF(new_inline_loop_child(self));
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_inline_loop_parent_vtable = { .step = InlineLoopParent_Step,
                                                                .free = task_free_libc };

static void
inline_loop(int q_first)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct InlineLoopParent* parent = calloc(1, sizeof(*parent));

    assert(parent);
    runner_init(&runner, &px, TASK_RUNNER_ROLE_PARALLEL);
    parent->task.vtable = &k_inline_loop_parent_vtable;
    strcpy(parent->task.name, "inlineParent");
    parent->queue = runner.queue;
    parent->q_first = q_first;
    PT_INIT(&parent->pt);
    ToriRS_TaskQueue_Add(runner.queue, &parent->task);
    (void)pump(&runner);
    (void)pump(&runner);
    /* Both parked and neither can wake: the hang this must not be. */
    fprintf(stderr, "inline_loop: no abort; parent parked=%d, inlineQ parked=%d\n", parent->task.parked,
            runner.queue->head && runner.queue->head->next ? runner.queue->head->next->parked : -1);
    _exit(0);
}

static void
inline_loop_parent_parks_first(void)
{
    inline_loop(0);
}

static void
inline_loop_q_parks_first(void)
{
    inline_loop(1);
}

static void
test_a_loop_through_an_inline_child_asserts(void)
{
    char said[1024];
    void (*cases[])(void) = { inline_loop_parent_parks_first, inline_loop_q_parks_first };
    char const* names[] = { "the parent parks first", "the waiter on the child's trigger parks first" };

    printf("TEST: a wait whose chain leads to a trigger owned by a child run inline by the waiter aborts "
           "when it is made, printing the chain\n");
    for( int i = 0; i < 2; i++ )
    {
        int died = dies_by_abort_saying(cases[i], said, sizeof(said));

        fprintf(stderr, "  %s: %.400s\n", names[i], said);
        CHECK(died);
        CHECK(strstr(said, "closes a loop") != NULL);
        CHECK(strstr(said, "inlineParent") != NULL);
        CHECK(strstr(said, "inlineChild") != NULL);
        CHECK(strstr(said, "inlineQ") != NULL);
    }
}

/* --- 13. a task woken behind the walk still gets its turn -------------------- */

struct Clocked
{
    uint64_t now_us;
};

static uint64_t
clocked_now(void* ud)
{
    return ((struct Clocked*)ud)->now_us;
}

/* A sibling that spends the slice: it moves the clock past the deadline. */
struct Spender
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Clocked* clock;
    struct ToriRS_Trigger* gate;
};

static enum ToriRS_TaskStep
Spender_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Spender* self = (struct Spender*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    /* Its load first (a pump later), then the work that spends the slice. */
    while( ToriRS_Trigger_Primed(self->gate) )
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_ASSET, self->gate);
    self->clock->now_us += 5000;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_spender_vtable = { .step = Spender_Step, .free = task_free_libc };

/* Fans one spender out behind itself and joins it. */
struct Fanner
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_TaskQueue* queue;
    struct Clocked* clock;
    struct ToriRS_Trigger* gate;
    int pending;
    int* done;
};

static enum ToriRS_TaskStep
Fanner_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Fanner* self = (struct Fanner*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    {
        struct Spender* sp = calloc(1, sizeof(*sp));
        assert(sp);
        sp->task.vtable = &k_spender_vtable;
        strcpy(sp->task.name, "spender");
        sp->clock = self->clock;
        sp->gate = self->gate;
        PT_INIT(&sp->pt);
        ToriRS_TaskQueue_AddParallelPoolSubTask(self->queue, &sp->task, &self->pending);
    }
    PT_TASK_JOIN(pending);
    *self->done = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_fanner_vtable = { .step = Fanner_Step, .free = task_free_libc };

static void
test_a_task_woken_behind_the_walk_gets_its_turn(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct Clocked clock = { 0 };
    struct Fanner* f = calloc(1, sizeof(*f));
    struct ToriRS_Trigger gate = { 0 };
    struct ToriRS_TriggerOwner loader = { 0 };
    int done = 0;

    printf("TEST: a task a wake readies after the walk passed it gets its turn in that pump, the slice "
           "notwithstanding\n");
    assert(f);
    runner_init(&runner, &px, TASK_RUNNER_ROLE_BACKGROUND);
    TaskRunner_SetClock(&runner, clocked_now, &clock);
    f->task.vtable = &k_fanner_vtable;
    strcpy(f->task.name, "fanner");
    f->queue = runner.queue;
    f->clock = &clock;
    f->done = &done;
    f->gate = &gate;
    PT_INIT(&f->pt);
    ToriRS_Trigger_Init(&gate, "the spender's load");
    ToriRS_TriggerOwner_Init(&loader, TORIRS_OWNER_EXTERNAL, "the disk");
    ToriRS_Trigger_Prime(&gate, &loader);
    ToriRS_TaskQueue_Add(runner.queue, &f->task);
    /* Pump 1: the fanner fans out and parks on its join; the spender parks
     * on its load. */
    CHECK(TaskRunner_RunUntil(&runner, clock.now_us + 1000) == TASK_RUNNER_WAITING);
    CHECK(f->task.parked);
    /* Pump 2: the load lands; the spender runs, spends the slice and ends,
     * which readies the fanner after the walk has passed it. The pump owes
     * it its turn (PumpEnd asserts otherwise), and it ends in this pump. */
    ToriRS_Trigger_Fire(&gate);
    (void)TaskRunner_RunUntil(&runner, clock.now_us + 1000);
    CHECK(done == 1);
    CHECK(runner.queue->head == NULL);
    runner_free(&runner);
}

/* --- a parked script keeps the next script behind it on the main queue ------
 *
 * The bank crash (2026-11-20, `assert(node)` in CC_GETID): dropping an item on
 * the "+" tab sends the bank and the tab varbits back. The inv-transmit
 * dispatch ran bankmain_build (clientscript 276), whose tab-icon proc parked
 * loading proc 507. Before PR #155 the var-transmit dispatch queued behind it
 * then ran its own build, CC_DELETEALL'd the tab strip under the parked
 * script, and the resume found its dot component gone -- `.cc_getid` in proc
 * 508 asserted. The reference runs a script to its end before the next starts,
 * so a script parked on a load must keep every later script behind it --
 * through the parked CHILD as well. Every script is posted on the main queue
 * (TaskRunner_Post), a FIFO whose head alone runs: that is what keeps it. */

struct Dispatch
{
    struct ToriRS_Task task;
    struct pt pt;
    /* What its script parks on, or NULL: it runs straight through. */
    struct ToriRS_Trigger* load;
    int id;
    int* order;
    int* order_len;
};

static enum ToriRS_TaskStep
Dispatch_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Dispatch* self = (struct Dispatch*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    self->order[(*self->order_len)++] = self->id * 10 + 1;
    if( self->load )
    {
        struct Sub* script = calloc(1, sizeof(*script));
        assert(script);
        sub_init(script, "script", self->load);
        script->task.vtable = &k_sibling_vtable;
        script->while_primed = 1;
        self->pt.user = &script->task;
        PT_TASK_AWAITSELF(self->pt.user);
    }
    self->order[(*self->order_len)++] = self->id * 10 + 2;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_dispatch_vtable = { .step = Dispatch_Step, .free = task_free_libc };

static struct Dispatch*
dispatch_new(char const* name, struct ToriRS_Trigger* load, int id, int* order, int* order_len)
{
    struct Dispatch* d = calloc(1, sizeof(*d));
    assert(d);
    d->task.vtable = &k_dispatch_vtable;
    snprintf(d->task.name, sizeof(d->task.name), "%s", name);
    d->load = load;
    d->id = id;
    d->order = order;
    d->order_len = order_len;
    PT_INIT(&d->pt);
    return d;
}

static void
test_a_parked_script_keeps_the_next_script_behind_it(void)
{
    struct TaskRunner runner;
    struct PlatformX_IO px = { 0 };
    struct ToriRS_Trigger load = { 0 };
    struct ToriRS_TriggerOwner cache = { 0 };
    int order[8];
    int order_len = 0;
    struct Dispatch* inv;
    struct Dispatch* var;

    printf("TEST: a script parked on a load keeps the next one on the main queue waiting for its end\n");
    runner_init(&runner, &px, TASK_RUNNER_ROLE_MAIN);
    ToriRS_Trigger_Init(&load, "proc 507's load");
    ToriRS_TriggerOwner_Init(&cache, TORIRS_OWNER_EXTERNAL, "the cache");
    ToriRS_Trigger_Prime(&load, &cache);
    inv = dispatch_new("InvTransmitDispatch", &load, 1, order, &order_len);
    var = dispatch_new("VarTransmitDispatch", NULL, 2, order, &order_len);
    TaskRunner_Post(&runner, &inv->task);
    TaskRunner_Post(&runner, &var->task);

    CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_WAITING);
    /* The first script started and parked at the head; the second has not
     * started, and needs no wait of its own to be held. */
    CHECK(order_len == 1 && order[0] == 11);
    CHECK(TaskRunner_HeadParked(&runner));
    CHECK(runner.queue->head == &inv->task);
    CHECK(!var->task.parked);
    CHECK(var->task.ready.turn == 0);

    /* The load lands: the first ends, then the second runs. */
    ToriRS_Trigger_Fire(&load);
    CHECK(TaskRunner_SettleFrame(&runner) == TASK_RUNNER_IDLE);
    CHECK(order_len == 4);
    CHECK(order[0] == 11 && order[1] == 12 && order[2] == 21 && order[3] == 22);
    CHECK(runner.queue->head == NULL);
    runner_free(&runner);
    ToriRS_TriggerOwner_End(&cache, 0);
}

/* Waits for `wait`, if it has one, then says that it ran and fires its own. */
struct Link
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* wait;
    struct ToriRS_Trigger own;
    int* ran;
};

static enum ToriRS_TaskStep
Link_Step(struct ToriRS_Task* base, struct ToriRS_Pass* pass)
{
    struct Link* self = (struct Link*)base;
    (void)pass;
    PT_BEGIN(&self->pt);
    if( self->wait )
        TASK_AWAIT_TRIGGER(&self->task, &self->pt, TORIRS_TASK_WAIT_TRIGGER, self->wait);
    (*self->ran)++;
    ToriRS_Trigger_FireIfPrimed(&self->own);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_link_vtable = { .step = Link_Step, .free = task_free_libc };

static struct Link*
link_add(struct TaskRunner* runner, char const* name, struct Link* wait_for, int* ran)
{
    struct Link* t = calloc(1, sizeof(*t));

    assert(t);
    t->task.vtable = &k_link_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "%s", name);
    t->wait = wait_for ? &wait_for->own : NULL;
    t->ran = ran;
    ToriRS_Trigger_Init(&t->own, "a link's");
    ToriRS_Trigger_Prime(&t->own, ToriRS_TaskOwner(&t->task));
    PT_INIT(&t->pt);
    ToriRS_TaskQueue_Add(runner->queue, &t->task);
    return t;
}

/* The mark goes down the chain when the main head parks, and on when a marked task
 * parks or a trigger changes hands; it ends with the head's wait. */
static void
test_the_mark_of_what_is_waited_for(void)
{
    struct PlatformX_IO px = { 0 };
    struct TaskRunner main_queue;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct Link* first;
    struct Link* second;
    struct Link* later;
    struct Link* other;
    struct Link* load;
    int head_ran = 0;
    int load_ran = 0;
    int waited_ran = 0;
    int other_ran = 0;

    printf("TEST: what the main head waits for has the mark\n");
    runner_init(&main_queue, &px, TASK_RUNNER_ROLE_MAIN);
    runner_init(&parallel, &px, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&background, &px, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_TaskQueue_SetWaitedFor(main_queue.queue);
    ToriRS_TaskQueue_SetDeferred(background.queue);
    other = link_add(&background, "other", NULL, &other_ran);
    first = link_add(&background, "first", NULL, &waited_ran);
    second = link_add(&background, "second", first, &waited_ran);
    later = link_add(&background, "later", NULL, &waited_ran);
    /* The head waits for a load on the parallel queue, and that for the other two. */
    load = link_add(&parallel, "load", second, &load_ran);
    (void)pump(&parallel);
    (void)link_add(&main_queue, "head", load, &head_ran);

    /* `second` has not run, so it waits for nothing yet: the mark stops there. */
    (void)TaskRunner_SettleFrame(&main_queue);
    CHECK(ToriRS_TaskWaited(&load->task));
    CHECK(ToriRS_TaskWaited(&second->task));
    CHECK(!ToriRS_TaskWaited(&first->task));
    CHECK(TaskRunner_WaitedReady(&background) == &second->task);
    /* It parks, and what it waits for has the mark; that ends, and it does. */
    CHECK(TaskRunner_RunWaited(&background));
    CHECK(waited_ran == 2);
    CHECK(other_ran == 0);
    CHECK(head_ran == 0);

    /* The head goes on: nobody is waited for. */
    (void)pump(&parallel);
    (void)TaskRunner_SettleFrame(&main_queue);
    CHECK(head_ran == 1);
    CHECK(g_triggers.waited == 0u);
    CHECK(!ToriRS_TaskWaited(&later->task));

    /* A trigger that changes hands takes the mark to who has it now. */
    first = link_add(&background, "holder", NULL, &waited_ran);
    load = link_add(&parallel, "load again", first, &load_ran);
    (void)pump(&parallel);
    (void)link_add(&main_queue, "head again", load, &head_ran);
    (void)TaskRunner_SettleFrame(&main_queue);
    CHECK(ToriRS_TaskWaited(&first->task));
    CHECK(!ToriRS_TaskWaited(&other->task));
    ToriRS_Trigger_Pass(&first->own, ToriRS_TaskOwner(&other->task));
    CHECK(ToriRS_TaskWaited(&other->task));
    /* Without a clock and with nothing beside it, and the pass of everybody runs it
     * before the older ones. */
    CHECK(TaskRunner_WaitedReady(&background) == &other->task);
    ToriRS_Trigger_Pass(&first->own, ToriRS_TaskOwner(&first->task));
    (void)TaskRunner_RunUntil(&background, 0);
    CHECK(waited_ran == 4 && other_ran == 1);
    (void)pump(&parallel);
    (void)TaskRunner_SettleFrame(&main_queue);
    CHECK(head_ran == 2 && g_triggers.waited == 0u);
    CHECK(!background.queue->head && !main_queue.queue->head && load_ran == 2);
    runner_free(&main_queue);
    runner_free(&parallel);
    runner_free(&background);
}

int
main(void)
{
    test_prime_await_fire();
    test_an_unprimed_trigger_cannot_be_awaited();
    test_the_owner_ending_abandons();
    test_priming_again();
    test_passing_it_on();
    test_loops_assert_with_the_chain();
    test_a_count_join();
    test_cycle_waits();
    test_the_rebuild_trigger();
    test_a_childs_park_is_the_parents();
    test_a_freed_parent_frees_its_inline_child();
    test_the_chain_bottoms_out_in_a_read();
    test_a_long_chain_is_not_a_loop();
    test_a_loop_through_a_count_asserts();
    test_a_loop_through_an_inline_child_asserts();
    test_a_task_woken_behind_the_walk_gets_its_turn();
    test_a_parked_script_keeps_the_next_script_behind_it();
    test_the_mark_of_what_is_waited_for();
    if( g_failures )
    {
        printf("task_trigger_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("task_trigger_test: all passed\n");
    return 0;
}
