/*
 * The client monitor (perf/client_monitor.h): what makes a closed Client
 * Settings Status page free, and what an open one reads.
 *
 *   - arming swaps the transport's counting twin in, and the LAST disarm puts
 *     the transport's own ops back -- pointer-equal to its kind's table;
 *   - while disarmed nothing is counted and nothing is sampled: polls go
 *     straight to the kind's poll and the sample count does not move;
 *   - the twin counts exactly the payload bytes of the frames the poll moved,
 *     NET_RECV in and SEND_DATA out, across the ring's wrap;
 *   - a rate needs two samples (NOT_YET, never 0), and a transport made while
 *     armed gets the twin at the next sample;
 *   - the sample summarises the frame history, and ToriMem's rollup folds
 *     plugin:* and strips lib:.
 *
 *   make -C src test-client-monitor
 */
#include "perf/client_monitor.h"

#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "perf/frame_clock.h"
#include "platform/net_transport.h"
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_host.h"
#include "plugin/torirs_plugin_api.h"
#include "taskworker/taskworker.h"

#include <assert.h>

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- a transport and a host that the test drives ---- */

struct FakeTransport
{
    struct NetTransport base;
    int polls;
    /* What the next poll moves: bytes in as NET_RECV frames of this size,
     * and every queued out frame popped. */
    int recv_frames;
    uint16_t recv_bytes;
};

static void
fake_poll(struct NetTransport* t, struct ToriRS_Network* net, struct ToriRS_CmdBus* bus)
{
    struct FakeTransport* self = (struct FakeTransport*)t;
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    self->polls++;
    while( CmdRing_Pop(&net->out, &header, payload) )
    {
    }
    memset(payload, 0x5A, sizeof(payload));
    for( int i = 0; i < self->recv_frames; i++ )
        (void)CmdRing_Push(&bus->ring, TORIRS_CMD_NET_RECV, payload, self->recv_bytes);
    /* A status frame in among them: not payload, never counted. */
    (void)CmdRing_Push(&bus->ring, TORIRS_CMD_NET_STATUS, payload, 4);
}

static void
fake_free(struct NetTransport* t)
{
    (void)t;
}

static struct NetTransportVTable const k_fake_vtable = { .poll = fake_poll, .free_ = fake_free };

static struct FakeTransport g_t1;
static struct FakeTransport g_t2;
static struct NetTransport* g_host_transport;
static uint64_t g_now_us;
static int g_host_samples;

static void
fake_sample(void* user, struct ClientMonitorHostSample* out)
{
    (void)user;
    g_host_samples++;
    out->now_us = g_now_us;
    out->budget_us = 20000;
    out->renderer = 0;
    out->context = TORIRS_MONITOR_CONTEXT_NONE;
    out->gpu_state = TORIRS_MONITOR_NOT_ON_RENDERER;
    out->gpu_bytes_state = TORIRS_MONITOR_NOT_ON_RENDERER;
    out->audio_state = TORIRS_MONITOR_ABSENT;
}

static struct NetTransport*
fake_transport(void* user)
{
    (void)user;
    return g_host_transport;
}

/* A worker the test plays: its state, the commands posted to it, and the
 * answers it has "sent back". */
static int g_worker_state = TORIRS_MONITOR_WORKER_NONE;
static int g_worker_posted[64];
static int g_worker_posted_count;
static struct ToriPlatform_WorkerMonitorStats g_worker_answers[8];
static int g_worker_answer_count;
static struct ClientMonitorWorkerTasks g_tasks;

static int
fake_worker_state(void* user)
{
    (void)user;
    return g_worker_state;
}

static bool
fake_worker_post(void* user, int what)
{
    (void)user;
    if( g_worker_state != TORIRS_MONITOR_WORKER_RUNNING && g_worker_state != TORIRS_MONITOR_WORKER_STARTING )
        return false;
    assert(g_worker_posted_count < 64);
    g_worker_posted[g_worker_posted_count++] = what;
    return true;
}

static bool
fake_worker_take(void* user, struct ToriPlatform_WorkerMonitorStats* out)
{
    (void)user;
    if( g_worker_answer_count == 0 )
        return false;
    *out = g_worker_answers[0];
    memmove(g_worker_answers, g_worker_answers + 1, (size_t)(--g_worker_answer_count) * sizeof(*out));
    return true;
}

static bool
fake_worker_tasks(void* user, struct ClientMonitorWorkerTasks* out)
{
    (void)user;
    *out = g_tasks;
    return true;
}

