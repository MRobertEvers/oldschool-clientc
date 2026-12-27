/*
 * The worker contract (taskworker/taskworker.h), with the placements that run
 * natively: inline, and a native thread (platform_worker_pthread.c).
 *
 * Pins, with two pairs of its own (the one real pair is the world rebuild,
 * world_rebuild_worker_test.c):
 *
 *   1. The same bytes. A conversation's replies are identical on the game
 *      thread and on a worker's.
 *   2. Placement by the rule: an ATTACHED client (on a queue that is not the
 *      deferred one) is inline whatever the platform offers; a DETACHED one
 *      gets the thread; a platform that answers no (TORIRS_WORKERS=0), and a
 *      frame-locked run (threads not allowed), put it inline.
 *   3. One message out: a second send before the reply aborts (asserts-live
 *      builds; a forked child).
 *   4. A placement is fixed at the open. Needed now, the work is asked again
 *      attached (inline, beside the thread conversation, which runs on); a
 *      thread conversation restarts inline only when its worker is lost or
 *      the run locks, and a stateful one is then replayed from the open.
 *   5. Cancel and free with a reply in flight: the reply is dropped when it
 *      lands, the worker is told to close only once it has nothing out, and
 *      nothing leaks (the Net and Assets groups end where they began).
 *   6. Worker lost: a worker killed mid-conversation wakes its clients LOST;
 *      they finish inline, and no thread is asked for again this session.
 *   7. The thread is the platform's: a task subsystem with no conversation
 *      for a long time leaves the worker thread running, and the next
 *      detached open uses that thread (no second start).
 *   8. Time-sharing: a short job sent after a long one on the same worker
 *      replies first.
 *   9. Stress: hundreds of conversations at once, detached and attached,
 *      some freed mid-flight, some asked again attached, the rounds on one
 *      thread with quiet gaps between them; every survivor's
 *      reply is the inline one and nothing leaks (TORIRS_TASKWORKER_STRESS
 *      sets the rounds).
 *
 *   make -C src test-taskworker          (and test-taskworker-tsan)
 *   Windows: make -C src PLATFORM=win32|win64 taskworker-test-exe, then
 *            taskworker_test.exe <dir holding cache.osrs242>
 */
#include "asyncio.h"
#include "task_runner.h"
#include "taskworker/taskworker.h"
#include "platform/platform_worker.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_thread.h"
#include "perf/client_monitor.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem_libs.h"

#include <rscache.h>

#include "revisions/revisions.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define TASKWORKER_TEST_TSAN 1
#endif
#endif
#if !defined(TASKWORKER_TEST_TSAN)
#define TASKWORKER_TEST_TSAN 0
#endif

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* platform_x_io.h keeps this opaque; nothing here reads through it. */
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

/* ---- the test echo pair -------------------------------------------------------- */

#define ECHO_OP_ECHO 1
#define ECHO_OP_LAST 2

/* Start: how long each answer works for, in microseconds of its own clock,
 * in slices. */
struct EchoStart
{
    int32_t work_us;
    int32_t reserved;
};

struct TestEcho
{
    struct TaskWorker_Half half;
    struct pt pt;
    int work_us;
    uint64_t until;
    int answered;
};

static int
TestEcho_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct TestEcho* self = (struct TestEcho*)base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);
    for( ;; )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        self->until = TaskWorker_NowUs() + (uint64_t)self->work_us;
        while( TaskWorker_NowUs() < self->until )
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
        {
            int size;
            uint8_t const* message = TaskWorker_Message(in, &size);
            uint8_t* reply = TaskWorker_Threaded_BlockNew(size + 4);
            int last = TaskWorker_MessageOp(in) == ECHO_OP_LAST;

            /* A pure function of the message and the count so far. */
            for( int i = 0; i < size; i++ )
                reply[i] = (uint8_t)(message[size - 1 - i] ^ 0x5A);
            memcpy(reply + size, &self->answered, 4);
            self->answered++;
            TaskWorker_Reply(in, TaskWorker_MessageOp(in), reply);
            if( last )
                break;
        }
    }
    PT_END(&self->pt);
}

static void
TestEcho_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Assets(), base);
}

static struct ToriRS_TaskVTable TestEcho_VTable = { .run = TestEcho_Run, .free = TestEcho_Free };

