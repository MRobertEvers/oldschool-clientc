/*
 * The worker contract (taskworker/taskworker.h), with the placements that run
 * natively: inline, and a native thread (platform_worker_pthread.c).
 *
 * Pins:
 *
 *   1. The same bytes. A conversation's replies are identical inline and on a
 *      thread: a test echo pair, and TaskWorker_SoundRender rendering real
 *      osrs242 effects from the stored cache (RENDER_ID) and from a record
 *      (RENDER_TRIMMED), compared byte for byte with the loaders' one-call
 *      render.
 *   2. Placement by the rule: an ATTACHED client (on a queue that is not the
 *      deferred one) is inline whatever the platform offers; a DETACHED one
 *      gets the thread; a platform that answers no (TORIRS_WORKERS=0), and a
 *      frame-locked run (threads not allowed), put it inline.
 *   3. One message out: a second send before the reply aborts (asserts-live
 *      builds; a forked child).
 *   4. A detached client that becomes attached (a mover wakes it on a queue
 *      that is not deferred; TaskWorker_ClientAttach) starts again inline;
 *      the thread's late reply is dropped (counted), and the answer is the
 *      inline one.
 *   5. Cancel and free with a reply in flight: the reply is dropped when it
 *      lands, the worker is told to close only once it has nothing out, and
 *      nothing leaks (the Net and Assets groups end where they began).
 *   6. Worker lost: a worker killed mid-conversation wakes its clients LOST;
 *      they finish inline, and no thread is asked for again this session.
 *   7. Missing persisted data: a store that does not hold the effect answers
 *      MISSING; the client "fetches" it on the game thread and sends the
 *      record; the answer is the stored one.
 *   8. Idle termination: a worker with no conversation for the idle limit is
 *      stopped; the next detached open starts another.
 *   9. Time-sharing: a short job sent after a long one on the same worker
 *      replies first.
 *  10. Stress: hundreds of conversations at once, detached and attached,
 *      some freed mid-flight, some attached mid-flight, under a short idle
 *      limit so the worker stops and starts between rounds; every survivor's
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
#include "taskworker/taskworker_sound_render.h"
#include "platform/platform_worker.h"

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
            uint8_t* reply = TaskWorker_BlockNew(size + 4);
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
struct TaskWorker_Type const TaskWorker_TestEcho_Type = {
    .name = "TaskWorker_TestEcho",
    .conversation = TASKWORKER_STATEFUL,
    .peak_bytes = 4096,
    .create = TestEcho_Create,
    .prepare = NULL,
};

/* The same half declared STATELESS: every message meets a fresh half, so its
 * count is 0 in every reply, in every placement -- it cannot carry state. */
struct TaskWorker_Type const TaskWorker_TestTally_Type = {
    .name = "TaskWorker_TestTally",
    .conversation = TASKWORKER_STATELESS,
    .peak_bytes = 4096,
    .create = TestEcho_Create,
    .prepare = NULL,
};

/* ---- a client task ------------------------------------------------------------- */

enum ClientScript
{
    SCRIPT_ECHO = 1,  /* open, ECHO "hello", LAST "world": two replies */
    SCRIPT_SOUND_ID,  /* open, RENDER_ID; on MISSING, the record */
    SCRIPT_SOUND_TRIMMED,
    SCRIPT_TALLY, /* SCRIPT_ECHO's lines with the stateless pair */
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
    int missing_seen;
};

struct TestClient
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorker_Client worker;
    int script;
    int work_us;
    struct RSCache profile;
    int sound_id;
    /* SCRIPT_SOUND_*: where the game thread "fetches" a record from. */
    struct RSCache_Dat2Disk* fetch_disk;
    /* SCRIPT_SOUND_ID: after a MISSING, wait until `go` before the record. */
    int hold_after_missing;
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

/* The game thread's read of a sound record (what the loader's own read
 * would fetch and store). */
