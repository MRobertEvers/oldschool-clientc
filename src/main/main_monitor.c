/*
 * The client monitor's host half: what only the frame loop's owner knows --
 * the pacer's budget, the renderer drawing and its GPU, the audio device and
 * the game's transport. Read at a sample, which the Client Settings Status
 * page takes twice a second while it is open. @see perf/client_monitor.h.
 */
#include "main/main_internal.h"

#if TORIRS_CLIENT_MONITOR

#include "perf/client_monitor.h"
#include "platform/platform_io.h"
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_thread.h"
#include "plugin/torirs_plugin_api.h"
#include "task_runner.h"
#include "coop/bridge/coop_bridge.h"
#include "taskworker/taskworker.h"

static void
main_monitor_sample(
    void* user,
    struct ClientMonitorHostSample* out)
{
    struct MainHost* host = user;
    struct MainRendererBackend const* backend;
    int period_ms;

    assert(host);
    assert(out);
    out->now_us = PlatformWindow_TicksUs();

    /* The budget the chart rules its line at: the pacer's period -- or, in a
     * browser whose frames requestAnimationFrame is pacing, the display's,
     * which is then what a frame has before the next is due (a 60 Hz screen
     * under a 20 ms period draws every 16.7 ms). */
    period_ms = ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer);
    out->budget_us = period_ms > 0 ? (uint32_t)period_ms * 1000u : 16667u;
#if defined(TORIRS_PLATFORM_WEB)
    if( host->pacing.paced_mode == EM_TIMING_RAF && host->pacing.display_period.estimate_us > 0 &&
        (period_ms <= 0 || host->pacing.display_period.estimate_us < out->budget_us) )
        out->budget_us = (uint32_t)host->pacing.display_period.estimate_us;
#endif

    out->renderer = (int)host->renderer.active;
    backend = MainRenderer_Live(host);
    assert(backend);
    if( backend->monitor )
        backend->monitor(host, out);
    else
    {
        /* Software: no context and no GPU of ours. A GPU pick that could not
         * start is why software is drawing, and the row says so. */
        out->context = host->renderer.refused ? TORIRS_MONITOR_CONTEXT_FELL_BACK : TORIRS_MONITOR_CONTEXT_NONE;
        out->gpu_state = TORIRS_MONITOR_NOT_ON_RENDERER;
        out->gpu_bytes_state = TORIRS_MONITOR_NOT_ON_RENDERER;
    }

    if( host->audio )
    {
        struct PlatformAudioStats const stats = PlatformAudio_Stats(host->audio);
        out->audio_state = stats.device_open ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_ON_PLATFORM;
        out->audio_voices = stats.voices_live;
        out->audio_dropped_frames = stats.stream_dropped_frames;
        out->audio_stolen_voices = stats.voices_stolen;
    }
    else
        out->audio_state = TORIRS_MONITOR_ABSENT;
}

#if defined(TORIRS_PLATFORM_WEB)
EM_JS(int, main_monitor_webgl_unmasked_js, (char* out, int size), {
    var gl = (typeof GLctx !== 'undefined') ? GLctx : null;
    var ext = gl && gl.getExtension('WEBGL_debug_renderer_info');
    var name = ext ? gl.getParameter(ext.UNMASKED_RENDERER_WEBGL) : null;
    if (!name)
        return 0;
    /* "ANGLE (Apple, ANGLE Metal Renderer: Apple M4 Max, Unspecified Version)"
     * and "ANGLE (NVIDIA, NVIDIA GeForce RTX 3070 Direct3D11 vs_5_0 ps_5_0,
     * D3D11)": the GPU is the second field. */
    name = String(name);
    if (name.indexOf('ANGLE (') === 0) {
        var parts = name.substring(7).split(',');
        if (parts.length > 1) {
            var gpu = parts[1].trim();
            var at = gpu.indexOf('Renderer:');
            if (at >= 0)
                gpu = gpu.substring(at + 9).trim();
            var close = gpu.indexOf(')');
            name = close >= 0 ? gpu.substring(0, close) : gpu;
        }
    }
    stringToUTF8(String(name), out, size);
    return 1;
});

bool
main_monitor_webgl_unmasked(
    char* out,
    size_t size)
{
    assert(out);
    assert(size > 0);
    if( out[0] )
        return true;
    return main_monitor_webgl_unmasked_js(out, (int)size) != 0;
}
#endif