static struct ToriRS_Task*
TestEcho_Create(
    void const* start,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct EchoStart s;
    struct TestEcho* self;

    assert(start_size == (int)sizeof(s));
    memcpy(&s, start, sizeof(s));
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    self->half.task.vtable = &TestEcho_VTable;
    strcpy(self->half.task.name, "TaskWorker_TestEcho");
    self->work_us = s.work_us;
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

/* STATEFUL: its replies count the messages it has answered, so a restart
 * gives the same bytes only if the conversation is replayed. */
struct TaskWorker_Type const TaskWorker_Threaded_TestEcho_Type = {
    .name = "TaskWorker_TestEcho",
    .conversation = TASKWORKER_STATEFUL,
    /* So that a worker's heap holds a number of them that a test can open. */
    .peak_bytes = 8u * 1024u * 1024u,
    .create = TestEcho_Create,
    .prepare = NULL,
};

/* The same half declared STATELESS: every message meets a fresh half, so its
 * count is 0 in every reply, in every placement -- it cannot carry state. */
struct TaskWorker_Type const TaskWorker_Threaded_TestTally_Type = {
    .name = "TaskWorker_TestTally",
    .conversation = TASKWORKER_STATELESS,
    .peak_bytes = 4096,
    .create = TestEcho_Create,
    .prepare = NULL,
};

/* ---- a client task ------------------------------------------------------------- */

enum ClientScript
{
    SCRIPT_ECHO = 1, /* open, ECHO "hello", LAST "world": two replies */
    SCRIPT_TALLY,    /* SCRIPT_ECHO's lines with the stateless pair */
};

struct Result
{
    int done;
    int freed;
    int placement;
    int status;
    uint8_t* bytes[2];
    int sizes[2];
    int replies;
};

struct TestClient
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorker_Client worker;
    int script;
    int work_us;
    /* After the first reply, wait until `go` before the second message. */
    int hold;
    int go;
    struct Result* result;
};

static void
result_keep(
    struct Result* result,
    void const* bytes,
    int size)
{
    int at = result->replies++;

    assert(at < 2);
    result->bytes[at] = malloc((size_t)(size > 0 ? size : 1));
    if( size > 0 )
        memcpy(result->bytes[at], bytes, (size_t)size);
    result->sizes[at] = size;
}

static int
TestClient_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct TestClient* self = (struct TestClient*)base;
    int op;
    int size;
    void const* reply;

    PT_BEGIN(&self->pt);
    {
        struct EchoStart* start = TaskWorker_Threaded_BlockNew((int)sizeof(*start));

        start->work_us = self->work_us;
        TaskWorker_Threaded_Open(
            io, &self->worker, self->script == SCRIPT_ECHO ? TASKWORKER_KIND_TEST_ECHO : TASKWORKER_KIND_TEST_TALLY,
            start, 0);
        self->result->placement = self->worker.impl;
        TaskWorker_Threaded_Send(io, &self->worker, ECHO_OP_ECHO, TaskWorker_Threaded_BlockCopy("hello", 5));
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
        while( self->hold && !self->go )
            PT_YIELD(&self->pt);
        TaskWorker_Threaded_Send(io, &self->worker, ECHO_OP_LAST, TaskWorker_Threaded_BlockCopy("world!", 6));
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
    }
    self->result->done = 1;
    PT_END(&self->pt);
}

static void
TestClient_Free(struct ToriRS_Task* base)
{
    struct TestClient* self = (struct TestClient*)base;

    self->result->freed = 1;
    TaskWorker_ClientClose(&self->worker);
    free(self);
}

static struct ToriRS_TaskVTable TestClient_VTable = { .run = TestClient_Run, .free = TestClient_Free };

static struct TestClient*
client_new(
    int script,
    struct Result* result)
{
    struct TestClient* self = calloc(1, sizeof(*self));

    self->task.vtable = &TestClient_VTable;
    strcpy(self->task.name, "TestClient");
    self->script = script;
    self->result = result;
    PT_INIT(&self->pt);
    return self;
}

static void
result_free(struct Result* result)
{
    for( int i = 0; i < 2; i++ )
        free(result->bytes[i]);
    memset(result, 0, sizeof(*result));
}

/* ---- the fixture ---------------------------------------------------------------- */

struct Fixture
{
    struct PlatformX_IO px;
    struct TaskRunner attached; /* a parallel-like queue: not deferred */
    struct TaskRunner detached; /* the deferred queue */
    struct TaskWorker_Service* service;
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    char cache_dir[1024];
    uint64_t now_ms;
};

static uint64_t
real_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

static void
runner_init(
    struct TaskRunner* runner,
    struct Fixture* fx,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = &fx->px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, real_now_us, NULL);
}

/* A fixture reading `cache_dir` as `profile_name`; `store_dir`: the store's
 * directory (NULL: the cache's; "" for none). 0 when the cache is not here. */
