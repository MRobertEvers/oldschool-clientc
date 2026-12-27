#ifndef SRC_PERF_CLIENT_MONITOR_H
#define SRC_PERF_CLIENT_MONITOR_H

/*
 * THE CLIENT MONITOR -- what the Client Settings Status section shows, behind
 * ONE compile-time switch.
 *
 * WHAT IT IS. One sample of the client, taken twice a second while that page
 * is open and never otherwise: the frame history summarised, the renderer and
 * its GPU, main-thread busy and CPU, ToriMem's subsystems against the heap
 * they live in, the process's memory, the network's rates and the audio
 * voices. The plugin reads it through api->client->monitor
 * (plugin/torirs_plugin_api.h, struct ToriRS_ClientMonitor).
 *
 * CLOSED IS FREE. A closed page runs exactly what a client without the
 * monitor runs. Nothing is counted ahead of time and nothing is tested per
 * frame:
 *   - every figure is READ at the sample, from state the client keeps anyway
 *     (the frame history, ToriMem's group counters, the renderer's own pool
 *     sizes, the audio backend's stats) or from the OS (thread CPU, process
 *     and heap size);
 *   - the one figure with no free source, the network's bytes, gets a
 *     counting twin of the transport's ops table, swapped in when the page
 *     arms the monitor and swapped out when it disarms
 *     (ClientMonitor_Arm, NetTransport::ops);
 *   - the page is TOLD it was shown (on_panel_shown) and arms its 500 ms
 *     timer then, so nothing on the frame path asks whether it is up.
 * The frame history the samples summarise is written every frame either way:
 * it replaced the frame-time ring at fewer instructions
 * (perf/frame_history.h), and the frame-time panel and the plugin API's
 * frame_work_us read it too.
 *
 * THE SWITCH. `TORIRS_CLIENT_MONITOR` (make: TORIRS_CLIENT_MONITOR=0 adds
 * -DTORIRS_CLIENT_MONITOR=0 and its own object-directory suffix `_nomon`).
 * On by default, in every shipped lane. Off, the sample, the twin, the host's
 * install and the on_panel_shown event compile out, and the page shows one
 * row, TORIRS_CLIENT_MONITOR_NOT_COMPILED_IN.
 */

#include <stdbool.h>
#include <stdint.h>

/* Telemetry's client_monitor source: compiled with the module
 * (TORIRS_TELEMETRY), and the Status page arms it only while the telemetry
 * master and the source are on (plugins/client_settings.c). */
#ifndef TORIRS_CLIENT_MONITOR
#if defined(TORIRS_TELEMETRY) && !TORIRS_TELEMETRY
#define TORIRS_CLIENT_MONITOR 0
#else
#define TORIRS_CLIENT_MONITOR 1
#endif
#endif

/* The one row a build without the monitor shows where the Status rows were. */
#define TORIRS_CLIENT_MONITOR_NOT_COMPILED_IN "Client monitor not compiled in"

struct FrameClock;
struct NetTransport;
struct ToriRS_ClientMonitor;

/*
 * What only the frame loop's owner knows (main/main_monitor.c), read at the
 * sample. The strings are the renderer's own cache and stay valid until the
 * next sample.
 */
struct ClientMonitorHostSample
{
    /** PlatformWindow_TicksUs: the wall clock the rates divide by. */
    uint64_t now_us;
    /** The pacer's period, or the display's when uncapped. */
    uint32_t budget_us;
    /** enum ToriRS_RendererKind. */
    int renderer;
    /** enum ToriRS_MonitorContext. */
    int context;
    /** enum ToriRS_MonitorFigure, with the two strings. */
    int gpu_state;
    char const* gpu;
    char const* gpu_version;
    int gpu_bytes_state;
    uint64_t gpu_bytes;
    int audio_state;
    int audio_voices;
    int audio_dropped_frames;
    int audio_stolen_voices;
};

/** Work that may leave the game thread, since the session began. */
struct ClientMonitorWorkerTasks
{
    int on_worker;
    int here;
    int run_again;
    int workers_lost;
};

struct ToriPlatform_WorkerDecodeStats;
struct ToriPlatform_WorkerMonitorStats;

struct ClientMonitorHostOps
{
    void (*sample)(
        void* user,
        struct ClientMonitorHostSample* out);
    /** The game's transport now, or NULL before one exists. */
    struct NetTransport* (*transport)(void* user);
    /** The platform's worker thread as an enum ToriRS_MonitorWorker. Asking
     *  never starts it. */
    int (*worker_state)(void* user);
    /** Post one of the worker loop's own commands (TORIPLATFORM_WORKER_
     *  MONITOR_ON / _OFF / _STATS) to a thread that is starting or running;
     *  false (nothing sent) to one that is not. */
    bool (*worker_post)(
        void* user,
        int what);
    /** One STATS answer that has come back, or false. */
    bool (*worker_take)(
        void* user,
        struct ToriPlatform_WorkerMonitorStats* out);
    /** The sealed tasks' and the world rebuild's counts; false before there
     *  are any. */
    bool (*worker_tasks)(
        void* user,
        struct ClientMonitorWorkerTasks* out);
    /** The IO executor's worker channel's counters; false with none. */
    bool (*worker_decode)(
        void* user,
        struct ToriPlatform_WorkerDecodeStats* out);
};

#if TORIRS_CLIENT_MONITOR

/** Boot: where the host's half comes from. Called once, by main. */
void
ClientMonitor_Install(
    struct ClientMonitorHostOps const* ops,
    void* user);

/**
 * One more reader (on) or one fewer (off). The first arms: the transport's
 * counting twin goes in and the main thread is captured for its CPU clock.
 * The last disarms: the plain ops go back. Returns the readers left.
 */
int
ClientMonitor_Arm(bool on);

/** Readers armed now. */
int
ClientMonitor_Armed(void);

/** One sample of the frame loop whose clock this is. The monitor must be
 *  armed. */
void
ClientMonitor_Sample(
    struct FrameClock const* clock,
    struct ToriRS_ClientMonitor* out);

/** Samples taken since boot: what a closed page must leave unchanged. */
uint64_t
ClientMonitor_SampleCount(void);

/** `t` polls through its own kind's table, not the twin. */
bool
ClientMonitor_TransportPlain(struct NetTransport const* t);

/** The host's transport now: -1 none, 0 plain, 1 the counting twin. For the
 *  agent API's plugin_page reply, which is how a run proves a closed page
 *  left the plain ops behind. */
int
ClientMonitor_TransportState(void);

#else

static inline int
ClientMonitor_Armed(void)
{
    return 0;
}

#endif /* TORIRS_CLIENT_MONITOR */

#endif /* SRC_PERF_CLIENT_MONITOR_H */
