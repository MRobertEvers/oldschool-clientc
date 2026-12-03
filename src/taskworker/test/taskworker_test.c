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
 *   4. A placement is fixed at the open. Needed now, the work is asked again
 *      attached (inline, beside the thread conversation, which runs on); a
 *      thread conversation restarts inline only when its worker is lost or
 *      the run locks, and a stateful one is then replayed from the open.
 *   5. Cancel and free with a reply in flight: the reply is dropped when it
 *      lands, the worker is told to close only once it has nothing out, and
 *      nothing leaks (the Net and Assets groups end where they began).
 *   6. Worker lost: a worker killed mid-conversation wakes its clients LOST;
 *      they finish inline, and no thread is asked for again this session.
 *   7. Missing persisted data: a store that does not hold the effect answers
 *      MISSING; the client "fetches" it on the game thread and sends the
 *      record; the answer is the stored one.
 *   8. The thread is the platform's: a task subsystem with no conversation
 *      for a long time leaves the worker thread running, and the next
 *      detached open uses that thread (no second start).
 *   9. Time-sharing: a short job sent after a long one on the same worker
 *      replies first.
 *  10. Stress: hundreds of conversations at once, detached and attached,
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
#include "taskworker/taskworker_sound_render.h"
#include "taskworker/taskworker_sample_decode.h"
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
    .peak_bytes = 4096,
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

/* The echo pairs exercise the machinery only: they have no direct code, and
 * their clients open on a test service (TaskWorker_Threaded_Open: a thread,
 * or the serialized placement), never TaskWorker_Inline. */
struct TaskWorker_InlineType const TaskWorker_Inline_TestEcho_Type = {
    .name = "TaskWorker_Inline_TestEcho (none)",
    .create = NULL,
};

struct TaskWorker_InlineType const TaskWorker_Inline_TestTally_Type = {
    .name = "TaskWorker_Inline_TestTally (none)",
    .create = NULL,
};

/* ---- a client task ------------------------------------------------------------- */

enum ClientScript
{
    SCRIPT_ECHO = 1,  /* open, ECHO "hello", LAST "world": two replies */
    SCRIPT_SOUND_ID,  /* open, RENDER_ID; on MISSING, the record */
    SCRIPT_SOUND_TRIMMED,
    SCRIPT_TALLY, /* SCRIPT_ECHO's lines with the stateless pair */
    SCRIPT_SAMPLE, /* open, DECODE; on MISSING, open again with the bytes; PART until whole */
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
    /* A thread was lost under it (it went on inline). */
    int lost_seen;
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
    /* SCRIPT_SAMPLE */
    int sample_kind;
    int sample_source;
    int setup_id;
    struct TaskWorker_SampleDecodeResult sample;
    int with_bytes;
    int more;
};

/* The game thread's read of a sample's archive (decompressed), or NULL. */
static struct RSCache_Dat2DiskArchive*
fetch_sample_archive(
    struct TestClient* self,
    int table,
    int id)
{
    return RSCache_Dat2DiskArchiveNewLoad(self->fetch_disk, RSCache_Dat2DiskTableId(self->fetch_disk, table), id);
}

/* SCRIPT_SAMPLE's open after a MISSING: the bytes the game thread read. */
static void
sample_open_with_bytes(
    struct TestClient* self,
    struct ToriRS_IOBatch* io)
{
    struct RSCache_Dat2DiskArchive* setup = NULL;
    struct RSCache_Dat2DiskArchive* sample;

    if( self->sample_source == TASKWORKER_SAMPLE_VORBIS )
        setup = fetch_sample_archive(self, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, self->setup_id);
    sample = fetch_sample_archive(
        self,
        self->sample_source == TASKWORKER_SAMPLE_VORBIS ? RSCACHE_DAT2_TABLE_MUSIC_SAMPLES : RSCACHE_DAT2_TABLE_SOUND_EFFECTS,
        self->sound_id);
    assert(sample);
    assert(setup || self->sample_source != TASKWORKER_SAMPLE_VORBIS);
    TaskWorker_SampleDecode_ClientOpen(io, &self->worker, self->sample_kind, &self->profile, self->sample_source,
        self->sound_id, self->setup_id, setup ? setup->data : NULL, setup ? setup->data_size : 0, sample->data,
        sample->data_size);
    if( setup )
        RSCache_Dat2DiskArchiveFree(setup);
    RSCache_Dat2DiskArchiveFree(sample);
}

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

/* What a render answered, as the reply lays it out (the head, then the
 * samples) whichever implementation answered; nothing for any other status. */