static int
fixture_open_cache(
    struct Fixture* fx,
    char const* profile_name,
    char const* cache_dir,
    char const* store_dir)
{
    struct TaskWorker_StoreConfig config;

    memset(fx, 0, sizeof(*fx));
    snprintf(fx->cache_dir, sizeof(fx->cache_dir), "%s", cache_dir);
    if( !RSCache_ProfileByName(profile_name, &fx->profile) )
        abort();
    fx->disk = RSCache_Dat2DiskNewFromDirectoryLazyTables(fx->cache_dir);
    if( !fx->disk )
        return 0;
    RSCache_Dat2DiskSetProfile(fx->disk, &fx->profile);
    runner_init(&fx->attached, fx, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&fx->detached, fx, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_TaskQueue_SetDeferred(fx->detached.queue);
    memset(&config, 0, sizeof(config));
    config.epoch = RSCACHE_EPOCH_DAT2;
    snprintf(config.dir, sizeof(config.dir), "%s", store_dir ? store_dir : fx->cache_dir);
    /* A TEST service: the serialized placement where a real one has the
     * client do the work itself. */
    fx->service = TaskWorker_ServiceNewTest(&config);
    fx->attached.io->workers = fx->service;
    fx->detached.io->workers = fx->service;
    fx->now_ms = 1000;
    TaskWorker_ServicePump(fx->service, 1, fx->now_ms);
    return 1;
}

static void
fixture_open(
    struct Fixture* fx,
    char const* root,
    char const* store_dir)
{
    char dir[1024];

    snprintf(dir, sizeof(dir), "%s/cache.osrs242", root);
    if( !fixture_open_cache(fx, "osrs242", dir, store_dir) )
    {
        fprintf(stderr, "cache.osrs242 is needed\n");
        abort();
    }
}

static void
fixture_close(struct Fixture* fx)
{
    ToriRS_TaskQueue_Free(fx->attached.queue);
    ToriRS_IOBatch_Free(fx->attached.io);
    ToriRS_TaskQueue_Free(fx->detached.queue);
    ToriRS_IOBatch_Free(fx->detached.io);
    TaskWorker_ServiceFree(fx->service);
    RSCache_Dat2DiskFree(fx->disk);
}

static void
sleep_us(int us)
{
#if defined(_WIN32)
    Sleep((DWORD)((us + 999) / 1000));
#else
    struct timespec ts = { 0, (long)us * 1000L };

    nanosleep(&ts, NULL);
#endif
}

/* Pump and step both queues until `until` says done, a pass at a time, with
 * the background queue given a 2 ms slice. Returns the passes. */
static int
fixture_run(
    struct Fixture* fx,
    int threads_allowed,
    int (*until)(void*),
    void* ud)
{
    int passes = 0;

    while( !until(ud) && passes < 20000 )
    {
        int steps = 0;

        TaskWorker_ServicePump(fx->service, threads_allowed, ++fx->now_ms);
        (void)TaskRunner_PumpToStandstill(&fx->attached, 1 << 20, &steps);
        (void)TaskRunner_RunUntil(&fx->detached, TaskWorker_NowUs() + 2000);
        passes++;
        if( !until(ud) )
            sleep_us(200);
    }
    return passes;
}

static int
until_done(void* ud)
{
    return ((struct Result*)ud)->done;
}

static int
until_freed(void* ud)
{
    return ((struct Result*)ud)->freed;
}

/* Run one client of `script` on the attached or the detached queue to its
 * end. */
static void
run_one(
    struct Fixture* fx,
    int detached,
    int threads_allowed,
    struct TestClient* client)
{
    TaskWorker_ServicePump(fx->service, threads_allowed, ++fx->now_ms);
    ToriRS_TaskQueue_Add(detached ? fx->detached.queue : fx->attached.queue, &client->task);
    (void)fixture_run(fx, threads_allowed, until_freed, client->result);
}

/* Take `task` off `queue` without ending it. */
static void
queue_unlink(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    if( task->prev )
        task->prev->next = task->next;
    if( task->next )
        task->next->prev = task->prev;
    if( queue->head == task )
        queue->head = task->next;
    if( queue->tail == task )
        queue->tail = task->prev;
    task->next = NULL;
    task->prev = NULL;
    task->queue = NULL;
}

static int
same_result(
    struct Result const* a,
    struct Result const* b)
{
    if( a->replies != b->replies || a->status != b->status )
        return 0;
    for( int i = 0; i < a->replies; i++ )
        if( a->sizes[i] != b->sizes[i] || memcmp(a->bytes[i], b->bytes[i], (size_t)a->sizes[i]) != 0 )
            return 0;
    return 1;
}

/* A client whose half works long enough to be caught at it. */
static struct TestClient*
long_client(struct Result* result)
{
    struct TestClient* c = client_new(SCRIPT_ECHO, result);

    c->work_us = 8000;
    return c;
}

/* ---- the tests -------------------------------------------------------------------- */


static void
test_placement_rule(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };
    struct TestClient* c;

    printf("TEST: placement: attached inline; detached on the thread; no worker or frame-locked inline\n");
    fixture_open(&fx, root, NULL);
    c = client_new(SCRIPT_ECHO, &r);
    run_one(&fx, 0, 1, c);
    CHECK(r.placement == TASKWORKER_IMPL_TEST_SERIAL, "an attached open went to %d", r.placement);
    CHECK(!TaskWorker_ServiceHasWorker(fx.service), "an attached open started a worker");
    result_free(&r);
    c = client_new(SCRIPT_ECHO, &r);
    run_one(&fx, 1, 0, c);
    CHECK(r.placement == TASKWORKER_IMPL_TEST_SERIAL, "a frame-locked detached open went to %d", r.placement);
    CHECK(!TaskWorker_ServiceHasWorker(fx.service), "a frame-locked open started a worker");
    result_free(&r);
    fixture_close(&fx);

    setenv("TORIRS_WORKERS", "0", 1);
    fixture_open(&fx, root, NULL);
    c = client_new(SCRIPT_ECHO, &r);
    run_one(&fx, 1, 1, c);
    CHECK(r.placement == TASKWORKER_IMPL_TEST_SERIAL, "with the platform answering no, a detached open went to %d",
        r.placement);
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started == 0, "a worker was started");
    CHECK(r.replies == 2, "the inline conversation did not finish");
    result_free(&r);
    fixture_close(&fx);
    unsetenv("TORIRS_WORKERS");
}

