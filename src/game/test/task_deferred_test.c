/*
 * The later queue's own rules (task_runner.h): what a sliced pump does
 * with a task that stops of its own accord.
 *
 * Pins:
 *
 *   1. A task that stops for its slice of its own accord (SPENT with time
 *      left -- the world stage's "wait a frame") waits for the next pump; the
 *      other tasks go round to their end in this one.
 *   3. A promoted job's tree (TaskRunner_RunTree): only the tasks under a
 *      root counted on the job run; other deferred work is left alone.
 *   4. The web's landed step (TaskRunner_StepLanded): only the later-queue
 *      tasks whose own reads have landed take a step.
 *   6. WAITED FOR (task_trigger.h): a main-queue task parked on a table load
 *      whose loader joined a heavy half on the later queue puts the mark on
 *      each of them; running those that have it (TaskRunner_RunWaited) lands the
 *      load, and an unrelated later-queue task is not stepped. When the main queue
 *      goes on nobody has the mark.
 *   5. The later-queue pass's load pump (TaskRunner::idle): a task a landed
 *      load readied steps on in the same pump only while the slice lasts.
 *   2. What a wait may be on (task_runner_check_park): a main- or
 *      load-queue task waiting on a cycle, or a main-queue task waiting
 *      on a trigger a later task owns, is a named abort (child processes);
 *      a later-queue task may wait on either.
 *
 *   make -C src test-task-deferred
 */
#include "task/asyncio.h"
#include "engine/asset_load_task.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "task/task_runner.h"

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
    /* Async mode: Process leaves each item pending here, and land_all()
     * answers them later (a browser's executor). */
    int async;
    struct ToriRS_IOItem* wire[16];
    int wire_count;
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
    struct ToriRS_IODoor* door)
{
    px->process_calls++;
    for( int i = 0; i < door->active_count; i++ )
    {
        assert(door->active[i]->pending == 0);
        if( px->async )
        {
            assert(px->wire_count < 16);
            door->active[i]->pending = 1;
            px->wire[px->wire_count++] = door->active[i];
        }
        else
            door->active[i]->error_code = ANSWERED;
    }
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
    /* The three are one runner, as the App's are: one trigger state. */
    struct ToriRS_TriggerState triggers;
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
    runner->pass = ToriRS_Pass_New();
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
    runner_init(&q->parallel, &q->px, 1, TASK_RUNNER_ROLE_LOAD);
    runner_init(&q->deferred, &q->px, 1, TASK_RUNNER_ROLE_LATER);
    ToriRS_TaskQueue_SetTriggers(q->main.queue, &q->triggers);
    ToriRS_TaskQueue_SetTriggers(q->parallel.queue, &q->triggers);
    ToriRS_TaskQueue_SetTriggers(q->deferred.queue, &q->triggers);
    ToriRS_TaskQueue_SetChildren(q->main.queue, q->parallel.queue);
    ToriRS_TaskQueue_SetLater(q->deferred.queue);
}

