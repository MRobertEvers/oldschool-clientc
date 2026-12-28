/*
 * The background world rebuild: a server REBUILD whose gather runs on the
 * background queue while the old scene stays on screen.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 *
 * THE SHAPE. The new scene is gathered and built beside the one on screen,
 * and NOTHING is held meanwhile:
 *
 *   1. The REBUILD packet task does its cheap bookkeeping and calls
 *      App_WorldJobStart instead of awaiting the load. It ends; no packet task
 *      is left parked for the job's duration. A REBUILD that arrives while
 *      a job is pending cancels it and starts again (task_gameproto_exec.c).
 *   2. The gather (TaskWorker_WorldRebuild_Gather) and the staging build run on
 *      background_runner, in whatever time they are given (App_RunBackground).
 *   3. The packet pump goes on popping. Until the swap, every packet that
 *      addresses the scene is placed onto the OLD scene through the
 *      translating scene frame (app/app_scene_frame.c, game/rs_scene_frame.h):
 *      the server's tiles are the new scene's, the drawn ones the old
 *      scene's. What the old scene cannot take waits for the swap: a mover
 *      is parked by its absolute tile (rs_entity_apply.c), a zone packet held
 *      by its absolute tile, a projectile or map graphic spawned late
 *      (zone_exec_or_hold, app_gameproto_exec.c).
 *   4. When the build has ended, the pump commits before its next pop: the
 *      swap, then the entity shift (parked movers placed) and
 *      App_WorldLoadFinish in the blocking flow's order (MAP_BUILD_COMPLETE
 *      included); held zone packets apply after it in arrival order.
 *
 * The blocking flow (task_gameproto_exec.c awaiting Task_WorldLoad) stays for
 * a first load, the map editor, content tests and an explicit
 * `world_rebuild=blocking`; see App_WorldRebuildModeInit.
 *
 * What the job records, its phases and its slice counts are
 * engine/world_builder/world_rebuild_job.h; the frame window around a
 * rebuild is engine/world_builder/rebuild_frame_stats.h.
 */

#include "engine/world_builder/scenery_element.h"
#include "app/app_frame_phases.h"
#include "app/app_internal.h"
#include "telemetry/telemetry.h"
#include "engine/world_builder/rebuild_frame_stats.h"
#include "engine/world_builder/world_rebuild_job.h"
#include "features/features.h"
#include "game/content_test.h"
#include "mem/torirs_mem.h"
#include "platform/platform_web_telemetry.h"
#include "platform/platform_io.h"
#include "platform/platform_worker_io.h"
#include "task_trigger.h"
#include "engine/world_builder/world_asset_source.h"
#include "core/trspk_bake.h"
#include "engine/dat2/dat2_tasks.h"
#include "taskworker/taskworker_world_rebuild.h"
#include "toridraw_element_id.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "painters/painters.h"
#include "world/world_wire.h"
#include "xtea_config.h"

#if defined(TORIRS_PLATFORM_WEB)
#include <unistd.h>
#endif

extern uint64_t
PlatformWindow_TicksUs(void);
extern uint64_t
PlatformWindow_ThreadCpuUs(void);

/* The background unit limit (TaskRunnerProf::unit_limit_us): the processor
 * time a task may take between two asks of "may the next unit start?", which
 * is how far it can carry a frame past its deadline. The parallel compute
 * check's threshold, so neither queue may hide more than a fifth of a 20 ms
 * frame in one piece of work. */
#define APP_BACKGROUND_UNIT_LIMIT_US 4000u

static void
app_slice_report(struct App const* app);
static void
app_world_retired_free(void);

/* Models freed a unit: one of 512 (~0.07 ms when it was measured) was 1.3 ms
 * on WebGL2 (2026-12-14, models with lent faces). */
#define APP_GRAVEYARD_MODELS 64

/* The frame's packet pump committed a world job: the sliced work leaves the
 * graveyard (and the retired scene) to the next frames, whose own work is
 * the ordinary frame's. */
static int g_app_commit_this_frame;

/*
 * NO DEADLINE (the owner, 2026-12-14: "There should be no 'deadline'; it
 * should just finish when it finishes"). In real time a background rebuild
 * is never finished, baked, uploaded or swapped early because of a clock: it
 * goes on in the frames' slices however long that takes, and swaps once the
 * renderer holds its window whole and up. A job deadline finished a late job
 * inside one frame (the 300-900 ms frames of a rebuild at 6x CPU throttle),
 * and a 3 s swap deadline swapped a stage unprepared onto the replace path
 * (the loading box); both are gone.
 *
 * What still ends a wait is a matter of correctness, not time
 * (app_world_job_swap_now): the window full or the local player walked off
 * the drawn scene (the old scene cannot show what comes; the pump waits until
 * the swap), a newer REBUILD superseding the job (App_WorldJobSupersede), and
 * the rebuild rig's framed window. A worker lost mid-job restarts it inline (app_world_job_advance);
 * a zone the GPU refuses is baked again by the renderer.
 *
 * DETERMINISTIC MODE (App_FrameLocked) has no deadline either (the owner,
 * 2026-12-14: "Keep it deterministic but I don't think you need to have a
 * deadline"). What makes the frame its job finishes on the same every run is
 * not a clock but how the job is run there: inline (no worker thread is
 * admitted frame locked, App_WorkerThreadAllowed), given one floor pass a
 * frame and no slack (main_pacing.c), and that pass never ends for time
 * (APP_BACKGROUND_DEADLINE_NEVER, below): every ready task runs to its end
 * or to a real wait, the parallel queue's table loads pumped between rounds
 * (app_deferred_floor_pass). A desktop store read is answered inside the pass
 * that asks it (task_runner.h), so the job is built in the floor pass of the
 * frame whose packets started it, and the swap's wait counts frames
 * (trspk_bake's frame-locked budget). A counted deadline (it was 30 frames)
 * found every such job long built, and promoted nothing. Only a read the
 * platform answers later (a JS5 or on-demand miss, the browser) can move that
 * frame, and no deadline ever fixed one: a promotion does not wait on reads.
 */

/* The scene side a root rebuild builds (the packet task passes the same). */
/* The REBUILD's scene: the revision's [memory] working_map. */
static int
app_world_job_scene_size(struct App const* app)
{
    assert(app);
    assert(app->revconfig_profile.memory.working_map > 0);
    return app->revconfig_profile.memory.working_map;
}

static uint64_t
app_runner_clock(void* ud)
{
    (void)ud;
    return PlatformWindow_TicksUs();
}

/*
 * DETERMINISTIC MODE: a run whose frames are not the wall clock's
 * (App_FrameLocked: `--unlocked`, every TORIRS_MAX_FRAMES run -- the
 * conformance gate, quest runs, rerun.sh -- and a party host). Such a run
 * must come out the same however busy the machine is, so nothing below may
 * decide by the wall clock how far the background queue gets in a frame
 * (logs/taskq/determinism/NOTES.md: a 2 ms floor slice that a 2.0 ms
 * Dat2SoundRender sometimes overran moved embed_lumbridge's whole session by
 * a frame).
 *
 * Its slice is one that never ends: every ready task runs to its end or to a
 * real wait (a read, a park) in the frame it is pumped, exactly as an
 * unlimited RunUntil(0) runs it. A deadline that never passes rather than 0, so
 * the pass is still a sliced one: the unit meter (TaskProf_UnitCheck) and the
 * walk's read batching (TASK_RUNNER_SLICE_READS_MAX) behave as in a timed
 * pass, and only "is the slice over?" always answers no. It terminates for
 * the reason RunUntil(0) does: no background task polls a frame. (The wait
 * for the renderer to have a staged scene prepared is not a task's: it is the
 * swap's, asked by App_WorldJobPoll, app_world_job_swap_now.) A normal run
 * never takes it.
 */
#define APP_BACKGROUND_DEADLINE_NEVER UINT64_MAX

/* The deadline a background pass of `slice_us` gets from now: the slice on
 * the queue's clock, or none in deterministic mode. */
uint64_t
app_background_deadline(
    struct App* app,
    uint64_t slice_us)
{
    assert(app);
    if( App_FrameLocked(app) )
        return APP_BACKGROUND_DEADLINE_NEVER;
    return TaskRunner_Now(&app->background_runner) + slice_us;
}

/* The held world picture's clock (app_viewport.c): in deterministic mode the
 * frames App_RunOnce has run, 20 ms each, so its box and its limit fall on
 * the same frame every run; the background queue's clock otherwise. */
uint64_t
App_WorldHoldClockUs(struct App* app)
{
    assert(app);
    if( App_FrameLocked(app) )
        return FrameClockSerial_RunOnce(&app->frame_clock.serial) * (uint64_t)APP_LOGIC_TICK_MS * 1000u;
    return TaskRunner_Now(&app->background_runner);
}

/* --- who is stepping now (the frame contract's second run-time check) -----
 *
 * The background queue is given time by its own pump and by nothing else:
 * never from inside the script settle, the logic ticks (the packet pump
 * among them), the parallel queue's pump, or a task of another queue. Those
 * sites say so here while they run (App_QueueSiteEnter/Leave), and the
 * background pass checks on entry. The one owner exception is explicit: the
 * world job finishing its own job (App_WorldJobPoll), which the packet pump
 * asks for when a frame-locked job's window is full or the rig's framed
 * window wants it built at once.
 */
static char const* g_app_queue_site;

char const*
App_QueueSiteEnter(char const* site)
{
    char const* previous = g_app_queue_site;

    assert(site);
    g_app_queue_site = site;
    return previous;
}

void
App_QueueSiteLeave(char const* previous)
{
    g_app_queue_site = previous;
}

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: what one background job was given while it
 * was pending, reported when it commits -- the check that a rebuild in
 * progress still lets frames through (frames, committed), and
 * that the job is given time both before the picture and after it.
 * Process-wide like the trace; a client has one world job at a time.
 */
static struct
{
    int frames;
    int committed;
    int floor_slices;
    int slack_slices;
    int in_floor;
} g_job_tally;

char const*
App_QueueSiteNow(void)
{
    return g_app_queue_site;
}

static void
app_background_entry_check(
    struct App* app,
    int owner)
{
    assert(app);
    TaskRunner_CheckBackgroundEntry(
        &app->packet_runner, &app->frame_runner, &app->background_runner, g_app_queue_site, owner);
}

/*
 * The parallel queue's "computes" threshold (TaskRunnerProf::compute_step_us),
 * per lane, ONE table. A step's cost is read on PlatformWindow_ThreadCpuUs:
 * the stepping thread's processor time where the lane has that clock, so a
 * strict run on a loaded machine no longer aborts on a step that waited for
 * a core (the wall-time check named NpcBodyLand at 10.36 ms and MountVisuals
 * at 5.85 ms beside parallel builds, both clean on a quiet machine). The
 * number is a share of the 20 ms logic frame a parallel step may take before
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
      "moved to the background queue (43a8f9ad9)" },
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
app_parallel_compute_us(void)
{
    char const* env = getenv("TORIRS_QUEUE_CONTRACT_COMPUTE_MS");

    if( env && env[0] )
        return (uint64_t)(atof(env) * 1000.0);
    return app_compute_lane()->threshold_us;
}

void
app_background_runner_init(struct App* app)
{
    assert(app);
    assert(app->frame_runner.px);
    app->background_runner.io = ToriRS_IOBatch_New();
    app->background_runner.queue = ToriRS_TaskQueue_New();
    /* One IO backend, as for the packet queue. */
    app->background_runner.px = app->frame_runner.px;
    app->background_runner.parallel = 1;
    /* Which queue is which: what each may return, and what ends its pump
     * (task_runner.h; the frame contract is in app.h). */
    app->packet_runner.role = TASK_RUNNER_ROLE_MAIN;
    app->frame_runner.role = TASK_RUNNER_ROLE_PARALLEL;
    app->background_runner.role = TASK_RUNNER_ROLE_BACKGROUND;
    /* The measurements (task_profiling.h): set in every build, read only
     * in a TASK_PROFILING one. */
    TaskProf_SetComputeStep(&app->frame_runner, app_parallel_compute_us());
    /* What a parallel step costs is read on the stepping thread's processor
     * clock (the lane table above). */
    TaskProf_SetCostClock(&app->frame_runner, PlatformWindow_ThreadCpuUs);
    /* And what a background unit costs, on the same clock. */
    TaskProf_SetCostClock(&app->background_runner, PlatformWindow_ThreadCpuUs);
    TaskProf_SetUnitLimit(&app->background_runner, APP_BACKGROUND_UNIT_LIMIT_US);
    WorldRebuildJob_Reset(&app->world_job);
    RebuildFrameStats_Reset(&app->rebuild_frames);
    /* TORIRS_REBUILD_TIMING: marks on every frame, so the frame a rebuild
     * opens in can say where all of it went (rebuild_marks_first). */
    if( WorldBuilder_TimingOn() )
        RebuildFrameStats_Arm(&app->rebuild_frames);
    TaskRunner_SetClock(&app->background_runner, app_runner_clock, NULL);
    app_slice_init(app);
    /* The packet queue and the frame queue read the same clock. */
    TaskRunner_SetClock(&app->frame_runner, app_runner_clock, NULL);
    TaskRunner_SetClock(&app->packet_runner, app_runner_clock, NULL);
    {
        /* Telemetry's task_profile source (alias TORIRS_TASK_SLOW_MS). */
        char const* slow = ToriTelemetry_AliasValue("TORIRS_TASK_SLOW_MS");
        uint64_t const slow_us = (slow && slow[0]) ? (uint64_t)atoi(slow) * 1000u : 0;

        TaskProf_SetSlowTask(&app->background_runner, slow_us);
        TaskProf_SetSlowTask(&app->frame_runner, slow_us);
        TaskProf_SetSlowTask(&app->packet_runner, slow_us);
    }
    App_WorldRebuildModeInit(app);
}

void
app_background_runner_free(struct App* app)
{
    assert(app);
    /* App_Shutdown cancelled the job before it freed the World and the
     * scene the job writes to. */
    assert(!WorldRebuildJob_Pending(&app->world_job));
    app_world_retired_free();
    app_world_local_load_free(app);
    ToriRS_TaskQueue_Free(app->background_runner.queue);
    ToriRS_IOBatch_Free(app->background_runner.io);
    app->background_runner.queue = NULL;
    app->background_runner.io = NULL;
}


void
App_WorldRebuildModeInit(struct App* app)
{
    char const* mode = torirs_env_world_rebuild();
    int model;
    int background;

    assert(app);
    /*
     * What the world says: its era table (background), or its manifest's
     * `[features:boot] world_rebuild` on top of that (app.c). This runs once
     * when the queues are made and again when the features are bound; before
     * that there is no world to rebuild, and it reads blocking.
     * TORIRS_WORLD_REBUILD overrides the world's statement for one launch.
     */
    model = ToriRS_Features_Resolved(&app->features) ? app->features.world_rebuild_model
                                                     : TORIRS_WORLD_REBUILD_BLOCKING;
    if( mode && mode[0] )
    {
        int const from_env = ToriRS_Features_WorldRebuildModelByName(mode);

        if( from_env < 0 )
            TORIRS_LOG("world rebuild: TORIRS_WORLD_REBUILD=%s is not blocking|background; ignored\n", mode);
        else
            model = from_env;
    }
    background = model == TORIRS_WORLD_REBUILD_BACKGROUND;
    /*
     * A content test keys every step on the tick a state is reached and waits
     * for it with frames. A job's window measured in wall time moves its
     * swap by a different number of frames on every run, which is exactly
     * what such a run must not vary; it blocks whatever the world or the
     * launch says.
     */
    if( background && ContentTest_Enabled() && !ContentTest_BackgroundRebuild() )
        background = 0;
    WorldRebuildJob_Configure(&app->world_job, background);
    if( WorldRebuildJob_Background(&app->world_job) )
        TORIRS_LOG("world rebuild: background\n");
}

int
App_WorldJobWanted(struct App const* app)
{
    assert(app);
    /*
     * The editor's scenes are its own (app_world_load_begin), and a scene it
     * shows must be the one it just asked for.
     *
     * A first load (login, a reconnect onto nothing) has no scene to keep on
     * screen; it takes the blocking path as it always has.
     *
     * Nothing else refuses it: nothing is held behind a job, so what the
     * REBUILD's server tick holds, or a clientscript waiting for the tick's
     * fence, goes on as it would in the blocking flow -- the packets behind
     * the REBUILD are executed onto the old scene through the translating
     * frame (app/app_scene_frame.c) and the fence closes the tick in its turn.
     */
    /* A live reload's new maps or configs table is still on its way over
     * the link: the blocking flow's load waits for it (Task_WorldLoad, its
     * first step); the job's gather does not, and would read the rebuilt
     * groups against the old table. */
    if( app->provider && ToriRS_Trigger_Primed(CacheProvider_MapsReprime(app->provider)) )
        return 0;
    return WorldRebuildJob_Wanted(
        &app->world_job,
        App_MapEditorOpen(app),
        WorldLoadState_Active(&app->world_load) && app->world && app->world->load_complete);
}

int
App_WorldJobPending(struct App const* app)
{
    assert(app);
    return WorldRebuildJob_Pending(&app->world_job);
}

int
App_WorldSettled(struct App const* app)
{
    struct SettleGateInput in;

    assert(app);
    app_settle_gate_input(app, &in);
    return SettleGate_WorldSettled(&in);
}

/*
 * The staging scene's pool pair: the last view id the scene can mint pools
 * for, which no world view can be (WORLDVIEW_MAX is far below it). Its static
 * pool is the scene's deferred pool while the build runs.
 */
#define APP_WORLD_STAGE_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)
_Static_assert(APP_WORLD_STAGE_VIEW >= WORLDVIEW_MAX, "the staging pools belong to no view");

/*
 * Free element slots the staging build must have before each of its units.
 *
 * Two scenes are resident while it runs, in one TORIDRAW_SCENE_MAX_ELEMENTS
 * id space. A unit allocates at most one terrain level of the scene (the mesh
 * stage, (size-2)^2) or one slice of a square's locs (768 locs, two elements
 * at most each); the rest covers the entities the live scene spawns between
 * two units. A build that would run out does not: it stops, and the commit
 * builds in place as a scene too dense for two would have to
 * (WorldRebuildJob::stage_crowded).
 */

/* TORIRS_WORLD_JOB_STAGE_HEADROOM=<slots> overrides it: the headless way to
 * make a scene "too dense for two" and run the in-place fallback. */
static int
app_world_stage_headroom(struct App const* app)
{
    static long overridden = -2;
    int const side = app_world_job_scene_size(app);

    if( overridden == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_STAGE_HEADROOM");
        overridden = value && value[0] ? strtol(value, NULL, 0) : -1;
    }
    return overridden >= 0 ? (int)overridden : side * side + 4096;
}

/*
 * The element slots two scenes may take together: the scene's whole id space
 * (TORIDRAW_SCENE_MAX_ELEMENTS, 131,072), in every memory mode. Until
 * 2026-12-14 low memory mode kept a bound of 65,536 here as a proxy for "the
 * second scene's models are what a 2 GB tablet cannot spare"; it refused 4 of
 * 5 walk rebuilds on a phone with 300 MB of its heap free (73,501 > 65,536).
 * Memory is now asked as memory (app_world_stage_decide); this gate protects
 * only the id space.
 */
static int
app_world_stage_element_limit(void)
{
    return TORIDRAW_SCENE_MAX_ELEMENTS;
}

/*
 * LOW MEMORY MODE (TORIRS_LOW_MEMORY=1): the player's explicit choice -- the
 * web page's device check or Account page, or the Android app's setting
 * (LowMemorySetting.java sets it, 1 or 0, before the native start) -- or, when
 * nobody chose, the web page's safety net after a session here died of
 * memory. Being a phone never sets it. What it changes on this side: the
 * heap margin below (larger), and the renderers' GPU cap (one scene and 16
 * pages instead of two scenes: trspk_bake_gpu_cap_bytes), which bounds the
 * stage's prebake. It does not change the element bound or whether a stage
 * may be prebaked at all.
 */
static int
app_world_low_memory(void)
{
    static int on = -1;
    if( on < 0 )
    {
        char const* value = torirs_env_low_memory();
        on = value && value[0] == '1';
    }
    return on;
}

static char const*
app_world_low_memory_why(void)
{
    char const* why = getenv("TORIRS_LOW_MEMORY_WHY");
    return why && why[0] ? why : (app_world_low_memory() ? "set" : "unset");
}

/*
 * The heap's fixed budget: the page's reservation on the web
 * (TORIRS_HEAP_RESERVE_MB), where growing past it copies the whole heap on
 * Safari and a tablet's tab is killed inside the peak; 0 elsewhere, where the
 * heap is not a fixed reservation (native: the OS's; Android: the device's
 * memory, held by app_world_stage_device_cap instead).
 */
static uint64_t
app_world_stage_heap_reservation(void)
{
    static long long reserve = -1;
    if( reserve < 0 )
    {
        char const* value = torirs_env_heap_reserve_mb();
        reserve = value && value[0] ? strtoll(value, NULL, 0) : 0;
    }
    return (uint64_t)reserve << 20;
}

/*
 * What the heap gate keeps free of the budget beside the tracked heap and the
 * second scene: what the memory tree does not track -- the allocator's
 * headers and holes, the page's and libraries' bare mallocs. 64 MB
 * (TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES), 128 MB in low memory mode: the player
 * said this device has little to spare.
 */
static uint64_t
app_world_stage_heap_margin(void)
{
    return app_world_low_memory() ? 2u * TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES : TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES;
}

/*
 * THE DEVICE'S RULE (Android): the world bytes two scenes may hold together
 * on a device that says how much memory it has and has no fixed heap -- an
 * eighth of it, a 2 GB device's when it reports nothing
 * (trspk_bake_device_world_cap_bytes; logs/taskq/rebuild_bake_review3,
 * finding 1). Heap and GPU are one RAM there, so this is Android's absolute
 * protection, asked in the GPU world's bytes (the drawn window's, and the
 * stage's upper bound). Whatever the player's low-memory setting says: that
 * setting chooses the lane's GPU cap, which bounds the prebake, and the
 * margin; the device's rule is the device's. 0 elsewhere: no device rule.
 */
