/*
 * THE FOUR QUEUES, made (App_Init) and freed (App_Shutdown).
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "engine/world_builder/rebuild_frame_stats.h"
#include "engine/world_builder/world_builder.h"
#include "platform/platform_io.h"
#include "platform/platform_window.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdlib.h>

/* The later-queue unit limit (TaskRunnerProf::unit_limit_us): the processor
 * time a task may take between two asks of "may the next unit start?", which
 * is how far it can carry a frame past its deadline. The load-queue compute
 * check's threshold, so neither queue may hide more than a fifth of a 20 ms
 * frame in one piece of work. */
#define APP_LATER_QUEUE_UNIT_LIMIT_US 4000u

uint64_t
app_runner_clock(void* ud)
{
    return app_slice_clock_us(ud);
}

/*
 * The load queue's "computes" threshold (TaskRunnerProf::compute_step_us),
 * per lane, ONE table. A step's cost is read on PlatformWindow_ThreadCpuUs:
 * the stepping thread's processor time where the lane has that clock, so a
 * strict run on a loaded machine no longer aborts on a step that waited for
 * a core (the wall-time check named NpcBodyLand at 10.36 ms and MountVisuals
 * at 5.85 ms beside parallel builds, both clean on a quiet machine). The
 * number is a share of the 20 ms logic frame a load-queue step may take before
 * it is CPU work on the IO queue -- a property of the frame, not of a
 * machine, so a slower lane that computes more per step is exactly what it
 * should name. TORIRS_QUEUE_CONTRACT_COMPUTE_MS overrides it, 0 turns it off.
 */
struct AppComputeLane
{
    char const* lane;
    uint32_t threshold_us;
    /* What the number rests on. */
    char const* evidence;
};

static struct AppComputeLane const k_app_compute_lanes[] = {
    { "macos", 4000u,
      "thread CPU time. lo-checks: cooks_assistant strict at 4 ms with all 16 cores spun by another "
      "process; the 96.bin replay windows at a 0.3 ms threshold named only AssetLoad:obj_model "
      "(0.56 ms) and Dat2LocLoad (0.91 ms) -- AppCS1Eval, 14.1 ms on the wall clock under load, "
      "never reached 0.3 ms of processor time" },
    { "linux", 4000u, "thread CPU time, the same clock as macos; not run (no toolchain here)" },
    { "android", 4000u,
      "thread CPU time, the same clock; never run on a device. A phone computes a step more slowly, "
      "which the check is there to name, not to excuse" },
    { "windows", 4000u,
      "QueryThreadCycleTime at the time-stamp counter's rate (wall time on XP, which lacks it); "
      "built only, never run" },
    { "web", 4000u,
      "wall time (one thread, performance.now(), 100 us steps). fv_web: 18 strict boots and 16 "
      "strict sessions on Soft3D, WebGL2 and WebGL1 at 4 ms, 0 compute lines once the music decode "
      "moved to the later queue (43a8f9ad9)" },
};

static struct AppComputeLane const*
app_compute_lane(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    return &k_app_compute_lanes[4];
#elif defined(TORIRS_PLATFORM_ANDROID) || defined(__ANDROID__)
    return &k_app_compute_lanes[2];
#elif defined(_WIN32)
    return &k_app_compute_lanes[3];
#elif defined(__APPLE__)
    return &k_app_compute_lanes[0];
#else
    return &k_app_compute_lanes[1];
#endif
}

static uint64_t
app_load_queue_compute_us(void)
{
    char const* env = getenv("TORIRS_QUEUE_CONTRACT_COMPUTE_MS");

    if( env && env[0] )
        return (uint64_t)(atof(env) * 1000.0);
    return app_compute_lane()->threshold_us;
}