static void
fetch_record(
    struct TestClient* self,
    struct ToriRS_IOBatch* io)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* group = NULL;
    char const* record;
    int size;

    archive = RSCache_Dat2DiskArchiveNewLoad(
        self->fetch_disk, RSCache_Dat2DiskTableId(self->fetch_disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), self->sound_id);
    assert(archive);
    TaskWorker_SoundRender_RecordOf(archive, &record, &size, &group);
    TaskWorker_SoundRender_ClientRenderRecord(io, &self->worker, record, size);
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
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
    if( self->script == SCRIPT_ECHO || self->script == SCRIPT_TALLY )
    {
        struct EchoStart* start = TaskWorker_BlockNew((int)sizeof(*start));

        start->work_us = self->work_us;
        TaskWorker_ClientOpen(
            io, &self->worker, self->script == SCRIPT_ECHO ? TASKWORKER_KIND_TEST_ECHO : TASKWORKER_KIND_TEST_TALLY,
            start);
        self->result->placement = self->worker.placement;
        TaskWorker_ClientSend(io, &self->worker, ECHO_OP_ECHO, TaskWorker_BlockCopy("hello", 5));
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
        while( self->hold_after_missing && !self->go )
            PT_YIELD(&self->pt);
        TaskWorker_ClientSend(io, &self->worker, ECHO_OP_LAST, TaskWorker_BlockCopy("world!", 6));
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
    }
    else if( self->script == SCRIPT_SOUND_ID )
    {
        TaskWorker_SoundRender_ClientOpen(io, &self->worker, &self->profile, self->sound_id);
        self->result->placement = self->worker.placement;
        TaskWorker_SoundRender_ClientRenderId(io, &self->worker);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        if( TaskWorker_SoundRender_ClientStatus(&self->worker) == TASKWORKER_SOUND_MISSING )
        {
            self->result->missing_seen = 1;
            while( self->hold_after_missing && !self->go )
                PT_YIELD(&self->pt);
            fetch_record(self, io);
            TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        }
        self->result->status = TaskWorker_SoundRender_ClientStatus(&self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
    }
    else
    {
        struct RSCache_Dat2DiskArchive* archive;
        struct RSCache_FileList* group = NULL;
        struct RSCache_SoundEffect* effect;
        char const* record;
        int record_size;
        int delay;
        uint8_t* encoded;
        uint32_t bound;
        uint32_t n;

        /* The dat1 loader's shape: trimmed here, sent encoded. */
        archive = RSCache_Dat2DiskArchiveNewLoad(
            self->fetch_disk, RSCache_Dat2DiskTableId(self->fetch_disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), self->sound_id);
        assert(archive);
        TaskWorker_SoundRender_RecordOf(archive, &record, &record_size, &group);
        effect = RSCache_SoundEffectNewDecode(&self->profile, (char*)record, record_size);
        assert(effect);
        delay = RSCache_SoundEffectTrim(effect);
        bound = RSCache_SoundEffectEncodeBound(effect);
        encoded = malloc(bound);
        n = RSCache_SoundEffectEncode(&self->profile, effect, encoded, bound);
        assert(n > 0);
        TaskWorker_SoundRender_ClientOpen(io, &self->worker, &self->profile, self->sound_id);
        self->result->placement = self->worker.placement;
        TaskWorker_SoundRender_ClientRenderTrimmed(io, &self->worker, delay, encoded, (int)n);
        free(encoded);
        RSCache_SoundEffectFree(effect);
        if( group )
            RSCache_FileListFree(group);
        RSCache_Dat2DiskArchiveFree(archive);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        self->result->status = TaskWorker_SoundRender_ClientStatus(&self->worker);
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

/* `store_dir`: the store's directory ("" for none). */
static void
fixture_open(
    struct Fixture* fx,
    char const* root,
    char const* store_dir)
{
    struct TaskWorker_StoreConfig config;

    memset(fx, 0, sizeof(*fx));
    snprintf(fx->cache_dir, sizeof(fx->cache_dir), "%s/cache.osrs242", root);
    if( !RSCache_ProfileByName("osrs242", &fx->profile) )
        abort();
    fx->disk = RSCache_Dat2DiskNewFromDirectoryLazyTables(fx->cache_dir);
    assert(fx->disk && "cache.osrs242 is needed");
    RSCache_Dat2DiskSetProfile(fx->disk, &fx->profile);
    runner_init(&fx->attached, fx, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&fx->detached, fx, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_TaskQueue_SetDeferred(fx->detached.queue);
    memset(&config, 0, sizeof(config));
    config.epoch = RSCACHE_EPOCH_DAT2;
    snprintf(config.dir, sizeof(config.dir), "%s", store_dir ? store_dir : fx->cache_dir);
    fx->service = TaskWorker_ServiceNew(&config);
    TaskWorker_ServiceSetIdleMs(fx->service, UINT64_MAX);
    fx->attached.io->workers = fx->service;
    fx->detached.io->workers = fx->service;
    fx->now_ms = 1000;
    TaskWorker_ServicePump(fx->service, 1, fx->now_ms);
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

/* Put an unlinked live task on `queue`'s tail. */
static void
task_move_to(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    task->queue = queue;
    task->prev = queue->tail;
    if( queue->tail )
        queue->tail->next = task;
    else
        queue->head = task;
    queue->tail = task;
}

/* FNV-1a, the browser test's hash (taskworker_web_test.c): the same reply in
 * wasm and natively hashes the same. */
static uint32_t
fnv1a(
    uint8_t const* bytes,
    int size)
{
    uint32_t h = 2166136261u;

    for( int i = 0; i < size; i++ )
    {
        h ^= bytes[i];
        h *= 16777619u;
    }
    return h;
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

/* The loaders' one-call render of `id` (dat2: the record, trimmed, then
 * rendered), as the reply's head and samples. */
static int
reference_matches(
    struct Fixture* fx,
    int id,
    struct Result const* result)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* group = NULL;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundPcm pcm;
    struct TaskWorker_SoundRenderPcm head;
    char const* record;
    int size;
    int delay;
    int ok;

    archive = RSCache_Dat2DiskArchiveNewLoad(fx->disk, RSCache_Dat2DiskTableId(fx->disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), id);
    assert(archive);
    TaskWorker_SoundRender_RecordOf(archive, &record, &size, &group);
    effect = RSCache_SoundEffectNewDecode(&fx->profile, (char*)record, size);
    assert(effect);
    delay = RSCache_SoundEffectTrim(effect);
    memset(&pcm, 0, sizeof(pcm));
    (void)RSCache_SoundEffectRender(&fx->profile, effect, &pcm);
    if( result->replies != 1 || result->sizes[0] < (int)sizeof(head) )
        ok = 0;
    else
    {
        memcpy(&head, result->bytes[0], sizeof(head));
        ok = head.queue_delay == delay && head.sample_count == pcm.sample_count &&
             head.sample_rate == pcm.sample_rate && head.loop_start == pcm.loop_start &&
             head.loop_end == pcm.loop_end &&
             result->sizes[0] == (int)sizeof(head) + pcm.sample_count &&
             memcmp(result->bytes[0] + sizeof(head), pcm.samples, (size_t)pcm.sample_count) == 0;
    }
    RSCache_SoundPcmRelease(&pcm);
    RSCache_SoundEffectFree(effect);
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
    return ok;
}

static struct TestClient*
sound_client(
    struct Fixture* fx,
    int script,
    int id,
    struct Result* result)
{
    struct TestClient* c = client_new(script, result);

    c->profile = fx->profile;
    c->sound_id = id;
    c->fetch_disk = fx->disk;
    return c;
}

/* ---- the tests -------------------------------------------------------------------- */

#define LONG_EFFECT 8787
static int const k_effects[] = { 2500, 2727, 3220, LONG_EFFECT };

static void
test_same_bytes_every_placement(char const* root)
{
    struct Fixture fx;

    printf("TEST: the same reply bytes inline (attached), inline (detached, no thread) and on a thread\n");
    fixture_open(&fx, root, NULL);
    {
        struct Result r_attached = { 0 };
        struct Result r_inline = { 0 };
        struct Result r_thread = { 0 };
        struct TestClient* c;

        c = client_new(SCRIPT_ECHO, &r_attached);
        c->work_us = 3000;
        run_one(&fx, 0, 1, c);
        c = client_new(SCRIPT_ECHO, &r_inline);
        c->work_us = 3000;
        run_one(&fx, 1, 0, c);
        c = client_new(SCRIPT_ECHO, &r_thread);
        c->work_us = 3000;
        run_one(&fx, 1, 1, c);
        CHECK(r_attached.placement == TASKWORKER_PLACE_INLINE, "attached echo placed %d", r_attached.placement);
        CHECK(r_inline.placement == TASKWORKER_PLACE_INLINE, "detached echo with threads off placed %d", r_inline.placement);
        CHECK(r_thread.placement == TASKWORKER_PLACE_THREAD, "detached echo placed %d", r_thread.placement);
        CHECK(r_attached.replies == 2 && same_result(&r_attached, &r_inline) && same_result(&r_attached, &r_thread),
            "echo replies differ between placements");
        result_free(&r_attached);
        result_free(&r_inline);
        result_free(&r_thread);
    }
    for( size_t i = 0; i < sizeof(k_effects) / sizeof(k_effects[0]); i++ )
    {
        int const id = k_effects[i];
        struct Result r_attached = { 0 };
        struct Result r_thread = { 0 };
        struct Result r_trim_inline = { 0 };
        struct Result r_trim_thread = { 0 };
        uint64_t t0;
        uint64_t t_attached;
        uint64_t t_thread;

        t0 = TaskWorker_NowUs();
        run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, id, &r_attached));
        t_attached = TaskWorker_NowUs() - t0;
        t0 = TaskWorker_NowUs();
        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, id, &r_thread));
        t_thread = TaskWorker_NowUs() - t0;
        run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_TRIMMED, id, &r_trim_inline));
        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_TRIMMED, id, &r_trim_thread));
        CHECK(r_attached.placement == TASKWORKER_PLACE_INLINE && r_thread.placement == TASKWORKER_PLACE_THREAD,
            "effect %d placements %d/%d", id, r_attached.placement, r_thread.placement);
        CHECK(r_attached.status == TASKWORKER_SOUND_RENDERED, "effect %d inline status %d", id, r_attached.status);
        CHECK(!r_attached.missing_seen && !r_thread.missing_seen, "effect %d: the store missed it", id);
        CHECK(same_result(&r_attached, &r_thread), "effect %d: RENDER_ID bytes differ inline/thread", id);
        CHECK(same_result(&r_trim_inline, &r_trim_thread), "effect %d: RENDER_TRIMMED bytes differ inline/thread", id);
        CHECK(same_result(&r_attached, &r_trim_inline), "effect %d: RENDER_TRIMMED differs from RENDER_ID", id);
        CHECK(reference_matches(&fx, id, &r_attached), "effect %d: not the one-call render", id);
        printf("   effect %d: %d bytes, fnv1a %08x, identical (inline %.2f ms, thread %.2f ms wall)\n", id,
            r_attached.sizes[0], fnv1a(r_attached.bytes[0], r_attached.sizes[0]), (double)t_attached / 1000.0,
            (double)t_thread / 1000.0);
        result_free(&r_attached);
        result_free(&r_thread);
        result_free(&r_trim_inline);
        result_free(&r_trim_thread);
    }
    fixture_close(&fx);
}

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
    CHECK(r.placement == TASKWORKER_PLACE_INLINE, "an attached open went to %d", r.placement);
    CHECK(!TaskWorker_ServiceHasWorker(fx.service), "an attached open started a worker");
    result_free(&r);
    c = client_new(SCRIPT_ECHO, &r);
    run_one(&fx, 1, 0, c);
    CHECK(r.placement == TASKWORKER_PLACE_INLINE, "a frame-locked detached open went to %d", r.placement);
    CHECK(!TaskWorker_ServiceHasWorker(fx.service), "a frame-locked open started a worker");
    result_free(&r);
    fixture_close(&fx);

    setenv("TORIRS_WORKERS", "0", 1);
    fixture_open(&fx, root, NULL);
    c = client_new(SCRIPT_ECHO, &r);
    run_one(&fx, 1, 1, c);
    CHECK(r.placement == TASKWORKER_PLACE_INLINE, "with the platform answering no, a detached open went to %d",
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
    start = TaskWorker_BlockNew((int)sizeof(*start));
    TaskWorker_ClientOpen(fx.detached.io, &client, TASKWORKER_KIND_TEST_ECHO, start);
    TaskWorker_ClientSend(fx.detached.io, &client, ECHO_OP_ECHO, TaskWorker_BlockCopy("a", 1));
    TaskWorker_ClientSend(fx.detached.io, &client, ECHO_OP_ECHO, TaskWorker_BlockCopy("b", 1));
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

static void
test_detached_becomes_attached(char const* root)
{
    struct Fixture fx;
    struct Result r_ref = { 0 };
    struct Result r = { 0 };
    struct TestClient* c;
    int passes = 0;

    printf("TEST: a detached client that becomes attached starts again inline; the late reply is dropped\n");
    fixture_open(&fx, root, NULL);
    /* The reference answer, inline. */
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_ref));

    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_PLACE_THREAD, "it did not start on the thread (%d)", r.placement);
    CHECK(c->task.parked && c->task.park.kind == TORIRS_TASK_WAIT_WORKER, "it is not parked on its worker");
    {
        char chain[256];
        ToriRS_TaskChainFormat(&c->task, chain, sizeof(chain));
        printf("   parked: %s\n", chain);
        CHECK(strstr(chain, "worker") != NULL, "the stall report does not name the worker wait: %s", chain);
    }
    /* THE MOVE: a mover takes it off the deferred queue (unlinked, not
     * ended: its `ended` trigger stays primed) and wakes it. */
    queue_unlink(fx.detached.queue, &c->task);
    task_move_to(fx.attached.queue, &c->task);
    TaskWorker_WakeIfWaiting(&c->task);
    CHECK(!c->task.parked, "the mover's wake did not wake it");
    {
        int steps = 0;
        (void)TaskRunner_PumpToStandstill(&fx.attached, 1 << 20, &steps);
    }
    CHECK(r.done, "attached, it did not finish in one drain");
    CHECK(same_result(&r, &r_ref), "the restarted answer is not the inline one");
    /* Let the thread's reply land and be dropped. */
    while( TaskWorker_ServiceStats(fx.service)->replies_dropped == 0 && passes++ < 20000 )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        sleep_us(200);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->replies_dropped == 1, "the late reply was not dropped (%d)",
        TaskWorker_ServiceStats(fx.service)->replies_dropped);
    CHECK(TaskWorker_ServiceStats(fx.service)->restarts == 1, "restarts %d", TaskWorker_ServiceStats(fx.service)->restarts);
    printf("   restarted inline; thread reply dropped after %d pump(s)\n", passes);
    result_free(&r_ref);
    result_free(&r);

    /* The other way to become attached: ClientAttach (a deadline's finish). */
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_PLACE_THREAD, "second: not on the thread");
    CHECK(TaskWorker_ClientFinish(&c->worker) == 1, "ClientFinish did not finish it");
    CHECK(c->worker.placement == TASKWORKER_PLACE_INLINE, "ClientFinish left it on the thread");
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.done, "after the finish, its next step did not end it");
    passes = 0;
    while( TaskWorker_ServiceStats(fx.service)->replies_dropped < 2 && passes++ < 20000 )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        sleep_us(200);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->replies_dropped == 2, "the second late reply was not dropped");
    result_free(&r);
    fixture_close(&fx);
}