static uint64_t
app_world_stage_device_cap(void)
{
#if defined(TORIRS_PLATFORM_ANDROID)
    static uint64_t cap;
    if( cap == 0u )
    {
        uint64_t const device = PlatformAndroid_DeviceMemoryBytes();
        cap = trspk_bake_device_world_cap_bytes(device);
        TORIRS_LOG(
            "world_job: the device reports %llu MB; two scenes may hold %llu MB of world\n",
            (unsigned long long)(device >> 20),
            (unsigned long long)(cap >> 20));
    }
    return cap;
#else
    return 0u;
#endif
}

/*
 * A staged scene's CPU bytes an element (WorldRebuildStageCost), before the
 * session has staged one. Measured 2026-12-14 on the web (WebGL2 os241tfa,
 * the Varrock recording 20261213-222318, threaded stages of ~29,700
 * elements): 1,773 bytes an element (~50 MB a scene, tracked heap with both
 * scenes resident less at the job's start). The seed is that and a sixth
 * more; a guess too low could stage one scene the heap cannot hold before
 * the first measurement, which the margin covers.
 */
#define APP_WORLD_STAGE_SEED_BYTES_PER_ELEMENT 2048u

static struct WorldRebuildStageCost s_stage_cost;

/* The tracked heap in use: the memory tree's process total (every platform;
 * one walk of the group registry, no allocator walk). */
static uint64_t
app_world_heap_tracked(void)
{
    intptr_t const live = ToriMem_LiveTotal();
    return live > 0 ? (uint64_t)live : 0u;
}

/* The allocator's break on the web (sbrk(0): what malloc has claimed of the
 * heap, holes and untracked blocks included); 0 elsewhere. */
static uint64_t
app_world_heap_break(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    return (uint64_t)(uintptr_t)sbrk(0);
#else
    return 0u;
#endif
}

/* What the GPU side of a decision says: not a gate (the renderer bounds the
 * prebake by its cap), reported. */
struct AppWorldStageGpu
{
    uint64_t in_use;   /* the drawn window's filled bytes */
    uint64_t need_max; /* the stage's upper bound: every zone new */
    uint64_t cap;      /* the lane's; 0 none */
    char const* cap_from;
    char const* prebake; /* whole | part | unknown */
};

/*
 * THE STAGE DECISION (WorldRebuildJob_StageDecide has the rule and what each
 * gate protects), on `estimate` static-pool elements for the new scene:
 *
 *   elements  live + estimate + headroom (side^2 + 4096) <= 131,072
 *   heap      in use (tracked, or the web allocator's break when higher)
 *             + estimate x bytes an element (measured from
 *             this session's staged rebuilds; the seed before)
 *             <= the page's reservation - 64 MB (128 MB in low memory)
 *   device    Android: GPU world filled + estimate x a record's filled bytes
 *             <= device memory / 8
 *
 * The GPU's cap is reported (`gpu`), never refused on: the renderer prebakes
 * the stage's NEW zones (kept zones cost nothing) while the zones' buffers
 * stay within the cap, and bakes the rest after the present
 * (trspk_bake.h THE STAGE). Before the stage has keyed its zones nothing says
 * which will be kept; `need_max` assumes none is.
 */
static enum WorldRebuildStageGate
app_world_stage_ask(
    struct App* app,
    int estimate,
    struct WorldRebuildStageAsk* ask,
    struct AppWorldStageGpu* gpu,
    uint32_t* out_per_element,
    int* out_measured)
{
    uint64_t const record_bytes = ToriDraw_SceneStageRecordBytes(app->scene);
    uint32_t per_element;

    assert(ask);
    assert(gpu);
    memset(ask, 0, sizeof(*ask));
    memset(gpu, 0, sizeof(*gpu));
    per_element = WorldRebuildJob_StageCostPerElement(&s_stage_cost, APP_WORLD_STAGE_SEED_BYTES_PER_ELEMENT, out_measured);
    *out_per_element = per_element;
    ask->config_off = app->revconfig_profile.memory.world_stage_mb == 0;
    ask->elements_live = ToriDraw_SceneElementLiveCount(app->scene);
    ask->elements_estimate = estimate;
    ask->elements_headroom = app_world_stage_headroom(app);
    ask->elements_limit = app_world_stage_element_limit();
    /* In use: the tracked heap, or on the web the allocator's break when it
     * is higher -- everything malloc has claimed, what the tree does not track
     * and the holes included (break less tracked measured 23-57 MB on the
     * Varrock replay): the stage's blocks may land in the holes, so the break
     * overstates, which is the safe side. */
    {
        uint64_t const tracked = app_world_heap_tracked();
        uint64_t const brk = app_world_heap_break();

        ask->heap_in_use = brk > tracked ? brk : tracked;
    }
    ask->heap_budget = app_world_stage_heap_reservation();
    ask->heap_margin = app_world_stage_heap_margin();
    ask->heap_need = (uint64_t)(estimate > 0 ? estimate : 0) * per_element;
    ToriDraw_SceneStageGpu(app->scene, &gpu->in_use, &gpu->cap);
    gpu->need_max = (uint64_t)(estimate > 0 ? estimate : 0) * record_bytes;
    gpu->cap_from = gpu->cap == 0u                       ? "none"
                    : getenv("TORIRS_GPU_WORLD_CAP_MB") ? "env"
                    : app_world_low_memory()            ? "lane_low_memory"
                                                        : "lane_two_scenes";
    gpu->prebake = record_bytes == 0u                       ? "unknown"
                   : gpu->cap == 0u                         ? "whole"
                   : gpu->in_use + gpu->need_max <= gpu->cap ? "whole"
                                                             : "part";
    ask->device_cap = app_world_stage_device_cap();
    if( ask->device_cap > 0u )
    {
        ask->device_in_use = gpu->in_use;
        ask->device_need = gpu->need_max;
    }
    return WorldRebuildJob_StageDecide(ask);
}

/* What a decision says: one world_job_stage event, and a log line when it
 * refuses. Records the gate on the job. */
struct AppWorldStageVerdict
{
    enum WorldRebuildStageGate gate;
    struct WorldRebuildStageAsk ask;
    struct AppWorldStageGpu gpu;
    uint32_t per_element;
    int measured;
};

static void
app_world_stage_verdict(
    struct App* app,
    int estimate,
    struct AppWorldStageVerdict* v)
{
    v->gate = app_world_stage_ask(app, estimate, &v->ask, &v->gpu, &v->per_element, &v->measured);
    app->world_job.stage_gate = (int)v->gate;
}

static void
app_world_stage_say(
    struct App* app,
    struct AppWorldStageVerdict const* v,
    char const* at,
    int threaded)
{
    struct WorldRebuildJob const* job = &app->world_job;
    struct WorldRebuildStageAsk const* ask = &v->ask;

    TORI_TELEM_EVENT(WEB_EVENTS,
        "world_job_stage",
        "{\"zone\":\"%d,%d\",\"at\":\"%s\",\"outcome\":\"%s\",\"gate\":\"%s\",\"threaded\":%d,\"thread_why\":\"%s\","
        "\"low_memory\":%d,\"low_memory_why\":\"%.48s\",\"el_live\":%d,\"el_estimate\":%d,\"el_headroom\":%d,"
        "\"el_limit\":%d,\"heap_mb\":%.1f,\"heap_budget_mb\":%llu,\"heap_margin_mb\":%llu,\"heap_need_mb\":%.1f,"
        "\"heap_b_per_el\":%u,\"heap_per_el\":\"%s\",\"heap_tracked_mb\":%.1f,\"heap_brk_mb\":%.1f,\"gpu_mb\":%.1f,"
        "\"gpu_need_max_mb\":%.1f,"
        "\"gpu_cap_mb\":%.1f,\"gpu_cap\":\"%s\",\"prebake\":\"%s\",\"device_cap_mb\":%llu}",
        job->zone_x, job->zone_z, at, v->gate == WORLD_REBUILD_STAGE_FITS ? "staged" : "in_place",
        WorldRebuildJob_StageGateName(v->gate), threaded, job->thread_why ? job->thread_why : "",
        app_world_low_memory(), app_world_low_memory_why(),
        ask->elements_live, ask->elements_estimate, ask->elements_headroom, ask->elements_limit,
        (double)ask->heap_in_use / 1048576.0, (unsigned long long)(ask->heap_budget >> 20),
        (unsigned long long)(ask->heap_margin >> 20), (double)ask->heap_need / 1048576.0, v->per_element,
        v->measured ? "measured" : "seed", (double)app_world_heap_tracked() / 1048576.0,
        (double)app_world_heap_break() / 1048576.0,
        (double)v->gpu.in_use / 1048576.0, (double)v->gpu.need_max / 1048576.0, (double)v->gpu.cap / 1048576.0,
        v->gpu.cap_from, v->gpu.prebake, (unsigned long long)(ask->device_cap >> 20));
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING,
            "world_job: zone %d,%d stage at %s: %s (%s) elements=%d+%d+%d/%d heap=%.1f+%.1f/%llu-%lluMB "
            "gpu=%.1f+%.1f/%.1fMB prebake=%s\n",
            job->zone_x, job->zone_z, at, v->gate == WORLD_REBUILD_STAGE_FITS ? "staged" : "in_place",
            WorldRebuildJob_StageGateName(v->gate), ask->elements_live, ask->elements_estimate,
            ask->elements_headroom, ask->elements_limit, (double)ask->heap_in_use / 1048576.0,
            (double)ask->heap_need / 1048576.0, (unsigned long long)(ask->heap_budget >> 20),
            (unsigned long long)(ask->heap_margin >> 20), (double)v->gpu.in_use / 1048576.0,
            (double)v->gpu.need_max / 1048576.0, (double)v->gpu.cap / 1048576.0, v->gpu.prebake);
    if( v->gate == WORLD_REBUILD_STAGE_FITS )
        return;
    TORIRS_LOG(
        "world_job: zone %d,%d built in place (%s, at %s): elements %d live + ~%d + %d headroom of %d; "
        "heap %llu MB tracked + ~%llu MB of %llu - %llu MB; device %llu + %llu of %llu MB\n",
        job->zone_x, job->zone_z, WorldRebuildJob_StageGateName(v->gate), at, ask->elements_live,
        ask->elements_estimate, ask->elements_headroom, ask->elements_limit,
        (unsigned long long)(ask->heap_in_use >> 20), (unsigned long long)(ask->heap_need >> 20),
        (unsigned long long)(ask->heap_budget >> 20), (unsigned long long)(ask->heap_margin >> 20),
        (unsigned long long)(ask->device_in_use >> 20), (unsigned long long)(ask->device_need >> 20),
        (unsigned long long)(ask->device_cap >> 20));
}

/* Ask and say: 1, staged. */
static int
app_world_stage_decide(
    struct App* app,
    int estimate,
    char const* at,
    int threaded)
{
    struct AppWorldStageVerdict v;

    app_world_stage_verdict(app, estimate, &v);
    app_world_stage_say(app, &v, at, threaded);
    return v.gate == WORLD_REBUILD_STAGE_FITS;
}

/*
 * The scenes this session has built, by zone: how many records each was
 * (the static pool after its commit). A revisit's size is known before
 * anything is gathered -- GATHERED cannot say it (the elements a build makes
 * are 0.7 to 2.8 times the loc placements GATHERED counts, measured on twelve
 * scenes), BUILT can only after the conversation has gathered and built.
 */
#define APP_WORLD_SIZES_KEPT 16

static struct
{
    int zone_x;
    int zone_z;
    int records;
} s_world_sizes[APP_WORLD_SIZES_KEPT];
static int s_world_sizes_next;

static int
app_world_size_known(
    int zone_x,
    int zone_z)
{
    for( int i = 0; i < APP_WORLD_SIZES_KEPT; i++ )
        if( s_world_sizes[i].records > 0 && s_world_sizes[i].zone_x == zone_x && s_world_sizes[i].zone_z == zone_z )
            return s_world_sizes[i].records;
    return 0;
}

static void
app_world_size_note(
    int zone_x,
    int zone_z,
    int records)
{
    for( int i = 0; i < APP_WORLD_SIZES_KEPT; i++ )
        if( s_world_sizes[i].records > 0 && s_world_sizes[i].zone_x == zone_x && s_world_sizes[i].zone_z == zone_z )
        {
            s_world_sizes[i].records = records;
            return;
        }
    s_world_sizes[s_world_sizes_next].zone_x = zone_x;
    s_world_sizes[s_world_sizes_next].zone_z = zone_z;
    s_world_sizes[s_world_sizes_next].records = records;
    s_world_sizes_next = (s_world_sizes_next + 1) % APP_WORLD_SIZES_KEPT;
}

/* The new scene's size, as a decision guesses it: the larger of the scene it
 * replaces and, for a zone built before this session, that build's size
 * (GATHERED cannot say it; BUILT can, app_world_rebuild_stage_fits). */
static int
app_world_stage_estimate(struct App* app)
{
    struct WorldRebuildJob const* job = &app->world_job;
    int const replaced = ToriDraw_ScenePoolCount(app->scene, TORIDRAW_SCENE_POOL_STATIC);
    int const known = job->have_zones || job->zone_x < 0 ? 0 : app_world_size_known(job->zone_x, job->zone_z);

    return known > replaced ? known : replaced;
}

/* The commit will build in place. */
static void
app_world_job_mark_crowded(struct App* app)
{
    WorldRebuildJob_MarkCrowded(&app->world_job);
}

/* Mid-build: the id space has no room left for a unit (the elements gate,
 * asked again between units). Said as the job's gate when it has none. */
static int
app_world_stage_crowded(struct App* app)
{
    int crowded;

    assert(app);
    crowded = app_world_stage_element_limit() - ToriDraw_SceneElementLiveCount(app->scene) <
              app_world_stage_headroom(app);
    if( crowded && app->world_job.stage_gate == WORLD_REBUILD_STAGE_FITS )
        app->world_job.stage_gate = WORLD_REBUILD_STAGE_GATE_ELEMENTS;
    return crowded;
}

/*
 * Every varp that moved between the REBUILD and the commit -- the server's
 * or a client-side write -- re-resolves what it
 * drives in the scene just swapped in, through the live remorph path: the
 * same thing a change landing after a build in place does. The remorph it
 * ran on the OLD scene when the varp moved was dropped with that scene (a
 * loc change is keyed to the load_seq it was queued against). Returns how
 * many moved; `out_replaced` how many placements they queued a re-place for.
 */
static int
app_world_job_varps_reresolve(
    struct App* app,
    int* out_replaced)
{
    struct VarPManager const* staged = &app->world_job.stage_varps;
    int moved = 0;

    assert(app->world_job.stage_varps_taken);
    assert(out_replaced);
    /* The staged copy shares the live map (WorldRebuildJob_TakeVarps), so a
     * slot names one id in both. */
    assert(staged->varp_count == app->varps.varp_count);
    *out_replaced = 0;
    for( int slot = 0; slot < app->varps.varp_count; slot++ )
    {
        int const id = VarPManager_IdAtSlot(&app->varps, slot);

        if( id < 0 || VarPManager_GetVarp(staged, id) == VarPManager_GetVarp(&app->varps, id) )
            continue;
        moved++;
        *out_replaced += app_varp_refresh_root_loc_transforms(app, id);
    }
    return moved;
}

/*
 * TORIRS_WORLD_JOB_VARP_POKE=<varp>|auto: the forced case for the above. Once
 * the staging scene has been read (its scenery placed), write <varp>
 * client-side (value + 1), as a clientscript would, so the commit has a varp
 * to re-resolve. `auto` takes the varp behind the first multiloc the staging
 * scene placed. Once per process. Diagnostics.
 */
static void
app_world_job_varp_poke(struct App* app)
{
    static int poked;
    char const* value = getenv("TORIRS_WORLD_JOB_VARP_POKE");
    struct WorldRebuildJob* job = &app->world_job;
    int varp = -1;
    /* What is added to the varp: a varbit's lowest bit, so the write moves
     * the varbit the multiloc reads. */
    int step = 1;

    if( poked || !value || !value[0] || !job->stage_world || !job->stage_builder )
        return;
    /* The inline build: at the first slice boundary past its scenery (live
     * v3's rule); the threaded one: once its scene has been read. */
    if( job->stage_task ? job->stage_builder->build.stage <= WORLD_BUILD_STAGE_SCENERY
                        : !job->stage_world->load_complete )
        return;
    if( strcmp(value, "auto") != 0 )
        varp = (int)strtol(value, NULL, 0);
    else
    {
        struct World_EntityPool const* pool = &job->stage_world->entities.scenery;
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL && varp < 0;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Scenery const* sc = World_EntityPoolGet((struct World_EntityPool*)pool, i);
            struct ToriRS_Location* loc = CacheProvider_LocationGet(app->provider, sc->loc_id);
            if( !loc || loc->transform_count <= 0 )
                continue;
            if( loc->transform_varp >= 0 )
                varp = loc->transform_varp;
            else if( loc->transform_varbit >= 0 && loc->transform_varbit < app->varps.varbit_count )
            {
                varp = VarPManager_VarbitBaseVar(&app->varps, loc->transform_varbit);
                step = 1 << app->varps.varbit_types[loc->transform_varbit].startbit;
            }
            if( varp >= 0 )
                TORIRS_REPORT(
                    "world_job: VARP_POKE auto: loc %d at %d,%d,l%d (varbit %d varp %d)\n",
                    sc->loc_id,
                    sc->grid_position.x,
                    sc->grid_position.z,
                    sc->grid_position.level,
                    loc->transform_varbit,
                    loc->transform_varp);
        }
        if( varp < 0 )
            return;
    }
    poked = 1;
    TORIRS_REPORT(
        "world_job: TORIRS_WORLD_JOB_VARP_POKE varp %d %d -> %d mid-build\n",
        varp,
        VarPManager_GetVarp(&app->varps, varp),
        VarPManager_GetVarp(&app->varps, varp) ^ step);
    VarPManager_SetVarpOptimistic(&app->varps, varp, VarPManager_GetVarp(&app->varps, varp) ^ step);
}

/* --- the world rebuild pair's client: TaskWorker_Threaded_WorldRebuild --------------------
 *
 * The background world job is a conversation with TaskWorker_WorldRebuild
 * (taskworker/taskworker_world_rebuild.h): this task, the job's root on the
 * deferred queue, says what to build; the worker half gathers from the
 * persisted store, builds the scene in a World and a scene of its own, and
 * hands it back in serialized parts, which this task reads into the staging
 * World and the staging pool of the live scene -- the state a staging build
 * left there before -- and then sends the renderer its staged zones. Nothing
 * else crosses: every exchange is one of the pair's TaskWorker_WorldRebuild_*
 * client functions and an await, on a worker thread or (inline) on this one.
 *
 * Beside the conversation it makes the scene's records resident the way the
 * gather always has (CreateTask_WorldGather, a child): the game thread needs
 * them after the swap (loc changes, menus, the late sequence binds), the
 * facts the build asks about (textures, sequences) are this thread's, and a
 * record the store does not have yet is fetched by it, after which the
 * worker is asked again.
 */

/* The scene's stage step: adds sent per unit (whole zones), between slice
 * checks. A unit measured ~0.05 ms (each add is an event; its bake is the
 * renderer's). */
#define APP_WORLD_STAGE_ADDS_PER_UNIT 512

/* GATHERs in a row that found nothing new after a load, a few frames apart,
 * before the client decides the store cannot get the record (a lane's record
 * that is not in the cache): the rebuild is then built in place on this
 * thread from the provider, as a scene too large to stage is. */
#define APP_WORLD_REBUILD_GATHER_ROUNDS_MAX 24

/* Background world jobs started this process (the diagnostics below name a
 * job by it). */
static long g_world_job_serial;

/* TORIRS_REBUILD_TIMING: when the job's tasks were first seen done and the
 * stage first seen prepared (the swap's wait), on the job's clock; 0: not yet. */
static uint64_t g_job_done_seen_us;
static uint64_t g_job_prepared_seen_us;
/* TaskWorker_Threaded_BlocksMade at the job's start: the timeline says how many blocks
 * (messages, replies, parts) the rebuild made -- 0 through the inline
 * implementation. */
static uint64_t g_job_blocks_at_start;

#define APP_WR_MARKS_MAX 48

struct TaskWorker_Threaded_WorldRebuild
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    long serial;
    struct TaskWorker_Client worker;
    /* The worker room the job reserved for this client's open (bytes; 0 once
     * opened or given back). */
    size_t reserved;
    int pending;
    /* A cold store's missing models, fetched into the store for the worker
     * and dropped (CreateTask_Dat2GroupTouch): this thread never decodes
     * them. */
    int fetch_join;
    int fetches;
    int rounds;
    int stale_rounds;
    int wait_passes;
    int last_missing;
    int32_t* textures;
    int texture_count;
    int32_t* seqs;
    int seq_count;
    struct TaskWorker_WorldRebuildBuilt built;
    int part;
    int elements_left;
    struct ToriDraw_WireIn in;
    /* The part being read, taken from its reply (the next one is asked for
     * first). */
    void* held;
    int held_size;
    /* The scene half's parts, gathered until the last one is in. */
    uint8_t* scene_bytes;
    size_t scene_size;
    size_t scene_capacity;
    int* remap;
    int remap_limit;
    /* Measured (TORIRS_REBUILD_TIMING's world_rebuild_pair line). */
    uint64_t t_open_us;
    uint64_t t_gathered_us;
    uint64_t t_built_us;
    uint64_t t_read_us;
    uint64_t read_busy_us;
    uint64_t wait_us;
    uint64_t wait_from_us;
    /* The scene half's read, timed across its yields. */
    uint64_t step_from_us;
    int64_t part_bytes;
    /* What reading the parts allocated on this thread: blocks made in the
     * scene's and toridraw's groups from the first part to the last read
     * (anything else this thread made there meanwhile included). */
    intptr_t mem_allocs_at;
    intptr_t mem_allocs;
    /* Squares' loc keys persisted for the worker (Platform_IO_MapKeyPersist). */
    int keys_persisted;
    int impl;
    /* TORIRS_REBUILD_TIMING's world_rebuild_timeline line: what happened when,
     * from the REBUILD's job start (the job's clock). */
    int mark_count;
    char const* mark_name[APP_WR_MARKS_MAX];
    int mark_arg[APP_WR_MARKS_MAX];
    uint64_t mark_us[APP_WR_MARKS_MAX];
    int timeline_said;
    /* The persisted store's write serial this task waits to see committed
     * before it asks the worker (the browser), the waits for it, and the
     * logic cycle the current wait is for. */
    uint32_t store_serial;
    int store_waits;
    int store_waits_total;
    uint32_t store_due;
};

