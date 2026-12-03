/*
 * The client monitor's sample and its one measuring twin.
 * @see perf/client_monitor.h for what is free while the page is closed, and
 * why.
 */
#include "perf/client_monitor.h"

#if TORIRS_CLIENT_MONITOR

#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "perf/frame_clock.h"
#include "platform/net_transport.h"
#include "platform/platform_memory.h"
#include "platform/platform_thread_stats.h"
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_host.h"
#include "plugin/torirs_plugin_api.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>

/* performance.memory is Chromium's; elsewhere there is no JS heap figure. */
/* The page's IO executor counts the decompressions it kept off the worker
 * because their store write had not landed (platform_web_io.js workerCould);
 * -1 before the executor exists. */
EM_JS(double, client_monitor_web_unlanded, (void), {
    var t = (typeof globalThis !== 'undefined') && globalThis.__torirs_io_telemetry;
    return t ? (t.workerUnlanded || 0) : -1;
});

EM_JS(double, client_monitor_js_heap_bytes, (void), {
    var m = (typeof performance !== 'undefined') && performance.memory;
    return m && typeof m.usedJSHeapSize === 'number' ? m.usedJSHeapSize : -1;
});
#endif

static struct
{
    struct ClientMonitorHostOps const* ops;
    void* user;
    int armed;
    uint64_t samples;

    /* The main thread, captured at the first arm (on it: arming is a plugin
     * callback, and plugins run on the frame loop's thread). */
    bool thread_tried;
    bool thread_ok;
    struct ToriPlatform_Thread thread;

    /* The previous sample, for every rate. 0 = none since arming. */
    uint64_t last_now_us;
    uint64_t last_cpu_us;
    bool last_cpu_ok;
    uint64_t last_pushed;

    /* The counting twin: the transport it is in, and its bytes. */
    struct NetTransport* twin_in;
    uint64_t net_in_bytes;
    uint64_t net_out_bytes;
    uint64_t last_net_in;
    uint64_t last_net_out;
    bool net_since_last;

    /* The worker loop: MONITOR_ON was sent to the thread (it is never
     * restarted, so once per arm), and its last two STATS answers. */
    bool worker_on;
    int worker_answers;
    struct ToriPlatform_WorkerMonitorStats worker_last;
    struct ToriPlatform_WorkerMonitorStats worker_prev;
} g_monitor;

/* ---- the transport's counting twin -------------------------------------- */

/*
 * Payload bytes of the frames of `type` the ring took or gave between `from`
 * and `to`. The bytes are still there: a pop moves the tail and leaves them,
 * and nothing else wrote the ring in between (the poll is its only producer
 * for the bus, and its only consumer for net->out).
 */
static uint64_t
twin_ring_bytes(
    struct ToriRS_CmdRing const* ring,
    uint32_t from,
    uint32_t to,
    uint32_t type)
{
    uint64_t bytes = 0;

    while( from != to )
    {
        struct ToriRS_CmdHeader header;
        uint8_t* raw = (uint8_t*)&header;
        for( size_t i = 0; i < sizeof(header); i++ )
            raw[i] = ring->data[(from + i) % TORIRS_CMDRING_SIZE];
        if( header.type == type )
            bytes += header.length;
        from = (uint32_t)((from + sizeof(header) + header.length) % TORIRS_CMDRING_SIZE);
    }
    return bytes;
}

static void
twin_poll(
    struct NetTransport* t,
    struct ToriRS_Network* net,
    struct ToriRS_CmdBus* bus)
{
    uint32_t const bus_head = bus->ring.head;
    uint32_t const out_tail = net->out.tail;

    t->vtable->poll(t, net, bus);
    g_monitor.net_in_bytes += twin_ring_bytes(&bus->ring, bus_head, bus->ring.head, TORIRS_CMD_NET_RECV);
    g_monitor.net_out_bytes += twin_ring_bytes(&net->out, out_tail, net->out.tail, TORIRS_NET_OUT_SEND_DATA);
}

static void
twin_free(struct NetTransport* t)
{
    /* NetTransport_Free calls the kind's own table, never this one. */
    (void)t;
    assert(!"a transport is freed through its vtable, not its ops");
}

static struct NetTransportVTable const k_twin_ops = {
    .poll = twin_poll,
    .free_ = twin_free,
};