static void
keep_render(struct TestClient* self)
{
    struct TaskWorker_SoundRenderPcmView view;
    uint8_t* all;
    int n;

    if( TaskWorker_SoundRender_ClientRenderReply(&self->worker, &view) != TASKWORKER_SOUND_RENDERED )
    {
        result_keep(self->result, NULL, 0);
        return;
    }
    n = view.head.sample_count;
    all = malloc(sizeof(view.head) + (size_t)n + 1u);
    memcpy(all, &view.head, sizeof(view.head));
    if( n > 0 )
        memcpy(all + sizeof(view.head), view.samples, (size_t)n);
    result_keep(self->result, all, (int)sizeof(view.head) + n);
    free(all);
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
        while( self->hold_after_missing && !self->go )
            PT_YIELD(&self->pt);
        TaskWorker_Threaded_Send(io, &self->worker, ECHO_OP_LAST, TaskWorker_Threaded_BlockCopy("world!", 6));
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        reply = TaskWorker_ClientReply(&self->worker, &op, &size);
        result_keep(self->result, reply, size);
    }
    else if( self->script == SCRIPT_SOUND_ID )
    {
        TaskWorker_SoundRender_ClientOpen(io, &self->worker, &self->profile, self->sound_id);
        self->result->placement = self->worker.impl;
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
        keep_render(self);
    }
    else if( self->script == SCRIPT_SAMPLE )
    {
        TaskWorker_SampleDecode_ClientOpen(io, &self->worker, self->sample_kind, &self->profile, self->sample_source,
            self->sound_id, self->setup_id, NULL, 0, NULL, 0);
        self->result->placement = self->worker.impl;
        for( ;; )
        {
            TaskWorker_SampleDecode_ClientDecode(io, &self->worker);
            TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
            if( TaskWorker_SampleDecode_ClientStatus(&self->worker) == TASKWORKER_SAMPLE_MISSING &&
                (!self->with_bytes || TaskWorker_ClientThreadLost(&self->worker)) )
            {
                self->result->missing_seen = 1;
                if( TaskWorker_ClientThreadLost(&self->worker) )
                    self->result->lost_seen = 1;
                TaskWorker_ClientClose(&self->worker);
                sample_open_with_bytes(self, io);
                self->with_bytes = 1;
                continue;
            }
            self->result->status = TaskWorker_SampleDecode_ClientStatus(&self->worker);
            self->more = 0;
            if( self->result->status == TASKWORKER_SAMPLE_DECODED )
                self->more = TaskWorker_SampleDecode_ClientTakeDecoded(&self->worker, &self->sample);
            while( self->more > 0 )
            {
                TaskWorker_SampleDecode_ClientPart(io, &self->worker, &self->sample);
                TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
                self->more = TaskWorker_SampleDecode_ClientTakePart(&self->worker, &self->sample);
            }
            if( self->more == 0 )
                break;
            /* The thread was lost between parts: again with the bytes. */
            self->result->lost_seen = 1;
            TaskWorker_SampleDecode_ResultRelease(&self->sample);
            TaskWorker_ClientClose(&self->worker);
            sample_open_with_bytes(self, io);
            self->with_bytes = 1;
        }
        /* Reply 0: the head and every sample, assembled. */
        {
            int const n = self->sample.head.sample_count;
            uint8_t* all = malloc(sizeof(self->sample.head) + (size_t)n * 2u + 1u);

            /* The parts are how it travelled, not what it is. */
            self->sample.head.part_count = 0;
            memcpy(all, &self->sample.head, sizeof(self->sample.head));
            if( n > 0 )
                memcpy(all + sizeof(self->sample.head), self->sample.samples, (size_t)n * 2u);
            result_keep(self->result, all, (int)sizeof(self->sample.head) + n * 2);
            free(all);
        }
        TaskWorker_SampleDecode_ResultRelease(&self->sample);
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
        self->result->placement = self->worker.impl;
        TaskWorker_SoundRender_ClientRenderTrimmed(io, &self->worker, delay, encoded, (int)n);
        free(encoded);
        RSCache_SoundEffectFree(effect);
        if( group )
            RSCache_FileListFree(group);
        RSCache_Dat2DiskArchiveFree(archive);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        self->result->status = TaskWorker_SoundRender_ClientStatus(&self->worker);
        keep_render(self);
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
    TaskWorker_SampleDecode_ResultRelease(&self->sample);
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

/* Make the next fixtures' services real ones (TaskWorker_ServiceNew). */
static int s_real_service;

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
    /* The contract's own tests run on a TEST service (the serialized
     * placement where a real one runs TaskWorker_Inline); the two
     * implementations' tests run on the session's kind. */
    fx->service = s_real_service ? TaskWorker_ServiceNew(&config) : TaskWorker_ServiceNewTest(&config);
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
        CHECK(r_attached.placement == TASKWORKER_IMPL_TEST_SERIAL, "attached echo placed %d", r_attached.placement);
        CHECK(r_inline.placement == TASKWORKER_IMPL_TEST_SERIAL, "detached echo with threads off placed %d", r_inline.placement);
        CHECK(r_thread.placement == TASKWORKER_IMPL_THREADED, "detached echo placed %d", r_thread.placement);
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
        CHECK(r_attached.placement == TASKWORKER_IMPL_TEST_SERIAL && r_thread.placement == TASKWORKER_IMPL_THREADED,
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

/* The loaders' one-call decode of a sample (as task_dat2_music_load.c and
 * task_dat2_sound_load.c did before the pair), as the client assembles it. */
static int
sample_reference_matches(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    int source,
    int id,
    int setup_id,
    struct Result const* result)
{
    struct TaskWorker_SampleDecodePcm head;
    int16_t* pcm = NULL;
    int ok;

    memset(&head, 0, sizeof(head));
    if( source == TASKWORKER_SAMPLE_VORBIS )
    {
        int const t = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
        struct RSCache_Dat2DiskArchive* sa = RSCache_Dat2DiskArchiveNewLoad(disk, t, setup_id);
        struct RSCache_Dat2DiskArchive* a = RSCache_Dat2DiskArchiveNewLoad(disk, t, id);
        struct RSCache_VorbisSetup* setup;
        struct RSCache_AudioSample* s;

        assert(sa);
        assert(a);
        setup = RSCache_VorbisSetupNewDecode(sa->data, sa->data_size);
        assert(setup);
        s = RSCache_VorbisSampleNewDecode(setup, a->data, a->data_size);
        assert(s);
        head.sample_rate = s->sample_rate;
        head.sample_count = s->samples && s->sample_count > 0 ? s->sample_count : 0;
        head.loop_start = s->loop_start;
        head.loop_end = s->loop_end;
        head.loop = s->loop ? 1 : 0;
        pcm = malloc((size_t)head.sample_count * 2u + 2u);
        memcpy(pcm, s->samples, (size_t)head.sample_count * 2u);
        RSCache_AudioSampleFree(s);
        RSCache_VorbisSetupFree(setup);
        RSCache_Dat2DiskArchiveFree(sa);
        RSCache_Dat2DiskArchiveFree(a);
    }
    else
    {
        struct RSCache_Dat2DiskArchive* a =
            RSCache_Dat2DiskArchiveNewLoad(disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), id);
        struct RSCache_SoundEffect* effect;
        struct RSCache_SoundPcm p;

        assert(a);
        effect = RSCache_SoundEffectNewDecode(profile, a->data, a->data_size);
        assert(effect);
        memset(&p, 0, sizeof(p));
        (void)RSCache_SoundEffectRender(profile, effect, &p);
        head.sample_rate = p.sample_rate;
        head.sample_count = p.sample_count;
        head.loop_end = p.sample_count;
        pcm = malloc((size_t)head.sample_count * 2u + 2u);
        for( int i = 0; i < p.sample_count; i++ )
            pcm[i] = (int16_t)(((int)p.samples[i] - 128) << 8);
        RSCache_SoundPcmRelease(&p);
        RSCache_SoundEffectFree(effect);
        RSCache_Dat2DiskArchiveFree(a);
    }
    /* The result keeps no part count (how it travelled). */
    head.part_count = 0;
    ok = result->replies == 1 && result->sizes[0] == (int)sizeof(head) + head.sample_count * 2 &&
         memcmp(result->bytes[0], &head, sizeof(head)) == 0 &&
         memcmp(result->bytes[0] + sizeof(head), pcm, (size_t)head.sample_count * 2u) == 0;
    free(pcm);
    return ok;
}

static struct TestClient*
sample_client(
    struct Fixture* fx,
    int kind,
    int source,
    int id,
    int setup_id,
    struct Result* result)
{
    struct TestClient* c = client_new(SCRIPT_SAMPLE, result);

    c->profile = fx->profile;
    c->sound_id = id;
    c->fetch_disk = fx->disk;
    c->sample_kind = kind;
    c->sample_source = source;
    c->setup_id = setup_id;
    return c;
}

/* One sample through every placement and the MISSING path: the same bytes,
 * and the one-call decode's. */
static void
sample_every_placement(
    struct Fixture* fx,
    struct Fixture* fx_nostore,
    int kind,
    int source,
    int id,
    int setup_id)
{
    struct Result r_attached = { 0 };
    struct Result r_inline = { 0 };
    struct Result r_thread = { 0 };
    struct Result r_missing = { 0 };
    uint64_t t0;
    uint64_t t_attached;
    uint64_t t_thread;
    uint32_t h;

    t0 = TaskWorker_NowUs();
    run_one(fx, 0, 1, sample_client(fx, kind, source, id, setup_id, &r_attached));
    t_attached = TaskWorker_NowUs() - t0;
    run_one(fx, 1, 0, sample_client(fx, kind, source, id, setup_id, &r_inline));
    t0 = TaskWorker_NowUs();
    run_one(fx, 1, 1, sample_client(fx, kind, source, id, setup_id, &r_thread));
    t_thread = TaskWorker_NowUs() - t0;
    run_one(fx_nostore, 1, 1, sample_client(fx_nostore, kind, source, id, setup_id, &r_missing));
    CHECK(r_attached.placement == TASKWORKER_IMPL_TEST_SERIAL && r_inline.placement == TASKWORKER_IMPL_TEST_SERIAL &&
              r_thread.placement == TASKWORKER_IMPL_THREADED,
        "sample %d placements %d/%d/%d", id, r_attached.placement, r_inline.placement, r_thread.placement);
    CHECK(r_attached.status == TASKWORKER_SAMPLE_DECODED, "sample %d status %d", id, r_attached.status);
    CHECK(!r_attached.missing_seen && !r_thread.missing_seen, "sample %d: the store missed it", id);
    CHECK(r_missing.missing_seen, "sample %d: a store with nothing answered", id);
    CHECK(same_result(&r_attached, &r_inline) && same_result(&r_attached, &r_thread) &&
              same_result(&r_attached, &r_missing),
        "sample %d: bytes differ between placements", id);
    CHECK(sample_reference_matches(fx->disk, &fx->profile, source, id, setup_id, &r_attached),
        "sample %d: not the one-call decode", id);
    h = r_attached.replies ? fnv1a(r_attached.bytes[0], r_attached.sizes[0]) : 0;
    printf("   %s %d: %d bytes in %d part(s), fnv1a %08x, identical (inline %.2f ms, thread %.2f ms wall)\n",
        source == TASKWORKER_SAMPLE_VORBIS ? "vorbis" : "effect", id, r_attached.sizes[0],
        r_attached.sizes[0] > 0
            ? (((struct TaskWorker_SampleDecodePcm const*)r_attached.bytes[0])->sample_count +
                  TASKWORKER_SAMPLE_PART_SAMPLES_MAX - 1) / TASKWORKER_SAMPLE_PART_SAMPLES_MAX
            : 0,
        h, (double)t_attached / 1000.0, (double)t_thread / 1000.0);
    result_free(&r_attached);
    result_free(&r_inline);
    result_free(&r_thread);
    result_free(&r_missing);
}

static void
test_sample_decode(char const* root)
{
    struct Fixture fx;
    struct Fixture fx_nostore;
    /* Pitched: 607 is the longest osrs242 music sample (2 parts); the rest a
     * spread of lengths. Percussion: effects a song's drums render. */
    static int const k_vorbis[] = { 607, 1, 50, 200, 400 };
    static int const k_effect[] = { 2500, 3220 };
    char dir[1024];

    printf("TEST: TaskWorker_SampleDecode: the same PCM inline, detached, on a thread, after a MISSING, and as the one-call decode\n");
    fixture_open(&fx, root, NULL);
    fixture_open(&fx_nostore, root, "");
    for( size_t i = 0; i < sizeof(k_vorbis) / sizeof(k_vorbis[0]); i++ )
        sample_every_placement(
            &fx, &fx_nostore, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, k_vorbis[i], 0);
    for( size_t i = 0; i < sizeof(k_effect) / sizeof(k_effect[0]); i++ )
        sample_every_placement(
            &fx, &fx_nostore, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, TASKWORKER_SAMPLE_EFFECT, k_effect[i], -1);
    fixture_close(&fx_nostore);
    fixture_close(&fx);

    /* rev-727: the lane that carries the recorded samples and setup 16000. */
    snprintf(dir, sizeof(dir), "%s/cache.osrs239.rs2012", root);
    if( !fixture_open_cache(&fx, "osrs239", dir, NULL) )
    {
        printf("   rev-727: no %s here, not run\n", dir);
        return;
    }
    (void)fixture_open_cache(&fx_nostore, "osrs239", dir, "");
    sample_every_placement(&fx, &fx_nostore, TASKWORKER_KIND_SOUND_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, 14969, 16000);
    /* The longest: 4.4 MB of PCM, 9 parts. */
    sample_every_placement(&fx, &fx_nostore, TASKWORKER_KIND_SOUND_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, 15645, 16000);
    fixture_close(&fx_nostore);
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
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_thread);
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
    ToriRS_TaskQueue_Add(fx.attached.queue, &sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_now)->task);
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
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_gone);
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
    c->hold_after_missing = 1;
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
    c->hold_after_missing = 1;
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
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_ref));
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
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
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r_ref));
    c = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    CHECK(r.placement == TASKWORKER_IMPL_THREADED, "not on the thread");
    TaskWorker_ServiceKillWorker(fx.service);
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done, "the client did not finish after its worker died");
    CHECK(same_result(&r, &r_ref), "the answer after the loss is not the inline one");
    CHECK(TaskWorker_ServiceStats(fx.service)->lost == 1, "lost %d", TaskWorker_ServiceStats(fx.service)->lost);
    run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, 2500, &r_after));
    CHECK(r_after.placement == TASKWORKER_IMPL_TEST_SERIAL, "after a loss a detached open went to %d", r_after.placement);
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
    CHECK(r.missing_seen && r.placement == TASKWORKER_IMPL_THREADED, "no MISSING from the thread");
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