static void
queues_free(struct Queues* q)
{
    ToriRS_TaskQueue_Free(q->deferred.queue);
    ToriRS_TaskQueue_Free(q->parallel.queue);
    ToriRS_TaskQueue_Free(q->main.queue);
    ToriRS_Pass_Free(q->deferred.pass);
    ToriRS_Pass_Free(q->parallel.pass);
    ToriRS_Pass_Free(q->main.pass);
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

static enum ToriRS_TaskStep
Decode_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Decode* self = (struct Decode*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    while( self->done < self->units )
    {
        self->done++;
        PT_YIELD(&self->pt);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_decode_vtable = { .step = Decode_Step, .free = task_free_libc };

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

static enum ToriRS_TaskStep
Waiting_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Waiting* self = (struct Waiting*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    while( ++self->ran < self->turns )
        TASK_YIELD_PUMP(self);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_waiting_vtable = { .step = Waiting_Step, .free = task_free_libc };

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

/* ---- 3: one tree of work (TaskRunner_RunTree) ----------------------------- */

/* A root that fans out `children` decodes with Task_Spawn and joins them. */
struct Root
{
    struct ToriRS_Task task;
    struct pt pt;
    int pending;
    int children;
};

static enum ToriRS_TaskStep
Root_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Root* self = (struct Root*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    for( int i = 0; i < self->children; i++ )
        (void)Task_Spawn(&self->task, &new_decode(3)->task, &self->pending);
    TASK_AWAIT_TASKS(self, self->pending);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_root_vtable = { .step = Root_Step, .free = task_free_libc };

static int
in_job(
    void* ud,
    struct ToriRS_Task const* task)
{
    int const* job_join = ud;

    while( task->join_parent )
        task = task->join_parent;
    return task->join == job_join;
}

static void
test_run_tree(void)
{
    struct Queues q;
    struct Root* root = calloc(1, sizeof(*root));
    struct Decode* other = new_decode(50);
    int job_join = 0;

    assert(root);
    queues_init(&q);
    ToriRS_TaskQueue_SetChildren(q.deferred.queue, q.deferred.queue);
    root->task.vtable = &k_root_vtable;
    snprintf(root->task.name, sizeof(root->task.name), "Root");
    root->children = 3;
    PT_INIT(&root->pt);
    ToriRS_TaskQueue_Add(q.deferred.queue, &other->task);
    (void)ToriRS_TaskQueue_AddParallelPoolSubTask(q.deferred.queue, &root->task, &job_join);
    TEST_CHECK(job_join == 1);
    (void)TaskRunner_RunTree(&q.deferred, in_job, &job_join, &job_join);
    TEST_CHECK(job_join == 0);
    TEST_CHECK(other->done == 0);
    TEST_CHECK(q.deferred.queue->head == &other->task && other->task.next == NULL);
    queues_free(&q);
    printf("  a promoted job runs its own tree to its end and leaves other deferred work alone\n");
}

/* ---- 4: the landed step (TaskRunner_StepLanded) --------------------------- */

/* Reads one item, then takes it up and ends. */
struct Reader
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    int took;
};

static enum ToriRS_TaskStep
Reader_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Reader* self = (struct Reader*)base;

    PT_BEGIN(&self->pt);
    ToriRS_IO_QueueCache(pass->door, &self->ask, 0, 2, 7, 0);
    TASK_AWAIT_READ(self, &self->ask);
    self->took = 1;
    ToriRS_IO_ClearItem(&self->ask.item);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_reader_vtable = { .step = Reader_Step, .free = task_free_libc };

static void
land_all(struct PlatformX_IO* px)
{
    for( int i = 0; i < px->wire_count; i++ )
    {
        px->wire[i]->error_code = ANSWERED;
        px->wire[i]->pending = 0;
    }
    px->wire_count = 0;
}

static void
test_step_landed(void)
{
    struct Queues q;
    struct Reader* reader = calloc(1, sizeof(*reader));
    struct Decode* busy = new_decode(50);
    int busy_before;

    assert(reader);
    queues_init(&q);
    q.px.async = 1;
    reader->task.vtable = &k_reader_vtable;
    snprintf(reader->task.name, sizeof(reader->task.name), "Reader");
    PT_INIT(&reader->pt);
    ToriRS_TaskQueue_Add(q.deferred.queue, &reader->task);
    ToriRS_TaskQueue_Add(q.deferred.queue, &busy->task);
    /* The frame's slice, already up: each runs once; the read goes out. */
    (void)TaskRunner_RunUntil(&q.deferred, g_now_us);
    TEST_CHECK(q.px.wire_count == 1);
    TEST_CHECK(!TaskRunner_HasLanded(&q.deferred));
    busy_before = busy->done;
    /* Between frames, nothing landed: nothing runs. */
    (void)TaskRunner_StepLanded(&q.deferred, g_now_us);
    TEST_CHECK(busy->done == busy_before);
    TEST_CHECK(!reader->took);
    /* The read lands: only the reader takes its step. */
    land_all(&q.px);
    TEST_CHECK(!TaskRunner_HasLanded(&q.deferred));
    ToriRS_IO_Settle(q.deferred.pass->door);
    TEST_CHECK(TaskRunner_HasLanded(&q.deferred));
    (void)TaskRunner_StepLanded(&q.deferred, g_now_us);
    TEST_CHECK(busy->done == busy_before);
    TEST_CHECK(q.deferred.queue->head == &busy->task && busy->task.next == NULL);
    queues_free(&q);
    printf("  between frames only the later-queue tasks whose reads landed take a step\n");
}


/* ---- 5: the later-queue pass's idle hook stays inside the slice -------------- */

/* Parks on a count until `*gate` drops to 0 (as a continuation parks on its
 * load), then takes `after` steps. */
struct Gated
{
    struct ToriRS_Task task;
    struct pt pt;
    int* gate;
    int after;
    int steps;
};

static enum ToriRS_TaskStep
Gated_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Gated* self = (struct Gated*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASKS(self, *self->gate);
    while( self->steps < self->after )
    {
        self->steps++;
        PT_YIELD(&self->pt);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_gated_vtable = { .step = Gated_Step, .free = task_free_libc };

static struct Gated*
new_gated(
    int* gate,
    int after)
{
    struct Gated* t = calloc(1, sizeof(*t));

    assert(t);
    t->task.vtable = &k_gated_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "Gated");
    t->gate = gate;
    t->after = after;
    PT_INIT(&t->pt);
    return t;
}

/* The hook: "the load-queue pump landed the load" -- drop the gate, once; the
 * clock moves by `cost` as the pump takes its time. */
struct IdleHook
{
    /* The runner the task waiting on the gate parked in. */
    struct ToriRS_TriggerState* triggers;
    int* gate;
    int calls;
    uint64_t cost;
};

static int
idle_hook(void* ud)
{
    struct IdleHook* h = ud;

    h->calls++;
    g_now_us += h->cost;
    if( *h->gate <= 0 )
        return 0;
    *h->gate = 0;
    ToriRS_CountDropped(h->triggers, h->gate);
    return 1;
}

static void
test_idle_hook_within_slice(void)
{
    /* Time left after the hook: the woken task steps on in the same pump,
     * and a busy task that already had its turn steps only while the slice
     * lasts. */
    for( int spent = 0; spent < 2; spent++ )
    {
        struct Queues q;
        int gate = 1;
        struct Gated* woken = new_gated(&gate, 3);
        struct IdleHook hook = { NULL, &gate, 0, spent ? 5000u : 10u };
        enum TaskRunnerStat stat;

        queues_init(&q);
        hook.triggers = &q.triggers;
        ToriRS_TaskQueue_Add(q.deferred.queue, &woken->task);
        q.deferred.idle = idle_hook;
        q.deferred.idle_ud = &hook;
        stat = TaskRunner_RunUntil(&q.deferred, g_now_us + 1000);
        q.deferred.idle = NULL;
        TEST_CHECK(hook.calls == 1);
        if( !spent )
        {
            /* Woken with 990 us left: it runs to its end in this pump. */
            TEST_CHECK(stat == TASK_RUNNER_IDLE);
            TEST_CHECK(q.deferred.queue->head == NULL);
        }
        else
        {
            /* The hook took the slice: the woken task, which had its turn,
             * is not stepped again past the deadline. */
            TEST_CHECK(q.deferred.queue->head == &woken->task);
            TEST_CHECK(woken->steps == 0);
            TEST_CHECK(stat == TASK_RUNNER_SPENT || stat == TASK_RUNNER_WAITING);
            /* The next frame's pump gives it its step. */
            (void)TaskRunner_RunUntil(&q.deferred, g_now_us);
            TEST_CHECK(woken->steps == 1);
        }
        queues_free(&q);
    }
    printf("  the later-queue pass's load pump: a woken task steps on only while the slice lasts\n");
}

/* Asks for one thing after another: parks `left` times. */
static enum ToriRS_TaskStep
Chained_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Gated* self = (struct Gated*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    for( ; self->steps < self->after; self->steps++ )
    {
        *self->gate = 1;
        TASK_AWAIT_TASKS(self, *self->gate);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_chained_vtable = { .step = Chained_Step, .free = task_free_libc };

/* A region asks for its locs a few at a time: one task, and as many rounds of the hook as
 * it takes, in one pump while there is time. */
static void
test_idle_hook_goes_on(void)
{
    struct Queues q;
    int gate = 0;
    struct Gated* chained = new_gated(&gate, 500);
    struct IdleHook hook = { NULL, &gate, 0, 0u };

    queues_init(&q);
    hook.triggers = &q.triggers;
    chained->task.vtable = &k_chained_vtable;
    ToriRS_TaskQueue_Add(q.deferred.queue, &chained->task);
    q.deferred.idle = idle_hook;
    q.deferred.idle_ud = &hook;
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, g_now_us + 1000) == TASK_RUNNER_IDLE);
    q.deferred.idle = NULL;
    TEST_CHECK(hook.calls == 500);
    TEST_CHECK(q.deferred.queue->head == NULL);
    queues_free(&q);
    printf("  the later-queue pass's load pump: 500 loads one after another end in one pump\n");
}


/* ---- 6: needed now: main -> table load -> loader -> deferred heavy half --- */

static struct TaskRunner* g_parallel_for_loads;
static struct TaskRunner* g_deferred_for_loads;
static int g_landed_key = -1;

/* The loader: spawns its heavy half (a 6-unit decode) on the later queue,
 * joins it, then says the key is here. */
struct HalfLoader
{
    struct ToriRS_Task task;
    struct pt pt;
    int id;
    int decoding;
};

static enum ToriRS_TaskStep
HalfLoader_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct HalfLoader* self = (struct HalfLoader*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    (void)Task_SpawnOn(&self->task, g_deferred_for_loads->queue, &new_decode(6)->task, &self->decoding);
    TASK_AWAIT_TASKS(self, self->decoding);
    g_landed_key = self->id;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_half_loader_vtable = { .step = HalfLoader_Step, .free = task_free_libc };

static bool
half_resident(
    void* data,
    struct AssetKey key)
{
    (void)data;
    return g_landed_key == key.id;
}

/* Of a provider only the queue its loads go on. */
static struct CacheProvider g_provider_for_loads;

static enum AssetStart
half_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    struct HalfLoader* loader = calloc(1, sizeof(*loader));
    struct AssetLoadTask* task = AssetLoadTask_New(assets, key, half_resident, data);

    assert(loader);
    loader->task.vtable = &k_half_loader_vtable;
    snprintf(loader->task.name, sizeof(loader->task.name), "HalfLoader");
    loader->id = key.id;
    PT_INIT(&loader->pt);
    g_provider_for_loads.asset_queue = g_parallel_for_loads->queue;
    return AssetLoadTask_Start(task, &loader->task, &g_provider_for_loads);
}

/* The main-queue head: awaits key 5 through the table. */
struct NeedsNow
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Assets* assets;
    int pending;
    int done;
};

static enum ToriRS_TaskStep
NeedsNow_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct NeedsNow* self = (struct NeedsNow*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    (void)Assets_Await(self->assets, AssetKey_Make(ASSET_KIND_MODEL, 5, 0), &self->pending);
    TASK_AWAIT_ASSETS(self, self->pending);
    self->done = 1;
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_needs_now_vtable = { .step = NeedsNow_Step, .free = task_free_libc };

static struct Assets* g_marked_assets;

static void
mark_counted(
    void* user,
    int const* count)
{
    struct Queues* const q = user;

    AssetLoadTask_MarkCounted(g_marked_assets, count, q->parallel.queue, q->deferred.queue);
}

static void
test_waited_for(void)
{
    struct Queues q;
    struct Assets* assets;
    struct AssetLoader loader = { half_start, half_resident, NULL };
    struct NeedsNow* head = calloc(1, sizeof(*head));
    struct Decode* unrelated = new_decode(50);
    struct Decode* later = new_decode(50);
    int steps = 0;
    long passes;

    assert(head);
    queues_init(&q);
    g_parallel_for_loads = &q.parallel;
    g_deferred_for_loads = &q.deferred;
    g_landed_key = -1;
    assets = Assets_New(&q.triggers);
    Assets_SetLoader(assets, ASSET_KIND_MODEL, &loader);
    g_marked_assets = assets;
    q.triggers.hooks = (struct ToriRS_WaitedHooks){ .counted = mark_counted, .user = &q };
    ToriRS_TaskQueue_SetWaitedFor(q.main.queue);
    head->task.vtable = &k_needs_now_vtable;
    snprintf(head->task.name, sizeof(head->task.name), "NeedsNow");
    head->assets = assets;
    PT_INIT(&head->pt);
    ToriRS_TaskQueue_Add(q.deferred.queue, &unrelated->task);
    ToriRS_TaskQueue_Add(q.main.queue, &head->task);
    /* The drain: the head parks on its load; the load queue runs the
     * loader, which parks on its deferred half. */
    (void)TaskRunner_Step(&q.main);
    TEST_CHECK(head->task.parked);
    (void)TaskRunner_PumpToStandstill(&q.parallel, 1000, &steps);
    TEST_CHECK(q.parallel.queue->head && q.parallel.queue->head->parked);
    /* The chain: head -> its count -> the table's key 5 -> the AssetLoad on
     * the load queue -> the loader's join -> the decode on the later
     * queue. Not the unrelated later-queue task. */
    TEST_CHECK(ToriRS_TaskWaited(q.parallel.queue->head));
    TEST_CHECK(q.deferred.queue->tail != &unrelated->task);
    TEST_CHECK(ToriRS_TaskWaited(q.deferred.queue->tail));
    TEST_CHECK(TaskRunner_WaitedReady(&q.deferred) == q.deferred.queue->tail);
    TEST_CHECK(!ToriRS_TaskWaited(&unrelated->task));
    /* Run with no clock, and nothing beside it. */
    passes = TaskRunner_PassesUnasked(&q.deferred);
    TEST_CHECK(TaskRunner_RunWaited(&q.deferred));
    TEST_CHECK(!TaskRunner_RunWaited(&q.deferred));
    /* No breach between frames either (TaskRunner_CheckBetweenFramesExit). */
    TEST_CHECK(TaskRunner_PassesUnasked(&q.deferred) == passes);
    TEST_CHECK(unrelated->done == 0);
    TEST_CHECK(q.deferred.queue->head == &unrelated->task && unrelated->task.next == NULL);
    (void)TaskRunner_PumpToStandstill(&q.parallel, 1000, &steps);
    TEST_CHECK(g_landed_key == 5);
    TEST_CHECK(q.parallel.queue->head == NULL);
    TEST_CHECK(!head->task.parked);
    /* The head goes on: what had the mark has it no more, one that is ready still
     * goes back among the others. */
    ToriRS_TaskQueue_Add(q.deferred.queue, &later->task);
    (void)TaskRunner_Step(&q.main);
    TEST_CHECK(q.main.queue->head == NULL);
    TEST_CHECK(q.triggers.waited == 0);
    TEST_CHECK(!TaskRunner_WaitedReady(&q.deferred));
    Assets_Close(assets);
    queues_free(&q);
    Assets_Free(assets);
    printf("  waited for: a main head's load's deferred half has the mark and is run alone\n");
}


/* ---- 2: what a wait may be on, in child processes ------------------------- */

/* Run `body` in a child; it must die by SIGABRT. */
static void
expect_abort(
    void (*body)(void),
    char const* what)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    fflush(stderr);
    pid = fork();
    TEST_CHECK(pid >= 0);
    if( pid == 0 )
    {
        /* The breach line is expected; keep the test's output clean. */
        (void)freopen("/dev/null", "w", stderr);
        body();
        _exit(0);
    }
    TEST_CHECK(waitpid(pid, &status, 0) == pid);
    TEST_CHECK(WIFSIGNALED(status));
    TEST_CHECK(WTERMSIG(status) == SIGABRT);
    printf("  aborts: %s\n", what);
}

struct CycleWaiter
{
    struct ToriRS_Task task;
    struct pt pt;
};

static struct ToriRS_Clock g_clock;

static enum ToriRS_TaskStep
CycleWaiter_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct CycleWaiter* self = (struct CycleWaiter*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_CYCLE(self, &g_clock, 5u);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_cycle_vtable = { .step = CycleWaiter_Step, .free = task_free_libc };

static struct CycleWaiter*
new_cycle_waiter(void)
{
    struct CycleWaiter* t = calloc(1, sizeof(*t));

    assert(t);
    t->task.vtable = &k_cycle_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "CycleWaiter");
    PT_INIT(&t->pt);
    return t;
}

static void
body_main_waits_on_a_cycle(void)
{
    struct Queues q;

    queues_init(&q);
    ToriRS_Clock_Init(&g_clock, "the test's cycle", 0);
    ToriRS_TaskQueue_Add(q.main.queue, &new_cycle_waiter()->task);
    (void)TaskRunner_Step(&q.main);
}

static void
body_parallel_waits_on_a_cycle(void)
{
    struct Queues q;

    queues_init(&q);
    ToriRS_Clock_Init(&g_clock, "the test's cycle", 0);
    ToriRS_TaskQueue_Add(q.parallel.queue, &new_cycle_waiter()->task);
    (void)TaskRunner_Step(&q.parallel);
}

/* Waits on another task's end (its `ended` trigger). */
struct EndWaiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Task* other;
};

static enum ToriRS_TaskStep
EndWaiter_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct EndWaiter* self = (struct EndWaiter*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, ToriRS_TaskEnded(self->other));
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable k_end_vtable = { .step = EndWaiter_Step, .free = task_free_libc };

static struct EndWaiter*
new_end_waiter(struct ToriRS_Task* other)
{
    struct EndWaiter* t = calloc(1, sizeof(*t));

    assert(t);
    t->task.vtable = &k_end_vtable;
    snprintf(t->task.name, sizeof(t->task.name), "EndWaiter");
    t->other = other;
    PT_INIT(&t->pt);
    return t;
}

static void
body_main_waits_on_a_detached_trigger(void)
{
    struct Queues q;
    struct Decode* detached = new_decode(5);

    queues_init(&q);
    ToriRS_TaskQueue_Add(q.deferred.queue, &detached->task);
    ToriRS_TaskQueue_Add(q.main.queue, &new_end_waiter(&detached->task)->task);
    (void)TaskRunner_Step(&q.main);
}

/* A later-queue task may wait on a cycle and on a later task's end. */
static void
test_deferred_waits(void)
{
    struct Queues q;
    struct Decode* detached = new_decode(2);
    struct CycleWaiter* timed = new_cycle_waiter();

    queues_init(&q);
    ToriRS_Clock_Init(&g_clock, "the test's cycle", 0);
    ToriRS_TaskQueue_Add(q.deferred.queue, &detached->task);
    ToriRS_TaskQueue_Add(q.deferred.queue, &new_end_waiter(&detached->task)->task);
    ToriRS_TaskQueue_Add(q.deferred.queue, &timed->task);
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, 0) == TASK_RUNNER_WAITING);
    TEST_CHECK(q.deferred.queue->head == &timed->task && timed->task.next == NULL);
    ToriRS_Clock_Advance(&g_clock, 5u);
    TEST_CHECK(TaskRunner_RunUntil(&q.deferred, 0) == TASK_RUNNER_IDLE);
    queues_free(&q);
    printf("  a later-queue task may wait on a cycle and on a later task's end\n");
}

int
main(void)
{
    g_now_us = 1000;
    printf("task_deferred_test\n");
    test_own_accord_spent();
    test_deferred_waits();
    test_run_tree();
    test_step_landed();
    test_idle_hook_within_slice();
    test_idle_hook_goes_on();
    test_waited_for();
    expect_abort(body_main_waits_on_a_cycle, "a main-queue task waiting on a cycle");
    expect_abort(body_parallel_waits_on_a_cycle, "a load-queue task waiting on a cycle");
    expect_abort(body_main_waits_on_a_detached_trigger, "a main-queue task waiting on a later task's trigger");
    printf("task_deferred_test: OK\n");
    return 0;
}