/* A shared-store key without its world's tag (World_ArenaKey sets bits 40 and
 * up): the parts carry the worker's world's. */
#define APP_WR_STORE_KEY_MASK ((((int64_t)1) << 40) - 1)

/* A scene half sent in several parts is read from one buffer: a page of this
 * class when it fits (Civitas' is 7.6 MB), else a block its size. */
#define APP_WR_SCENE_PAGE_BYTES ((size_t)8 * 1024 * 1024 + (size_t)64 * 1024)

static void
app_world_rebuild_scene_bytes_free(struct TaskWorker_Threaded_WorldRebuild* self)
{
    if( !self->scene_bytes )
        return;
    if( self->scene_capacity <= APP_WR_SCENE_PAGE_BYTES )
        ToriMem_PageFree(ToriMem_Scene(), self->scene_bytes);
    else
        ToriMem_Free(ToriMem_Scene(), self->scene_bytes);
    self->scene_bytes = NULL;
    self->scene_capacity = 0;
}

/* The blocks the scene's and toridraw's groups have made, so far. */
static intptr_t
app_wr_mem_allocs(void)
{
    return __atomic_load_n(&ToriMem_Scene()->total_allocs, __ATOMIC_RELAXED) +
           __atomic_load_n(&ToriMem_LibToriDraw()->total_allocs, __ATOMIC_RELAXED);
}

static uint64_t
app_wr_now_us(void)
{
    return PlatformWindow_TicksUs();
}

/* The scene half's size: what its read is asked for by. */
static uint32_t
app_wr_scene_kb(struct TaskWorker_Threaded_WorldRebuild const* self)
{
    size_t const bytes = self->scene_size > 0 ? self->scene_size : (size_t)self->held_size;
    return (uint32_t)(bytes >> 10) + 1u;
}

/* One point of the timeline (TORIRS_REBUILD_TIMING only), on the job's clock. */
static void
app_wr_mark(
    struct TaskWorker_Threaded_WorldRebuild* self,
    char const* name,
    int arg)
{
    if( !WorldBuilder_TimingOn() || self->mark_count >= APP_WR_MARKS_MAX )
        return;
    self->mark_name[self->mark_count] = name;
    self->mark_arg[self->mark_count] = arg;
    self->mark_us[self->mark_count] = TaskRunner_Now(&self->app->background_runner);
    self->mark_count++;
}

/* The client's timeline, once: each point as name@ms-since-the-job-began
 * (with its count in brackets where it has one). */
static void
app_wr_timeline(struct TaskWorker_Threaded_WorldRebuild* self)
{
    struct WorldRebuildJob const* job = &self->app->world_job;
    char line[2048];
    int at = 0;

    if( !WorldBuilder_TimingOn() || self->timeline_said )
        return;
    self->timeline_said = 1;
    for( int i = 0; i < self->mark_count && at < (int)sizeof(line) - 64; i++ )
    {
        double const ms = (double)(int64_t)(self->mark_us[i] - job->t_begin_us) / 1000.0;

        if( self->mark_arg[i] >= 0 )
            at += snprintf(line + at, sizeof(line) - (size_t)at, " %s@%.1f(%d)", self->mark_name[i], ms, self->mark_arg[i]);
        else
            at += snprintf(line + at, sizeof(line) - (size_t)at, " %s@%.1f", self->mark_name[i], ms);
    }
    TORI_TELEM_LINE(REBUILD_TIMING, "world_rebuild_timeline: zone=%d,%d%s\n", job->zone_x, job->zone_z, line);
}

/* The start bytes: the window, the squares' keys, the REBUILD's varps. */
/* The window the REBUILD names, as both implementations' shared gather and
 * build take it (taskworker_world_rebuild_work.c). Borrows the job's arrays. */
static struct TaskWorker_WorldRebuildWindow
app_world_rebuild_window(
    struct App const* app,
    struct WorldRebuildJob const* job)
{
    struct TaskWorker_WorldRebuildWindow window;

    memset(&window, 0, sizeof(window));
    window.kind = job->have_zones ? WORLD_BUILD_INSTANCE : job->zone_x >= 0 ? WORLD_BUILD_CENTERZONE : WORLD_BUILD_CHUNKLIST;
    window.zone_x = job->zone_x;
    window.zone_z = job->zone_z;
    window.scene_size = app_world_job_scene_size(app);
    window.chunks = job->chunks;
    window.chunk_count = job->chunk_count;
    window.zones = job->have_zones ? job->zones : NULL;
    return window;
}

static void*
app_world_rebuild_start(struct App* app)
{
    struct WorldRebuildJob const* job = &app->world_job;
    struct VarPManager const* varps = &job->stage_varps;
    struct TaskWorker_WorldRebuildStart* st;
    struct TaskWorker_WorldRebuildVarbit* varbits;
    int32_t* values;
    int const size = (int)sizeof(*st) + varps->varp_count * (int)sizeof(int32_t) +
                     varps->varbit_count * (int)sizeof(struct TaskWorker_WorldRebuildVarbit) +
                     varps->varp_high_count * (int)sizeof(int32_t);

    assert(job->stage_varps_taken);
    assert(job->chunk_count <= TASKWORKER_WORLD_REBUILD_MAX_CHUNKS);
    st = TaskWorker_Threaded_BlockNew(size);
    st->profile = TaskWorker_WireProfile_Of(CacheProvider_Profile(app->provider));
    st->kind = job->have_zones ? WORLD_BUILD_INSTANCE : job->zone_x >= 0 ? WORLD_BUILD_CENTERZONE : WORLD_BUILD_CHUNKLIST;
    st->zone_x = job->zone_x;
    st->zone_z = job->zone_z;
    st->scene_size = app_world_job_scene_size(app);
    st->chunk_count = job->chunk_count;
    memcpy(st->chunks, job->chunks, (size_t)job->chunk_count * 2 * sizeof(int32_t));
    if( job->have_zones )
        memcpy(st->zones, job->zones, sizeof(st->zones));
    st->varp_count = varps->varp_count;
    st->varp_direct_count = varps->varp_direct_count;
    st->varp_high_count = varps->varp_high_count;
    st->varbit_count = varps->varbit_count;
    _Static_assert(sizeof(st->readbit) == sizeof(varps->readbit), "the readbit masks travel whole");
    memcpy(st->readbit, varps->readbit, sizeof(st->readbit));
    st->timing = WorldBuilder_TimingOn();
    st->lowmem = app->lowmem;
    st->lowmem_level = app_cinema_level(app);
    st->loc_occluders_off = app->features.loc_occluders_off;
    st->ground_decor_blocks_inactive = app->features.ground_decor_blocks_inactive;
    values = (int32_t*)(st + 1);
    for( int i = 0; i < varps->varp_count; i++ )
        values[i] = varps->var[i];
    varbits = (struct TaskWorker_WorldRebuildVarbit*)(values + varps->varp_count);
    for( int i = 0; i < varps->varbit_count; i++ )
    {
        varbits[i].basevar = varps->varbit_types[i].basevar;
        varbits[i].startbit = varps->varbit_types[i].startbit;
        varbits[i].endbit = varps->varbit_types[i].endbit;
    }
    if( varps->varp_high_count > 0 )
        memcpy(varbits + varps->varbit_count, varps->varp_high_ids,
               (size_t)varps->varp_high_count * sizeof(int32_t));
    return st;
}

/* Logic cycles the client waits at most for the persisted store to commit
 * what this thread loaded, before it asks the worker anyway (a store that
 * refuses writes never catches up; the GATHER's own rounds then decide). */
#define APP_WORLD_REBUILD_STORE_WAITS_MAX 25

/* What this thread has queued for the persisted store so far: the worker,
 * which reads it through a connection of its own, sees a record only once
 * the page's write queue has committed it (the browser; natively the store
 * is the files the game thread wrote, and nothing waits). The batch window
 * is cut short: the worker is waiting for it. */
static void
app_world_rebuild_store_mark(struct TaskWorker_Threaded_WorldRebuild* self)
{
    self->store_serial = ToriPlatform_StoreWriteMark();
    if( !ToriPlatform_StoreWritesLanded(self->store_serial) )
        ToriPlatform_StoreFlushWrites();
}

/* The store has not committed through the serial marked (natively it always
 * has: ToriPlatform_StoreWritesLanded). */
static int
app_world_rebuild_store_behind(struct TaskWorker_Threaded_WorldRebuild const* self)
{
    return !ToriPlatform_StoreWritesLanded(self->store_serial);
}

/* A missing record, asked of the asset table (deduped there). */
static void
app_world_rebuild_ask(
    struct TaskWorker_Threaded_WorldRebuild* self,
    int kind,
    int id)
{
    struct Assets* assets = self->app->provider->assets;
    struct AssetKey key;

    if( kind == TASKWORKER_WORLD_REBUILD_MISSING_REF_TABLE )
        key = AssetKey_Make(ASSET_KIND_REF_TABLE, id, 0);
    else if( kind == TASKWORKER_WORLD_REBUILD_MISSING_MAP_TERRAIN )
        key = AssetKey_Make(ASSET_KIND_MAP_TERRAIN, id, 0);
    else if( kind == TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY )
    {
        key = AssetKey_Make(ASSET_KIND_MAP_SCENERY, id, 0);
        /* An encrypted square's scenery is missing for the worker too when
         * its loc key is not in the persisted store: the platform persists
         * the key it holds (the REBUILD put it), and the next GATHER waits for
         * the store's writes to land like any record's (0: it knows none --
         * an unencrypted cache, or a key the REBUILD did not carry). */
        if( Platform_IO_MapKeyPersist(self->app->frame_runner.px, id >> 16, id & 0xFFFF) )
            self->keys_persisted++;
    }
    else if( kind == TASKWORKER_WORLD_REBUILD_MISSING_UNDERLAY )
        key = AssetKey_Make(ASSET_KIND_CONFIG, id, ASSET_CONFIG_UNDERLAY);
    else if( kind == TASKWORKER_WORLD_REBUILD_MISSING_FLOTYPE )
        key = AssetKey_Make(ASSET_KIND_CONFIG, id, ASSET_CONFIG_FLOTYPE);
    else if( kind == TASKWORKER_WORLD_REBUILD_MISSING_LOC )
        key = AssetKey_Make(ASSET_KIND_CONFIG, id, ASSET_CONFIG_LOC);
    else
    {
        /* A model this thread does not need: only the worker's build reads
         * it (a placed loc's model travels in the parts; a loc that changes
         * after the swap loads its own, rs_loc_tasks.c). Fetched into the
         * store the worker reads and dropped -- read, not decoded. */
        assert(kind == TASKWORKER_WORLD_REBUILD_MISSING_MODEL);
        self->fetches += Task_SpawnOn(
            &self->task,
            self->app->provider->asset_queue,
            CreateTask_Dat2GroupTouch(self->app->provider, RSCACHE_DAT2_TABLE_MODELS, id),
            &self->fetch_join);
        return;
    }
    (void)Assets_Await(assets, key, &self->pending);
}

/* BUILD's facts: the textures and loc sequences the worker named, as this
 * thread's provider and scene hold them after the gather. */
static void*
app_world_rebuild_facts(struct TaskWorker_Threaded_WorldRebuild* self)
{
    struct App* app = self->app;
    struct TaskWorker_WorldRebuildFacts* head;
    struct TaskWorker_WorldRebuildTexture* textures;
    struct TaskWorker_WorldRebuildSeq* seqs;

    head = TaskWorker_Threaded_BlockNew(
        (int)sizeof(*head) + self->texture_count * (int)sizeof(*textures) + self->seq_count * (int)sizeof(*seqs));
    head->texture_count = self->texture_count;
    head->seq_count = self->seq_count;
    textures = (struct TaskWorker_WorldRebuildTexture*)(head + 1);
    seqs = (struct TaskWorker_WorldRebuildSeq*)(textures + self->texture_count);
    for( int i = 0; i < self->texture_count; i++ )
    {
        struct ToriRS_Texture const* tex = CacheProvider_TextureGet(app->provider, self->textures[i]);

        textures[i].id = self->textures[i];
        textures[i].present = tex != NULL;
        textures[i].is_sd = CacheProvider_TextureIsSd(app->provider, self->textures[i]);
        textures[i].average_hsl = tex ? tex->average_hsl : 0;
    }
    for( int i = 0; i < self->seq_count; i++ )
    {
        struct ToriDraw_Animation const* anim = ToriDraw_SceneAnimationGet(app->scene, self->seqs[i]);

        seqs[i].id = self->seqs[i];
        /* What the build's bind takes (scenery_load_animation). */
        seqs[i].present =
            anim && anim->frame_count > 0 && ((anim->frames && anim->base) || anim->skeletal);
        seqs[i].frame_count = anim ? anim->frame_count : 0;
        seqs[i].skeletal = anim && anim->skeletal ? 1 : 0;
    }
    return head;
}

static int
app_world_rebuild_remap(
    void* userdata,
    int element_id)
{
    struct TaskWorker_Threaded_WorldRebuild* self = userdata;

    /* World records and the painter name elements as ElementIds (a kind in
     * the top bits, toridraw_element_id.h); the kind stays, the index maps.
     * -1: no element the parts listed (a stale reference the reader checks). */
    int const index = (int)((uint32_t)element_id & TORIDRAW_ELEMENT_INDEX_MASK);
    uint32_t const kind_bits = (uint32_t)element_id & ~TORIDRAW_ELEMENT_INDEX_MASK;

    if( element_id < 0 || index >= self->remap_limit || self->remap[index] < 0 )
        return -1;
    return (int)(kind_bits | (uint32_t)self->remap[index]);
}

/*
 * World_WireSceneGet leaves the reader's half to the reader: the records still
 * name the writer's scene elements, and an area sound's ids are this client's
 * config's (borrowed: the config outlives the scene, World_AddAreaSound).
 */
static void
app_world_rebuild_scene_read_fixup(
    struct TaskWorker_Threaded_WorldRebuild* self,
    struct World* world)
{
    for( int i = 0; i < world->area_sound_count; i++ )
    {
        struct World_AreaSound* sound = &world->area_sounds[i];
        struct ToriRS_Location const* loc;

        if( sound->sound_id_count <= 0 )
            continue;
        loc = CacheProvider_LocationGet(self->app->provider, sound->loc_id);
        /* The config this scene's loc was built from, as the reader's scene
         * holds it: the same record. */
        assert(loc);
        assert(loc->ambient_sound_ids);
        assert(loc->ambient_sound_id_count == sound->sound_id_count);
        sound->sound_ids = loc->ambient_sound_ids;
    }
    /* The records name this scene's elements, each scenery in its element's
     * slot. */
    SceneryElement_WireRemap(world, self->remap, self->remap_limit);
}

/* One element of an element part into the staging pool: the model (its own,
 * or the scene's shared one, or its own half borrowing the scene's faces), the
 * placement, and its sequence bound to this scene's record. */
static void
app_world_rebuild_read_element(
    struct TaskWorker_Threaded_WorldRebuild* self,
    struct ToriDraw_WireIn* in)
{
    struct App* app = self->app;
    struct ToriDraw_Scene* scene = app->scene;
    struct ToriDraw_SceneElement rec;
    struct ToriDraw_SceneElement* el;
    struct ToriDraw_ModelHandle hnd = { 0 };
    int has_animation;
    int kind;
    int id;

    ToriDraw_WireGet(in, &rec, sizeof(rec));
    has_animation = ToriDraw_WireGetI32(in);
    kind = ToriDraw_WireGetI32(in);
    /*
     * The model is the staging world's: read into its arena (World_ArenaBegin
     * at the stage's open), the store entries with it, all freed with that
     * world -- as the staging build's own scenery_load_model makes them. The
     * scene's stores are fetched first: they outlive every world and are never
     * made in one's arena. Their keys are this world's (World_ArenaKey): a
     * world shares only what it built, never the live world's entry, which
     * dies with the live world. The parts' keys carry the worker's world's tag;
     * it is replaced by this one's.
     */
    {
        struct ToriDraw_SharedModelStore* const shared_models = ToriDraw_SceneSharedModels(scene);
        struct ToriDraw_SharedFacesStore* const shared_faces = ToriDraw_SceneSharedFaces(scene);
        struct World const* const world = self->app->world_job.stage_world;
        struct ToriMem_Scope world_scope;

        assert(world);
        assert(world->arena);
        world_scope = ToriMem_ScopeEnter(world->arena);
        if( kind == 1 /* OWNED */ )
            hnd = ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(in));
        else if( kind == 2 || kind == 3 /* SHARED, SHARED_FIRST */ )
        {
            int64_t const key = World_ArenaKey(world, ToriDraw_WireGetI64(in) & APP_WR_STORE_KEY_MASK);

            /* SHARED_FIRST carries the model: the first in its PART (each part
             * names its keys again, so a later part may carry one an earlier
             * part published in this world -- then this world's entry is held
             * and the copy freed). Every SHARED holds this world's entry. */
            if( kind == 3 )
            {
                struct ToriDraw_Model* model = ToriDraw_WireModelGet(in);

                hnd = ToriDraw_SharedModelStoreAcquire(shared_models, key);
                if( hnd.kind == TORIDRAWMK_NONE )
                    hnd = ToriDraw_SharedModelStorePublish(shared_models, key, ToriDraw_ModelHandleOwned(model));
                else
                    ToriDraw_ModelFree(model);
            }
            else
                hnd = ToriDraw_SharedModelStoreAcquire(shared_models, key);
            assert(hnd.kind == TORIDRAWMK_MODEL_SHARED);
        }
        else if( kind == 4 || kind == 5 /* LENT, LENT_FIRST */ )
        {
            int64_t const key = World_ArenaKey(world, ToriDraw_WireGetI64(in) & APP_WR_STORE_KEY_MASK);

            if( kind == 5 )
                ToriDraw_WireSharedFacesGet(in, shared_faces, key);
            hnd = ToriDraw_SharedFacesStoreLend(shared_faces, key, ToriDraw_WireModelGetPrivate(in));
        }
        else
            assert(kind == 0);
        /* What the scene keeps past the world -- the element -- is made
         * outside it. */
        ToriMem_ScopeLeave(world_scope);
    }

    id = ToriDraw_SceneElementAddPool(scene, self->app->world_job.stage_builder->static_pool);
    assert(rec.scene_id >= 0);
    assert(rec.scene_id < self->remap_limit);
    self->remap[rec.scene_id] = id;
    if( hnd.kind != TORIDRAWMK_NONE )
    {
        ToriDraw_SceneElementSetModel(scene, id, hnd);
        /* The wants table is this thread's: the worker built with it off. */
        ToriDraw_ModelNoteTextureWants(ToriDraw_ModelRead(hnd));
    }
    ToriDraw_SceneElementSetPosition(
        scene, id, rec.world_position.x, rec.world_position.y, rec.world_position.z, rec.world_position.yaw);
    el = ToriDraw_SceneElementGet(scene, id);
    assert(el);
    el->world_position = rec.world_position;
    el->pick_aabb = rec.pick_aabb;
    el->anim_loop = rec.anim_loop;
    el->anim_external = rec.anim_external;
    el->anim2_seq_id = rec.anim2_seq_id;
    el->anim2_frame = rec.anim2_frame;
    if( has_animation )
    {
        struct ToriDraw_Animation* anim = ToriDraw_SceneAnimationGet(scene, rec.anim_seq_id);

        /* The record the BUILD's facts said was here. Gone since, it is bound
         * when it lands (WorldBuilder_BindLocSequence), as a late sequence is. */
        if( anim )
        {
            ToriDraw_SceneElementSetAnimation(scene, id, anim, true);
            el->animation = anim;
            el->is_skeletal = anim->skeletal != NULL;
            el->skeletal_animation = anim->skeletal;
            el->skeletal_play_frames = rec.skeletal_play_frames;
        }
    }
    el->anim_seq_id = rec.anim_seq_id;
    el->anim_frame = rec.anim_frame;
    el->anim_cycle = rec.anim_cycle;
}

/* The staging World and builder, as a staging build had them: a World of the
 * job's own, a builder on it in the staging view's pools (never stepped: the
 * worker built), the scene deferring that pool, the provider held. */
static void
app_world_rebuild_stage_open(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    WorldRebuildJob_ClientStaging(job);
    job->stage_world = World_New();
    /* The staging world's arena: the parts' models are read into it, as a
     * staging build's maps stage begins it (world_builder_alloc_build_maps);
     * this builder is never stepped. */
    World_ArenaBegin(job->stage_world);
    job->stage_builder = WorldBuilder_New(job->stage_world, app->provider, app->scene, &job->stage_varps);
    App_WorldBuildPrepare(app, job->stage_builder);
    WorldBuilder_SetSceneView(job->stage_builder, APP_WORLD_STAGE_VIEW);
    ToriDraw_SceneSetDeferredPool(app->scene, job->stage_builder->static_pool);
    CacheProvider_TrimHold(app->provider);
    job->trim_held = 1;
    /* The window the worker's build reset its World to (asserted against the
     * scene part when it is read). */
    if( job->zone_x >= 0 || job->have_zones )
        World_ResetScene(job->stage_world, job->zone_x, job->zone_z, app_world_job_scene_size(app));
    else
        World_ResetSceneChunkList(job->stage_world, job->chunks, job->chunk_count);
    WorldPaint_Reset(job->stage_builder->paint);
}

/* Whether the staging scene may be held beside the live one, asked again
 * once BUILT says how large it really is (the threaded implementation): the
 * decision of the job's start (app_world_stage_decide) on the larger of its
 * guess and the real size -- never a stage the inline build would refuse, and
 * no reading of parts for one that will not fit (the reading would stop part
 * way, app_world_stage_crowded). 0: built in place. */
static int
app_world_rebuild_stage_fits(
    struct App* app,
    int built_elements)
{
    int const guess = app_world_stage_estimate(app);

    return app_world_stage_decide(app, built_elements > guess ? built_elements : guess, "built", 1);
}