/* ---- the two implementations (a real service) -------------------------------- */

/* This thread's processor time, microseconds (wall time where the platform
 * has no thread clock). */
static uint64_t
thread_cpu_us(void)
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
    struct timespec ts;

    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#else
    return TaskWorker_NowUs();
#endif
}

/* The game thread's processor time for one attached client, best of three
 * (the attached queue drains it on this thread: open, the record's read,
 * the render or decode, the reply's copy). */
static double
game_thread_ms(
    struct Fixture* fx,
    int script,
    int kind,
    int source,
    int id,
    int setup_id,
    int* impl_out)
{
    uint64_t best = UINT64_MAX;

    for( int rep = 0; rep < 3; rep++ )
    {
        struct Result r = { 0 };
        struct TestClient* c = script == SCRIPT_SAMPLE ? sample_client(fx, kind, source, id, setup_id, &r)
                                                       : sound_client(fx, script, id, &r);
        uint64_t t0 = thread_cpu_us();
        uint64_t t;

        run_one(fx, 0, 1, c);
        t = thread_cpu_us() - t0;
        if( t < best )
            best = t;
        *impl_out = r.placement;
        result_free(&r);
    }
    return (double)best / 1000.0;
}

static void
test_two_implementations(char const* root)
{
    struct Fixture fx;
    struct Fixture fx_serial;
    static int const k_vorbis[] = { 607, 1, 50, 200, 400 };
    static int const k_effect[] = { 2500, 3220 };

    printf("TEST: TaskWorker_Inline and TaskWorker_Threaded install the same sound and the same sample\n");
    s_real_service = 1;
    fixture_open(&fx, root, NULL);
    s_real_service = 0;
    fixture_open(&fx_serial, root, NULL);
    for( size_t i = 0; i < sizeof(k_effects) / sizeof(k_effects[0]); i++ )
    {
        int const id = k_effects[i];
        struct Result r_inline = { 0 };
        struct Result r_thread = { 0 };
        struct Result r_trim_inline = { 0 };
        struct Result r_trim_thread = { 0 };
        int impl_direct;
        int impl_serial;
        double ms_direct;
        double ms_serial;

        run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, id, &r_inline));
        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, id, &r_thread));
        run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_TRIMMED, id, &r_trim_inline));
        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_TRIMMED, id, &r_trim_thread));
        CHECK(r_inline.placement == TASKWORKER_IMPL_INLINE && r_thread.placement == TASKWORKER_IMPL_THREADED &&
                  r_trim_inline.placement == TASKWORKER_IMPL_INLINE &&
                  r_trim_thread.placement == TASKWORKER_IMPL_THREADED,
            "effect %d implementations %d/%d/%d/%d", id, r_inline.placement, r_thread.placement,
            r_trim_inline.placement, r_trim_thread.placement);
        /* The direct render has no store: it asks for the record. */
        CHECK(r_inline.missing_seen && !r_thread.missing_seen, "effect %d: MISSING inline %d thread %d", id,
            r_inline.missing_seen, r_thread.missing_seen);
        CHECK(same_result(&r_inline, &r_thread), "effect %d: inline and threaded differ", id);
        CHECK(same_result(&r_trim_inline, &r_trim_thread), "effect %d: dat1 inline and threaded differ", id);
        CHECK(same_result(&r_inline, &r_trim_inline), "effect %d: dat1 differs from dat2", id);
        CHECK(reference_matches(&fx, id, &r_inline), "effect %d: not the one-call render", id);
        ms_direct = game_thread_ms(&fx, SCRIPT_SOUND_ID, 0, 0, id, 0, &impl_direct);
        ms_serial = game_thread_ms(&fx_serial, SCRIPT_SOUND_ID, 0, 0, id, 0, &impl_serial);
        CHECK(impl_direct == TASKWORKER_IMPL_INLINE && impl_serial == TASKWORKER_IMPL_TEST_SERIAL,
            "effect %d: measured %d against %d", id, impl_direct, impl_serial);
        printf("   effect %d: identical; game thread %.3f ms direct, %.3f ms serialized (cpu, best of 3)\n", id,
            ms_direct, ms_serial);
        result_free(&r_inline);
        result_free(&r_thread);
        result_free(&r_trim_inline);
        result_free(&r_trim_thread);
    }
    for( size_t i = 0; i < sizeof(k_vorbis) / sizeof(k_vorbis[0]) + sizeof(k_effect) / sizeof(k_effect[0]); i++ )
    {
        int const vorbis = i < sizeof(k_vorbis) / sizeof(k_vorbis[0]);
        int const id = vorbis ? k_vorbis[i] : k_effect[i - sizeof(k_vorbis) / sizeof(k_vorbis[0])];
        int const source = vorbis ? TASKWORKER_SAMPLE_VORBIS : TASKWORKER_SAMPLE_EFFECT;
        int const setup = vorbis ? 0 : -1;
        struct Result r_inline = { 0 };
        struct Result r_thread = { 0 };
        int impl_direct;
        int impl_serial;
        double ms_direct;
        double ms_serial;

        run_one(&fx, 0, 1, sample_client(&fx, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, source, id, setup, &r_inline));
        run_one(&fx, 1, 1, sample_client(&fx, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, source, id, setup, &r_thread));
        CHECK(r_inline.placement == TASKWORKER_IMPL_INLINE && r_thread.placement == TASKWORKER_IMPL_THREADED,
            "sample %d implementations %d/%d", id, r_inline.placement, r_thread.placement);
        CHECK(r_inline.missing_seen && !r_thread.missing_seen, "sample %d: MISSING inline %d thread %d", id,
            r_inline.missing_seen, r_thread.missing_seen);
        CHECK(same_result(&r_inline, &r_thread), "sample %d: inline and threaded differ", id);
        CHECK(sample_reference_matches(fx.disk, &fx.profile, source, id, setup, &r_inline),
            "sample %d: not the one-call decode", id);
        ms_direct = game_thread_ms(&fx, SCRIPT_SAMPLE, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, source, id, setup, &impl_direct);
        ms_serial = game_thread_ms(
            &fx_serial, SCRIPT_SAMPLE, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, source, id, setup, &impl_serial);
        printf("   %s %d: identical; game thread %.3f ms direct, %.3f ms serialized (cpu, best of 3)\n",
            vorbis ? "vorbis" : "effect", id, ms_direct, ms_serial);
        result_free(&r_inline);
        result_free(&r_thread);
    }
    fixture_close(&fx_serial);
    fixture_close(&fx);
}

