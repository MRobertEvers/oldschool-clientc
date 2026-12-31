/* The page "Status" of the client's settings, the platform's half (platform/status_report.h): each
 * number is worked out here by hand from what went in. And while it is closed the transport has its
 * own functions, and no byte is held. What the page makes of it: plugins_test.c. */
#include "cmd/cmdbus.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/net.h"
#include "perf/client_monitor.h"
#include "perf/frame_history.h"
#include "platform/net_transport.h"
#include "platform/platform_worker_thread.h"
#include "platform/renderer.h"
#include "platform/renderer_gpu.h"
#include "platform/renderer_run.h"
#include "platform/status_report.h"
#include "platform/vertex_makers.h"
#include "plugin/torirs_plugin_api.h"
#include "render/torirs_renderer_kind.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #is);                                   \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...) (printf("ok   " __VA_ARGS__), printf("\n"))

/* ---- a server that sends and takes a known number of bytes ---- */

enum
{
    IN_BYTES = 300,
    OUT_BYTES = 40,
    FRAME_US = 20000,
    WORK_US = 5000,
    LONG_WORK_US = 30000,
    FRAMES = 25 /* half a second */
};

static struct ToriRS_Network* g_network;
static struct ToriRS_CmdBus* g_bus;

static void
exchange_bytes(
    struct NetTransport* transport,
    struct ToriRS_Network* network,
    struct ToriRS_CmdBus* bus)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    while( CmdRing_Pop(&network->out, &header, payload) )
        continue;
    (void)CmdRing_Push(&bus->ring, TORIRS_CMD_NET_RECV, payload, IN_BYTES);
    (void)CmdRing_Push(
        &bus->ring, TORIRS_CMD_NET_STATUS, payload, 4); /* is no byte of the game's */
}

static void
keep_transport(struct NetTransport* transport)
{}

static struct NetTransportVTable const k_transport = { .poll = exchange_bytes,
                                                       .free_ = keep_transport };
static struct NetTransport g_transport;

/* ---- a renderer that has a GPU ---- */

static bool g_lost;
static int g_descriptions;

static bool
is_gpu_lost(void* self)
{
    return g_lost;
}

static void
describe_gpu(
    void* self,
    struct GpuDescription* out)
{
    g_descriptions++;
    snprintf(out->name, sizeof(out->name), "A GPU");
    snprintf(out->driver, sizeof(out->driver), "Its driver 1.2");
    out->bytes = 123456789;
}

static struct Renderer const k_gpu_renderer = {
    .name = "gpu",
    .kind = TORIRS_RENDERER_KIND_GLES3_DEPTH,
    .is_lost = is_gpu_lost,
    .describe_gpu = describe_gpu,
};
static struct Renderer const k_plain_renderer = { .name = "plain",
                                                  .kind = TORIRS_RENDERER_KIND_SOFTWARE };
static struct RendererRun g_run = { .renderer = &k_gpu_renderer, .self = &g_lost };

/* ---- */

static uint64_t g_now_us = 5000000;