/* The child's body: two sends with the first unanswered. Never returns. */
static void
one_message_out_child(char const* root)
{
    struct Fixture fx;
    struct TaskWorker_Client client;
    struct ToriRS_Task task;
    struct EchoStart* start;

    freopen(
#if defined(_WIN32)
        "NUL",
#else
        "/dev/null",
#endif
        "w", stderr);
    fixture_open(&fx, root, NULL);
    memset(&client, 0, sizeof(client));
    memset(&task, 0, sizeof(task));
    ToriRS_TaskQueue_Add(fx.detached.queue, &task);
    fx.detached.io->task = &task;
    start = TaskWorker_Threaded_BlockNew((int)sizeof(*start));
    TaskWorker_Threaded_Open(fx.detached.io, &client, TASKWORKER_KIND_TEST_ECHO, start, 0);
    TaskWorker_Threaded_Send(fx.detached.io, &client, ECHO_OP_ECHO, TaskWorker_Threaded_BlockCopy("a", 1));
    TaskWorker_Threaded_Send(fx.detached.io, &client, ECHO_OP_ECHO, TaskWorker_Threaded_BlockCopy("b", 1));
    exit(0);
}

static char const* g_argv0;

static void
test_one_message_out(char const* root)
{
    printf("TEST: a second send with a message out aborts\n");
    if( TASKWORKER_TEST_TSAN )
    {
        printf("   SKIP under ThreadSanitizer (fork)\n");
        return;
    }
    fflush(stdout);
#if defined(_WIN32)
    {
        /* A child process of this program; abort() exits with 3 there. */
        char const* args[] = { g_argv0, "--one-message-out", root, NULL };
        intptr_t code = _spawnv(_P_WAIT, g_argv0, args);

        CHECK(code == 3, "a second message out did not abort (exit %ld)", (long)code);
    }
#else
    {
        pid_t pid = fork();
        int status = 0;

        if( pid == 0 )
            one_message_out_child(root);
        waitpid(pid, &status, 0);
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "a second message out did not abort (status %d)",
            status);
    }
#endif
}

/* NEEDED NOW: a detached conversation is on the thread and something cannot
 * wait for it. It asks again, attached: a conversation of its own, inline,
 * answered at once. The thread's conversation runs on (the stall report names
 * its wait), finishes, and its answer is discarded cheaply by a client that
 * no longer wants it -- or dropped by the service if the client was freed. */
static void
test_needed_now_asks_again_attached(char const* root)
{
    struct Fixture fx;
    struct Result r_thread = { 0 };
    struct Result r_now = { 0 };
    struct Result r_gone = { 0 };
    struct TestClient* c;
    int passes = 0;

    printf("TEST: needed now: an attached asker runs inline beside a thread conversation, which runs on\n");
    fixture_open(&fx, root, NULL);
    c = long_client(&r_thread);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r_thread.placement == TASKWORKER_IMPL_THREADED, "it did not start on the thread (%d)", r_thread.placement);
    CHECK(c->task.parked && c->task.park.kind == TORIRS_TASK_WAIT_WORKER, "it is not parked on its worker");
    {
        char chain[256];
        ToriRS_TaskChainFormat(&c->task, chain, sizeof(chain));
        printf("   parked: %s\n", chain);
        CHECK(strstr(chain, "worker") != NULL, "the stall report does not name the worker wait: %s", chain);
    }
    /* The attached asker: inline, and done in one drain. */
    ToriRS_TaskQueue_Add(fx.attached.queue, &long_client(&r_now)->task);
    {
        int steps = 0;
        (void)TaskRunner_PumpToStandstill(&fx.attached, 1 << 20, &steps);
    }
    CHECK(r_now.done && r_now.placement == TASKWORKER_IMPL_TEST_SERIAL, "the attached asker did not finish inline");
    CHECK(!r_thread.done && r_thread.placement == TASKWORKER_IMPL_THREADED, "the thread conversation moved");
    /* The thread's answer arrives and is the same; the asker that wanted it
     * first is long done. */
    (void)fixture_run(&fx, 1, until_done, &r_thread);
    CHECK(r_thread.done && same_result(&r_thread, &r_now), "the thread's answer differs");
    CHECK(TaskWorker_ServiceStats(fx.service)->restarts == 0, "something restarted (%d)",
        TaskWorker_ServiceStats(fx.service)->restarts);
    /* A thread client freed in flight: its answer is dropped on arrival. */
    c = long_client(&r_gone);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    queue_unlink(fx.detached.queue, &c->task);
    task_free(&c->task);
    while( TaskWorker_ServiceStats(fx.service)->replies_dropped == 0 && passes++ < 20000 )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        sleep_us(200);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->replies_dropped == 1, "the freed client's answer was not dropped");
    result_free(&r_thread);
    result_free(&r_now);
    result_free(&r_gone);
    fixture_close(&fx);
}

/* B5: a STATEFUL conversation restarted inline after its first reply (here:
 * the run locks) gives the second reply the bytes an inline run gives -- the
 * restart replays the first message -- and the same when its worker is lost
 * instead; a STATELESS pair's half never carries a count. */