/* The worker is answering: time the client spends parked counts as waiting. */
static void
app_world_rebuild_wait_begin(struct TaskWorker_Threaded_WorldRebuild* self)
{
    self->wait_from_us = app_wr_now_us();
}

static void
app_world_rebuild_wait_end(struct TaskWorker_Threaded_WorldRebuild* self)
{
    self->wait_us += app_wr_now_us() - self->wait_from_us;
}

static void
app_world_rebuild_report(
    struct TaskWorker_Threaded_WorldRebuild* self,
    char const* how)
{
    struct WorldRebuildJob const* job = &self->app->world_job;
    uint64_t const now = app_wr_now_us();

    if( !WorldBuilder_TimingOn() )
        return;
    TORI_TELEM_LINE(REBUILD_TIMING,
        "world_rebuild_pair: zone=%d,%d %s placement=%s restarts=%d rounds=%d gathered=%.1fms built=%.1fms "
        "read=%.1fms total=%.1fms worker_build=%.1fms parts=%d part_bytes=%lld read_busy=%.2fms waited=%.1fms "
        "elements=%d store_waits=%d keys_persisted=%d read_blocks=%lld\n",
        job->zone_x,
        job->zone_z,
        how,
        self->impl == TASKWORKER_IMPL_THREADED ? "thread" : "inline",
        self->worker.restarts,
        self->rounds,
        self->t_gathered_us ? (double)(self->t_gathered_us - self->t_open_us) / 1000.0 : -1.0,
        self->t_built_us ? (double)(self->t_built_us - self->t_open_us) / 1000.0 : -1.0,
        self->t_read_us ? (double)(self->t_read_us - self->t_open_us) / 1000.0 : -1.0,
        (double)(now - self->t_open_us) / 1000.0,
        self->built.build_ms,
        self->built.part_count,
        (long long)self->part_bytes,
        (double)self->read_busy_us / 1000.0,
        (double)self->wait_us / 1000.0,
        self->built.element_count,
        self->store_waits_total,
        self->keys_persisted,
        (long long)self->mem_allocs);
}

/*
 * TORIRS_WORLD_JOB_KILL_WORKER=<n>: kill the worker thread the n-th background
 * job's conversation is on, as a crash would, right after its BUILT reply --
 * the worker holding the built scene, every part still to ask for. The client
 * finds it lost at its next step and starts again inline, replaying GATHER and
 * BUILD into a fresh half (TASKWORKER_STATEFUL). Once. Diagnostics.
 */
static void
app_world_rebuild_kill_requested(struct TaskWorker_Threaded_WorldRebuild* self)
{
    static long kill_at = -2;

    if( kill_at == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_KILL_WORKER");
        kill_at = value && value[0] ? strtol(value, NULL, 0) : -1;
    }
    if( kill_at != self->serial || self->worker.impl != TASKWORKER_IMPL_THREADED ||
        !TaskWorker_ServiceHasWorker(self->app->workers) )
        return;
    kill_at = -1;
    TORIRS_REPORT(
        "world_job: TORIRS_WORLD_JOB_KILL_WORKER killing the worker after BUILT (job %ld, %d parts out there)\n",
        self->serial,
        self->built.part_count);
    TaskWorker_ServiceKillWorker(self->app->workers);
}

/* The conversation lost its thread (its worker died, the run locked, or the
 * window needs the work here: app_world_job_off_thread). It is not continued
 * on this thread: the client ends, and the job starts the rebuild again
 * through the inline implementation (app_world_job_advance). */
static void
app_world_rebuild_abandon(
    struct TaskWorker_Threaded_WorldRebuild* self,
    char const* why)
{
    struct WorldRebuildJob* job = &self->app->world_job;

    job->thread_abandoned = 1;
    /* The summary's word for why this rebuild did not end threaded. */
    job->thread_why = why;
    app_wr_mark(self, "abandoned", -1);
    TORIRS_LOG("world_job: zone %d,%d: the conversation %s; the rebuild starts again inline\n",
        job->zone_x, job->zone_z, why);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, "world_job: zone %d,%d: the conversation %s; the rebuild starts again inline\n",
            job->zone_x, job->zone_z, why);
}

/* The client's awaits: TASKWORKER_CLIENT_AWAIT, timed. A conversation that
 * lost its thread is abandoned here (the client exits). */
#define APP_WORLD_REBUILD_AWAIT(self, io)                                                          \
    do                                                                                             \
    {                                                                                              \
        app_world_rebuild_wait_begin(self);                                                        \
        TASKWORKER_CLIENT_AWAIT(&(self)->task, &(self)->pt, (io), &(self)->worker);               \
        app_world_rebuild_wait_end(self);                                                          \
        (self)->impl = (self)->worker.impl;                                              \
        if( TaskWorker_ClientThreadLost(&(self)->worker) )                                         \
        {                                                                                          \
            app_world_rebuild_abandon((self), "lost its thread");                                  \
            PT_EXIT(&(self)->pt);                                                                  \
        }                                                                                          \
    } while( 0 )

static int
TaskWorker_Threaded_WorldRebuild_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Threaded_WorldRebuild* self = (struct TaskWorker_Threaded_WorldRebuild*)task_base;
    struct App* app = self->app;
    struct WorldRebuildJob* job = &app->world_job;

    PT_BEGIN(&self->pt);

    /*
     * Nothing of the scene is loaded on this thread before the worker has
     * answered: the worker gathers and builds it, and what this thread needs
     * of it -- the textures the BUILD's facts describe, the configs of the
     * locs placed -- is loaded after GATHERED and BUILT, as the asset table's
     * ordinary time-sliced loads. Everything else after the swap loads where
     * it is used (a loc that changes, rs_loc_tasks.c; a varp remorph,
     * app_varp_transforms.c; a late loc sequence, App_WorldViewLoadFinish).
     * A build in place needs the whole scene here, so a job that cannot stage
     * is never threaded (App_WorldJobStart), and one that finds it cannot
     * stage later starts again inline (app_world_rebuild_abandon).
     */
    /* The provider's reclaim seam, where the game thread's gather has it
     * (Task_WorldLoad step 0): this thread's derived caches are trimmed once
     * a rebuild, by whichever implementation runs it. */
    CacheProvider_TrimDerivedCaches(app->provider);
    self->t_open_us = app_wr_now_us();
    app_wr_mark(self, "open", -1);
    if( WorldBuilder_TimingOn() )
        job->report.t_start_ms = WorldBuilder_TimingNowMs();
    /* THE ONE CHOICE (taskworker.h), at the open: the job asked
     * TaskWorker_ClientReserve when it chose this implementation and holds
     * the room; a thread that is not there now (it could not start, or was
     * lost) sends the rebuild to TaskWorker_Inline_WorldRebuild. */
    if( TaskWorker_ClientChooseReserved(io, TASKWORKER_KIND_WORLD_REBUILD, &self->reserved) != TASKWORKER_IMPL_THREADED )
    {
        app_world_rebuild_abandon(self, "found no thread at its open");
        PT_EXIT(&self->pt);
    }
    TaskWorker_WorldRebuild_ClientOpen(io, &self->worker, app_world_rebuild_start(app));

    /*
     * What the REBUILD names -- every square's terrain and scenery -- asked
     * of this thread's asset table at once (deduped with the gather beside
     * it), so a cold store starts fetching them now. The first GATHER is not
     * held for them: on a warm store the worker has them already, and
     * awaiting them first cost every rebuild a frame and a logic cycle
     * (measured, logs/taskq/rebuild_worker_stage). A GATHER after a load
     * round is asked only once what this thread loaded has landed in the
     * store the worker reads: on a cold store it used to find the same
     * records missing, round after round, until the page's write queue had
     * committed them.
     */
    for( int i = 0; i < job->chunk_count; i++ )
    {
        int const map_id = WorldAssets_MapId(job->chunks[i * 2], job->chunks[i * 2 + 1]);

        (void)Assets_Await(app->provider->assets, AssetKey_Make(ASSET_KIND_MAP_TERRAIN, map_id, 0), &self->pending);
        (void)Assets_Await(app->provider->assets, AssetKey_Make(ASSET_KIND_MAP_SCENERY, map_id, 0), &self->pending);
    }

    /* GATHER until the store had everything the build reads. */
    for( ;; )
    {
        app_world_rebuild_store_mark(self);
        if( self->rounds == 0 )
            self->store_serial = 0u;
        for( self->store_waits = 0;
             app_world_rebuild_store_behind(self) && self->store_waits < APP_WORLD_REBUILD_STORE_WAITS_MAX;
             self->store_waits++ )
        {
            self->store_due = app->triggers.cycle.now + 1u;
            TASK_AWAIT_CYCLE(&self->task, &self->pt, &app->triggers.cycle, self->store_due);
        }
        self->store_waits_total += self->store_waits;
        if( self->store_waits > 0 )
            app_wr_mark(self, "stored", self->store_waits);
        app_wr_mark(self, "gather", self->rounds);
        TaskWorker_WorldRebuild_ClientGather(io, &self->worker);
        APP_WORLD_REBUILD_AWAIT(self, io);
        {
            struct TaskWorker_WorldRebuildGatheredView view;

            TaskWorker_WorldRebuild_ClientGathered(&self->worker, &view);
            app_wr_mark(self, "gathered", view.head.missing_count);
            /* A record whose load FAILED (an encrypted square's scenery whose
             * key does not decrypt it: BAD_KEY) is built as the game thread's
             * own load leaves it -- the square places no locs -- and said so,
             * loudly, here as the game thread's load says it there. */
            for( int i = 0; i < view.head.failed_count; i++ )
                TORIRS_LOG("world_job: zone %d,%d: the worker's load of record kind %d id %d (square %d,%d) "
                           "FAILED; built without it, as the game thread's load leaves it\n",
                    job->zone_x, job->zone_z, view.failed[i * 2], view.failed[i * 2 + 1],
                    view.failed[i * 2 + 1] >> 16, view.failed[i * 2 + 1] & 0xFFFF);
            if( view.head.missing_count == 0 )
            {
                /* The scene is counted: admitted at its own figure from here
                 * (opened at the largest scene's). Refused -- it does not fit
                 * beside the worker's other conversations -- it is a lost
                 * thread: the rebuild starts again inline. */
                if( !TaskWorker_Threaded_Readmit(&self->worker, TaskWorker_WorldRebuild_PeakBytes(&view.head)) )
                {
                    app_world_rebuild_abandon(self, "was refused at its scene's size");
                    PT_EXIT(&self->pt);
                }
                self->texture_count = view.head.texture_count;
                self->seq_count = view.head.seq_count;
                self->textures = ToriMem_Alloc(ToriMem_Scene(), (size_t)(self->texture_count + 1) * sizeof(int32_t));
                self->seqs = ToriMem_Alloc(ToriMem_Scene(), (size_t)(self->seq_count + 1) * sizeof(int32_t));
                assert(self->textures);
                assert(self->seqs);
                memcpy(self->textures, view.textures, (size_t)self->texture_count * sizeof(int32_t));
                memcpy(self->seqs, view.seqs, (size_t)self->seq_count * sizeof(int32_t));
                /* The gather report the commit's timing line reads, as the
                 * worker's gather counted it. */
                job->report.chunk_count = job->chunk_count;
                job->report.locs = view.head.locs;
                job->report.models = view.head.models;
                job->report.textures = view.head.texture_count;
                job->report.seqs = view.head.seq_count;
                job->report.resumes = self->rounds + 1;
                if( WorldBuilder_TimingOn() )
                    job->report.t_assets_ms = WorldBuilder_TimingNowMs();
                job->report.done = 1;
                break;
            }
            if( WorldBuilder_TimingOn() )
                TORI_TELEM_LINE(REBUILD_TIMING, 
                    "world_rebuild_pair: zone=%d,%d the store lacks %d record(s) (first kind %d id %d); "
                    "loading them\n",
                    job->zone_x,
                    job->zone_z,
                    view.head.missing_count,
                    view.missing[0],
                    view.missing[1]);
            /* Nothing new since the last load. The worker reads the store
             * through a connection of its own, which sees a record this
             * thread fetched only once the page's write queue has committed
             * it (the browser): the next GATHER waits a few frames, and only
             * a store that still lacks it after that cannot have it. */
            if( self->rounds > 0 && view.head.missing_count >= self->last_missing )
                self->stale_rounds++;
            else
                self->stale_rounds = 0;
            if( self->stale_rounds >= APP_WORLD_REBUILD_GATHER_ROUNDS_MAX )
            {
                if( WorldBuilder_TimingOn() )
                    TORI_TELEM_LINE(REBUILD_TIMING, 
                        "world_job: zone %d,%d: the store still lacks %d record(s) after %d load round(s)\n",
                        job->zone_x,
                        job->zone_z,
                        view.head.missing_count,
                        self->rounds);
                TORIRS_LOG(
                    "world_job: zone %d,%d: the store still lacks %d record(s) after %d load round(s)\n",
                    job->zone_x,
                    job->zone_z,
                    view.head.missing_count,
                    self->rounds);
                app_world_rebuild_abandon(self, "found its store lacking");
                PT_EXIT(&self->pt);
            }
            self->last_missing = view.head.missing_count;
            for( int i = 0; i < view.head.missing_count; i++ )
                app_world_rebuild_ask(self, view.missing[i * 2], view.missing[i * 2 + 1]);
        }
        TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
        TASK_AWAIT_JOIN(&self->task, &self->pt, self->fetch_join);
        app_wr_mark(self, "loaded", self->fetches);
        self->rounds++;
        for( self->wait_passes = 0; self->stale_rounds > 0 && self->wait_passes < 4; self->wait_passes++ )
            PT_YIELD(&self->pt);
    }
    self->t_gathered_us = app_wr_now_us();

    /* The facts: the textures the worker's build reads, loaded here (this
     * thread draws them). A texture the SD gate strips is only described
     * (its is_sd fact), as the game thread's gather skips it. */
    for( int i = 0; i < self->texture_count; i++ )
        if( CacheProvider_TextureIsSd(app->provider, self->textures[i]) )
            (void)Assets_Await(
                app->provider->assets, AssetKey_Make(ASSET_KIND_TEXTURE, self->textures[i], 0), &self->pending);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    app_wr_mark(self, "textures", self->texture_count);

    TaskWorker_WorldRebuild_ClientBuild(io, &self->worker, app_world_rebuild_facts(self));
    APP_WORLD_REBUILD_AWAIT(self, io);
    app_wr_mark(self, "built", -1);
    {
        int32_t const* loc_ids;

        TaskWorker_WorldRebuild_ClientBuilt(&self->worker, &self->built, &loc_ids);
        /* What the scene placed must be this thread's too after the swap:
         * ordinary loads, already resident after the gather. */
        for( int i = 0; i < self->built.loc_count; i++ )
            (void)Assets_Await(
                app->provider->assets, AssetKey_Make(ASSET_KIND_CONFIG, loc_ids[i], ASSET_CONFIG_LOC), &self->pending);
    }
    self->t_built_us = app_wr_now_us();
    app_world_rebuild_kill_requested(self);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    app_wr_mark(self, "locs", self->built.loc_count);

    /* Built in place after all (the live scene or the heap grew since the
     * job's start): the commit's build reads every record on this thread,
     * which this client never loaded -- the inline implementation does. */
    if( !app_world_rebuild_stage_fits(app, self->built.element_count) )
    {
        app_world_rebuild_abandon(self, "found its stage would not fit (built in place)");
        PT_EXIT(&self->pt);
    }
    app_world_rebuild_stage_open(app);
    self->remap_limit = self->built.element_id_limit;
    self->remap = ToriMem_Alloc(ToriMem_Scene(), (size_t)(self->remap_limit + 1) * sizeof(int));
    assert(self->remap);
    for( int i = 0; i <= self->remap_limit; i++ )
        self->remap[i] = -1;

    /*
     * The parts, in order: the elements, then the world's scene half. Each
     * reply is TAKEN and the next message sent before the part is read, so
     * the worker serializes and sends part i+1 while this thread reads part i
     * (one message out, one reply, as ever). After the last part the next
     * message is DONE, whose ENDED is awaited after the stage is fed: the
     * empty round trip is off the path to the renderer.
     */
    self->part = 0;
    self->mem_allocs_at = app_wr_mem_allocs();
    app_wr_mark(self, "part", 0);
    TaskWorker_WorldRebuild_ClientPart(io, &self->worker, 0);
    for( ;; )
    {
        APP_WORLD_REBUILD_AWAIT(self, io);
        {
            int op;
            int size;

            self->held = TaskWorker_ClientTakeReply(&self->worker, &op, &size);
            assert(op == TASKWORKER_WORLD_REBUILD_PART_BYTES);
            assert(self->held);
            self->held_size = size;
        }
        if( self->part + 1 < self->built.part_count )
        {
            app_wr_mark(self, "part", self->part + 1);
            TaskWorker_WorldRebuild_ClientPart(io, &self->worker, self->part + 1);
        }
        else
            TaskWorker_WorldRebuild_ClientDone(io, &self->worker);
        if( app_world_stage_crowded(app) )
        {
            if( WorldBuilder_TimingOn() )
                TORI_TELEM_LINE(REBUILD_TIMING, 
                    "world_job: zone %d,%d staging stopped at part %d: %d elements live\n",
                    job->zone_x,
                    job->zone_z,
                    self->part,
                    ToriDraw_SceneElementLiveCount(app->scene));
            TORIRS_LOG(
                "world_job: zone %d,%d staging stopped at part %d: %d elements live; built in place\n",
                job->zone_x,
                job->zone_z,
                self->part,
                ToriDraw_SceneElementLiveCount(app->scene));
            /* As a stage that does not fit: in place, through the inline
             * implementation's gather. */
            app_world_rebuild_abandon(self, "stopped staging (built in place)");
            PT_EXIT(&self->pt);
        }
        ToriDraw_WireIn(&self->in, self->held, (size_t)self->held_size);
        self->part_bytes += self->held_size;
        app_wr_mark(self, "landed_kb", self->held_size >> 10);
        if( self->part >= self->built.scene_part_first && self->built.part_count - self->built.scene_part_first > 1 )
        {
            /* A part of a scene half sent in slices: copied into one buffer
             * the half's size, made at its first slice (a page when it fits
             * the class: the same bytes rebuild after rebuild), read when the
             * last is in (one part is read where it landed). */
            if( !self->scene_bytes )
            {
                assert(self->built.scene_bytes > 0);
                self->scene_capacity = (size_t)self->built.scene_bytes;
                self->scene_bytes = self->scene_capacity <= APP_WR_SCENE_PAGE_BYTES
                                        ? ToriMem_PageAlloc(ToriMem_Scene(), APP_WR_SCENE_PAGE_BYTES)
                                        : ToriMem_Alloc(ToriMem_Scene(), self->scene_capacity);
                assert(self->scene_bytes);
            }
            assert(self->scene_size + (size_t)self->held_size <= self->scene_capacity);
            /* A copy is about an eighth of what reading as much costs. */
            PT_TASK_YIELD_BEFORE(LEDGER_SCENE, (uint32_t)(self->held_size >> 13) + 1u);
            memcpy(self->scene_bytes + self->scene_size, self->held, (size_t)self->held_size);
            self->scene_size += (size_t)self->held_size;
            ToriDraw_WireIn(&self->in, self->scene_bytes, self->scene_size);
        }
        if( self->part >= self->built.scene_part_first && self->part < self->built.part_count - 1 )
        {
            /* A slice of the scene half before its last: nothing to read yet. */
        }
        else if( ToriDraw_WireGetI32(&self->in) == 1 )
        {
            /* An element part: never one at or after the scene half's first. */
            assert(self->part < self->built.scene_part_first);
            self->elements_left = ToriDraw_WireGetI32(&self->in);
            while( self->elements_left > 0 )
            {
                uint64_t t0;

                PT_TASK_YIELD_BEFORE(LEDGER_PART, 1);
                t0 = app_wr_now_us();

                app_world_rebuild_read_element(self, &self->in);
                self->elements_left--;
                /* A "unit" of the staging scene, as the job counts them (the
                 * build's units before): every 1,024 elements read. */
                if( (self->elements_left & 1023) == 0 )
                    WorldRebuildJob_NoteBuildUnit(job);
                self->read_busy_us += app_wr_now_us() - t0;
            }
            assert(self->in.at == self->in.size);
        }
        else
        {
            /* The scene half, whole: its last part is in. Read in three steps,
             * each asked for: the World, the painter, the hidden placements
             * (one step was 6-8 ms of a frame unthrottled, 35-87 ms at 6x CPU
             * throttle). */
            assert(self->part == self->built.part_count - 1);
            assert(self->built.scene_part_first <= self->part);
            PT_TASK_YIELD_BEFORE(LEDGER_SCENE, app_wr_scene_kb(self));
            self->step_from_us = app_wr_now_us();
            World_WireSceneGet(&self->in, job->stage_world);
            app_world_rebuild_scene_read_fixup(self, job->stage_world);
            self->read_busy_us += app_wr_now_us() - self->step_from_us;
            PT_TASK_YIELD_BEFORE(LEDGER_SCENE, app_wr_scene_kb(self));
            self->step_from_us = app_wr_now_us();
            painter_wire_get(&self->in, job->stage_builder->paint->painter, app_world_rebuild_remap, self);
            self->read_busy_us += app_wr_now_us() - self->step_from_us;
            PT_TASK_YIELD_BEFORE(LEDGER_SCENE, app_wr_scene_kb(self));
            self->step_from_us = app_wr_now_us();
            WorldBuilder_WireHiddenGet(&self->in, job->stage_builder);
            assert(self->in.at == self->in.size);
            app_world_rebuild_scene_bytes_free(self);
            self->scene_size = 0;
            self->read_busy_us += app_wr_now_us() - self->step_from_us;
        }
        TaskWorker_Threaded_BlockFree(self->held);
        self->held = NULL;
        app_wr_mark(self, "read", self->part);
        if( ++self->part >= self->built.part_count )
            break;
    }
    self->t_read_us = app_wr_now_us();
    self->mem_allocs = app_wr_mem_allocs() - self->mem_allocs_at;

    /*
     * The renderer's half of the staging: a retained renderer (every GPU
     * lane) is sent the new scene's window as its zones now, a few hundred
     * adds a slice, and bakes and uploads them in its own after-frame slice
     * before the swap (ToriDraw_SceneStageBegin; render/torirs_render.h has
     * the contract). Soft3D, which stages nothing, draws the adopted pool.
     */
    if( !job->stage_crowded && ToriDraw_SceneStageSupported(app->scene) )
    {
        ToriDraw_SceneSetZoneWindow(app->scene,
            job->stage_builder->static_pool,
            job->stage_world->_base_tile_x,
            job->stage_world->_base_tile_z,
            job->stage_world->_scene_size);
        ToriDraw_SceneStageBegin(app->scene, job->stage_builder->static_pool);
        /* Open: a live renderer switch forgets the stage
         * (ToriDraw_SceneStageForget) and the adoption sends the window as a
         * build in place's. */
        app_wr_mark(self, "feed", -1);
        do
            PT_TASK_YIELD_BEFORE(LEDGER_FEED, APP_WORLD_STAGE_ADDS_PER_UNIT);
        while( ToriDraw_SceneStageOpen(app->scene) &&
               !ToriDraw_SceneStageStep(app->scene, APP_WORLD_STAGE_ADDS_PER_UNIT) );
        app_wr_mark(self, "fed", -1);
        /* The task ends here. The wait for the renderer to have it baked
         * and uploaded is the SWAP's, not the job's (app_world_job_swap_now). */
    }
    /* ENDED. Everything is read: a thread lost now costs nothing, and the
     * conversation is not abandoned for it. */
    app_world_rebuild_wait_begin(self);
    TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
    app_world_rebuild_wait_end(self);
    app_wr_mark(self, "ended", -1);
    app_world_rebuild_report(self, "read");
    app_world_job_varp_poke(app);
    app_wr_timeline(self);

    PT_END(&self->pt);
}