/* B5: a STATEFUL conversation restarted inline after its first reply gives
 * the second reply the bytes an inline run gives (the restart replays the
 * first message); a STATELESS pair's half never carries a count. */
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
    c->hold_after_missing = 1;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    for( int p = 0; p < 20000 && r.replies < 1; p++ )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        sleep_us(200);
    }
    CHECK(r.placement == TASKWORKER_PLACE_THREAD && r.replies == 1, "the first reply did not come from the thread");
    /* Attached between the two messages: the second is sent inline, into a
     * fresh half that is first replayed the first message. */
    queue_unlink(fx.detached.queue, &c->task);
    task_move_to(fx.attached.queue, &c->task);
    c->go = 1;
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done && same_result(&r, &r_ref), "the restarted stateful conversation's bytes differ from inline");
    memcpy(&count, r.bytes[1] + r.sizes[1] - 4, 4);
    CHECK(count == 1, "the second reply's count is %d, not 1", count);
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
    CHECK(r_tally[1].placement == TASKWORKER_PLACE_THREAD, "the tally did not run on the thread");
    CHECK(same_result(&r_tally[0], &r_tally[1]), "the stateless pair's bytes differ between placements");
    result_free(&r_ref);
    result_free(&r);
    result_free(&r_tally[0]);
    result_free(&r_tally[1]);
    fixture_close(&fx);
}