static bool
fake_worker_decode(void* user, struct ToriPlatform_WorkerDecodeStats* out)
{
    (void)user;
    (void)out;
    return false;
}

static struct ClientMonitorHostOps const k_ops = {
    .sample = fake_sample,
    .transport = fake_transport,
    .worker_state = fake_worker_state,
    .worker_post = fake_worker_post,
    .worker_take = fake_worker_take,
    .worker_tasks = fake_worker_tasks,
    .worker_decode = fake_worker_decode,
};

/* Static: big. */
static struct ToriRS_Network g_net;
static struct ToriRS_CmdBus g_bus;
static struct FrameClock g_clock;

/* One frame of the loop: queue `out_frames` sends of `out_bytes`, poll, and
 * drain the bus as the App would. */
static void
frame(int out_frames, uint16_t out_bytes)
{
    static uint8_t buf[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    for( int i = 0; i < out_frames; i++ )
        (void)CmdRing_Push(&g_net.out, TORIRS_NET_OUT_SEND_DATA, buf, out_bytes);
    /* A connect is not payload either. */
    (void)CmdRing_Push(&g_net.out, TORIRS_NET_OUT_CONNECT, buf, 9);
    NetTransport_Poll(g_host_transport, &g_net, &g_bus);
    while( CmdRing_Pop(&g_bus.ring, &header, buf) )
    {
    }
}

static void
sample(struct ToriRS_ClientMonitor* m)
{
    memset(m, 0, sizeof(*m));
    m->struct_size = sizeof(*m);
    ClientMonitor_Sample(&g_clock, m);
}

static void
test_closed_is_plain(void)
{
    printf("TEST: before any arm the transport polls through its own table, and nothing is sampled\n");
    NetTransport_Init(&g_t1.base, &k_fake_vtable);
    g_host_transport = &g_t1.base;
    CmdRing_Init(&g_net.out);
    CmdRing_Init(&g_bus.ring);
    ClientMonitor_Install(&k_ops, NULL);
    CHECK(ClientMonitor_Armed() == 0, "armed %d at boot", ClientMonitor_Armed());
    CHECK(g_t1.base.ops == g_t1.base.vtable, "a fresh transport's ops are not its own table");
    CHECK(ClientMonitor_TransportState() == 0, "transport state %d", ClientMonitor_TransportState());
    for( int i = 0; i < 50; i++ )
        frame(2, 100);
    CHECK(g_t1.polls == 50, "%d polls", g_t1.polls);
    CHECK(ClientMonitor_SampleCount() == 0, "a closed monitor sampled %llu times",
        (unsigned long long)ClientMonitor_SampleCount());
    CHECK(g_host_samples == 0, "the host was asked %d times", g_host_samples);
}

static void
test_armed_counts_and_disarm_restores(void)
{
    struct ToriRS_ClientMonitor m;

    printf("TEST: arming swaps the twin in, it counts payload only, and the last disarm swaps it out\n");
    CHECK(ClientMonitor_Arm(true) == 1, "one reader");
    CHECK(g_t1.base.ops != g_t1.base.vtable, "arming left the plain ops in");
    CHECK(g_t1.base.vtable == &k_fake_vtable, "arming touched the kind's identity");
    CHECK(ClientMonitor_TransportState() == 1, "transport state %d", ClientMonitor_TransportState());

    g_now_us = 1000000;
    sample(&m);
    CHECK(m.net_state == TORIRS_MONITOR_NOT_YET, "the first rate is %d, not NOT_YET", m.net_state);
    CHECK(m.cpu_state != TORIRS_MONITOR_KNOWN, "the first CPU share is a number before two samples");

    /* Half a second: 25 frames each sending 3 x 40 bytes and receiving
     * 2 x 300. */
    g_t1.recv_frames = 2;
    g_t1.recv_bytes = 300;
    for( int i = 0; i < 25; i++ )
        frame(3, 40);
    g_now_us += 500000;
    sample(&m);
    CHECK(m.net_state == TORIRS_MONITOR_KNOWN, "the second rate is %d", m.net_state);
    CHECK(m.net_in_bytes_per_s == 25u * 2u * 300u * 2u, "in %u B/s, not %u", m.net_in_bytes_per_s,
        25u * 2u * 300u * 2u);
    CHECK(m.net_out_bytes_per_s == 25u * 3u * 40u * 2u, "out %u B/s, not %u", m.net_out_bytes_per_s,
        25u * 3u * 40u * 2u);
    CHECK(m.sample_serial == 2, "serial %llu", (unsigned long long)m.sample_serial);

    /* A second reader, then one leaves: still armed. */
    CHECK(ClientMonitor_Arm(true) == 2, "two readers");
    CHECK(ClientMonitor_Arm(false) == 1, "one left");
    CHECK(g_t1.base.ops != g_t1.base.vtable, "one reader left and the twin went");
    CHECK(ClientMonitor_Arm(false) == 0, "none left");
    CHECK(g_t1.base.ops == g_t1.base.vtable, "the last disarm left the twin in");
    CHECK(ClientMonitor_TransportState() == 0, "transport state %d after disarm", ClientMonitor_TransportState());

    /* Closed again: polls go to the kind's poll and nothing samples. */
    {
        uint64_t const samples = ClientMonitor_SampleCount();
        int const host = g_host_samples;
        int const polls = g_t1.polls;
        for( int i = 0; i < 25; i++ )
            frame(3, 40);
        CHECK(g_t1.polls == polls + 25, "closed polls %d", g_t1.polls - polls);
        CHECK(ClientMonitor_SampleCount() == samples, "a closed page sampled");
        CHECK(g_host_samples == host, "a closed page asked the host");
    }
}

static void
test_wrap_and_a_new_transport(void)
{
    struct ToriRS_ClientMonitor m;

    printf("TEST: frames counted across the ring's wrap, and a transport made while armed gets the twin\n");
    /* Walk the rings near their end so a poll's frames straddle it. */
    {
        static uint8_t big[TORIRS_CMD_MAX_PAYLOAD];
        struct ToriRS_CmdHeader header;
        while( g_bus.ring.head < TORIRS_CMDRING_SIZE - 3000 )
        {
            (void)CmdRing_Push(&g_bus.ring, 99, big, 1000);
            while( CmdRing_Pop(&g_bus.ring, &header, big) )
            {
            }
        }
        while( g_net.out.head < TORIRS_CMDRING_SIZE - 3000 )
        {
            (void)CmdRing_Push(&g_net.out, 99, big, 1000);
            while( CmdRing_Pop(&g_net.out, &header, big) )
            {
            }
        }
    }
    ClientMonitor_Arm(true);
    g_now_us += 1000000;
    sample(&m);
    g_t1.recv_frames = 5;
    g_t1.recv_bytes = 1000;
    frame(5, 1000);
    CHECK(g_bus.ring.head < 3000 + 5u * 1006u, "the bus did not wrap (head %u)", g_bus.ring.head);
    g_now_us += 1000000;
    sample(&m);
    CHECK(m.net_state == TORIRS_MONITOR_KNOWN && m.net_in_bytes_per_s == 5000u && m.net_out_bytes_per_s == 5000u,
        "across the wrap: in %u out %u (state %d)", m.net_in_bytes_per_s, m.net_out_bytes_per_s, m.net_state);

    /* The host's transport is replaced (a reconnect that made a new one):
     * the next sample moves the twin and says NOT_YET once. */
    NetTransport_Init(&g_t2.base, &k_fake_vtable);
    g_host_transport = &g_t2.base;
    g_now_us += 500000;
    sample(&m);
    CHECK(g_t2.base.ops != g_t2.base.vtable, "the new transport did not get the twin");
    CHECK(m.net_state == TORIRS_MONITOR_NOT_YET, "a fresh twin's first rate is %d", m.net_state);
    ClientMonitor_Arm(false);
    CHECK(g_t2.base.ops == g_t2.base.vtable, "the new transport kept the twin after the disarm");

    /* No transport at all: the row says so, it is not 0 B/s. */
    g_host_transport = NULL;
    ClientMonitor_Arm(true);
    sample(&m);
    CHECK(m.net_state == TORIRS_MONITOR_ABSENT, "no transport reads as %d", m.net_state);
    CHECK(ClientMonitor_TransportState() == -1, "no transport state %d", ClientMonitor_TransportState());
    ClientMonitor_Arm(false);
    g_host_transport = &g_t1.base;
}

static void
test_frames_and_memory(void)
{
    struct ToriRS_ClientMonitor m;
    struct ToriMem_Group a;
    struct ToriMem_Group b;
    struct ToriMem_Group lib;
    void* pa;
    void* pb;
    void* pl;

    printf("TEST: the sample summarises the frames, and the rollup folds plugin:* and strips lib:\n");
    FrameClock_Reset(&g_clock);
    g_clock.fps.fps = 50;
    for( int i = 0; i < 101; i++ )
        FrameHistory_Push(&g_clock.frame_history, i == 50 ? 15000u : 5000u, (uint64_t)i * 20000u);

    ToriMem_GroupInit(&a, "plugin:alpha", ToriMem_Process());
    ToriMem_GroupInit(&b, "plugin:beta", ToriMem_Process());
    ToriMem_GroupInit(&lib, "lib:monitortest", ToriMem_Process());
    pa = ToriMem_Alloc(&a, 3u << 20);
    pb = ToriMem_Alloc(&b, 1u << 20);
    pl = ToriMem_Alloc(&lib, 2u << 20);

    ClientMonitor_Arm(true);
    g_now_us += 1000000;
    sample(&m);
    CHECK(m.fps == 50, "fps %d", m.fps);
    CHECK(m.frames == 100, "%d complete frames", m.frames);
    CHECK(m.work_max_us == 15000 && m.work_p99_us == 5000, "max %u p99 %u", m.work_max_us, m.work_p99_us);
    CHECK(m.work_mean_us == 5100, "mean %u", m.work_mean_us);
    CHECK(m.interval_mean_us == 20000, "interval %u", m.interval_mean_us);
    CHECK(m.budget_us == 20000, "budget %u", m.budget_us);
    /* Busy needs a previous sample's frame count: the first is NOT_YET. */
    CHECK(m.busy_state == TORIRS_MONITOR_NOT_YET, "busy %d on the first sample after arming", m.busy_state);
    for( int i = 101; i < 126; i++ )
        FrameHistory_Push(&g_clock.frame_history, 10000u, (uint64_t)i * 20000u);
    g_now_us += 500000;
    sample(&m);
    CHECK(m.busy_state == TORIRS_MONITOR_KNOWN, "busy %d", m.busy_state);
    /* 25 complete frames since: 24 of 10 ms and the 5 ms one before them,
     * all 20 ms apart -> (24*10 + 5) / (25*20) = 490 permille. */
    CHECK(m.busy_permille == 490, "busy %u permille", m.busy_permille);

    {
        bool plugin = false;
        bool lib_found = false;
        for( int i = 0; i < m.group_count; i++ )
        {
            if( strcmp(m.groups[i].name, "plugin") == 0 )
                plugin = m.groups[i].live_bytes >= (4u << 20);
            if( strcmp(m.groups[i].name, "monitortest") == 0 )
                lib_found = m.groups[i].live_bytes == (2u << 20);
        }
        CHECK(plugin, "plugin:alpha and plugin:beta are not one 4 MB row");
        CHECK(lib_found, "lib:monitortest is not the 2 MB row \"monitortest\"");
        CHECK(m.heap_in_use_bytes >= (6u << 20), "in use %llu", (unsigned long long)m.heap_in_use_bytes);
        for( int i = 1; i < m.group_count; i++ )
            CHECK(m.groups[i - 1].live_bytes >= m.groups[i].live_bytes, "the groups are not largest first");
    }
    CHECK(m.process_state == TORIRS_MONITOR_KNOWN && m.process_bytes > 0, "process %d", m.process_state);
    CHECK(m.js_heap_state == TORIRS_MONITOR_ABSENT, "a native build has a JS heap row");
    ClientMonitor_Arm(false);

    ToriMem_Free(&a, pa);
    ToriMem_Free(&b, pb);
    ToriMem_Free(&lib, pl);
    ToriMem_GroupEnd(&a);
    ToriMem_GroupEnd(&b);
    ToriMem_GroupEnd(&lib);
}

static int
posted(int what)
{
    int n = 0;
    for( int i = 0; i < g_worker_posted_count; i++ )
        n += g_worker_posted[i] == what;
    return n;
}

static void
test_worker(void)
{
    struct ToriRS_ClientMonitor m;
    struct ToriPlatform_WorkerMonitorStats a;

    printf("TEST: the worker: no worker, no rows; a thread not started is never started or told; a running one\n"
           "      is told ON at the open, asked a STATS a sample, told OFF at the close, and nothing while closed\n");
    g_worker_state = TORIRS_MONITOR_WORKER_NONE;
    ClientMonitor_Arm(true);
    sample(&m);
    CHECK(m.worker_state == TORIRS_MONITOR_WORKER_NONE && g_worker_posted_count == 0, "a device with no worker was spoken to");
    ClientMonitor_Arm(false);

    g_worker_state = TORIRS_MONITOR_WORKER_NOT_STARTED;
    ClientMonitor_Arm(true);
    sample(&m);
    CHECK(m.worker_state == TORIRS_MONITOR_WORKER_NOT_STARTED && g_worker_posted_count == 0,
        "a thread not started was posted to (%d)", g_worker_posted_count);
    CHECK(m.worker_busy_state == TORIRS_MONITOR_NOT_YET, "a figure with no answer reads %d, not NOT_YET", m.worker_busy_state);
    /* It starts while the page is open: told at the next sample. */
    g_worker_state = TORIRS_MONITOR_WORKER_RUNNING;
    sample(&m);
    CHECK(posted(TORIPLATFORM_WORKER_MONITOR_ON) == 1 && posted(TORIPLATFORM_WORKER_MONITOR_STATS) == 1,
        "a thread that started while open: ON %d STATS %d", posted(TORIPLATFORM_WORKER_MONITOR_ON),
        posted(TORIPLATFORM_WORKER_MONITOR_STATS));
    /* Two answers half a second apart: 100 ms of turns, 50 ms of CPU, 20
     * reads, a 12 MB heap of the module's 64. */
    memset(&a, 0, sizeof(a));
    a.now_us = 10000000;
    a.busy_us = 1000;
    a.cpu_us = 5000;
    a.cpu_known = 1;
    a.heap_in_use = 12u << 20;
    a.heap_size = 64u << 20;
    a.heap_size_known = 1;
    a.hosted = 2;
    a.store_reads = 100;
    a.store_misses = 3;
    g_worker_answers[g_worker_answer_count++] = a;
    a.now_us += 500000;
    a.busy_us += 100000;
    a.cpu_us += 50000;
    a.store_reads += 20;
    g_worker_answers[g_worker_answer_count++] = a;
    g_tasks.on_worker = 41;
    g_tasks.here = 2;
    sample(&m);
    CHECK(m.worker_state == TORIRS_MONITOR_WORKER_RUNNING && m.worker_jobs == 2, "state %d jobs %d", m.worker_state, m.worker_jobs);
    CHECK(m.worker_busy_state == TORIRS_MONITOR_KNOWN && m.worker_busy_permille == 200, "busy %u", m.worker_busy_permille);
    CHECK(m.worker_cpu_state == TORIRS_MONITOR_KNOWN && m.worker_cpu_permille == 100, "cpu %u", m.worker_cpu_permille);
    CHECK(m.worker_heap_size_state == TORIRS_MONITOR_KNOWN && m.worker_heap_in_use_bytes == (12u << 20), "heap");
    CHECK(m.worker_store_reads_per_s == 40 && m.worker_store_misses == 3, "store %u/s, %u missing",
        m.worker_store_reads_per_s, m.worker_store_misses);
    CHECK(m.worker_opens_thread == 41 && m.worker_opens_inline == 2, "opens");
    CHECK(m.worker_decode_state == TORIRS_MONITOR_NOT_YET, "no IO channel reads as %d", m.worker_decode_state);
    ClientMonitor_Arm(false);
    CHECK(posted(TORIPLATFORM_WORKER_MONITOR_OFF) == 1, "the close did not say OFF");

    /* Lost: the last figures, said to be the last. */
    {
        int const before = g_worker_posted_count;
        g_worker_state = TORIRS_MONITOR_WORKER_LOST;
        ClientMonitor_Arm(true);
        sample(&m);
        CHECK(g_worker_posted_count == before, "a lost thread was posted to");
        ClientMonitor_Arm(false);
    }
    g_worker_state = TORIRS_MONITOR_WORKER_NONE;
}

static void
test_struct_size(void)
{
    struct ToriRS_ClientMonitor m;
    uint32_t const older = (uint32_t)offsetof(struct ToriRS_ClientMonitor, renderer);

    printf("TEST: a caller built against a shorter struct gets only its prefix\n");
    memset(&m, 0xEE, sizeof(m));
    m.struct_size = older;
    ClientMonitor_Arm(true);
    ClientMonitor_Sample(&g_clock, &m);
    ClientMonitor_Arm(false);
    CHECK(m.struct_size == older, "struct_size became %u", m.struct_size);
    CHECK(m.renderer == (int)0xEEEEEEEE, "a field past the caller's size was written");
}

int
main(void)
{
    ToriMem_Init();
    test_closed_is_plain();
    test_armed_counts_and_disarm_restores();
    test_wrap_and_a_new_transport();
    test_frames_and_memory();
    test_worker();
    test_struct_size();
    if( g_failures )
    {
        printf("client_monitor_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("client_monitor_test: all passed\n");
    return 0;
}