static void
TaskWorker_Threaded_WorldRebuild_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Threaded_WorldRebuild* self = (struct TaskWorker_Threaded_WorldRebuild*)task_base;
    struct App* app = self->app;

    /* Cancelled before its open: the room the job reserved goes back. */
    TaskWorker_ClientReserveRelease(app->workers, self->reserved);
    /* A cancel mid-round: the store fetches run to their end uncounted. */
    if( self->fetch_join > 0 )
        ToriRS_TaskQueue_DetachJoin(app->provider->asset_queue, &self->fetch_join);
    if( self->pending > 0 )
        Assets_Unjoin(app->provider->assets, &self->pending);
    /* The conversation, whatever state it is in: a reply on its way is
     * dropped, a worker half still holding the scene is told to close. */
    TaskWorker_ClientClose(&self->worker);
    if( app->world_job.client == task_base )
    {
        app->world_job.client = NULL;
        /* Ended before staging (a refusal, a store that could not have it):
         * the commit builds in place. */
        if( !app->world_job.thread_abandoned &&
            (app->world_job.phase == WORLD_REBUILD_JOB_GATHER || !app->world_job.stage_world) )
            WorldRebuildJob_MarkCrowded(&app->world_job);
        if( self->t_read_us == 0 )
            app_world_rebuild_report(self, "ended");
        app_wr_mark(self, "exit", -1);
        app_wr_timeline(self);
    }
    ToriMem_Free(ToriMem_Scene(), self->textures);
    ToriMem_Free(ToriMem_Scene(), self->seqs);
    ToriMem_Free(ToriMem_Scene(), self->remap);
    app_world_rebuild_scene_bytes_free(self);
    TaskWorker_Threaded_BlockFree(self->held);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Threaded_WorldRebuild_VTable = {
    .run = TaskWorker_Threaded_WorldRebuild_Run,
    .free = TaskWorker_Threaded_WorldRebuild_Free,
};

static struct ToriRS_Task*
TaskWorker_Threaded_WorldRebuild_Create(
    struct App* app,
    size_t reserved)
{
    struct TaskWorker_Threaded_WorldRebuild* task = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*task));

    assert(task);
    task->task.vtable = &TaskWorker_Threaded_WorldRebuild_VTable;
    strcpy(task->task.name, "WorldRebuild");
    task->app = app;
    task->serial = ++g_world_job_serial;
    task->reserved = reserved;
    PT_INIT(&task->pt);
    return &task->task;
}


/* --- the rebuild's two implementations -------------------------------------
 *
 * TaskWorker_Threaded_WorldRebuild (above): the world rebuild pair's
 * conversation, its worker half on a worker thread, the parts read into the
 * staging World here. TaskWorker_Inline_WorldRebuild (below): live v3
 * b1155ff0c's background build, brought back as it was -- the gather as the
 * job's root, then the staging build straight into the staging World on this
 * thread, a unit at a time in the deferred queue's slices; no conversation, no
 * message block, nothing serialized. Both build with the same gather and
 * WorldBuilder; they differ in where the build runs and whether its result
 * crosses as bytes. app_world_rebuild_threaded chooses, once, at the start;
 * a threaded conversation that loses its thread is abandoned and the rebuild
 * starts again inline (app_world_job_advance), as does one refused at its
 * scene's size on GATHERED (TaskWorker_Threaded_Readmit). The worker half run on
 * this thread is a TEST placement only (world_rebuild_worker_test); a real
 * session opens TaskWorker_Threaded_Open only when TaskWorker_ClientChoose
 * says THREADED.
 */

/*
 * The staging build (the inline implementation), a unit at a time, on
 * background_runner: WorldBuilder_BuildStep until the runner's slice is over,
 * then yield to the next slice. On a pass with no limit (a promoted job,
 * TaskRunner_RunUntil(0)) the slice is never over and the build runs to its
 * end in one resume.
 *
 * It writes only what the job owns -- the staging World, its builder, the
 * staging pools, the varp snapshot -- and reads the provider (held resident)
 * and the scene's shared stores. What it hands back is a flag: the commit is
 * the main thread's, polled (App_WorldJobPoll).
 */
struct TaskWorker_Inline_WorldRebuild
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    int done;
};

struct AppWorldStageSlice
{
    struct App* app;
    struct ToriRS_Slice* slice;
};

/* WorldBuilder_BuildStep's `spent`, asked after every unit but a build's last. */
static int
app_world_stage_spent(void* userdata)
{
    struct AppWorldStageSlice* s = (struct AppWorldStageSlice*)userdata;

    WorldRebuildJob_NoteBuildUnit(&s->app->world_job);
    return ToriRS_SliceRefuses(s->slice, LEDGER_BUILD, 1) || app_world_stage_crowded(s->app);
}

static int
TaskWorker_Inline_WorldRebuild_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Inline_WorldRebuild* self = (struct TaskWorker_Inline_WorldRebuild*)task_base;
    struct WorldRebuildJob* job = &self->app->world_job;

    PT_BEGIN(&self->pt);

    for( ;; )
    {
        /* Where BuildStep stopped for the slice, too: it stops for nothing
         * else that comes back here. */
        PT_TASK_YIELD_BEFORE(LEDGER_BUILD, 1);
        {
            struct AppWorldStageSlice slice = { self->app, &io->slice };

            /* Ahead of the unit, not only after it: a build that begins
             * already short of room never touches the scene. */
            if( app_world_stage_crowded(self->app) )
            {
                app_world_job_mark_crowded(self->app);
                break;
            }
            self->done = WorldBuilder_BuildStep(job->stage_builder, app_world_stage_spent, &slice);
        }
        if( self->done )
        {
            /* The build's last unit, which asks no `spent`. */
            WorldRebuildJob_NoteBuildUnit(job);
            break;
        }
        app_world_job_varp_poke(self->app);
        if( app_world_stage_crowded(self->app) )
        {
            TORIRS_LOG(
                "world_job: zone %d,%d staging stopped at %d units: %d elements live; built in place\n",
                job->zone_x,
                job->zone_z,
                job->build_units,
                ToriDraw_SceneElementLiveCount(self->app->scene));
            app_world_job_mark_crowded(self->app);
            break;
        }
    }

    /*
     * The renderer's half of the staging: a retained renderer (every GPU
     * lane) is sent the new scene's window as its zones now, a few hundred
     * adds a slice, and bakes and uploads them in its own after-frame slice
     * before the swap (ToriDraw_SceneStageBegin; render/torirs_render.h has
     * the contract). Soft3D, which stages nothing, draws the adopted pool.
     */
    if( self->done && !job->stage_crowded &&
        ToriDraw_SceneStageSupported(self->app->scene) )
    {
        ToriDraw_SceneSetZoneWindow(self->app->scene,
            job->stage_builder->static_pool,
            job->stage_world->_base_tile_x,
            job->stage_world->_base_tile_z,
            job->stage_world->_scene_size);
        ToriDraw_SceneStageBegin(self->app->scene, job->stage_builder->static_pool);
        /* Open: a live renderer switch forgets the stage
         * (ToriDraw_SceneStageForget) and the adoption sends the window as a
         * build in place's. */
        do
            PT_TASK_YIELD_BEFORE(LEDGER_FEED, APP_WORLD_STAGE_ADDS_PER_UNIT);
        while( ToriDraw_SceneStageOpen(self->app->scene) &&
               !ToriDraw_SceneStageStep(self->app->scene, APP_WORLD_STAGE_ADDS_PER_UNIT) );
        /* The task ends here. The wait for the renderer to have it baked
         * and uploaded is the SWAP's, not the job's (app_world_job_swap_now):
         * a task that waited would be stepped to no end by a finish
         * (App_TaskJobFinish), and its job would hold the commit. */
    }

    PT_END(&self->pt);
}

static void
TaskWorker_Inline_WorldRebuild_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Inline_WorldRebuild* self = (struct TaskWorker_Inline_WorldRebuild*)task_base;

    /* The staging scene is the job's, freed by the commit or the cancel. */
    if( self->app->world_job.stage_task == task_base )
        self->app->world_job.stage_task = NULL;
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Inline_WorldRebuild_VTable = {
    .run = TaskWorker_Inline_WorldRebuild_Run,
    .free = TaskWorker_Inline_WorldRebuild_Free,
};
/*
 * Free the staging scene and everything that kept it: its elements, its world
 * and builder, the deferral, the provider hold, the varp snapshot. After a
 * commit the staging world holds the OLD scene (WorldBuilder_HotSwap) and
 * its pools are empty; after a cancel it holds the half-read new one.
 */
static void
app_world_job_stage_release(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    assert(!job->client);
    assert(!job->stage_task);
    /* A minimap baked from this stage is the stage's (a commit has used it). */
    App_WorldMapPrebakeDrop();
    if( job->stage_builder )
    {
        if( WorldBuilder_BuildActive(job->stage_builder) )
            WorldBuilder_BuildAbort(job->stage_builder);
        ToriDraw_SceneClearPool(app->scene, job->stage_builder->static_pool);
        ToriDraw_SceneClearPool(app->scene, job->stage_builder->dynamic_pool);
        ToriDraw_SceneSetDeferredPool(app->scene, -1);
        WorldBuilder_Free(job->stage_builder);
        job->stage_builder = NULL;
    }
    if( job->stage_world )
    {
        World_Free(job->stage_world);
        job->stage_world = NULL;
    }
    if( job->trim_held )
    {
        CacheProvider_TrimRelease(app->provider);
        job->trim_held = 0;
    }
}

static void
app_world_job_stage_free(struct App* app)
{
    app_world_job_stage_release(app);
    WorldRebuildJob_DropVarps(&app->world_job);
}

/*
 * The old scene a commit swapped out, freed after the commit frame, once the
 * frame's ledger has room (LEDGER_RETIRE): its builder, its World in a later
 * frame (builder before world: the builder references the world it built). Measured 0.4-0.7
 * ms of the commit frame unthrottled, 5-14 ms at 6x CPU throttle
 * (stage_free). Nothing references either after the swap; a new job frees
 * them at once before it can make a stage of its own (app_world_retired_free).
 */
static struct
{
    struct World* world;
    struct WorldBuilder* builder;
} g_retired;

static void
app_world_retired_free(void)
{
    WorldBuilder_Free(g_retired.builder);
    g_retired.builder = NULL;
    if( g_retired.world )
        World_Free(g_retired.world);
    g_retired.world = NULL;
}

/* One of the retired pair a frame, from the floor. */
static void
app_world_retired_step(void)
{
    if( g_retired.builder )
    {
        WorldBuilder_Free(g_retired.builder);
        g_retired.builder = NULL;
    }
    else if( g_retired.world )
    {
        World_Free(g_retired.world);
        g_retired.world = NULL;
    }
}

/* The commit's end: as app_world_job_stage_free, but the swapped-out World
 * and builder are retired (app_world_retired_step), not freed here. */
static void
app_world_job_stage_retire(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    assert(job->stage_builder);
    assert(job->stage_world);
    assert(!WorldBuilder_BuildActive(job->stage_builder));
    app_world_retired_free();
    ToriDraw_SceneClearPool(app->scene, job->stage_builder->static_pool);
    ToriDraw_SceneClearPool(app->scene, job->stage_builder->dynamic_pool);
    ToriDraw_SceneSetDeferredPool(app->scene, -1);
    g_retired.builder = job->stage_builder;
    g_retired.world = job->stage_world;
    job->stage_builder = NULL;
    job->stage_world = NULL;
    app_world_job_stage_free(app);
}

/*
 * The gather has ended: begin the staging build, on the job's own world and
 * builder, as the job's next root task. Left unstarted (stage_crowded) when
 * the scene's element space cannot hold a second scene: the commit builds in
 * place.
 */
static void
TaskWorker_Inline_WorldRebuild_Begin(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;
    struct TaskWorker_Inline_WorldRebuild* task;

    WorldRebuildJob_StageBegin(job);

    /* The decision again, now the gather has made the new scene's assets
     * resident (app_world_stage_decide): refused, the commit builds in place. */
    if( !app_world_stage_decide(app, app_world_stage_estimate(app), "gathered", 0) )
    {
        app_world_job_mark_crowded(app);
        return;
    }

    job->stage_world = World_New();
    job->stage_builder = WorldBuilder_New(job->stage_world, app->provider, app->scene, &job->stage_varps);
    App_WorldBuildPrepare(app, job->stage_builder);
    WorldBuilder_SetSceneView(job->stage_builder, APP_WORLD_STAGE_VIEW);
    ToriDraw_SceneSetDeferredPool(app->scene, job->stage_builder->static_pool);
    /* From here to the commit every unit re-reads what the gather made
     * resident; nothing may trim it in between. */
    CacheProvider_TrimHold(app->provider);
    job->trim_held = 1;

    {
        struct TaskWorker_WorldRebuildWindow const window = app_world_rebuild_window(app, job);

        TaskWorker_WorldRebuild_BuildBegin(job->stage_builder, &window);
    }

    task = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &TaskWorker_Inline_WorldRebuild_VTable;
    strcpy(task->task.name, "WorldStage");
    task->app = app;
    PT_INIT(&task->pt);
    job->stage_task = &task->task;
    {
        int const promoted = job->job.promoted;
        /* The job's root on the deferred queue (the background runner). */
        ToriRS_TaskJob_Start(&job->job, &app->background_runner, &task->task);
        job->job.promoted = promoted;
    }
}

/* The inline implementation's start: the gather as the job's root (live v3's
 * App_WorldJobStart), and the staging build when it has ended
 * (app_world_job_advance). `promoted` is kept: a job being finished now is
 * finished through it too. */
static struct ToriRS_Task*
app_world_job_inline_gather(struct App* app)
{
    struct TaskWorker_WorldRebuildWindow const window = app_world_rebuild_window(app, &app->world_job);

    return TaskWorker_WorldRebuild_Gather(app->provider, app->background_runner.queue, &window, &app->world_job.report, NULL);
}

/* A threaded conversation was abandoned: whatever it read into the staging
 * World goes (the varps it took stay), and the rebuild starts again inline,
 * from its gather. What it costs at worst: the conversation's time up to the
 * abandonment plus the whole inline rebuild after it. */
static void
app_world_job_inline_restart(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;
    struct ToriRS_Task* gather;
    int const promoted = job->job.promoted;

    app_world_job_stage_release(app);
    gather = app_world_job_inline_gather(app);
    WorldRebuildJob_ThreadAbandoned(job, gather);
    ToriRS_TaskJob_Start(&job->job, &app->background_runner, gather);
    job->job.promoted = promoted;
    TORIRS_LOG("world_job: zone %d,%d restarted inline\n", job->zone_x, job->zone_z);
}

/* Move the job on as far as its ended tasks allow. 1: everything the job runs
 * has ended. A client that ended without staging a scene (refused for room,
 * a store that could not have a record) leaves the commit to build in place. */
static int
app_world_job_advance(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    if( !WorldRebuildJob_TasksDone(job) )
        return 0;
    if( job->threaded && job->thread_abandoned )
    {
        app_world_job_inline_restart(app);
        return 0;
    }
    if( WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER )
    {
        /* Inline: the gather has ended; the staging build begins. */
        if( !job->threaded )
        {
            TaskWorker_Inline_WorldRebuild_Begin(app);
            return WorldRebuildJob_TasksDone(job);
        }
        WorldRebuildJob_StageBegin(job);
        app_world_job_mark_crowded(app);
    }
    return 1;
}

/* Is the job's client talking to a worker thread now? Then nothing finishes
 * it early: the work is the thread's, and nothing on this thread waits for it
 * (a promotion has nothing to step). */
static int
app_world_job_on_thread(struct App const* app)
{
    struct WorldRebuildJob const* job = &app->world_job;
    struct TaskWorker_Threaded_WorldRebuild const* client;

    if( !job->client )
        return 0;
    client = (struct TaskWorker_Threaded_WorldRebuild const*)job->client;
    return client->worker.impl == TASKWORKER_IMPL_THREADED && !client->worker.lost && !client->worker.locked;
}

/* The pump must not wait behind the thread (a full window): the conversation
 * starts again here, inline, as a frame-locked run's does
 * (TaskWorker_ClientGoInline), and the job is finished as an inline one is. */
static void
app_world_job_off_thread(struct App* app)
{
    struct TaskWorker_Threaded_WorldRebuild* client = (struct TaskWorker_Threaded_WorldRebuild*)app->world_job.client;

    assert(client);
    TaskWorker_ClientGoInline(&client->worker);
}


struct World const*
App_WorldJobBuiltScene(struct App const* app)
{
    struct WorldRebuildJob const* job;

    assert(app);
    job = &app->world_job;
    if( !WorldRebuildJob_Pending(job) || WorldRebuildJob_Phase(job) != WORLD_REBUILD_JOB_STAGE ||
        !WorldRebuildJob_TasksDone(job) || !job->stage_world || !job->stage_builder ||
        WorldBuilder_BuildActive(job->stage_builder) )
        return NULL;
    return job->stage_world;
}

/* --- what the window keeps for its swap (struct AppRebuildWindow) ---------- */

/* The local player walked off the drawn scene inside the window (a step
 * parked it, rs_entity_apply.c player_step): the old scene cannot show where
 * the player is going, so the window ends now -- unlike a teleport, which
 * parks the player by its placement and waits behind "Loading - please
 * wait." for the job as a blocking rebuild does. */
static int
app_world_window_player_walked_off(struct App const* app)
{
    struct WorldEntity_Player const* player;
    int world_idx;

    if( !app->world )
        return 0;
    if( !RS_EntitySync_FindPlayer(
            (struct RS_EntitySync*)&app->esync,
            app->esync.local_pid >= 0 ? app->esync.local_pid : 2047,
            &world_idx,
            NULL) )
        return 0;
    player = World_EntityPoolGet((struct World_EntityPool*)&app->world->entities.player, world_idx);
    return player && player->view_placement.parked && player->view_placement.parked_by_step;
}

int
App_WorldWindowFull(struct App const* app)
{
    assert(app);
    return app->rebuild_window.holds >= APP_REBUILD_WINDOW_HOLDS_MAX ||
           app->rebuild_window.loc_anim_count >= APP_REBUILD_WINDOW_LOC_ANIMS_MAX ||
           app_world_window_player_walked_off(app);
}

static void
app_world_window_full_report(struct App* app)
{
    if( App_WorldWindowFull(app) )
        TORIRS_LOG(
            "world_job: zone %d,%d: the window is full (%d zone packets held, %d loc anims kept); the pump "
            "waits for its swap\n",
            app->world_job.zone_x,
            app->world_job.zone_z,
            app->rebuild_window.holds,
            app->rebuild_window.loc_anim_count);
}

void
App_WorldWindowNoteHold(struct App* app)
{
    assert(app);
    assert(WorldRebuildJob_Pending(&app->world_job));
    app->rebuild_window.holds++;
    if( app->rebuild_window.holds == APP_REBUILD_WINDOW_HOLDS_MAX )
        app_world_window_full_report(app);
}

void
App_WorldWindowNoteLocAnim(
    struct App* app,
    int abs_x,
    int abs_z,
    int level,
    int shape,
    int seq_id,
    int start_cycle)
{
    struct AppRebuildWindowLocAnim* rec;

    assert(app);
    assert(WorldRebuildJob_Pending(&app->world_job));
    assert(!App_WorldWindowFull(app));
    /* A later LOC_ANIM for the same loc replaces the earlier one, as it does
     * on the scene. */
    for( int i = 0; i < app->rebuild_window.loc_anim_count; i++ )
    {
        rec = &app->rebuild_window.loc_anims[i];
        if( rec->abs_x == abs_x && rec->abs_z == abs_z && rec->level == level && rec->shape == shape )
        {
            rec->seq_id = seq_id;
            rec->start_cycle = start_cycle;
            return;
        }
    }
    rec = &app->rebuild_window.loc_anims[app->rebuild_window.loc_anim_count++];
    rec->abs_x = abs_x;
    rec->abs_z = abs_z;
    rec->level = level;
    rec->shape = shape;
    rec->seq_id = seq_id;
    rec->start_cycle = start_cycle;
    if( app->rebuild_window.loc_anim_count == APP_REBUILD_WINDOW_LOC_ANIMS_MAX )
        app_world_window_full_report(app);
}

/* The swap has built the new scene and carried the loc changes over
 * (App_WorldLoadFinish): every LOC_ANIM the window showed on the old scene
 * starts on the new scene's loc at the phase it reached -- applied once,
 * not restarted. */
