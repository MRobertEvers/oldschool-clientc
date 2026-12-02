/*
 * The worker contract in a real browser: the page's half of
 * web/test/taskworker_browser.html. A small module with the game thread's end
 * of the contract (the service, a client task, two queues: one attached, one
 * deferred) and platform/platform_worker_web.js, talking to the real worker
 * (web/torirs_worker.js running torirs_worker_module.wasm), with the store
 * both read from the page's IndexedDB.
 *
 * The page drives it (tools/web/taskworker_browser_test.mjs runs the page in
 * headless Chrome): open a TaskWorker_SoundRender conversation for an effect,
 * attached or detached, step until it is done, read its reply's hash. No
 * App, no frame: this is the contract, not the client.
 */
#include "asyncio.h"
#include "taskworker/taskworker.h"
#include "taskworker/taskworker_sound_render.h"

#include <rscache.h>

#include "revisions/revisions.h"

#include <assert.h>
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TWT_MAX 64

struct TwtResult
{
    int used;
    int done;
    int placement;
    int status;
    int size;
    uint32_t hash;
    double opened_ms;
    double done_ms;
    int restarts;
};

static struct TwtResult s_results[TWT_MAX];
static int s_count;
static struct TaskWorker_Service* s_service;
static struct ToriRS_TaskQueue* s_attached;
static struct ToriRS_TaskQueue* s_detached;
static struct ToriRS_IOBatch* s_io_attached;
static struct ToriRS_IOBatch* s_io_detached;
static int s_threads;
static struct RSCache s_profile;
static char s_json[1024];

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

struct TwtClient
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorker_Client worker;
    int sound_id;
    int index;
};

static int
TwtClient_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct TwtClient* self = (struct TwtClient*)base;
    struct TwtResult* r = &s_results[self->index];

    PT_BEGIN(&self->pt);
    TaskWorker_SoundRender_ClientOpen(io, &self->worker, &s_profile, self->sound_id);
    r->placement = self->worker.placement;
    TaskWorker_SoundRender_ClientRenderId(io, &self->worker);
    TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
    {
        int op;
        int size;
        void const* reply = TaskWorker_ClientReply(&self->worker, &op, &size);

        r->status = op;
        r->size = size;
        r->hash = reply ? fnv1a(reply, size) : 0;
        r->restarts = self->worker.restarts;
    }
    r->done = 1;
    r->done_ms = emscripten_get_now();
    PT_END(&self->pt);
}

static void
TwtClient_Free(struct ToriRS_Task* base)
{
    struct TwtClient* self = (struct TwtClient*)base;

    TaskWorker_ClientClose(&self->worker);
    free(self);
}

static struct ToriRS_TaskVTable TwtClient_VTable = { .run = TwtClient_Run, .free = TwtClient_Free };

static uint64_t
twt_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

EMSCRIPTEN_KEEPALIVE void
twt_init(int threads)
{
    struct TaskWorker_StoreConfig config;

    if( !RSCache_ProfileByName("osrs242", &s_profile) )
        abort();
    memset(&config, 0, sizeof(config));
    config.epoch = RSCACHE_EPOCH_DAT2;
    /* The machinery's test: a test service (the serialized placement where a
     * session would run TaskWorker_Inline, whose page reads the store). */
    s_service = TaskWorker_ServiceNewTest(&config);
    TaskWorker_ServiceSetIdleMs(s_service, UINT64_MAX);
    s_attached = ToriRS_TaskQueue_New();
    s_detached = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetDeferred(s_detached);
    s_io_attached = ToriRS_IOBatch_New();
    s_io_detached = ToriRS_IOBatch_New();
    s_io_attached->workers = s_service;
    s_io_detached->workers = s_service;
    s_threads = threads;
    TaskWorker_ServicePump(s_service, s_threads, (uint64_t)emscripten_get_now());
}

EMSCRIPTEN_KEEPALIVE int
twt_open(
    int sound_id,
    int detached)
{
    struct TwtClient* c;
    int index = s_count++;

    assert(index < TWT_MAX);
    c = calloc(1, sizeof(*c));
    c->task.vtable = &TwtClient_VTable;
    strcpy(c->task.name, "TwtClient");
    c->sound_id = sound_id;
    c->index = index;
    PT_INIT(&c->pt);
    s_results[index].used = 1;
    s_results[index].opened_ms = emscripten_get_now();
    ToriRS_TaskQueue_Add(detached ? s_detached : s_attached, &c->task);
    return index;
}

/* Every ready task on `queue` once; a deferred queue's pass has a 2 ms slice. */
static void
run_queue(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io,
    int sliced)
{
    struct ToriRS_Task* next;

    io->slice.now_us = twt_now_us;
    io->slice.deadline_us = sliced ? TaskWorker_NowUs() + 2000 : 0;
    io->slice.sliced = sliced;
    io->slice.spent = 0;
    for( struct ToriRS_Task* t = queue->head; t; t = next )
    {
        next = t->next;
        if( t->parked || t->io.pending )
            continue;
        io->slice.grace = sliced;
        (void)ToriRS_TaskQueue_RunTask(queue, io, t);
        io->slice.grace = 0;
    }
    io->slice.deadline_us = 0;
}

/* One pass: the service's pump, then each queue. Returns how many are done. */
EMSCRIPTEN_KEEPALIVE int
twt_step(void)
{
    int done = 0;

    TaskWorker_ServicePump(s_service, s_threads, (uint64_t)emscripten_get_now());
    run_queue(s_attached, s_io_attached, 0);
    run_queue(s_detached, s_io_detached, 1);
    for( int i = 0; i < s_count; i++ )
        done += s_results[i].done;
    return done;
}

EMSCRIPTEN_KEEPALIVE void
twt_kill(void)
{
    TaskWorker_ServiceKillWorker(s_service);
}

EMSCRIPTEN_KEEPALIVE int
twt_has_worker(void)
{
    return TaskWorker_ServiceHasWorker(s_service);
}

/* One result as JSON (a static buffer, valid until the next call). */
EMSCRIPTEN_KEEPALIVE char const*
twt_result_json(int index)
{
    struct TwtResult const* r = &s_results[index];

    snprintf(s_json, sizeof(s_json),
        "{\"done\":%d,\"placement\":\"%s\",\"status\":%d,\"size\":%d,\"hash\":\"%08x\",\"ms\":%.2f,\"restarts\":%d}",
        r->done, r->placement == TASKWORKER_IMPL_THREADED      ? "thread"
        : r->placement == TASKWORKER_IMPL_TEST_SERIAL ? "serial"
        : r->placement == TASKWORKER_IMPL_INLINE      ? "inline"
                                                      : "none",
        r->status, r->size, r->hash, r->done ? r->done_ms - r->opened_ms : -1.0, r->restarts);
    return s_json;
}

EMSCRIPTEN_KEEPALIVE char const*
twt_stats_json(void)
{
    struct TaskWorker_Stats const* s = TaskWorker_ServiceStats(s_service);

    snprintf(s_json, sizeof(s_json),
        "{\"opens_inline\":%d,\"opens_serial\":%d,\"opens_thread\":%d,\"replies_thread\":%d,\"replies_dropped\":%d,\"restarts\":%d,"
        "\"lost\":%d,\"workers_started\":%d}",
        s->opens_inline, s->opens_serial, s->opens_thread, s->replies_thread, s->replies_dropped, s->restarts, s->lost,
        s->workers_started);
    return s_json;
}

int
main(void)
{
    return 0;
}