/* Put the twin in whatever transport the host has now. */
static void
twin_follow(void)
{
    struct NetTransport* const t = g_monitor.ops->transport(g_monitor.user);

    if( t == g_monitor.twin_in && (!t || t->ops == &k_twin_ops) )
        return;
    g_monitor.twin_in = t;
    g_monitor.net_since_last = false;
    if( t )
        t->ops = &k_twin_ops;
}

/* Put the plain ops back in the transport the host has now. A transport freed
 * while armed took the twin with it; one made since is plain already. */
static void
twin_remove(void)
{
    struct NetTransport* const t = g_monitor.ops->transport(g_monitor.user);

    if( t )
        t->ops = t->vtable;
    g_monitor.twin_in = NULL;
    g_monitor.net_since_last = false;
}

bool
ClientMonitor_TransportPlain(struct NetTransport const* t)
{
    assert(t);
    return t->ops == t->vtable;
}

int
ClientMonitor_TransportState(void)
{
    struct NetTransport const* t;

    assert(g_monitor.ops);
    t = g_monitor.ops->transport(g_monitor.user);
    if( !t )
        return -1;
    assert(t->ops == t->vtable || t->ops == &k_twin_ops);
    return ClientMonitor_TransportPlain(t) ? 0 : 1;
}

/* ---- the worker loop's commands ------------------------------------------- */

/* Tell a running thread the page is open; one that starts later is told at
 * the next sample. */
static void
worker_follow(void)
{
    if( !g_monitor.worker_on && g_monitor.ops->worker_post(g_monitor.user, TORIPLATFORM_WORKER_MONITOR_ON) )
    {
        g_monitor.worker_on = true;
        g_monitor.worker_answers = 0;
    }
}

/* Every answer that has come back, newest kept. */
static void
worker_drain(void)
{
    struct ToriPlatform_WorkerMonitorStats stats;

    while( g_monitor.ops->worker_take(g_monitor.user, &stats) )
    {
        g_monitor.worker_prev = g_monitor.worker_last;
        g_monitor.worker_last = stats;
        g_monitor.worker_answers++;
    }
}

static void
worker_unfollow(void)
{
    if( g_monitor.worker_on && g_monitor.ops->worker_post(g_monitor.user, TORIPLATFORM_WORKER_MONITOR_OFF) )
        /* An answer already on its way waits for the next open's drain; one
         * taken now is dropped. */
        worker_drain();
    g_monitor.worker_on = false;
}

/* ---- arming -------------------------------------------------------------- */

void
ClientMonitor_Install(
    struct ClientMonitorHostOps const* ops,
    void* user)
{
    assert(ops);
    assert(ops->sample);
    assert(ops->transport);
    assert(ops->worker_state);
    assert(ops->worker_post);
    assert(ops->worker_take);
    assert(ops->worker_tasks);
    assert(ops->worker_decode);
    assert(g_monitor.armed == 0);
    g_monitor.ops = ops;
    g_monitor.user = user;
}

int
ClientMonitor_Arm(bool on)
{
    assert(g_monitor.ops);
    if( on )
    {
        if( g_monitor.armed++ == 0 )
        {
            if( !g_monitor.thread_tried )
            {
                g_monitor.thread_tried = true;
                g_monitor.thread_ok = ToriPlatform_ThreadSelf(&g_monitor.thread);
            }
            g_monitor.last_now_us = 0;
            g_monitor.last_cpu_ok = false;
            g_monitor.last_pushed = 0;
            twin_follow();
            worker_follow();
        }
    }
    else
    {
        assert(g_monitor.armed > 0);
        if( --g_monitor.armed == 0 )
        {
            twin_remove();
            worker_unfollow();
        }
    }
    return g_monitor.armed;
}

int
ClientMonitor_Armed(void)
{
    return g_monitor.armed;
}

uint64_t
ClientMonitor_SampleCount(void)
{
    return g_monitor.samples;
}

/* ---- the sample ---------------------------------------------------------- */

static uint32_t
permille(uint64_t part, uint64_t whole)
{
    if( whole == 0 )
        return 0;
    return part >= whole ? 1000u : (uint32_t)(part * 1000u / whole);
}

/* The worker block: the thread's state, its last answer against the one
 * before, and the game thread's senders' counters. Asks the next answer. */