/* A session with no worker (TORIRS_WORKERS=0): everything inline, and not one
 * block made, nothing serialized. */
static void
test_no_worker_makes_no_block(char const* root)
{
    struct Fixture fx;
    uint64_t blocks_before;
    uint64_t blocks_after;
    struct TaskWorker_Stats const* st;

    printf("TEST: a session with no worker makes no block and serializes nothing\n");
    setenv("TORIRS_WORKERS", "0", 1);
    s_real_service = 1;
    fixture_open(&fx, root, NULL);
    s_real_service = 0;
    blocks_before = TaskWorker_Threaded_BlocksMade();
    for( size_t i = 0; i < sizeof(k_effects) / sizeof(k_effects[0]); i++ )
    {
        struct Result r_detached = { 0 };
        struct Result r_attached = { 0 };
        struct Result r_trim = { 0 };

        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, k_effects[i], &r_detached));
        run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, k_effects[i], &r_attached));
        run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_TRIMMED, k_effects[i], &r_trim));
        CHECK(reference_matches(&fx, k_effects[i], &r_detached) && reference_matches(&fx, k_effects[i], &r_attached) &&
                  reference_matches(&fx, k_effects[i], &r_trim),
            "effect %d: not the one-call render with no worker", k_effects[i]);
        result_free(&r_detached);
        result_free(&r_attached);
        result_free(&r_trim);
    }
    {
        struct Result r = { 0 };

        run_one(&fx, 1, 1, sample_client(&fx, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, 607, 0, &r));
        CHECK(sample_reference_matches(fx.disk, &fx.profile, TASKWORKER_SAMPLE_VORBIS, 607, 0, &r),
            "sample 607: not the one-call decode with no worker");
        result_free(&r);
    }
    blocks_after = TaskWorker_Threaded_BlocksMade();
    st = TaskWorker_ServiceStats(fx.service);
    TaskWorker_ServicePrintStats(fx.service);
    CHECK(blocks_after == blocks_before, "%llu block(s) made with no worker",
        (unsigned long long)(blocks_after - blocks_before));
    CHECK(st->opens_thread == 0 && st->opens_serial == 0 && st->sends_thread == 0 && st->sends_serial == 0,
        "something was serialized: opens %d thread %d serial", st->opens_thread, st->opens_serial);
    CHECK(st->opens_inline > 0 && st->no_worker == 1, "inline %d, no_worker %d", st->opens_inline, st->no_worker);
    CHECK(TaskWorker_ServiceInlineProgramMade(fx.service) == 0, "the serialized placement's program was made");
    fixture_close(&fx);
    unsetenv("TORIRS_WORKERS");
}