static void
app_world_window_loc_anims_carry(struct App* app)
{
    struct World* world = app->world;

    for( int i = 0; world && i < app->rebuild_window.loc_anim_count; i++ )
    {
        struct AppRebuildWindowLocAnim const* rec = &app->rebuild_window.loc_anims[i];
        int const x = rec->abs_x - world->_base_tile_x;
        int const z = rec->abs_z - world->_base_tile_z;

        if( x < 0 || z < 0 || x >= world->_scene_size || z >= world->_scene_size )
            continue;
        App_WorldSceneryAnimAt(app, WORLDVIEW_ROOT, x, z, rec->level, rec->shape, rec->seq_id, rec->start_cycle);
    }
}

static void
app_world_window_reset(struct App* app)
{
    app->rebuild_window.holds = 0;
    app->rebuild_window.loc_anim_count = 0;
}

/*
 * THE ONE PLACE A WORLD JOB ENDS: `committed` (its scene is the live one) or
 * cancelled. It is unlisted as the root view's rebuild; committed, the view's
 * built trigger fires; and the job ends as an owner, which abandons whatever
 * it primed and did not fire.
 */
static void
app_world_job_end(
    struct App* app,
    int committed)
{
    struct WorldRebuildJob* job = &app->world_job;

    App_ViewRebuildEnd(app, &job->rebuild, committed);
    ToriRS_TaskJob_End(&job->job, committed);
    /* The scene is the new one: what the build only read leaves the caches
     * (the reference's end of mapBuild). */
    if( committed )
        App_WorldBuildCachesCleanup(app);
    /* The window is over: the scene drawn is the one the server addresses
     * (committed), or a REBUILD starting again sets its own and keeps the
     * window open (App_WorldJobSupersede). */
    if( app->world )
    {
        app->world->window_dx = 0;
        app->world->window_dz = 0;
        if( committed )
            app->world->window_open = 0;
    }
    if( committed )
        app_world_window_reset(app);
}

/*
 * THE PLAN, once per rebuild: would the pair's conversation, opened by the
 * job's root (a detached task on the deferred queue), get a worker thread
 * (threads allowed -- not frame-locked --, no worker lost, the platform gives
 * one, admission has room at the row's figure)? Asked through
 * TaskWorker_ClientReserve, which keeps that room for the client until its
 * open (TaskWorker_ClientChooseReserved), so the plan and the open cannot
 * disagree over room (they did: an audio conversation admitted between the
 * REBUILD and the client's first step sent a Civitas-back inline after the
 * job had planned it threaded). Returns the bytes reserved, 0 = the inline
 * implementation.
 *
 * ON BY DEFAULT again since 2026-12-03. It was off for a day: a world built
 * by the worker came back without the minimap's ground colours (the web
 * worker's module never ran ToriDraw_Init) and with no scenery a click could
 * pick (the wire reader kept the writer's scenery slots; DEFECTS row
 * WORKER-REBUILD-WORLD-MISSING-MINIMAP-AND-PICKS). Both are fixed, every swap
 * says what it holds (world_swap: scenery, pickable, minimap ground), and
 * the worker's worlds were read whole on the Mac, on Windows and on a phone.
 * TORIRS_WORLD_JOB_THREADED=0 forces the inline implementation, and so does
 * the Client Settings Worker thread toggle (App_WorkerThreadAllowed).
 */
static size_t
app_world_rebuild_threaded(
    struct App* app,
    char const** out_why)
{
    static int forced = -2;
    size_t reserved;

    assert(out_why);
    if( forced == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_THREADED");
        forced = value && value[0] ? (int)strtol(value, NULL, 0) : -1;
    }
    /* The worker's runner reads a dat2 store (taskworker_threaded_runner.c):
     * a dat1 cache's rebuild is the inline implementation's. */
    *out_why = forced == 0                       ? "disabled_env"
               : !app->workers                   ? "no_worker_service"
               : !App_WorkerThreadAllowed(app)   ? "disabled_setting"
               : app->cfg.cache_kind == APP_CACHE_DAT1 ? "unsupported_dat1"
                                                 : "";
    if( (*out_why)[0] )
        return 0;
    /* Refused admission: no worker thread on this platform, frame-locked, a
     * worker lost this session, or no room at the row's figure. */
    reserved = TaskWorker_ClientReserve(app->workers, TASKWORKER_KIND_WORLD_REBUILD);
    if( reserved == 0 )
        *out_why = "not_admitted";
    return reserved;
}

void
App_WorldJobStart(
    struct App* app,
    int const* chunks_xz,
    int chunk_count,
    int zone_x,
    int zone_z,
    int32_t const* zones)
{
    struct WorldRebuildJob* job;
    struct ToriRS_Task* client;
    size_t reserved;
    uint64_t now;

    assert(app);
    assert(chunks_xz);
    job = &app->world_job;
    _Static_assert(
        sizeof(job->zones) == PKT_MAP_REBUILD_ZONES * sizeof(job->zones[0]),
        "the job keeps the packet's grid");

    now = TaskRunner_Now(&app->background_runner);
    /* The last commit's old scene, if its frames have not freed it yet: gone
     * before this job can make a stage of its own. */
    app_world_retired_free();

    WorldRebuildJob_Begin(job, chunks_xz, chunk_count, zone_x, zone_z, zones, now);
    g_job_done_seen_us = 0;
    g_job_prepared_seen_us = 0;
    g_job_blocks_at_start = TaskWorker_Threaded_BlocksMade();
    /* Listed as the rebuild of the root view until its commit or cancel, and
     * the owner of the root view's built trigger for as long (the job's end,
     * app_world_job_end, is the one place it ends). */
    App_ViewRebuildBegin(
        app, &job->rebuild, WORLDVIEW_ROOT, ToriRS_TaskJobOwner(&job->job, "the background world rebuild"));
    /* The varps the scene is built against are the REBUILD's, as a build in
     * place at this packet would read them. */
    WorldRebuildJob_TakeVarps(job, &app->varps);

    /* The job's root on the deferred queue (the background runner): through
     * the threaded implementation when a conversation opened now would get a
     * worker thread, else the inline one (live v3's). */
    job->heap_at_start = app_world_heap_tracked();
    {
        struct AppWorldStageVerdict verdict;
        char const* why = "would_not_fit";

        /* A job that could not stage is built in place at its commit, from
         * records on this thread: the threaded implementation would only add
         * its conversation in front of that build, so such a job is never
         * threaded. */
        app_world_stage_verdict(app, app_world_stage_estimate(app), &verdict);
        reserved = verdict.gate == WORLD_REBUILD_STAGE_FITS ? app_world_rebuild_threaded(app, &why) : 0;
        job->thread_why = reserved > 0 ? "" : why;
        app_world_stage_say(app, &verdict, "start", reserved > 0);
    }
    if( reserved > 0 )
    {
        client = TaskWorker_Threaded_WorldRebuild_Create(app, reserved);
        ToriRS_TaskJob_Start(&job->job, &app->background_runner, client);
        WorldRebuildJob_ClientStarted(job, client);
    }
    else
    {
        client = app_world_job_inline_gather(app);
        ToriRS_TaskJob_Start(&job->job, &app->background_runner, client);
        WorldRebuildJob_GatherStarted(job, client);
    }
    app->rebuild_window.job_start_cycle = app->world ? app->world->cycle : 0;
    app->rebuild_window.swap = 0;
    app->rebuild_window.packets = 0;
    app->rebuild_window.pump_waits = 0;
    app_rebuild_rig_job_started(app, zone_x, zone_z);
    /* While the window is translated (App_SceneFrame), the old World judges
     * the local player's scene-edge band in the scene the server addresses. */
    {
        struct RS_SceneFrame frame;

        App_SceneFrame(app, WORLDVIEW_ROOT, &frame);
        if( frame.translate && app->world )
        {
            app->world->window_dx = RS_SceneFrame_DeltaX(&frame);
            app->world->window_dz = RS_SceneFrame_DeltaZ(&frame);
            /* The first job of a window marks which effects are the old
             * scene's (World_ShiftEffectsSince); a restarted one keeps it. */
            if( !app->world->window_open )
            {
                app->world->window_open = 1;
                app->world->window_effect_mark = app->world->effect_serial;
                app_world_window_reset(app);
            }
            /* The cutscene camera's rebase, where a blocking rebuild does it:
             * before any packet behind the REBUILD. */
            CamScript_Rebase(&app->cam_script);
        }
    }
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: start zone=%d,%d squares=%d instance=%d cycle=%llu\n",
            zone_x,
            zone_z,
            chunk_count,
            job->have_zones,
            (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
}

/*
 * TORIRS_WORLD_JOB_REPEAT=<n>: right after each of the first n commits, start
 * the same rebuild again as a fresh job -- a second REBUILD landing the frame
 * after a commit, which the recordings never put closer than 16 ticks. It is
 * acknowledged (MAP_BUILD_COMPLETE) like a server one; a replay ignores the
 * ack. Diagnostics.
 */
static void
app_world_job_repeat_requested(struct App* app)
{
    static long remaining = -2;
    static int repeating;
    struct WorldRebuildJob* job = &app->world_job;
    int chunks[sizeof(job->chunks) / sizeof(job->chunks[0])];
    int32_t zones[sizeof(job->zones) / sizeof(job->zones[0])];

    if( remaining == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_REPEAT");
        remaining = value && value[0] ? strtol(value, NULL, 0) : 0;
    }
    /* A repeat's own commit does not repeat again. */
    if( repeating )
    {
        repeating = 0;
        return;
    }
    if( remaining <= 0 )
        return;
    remaining--;
    repeating = 1;
    memcpy(chunks, job->chunks, sizeof(chunks));
    memcpy(zones, job->zones, sizeof(zones));
    WorldLoadState_BeginRepeat(&app->world_load);
    app_rebuild_frames_open(app, 1);
    TORIRS_REPORT("world_job: TORIRS_WORLD_JOB_REPEAT zone=%d,%d again, right after its commit\n",
        job->zone_x, job->zone_z);
    App_WorldJobStart(app, chunks, job->chunk_count, job->zone_x, job->zone_z, job->have_zones ? zones : NULL);
}

/*
 * Put the new scene in and do everything the blocking flow does after its
 * await, in the same order (task_gameproto_exec.c's REBUILD branch): the
 * staging scene swapped in whole (WorldBuilder_HotSwap) -- or, when it could
 * not be staged, the build in place -- then the entity shift and
 * App_WorldLoadFinish.
 */
static void
app_world_job_commit(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;
    struct Worldview* root;
    int had_world;
    int prev_base_x;
    int prev_base_z;
    int swapped;
    int varps_moved = 0;
    int varps_replaced = 0;
    uint64_t t_commit;
    uint64_t t_swapped;
    uint64_t t_shifted;
    uint64_t t_finished;
    uint64_t t_varps;
    uint64_t t_done;

    assert(WorldRebuildJob_TasksDone(job));
    assert(WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE);
    assert(!job->client);
    assert(!job->stage_task);
    app_rebuild_rig_before_commit(app);
    job->gather = NULL;
    root = WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT);
    swapped = !job->stage_crowded;
    /* What the window did while the job was out: packets executed onto the
     * old scene, and how often the pump stopped for a full window (the one
     * wait left, App_WorldWindowFull) -- and why the swap happened when it
     * did (app_world_job_swap_now). */
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "world_job_commit",
        "{\"zone_x\":%d,\"zone_z\":%d,\"swapped\":%d,\"swap\":\"%s\",\"prep_frames\":%d,\"packets\":%d,"
        "\"pump_waits\":%d}",
        job->zone_x,
        job->zone_z,
        swapped ? 1 : 0,
        WorldRebuildJob_SwapName((enum WorldRebuildSwap)app->rebuild_window.swap),
        job->prep_frames,
        app->rebuild_window.packets,
        app->rebuild_window.pump_waits);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: window zone=%d,%d swap=%s prep_frames=%d packets=%d pump_waits=%d\n",
            job->zone_x,
            job->zone_z,
            WorldRebuildJob_SwapName((enum WorldRebuildSwap)app->rebuild_window.swap),
            job->prep_frames,
            app->rebuild_window.packets,
            app->rebuild_window.pump_waits);
    assert(!swapped || (job->stage_builder && !WorldBuilder_BuildActive(job->stage_builder)));

    /* The plugins' copy of the grid goes with the scene it describes, so a
     * frame of the old scene never shows it beside the new grid. */
    RS_RebuildRegion_KeepInstance(
        &app->rebuild_region, job->have_zones ? job->zones : NULL, job->zone_x, job->zone_z);

    /* The entity-shift source, as the packet task captures it. Nothing can
     * have moved the base since the packet: the pump has popped nothing. */
    had_world = WorldLoadState_Active(&app->world_load) && app->world && root->world->load_complete;
    prev_base_x = had_world ? root->world->_base_tile_x : 0;
    prev_base_z = had_world ? root->world->_base_tile_z : 0;

    /* The C2 drain rule (World_ResetSceneAlloc asserts the queue is empty,
     * and so does the swap). The old scene went on simulating while the job
     * ran, and what it removed since the packet is drained here. */
    App_WorldDrainEntityRemovedFor(app, root->world);

    t_commit = TaskRunner_Now(&app->background_runner);
    if( swapped )
    {
        WorldBuilder_HotSwap(root->builder, job->stage_builder);
        App_ClientTriggersSwapped(job->t_begin_us);
    }
    else
    {
        /* Built in place, as phase B did: against the live varps, now. */
        if( job->stage_builder )
            app_world_job_stage_free(app);
        App_WorldBuildPrepare(app, root->builder);
        WorldLoad_Build(
            root->builder,
            job->chunks,
            job->chunk_count,
            job->zone_x,
            job->zone_z,
            app_world_job_scene_size(app),
            job->have_zones ? job->zones : NULL);
    }
    t_swapped = TaskRunner_Now(&app->background_runner);

    if( had_world && root->world->load_complete )
        App_WorldRebuildShift(
            app,
            root->world->_base_tile_x - prev_base_x,
            root->world->_base_tile_z - prev_base_z);
    t_shifted = TaskRunner_Now(&app->background_runner);
    RebuildFrameStats_SetCommit(
        &app->rebuild_frames,
        (double)(t_swapped - t_commit) / 1000.0,
        (double)(t_swapped - t_commit) / 1000.0,
        (double)(t_shifted - t_swapped) / 1000.0);
    /* Lands the world load, unblanking what a stalled promotion blanked; the
     * loc sequences it binds late run on the REBUILD's clock. */
    app->rebuild_window.commit_seq_lag = app->world ? app->world->cycle - app->rebuild_window.job_start_cycle : 0;
    App_WorldLoadFinish(app);
    app->rebuild_window.commit_seq_lag = 0;
    /* The LOC_ANIMs the window showed, on the new scene's locs. */
    app_world_window_loc_anims_carry(app);
    t_finished = TaskRunner_Now(&app->background_runner);
    /* After the finish, where a varp written after a build in place would
     * land: its re-place runs behind the standing loc changes'. */
    if( swapped )
        varps_moved = app_world_job_varps_reresolve(app, &varps_replaced);
    t_varps = TaskRunner_Now(&app->background_runner);
    /* Both scenes are resident here, the most this rebuild held: what the
     * stage cost the tracked heap since the job's start, for the next
     * decision's estimate (WorldRebuildStageCost) and the summary. */
    job->heap_both = app_world_heap_tracked();
    /* The old scene (the swap left it on the staging side) and everything
     * that kept the job's own: one scene resident from here on -- its World
     * and builder freed over the next two frames. */
    if( swapped )
        app_world_job_stage_retire(app);
    else
        app_world_job_stage_free(app);
    /* The new scene's size: one walk of the scene's elements, asked once
     * (each asking was 0.3-0.6 ms of the commit frame on a desktop). */
    if( swapped || (!job->have_zones && job->zone_x >= 0) )
    {
        int const elements = ToriDraw_ScenePoolCount(app->scene, TORIDRAW_SCENE_POOL_STATIC);

        if( swapped )
            WorldRebuildJob_StageCostNote(&s_stage_cost, job->heap_at_start, job->heap_both, elements);
        /* Its size, for the next visit's plan (app_world_stage_estimate). */
        if( !job->have_zones && job->zone_x >= 0 )
            app_world_size_note(job->zone_x, job->zone_z, elements);
    }
    t_done = TaskRunner_Now(&app->background_runner);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: commit finish load_finish=%.2fms varps=%.2fms stage_free=%.2fms\n",
            (double)(t_finished - t_shifted) / 1000.0, (double)(t_varps - t_finished) / 1000.0,
            (double)(t_done - t_varps) / 1000.0);
    RebuildFrameStats_SetTail(
        &app->rebuild_frames, (double)(t_done - t_swapped) / 1000.0, (double)(t_done - t_shifted) / 1000.0);
    if( TaskRunner_ContractTrace() )
        TORI_TELEM_LINE(QUEUE_CONTRACT,
            "queue_contract: trace world_job commit zone=%d,%d frames=%d committed=%d slices floor=%d slack=%d "
            "(the job's own finish: promoted=%d)\n",
            job->zone_x,
            job->zone_z,
            g_job_tally.frames,
            g_job_tally.committed,
            g_job_tally.floor_slices,
            g_job_tally.slack_slices,
            job->job.promoted);
    App_ContinuationTraceGatherCommitted(app);
    g_job_tally.frames = 0;
    g_job_tally.committed = 0;
    g_job_tally.floor_slices = 0;
    g_job_tally.slack_slices = 0;
    WorldRebuildJob_Committed(job);

    if( WorldBuilder_TimingOn() )
    {
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: timeline zone=%d,%d impl=%s blocks=%llu tasks_done@%.1f prepared@%.1f commit@%.1f "
            "whole@%.1f\n",
            job->zone_x,
            job->zone_z,
            job->threaded ? "threaded" : "inline",
            (unsigned long long)(TaskWorker_Threaded_BlocksMade() - g_job_blocks_at_start),
            g_job_done_seen_us ? (double)(int64_t)(g_job_done_seen_us - job->t_begin_us) / 1000.0 : -1.0,
            g_job_prepared_seen_us ? (double)(int64_t)(g_job_prepared_seen_us - job->t_begin_us) / 1000.0 : -1.0,
            (double)(int64_t)(t_commit - job->t_begin_us) / 1000.0,
            (double)(int64_t)(t_done - job->t_begin_us) / 1000.0);
        g_job_done_seen_us = 0;
        g_job_prepared_seen_us = 0;
    }
    app_slice_report(app);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: commit zone=%d,%d wall=%.1fms gather=%.1fms slices=%d slice_sum=%.1fms "
            "slice_max=%.2fms promoted=%d mode=%s build_slices=%d build_units=%d "
            "build_slice_max=%.2fms build_slice_sum=%.1fms swap=%.2fms shift=%.2fms finish=%.2fms "
            "varps_moved=%d replaced=%d trims_held=%d resumes=%d chunks=%d locs=%d models=%d textures=%d seqs=%d "
            "prep_frames=%d staged=%d\n",
            job->zone_x,
            job->zone_z,
            (double)(t_done - job->t_begin_us) / 1000.0,
            job->report.done ? job->report.t_assets_ms - job->report.t_start_ms : -1.0,
            job->slices,
            (double)job->slice_us_sum / 1000.0,
            (double)job->slice_us_max / 1000.0,
            job->job.promoted,
            swapped ? "swap" : "in_place",
            job->build_slices,
            job->build_units,
            (double)job->build_slice_us_max / 1000.0,
            (double)job->build_slice_us_sum / 1000.0,
            app->rebuild_frames.swap_ms,
            app->rebuild_frames.shift_ms,
            app->rebuild_frames.finish_ms,
            varps_moved,
            varps_replaced,
            app->provider->trims_held,
            job->report.resumes,
            job->report.chunk_count,
            job->report.locs,
            job->report.models,
            job->report.textures,
            job->report.seqs,
            job->prep_frames,
            ToriDraw_SceneStageSupported(app->scene));
    /*
     * What the world now drawn holds, said once a rebuild: a threaded swap
     * once committed a world with a black minimap (minimap_ground 0) and no
     * scenery a click could pick (scenery_pickable 0) for every frame after
     * it, and nothing said so (logs/taskq/painter_nocopy/WEB_MINIMAP_BLACK.md).
     * stderr, and the page's black box as world_swap.
     */
    if( TORI_TELEM_ON(WORLD_SWAP) )
    {
        struct World_SceneSummary sum;

        World_SceneSummaryOf(app->world, &sum);
        sum.scenery_pickable = SceneryElement_PickableCount(app->world);
        TORI_TELEM_LINE(
            WORLD_SWAP,
            "world_swap: zone=%d,%d impl=%s mode=%s scenery=%d pickable=%d interactive=%d terrain=%d "
            "minimap_ground=%d minimap_underlay=%d minimap_walls=%d minimap_locs=%d mapfuncs=%d mapscenes=%d "
            "sounds=%d sums=%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
            job->zone_x, job->zone_z, job->threaded ? "threaded" : "inline", swapped ? "swap" : "in_place",
            sum.scenery, sum.scenery_pickable, sum.scenery_interactive, sum.terrain, sum.minimap_ground,
            sum.minimap_underlay, sum.minimap_walls, sum.minimap_locs, sum.mapfuncs, sum.mapscenes, sum.area_sounds,
            sum.sum_scenery, sum.sum_heights, sum.sum_collision, sum.sum_tile_flags, sum.sum_obj_raise, sum.sum_minimap,
            sum.sum_icons);
        TORI_TELEM_EVENT(
            WORLD_SWAP,
            "world_swap",
            "{\"zone\":\"%d,%d\",\"threaded\":%d,\"swapped\":%d,\"scenery\":%d,\"pickable\":%d,"
            "\"interactive\":%d,\"minimap_ground\":%d,\"minimap_underlay\":%d,\"minimap_walls\":%d,"
            "\"sum_minimap\":\"%08x\",\"sum_scenery\":\"%08x\"}",
            job->zone_x, job->zone_z, job->threaded ? 1 : 0, swapped ? 1 : 0, sum.scenery, sum.scenery_pickable,
            sum.scenery_interactive, sum.minimap_ground, sum.minimap_underlay, sum.minimap_walls, sum.sum_minimap,
            sum.sum_scenery);
    }
    g_app_commit_this_frame = 1;
    /* The rebuild of the root view has finished, its finish included. */
    app_world_job_end(app, 1);
    app_rebuild_rig_ended(app, 1);
    /* What the window held for the new scene applies now, in arrival order,
     * before the pump pops the next packet (they waited on the view's built
     * trigger, which the end above fired). The one landing inside a turn: the
     * packets it applies are this turn's own. */
    App_ZoneHeldFinishRoot(app);
    app_world_job_repeat_requested(app);
}