static struct NetTransport*
main_monitor_transport(void* user)
{
    struct MainHost* host = user;

    assert(host);
    return host->sock;
}

static int
main_monitor_worker_state(void* user)
{
    struct MainHost* host = user;
    struct ToriPlatform_WorkerThread* thread;
    int state;

    assert(host);
    thread = host->app.worker_thread;
    if( !thread || ToriPlatform_WorkerThread_Budget(thread)->workers <= 0 )
        return TORIRS_MONITOR_WORKER_NONE;
    state = ToriPlatform_WorkerThread_State(thread);
    if( ToriPlatform_WorkerThread_Lost(thread) || state == PLATFORM_WORKER_DEAD )
        return TORIRS_MONITOR_WORKER_LOST;
    if( state == TORIPLATFORM_WORKER_THREAD_NONE )
        return TORIRS_MONITOR_WORKER_NOT_STARTED;
    if( state == PLATFORM_WORKER_STARTING )
        return TORIRS_MONITOR_WORKER_STARTING;
    return TORIRS_MONITOR_WORKER_RUNNING;
}

static bool
main_monitor_worker_post(
    void* user,
    int what)
{
    struct MainHost* host = user;
    struct ToriPlatform_WorkerThread* thread;
    struct TaskWorker_Wire* wire;
    int state;

    assert(host);
    thread = host->app.worker_thread;
    /* Never ToriPlatform_WorkerThread_Worker: that would start one. */
    if( !thread )
        return false;
    state = ToriPlatform_WorkerThread_State(thread);
    if( state != PLATFORM_WORKER_STARTING && state != PLATFORM_WORKER_READY )
        return false;
    wire = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));
    wire->what = what;
    ToriPlatform_WorkerThread_Post(thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR, wire);
    return true;
}

static bool
main_monitor_worker_take(
    void* user,
    struct ToriPlatform_WorkerMonitorStats* out)
{
    struct MainHost* host = user;
    struct TaskWorker_Wire* wire;

    assert(host);
    assert(out);
    if( !host->app.worker_thread )
        return false;
    wire = ToriPlatform_WorkerThread_Take(host->app.worker_thread, TORIPLATFORM_WORKER_CHANNEL_MONITOR);
    if( !wire )
        return false;
    assert(wire->what == TORIPLATFORM_WORKER_MONITOR_ANSWER);
    assert(wire->size == (int)sizeof(*out));
    memcpy(out, TaskWorker_Threaded_WireBlock(wire), sizeof(*out));
    TaskWorker_Threaded_WireFree(wire);
    return true;
}

static bool
main_monitor_worker_tasks(
    void* user,
    struct ClientMonitorWorkerTasks* out)
{
    struct MainHost* host = user;
    struct TaskWorker_Stats const* rebuild;
    struct CoopBridgeStats sealed;

    assert(host);
    assert(out);
    if( !host->app.workers )
        return false;
    rebuild = TaskWorker_ServiceStats(host->app.workers);
    sealed = CoopBridge_Stats(host->app.coop);
    out->on_worker = sealed.worker + rebuild->opens_thread;
    out->here = sealed.here;
    out->run_again = sealed.run_again + rebuild->restarts + rebuild->locked_restarts;
    out->workers_lost = ToriPlatform_WorkerThread_Lost(host->app.worker_thread);
    return true;
}

static bool
main_monitor_worker_decode(
    void* user,
    struct ToriPlatform_WorkerDecodeStats* out)
{
    struct MainHost* host = user;

    assert(host);
    assert(out);
    if( !host->app.frame_runner.px )
        return false;
    return Platform_IO_WorkerDecodeStats(host->app.frame_runner.px, out);
}

static struct ClientMonitorHostOps const k_main_monitor = {
    .sample = main_monitor_sample,
    .transport = main_monitor_transport,
    .worker_state = main_monitor_worker_state,
    .worker_post = main_monitor_worker_post,
    .worker_take = main_monitor_worker_take,
    .worker_tasks = main_monitor_worker_tasks,
    .worker_decode = main_monitor_worker_decode,
};

void
MainMonitor_Install(struct MainHost* host)
{
    assert(host);
    ClientMonitor_Install(&k_main_monitor, host);
}

#endif /* TORIRS_CLIENT_MONITOR */