static int
until_sample_part(void* ud)
{
    struct TestClient const* c = ud;

    return c->sample.parts_taken >= 1 || c->result->done;
}

/* A real THREADED conversation whose worker dies ends LOST; the client asks
 * again and TaskWorker_Inline answers the same. Mid-render, and between a
 * long sample's parts. */
static void
test_real_thread_lost_goes_inline(char const* root)
{
    struct Fixture fx;
    struct Result r[4] = { { 0 } };
    struct TestClient* clients[4];
    int done;

    printf("TEST: a real session's thread lost: the conversations end LOST and finish in TaskWorker_Inline\n");
    s_real_service = 1;
    fixture_open(&fx, root, NULL);
    s_real_service = 0;
    for( int i = 0; i < 4; i++ )
    {
        clients[i] = sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r[i]);
        ToriRS_TaskQueue_Add(fx.detached.queue, &clients[i]->task);
    }
    /* Opened and sent, on the thread: then the worker dies. */
    (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    TaskWorker_ServiceKillWorker(fx.service);
    for( int p = 0; p < 20000; p++ )
    {
        done = 1;
        for( int i = 0; i < 4; i++ )
            done = done && r[i].done;
        if( done )
            break;
        TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
        (void)TaskRunner_RunUntil(&fx.detached, TaskWorker_NowUs() + 2000);
    }
    for( int i = 0; i < 4; i++ )
    {
        CHECK(r[i].done && reference_matches(&fx, LONG_EFFECT, &r[i]), "client %d did not install the render", i);
        result_free(&r[i]);
    }
    CHECK(TaskWorker_ServiceStats(fx.service)->threads_lost >= 1 && TaskWorker_ServiceStats(fx.service)->opens_inline >= 1 &&
              TaskWorker_ServiceStats(fx.service)->restarts == 0,
        "threads lost %d, inline %d, restarts %d", TaskWorker_ServiceStats(fx.service)->threads_lost,
        TaskWorker_ServiceStats(fx.service)->opens_inline, TaskWorker_ServiceStats(fx.service)->restarts);
    TaskWorker_ServicePrintStats(fx.service);
    fixture_close(&fx);
}