static void
test_restart_replays_a_stateful_conversation(char const* root)
{
    struct Fixture fx;
    struct Result r_ref = { 0 };
    struct Result r = { 0 };
    struct Result r_tally[2] = { { 0 }, { 0 } };
    struct TestClient* c;
    int count;

    printf("TEST: a stateful conversation restarted mid-way is replayed; a stateless half carries nothing\n");
    fixture_open(&fx, root, NULL);
    run_one(&fx, 0, 1, client_new(SCRIPT_ECHO, &r_ref));
    c = client_new(SCRIPT_ECHO, &r);
    c->hold = 1;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    for( int p = 0; p < 20000 && r.replies < 1; p++ )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        sleep_us(200);
    }
    CHECK(r.placement == TASKWORKER_IMPL_THREADED && r.replies == 1, "the first reply did not come from the thread");
    /* The run locks between the two messages: the second is sent inline,
     * into a fresh half that is first replayed the first message. */
    TaskWorker_ServicePump(fx.service, 0, ++fx.now_ms);
    c->go = 1;
    (void)fixture_run(&fx, 0, until_done, &r);
    CHECK(r.done && same_result(&r, &r_ref), "the restarted stateful conversation's bytes differ from inline");
    memcpy(&count, r.bytes[1] + r.sizes[1] - 4, 4);
    CHECK(count == 1, "the second reply's count is %d, not 1", count);
    result_free(&r);
    /* The same, its worker lost between the two messages. */
    c = client_new(SCRIPT_ECHO, &r);
    c->hold = 1;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    for( int p = 0; p < 20000 && r.replies < 1; p++ )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        sleep_us(200);
    }
    CHECK(r.placement == TASKWORKER_IMPL_THREADED && r.replies == 1, "lost: the first reply was not the thread's");
    TaskWorker_ServiceKillWorker(fx.service);
    c->go = 1;
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done && same_result(&r, &r_ref), "lost: the restarted stateful conversation's bytes differ from inline");
    fixture_close(&fx);
    fixture_open(&fx, root, NULL);
    for( int detached = 0; detached < 2; detached++ )
    {
        run_one(&fx, detached, 1, client_new(SCRIPT_TALLY, &r_tally[detached]));
        for( int i = 0; i < r_tally[detached].replies; i++ )
        {
            memcpy(&count, r_tally[detached].bytes[i] + r_tally[detached].sizes[i] - 4, 4);
            CHECK(count == 0, "a stateless half carried a count (%d) into message %d (%s)", count, i,
                detached ? "thread" : "inline");
        }
    }
    CHECK(r_tally[1].placement == TASKWORKER_IMPL_THREADED, "the tally did not run on the thread");
    CHECK(same_result(&r_tally[0], &r_tally[1]), "the stateless pair's bytes differ between placements");
    result_free(&r_ref);
    result_free(&r);
    result_free(&r_tally[0]);
    result_free(&r_tally[1]);
    fixture_close(&fx);
}

/* B4: a run that becomes frame-locked moves a conversation in flight inline,
 * and the thread's reply is dropped. (B2, an attached client posting to the
 * thread, cannot be written: a placement is fixed at the open, and ClientSend
 * asserts that a thread conversation's task is detached.) */
static void
test_locking_moves_conversations_inline(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };
    struct Result r_ref = { 0 };
    struct TestClient* c;

    printf("TEST: a run that locks mid-conversation goes inline; the thread's reply is dropped\n");
    fixture_open(&fx, root, NULL);
    run_one(&fx, 0, 1, long_client(&r_ref));
    c = long_client(&r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_IMPL_THREADED, "not on the thread before the lock");
    /* The run locks: no thread from here. */
    (void)fixture_run(&fx, 0, until_done, &r);
    CHECK(r.done && same_result(&r, &r_ref), "after the lock the answer is not the inline one");
    CHECK(TaskWorker_ServiceStats(fx.service)->locked_restarts == 1, "the lock moved %d client(s) inline",
        TaskWorker_ServiceStats(fx.service)->locked_restarts);
    for( int p = 0; p < 20000 && TaskWorker_ServiceStats(fx.service)->replies_dropped == 0; p++ )
    {
        TaskWorker_ServicePump(fx.service, 0, ++fx.now_ms);
        sleep_us(200);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->replies_dropped == 1, "the thread's reply was not dropped");
    result_free(&r_ref);
    result_free(&r);
    fixture_close(&fx);
}

/* Admission is in total: a worker hosts at most heap / peak conversations of
 * a pair at once; the next detached open runs inline (none is held). */
