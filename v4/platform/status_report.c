#include "platform/status_report.h"

#include "perf/client_monitor.h"

#if TORIRS_CLIENT_MONITOR

#include "mem/torirs_mem.h"
#include "perf/frame_clock.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_thread.h"
#include "platform/renderer.h"
#include "platform/renderer_run.h"
#include "platform/sound.h"
#include "platform/sound_device.h"
#include "plugin/torirs_plugin_api.h"
#include "render/torirs_renderer_kind.h"
#include "task/task_wire.h"

#include <assert.h>
#include <string.h>

struct StatusReport
{
    struct StatusSources from;
    struct FrameClock clock; /* of it the pictures a second, and the last 1024 frames */
    uint64_t now_us;         /* of the measurement that is being made */
    struct GpuDescription gpu;
    void const* described_renderer; /* whose that is: a renderer's own pointer */
    struct ToriRS_ClientMonitor measured;
};

/* ---- what v3's measuring asks: struct ClientMonitorHostOps ---- */

static void
describe_renderer(
    struct StatusReport* report,
    struct ClientMonitorHostSample* out)
{
    struct RendererRun const* const run = report->from.renderer_run;
    struct Renderer const* const renderer = run->renderer;

    out->renderer = renderer->kind >= 0 ? renderer->kind : TORIRS_RENDERER_KIND_SOFTWARE;
    if( !renderer->describe_gpu )
    {
        out->context =
            run->rejected_choice ? TORIRS_MONITOR_CONTEXT_FELL_BACK : TORIRS_MONITOR_CONTEXT_NONE;
        out->gpu_state = TORIRS_MONITOR_NOT_ON_RENDERER;
        out->gpu_bytes_state = TORIRS_MONITOR_NOT_ON_RENDERER;
        return;
    }
    if( report->described_renderer != run->self )
        memset(&report->gpu, 0, sizeof(report->gpu));
    report->described_renderer = run->self;
    out->context = renderer->is_lost && renderer->is_lost(run->self) ? TORIRS_MONITOR_CONTEXT_LOST
                                                                     : TORIRS_MONITOR_CONTEXT_LIVE;
    if( out->context == TORIRS_MONITOR_CONTEXT_LIVE )
        renderer->describe_gpu(run->self, &report->gpu);
    out->gpu_state = report->gpu.name[0] ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu = report->gpu.name;
    out->gpu_version = report->gpu.driver;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
    out->gpu_bytes = report->gpu.bytes;
}

static void
describe_sound(
    struct StatusSources const* from,
    struct ClientMonitorHostSample* out)
{
    struct SoundVoiceCounts counts;

    out->audio_state = from->is_silent ? TORIRS_MONITOR_ABSENT : TORIRS_MONITOR_NOT_ON_PLATFORM;
    if( !from->sound )
        return;
    PlatformSound_CountVoices(from->sound, &counts);
    out->audio_state = TORIRS_MONITOR_KNOWN;
    out->audio_voices = counts.playing;
    out->audio_dropped_frames = counts.dropped_frames;
    out->audio_stolen_voices = counts.stolen;
}

static void
describe_machine(
    void* user,
    struct ClientMonitorHostSample* out)
{
    struct StatusReport* const report = user;

    out->now_us = report->now_us;
    describe_renderer(report, out);
    describe_sound(&report->from, out);
}

static struct NetTransport*
get_transport(void* user)
{
    return ((struct StatusReport*)user)->from.transport;
}

static int
get_worker_state(void* user)
{
    struct ToriPlatform_WorkerThread* const worker = ((struct StatusReport*)user)->from.worker;
    int state;

    if( !worker )
        return TORIRS_MONITOR_WORKER_NONE;
    state = ToriPlatform_WorkerThread_State(worker);
    if( ToriPlatform_WorkerThread_Lost(worker) || state == PLATFORM_WORKER_DEAD )
        return TORIRS_MONITOR_WORKER_LOST;
    if( state == TORIPLATFORM_WORKER_THREAD_NONE )
        return TORIRS_MONITOR_WORKER_NOT_STARTED;
    return state == PLATFORM_WORKER_STARTING ? TORIRS_MONITOR_WORKER_STARTING
                                             : TORIRS_MONITOR_WORKER_RUNNING;
}

/* To the thread's loop itself, in its own channel, and not to a kind of work. */
static bool
send_worker_command(
    void* user,
    int command)
{
    int const state = get_worker_state(user);
    struct TaskWire* wire;

    if( state != TORIRS_MONITOR_WORKER_STARTING && state != TORIRS_MONITOR_WORKER_RUNNING )
        return false;
    wire = TaskWire_New(0);
    wire->what = command;
    ToriPlatform_WorkerThread_Post(
        ((struct StatusReport*)user)->from.worker, TORIPLATFORM_WORKER_CHANNEL_MONITOR, wire);
    return true;
}