/* B2 and B4: a client attached while it holds a MISSING reply sends its next
 * message inline; a run that becomes frame-locked moves a conversation in
 * flight inline, and the thread's reply is dropped. */
static void
test_attached_and_locked_never_use_the_thread(char const* root)
{
    struct Fixture fx;
    char empty[1024];
    struct Result r = { 0 };
    struct Result r_ref = { 0 };
    struct TestClient* c;
    int sends_before;

    printf("TEST: an attached client never posts to the thread; locking mid-conversation goes inline\n");
    snprintf(empty, sizeof(empty), "%s/logs/taskq/worker/empty_store", root);
    fixture_open(&fx, root, empty);
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    c->hold_after_missing = 1;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    for( int p = 0; p < 20000 && !r.missing_seen; p++ )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        sleep_us(200);
    }
    CHECK(r.missing_seen && r.placement == TASKWORKER_PLACE_THREAD, "no MISSING from the thread");
    sends_before = TaskWorker_ServiceStats(fx.service)->sends_thread;
    queue_unlink(fx.detached.queue, &c->task);
    task_move_to(fx.attached.queue, &c->task);
    c->go = 1;
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done && r.status == TASKWORKER_SOUND_RENDERED, "the attached client did not finish (%d)", r.status);
    CHECK(TaskWorker_ServiceStats(fx.service)->sends_thread == sends_before,
        "an attached client posted its record to the thread");
    result_free(&r);
    fixture_close(&fx);

    fixture_open(&fx, root, NULL);
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_ref));
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_PLACE_THREAD, "not on the thread before the lock");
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
    fit = (int)(budget.heap_bytes / TaskWorker_TypeOf(TASKWORKER_KIND_SOUND_RENDER)->peak_bytes);
    n = fit + 2 <= 20 ? fit + 2 : 20;
    printf("TEST: admission in total: %d sound conversation(s) fit one worker; %d opened at once\n", fit, n);
    memset(results, 0, sizeof(results));
    fixture_open(&fx, root, NULL);
    TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
    for( int i = 0; i < n; i++ )
        ToriRS_TaskQueue_Add(fx.detached.queue, &sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &results[i])->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(TaskWorker_ServiceStats(fx.service)->opens_thread == (n < fit ? n : fit),
        "%d opened on the thread, %d fit", TaskWorker_ServiceStats(fx.service)->opens_thread, fit);
    CHECK(TaskWorker_ServiceStats(fx.service)->opens_inline == (n > fit ? n - fit : 0), "%d opened inline",
        TaskWorker_ServiceStats(fx.service)->opens_inline);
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
    CHECK(r.placement == TASKWORKER_PLACE_THREAD, "not on the thread");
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
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_ref));
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_PLACE_THREAD, "not on the thread");
    TaskWorker_ServiceKillWorker(fx.service);
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done, "the client did not finish after its worker died");
    CHECK(same_result(&r, &r_ref), "the answer after the loss is not the inline one");
    CHECK(TaskWorker_ServiceStats(fx.service)->lost == 1, "lost %d", TaskWorker_ServiceStats(fx.service)->lost);
    run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, 2500, &r_after));
    CHECK(r_after.placement == TASKWORKER_PLACE_INLINE, "after a loss a detached open went to %d", r_after.placement);
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started == 1, "a second worker was started");
    result_free(&r_ref);
    result_free(&r);
    result_free(&r_after);
    fixture_close(&fx);
}