/* So many frames of 20 ms, 5 of them work; every tenth works 30 and begins the next one late. */
static void
run_frames(
    struct StatusReport* report,
    int count)
{
    static uint8_t bytes[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;

    for( int i = 1; i <= count; i++ )
    {
        uint64_t const work = i % 10 == 0 ? LONG_WORK_US : WORK_US;

        (void)CmdRing_Push(&g_network->out, TORIRS_NET_OUT_SEND_DATA, bytes, OUT_BYTES);
        NetTransport_Poll(&g_transport, g_network, g_bus);
        while( CmdRing_Pop(&g_bus->ring, &header, bytes) )
            continue;
        if( report )
            StatusReport_AddFrame(report, g_now_us, g_now_us + work, true);
        g_now_us += work > FRAME_US ? work : FRAME_US;
    }
}

static struct StatusReport*
start_report(struct ToriPlatform_WorkerThread* worker)
{
    return StatusReport_Start(&(struct StatusSources){
        .transport = &g_transport, .worker = worker, .renderer_run = &g_run });
}

/* The frames of the first half second are 25: 23 of 20 ms and two of 30. */
static void
test_numbers(void)
{
    uint32_t work[FRAMES];
    uint32_t interval[FRAMES];
    uint64_t const began_us = g_now_us;
    struct StatusReport* const report = start_report(NULL);
    struct ToriRS_ClientMonitor const* now;
    uint32_t span_us;

    CHECK(g_transport.ops != g_transport.vtable);
    run_frames(report, 1);
    now = StatusReport_MeasureClient(report, g_now_us);
    CHECK(now->frames == 0 && now->fps == 0);
    CHECK(now->net_state == TORIRS_MONITOR_NOT_YET);
    CHECK(now->busy_state == TORIRS_MONITOR_NOT_YET);
    CHECK(now->cpu_state == TORIRS_MONITOR_NOT_YET);
    OK("the first measurement: a rate has no number yet, and says so");

    run_frames(report, FRAMES);
    span_us = (uint32_t)(g_now_us - began_us) - FRAME_US;
    CHECK(span_us == 23 * FRAME_US + 2 * LONG_WORK_US);
    now = StatusReport_MeasureClient(report, g_now_us);
    CHECK(now->net_state == TORIRS_MONITOR_KNOWN);
    CHECK(now->net_in_bytes_per_s == FRAMES * IN_BYTES * 1000000ull / span_us);
    CHECK(now->net_out_bytes_per_s == FRAMES * OUT_BYTES * 1000000ull / span_us);
    OK("the network: %u bytes a second came and %u went, as they were sent",
       now->net_in_bytes_per_s,
       now->net_out_bytes_per_s);

    /* 26 were noted; the last one has no interval yet. */
    CHECK(now->frames == FRAMES);
    CHECK(now->work_max_us == LONG_WORK_US);
    CHECK(now->work_p99_us == LONG_WORK_US);
    CHECK(now->work_mean_us == (23 * WORK_US + 2 * LONG_WORK_US) / FRAMES);
    CHECK(now->interval_mean_us == (23 * FRAME_US + 2 * LONG_WORK_US) / FRAMES);
    CHECK(now->busy_state == TORIRS_MONITOR_KNOWN);
    CHECK(now->fps == 48); /* 25 in 520 ms */
    CHECK(FrameHistory_Copy(StatusReport_GetFrames(report), work, interval, FRAMES) == FRAMES);
    CHECK(work[10] == LONG_WORK_US && interval[10] == LONG_WORK_US);
    CHECK(work[11] == WORK_US && interval[11] == FRAME_US);
    OK("the frames: %d a second, %u us of work at the mean, %u at the most, and each in the chart",
       now->fps,
       now->work_mean_us,
       now->work_max_us);

    CHECK(now->renderer == TORIRS_RENDERER_KIND_GLES3_DEPTH);
    CHECK(now->context == TORIRS_MONITOR_CONTEXT_LIVE);
    CHECK(now->gpu_state == TORIRS_MONITOR_KNOWN && strcmp(now->gpu, "A GPU") == 0);
    CHECK(strcmp(now->gpu_version, "Its driver 1.2") == 0);
    CHECK(now->gpu_bytes_state == TORIRS_MONITOR_KNOWN && now->gpu_bytes == 123456789);
    CHECK(now->audio_state == TORIRS_MONITOR_NOT_ON_PLATFORM); /* wanted, and there is no device */
    CHECK(now->worker_state == TORIRS_MONITOR_WORKER_NONE);
    CHECK(now->process_state == TORIRS_MONITOR_KNOWN && now->process_bytes > 1000000);
    CHECK(now->cpu_state == TORIRS_MONITOR_KNOWN); /* of this very thread, by the system's clock */
    OK("the GPU by its renderer's word; the process's memory; no thread and no sound device");
    StatusReport_Stop(report);
}

/* Whoever asks for 7 MB on the assets' group is seen there. */
static void
test_memory_groups(void)
{
    enum
    {
        BYTES = 7 << 20
    };
    struct StatusReport* const report = start_report(NULL);
    void* const block = ToriMem_Alloc(ToriMem_Assets(), BYTES);
    struct ToriRS_ClientMonitor const* const now = StatusReport_MeasureClient(report, g_now_us);

    CHECK(block);
    CHECK(now->group_count > 0);
    CHECK(strcmp(now->groups[0].name, "assets") == 0);
    CHECK(now->groups[0].live_bytes >= BYTES && now->groups[0].live_bytes < BYTES + (1 << 20));
    CHECK(now->heap_in_use_bytes == (uint64_t)ToriMem_LiveTotal());
    CHECK(now->heap_in_use_bytes >= now->groups[0].live_bytes);
    ToriMem_Free(ToriMem_Assets(), block);
    StatusReport_Stop(report);
    OK("the memory: ToriMem's groups, the largest first, and all of them together");
}

static void
test_renderers(void)
{
    struct StatusReport* const report = start_report(NULL);
    struct ToriRS_ClientMonitor const* now;
    int const before = g_descriptions;

    g_lost = true;
    now = StatusReport_MeasureClient(report, g_now_us);
    CHECK(now->context == TORIRS_MONITOR_CONTEXT_LOST);
    CHECK(g_descriptions == before); /* nothing is asked of a GPU that is gone */
    g_lost = false;

    g_run.renderer = &k_plain_renderer;
    g_run.self = &g_run;
    now = StatusReport_MeasureClient(report, g_now_us);
    CHECK(now->context == TORIRS_MONITOR_CONTEXT_NONE);
    CHECK(now->gpu_state == TORIRS_MONITOR_NOT_ON_RENDERER && !now->gpu[0]);
    CHECK(now->gpu_bytes_state == TORIRS_MONITOR_NOT_ON_RENDERER);
    g_run.rejected_choice = TORIRS_RENDERER_KIND_GLES3_DEPTH + 1;
    now = StatusReport_MeasureClient(report, g_now_us);
    CHECK(now->context == TORIRS_MONITOR_CONTEXT_FELL_BACK);
    g_run.rejected_choice = 0;
    g_run.renderer = &k_gpu_renderer;
    g_run.self = &g_lost;
    StatusReport_Stop(report);
    OK("a GPU that is lost, none, and one that did not start: each has its word, and none a 0");
}

/* A browser says the GPU's name, and OpenGL there another one, at every measurement. */
static void
test_name_stays(void)
{
    struct GpuDescription gpu = { .name = "The GPU's own name" };

    RendererGpu_CopyDescription(&gpu, "WebKit WebGL", "Its driver");
    RendererGpu_CopyDescription(&gpu, "WebKit WebGL", NULL);
    CHECK(strcmp(gpu.name, "The GPU's own name") == 0);
    CHECK(strcmp(gpu.driver, "Its driver") == 0);
    OK("a GPU's name that is known stays");
}

/* The real thread answers for itself. */
static void
test_worker(void)
{
    struct ToriPlatform_WorkerThread* const worker = ToriPlatform_WorkerThread_New();
    struct StatusReport* report;
    struct ToriRS_ClientMonitor const* now;
    int measurements = 0;

    CHECK(ToriPlatform_WorkerThread_Start(worker));
    report = start_report(worker);
    do
    {
        usleep(10000);
        now = StatusReport_MeasureClient(report, g_now_us += 10000);
        CHECK(now->worker_state != TORIRS_MONITOR_WORKER_LOST);
        CHECK(++measurements < 500);
    } while( now->worker_busy_state != TORIRS_MONITOR_KNOWN );
    CHECK(now->worker_state == TORIRS_MONITOR_WORKER_RUNNING);
    CHECK(now->worker_jobs_state == TORIRS_MONITOR_KNOWN && now->worker_jobs == 0);
    CHECK(now->worker_busy_permille < 500); /* it has nothing to do */
    CHECK(now->worker_heap_state == TORIRS_MONITOR_KNOWN);
    CHECK(now->worker_cpu_state == TORIRS_MONITOR_KNOWN);
    StatusReport_Stop(report);
    report = start_report(worker); /* the page is opened again: an answer may be on its way yet */
    now = StatusReport_MeasureClient(report, g_now_us += 10000);
    CHECK(now->worker_state == TORIRS_MONITOR_WORKER_RUNNING);
    StatusReport_Stop(report);
    ToriPlatform_WorkerThread_Free(worker);
    OK("the background thread says itself how busy it is, after %d measurements", measurements);
}

static void
test_closed(void)
{
    uint64_t const measured = ClientMonitor_SampleCount();
    long long const held = (long long)ToriMem_LiveTotal();

    CHECK(g_transport.ops == g_transport.vtable);
    run_frames(NULL, 100);
    CHECK(ClientMonitor_SampleCount() == measured);
    CHECK((long long)ToriMem_LiveTotal() == held);
    StatusReport_Stop(NULL);
    OK("closed: the transport has its own functions, nothing is measured and nothing is held");
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    VertexMakers_InstallAll();
    g_network = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*g_network));
    g_bus = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*g_bus));
    CHECK(g_network);
    CHECK(g_bus);
    CmdRing_Init(&g_network->out);
    CmdRing_Init(&g_bus->ring);
    NetTransport_Init(&g_transport, &k_transport);
    before = (long long)ToriMem_LiveTotal();

    test_closed();
    test_numbers();
    test_closed();
    test_memory_groups();
    test_renderers();
    test_name_stays();
    test_closed();
    CHECK((long long)ToriMem_LiveTotal() == before);
    test_worker();
    test_closed();

    ToriMem_Free(ToriMem_Net(), g_network);
    ToriMem_Free(ToriMem_Net(), g_bus);
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown();
    printf("status_report: PASS\n");
    return 0;
}
