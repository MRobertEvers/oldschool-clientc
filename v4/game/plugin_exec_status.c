/*
 * PluginExec, the page "Status" of the client's settings: how the last frames went, whose the
 * memory is, the network, the sound, the GPU and the background thread, in v3's words (struct
 * ToriRS_ClientMonitor).
 *
 * WHILE NO PAGE SHOWS IT THERE IS NOTHING: core->status is NULL, and the platform, which asks once
 * a frame (GameCore_GetStatusRequest), measures nothing. A page that opens makes it.
 *
 * The platform measures shortly before the page reads the next time (platform/status_report.h), and
 * hands it over. What the game knows itself is filled in here. The page reads for the first time in
 * the call that opens it, when nothing is measured yet, and once more in the next frame.
 */
#include "game/background_tasks.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/plugin_changes.h"
#include "mem/torirs_mem.h"
#include "perf/client_monitor.h"
#include "perf/frame_history.h"
#include "plugin/torirs_plugin_api.h"
#include "render/torirs_renderer_kind.h"
#include "task/workers/task_workers.h"

#include <assert.h>
#include <string.h>

enum
{
    READING_INTERVAL_MS = 500 /* v3's page: CS_ST_SAMPLE_MS */
};

struct ClientStatus
{
    int reader_count;     /* plugins with a page open that shows it */
    bool has_measurement; /* the platform has handed one over */
    bool is_read;         /* and that was read: another is wanted */
    uint64_t read_at_ms;  /* by get_time_ms */
    struct ToriRS_ClientMonitor measured;
    struct FrameHistory frames;
};

/* The clock that plugins have. */
static uint64_t
get_time_ms(struct GameCore const* core)
{
    return core->config.frame_locked ? core->step_count * 20u : core->timing.began_us / 1000u;
}

enum StatusRequest
GameCore_GetStatusRequest(struct GameCore const* core)
{
    struct ClientStatus const* const status = core->status;
    uint64_t two_frames_ms;

    if( !status )
        return STATUS_NOT_SHOWN;
    if( !status->has_measurement )
        return STATUS_DUE;
    two_frames_ms = 2u * (uint64_t)GameCore_FrameDurationUs(core) / 1000u;
    return status->is_read &&
                   get_time_ms(core) + two_frames_ms >= status->read_at_ms + READING_INTERVAL_MS
               ? STATUS_DUE
               : STATUS_SHOWN;
}

void
GameCore_SetClientStatus(
    struct GameCore* core,
    struct ToriRS_ClientMonitor const* measured,
    struct FrameHistory const* frames)
{
    struct ClientStatus* const status = core->status;

    assert(status);
    assert(measured);
    assert(frames);
    status->measured = *measured;
    status->frames = *frames;
    status->has_measurement = true;
    status->is_read = false;
}

#if TORIRS_CLIENT_MONITOR

static void
arm_client_monitor(
    void* user,
    bool on)
{
    struct GameCore* const core = user;

    if( on && !core->status )
    {
        core->status = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*core->status));
        assert(core->status);
    }
    assert(core->status);
    core->status->reader_count += on ? 1 : -1;
    if( core->status->reader_count > 0 )
        return;
    ToriMem_Free(ToriMem_Plugins(), core->status);
    core->status = NULL;
}

/* The page has just been opened. Its next reading is in the next frame, with a measurement, and
 * nothing of this one is drawn: so it says only that nothing is known yet. */
static void
fill_first_reading(
    struct GameCore const* core,
    struct ToriRS_ClientMonitor* out)
{
    int const renderer = core->features.renderer.kind;

    out->renderer = renderer >= 0 ? renderer : TORIRS_RENDERER_KIND_SOFTWARE;
    out->gpu_state = TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_NOT_YET;
    out->busy_state = TORIRS_MONITOR_NOT_YET;
    out->cpu_state = TORIRS_MONITOR_NOT_YET;
    out->heap_size_state = TORIRS_MONITOR_NOT_YET;
    out->process_state = TORIRS_MONITOR_NOT_YET;
    out->net_state = TORIRS_MONITOR_NOT_YET;
    out->audio_state = TORIRS_MONITOR_NOT_YET;
    out->worker_state = TORIRS_MONITOR_WORKER_STARTING;
    out->worker_jobs_state = TORIRS_MONITOR_NOT_YET;
    out->worker_busy_state = TORIRS_MONITOR_NOT_YET;
    out->worker_cpu_state = TORIRS_MONITOR_NOT_YET;
    out->worker_heap_state = TORIRS_MONITOR_NOT_YET;
    out->worker_store_state = TORIRS_MONITOR_NOT_YET;
}

/* What of it the game alone knows: how long a frame may be, and the sealed tasks, which it starts.
 * While no two frames were noted, the pictures a second are those that it keeps to.
 * "Decompress" is v3's word for the groups of the cache that were given away to be unpacked. */
static void
fill_game_facts(
    struct GameCore const* core,
    struct ToriRS_ClientMonitor* out)
{
    struct TaskWorkersStats const tasks = TaskWorkers_Stats(Background_Workers(core->background));

    out->budget_us = GameCore_FrameDurationUs(core);
    if( out->frames == 0 )
        out->fps = (int)(1000000u / out->budget_us);
    out->worker_tasks_state = TORIRS_MONITOR_KNOWN;
    out->worker_opens_thread = tasks.worker;
    out->worker_opens_inline = tasks.here;
    out->worker_restarts = tasks.run_again;
    out->worker_lost = out->worker_state == TORIRS_MONITOR_WORKER_LOST;
    out->worker_decode_state =
        tasks.unpacks_sent > 0 ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->worker_decode_sent = (uint32_t)tasks.unpacks_sent;
    out->worker_decode_answered = (uint32_t)tasks.unpacks_answered;
}

/* `out->struct_size` says how much of it the plugin knows: a player's own may be older. */
static void
read_client_monitor(
    void* user,
    struct ToriRS_ClientMonitor* out)
{
    struct GameCore* const core = user;
    struct ClientStatus* const status = core->status;
    uint32_t const size = out->struct_size;
    struct ToriRS_ClientMonitor now = { 0 };

    assert(status);
    if( status->has_measurement )
        now = status->measured;
    else
        fill_first_reading(core, &now);
    fill_game_facts(core, &now);
    status->is_read = true;
    status->read_at_ms = get_time_ms(core);
    memcpy(out, &now, size < sizeof(now) ? size : sizeof(now));
    out->struct_size = size;
}

static int
copy_frame_history(
    void* user,
    uint32_t* work_us,
    uint32_t* interval_us,
    int capacity)
{
    struct ClientStatus const* const status = ((struct GameCore*)user)->status;

    assert(status);
    return FrameHistory_Copy(&status->frames, work_us, interval_us, capacity);
}

void
PluginExec_Status(struct ToriRS_PluginEngine* t)
{
    t->client_monitor_arm = arm_client_monitor;
    t->client_monitor = read_client_monitor;
    t->client_frame_history = copy_frame_history;
}

#else

/* Without telemetry (TELEMETRY=0) v3's page has no such rows, and asks for none. */
void
PluginExec_Status(struct ToriRS_PluginEngine* t)
{
    (void)t;
}

#endif