static void
test_missing_persisted_data(char const* root)
{
    struct Fixture fx;
    char empty[1024];

    printf("TEST: a store without the effect answers MISSING; the client fetches it and sends the record\n");
    snprintf(empty, sizeof(empty), "%s/logs/taskq/worker/empty_store", root);
    fixture_open(&fx, root, empty);
    for( int detached = 0; detached < 2; detached++ )
    {
        struct Result r = { 0 };

        run_one(&fx, detached, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r));
        CHECK(r.missing_seen, "%s: the empty store did not say MISSING", detached ? "thread" : "inline");
        CHECK(r.status == TASKWORKER_SOUND_RENDERED, "%s: status %d after the record", detached ? "thread" : "inline",
            r.status);
        CHECK(reference_matches(&fx, LONG_EFFECT, &r), "%s: the fetched answer is not the stored one",
            detached ? "thread" : "inline");
        result_free(&r);
    }
    fixture_close(&fx);
}

/* B1: the worker dies between a MISSING reply and the client's next message:
 * that message must not go to the dead worker. */
static void
test_worker_lost_after_missing(char const* root)
{
    struct Fixture fx;
    char empty[1024];
    struct Result r = { 0 };
    struct TestClient* c;

    printf("TEST: the worker dies after a MISSING reply: the next message goes inline\n");
    snprintf(empty, sizeof(empty), "%s/logs/taskq/worker/empty_store", root);
    fixture_open(&fx, root, empty);
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    c->hold_after_missing = 1;
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    for( int p = 0; p < 20000 && !r.missing_seen; p++ )
    {
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
        sleep_us(200);
    }
    CHECK(r.missing_seen && r.placement == TASKWORKER_PLACE_THREAD, "no MISSING from the thread");
    /* Killed, and NOT pumped: the send itself must notice. */
    TaskWorker_ServiceKillWorker(fx.service);
    c->go = 1;
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done && r.status == TASKWORKER_SOUND_RENDERED, "after the loss the record did not render (%d)",
        r.status);
    CHECK(reference_matches(&fx, LONG_EFFECT, &r), "the answer after the loss is not the stored one");
    CHECK(TaskWorker_ServiceStats(fx.service)->lost == 1, "the loss was not counted");
    result_free(&r);
    fixture_close(&fx);
}