void
app_later_queue_init(struct App* app)
{
    assert(app);
    assert(app->load_queue.px);
    app->later_queue.pass = ToriRS_Pass_New();
    ToriRS_Pass_ShareDoor(app->later_queue.pass, app->load_queue.pass->door);
    app->later_queue.queue = ToriRS_TaskQueue_New();
    /* One IO backend, as for the main queue. */
    app->later_queue.px = app->load_queue.px;
    app->later_queue.parallel = 1;
    /* Which queue is which: what each may return, and what ends its pump
     * (task_runner.h; the frame contract is in app/work/app_work.h). */
    app->main_queue.role = TASK_RUNNER_ROLE_MAIN;
    app->load_queue.role = TASK_RUNNER_ROLE_LOAD;
    app->later_queue.role = TASK_RUNNER_ROLE_LATER;
    /* The measurements (task_profiling.h): set in every build, read only
     * in a TASK_PROFILING one. */
    TaskProf_SetComputeStep(&app->load_queue, app_load_queue_compute_us());
    /* What a load-queue step costs is read on the stepping thread's processor
     * clock (the lane table above). */
    TaskProf_SetCostClock(&app->load_queue, PlatformWindow_ThreadCpuUs);
    /* And what a later-queue unit costs, on the same clock. */
    TaskProf_SetCostClock(&app->later_queue, PlatformWindow_ThreadCpuUs);
    TaskProf_SetUnitLimit(&app->later_queue, APP_LATER_QUEUE_UNIT_LIMIT_US);
    RebuildFrameStats_Reset(&app->rebuild_frames);
    /* TORIRS_REBUILD_TIMING: marks on every frame, so the frame a rebuild
     * opens in can say where all of it went (rebuild_marks_first). */
    if( WorldBuilder_TimingOn() )
        RebuildFrameStats_Arm(&app->rebuild_frames);
    TaskRunner_SetClock(&app->later_queue, app_runner_clock, app);
    app_slice_init(app);
    /* The main queue and the load queue read the same clock. */
    TaskRunner_SetClock(&app->load_queue, app_runner_clock, app);
    TaskRunner_SetClock(&app->main_queue, app_runner_clock, app);
    {
        /* Telemetry's task_profile source (alias TORIRS_TASK_SLOW_MS). */
        char const* slow = ToriTelemetry_AliasValue("TORIRS_TASK_SLOW_MS");
        uint64_t const slow_us = (slow && slow[0]) ? (uint64_t)atoi(slow) * 1000u : 0;

        TaskProf_SetSlowTask(&app->later_queue, slow_us);
        TaskProf_SetSlowTask(&app->load_queue, slow_us);
        TaskProf_SetSlowTask(&app->main_queue, slow_us);
    }
}

void
app_later_queue_free(struct App* app)
{
    assert(app);
    /* App_Shutdown cancelled the job before it freed the World and the
     * scene the job writes to. */
    assert(!app->world_job.pending);
    app_priced_report(app);
    app_world_local_load_free(app);
    ToriRS_TaskQueue_Free(app->later_queue.queue);
    ToriRS_Pass_Free(app->later_queue.pass);
    app->later_queue.queue = NULL;
    app->later_queue.pass = NULL;
}

void
app_work_init(struct App* app)
{
    assert(app);
    app->load_queue.pass = ToriRS_Pass_New();
    /* One runner: the four queues share one trigger state (App::trigger_state). */
    ToriRS_TriggerState_Init(&app->trigger_state);
    app->load_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->load_queue.queue, &app->trigger_state);
    app->load_queue.px = Platform_IO_New();
    assert(app->load_queue.px != NULL);
#if defined(TORIRS_PLATFORM_WEB)
    /* What the executor keeps of the cache is on this heap: the revision says how
     * much. */
    PlatformWeb_IO_SetResidentBudget(
        app->load_queue.px, (uint32_t)app->revconfig_profile.memory.archive_resident_mb << 20);
#endif
    /* TORIRS_IO_DEFER_FRAMES counts this client's frames. */
    Platform_IO_SetFrameSource(app->load_queue.px, &app->frame_clock.serial.run_once);
    /* The frame budget never holds a sequence's reads (app_io_may_hold). */
    Platform_IO_SetHoldFilter(app->load_queue.px, app_io_may_hold, app);
    /*
     * The asset pipeline runs its tasks in parallel.
     *
     * Nothing downstream of a cache read cares which of a region's models,
     * textures or sprites lands first -- they are independent reads with a
     * common consumer -- and making each wait for the last is what put a
     * network round trip between every group of the couple of thousand a
     * login streams. The game-action queue below stays strictly ordered,
     * because the server chose the order of the packets that fill it.
     *
     * TORIRS_SERIAL_ASSETS puts this queue back in single file. It is the A/B
     * the change was measured with, and the first thing to try if a load ever
     * looks order-dependent when it should not be.
     */
    app->load_queue.parallel = getenv("TORIRS_SERIAL_ASSETS") == NULL;

    /* Serial game-action pipeline: own queue + io slots, SHARED platform
     * pump (there is exactly one IO backend). */
    app->main_queue.pass = ToriRS_Pass_New();
    ToriRS_Pass_ShareDoor(app->main_queue.pass, app->load_queue.pass->door);
    app->main_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->main_queue.queue, &app->trigger_state);
    app->main_queue.px = app->load_queue.px;
    /* Only the main queue's head runs, so what a task on it awaits runs
     * beside it on the load queue (Task_Spawn). The load and the
     * later queue keep their children. */
    ToriRS_TaskQueue_SetChildren(app->main_queue.queue, app->load_queue.queue);

    /* The later queue: given time, never drained. */
    app_later_queue_init(app);
    ToriRS_TaskQueue_SetTriggers(app->later_queue.queue, &app->trigger_state);

    app_landing_queue_init(app);
}

void
app_work_free(struct App* app)
{
    assert(app);
    /* While the queue of a task that one waits for is still there. */
    app_landing_queue_free(app);
    app_later_queue_free(app);
    ToriRS_TaskQueue_Free(app->main_queue.queue);
    ToriRS_Pass_Free(app->main_queue.pass);
    ToriRS_TaskQueue_Free(app->load_queue.queue);
    ToriRS_Pass_Free(app->load_queue.pass);
}