/*
 * THE SWAP'S WAIT. The job is built (its tasks have ended: the staging scene is
 * whole and every zone of it is sent to the renderer); the swap now waits for
 * the renderer to have all of it baked and on the GPU
 * (ToriDraw_SceneStagePrepared), so the new scene is drawn whole on the
 * frame it lands and nothing is written into a buffer a frame draws from
 * (core/trspk_bake.h).
 *
 * The wait holds NOTHING. App_WorldJobPoll answers "not committed" and the
 * pump pops on: the packets behind the REBUILD execute onto the old scene
 * through the scene frame, exactly as while the job was building. It delays
 * only the swap, and it ends at once when the swap must happen now:
 *
 *   window   the window is full or the local player walked off the old scene
 *            (App_WorldWindowFull) -- the old scene cannot show what comes,
 *            and the pump waits for the swap;
 *   rig      the rig's framed window has run its frames (`forced`).
 *
 * No clock ends it (NO DEADLINE, above).
 *
 * A stage swapped unprepared takes the REPLACE PATH: nothing of the new world
 * is drawn ("Loading - please wait.") until it is whole and up. Since the pump
 * holds nothing a wait costs the player no packet, while a swap before the
 * renderer is ready costs the loading box. A renderer that does not stage
 * (Soft3D: ToriDraw_SceneStageSupported), a build in place (crowded, or
 * refused for memory) or a stage the renderer forgot has nothing to wait for.
 * A renderer that stages without prebaking (caps.stage_prebake false) says
 * "prepared" as soon as every zone has arrived (trspk_bake_step).
 */

static enum WorldRebuildSwap
app_world_job_swap_now(
    struct App* app,
    int forced)
{
    struct WorldRebuildJob* job = &app->world_job;

    assert(WorldRebuildJob_TasksDone(job));
    if( WorldBuilder_TimingOn() )
    {
        uint64_t const now = TaskRunner_Now(&app->background_runner);

        if( !g_job_done_seen_us )
            g_job_done_seen_us = now;
        if( !g_job_prepared_seen_us && ToriDraw_SceneStageOpen(app->scene) &&
            ToriDraw_SceneStagePrepared(app->scene) )
            g_job_prepared_seen_us = now;
    }
    return WorldRebuildJob_SwapWhen(
        !job->stage_crowded && ToriDraw_SceneStageOpen(app->scene),
        ToriDraw_SceneStagePrepared(app->scene),
        forced,
        App_WorldWindowFull(app));
}

/* Commit if the swap may happen now (app_world_job_swap_now). 1: committed. */
static int
app_world_job_commit_when_ready(
    struct App* app,
    int forced)
{
    enum WorldRebuildSwap const swap = app_world_job_swap_now(app, forced);
    struct WorldRebuildJob const* job = &app->world_job;

    if( swap == WORLD_REBUILD_SWAP_WAIT )
    {
        /* The staged World is whole and nothing writes it before the swap:
         * its minimap is baked now, in a frame that only waits, rather than
         * in the commit's (app_world_load.c, THE PREBAKE). */
        if( !job->stage_crowded && job->stage_world && job->stage_builder &&
            !WorldBuilder_BuildActive(job->stage_builder) )
        {
            App_WorldMapPrebake(app, job->stage_world);
            /* And its scenery's tile index, which the swap carries over: the
             * commit's carried-over loc changes and the next ones look up
             * by tile (World_SceneryFindAt). */
            World_SceneryTilesPrepare(job->stage_world);
            /* And which of its locs have a LOC_ADD script (a slice a
             * frame), so the commit's finish fires only those. */
            App_ClientTriggersPrepare(app, job->stage_world, job->t_begin_us);
        }
        return 0;
    }
    app->rebuild_window.swap = (int)swap;
    if( swap >= WORLD_REBUILD_SWAP_FORCED_RIG )
        TORIRS_LOG(
            "world_job: zone %d,%d swapped before the renderer had it (%s): the replace path\n",
            app->world_job.zone_x,
            app->world_job.zone_z,
            WorldRebuildJob_SwapName(swap));
    app_world_job_commit(app);
    return 1;
}

/*
 * TORIRS_WORLD_JOB_WINDOW_FRAMES (app_rebuild_rig.c): the window measured in
 * frames. The job's own tasks are finished here, unsliced, at its first poll
 * (App_TaskJobFinish) -- a frame-locked full window's path below, taken at
 * once -- so nothing about
 * the window depends on the wall clock; the commit waits until the window's
 * frames have run.
 */
static int
app_world_job_poll_framed(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    for( int pass = 0; !app_world_job_advance(app); pass++ )
    {
        /* Two passes finish a desktop job (gather, then the build). One
         * that is still waiting after many waits on reads only the platform
         * answers, and the framed window cannot be made of those. */
        if( pass >= 16 )
            return 0;
        (void)WorldRebuildJob_Promote(job);
        if( app_world_job_on_thread(app) )
            app_world_job_off_thread(app);
        app_background_entry_check(app, 1);
        /* Its own tasks only, as a full window's path finishes them: the
         * deferred queue's other work (continuations, saves) keeps its turn
         * in the frame's deferred pass. */
        App_TaskJobFinish(app, &job->job);
    }
    /* A full window (App_WorldWindowFull) commits now, as in a normal run;
     * so does the window's last frame, prepared or not (the replace path). */
    if( !App_WorldWindowFull(app) &&
        FrameClockSerial_RunOnce(&app->frame_clock.serial) - app_rebuild_rig_window_start() <
            (uint64_t)app_rebuild_rig_window_frames() )
        return 0;
    return app_world_job_commit_when_ready(app, 1);
}

int
App_WorldJobPoll(struct App* app)
{
    struct WorldRebuildJob* job;

    assert(app);
    job = &app->world_job;
    if( !WorldRebuildJob_Pending(job) )
        return 1;
    if( app_rebuild_rig_window_frames() >= 0 )
        return app_world_job_poll_framed(app);
    if( !app_world_job_advance(app) )
    {
        uint64_t const now = TaskRunner_Now(&app->background_runner);
        uint64_t t_after;

        /* It goes on in the frames' floor passes however long it takes (NO
         * DEADLINE): in real time in slices, a full window's boosted
         * (app_world_job_boosted); frame locked, each pass to a standstill. */
        if( !App_FrameLocked(app) )
            return 0;
        /* Frame locked, its window full: the pump waits on it, so it is
         * finished here, before the pump's next pop, rather than at the
         * frame's floor (no clock decides that: the packets that filled the
         * window do). */
        if( !App_WorldWindowFull(app) )
            return 0;
        /* On a worker thread (a party host that locked mid-job): the full
         * window would hold the pump behind the thread, so it comes back
         * here. */
        if( app_world_job_on_thread(app) )
        {
            TORIRS_LOG(
                "world_job: zone %d,%d: the window is full while the worker builds; going inline\n",
                job->zone_x,
                job->zone_z);
            app_world_job_off_thread(app);
        }
        /*
         * Finish it here, in this pump, with no limit -- the rest of the
         * gather and the whole staging build. On the desktop every read is
         * answered as it is asked for, so this runs to the end.
         */
        if( WorldRebuildJob_Promote(job) )
            TORIRS_LOG(
                "world_job: zone %d,%d not %s when its window filled; finishing it now\n",
                job->zone_x,
                job->zone_z,
                WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER ? "gathered" : "built");
        /* The owner finishing its own job: the one place the background
         * queue is stepped from inside the packet pump, and it says so. */
        app_background_entry_check(app, 1);
        App_TaskJobFinish(app, &job->job);
        /* Inline: the gather finished begins the staging build, finished
         * too; a threaded one abandoned begins the inline gather first. */
        for( int more = 0; more < 2 && app_world_job_advance(app) == 0 && WorldRebuildJob_TasksDone(job) == 0; more++ )
            App_TaskJobFinish(app, &job->job);
        t_after = TaskRunner_Now(&app->background_runner);
        WorldRebuildJob_NoteSlice(job, t_after - now, 0);
        if( !app_world_job_advance(app) )
        {
            /*
             * Waiting on reads only the platform can answer (JS5, the
             * browser): spinning here would answer nothing. Say what a
             * blocking rebuild says while it waits -- the viewport's
             * "Loading - please wait." -- and come back next pump.
             */
            if( WorldRebuildJob_Stall(job) )
            {
                WorldLoadState_Stall(&app->world_load);
                RedrawRequest_Raise(&app->redraw_request);
            }
            return 0;
        }
    }
    /* Built: the swap's wait (it holds nothing). */
    return app_world_job_commit_when_ready(app, 0);
}

static void
app_world_job_cancel(
    struct App* app,
    char const* why,
    int restart);

void
App_WorldJobSupersede(struct App* app)
{
    assert(app);
    app_world_job_cancel(app, "superseded by a new REBUILD", 1);
}

void
App_WorldJobCancel(
    struct App* app,
    char const* why)
{
    assert(app);
    app_world_job_cancel(app, why, 0);
}

/* Cancel the pending job. `restart`: a REBUILD replaces it at once, and the
 * window it opened stays open (World::window_open); otherwise the window
 * closes with it. */
static void
app_world_job_cancel(
    struct App* app,
    char const* why,
    int restart)
{
    struct WorldRebuildJob* job;

    assert(app);
    assert(why);
    job = &app->world_job;
    if( !WorldRebuildJob_Pending(job) )
        return;
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "world_job_cancel",
        "{\"why\":\"%s\",\"phase\":%d,\"zone_x\":%d,\"zone_z\":%d}",
        why,
        (int)job->phase,
        job->zone_x,
        job->zone_z);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, 
        "world_job: zone %d,%d cancelling in the %s phase (%s)\n",
        job->zone_x,
        job->zone_z,
        WorldRebuildJob_TasksDone(job)
            ? "built, awaiting its commit"
            : (WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER ? "gather" : "staging build"),
        why);
    if( !WorldRebuildJob_TasksDone(job) )
    {
        /* The client owns no read of its own (its loads are siblings', its
         * worker half is spoken to through its conversation, which its free
         * closes); the queue may unlink it at any yield, which ends the job
         * it is counted on. */
        if( job->client )
        {
            ToriRS_TaskQueue_Remove(app->background_runner.queue, job->client);
            assert(!job->client);
        }
        else if( WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER )
        {
            /* The inline implementation's gather (live v3's cancel). */
            assert(job->gather);
            TaskWorldLoad_Cancel(app->background_runner.queue, job->gather);
        }
        else
        {
            assert(job->stage_task);
            ToriRS_TaskQueue_Remove(app->background_runner.queue, job->stage_task);
            assert(!job->stage_task);
        }
    }
    assert(WorldRebuildJob_TasksDone(job));
    if( WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE && WorldBuilder_TimingOn() && job->stage_builder )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: cancel mid-build zone=%d,%d units=%d staged_elements=%d live_elements=%d\n",
            job->zone_x,
            job->zone_z,
            job->build_units,
            ToriDraw_ScenePoolCount(app->scene, job->stage_builder->static_pool),
            ToriDraw_SceneElementLiveCount(app->scene));
    /* The half-built scene goes, abort and elements and all. */
    app_world_job_stage_free(app);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "world_job: cancelled live_elements=%d\n", ToriDraw_SceneElementLiveCount(app->scene));
    /* Idle, with no tick suspended: the tick ends with the session (or is
     * superseded by the load replacing this scene); nothing of it is left to
     * latch. Nothing was built, so nothing is acknowledged; and the zone the
     * job was for was never the scene's, so a REBUILD naming it again must not
     * be skipped as the same zone. */
    WorldLoadState_Cancel(&app->world_load, WorldRebuildJob_Cancelled(job));
    app_world_job_end(app, 0);
    app_rebuild_rig_ended(app, 0);
    RS_RebuildRegion_ForgetCentre(&app->rebuild_region);
    if( !restart && app->world )
        app->world->window_open = 0;
    if( !restart )
        app_world_window_reset(app);
    RebuildFrameStats_Drop(&app->rebuild_frames);
    RedrawRequest_Raise(&app->redraw_request);
    TORIRS_LOG("world_job: zone %d,%d cancelled (%s)\n", job->zone_x, job->zone_z, why);
}

/*
 * TORIRS_WORLD_JOB_DROP_AT=<n>: sever the session after the first slice of the
 * n-th background rebuild, while it is still out -- the headless way to put a
 * teardown in the middle of a job, which a wall-clock drop (TORIRS_NET_DROP_MS)
 * only hits by luck. The session ends by the route a lost link takes
 * (app_net_lost), so the job is cancelled by the same call every real teardown
 * makes. Fires once. TORIRS_WORLD_JOB_DROP_PHASE=build waits for the staging
 * build to be under way (at least TORIRS_WORLD_JOB_DROP_UNITS units, default
 * 10) instead of the first slice of the gather.
 */
/*
 * TORIRS_WORLD_JOB_SUPERSEDE_AT=<n>: the n-th background job is superseded by
 * a REBUILD of the same zone, forced, as task_gameproto_exec.c's REBUILD arm
 * does to a pending job -- once its client has the BUILT reply and is asking
 * for parts, the conversation mid-flight (on a worker thread when there is
 * one). The cancel closes it (the worker's reply is dropped, its half told to
 * close) and the new job starts a conversation of its own. Once.
 * Diagnostics.
 */
static void
app_world_job_supersede_requested(struct App* app)
{
    static long at = -2;
    struct WorldRebuildJob* job = &app->world_job;
    struct TaskWorker_Threaded_WorldRebuild const* client;
    int chunks[sizeof(job->chunks) / sizeof(job->chunks[0])];
    int32_t zones[sizeof(job->zones) / sizeof(job->zones[0])];
    int chunk_count;
    int zone_x;
    int zone_z;
    int have_zones;

    if( at == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_SUPERSEDE_AT");
        at = value && value[0] ? strtol(value, NULL, 0) : -1;
    }
    if( at <= 0 || !job->client )
        return;
    client = (struct TaskWorker_Threaded_WorldRebuild const*)job->client;
    if( client->serial != at || client->t_built_us == 0 || client->t_read_us != 0 )
        return;
    at = -1;
    memcpy(chunks, job->chunks, sizeof(chunks));
    memcpy(zones, job->zones, sizeof(zones));
    chunk_count = job->chunk_count;
    zone_x = job->zone_x;
    zone_z = job->zone_z;
    have_zones = job->have_zones;
    TORIRS_REPORT(
        "world_job: TORIRS_WORLD_JOB_SUPERSEDE_AT a REBUILD supersedes job %ld mid-conversation (placement %s, part "
        "%d of %d)\n",
        client->serial,
        client->worker.impl == TASKWORKER_IMPL_THREADED ? "thread" : "inline",
        client->part,
        client->built.part_count);
    App_WorldJobSupersede(app);
    if( App_WorldRebuildBegin(app, zone_x, zone_z, 1, App_WorldJobWanted(app)) && App_WorldJobWanted(app) )
        App_WorldJobStart(app, chunks, chunk_count, zone_x, zone_z, have_zones ? zones : NULL);
}

static void
app_world_job_drop_requested(struct App* app)
{
    static long drop_at = -2;
    static int drop_in_build;
    static long drop_units;
    static long jobs_seen;
    static uint64_t last_begin_us;

    assert(app);
    if( drop_at == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_DROP_AT");
        char const* phase = getenv("TORIRS_WORLD_JOB_DROP_PHASE");
        char const* units = getenv("TORIRS_WORLD_JOB_DROP_UNITS");
        drop_at = value && value[0] ? strtol(value, NULL, 0) : -1;
        drop_in_build = phase && strcmp(phase, "build") == 0;
        drop_units = units && units[0] ? strtol(units, NULL, 0) : 10;
    }
    if( drop_at <= 0 )
        return;
    if( app->world_job.t_begin_us != last_begin_us )
    {
        last_begin_us = app->world_job.t_begin_us;
        jobs_seen++;
    }
    if( jobs_seen != drop_at || WorldRebuildJob_TasksDone(&app->world_job) )
        return;
    if( drop_in_build &&
        (WorldRebuildJob_Phase(&app->world_job) != WORLD_REBUILD_JOB_STAGE || app->world_job.build_units < drop_units) )
        return;
    drop_at = -1;
    {
        int queued = 0;
        for( struct ToriRS_Task const* task = app->background_runner.queue->head; task; task = task->next )
            queued++;
        TORIRS_REPORT(
            "world_job: TORIRS_WORLD_JOB_DROP_AT severing the session mid-%s (job %ld, %d "
            "slice(s), %d build unit(s), %d task(s) queued)\n",
            WorldRebuildJob_Phase(&app->world_job) == WORLD_REBUILD_JOB_STAGE ? "build" : "gather",
            jobs_seen,
            app->world_job.slices,
            app->world_job.build_units,
            queued);
    }
    app_net_lost(app, "TORIRS_WORLD_JOB_DROP_AT");
}


/*
 * A frame of a translated window: when the local player has left the old
 * scene entirely (a teleport parks it, rs_entity_apply.c), the old scene has
 * nothing of where the player is -- the viewport shows "Loading - please
 * wait." until the swap lands the load (App_WorldLoadFinish), as a blocking
 * rebuild does; the camera holds (app_camera.c).
 */
static void
app_world_job_window_frame(struct App* app)
{
    struct WorldEntity_Player const* player;
    int world_idx;

    if( !app->world || (app->world->window_dx == 0 && app->world->window_dz == 0) )
        return;
    if( WorldLoadState_Inflight(&app->world_load) )
        return;
    if( !RS_EntitySync_FindPlayer(
            &app->esync, app->esync.local_pid >= 0 ? app->esync.local_pid : 2047, &world_idx, NULL) )
        return;
    player = World_EntityPoolGet(&app->world->entities.player, world_idx);
    if( !player || !player->view_placement.parked )
        return;
    WorldLoadState_Stall(&app->world_load);
    RedrawRequest_Raise(&app->redraw_request);
}

void
app_world_job_contract_frame(
    struct App* app,
    int committed)
{
    assert(app);
    if( !WorldRebuildJob_Pending(&app->world_job) )
        return;
    app_world_job_window_frame(app);
    /* A frame of the swap's wait for the renderer (app_world_job_swap_now). */
    if( WorldRebuildJob_TasksDone(&app->world_job) && WorldRebuildJob_Phase(&app->world_job) == WORLD_REBUILD_JOB_STAGE &&
        ToriDraw_SceneStageOpen(app->scene) && !app->world_job.stage_crowded )
        WorldRebuildJob_NotePrepFrame(&app->world_job);
    g_job_tally.frames++;
    if( committed )
        g_job_tally.committed++;
}

void
App_RunBackground(
    struct App* app,
    uint64_t deadline_us)
{
    struct WorldRebuildJob* job;
    uint64_t t0;
    uint64_t t1;
    int building;

    assert(app);
    /* The common case, every frame: nothing queued, nothing read. */
    if( !app->background_runner.queue->head )
        return;
    app_background_entry_check(app, 0);
    t0 = TaskRunner_Now(&app->background_runner);
    /* A slice already over still gets its pump: every task on the queue is
     * stepped once whatever the clock says (the pump guarantee), so the
     * background queue moves on a frame that missed its deadline. */
    if( deadline_us <= t0 )
        deadline_us = t0 + 1;
    job = &app->world_job;
    building = WorldRebuildJob_Pending(job) && WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE;
    app->background_runner.ledger = App_FrameLocked(app) ? NULL : &app->ledger;
    (void)TaskRunner_RunUntil(&app->background_runner, deadline_us);
    /* A gather that ended in this slice hands the rest of it to the build. */
    if( WorldRebuildJob_Pending(job) && WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER &&
        !app_world_job_advance(app) && WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE &&
        TaskRunner_Now(&app->background_runner) < deadline_us )
    {
        building = 1;
        (void)TaskRunner_RunUntil(&app->background_runner, deadline_us);
    }
    app->background_runner.ledger = NULL;
    t1 = TaskRunner_Now(&app->background_runner);
    if( WorldRebuildJob_Pending(job) )
    {
        if( g_job_tally.in_floor )
            g_job_tally.floor_slices++;
        else
            g_job_tally.slack_slices++;
        WorldRebuildJob_NoteSlice(job, t1 - t0, building);
        app_world_job_drop_requested(app);
        app_world_job_supersede_requested(app);
    }
}

/* TORIRS_QUEUE_CONTRACT_TRACE: the longest single step the background queue
 * has run, each time it grows -- one step is the unit by which a background
 * pump can overrun its slice, since every task gets one whatever the clock
 * says. */
static void
app_background_step_report(struct App* app)
{
    static uint64_t reported_us;
    static uint64_t reported_unit_us;
    uint64_t step_us;
    uint64_t unit_us;
    char const* name;

    assert(app);
    if( !TaskRunner_ContractTrace() )
        return;
    /* Both are 0 without TASK_PROFILING, so nothing is printed. */
    step_us = TaskProf_LongestStepUs(&app->background_runner);
    if( step_us > reported_us )
    {
        reported_us = step_us;
        name = TaskProf_LongestStepName(&app->background_runner);
        TORI_TELEM_LINE(QUEUE_CONTRACT,
            "queue_contract: trace background longest step %.2f ms (%s)\n",
            (double)reported_us / 1000.0,
            name[0] ? name : "(unnamed)");
    }
    /* A step runs for as long as its units are granted, so its length is the
     * frame's room. The UNIT is what can overrun it: the work between two
     * asks (TaskRunnerProf::unit_limit_us). */
    unit_us = TaskProf_LongestUnitUs(&app->background_runner);
    if( unit_us > reported_unit_us )
    {
        reported_unit_us = unit_us;
        name = TaskProf_LongestUnitName(&app->background_runner);
        TORI_TELEM_LINE(QUEUE_CONTRACT,
            "queue_contract: trace background longest unit %.2f ms (%s)\n",
            (double)reported_unit_us / 1000.0,
            name[0] ? name : "(unnamed)");
    }
}