static void
test_admission_in_total(char const* root)
{
    struct Fixture fx;
    struct Result results[20];
    struct Platform_WorkerBudget budget;
    int fit;
    int n;

    Platform_Worker_Budget(&budget);
    fit = (int)(budget.heap_bytes / TaskWorker_TypeOf(TASKWORKER_KIND_TEST_ECHO)->peak_bytes);
    n = fit + 2 <= 20 ? fit + 2 : 20;
    printf("TEST: admission in total: %d conversation(s) fit one worker; %d opened at once\n", fit, n);
    memset(results, 0, sizeof(results));
    fixture_open(&fx, root, NULL);
    TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
    for( int i = 0; i < n; i++ )
        ToriRS_TaskQueue_Add(fx.detached.queue, &long_client(&results[i])->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(TaskWorker_ServiceStats(fx.service)->opens_thread == (n < fit ? n : fit),
        "%d opened on the thread, %d fit", TaskWorker_ServiceStats(fx.service)->opens_thread, fit);
    CHECK(TaskWorker_ServiceStats(fx.service)->opens_serial == (n > fit ? n - fit : 0), "%d opened inline",
        TaskWorker_ServiceStats(fx.service)->opens_serial);
    for( int i = 0; i < n; i++ )
    {
        (void)fixture_run(&fx, 1, until_done, &results[i]);
        result_free(&results[i]);
    }
    fixture_close(&fx);
}

static void
test_cancel_with_reply_in_flight(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };
    struct TestClient* c;
    int passes = 0;

    printf("TEST: a client freed with its reply in flight: dropped when it lands, nothing leaks\n");
    fixture_open(&fx, root, NULL);
    c = client_new(SCRIPT_ECHO, &r);
    c->work_us = 30000;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_IMPL_THREADED, "not on the thread");
    /* Cancel: the queue frees it, parked and all. */
    ToriRS_TaskQueue_Free(fx.detached.queue);
    fx.detached.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetDeferred(fx.detached.queue);
    CHECK(r.freed && !r.done, "the client was not freed mid-conversation");
    while( TaskWorker_ServiceStats(fx.service)->replies_dropped == 0 && passes++ < 20000 )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        sleep_us(500);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->replies_dropped == 1, "the reply was not dropped");
    result_free(&r);
    fixture_close(&fx);
}

static void
test_worker_lost(char const* root)
{
    struct Fixture fx;
    struct Result r_ref = { 0 };
    struct Result r = { 0 };
    struct Result r_after = { 0 };
    struct TestClient* c;

    printf("TEST: a worker that dies wakes its clients LOST; they finish inline; no thread again\n");
    fixture_open(&fx, root, NULL);
    run_one(&fx, 0, 1, long_client(&r_ref));
    c = long_client(&r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_IMPL_THREADED, "not on the thread");
    TaskWorker_ServiceKillWorker(fx.service);
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done, "the client did not finish after its worker died");
    CHECK(same_result(&r, &r_ref), "the answer after the loss is not the inline one");
    CHECK(TaskWorker_ServiceStats(fx.service)->lost == 1, "lost %d", TaskWorker_ServiceStats(fx.service)->lost);
    run_one(&fx, 1, 1, long_client(&r_after));
    CHECK(r_after.placement == TASKWORKER_IMPL_TEST_SERIAL, "after a loss a detached open went to %d", r_after.placement);
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started == 1, "a second worker was started");
    result_free(&r_ref);
    result_free(&r);
    result_free(&r_after);
    fixture_close(&fx);
}

static void
test_idle_keeps_thread(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };

    printf("TEST: an idle task subsystem leaves the platform's thread up; the next detached open uses it\n");
    fixture_open(&fx, root, NULL);
    run_one(&fx, 1, 1, client_new(SCRIPT_ECHO, &r));
    CHECK(TaskWorker_ServiceHasWorker(fx.service), "no thread after a detached open");
    /* An hour with no conversation. */
    TaskWorker_ServicePump(fx.service, 1, fx.now_ms + 3600u * 1000u);
    CHECK(TaskWorker_ServiceHasWorker(fx.service), "the idle task subsystem took the thread down");
    result_free(&r);
    fx.now_ms += 3600u * 1000u;
    run_one(&fx, 1, 1, client_new(SCRIPT_ECHO, &r));
    CHECK(r.placement == TASKWORKER_IMPL_THREADED && r.replies == 2, "after the quiet hour, no thread conversation");
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started == 1, "the thread was started %d times",
        TaskWorker_ServiceStats(fx.service)->workers_started);
    result_free(&r);
    fixture_close(&fx);
}

struct Pair
{
    struct Result* a;
    struct Result* b;
    int b_first;
};

static int
until_both(void* ud)
{
    struct Pair* p = ud;

    if( p->b->done && !p->a->done )
        p->b_first = 1;
    return p->a->done && p->b->done;
}