static void
test_real_thread_lost_between_parts(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };
    struct TestClient* c;
    char dir[1024];

    printf("TEST: a long sample's thread lost between its parts: again with the bytes, inline, the same PCM\n");
    snprintf(dir, sizeof(dir), "%s/cache.osrs239.rs2012", root);
    s_real_service = 1;
    if( !fixture_open_cache(&fx, "osrs239", dir, NULL) )
    {
        s_real_service = 0;
        printf("   no %s here, not run\n", dir);
        return;
    }
    s_real_service = 0;
    c = sample_client(&fx, TASKWORKER_KIND_SOUND_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, 15645, 16000, &r);
    TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
    ToriRS_TaskQueue_Add(fx.detached.queue, &c->task);
    (void)fixture_run(&fx, 1, until_sample_part, c);
    CHECK(!r.done && c->sample.parts_taken >= 1 && c->sample.parts_taken < 9, "parts taken %d before the kill",
        c->sample.parts_taken);
    TaskWorker_ServiceKillWorker(fx.service);
    (void)fixture_run(&fx, 1, until_done, &r);
    CHECK(r.done && r.lost_seen, "done %d, lost seen %d", r.done, r.lost_seen);
    CHECK(sample_reference_matches(fx.disk, &fx.profile, TASKWORKER_SAMPLE_VORBIS, 15645, 16000, &r),
        "sample 15645: not the one-call decode after the loss");
    result_free(&r);
    fixture_close(&fx);
}