static void
sample_worker(struct ToriRS_ClientMonitor* out)
{
    struct ToriPlatform_WorkerMonitorStats const* last = &g_monitor.worker_last;
    struct ToriPlatform_WorkerMonitorStats const* prev = &g_monitor.worker_prev;

    out->worker_state = g_monitor.ops->worker_state(g_monitor.user);
    if( out->worker_state == TORIRS_MONITOR_WORKER_NONE )
        return;
    worker_drain();
    /* A thread that started since the page opened is told now. */
    worker_follow();
    if( g_monitor.worker_on && out->worker_state == TORIRS_MONITOR_WORKER_RUNNING )
        (void)g_monitor.ops->worker_post(g_monitor.user, TORIPLATFORM_WORKER_MONITOR_STATS);

    out->worker_stale = out->worker_state == TORIRS_MONITOR_WORKER_LOST && g_monitor.worker_answers > 0;
    if( g_monitor.worker_answers == 0 )
    {
        out->worker_jobs_state = TORIRS_MONITOR_NOT_YET;
        out->worker_busy_state = TORIRS_MONITOR_NOT_YET;
        out->worker_cpu_state = TORIRS_MONITOR_NOT_YET;
        out->worker_heap_state = TORIRS_MONITOR_NOT_YET;
        out->worker_heap_size_state = TORIRS_MONITOR_NOT_YET;
        out->worker_store_state = TORIRS_MONITOR_NOT_YET;
    }
    else
    {
        out->worker_jobs_state = TORIRS_MONITOR_KNOWN;
        out->worker_jobs = last->hosted;
        out->worker_heap_state = TORIRS_MONITOR_KNOWN;
        out->worker_heap_in_use_bytes = last->heap_in_use;
        out->worker_heap_size_state = last->heap_size_known ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_ON_PLATFORM;
        out->worker_heap_size_bytes = last->heap_size;
        out->worker_store_misses = (uint32_t)last->store_misses;
        if( g_monitor.worker_answers < 2 || last->now_us <= prev->now_us )
        {
            out->worker_busy_state = TORIRS_MONITOR_NOT_YET;
            out->worker_cpu_state = last->cpu_known ? TORIRS_MONITOR_NOT_YET : TORIRS_MONITOR_NOT_ON_PLATFORM;
            out->worker_store_state = TORIRS_MONITOR_NOT_YET;
        }
        else
        {
            uint64_t const dt = last->now_us - prev->now_us;
            out->worker_busy_state = TORIRS_MONITOR_KNOWN;
            /* busy_us restarts at each MONITOR_ON; an answer before and one
             * after an ON straddle it, and read as idle rather than negative. */
            out->worker_busy_permille = permille(last->busy_us >= prev->busy_us ? last->busy_us - prev->busy_us : 0, dt);
            out->worker_cpu_state = last->cpu_known ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_ON_PLATFORM;
            out->worker_cpu_permille = last->cpu_known && prev->cpu_known && last->cpu_us >= prev->cpu_us
                                           ? permille(last->cpu_us - prev->cpu_us, dt)
                                           : 0;
            out->worker_store_state = TORIRS_MONITOR_KNOWN;
            out->worker_store_reads_per_s =
                last->store_reads >= prev->store_reads
                    ? (uint32_t)((uint64_t)(last->store_reads - prev->store_reads) * 1000000u / dt)
                    : 0;
        }
    }

    {
        struct TaskWorker_Stats tasks;
        memset(&tasks, 0, sizeof(tasks));
        if( g_monitor.ops->worker_tasks(g_monitor.user, &tasks) )
        {
            out->worker_tasks_state = TORIRS_MONITOR_KNOWN;
            out->worker_opens_thread = tasks.opens_thread;
            out->worker_opens_inline = tasks.opens_inline;
            out->worker_restarts = tasks.restarts + tasks.locked_restarts;
            out->worker_lost = tasks.lost;
        }
        else
            out->worker_tasks_state = TORIRS_MONITOR_ABSENT;
    }
    {
        struct ToriPlatform_WorkerDecodeStats decode;
        memset(&decode, 0, sizeof(decode));
        if( g_monitor.ops->worker_decode(g_monitor.user, &decode) )
        {
            out->worker_decode_state = TORIRS_MONITOR_KNOWN;
            out->worker_decode_sent = decode.sent;
            out->worker_decode_answered = decode.decoded + decode.not_resident + decode.failed;
        }
        else
            out->worker_decode_state = TORIRS_MONITOR_NOT_YET;
    }
#if defined(__EMSCRIPTEN__)
    {
        double const held = client_monitor_web_unlanded();
        out->worker_decode_held_state = held >= 0.0 ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
        out->worker_decode_held = held >= 0.0 ? (uint32_t)held : 0u;
    }
#else
    /* A native store is the cache directory: nothing waits to land. */
    out->worker_decode_held_state = TORIRS_MONITOR_ABSENT;
#endif
}