static void
test_time_sharing(char const* root)
{
    struct Fixture fx;
    struct Result r_long = { 0 };
    struct Result r_short = { 0 };
    struct TestClient* a;
    struct TestClient* b;
    struct Pair pair = { &r_long, &r_short, 0 };

    printf("TEST: one worker time-shares: a short job sent after a long one replies first\n");
    fixture_open(&fx, root, NULL);
    a = client_new(SCRIPT_ECHO, &r_long);
    a->work_us = 200000;
    b = client_new(SCRIPT_ECHO, &r_short);
    b->work_us = 1000;
    ToriRS_TaskQueue_Add(fx.detached.queue, &a->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    sleep_us(20000);
    ToriRS_TaskQueue_Add(fx.detached.queue, &b->task);
    (void)fixture_run(&fx, 1, until_both, &pair);
    CHECK(r_long.placement == TASKWORKER_IMPL_THREADED && r_short.placement == TASKWORKER_IMPL_THREADED,
        "not both on the thread");
    CHECK(pair.b_first, "the short job waited for the long one");
    result_free(&r_long);
    result_free(&r_short);
    fixture_close(&fx);
}

/* The stress round's clients: what each was told to do mid-flight. */
#define STRESS_CLIENTS 96

static void
test_stress(char const* root)
{
    struct Fixture fx;
    struct Result ref = { 0 };
    char const* env = getenv("TORIRS_TASKWORKER_STRESS");
    int rounds = env && env[0] ? atoi(env) : 4;
    int survivors = 0;
    int differ = 0;
    uint32_t seed = 12345;

    printf("TEST: stress: %d round(s) of %d conversations, frees and attached re-asks mid-flight\n", rounds,
        STRESS_CLIENTS);
    fixture_open(&fx, root, NULL);
    {
        struct TestClient* c = client_new(SCRIPT_ECHO, &ref);

        c->work_us = 500;
        run_one(&fx, 0, 1, c);
    }
    for( int round = 0; round < rounds; round++ )
    {
        static struct Result results[STRESS_CLIENTS];
        struct TestClient* clients[STRESS_CLIENTS];
        int fate[STRESS_CLIENTS];
        int passes = 0;

        memset(results, 0, sizeof(results));
        for( int i = 0; i < STRESS_CLIENTS; i++ )
        {
            seed = seed * 1103515245u + 12345u;
            fate[i] = (int)((seed >> 16) % 4); /* 0 run, 1 free, 2 asked again attached, 3 run attached */
            clients[i] = client_new(SCRIPT_ECHO, &results[i]);
            clients[i]->work_us = 500;
            ToriRS_TaskQueue_Add(fate[i] == 3 ? fx.attached.queue : fx.detached.queue, &clients[i]->task);
        }
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        for( int i = 0; i < STRESS_CLIENTS; i++ )
        {
            if( results[i].done || results[i].freed )
                continue;
            if( fate[i] == 1 )
            {
                queue_unlink(fx.detached.queue, &clients[i]->task);
                task_free(&clients[i]->task);
            }
            else if( fate[i] == 2 )
            {
                /* Needed now: the same work asked again, attached (its
                 * result is the attached twin's slot, results[i] stays the
                 * thread's). */
                static struct Result twins[STRESS_CLIENTS];
                struct TestClient* twin = client_new(SCRIPT_ECHO, &twins[i]);

                memset(&twins[i], 0, sizeof(twins[i]));
                twin->work_us = 500;
                ToriRS_TaskQueue_Add(fx.attached.queue, &twin->task);
                {
                    int steps = 0;
                    (void)TaskRunner_PumpToStandstill(&fx.attached, 1 << 20, &steps);
                }
                CHECK(twins[i].done && same_result(&twins[i], &ref), "an attached twin's answer differs");
                result_free(&twins[i]);
            }
        }
        for( ;; )
        {
            int open = 0;

            for( int i = 0; i < STRESS_CLIENTS; i++ )
                if( !results[i].freed )
                    open++;
            if( !open || passes++ > 40000 )
                break;
            {
                int steps = 0;

                TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
                (void)TaskRunner_PumpToStandstill(&fx.attached, 1 << 20, &steps);
                (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
            }
            sleep_us(100);
        }
        for( int i = 0; i < STRESS_CLIENTS; i++ )
        {
            CHECK(results[i].freed, "round %d client %d never ended", round, i);
            if( !results[i].done )
                continue;
            survivors++;
            if( !same_result(&results[i], &ref) )
                differ++;
            result_free(&results[i]);
        }
        /* Let the dropped replies land: a quiet gap before the next round. */
        for( int p = 0; p < 200; p++ )
        {
            fx.now_ms += 10;
            TaskWorker_ServicePump(fx.service, 1, fx.now_ms);
            sleep_us(200);
        }
    }
    CHECK(differ == 0, "%d of %d survivors' replies differ from the inline one", differ, survivors);
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started >= 1, "the stress never used a thread");
    printf("   %d survivor(s); workers started %d; replies dropped %d; restarts %d\n", survivors,
        TaskWorker_ServiceStats(fx.service)->workers_started,
        TaskWorker_ServiceStats(fx.service)->replies_dropped, TaskWorker_ServiceStats(fx.service)->restarts);
    result_free(&ref);
    fixture_close(&fx);
}

#if TORIRS_CLIENT_MONITOR
/* A block on the client monitor's channel: one of the loop's own commands. */
static struct TaskWorker_Wire*
monitor_command(int what)
{
    struct TaskWorker_Wire* wire = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

    wire->what = what;
    wire->channel = TORIPLATFORM_WORKER_CHANNEL_MONITOR;
    return wire;
}

static void
test_monitor_host_plain(char const* root)
{
    struct ToriPlatform_WorkerHost* host;
    struct TaskWorker_Wire* reply;
    struct ToriPlatform_WorkerMonitorStats stats;

    (void)root;
    printf("TEST: the worker loop runs its plain table until MONITOR_ON, a STATS is answered on the monitor's\n"
           "      channel, and MONITOR_OFF puts the plain table back\n");
    host = ToriPlatform_WorkerHost_New();
    CHECK(ToriPlatform_WorkerHost_Plain(host), "a new loop does not run its plain table");
    (void)ToriPlatform_WorkerHost_Turn(host);
    CHECK(ToriPlatform_WorkerHost_TakeReply(host) == NULL, "an idle plain loop replied");
    ToriPlatform_WorkerHost_Message(host, monitor_command(TORIPLATFORM_WORKER_MONITOR_ON));
    CHECK(!ToriPlatform_WorkerHost_Plain(host), "MONITOR_ON left the plain table in");
    (void)ToriPlatform_WorkerHost_Turn(host);
    CHECK(ToriPlatform_WorkerHost_TakeReply(host) == NULL, "an armed loop replied before it was asked");
    ToriPlatform_WorkerHost_Message(host, monitor_command(TORIPLATFORM_WORKER_MONITOR_STATS));
    reply = ToriPlatform_WorkerHost_TakeReply(host);
    CHECK(reply && reply->channel == TORIPLATFORM_WORKER_CHANNEL_MONITOR &&
              reply->what == TORIPLATFORM_WORKER_MONITOR_ANSWER &&
              reply->size == (int)sizeof(struct ToriPlatform_WorkerMonitorStats),
        "STATS was not answered on the monitor's channel");
    if( reply )
    {
        memcpy(&stats, TaskWorker_Threaded_WireBlock(reply), sizeof(stats));
        CHECK(stats.now_us > 0 && stats.hosted == 0, "the answer's clock %llu, hosted %d",
            (unsigned long long)stats.now_us, stats.hosted);
        TaskWorker_Threaded_WireFree(reply);
    }
    CHECK(ToriPlatform_WorkerHost_TakeReply(host) == NULL, "one STATS was answered twice");
    ToriPlatform_WorkerHost_Message(host, monitor_command(TORIPLATFORM_WORKER_MONITOR_OFF));
    CHECK(ToriPlatform_WorkerHost_Plain(host), "MONITOR_OFF left the twins in");
    ToriPlatform_WorkerHost_Free(host);
}

/* The same across the platform's real thread: ON, a run of STATS each
 * answered on the monitor's channel while the loop turns, OFF -- the twins'
 * clock and the answer's hand-over under the sanitizer. */
static void
test_monitor_thread(char const* root)
{
    struct ToriPlatform_WorkerThread* thread = ToriPlatform_WorkerThread_New();
    int answers = 0;

    (void)root;
    printf("TEST: the client monitor's commands across the platform's worker thread\n");
    if( !ToriPlatform_WorkerThread_Worker(thread, NULL) )
    {
        printf("  no worker on this device: not run\n");
        ToriPlatform_WorkerThread_Free(thread);
        return;
    }
    ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR,
        monitor_command(TORIPLATFORM_WORKER_MONITOR_ON));
    for( int ask = 0; ask < 40; ask++ )
    {
        struct TaskWorker_Wire* reply = NULL;
        uint64_t const deadline = TaskWorker_NowUs() + 5u * 1000u * 1000u;

        ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR,
            monitor_command(TORIPLATFORM_WORKER_MONITOR_STATS));
        while( !(reply = ToriPlatform_WorkerThread_Take(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR)) &&
               TaskWorker_NowUs() < deadline )
        {
        }
        if( !reply )
            break;
        CHECK(reply->what == TORIPLATFORM_WORKER_MONITOR_ANSWER, "a monitor reply that is not an answer");
        TaskWorker_Threaded_WireFree(reply);
        answers++;
    }
    CHECK(answers == 40, "%d of 40 STATS answered", answers);
    ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR,
        monitor_command(TORIPLATFORM_WORKER_MONITOR_OFF));
    ToriPlatform_WorkerThread_Free(thread);
}
#else
static void
test_monitor_host_plain(char const* root)
{
    (void)root;
}
static void
test_monitor_thread(char const* root)
{
    (void)root;
}
#endif

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    long before;

    g_argv0 = argv[0];
    /* As the worker module (taskworker_worker_main.c): rscache and bzip
     * allocate through ToriMem, so the worker cap counts what a half holds. */
    ToriMem_InstallRSCache();
    ToriMem_InstallBZip();
    if( argc > 2 && strcmp(argv[1], "--one-message-out") == 0 )
        one_message_out_child(argv[2]);
    long after;

    unsetenv("TORIRS_WORKERS");
    before = (long)__atomic_load_n(&ToriMem_Net()->live_blocks, __ATOMIC_RELAXED);
    test_placement_rule(root);
    test_one_message_out(root);
    test_needed_now_asks_again_attached(root);
    test_restart_replays_a_stateful_conversation(root);
    test_locking_moves_conversations_inline(root);
    test_admission_in_total(root);
    test_cancel_with_reply_in_flight(root);
    test_worker_lost(root);
    test_idle_keeps_thread(root);
    test_time_sharing(root);
    test_stress(root);
    test_monitor_host_plain(root);
    test_monitor_thread(root);
    after = (long)__atomic_load_n(&ToriMem_Net()->live_blocks, __ATOMIC_RELAXED);
    printf("NET GROUP: %ld block(s) before, %ld after\n", before, after);
    CHECK(after == before, "message blocks leaked: %ld before, %ld after", before, after);
    if( g_failures )
    {
        printf("taskworker_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("taskworker_test: OK\n");
    return 0;
}