/* At the limit, the refused side: a worker heap smaller than a render's
 * declared peak admits nothing; the render is TaskWorker_Inline's. */
static void
test_limit_refuses_to_inline(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };

    printf("TEST: a worker heap too small for the conversation: refused, inline, the same sound\n");
    setenv("TORIRS_WORKER_HEAP_MB", "2", 1);
    s_real_service = 1;
    fixture_open(&fx, root, NULL);
    s_real_service = 0;
    run_one(&fx, 1, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r));
    CHECK(r.placement == TASKWORKER_IMPL_INLINE, "placed %d", r.placement);
    CHECK(reference_matches(&fx, LONG_EFFECT, &r), "not the one-call render");
    CHECK(TaskWorker_ServiceStats(fx.service)->refused_room >= 1 && TaskWorker_ServiceStats(fx.service)->opens_thread == 0,
        "refused %d, thread %d", TaskWorker_ServiceStats(fx.service)->refused_room,
        TaskWorker_ServiceStats(fx.service)->opens_thread);
    result_free(&r);
    fixture_close(&fx);
    unsetenv("TORIRS_WORKER_HEAP_MB");
}

/* At the limit, the lost side: a worker whose program would pass its cap
 * never allocates past it -- the thread leaves its turn and is lost; the
 * session goes on and the conversation finishes inline. LAST: the lost
 * program's memory stays charged to the process's worker cap. */
static void
test_limit_loses_the_worker(char const* root)
{
    struct Fixture fx;
    struct Result r = { 0 };
    size_t peak;

    printf("TEST: a worker at its cap: never past it, lost, the session survives, the same PCM inline\n");
    setenv("TORIRS_WORKER_CAP_MB", "1", 1);
    s_real_service = 1;
    fixture_open(&fx, root, NULL);
    s_real_service = 0;
    ToriMem_CapResetPeak(ToriMem_WorkerCap());
    run_one(&fx, 1, 1, sample_client(&fx, TASKWORKER_KIND_MUSIC_SAMPLE_DECODE, TASKWORKER_SAMPLE_VORBIS, 607, 0, &r));
    peak = ToriMem_CapPeak(ToriMem_WorkerCap());
    CHECK(r.done && r.lost_seen, "done %d, lost seen %d", r.done, r.lost_seen);
    CHECK(peak <= (size_t)1 << 20, "the worker held %zu bytes past its 1 MB cap", peak);
    CHECK(ToriMem_WorkerCap()->refused >= 1, "no allocation was refused at the cap");
    CHECK(TaskWorker_ServiceStats(fx.service)->lost == 1, "lost %d", TaskWorker_ServiceStats(fx.service)->lost);
    CHECK(sample_reference_matches(fx.disk, &fx.profile, TASKWORKER_SAMPLE_VORBIS, 607, 0, &r),
        "sample 607: not the one-call decode after the cap");
    printf("   the worker's peak %.2f MB of its 1 MB cap; lost %d\n", (double)peak / 1048576.0,
        TaskWorker_ServiceStats(fx.service)->lost);
    TaskWorker_ServicePrintStats(fx.service);
    result_free(&r);
    fixture_close(&fx);
    unsetenv("TORIRS_WORKER_CAP_MB");
}