/* The queue's pump for the frame, `before_picture` or after it. In a
 * frame-locked run it has no limit (APP_BACKGROUND_DEADLINE_NEVER);
 * otherwise the frame's ledger says what of it may run. */
static void
app_slice_background(
    struct App* app,
    int before_picture)
{
    if( !app->background_runner.queue->head )
        return;
    app_contract_note_background_floor();
    g_job_tally.in_floor = before_picture;
    app_deferred_floor_pass(app, APP_BACKGROUND_DEADLINE_NEVER);
    g_job_tally.in_floor = 0;
    app_background_step_report(app);
}

/* A retired world's arena ends once nothing of it can still be freed: the
 * graveyard holds its models until they are. */
static void
app_slice_reap(struct App* app)
{
    if( World_ArenasRetired() > 0 && (!app->scene || app->scene->graveyard_count == 0) )
        World_ArenasReap();
}

/* What a swap left behind, last of all and not in the swap's own frame: the
 * old world a half a frame, then its models. */
static void
app_slice_graveyard(struct App* app)
{
    if( app->slice.commit_frame )
        return;
    if( (g_retired.builder || g_retired.world) && !app->ledger.kind[LEDGER_RETIRE].ran &&
        Ledger_Ask(&app->ledger, LEDGER_RETIRE, 1, 0) )
        app_world_retired_step();
    app_slice_reap(app);
    while( app->scene && app->scene->graveyard_count > 0 &&
           Ledger_Ask(&app->ledger, LEDGER_FREE, APP_GRAVEYARD_MODELS, 0) )
        ToriDraw_SceneGraveyardDrain(app->scene, APP_GRAVEYARD_MODELS);
    Ledger_Done(&app->ledger);
}

/* The landings, the queue, and the landings again: what the queue finished may
 * be what one waited for. A frame-locked run leaves nothing. */
static void
app_slice_queues(
    struct App* app,
    int before_picture)
{
    do
    {
        App_ContinuationsLand(app);
        app_slice_background(app, before_picture);
        App_ContinuationsLand(app);
    } while( App_FrameLocked(app) && TaskRunner_HasReady(&app->background_runner) );
}

void
app_slice_early(struct App* app)
{
    assert(app);
    app_rebuild_rig_walk(app);
    app->slice.commit_frame = g_app_commit_this_frame;
    g_app_commit_this_frame = 0;
    if( App_FrameLocked(app) )
    {
        /* Everything, here, and the old scene whole in the frame after the
         * swap: which models are freed, and so which pool slots a later
         * allocation reuses, must not be the wall clock's choice. */
        app_world_retired_step();
        app_slice_reap(app);
        while( app->scene && app->scene->graveyard_count > 0 )
            ToriDraw_SceneGraveyardDrain(app->scene, APP_GRAVEYARD_MODELS);
    }
    app_slice_queues(app, 1);
}

void
App_RunSliced(struct App* app)
{
    assert(app);
    if( App_FrameLocked(app) )
        return;
    /* Reads the executor holds: the ledger's again, now the picture is out. */
    if( Platform_IO_BudgetHeld(app->frame_runner.px) > 0 )
    {
        int steps = 0;
        int moved = 0;
        (void)app_pump_parallel(app, RS_ClientPhase_Booting(&app->phase), &steps, &moved);
    }
    app_slice_queues(app, 0);
    app_slice_graveyard(app);
}

bool
App_SlicedWaits(struct App const* app)
{
    assert(app);
    return app->background_runner.queue->head || RS_Pending_Working(app->pending) ||
           Platform_IO_BudgetHeld(app->frame_runner.px) > 0 ||
           g_retired.builder || g_retired.world || (app->scene && app->scene->graveyard_count > 0);
}

/* Nothing on the screen to keep smooth: the boot, a world that is not there
 * yet. */
static bool
app_slice_holding(struct App* app)
{
    return !RS_ClientPhase_Ready(&app->phase) || WorldLoadState_Inflight(&app->world_load) ||
           (app->scene && ToriDraw_SceneWorldPending(app->scene));
}

static uint64_t
app_slice_clock(void* ud)
{
    (void)ud;
    return PlatformWindow_TicksUs();
}

void
app_slice_init(struct App* app)
{
    assert(app);
    Ledger_Init(&app->ledger, app_slice_clock, NULL);
    for( int k = LEDGER_FIRST_LATE; k < LEDGER_KIND_COUNT; k++ )
        app->ledger.kind[k].late = true;
    /* The few whose first unit is a large one: a guess on the safe side, for
     * the first world a client builds beside a drawn one. */
    app->ledger.kind[LEDGER_SCENE].first_us = 5000;
    app->ledger.kind[LEDGER_SCAN].first_us = 3000;
    app->ledger.kind[LEDGER_FACES].first_us = 3000;
    app->ledger.clock_step_us = Ledger_MeasureClockStep(&app->ledger);
    /* What a frame may send the GPU, as a rate: 16 MB of a 60 Hz frame. A
     * phone's bus is shared with everything else it draws. */
#if defined(TORIRS_PLATFORM_ANDROID) || defined(__ANDROID__)
    app->ledger.gpu_bytes_per_ms = 480000;
#else
    app->ledger.gpu_bytes_per_ms = 960000;
#endif
}

/* TORIRS_REBUILD_TIMING: what the ledger has learned by a commit, a kind's
 * cost and the frames it has been waiting. */
static void
app_slice_report(struct App const* app)
{
    struct Ledger const* l = &app->ledger;
    char line[512];
    int n;

    if( !WorldBuilder_TimingOn() )
        return;
    n = snprintf(line, sizeof(line), "period=%u reserve=%u own=%.0f squeezed=%u step=%u", l->period_us, l->reserve_us,
        (double)l->own_us, l->squeezed_frames, l->clock_step_us);
    for( int k = 0; k < LEDGER_KIND_COUNT && n < (int)sizeof(line); k++ )
        if( l->kind[k].us_per_amount > 0.0f )
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %s=%.4g/%u", LedgerKindId_Name(k),
                (double)l->kind[k].us_per_amount, (unsigned)l->kind[k].idle_frames);
    TORI_TELEM_LINE(REBUILD_TIMING, "ledger: %s\n", line);
}

void
App_FrameOpen(
    struct App* app,
    uint64_t start_us,
    uint32_t period_us,
    bool display_paced)
{
    assert(app);
    Ledger_SetCounted(&app->ledger, App_FrameLocked(app));
    app->ledger.display_paced = display_paced;
    app->ledger.holding = app_slice_holding(app);
    Ledger_Open(&app->ledger, start_us, period_us);
    app->slice.frame_open = 1;
}

/* --- TORIRS_WORLD_DIGEST: what a rebuild left, comparable across modes ----- */

static uint32_t
app_digest_mix(
    uint32_t hash,
    int value)
{
    /* FNV-1a over the int's bytes: order-sensitive, which is the point --
     * the same packets in the same order fill the pools in the same order. */
    uint32_t v = (uint32_t)value;
    for( int i = 0; i < 4; i++ )
    {
        hash ^= (v >> (i * 8)) & 0xffu;
        hash *= 16777619u;
    }
    return hash;
}

/*
 * One line naming the root world's state: its base, and a count and hash per
 * entity kind over what a rebuild or a packet decides (ids, tiles, shapes).
 * Not what the frame clock decides (draw positions, animation frames), so two
 * runs that applied the same packets at different frames agree once those
 * packets have all been applied. Diagnostics; TORIRS_WORLD_DIGEST=1 (every
 * finished load) and TORIRS_WORLD_DIGEST_EVERY=<server ticks> (the packet
 * pump, as a tick's fence has been applied: keyed by tick, not by frame).
 */
void
app_world_digest_report(
    struct App* app,
    char const* why)
{
    struct World* world;
    struct World_EntityPool const* pool;
    uint32_t h_scenery = 2166136261u;
    uint32_t h_npc = 2166136261u;
    uint32_t h_player = 2166136261u;
    uint32_t h_obj = 2166136261u;
    int n_scenery = 0;
    int n_npc = 0;
    int n_player = 0;
    int n_obj = 0;

    assert(app);
    assert(why);
    world = app->world;
    if( !world || !world->load_complete )
        return;

    pool = &world->entities.scenery;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);
        if( !e )
            continue;
        n_scenery++;
        h_scenery = app_digest_mix(h_scenery, e->loc_id);
        h_scenery = app_digest_mix(h_scenery, e->grid_position.x);
        h_scenery = app_digest_mix(h_scenery, e->grid_position.z);
        h_scenery = app_digest_mix(h_scenery, e->grid_position.level);
        h_scenery = app_digest_mix(h_scenery, e->shape);
        h_scenery = app_digest_mix(h_scenery, e->angle);
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);
        if( !e )
            continue;
        n_npc++;
        h_npc = app_digest_mix(h_npc, e->server_slot);
        h_npc = app_digest_mix(h_npc, e->grid_position.x);
        h_npc = app_digest_mix(h_npc, e->grid_position.z);
        h_npc = app_digest_mix(h_npc, e->grid_position.level);
    }
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);
        if( !e )
            continue;
        n_player++;
        h_player = app_digest_mix(h_player, e->grid_position.x);
        h_player = app_digest_mix(h_player, e->grid_position.z);
        h_player = app_digest_mix(h_player, e->grid_position.level);
    }
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);
        if( !e )
            continue;
        n_obj++;
        h_obj = app_digest_mix(h_obj, e->obj_id);
        h_obj = app_digest_mix(h_obj, e->count);
        h_obj = app_digest_mix(h_obj, e->grid_position.x);
        h_obj = app_digest_mix(h_obj, e->grid_position.z);
    }
    TORIRS_REPORT(
        "world_digest: %s server_tick=%u cycle=%llu base=%d,%d scenery=%d/%08x npc=%d/%08x "
        "player=%d/%08x obj=%d/%08x\n",
        why,
        RS_ServerTick_Serial(&app->server_tick),
        (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
        world->_base_tile_x,
        world->_base_tile_z,
        n_scenery,
        h_scenery,
        n_npc,
        h_npc,
        n_player,
        h_player,
        n_obj,
        h_obj);
}

void
app_world_digest_loaded(struct App* app)
{
    static int on = -1;

    assert(app);
    if( on < 0 )
        on = getenv("TORIRS_WORLD_DIGEST") != NULL;
    if( on )
        app_world_digest_report(app, "loaded");
}

void
app_world_digest_tick(struct App* app)
{
    static long every = -1;

    assert(app);
    if( every < 0 )
    {
        char const* value = getenv("TORIRS_WORLD_DIGEST_EVERY");
        every = value && value[0] ? strtol(value, NULL, 0) : 0;
    }
    if( every > 0 && RS_ServerTick_Serial(&app->server_tick) % (unsigned)every == 0 )
        app_world_digest_report(app, "tick");
}

/* --- TORIRS_REBUILD_TIMING's frame window --------------------------------- */

/* The frames after the window: what the renderer's tail cost them. */
static void
app_rebuild_frames_after_report(struct App* app)
{
    struct RebuildFrameStats const* stats = &app->rebuild_frames;
    char series[REBUILD_FRAME_STATS_AFTER * 8];
    int over8;
    int over16;
    unsigned max_tenths;

    RebuildFrameStats_CountOver(stats->after, stats->after_frames, &over8, &over16, &max_tenths);
    RebuildFrameStats_FormatSeries(stats->after, stats->after_frames, series, sizeof(series));
    TORI_TELEM_LINE(REBUILD_TIMING,
        "rebuild_after: mode=%s zone=%d,%d frames=%d max=%u.%ums over8.3=%d over16.7=%d series=%s\n",
        stats->background ? "background" : "blocking",
        RS_RebuildRegion_CentreX(&app->rebuild_region),
        RS_RebuildRegion_CentreZ(&app->rebuild_region),
        stats->after_frames,
        max_tenths / 10u,
        max_tenths % 10u,
        over8,
        over16,
        series);
}

void
app_rebuild_frames_open(
    struct App* app,
    int background)
{
    assert(app);
    if( !WorldBuilder_TimingOn() )
        return;
    if( RebuildFrameStats_AfterPending(&app->rebuild_frames) )
        app_rebuild_frames_after_report(app);
    RebuildFrameStats_Open(&app->rebuild_frames, background);
}

void
app_rebuild_mark(
    struct App* app,
    char const* name)
{
    assert(app);
    assert(name);
    LongFrame_Mark(name);
    /* Kept through the tail too (rebuild_marks_after). */
    if( !RebuildFrameStats_WantsMark(&app->rebuild_frames) )
        return;
    RebuildFrameStats_Mark(&app->rebuild_frames, name, PlatformWindow_TicksUs());
}

void
app_rebuild_frames_finished(struct App* app)
{
    assert(app);
    RebuildFrameStats_Finished(&app->rebuild_frames);
}

void
app_rebuild_frames_note(
    struct App* app,
    uint64_t frame_us)
{
    struct RebuildFrameStats const* stats;
    int due;

    assert(app);
    /* Windows open only under rebuild timing (app_rebuild_frames_open):
     * with the source off a frame pays this one branch. */
    if( !TORI_TELEM_ON(REBUILD_TIMING) )
        return;
    stats = &app->rebuild_frames;
    due = RebuildFrameStats_Note(&app->rebuild_frames, frame_us);
    /* The frame the rebuild started in, whole: what the platform loop did
     * before App_RunOnce (the net poll, and with it an in-process server's
     * tick), App_RunOnce mark by mark, and what the loop did after it (the
     * draw, audio) up to this note. */
    if( (due & REBUILD_FRAME_STATS_FIRST) && stats->marks > 0 )
    {
        char line[REBUILD_FRAME_STATS_MARKS * 40];
        uint64_t const now_us = PlatformWindow_TicksUs();
        uint64_t const start_us = now_us >= frame_us ? now_us - frame_us : 0;
        uint64_t const first_us = stats->mark_us[0];
        uint64_t const last_us = stats->mark_us[stats->marks - 1];

        RebuildFrameStats_FormatMarks(stats, 0.3, line, sizeof(line));
        TORI_TELEM_LINE(REBUILD_TIMING,
            "rebuild_marks_first: mode=%s zone=%d,%d %.1fms: before RunOnce=%.2f RunOnce=%.2f after RunOnce=%.2f | "
            "RunOnce:%s\n",
            stats->background ? "background" : "blocking",
            RS_RebuildRegion_CentreX(&app->rebuild_region),
            RS_RebuildRegion_CentreZ(&app->rebuild_region),
            (double)frame_us / 1000.0,
            first_us > start_us ? (double)(first_us - start_us) / 1000.0 : 0.0,
            (double)(last_us - first_us) / 1000.0,
            now_us > last_us ? (double)(now_us - last_us) / 1000.0 : 0.0,
            line);
    }
    /* A slow frame in the tail says where its RunOnce went, as the commit
     * frame does (rebuild_marks). */
    if( due & REBUILD_FRAME_STATS_AFTER_SLOW )
    {
        char line[REBUILD_FRAME_STATS_MARKS * 40];

        RebuildFrameStats_FormatMarks(stats, 0.3, line, sizeof(line));
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_marks_after: zone=%d,%d +%d %.1fms RunOnce:%s\n",
            RS_RebuildRegion_CentreX(&app->rebuild_region),
            RS_RebuildRegion_CentreZ(&app->rebuild_region), stats->after_frames,
            (double)frame_us / 1000.0, line);
    }
    if( due & REBUILD_FRAME_STATS_AFTER_DONE )
        app_rebuild_frames_after_report(app);
    if( !(due & REBUILD_FRAME_STATS_CLOSED) )
        return;
    /* The frame that finished the rebuild is the last one counted: for the
     * blocking flow that is usually the only one; for a job it is the commit. */
    TORI_TELEM_LINE(REBUILD_TIMING,
        "rebuild_frames: mode=%s zone=%d,%d frames=%d max=%.2fms last=%.2fms sum=%.2fms "
        "hist(<2,<5,<10,<20,<50,>=50ms)=%d,%d,%d,%d,%d,%d build=%.2fms tail=%.2fms "
        "swap=%.2fms shift=%.2fms finish=%.2fms\n",
        stats->background ? "background" : "blocking",
        RS_RebuildRegion_CentreX(&app->rebuild_region),
        RS_RebuildRegion_CentreZ(&app->rebuild_region),
        stats->frames,
        (double)stats->max_us / 1000.0,
        (double)stats->last_us / 1000.0,
        (double)stats->sum_us / 1000.0,
        stats->hist[0],
        stats->hist[1],
        stats->hist[2],
        stats->hist[3],
        stats->hist[4],
        stats->hist[5],
        stats->build_ms,
        stats->tail_ms,
        stats->swap_ms,
        stats->shift_ms,
        stats->finish_ms);
    {
        char series[REBUILD_FRAME_STATS_SERIES * 8];
        int over8;
        int over16;
        unsigned max_tenths;
        int const n = RebuildFrameStats_SeriesCount(stats);

        RebuildFrameStats_CountOver(stats->series, n, &over8, &over16, &max_tenths);
        RebuildFrameStats_FormatSeries(stats->series, n, series, sizeof(series));
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_series: mode=%s zone=%d,%d frames=%d over8.3=%d over16.7=%d series=%s\n",
            stats->background ? "background" : "blocking",
            RS_RebuildRegion_CentreX(&app->rebuild_region),
            RS_RebuildRegion_CentreZ(&app->rebuild_region),
            stats->frames,
            over8,
            over16,
            series);
    }
    if( stats->marks > 1 )
    {
        char line[REBUILD_FRAME_STATS_MARKS * 40];

        RebuildFrameStats_FormatMarks(stats, 0.0, line, sizeof(line));
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_marks: zone=%d,%d last frame's RunOnce:%s\n",
            RS_RebuildRegion_CentreX(&app->rebuild_region),
            RS_RebuildRegion_CentreZ(&app->rebuild_region), line);
    }
}

/* ---- the low-memory mode's build (App::lowmem) ------------------------- */

void
App_WorldBuildPrepare(
    struct App* app,
    struct WorldBuilder* builder)
{
    int level;

    assert(app);
    assert(builder);
    builder->lowmem = app->lowmem;
    builder->loc_occluders_off = app->features.loc_occluders_off;
    builder->ground_decor_blocks_inactive = app->features.ground_decor_blocks_inactive;
    /* ClientBuild.minusedlevel = minusedlevel, at the build: the player's
     * level, the root's while aboard (app_cinema_level). */
    level = app_cinema_level(app);
    if( level < 0 )
        level = 0;
    else if( level >= WORLD_MAP_TERRAIN_LEVELS )
        level = WORLD_MAP_TERRAIN_LEVELS - 1;
    builder->lowmem_level = level;
}

void
App_WorldBuildCachesCleanup(struct App* app)
{
    assert(app);
    assert(app->provider);
    /* LocType.mc1.clear() at the end of every Client.mapBuild: the scene
     * keeps no pointer into a source model (each placement converted its
     * own), so what only the build read goes. */
    CacheProvider_DropBuildOnlyModels(app->provider);
    /* What the build learned of the cache's models, kept for the next run. */
    if( CacheProvider_ModelFactsUnkept(app->provider) )
        App_TaskDetach(app, CreateTask_Dat2ModelFacts(app->provider));
    /* Low memory (Client.mapBuild 5961): `if ((getModelUse(i) & 0x79) == 0)
     * Model.unload(i)` -- every model no item or tutorial-island use keeps. */
    if( app->lowmem.unload_models )
        CacheProvider_CleanupSceneModels(app->provider, app->lowmem.unload_models_keep_use);
    TORIRS_LOG("lowmem: build landed; models dropped so far: build-only %d, low-memory unload %d\n",
        app->provider->build_models_dropped, app->provider->scene_models_dropped);
}

void
App_WorldRebuildRemember(
    struct App* app,
    int const* chunks_xz,
    int chunk_count,
    int zone_x,
    int zone_z,
    int32_t const* zones)
{
    struct AppLowmemRebuild* r;

    assert(app);
    assert(chunks_xz);
    assert(chunk_count >= 0);
    assert(chunk_count <= WORLD_REBUILD_JOB_MAX_CHUNKS);
    r = &app->lowmem_rebuild;
    r->valid = 1;
    r->zone_x = zone_x;
    r->zone_z = zone_z;
    r->chunk_count = chunk_count;
    memcpy(r->chunks, chunks_xz, (size_t)chunk_count * 2 * sizeof(int));
    r->have_zones = zones != NULL;
    if( zones )
        memcpy(r->zones, zones, sizeof(r->zones));
}

int
App_WorldLowmemLevelPoll(struct App* app)
{
    struct AppLowmemRebuild* r;
    int built;
    int level;
    int chunks[WORLD_REBUILD_JOB_MAX_CHUNKS * 2];
    int32_t zones[WORLD_REBUILD_JOB_ZONES];

    assert(app);
    if( !app->lowmem.build_current_level )
        return 0;
    r = &app->lowmem_rebuild;
    /* `sceneState == 2`: a scene is built and nothing is building one. */
    if( !r->valid || !app->world || !app->world->load_complete || App_WorldJobPending(app) ||
        WorldLoadState_Inflight(&app->world_load) || !app_local_player(app) )
        return 0;
    built = WorldBuilder_LowmemLevelBuilt(app->world_builder);
    /* Built whole (an exempt square, Client.mapBuild 5913): every level is
     * there already. */
    if( built < 0 )
        return 0;
    level = app_cinema_level(app);
    if( level == built )
        return 0;
    TORIRS_LOG("lowmem: level %d -> %d, the scene is built again at the new level\n", built, level);
    /* Client.checkMinimap: "Loading - please wait." over the game area, then
     * sceneState = 1 -- checkScene rebuilds the same squares (mapBuild with
     * ClientBuild.minusedlevel = minusedlevel) and acknowledges it. */
    memcpy(chunks, r->chunks, sizeof(chunks));
    memcpy(zones, r->zones, sizeof(zones));
    WorldLoadState_BeginRepeat(&app->world_load);
    WorldLoadState_Stall(&app->world_load);
    app_rebuild_frames_open(app, 1);
    RedrawRequest_Raise(&app->redraw_request);
    App_WorldJobStart(app, chunks, r->chunk_count, r->zone_x, r->zone_z, r->have_zones ? zones : NULL);
    return 1;
}