/* `src` into `dst`, cut at its size. The GPU strings are the driver's and
 * can be long; the page shows what fits a row. */
static void
monitor_copy(
    char* dst,
    size_t size,
    char const* src)
{
    size_t len;

    assert(dst);
    assert(size > 0);
    assert(src);
    len = strlen(src);
    if( len >= size )
        len = size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* The ToriMem subsystems, largest first, into `out`. */
static void
sample_memory(struct ToriRS_ClientMonitor* out)
{
    struct ToriMem_Rollup rollup;
    bool taken[TORIMEM_ROLLUP_MAX];

    ToriMem_Rollup(&rollup);
    out->heap_in_use_bytes = rollup.live_bytes > 0 ? (uint64_t)rollup.live_bytes : 0u;
    memset(taken, 0, sizeof(taken));
    out->group_count = 0;
    while( out->group_count < TORIRS_MONITOR_GROUPS )
    {
        int best = -1;
        for( int i = 0; i < rollup.count; i++ )
            if( !taken[i] && rollup.entries[i].live_bytes > 0 &&
                (best < 0 || rollup.entries[i].live_bytes > rollup.entries[best].live_bytes) )
                best = i;
        if( best < 0 )
            break;
        taken[best] = true;
        {
            struct ToriRS_MonitorGroup* g = &out->groups[out->group_count++];
            size_t len = strlen(rollup.entries[best].name);
            if( len >= sizeof(g->name) )
                len = sizeof(g->name) - 1;
            memcpy(g->name, rollup.entries[best].name, len);
            g->name[len] = '\0';
            g->live_bytes = (uint64_t)rollup.entries[best].live_bytes;
        }
    }

    {
        uint64_t bytes = 0;
        if( PlatformMemory_HeapBytes(&bytes) )
        {
            out->heap_size_state = TORIRS_MONITOR_KNOWN;
            out->heap_size_bytes = bytes;
        }
        else
            out->heap_size_state = TORIRS_MONITOR_NOT_ON_PLATFORM;
        bytes = 0;
        if( PlatformMemory_FootprintBytes(&bytes) )
        {
            out->process_state = TORIRS_MONITOR_KNOWN;
            out->process_bytes = bytes;
        }
        else
            out->process_state = TORIRS_MONITOR_NOT_ON_PLATFORM;
    }
#if defined(__EMSCRIPTEN__)
    {
        double const js = client_monitor_js_heap_bytes();
        if( js >= 0.0 )
        {
            out->js_heap_state = TORIRS_MONITOR_KNOWN;
            out->js_heap_bytes = (uint64_t)js;
        }
        else
            out->js_heap_state = TORIRS_MONITOR_NOT_IN_BROWSER;
    }
#else
    out->js_heap_state = TORIRS_MONITOR_ABSENT;
#endif
}

void
ClientMonitor_Sample(
    struct FrameClock const* clock,
    struct ToriRS_ClientMonitor* out)
{
    struct ToriRS_ClientMonitor s;
    struct ClientMonitorHostSample host;
    struct FrameHistorySummary sum;
    uint64_t pushed;
    uint32_t caller_size;

    assert(clock);
    assert(out);
    assert(out->struct_size >= sizeof(uint32_t));
    assert(g_monitor.armed > 0);
    caller_size = out->struct_size;
    pushed = clock->frame_history.pushed;

    memset(&s, 0, sizeof(s));
    memset(&host, 0, sizeof(host));
    g_monitor.ops->sample(g_monitor.user, &host);
    /* A transport made since arming (or since the last sample) gets the twin
     * now, and its first rate is NOT_YET. */
    twin_follow();

    s.struct_size = sizeof(s);
    s.sample_serial = ++g_monitor.samples;

    /* Frames: the whole history for the figures, the frames since the last
     * sample for busy. */
    s.fps = clock->fps.fps;
    s.budget_us = host.budget_us;
    FrameHistory_Summarise(&clock->frame_history, FRAME_HISTORY_FRAMES,
        host.budget_us > 0 ? 2u * host.budget_us : 40000u, &sum);
    s.frames = sum.frames;
    s.work_mean_us = sum.work_mean_us;
    s.work_p99_us = sum.work_p99_us;
    s.work_max_us = sum.work_max_us;
    s.interval_mean_us = sum.interval_mean_us;
    if( g_monitor.last_pushed != 0 && pushed > g_monitor.last_pushed )
    {
        uint64_t const since = pushed - g_monitor.last_pushed;
        FrameHistory_Summarise(&clock->frame_history,
            since > FRAME_HISTORY_FRAMES ? FRAME_HISTORY_FRAMES : (int)since, 40000u, &sum);
        s.busy_state = sum.frames > 0 ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
        s.busy_permille = sum.busy_permille;
    }
    else
        s.busy_state = TORIRS_MONITOR_NOT_YET;
    g_monitor.last_pushed = pushed;

    /* The renderer, as the host read it. */
    s.renderer = host.renderer;
    s.context = host.context;
    s.gpu_state = host.gpu_state;
    /* A renderer with no GPU names none: the strings stay empty. */
    if( host.gpu )
        monitor_copy(s.gpu, sizeof(s.gpu), host.gpu);
    if( host.gpu_version )
        monitor_copy(s.gpu_version, sizeof(s.gpu_version), host.gpu_version);
    s.gpu_bytes_state = host.gpu_bytes_state;
    s.gpu_bytes = host.gpu_bytes;

    /* Main-thread CPU over the wall time since the last sample. */
    if( !g_monitor.thread_ok )
        s.cpu_state = TORIRS_MONITOR_NOT_ON_PLATFORM;
    else
    {
        uint64_t cpu = 0;
        bool const ok = ToriPlatform_ThreadCpuUs(&g_monitor.thread, &cpu);
        if( ok && g_monitor.last_cpu_ok && host.now_us > g_monitor.last_now_us && cpu >= g_monitor.last_cpu_us )
        {
            s.cpu_state = TORIRS_MONITOR_KNOWN;
            s.cpu_permille = (uint32_t)((cpu - g_monitor.last_cpu_us) * 1000u / (host.now_us - g_monitor.last_now_us));
        }
        else
            s.cpu_state = ok ? TORIRS_MONITOR_NOT_YET : TORIRS_MONITOR_NOT_ON_PLATFORM;
        g_monitor.last_cpu_ok = ok;
        g_monitor.last_cpu_us = cpu;
    }

    sample_memory(&s);

    /* The network: the twin's bytes over the time since the last sample. */
    if( !g_monitor.twin_in )
        s.net_state = TORIRS_MONITOR_ABSENT;
    else if( !g_monitor.net_since_last || host.now_us <= g_monitor.last_now_us )
        s.net_state = TORIRS_MONITOR_NOT_YET;
    else
    {
        uint64_t const dt = host.now_us - g_monitor.last_now_us;
        s.net_state = TORIRS_MONITOR_KNOWN;
        s.net_in_bytes_per_s = (uint32_t)((g_monitor.net_in_bytes - g_monitor.last_net_in) * 1000000u / dt);
        s.net_out_bytes_per_s = (uint32_t)((g_monitor.net_out_bytes - g_monitor.last_net_out) * 1000000u / dt);
    }
    g_monitor.last_net_in = g_monitor.net_in_bytes;
    g_monitor.last_net_out = g_monitor.net_out_bytes;
    g_monitor.net_since_last = g_monitor.twin_in != NULL;

    s.audio_state = host.audio_state;
    s.audio_voices = host.audio_voices;
    s.audio_dropped_frames = host.audio_dropped_frames;
    s.audio_stolen_voices = host.audio_stolen_voices;

    sample_worker(&s);

    g_monitor.last_now_us = host.now_us;

    /* What the caller's version of the struct has room for. */
    memcpy(out, &s, caller_size < sizeof(s) ? caller_size : sizeof(s));
    out->struct_size = caller_size;
}

#endif /* TORIRS_CLIENT_MONITOR */