static bool
take_worker_answer(
    void* user,
    struct ToriPlatform_WorkerMonitorStats* out)
{
    struct ToriPlatform_WorkerThread* const worker = ((struct StatusReport*)user)->from.worker;
    struct TaskWire* const wire =
        worker ? ToriPlatform_WorkerThread_Take(worker, TORIPLATFORM_WORKER_CHANNEL_MONITOR) : NULL;

    if( !wire )
        return false;
    assert(wire->what == TORIPLATFORM_WORKER_MONITOR_ANSWER);
    assert(wire->size == (int)sizeof(*out));
    memcpy(out, TaskWire_Payload(wire), sizeof(*out));
    TaskWire_Free(wire);
    return true;
}

/* The sealed tasks are the game's: it fills in how many there were (game/plugin_exec_status.c). */
static bool
leave_worker_tasks(
    void* user,
    struct ClientMonitorWorkerTasks* out)
{
    return false;
}

static bool
leave_worker_unpacks(
    void* user,
    uint32_t* sent,
    uint32_t* answered)
{
    return false;
}

static struct ClientMonitorHostOps const k_ops = {
    .sample = describe_machine,
    .transport = get_transport,
    .worker_state = get_worker_state,
    .worker_post = send_worker_command,
    .worker_take = take_worker_answer,
    .worker_tasks = leave_worker_tasks,
    .worker_unpacks = leave_worker_unpacks,
};

/* ---- */

struct StatusReport*
StatusReport_Start(struct StatusSources const* sources)
{
    struct StatusReport* const report = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*report));

    assert(report);
    assert(sources);
    assert(sources->renderer_run);
    report->from = *sources;
    ClientMonitor_Install(&k_ops, report);
    (void)ClientMonitor_Arm(true);
    return report;
}

void
StatusReport_Stop(struct StatusReport* report)
{
    if( !report )
        return;
    (void)ClientMonitor_Arm(false);
    ToriMem_Free(ToriMem_Process(), report);
}

void
StatusReport_AddFrame(
    struct StatusReport* report,
    uint64_t began_us,
    uint64_t end_us,
    bool drew)
{
    assert(report);
    if( report->clock.frame_history.pushed == 0 )
        report->clock.fps.window_start_ms = began_us / 1000u;
    FrameHistory_Push(&report->clock.frame_history, end_us - began_us, began_us);
    if( drew )
        FrameClockFps_NoteDrawn(&report->clock.fps, end_us / 1000u);
}

struct ToriRS_ClientMonitor const*
StatusReport_MeasureClient(
    struct StatusReport* report,
    uint64_t now_us)
{
    struct ToriRS_ClientMonitor* const measured = &report->measured;

    assert(report);
    report->now_us = now_us;
    *measured = (struct ToriRS_ClientMonitor){ .struct_size = sizeof(*measured) };
    ClientMonitor_Sample(&report->clock, measured);
    /* v3 counts the pictures of a whole second. In the first one it goes by the time between them;
     * 0: that is not known either, and GameCore says the pace that it keeps to. */
    if( measured->fps == 0 && report->clock.fps.window_frames > 0 &&
        measured->interval_mean_us > 0 )
        measured->fps =
            (int)((1000000u + measured->interval_mean_us / 2) / measured->interval_mean_us);
    return measured;
}

struct FrameHistory const*
StatusReport_GetFrames(struct StatusReport const* report)
{
    assert(report);
    return &report->clock.frame_history;
}

#else

/* Without telemetry (TELEMETRY=0) the page has no such rows, and nobody asks. */

#include <assert.h>
#include <stddef.h>

struct StatusReport*
StatusReport_Start(struct StatusSources const* sources)
{
    assert(!"this build measures nothing");
    return NULL;
}

void
StatusReport_Stop(struct StatusReport* report)
{
    assert(!report);
}

void
StatusReport_AddFrame(
    struct StatusReport* report,
    uint64_t began_us,
    uint64_t end_us,
    bool drew)
{
    assert(report);
}

struct ToriRS_ClientMonitor const*
StatusReport_MeasureClient(
    struct StatusReport* report,
    uint64_t now_us)
{
    assert(report);
    return NULL;
}

struct FrameHistory const*
StatusReport_GetFrames(struct StatusReport const* report)
{
    assert(report);
    return NULL;
}

#endif