#if defined(__APPLE__)
#include <copyfile.h>
#include <dirent.h>

/* A store of `src`'s files as clones (new files, the same bytes). */
static int
clone_store(
    char const* src,
    char const* dst)
{
    DIR* dir = opendir(src);
    struct dirent* e;
    int ok = 1;

    if( !dir )
        return 0;
    mkdir(dst, 0755);
    while( (e = readdir(dir)) )
    {
        char from[1200];
        char to[1200];

        if( strncmp(e->d_name, "main_file_cache.", 16) != 0 )
            continue;
        snprintf(from, sizeof(from), "%s/%s", src, e->d_name);
        snprintf(to, sizeof(to), "%s/%s", dst, e->d_name);
        unlink(to);
        ok = ok && copyfile(from, to, NULL, COPYFILE_CLONE | COPYFILE_DATA) == 0;
    }
    closedir(dir);
    return ok;
}

/* A replaced cache (new files at the same path): the harness notices within
 * its check period, reopens, and the program drops its old memos -- the next
 * render reads the new files and is the same. The serialized placement's
 * program is the one a test can look into (the same harness as a thread's). */
static void
test_replaced_cache(char const* root)
{
    struct Fixture fx;
    struct Result r1 = { 0 };
    struct Result r2 = { 0 };
    char src[1024];
    char store[1024];
    char const* tmp = getenv("TMPDIR");

    printf("TEST: a replaced cache: the harness notices, reopens, drops the old memos; the same render\n");
    snprintf(src, sizeof(src), "%s/cache.osrs242", root);
    snprintf(store, sizeof(store), "%s/twtest_store_%d", tmp && tmp[0] ? tmp : "/tmp", (int)getpid());
    if( !clone_store(src, store) )
    {
        printf("   could not clone %s, not run\n", src);
        return;
    }
    fixture_open(&fx, root, store);
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r1));
    CHECK(TaskWorker_ProgramGeneration(TaskWorker_ServiceInlineProgram(fx.service)) == 0, "a generation before the swap");
    CHECK(clone_store(src, store), "the second clone failed");
    sleep_us(300000);
    run_one(&fx, 0, 1, sound_client(&fx, SCRIPT_SOUND_ID, LONG_EFFECT, &r2));
    CHECK(TaskWorker_ProgramGeneration(TaskWorker_ServiceInlineProgram(fx.service)) == 1,
        "the replaced cache was not noticed (generation %u)",
        TaskWorker_ProgramGeneration(TaskWorker_ServiceInlineProgram(fx.service)));
    /* The swap is noticed at the effect's read, after the half took the old
     * table: as good as not stored, the client sent the record (MISSING). */
    CHECK(same_result(&r1, &r2) && reference_matches(&fx, LONG_EFFECT, &r2), "the render after the swap differs");
    result_free(&r1);
    result_free(&r2);
    fixture_close(&fx);
    {
        DIR* dir = opendir(store);
        struct dirent* e;

        while( dir && (e = readdir(dir)) )
        {
            char path[1200];

            if( e->d_name[0] == '.' )
                continue;
            snprintf(path, sizeof(path), "%s/%s", store, e->d_name);
            unlink(path);
        }
        if( dir )
            closedir(dir);
        rmdir(store);
    }
}
#else
static void
test_replaced_cache(char const* root)
{
    (void)root;
    printf("TEST: a replaced cache: macOS only (clonefile), not run\n");
}
#endif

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
    test_same_bytes_every_placement(root);
    test_sample_decode(root);
    test_placement_rule(root);
    test_one_message_out(root);
    test_needed_now_asks_again_attached(root);
    test_restart_replays_a_stateful_conversation(root);
    test_locking_moves_conversations_inline(root);
    test_admission_in_total(root);
    test_cancel_with_reply_in_flight(root);
    test_worker_lost(root);
    test_missing_persisted_data(root);
    test_worker_lost_after_missing(root);
    test_idle_keeps_thread(root);
    test_time_sharing(root);
    test_stress(root);
    test_two_implementations(root);
    test_no_worker_makes_no_block(root);
    test_real_thread_lost_goes_inline(root);
    test_real_thread_lost_between_parts(root);
    test_limit_refuses_to_inline(root);
    test_replaced_cache(root);
    test_monitor_host_plain(root);
    test_monitor_thread(root);
    after = (long)__atomic_load_n(&ToriMem_Net()->live_blocks, __ATOMIC_RELAXED);
    printf("NET GROUP: %ld block(s) before, %ld after\n", before, after);
    CHECK(after == before, "message blocks leaked: %ld before, %ld after", before, after);
    /* After the leak check: a worker lost at its cap leaves its program. */
    test_limit_loses_the_worker(root);
    if( g_failures )
    {
        printf("taskworker_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("taskworker_test: OK\n");
    return 0;
}
