/*
 * The deferred queue's own rules (task_runner.h): what a sliced pump does
 * with a task that stops of its own accord.
 *
 * Pins:
 *
 *   1. A task that stops for its slice of its own accord (SPENT with time
 *      left -- the world stage's "wait a frame") waits for the next pump; the
 *      other tasks go round to their end in this one.
 *
 *   make -C src test-task-deferred
 */
#include "asyncio.h"
#include "task_runner.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEST_CHECK(cond)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                     \
            abort();                                                                               \
        }                                                                                          \
    } while( 0 )

/* ---- a platform that answers every read it is handed, at once ----------- */

struct PlatformX_IO
{
    int process_calls;
};

/* The mark an answered item carries. */
#define ANSWERED 4242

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
    for( int i = 0; i < io->active_count; i++ )
    {
        assert(io->active[i]->pending == 0);
        io->active[i]->error_code = ANSWERED;
    }
    ToriRS_IOBatch_Reset(io);
    return 0;
}

static uint64_t g_now_us;

static uint64_t
fake_now(void* ud)
{
    (void)ud;
    return g_now_us;
}

static void
task_free_libc(struct ToriRS_Task* task)
{
    free(task);
}

/* ---- the queues, as App_Init makes them ----------------------------------- */

struct Queues
{
    struct PlatformX_IO px;
    struct TaskRunner main;
    struct TaskRunner parallel;
    struct TaskRunner deferred;
};

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int parallel,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = (Platform_IO*)px;
    runner->parallel = parallel;
    runner->role = role;
    TaskRunner_SetClock(runner, fake_now, NULL);
}

static void
queues_init(struct Queues* q)
{
    memset(q, 0, sizeof(*q));
    runner_init(&q->main, &q->px, 0, TASK_RUNNER_ROLE_MAIN);
    runner_init(&q->parallel, &q->px, 1, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&q->deferred, &q->px, 1, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_TaskQueue_SetChildren(q->main.queue, q->parallel.queue);
    ToriRS_TaskQueue_SetDeferred(q->deferred.queue);
}

static void
queues_free(struct Queues* q)
{
    ToriRS_TaskQueue_Free(q->deferred.queue);
    ToriRS_TaskQueue_Free(q->parallel.queue);
    ToriRS_TaskQueue_Free(q->main.queue);
    ToriRS_IOBatch_Free(q->deferred.io);
    ToriRS_IOBatch_Free(q->parallel.io);
    ToriRS_IOBatch_Free(q->main.io);
}

/* ---- tasks ---------------------------------------------------------------- */

/* A decode: yields `units` times, then ends. */
struct Decode
{
    struct ToriRS_Task task;
    struct pt pt;
    int units;
    int done;
};

static int
Decode_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Decode* self = (struct Decode*)base;

    (void)io;
    PT_BEGIN(&self->pt);
    while( self->done < self->units )
    {
        self->done++;
        PT_YIELD(&self->pt);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_decode_vtable = { .run = Decode_Run, .free = task_free_libc };

static struct Decode*
new_decode(int units)
{
    struct Decode* d = calloc(1, sizeof(*d));

    assert(d);
    d->task.vtable = &k_decode_vtable;
    snprintf(d->task.name, sizeof(d->task.name), "Decode");
    d->units = units;
    PT_INIT(&d->pt);
    return d;
}

/* ---- 1: a task that stops of its own accord ends no one else's round ------ */

/* Stops for its slice on every turn without the clock asking (the world
 * stage's "wait a frame"), `turns` times, then ends. */
struct Waiting
{
    struct ToriRS_Task task;
    struct pt pt;
    int turns;
    int ran;
};

static int
Waiting_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Waiting* self = (struct Waiting*)base;

    (void)io;
    PT_BEGIN(&self->pt);
    while( ++self->ran < self->turns )
    {
        self->task.spent = 1;
        PT_YIELD(&self->pt);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_waiting_vtable = { .run = Waiting_Run, .free = task_free_libc };

static void
test_own_accord_spent(void)
{
    struct Queues q;
    struct Waiting* waiting = calloc(1, sizeof(*waiting));
    struct Decode* worker = new_decode(5);

    assert(waiting);
    queues_init(&q);
    waiting->task.vtable = &k_waiting_vtable;
    snprintf(waiting->task.name, sizeof(waiting->task.name), "Waiting");
    waiting->turns = 3;
    PT_INIT(&waiting->pt);
    ToriRS_TaskQueue_Add(q.deferred.queue, &waiting->task);
    ToriRS_TaskQueue_Add(q.deferred.queue, &worker->task);
    /* One pump with time to spare: the waiting task has its one turn, the
     * worker goes round to its end. */
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, g_now_us + 1000000) == TASK_RUNNER_SPENT);
    TEST_CHECK(waiting->ran == 1);
    TEST_CHECK(q.deferred.queue->head == &waiting->task && waiting->task.next == NULL);
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, g_now_us + 1000000) == TASK_RUNNER_SPENT);
    TEST_CHECK(waiting->ran == 2);
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, g_now_us + 1000000) == TASK_RUNNER_IDLE);
    queues_free(&q);
    printf("  a task that stops for its slice of its own accord waits a pump; the rest go round\n");
}

int
main(void)
{
    g_now_us = 1000;
    printf("task_deferred_test\n");
    test_own_accord_spent();
    printf("task_deferred_test: OK\n");
    return 0;
}