static void
test_idle_termination(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };

    printf("TEST: a worker idle past the limit is stopped; the next detached open starts one\n");
    fixture_open(&fx, root, NULL);
    TaskWorker_ServiceSetIdleMs(fx.service, 50);
    run_one(&fx, 1, 1, client_new(SCRIPT_ECHO, &r));
    CHECK(TaskWorker_ServiceHasWorker(fx.service), "the worker stopped at once");
    TaskWorker_ServicePump(fx.service, 1, fx.now_ms + 10);
    CHECK(TaskWorker_ServiceHasWorker(fx.service), "the worker stopped before the limit");
    TaskWorker_ServicePump(fx.service, 1, fx.now_ms + 1000);
    CHECK(!TaskWorker_ServiceHasWorker(fx.service), "the worker was not stopped when idle");
    result_free(&r);
    fx.now_ms += 1000;
    run_one(&fx, 1, 1, client_new(SCRIPT_ECHO, &r));
    CHECK(r.placement == TASKWORKER_PLACE_THREAD && r.replies == 2, "after the stop, no thread conversation");
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started == 2 &&
              TaskWorker_ServiceStats(fx.service)->workers_stopped == 1,
        "started %d stopped %d", TaskWorker_ServiceStats(fx.service)->workers_started,
        TaskWorker_ServiceStats(fx.service)->workers_stopped);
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
    CHECK(r_long.placement == TASKWORKER_PLACE_THREAD && r_short.placement == TASKWORKER_PLACE_THREAD,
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

    printf("TEST: stress: %d round(s) of %d conversations, frees and attaches mid-flight\n", rounds,
        STRESS_CLIENTS);
    fixture_open(&fx, root, NULL);
    TaskWorker_ServiceSetIdleMs(fx.service, 5);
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
            fate[i] = (int)((seed >> 16) % 4); /* 0 run, 1 free, 2 attach, 3 run attached */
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
                queue_unlink(fx.detached.queue, &clients[i]->task);
                task_move_to(fx.attached.queue, &clients[i]->task);
                TaskWorker_WakeIfWaiting(&clients[i]->task);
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
        /* Let the dropped replies land, then the idle stop. */
        for( int p = 0; p < 2000 && TaskWorker_ServiceHasWorker(fx.service); p++ )
        {
            fx.now_ms += 10;
            TaskWorker_ServicePump(fx.service, 1, fx.now_ms);
            sleep_us(200);
        }
    }
    CHECK(differ == 0, "%d of %d survivors' replies differ from the inline one", differ, survivors);
    CHECK(TaskWorker_ServiceStats(fx.service)->workers_started >= 1, "the stress never used a thread");
    printf("   %d survivor(s); workers started %d, stopped %d; replies dropped %d; restarts %d\n", survivors,
        TaskWorker_ServiceStats(fx.service)->workers_started, TaskWorker_ServiceStats(fx.service)->workers_stopped,
        TaskWorker_ServiceStats(fx.service)->replies_dropped, TaskWorker_ServiceStats(fx.service)->restarts);
    result_free(&ref);
    fixture_close(&fx);
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    long before;

    g_argv0 = argv[0];
    if( argc > 2 && strcmp(argv[1], "--one-message-out") == 0 )
        one_message_out_child(argv[2]);
    long after;

    unsetenv("TORIRS_WORKERS");
    unsetenv("TORIRS_WORKER_IDLE_MS");
    before = (long)__atomic_load_n(&ToriMem_Net()->live_blocks, __ATOMIC_RELAXED);
    test_same_bytes_every_placement(root);
    test_placement_rule(root);
    test_one_message_out(root);
    test_detached_becomes_attached(root);
    test_restart_replays_a_stateful_conversation(root);
    test_attached_and_locked_never_use_the_thread(root);
    test_admission_in_total(root);
    test_cancel_with_reply_in_flight(root);
    test_worker_lost(root);
    test_missing_persisted_data(root);
    test_worker_lost_after_missing(root);
    test_idle_termination(root);
    test_time_sharing(root);
    test_stress(root);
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
