/*
 * The background world rebuild: a server REBUILD whose gather runs on the
 * background queue while the old scene stays on screen.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 *
 * THE SHAPE. What commits at once is the REGION, everything of the new scene
 * the game reads: heights, collision, the records of what is placed where.
 * What is drawn of it comes after, a zone at a time (app_world_stream.c).
 * Nothing is held meanwhile:
 *
 *   1. The REBUILD packet task does its cheap bookkeeping and calls
 *      App_WorldJobStart instead of awaiting the load. It ends; no packet task
 *      is left parked for the job's duration. A REBUILD that arrives while
 *      a job is pending cancels it and starts again (task_gameproto_exec.c).
 *   2. The region is made by a sealed task (coop/kinds/coop_world.h), and read
 *      into a World of the job's own (app_world_region.c) in whatever time
 *      background_runner is given (App_RunBackground).
 *   3. The packet pump goes on popping. Until the commit, every packet that
 *      addresses the scene is placed onto the OLD scene through the
 *      translating scene frame (app/app_scene_frame.c, game/rs_scene_frame.h):
 *      the server's tiles are the new scene's, the drawn ones the old
 *      scene's. What the old scene cannot take waits for the commit: a mover
 *      is parked by its absolute tile (rs_entity_apply.c), a zone packet held
 *      by its absolute tile, a projectile or map graphic spawned late
 *      (zone_exec_or_hold, app_gameproto_exec.c).
 *   4. When the region is complete the pump commits before its next pop,
 *      whatever the renderer holds: the region swap (WorldBuilder_RegionSwap),
 *      then the entity shift (parked movers placed) and App_WorldLoadFinish in
 *      the blocking flow's order (MAP_BUILD_COMPLETE included); held zone
 *      packets apply after it in arrival order.
 *
 * The blocking flow (task_gameproto_exec.c awaiting Task_WorldLoad) stays for
 * the map editor, an offline world, content tests and an explicit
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
#include "engine/dat2/dat2_tasks.h"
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
 * goes on in the frames' slices however long that takes, and commits when its
 * region is complete. Only correctness ends one early: a newer REBUILD
 * supersedes the job (App_WorldJobSupersede). A full window
 * (App_WorldWindowFull: the old scene cannot show what comes) makes the pump
 * wait for it.
 *
 * DETERMINISTIC MODE (App_FrameLocked) has no deadline either (the owner,
 * 2026-12-14: "Keep it deterministic but I don't think you need to have a
 * deadline"). The frame its job commits on is the same every run because the
 * job is given one floor pass a frame and no slack (main_pacing.c), and that
 * pass never ends for time (APP_BACKGROUND_DEADLINE_NEVER, below): every ready
 * task runs to its end or to a real wait, the parallel queue's table loads
 * pumped between rounds (app_deferred_floor_pass). A desktop store read is
 * answered inside the pass that asks it (task_runner.h), so the region is
 * built in the floor pass of the frame whose packets started it. Only a read
 * the platform answers later (a JS5 or on-demand miss, the browser) can move
 * that frame.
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
 * the reason RunUntil(0) does: no background task polls a frame. A normal run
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
     * A first load (login, a reconnect onto nothing) has no scene the packets
     * behind it could go to: they wait for its region (App_WorldWindowFull).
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
    return WorldRebuildJob_Wanted(&app->world_job, App_MapEditorOpen(app));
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
 * The next region's pool pair: the last view id the scene can mint pools
 * for, which no world view can be (WORLDVIEW_MAX is far below it). Its static
 * pool is the scene's deferred pool while the build runs.
 */
#define APP_WORLD_STAGE_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)
_Static_assert(
    APP_WORLD_STAGE_VIEW - 1 >= WORLDVIEW_MAX,
    "the staging pools belong to no view");

/* The view whose pools the next scene is built in: of the two kept for that,
 * the one the last scene is not still coming in from. */
int
app_world_job_stage_view(struct App const* app)
{
    return ToriDraw_SceneStreamOpen(app->scene) && app->world_stage_view == APP_WORLD_STAGE_VIEW
               ? APP_WORLD_STAGE_VIEW - 1
               : APP_WORLD_STAGE_VIEW;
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
    /* At the first slice boundary past its scenery. */
    if( job->stage_builder->build.stage <= WORLD_BUILD_STAGE_SCENERY )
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

/* TORIRS_REBUILD_TIMING: when the job's tasks were first seen done, on the
 * job's clock; 0: not yet. */
static uint64_t g_job_done_seen_us;

/*
 * Free the region that was not swapped in and everything that kept it: its
 * elements, its world and builder, the deferral, the varp snapshot. A commit has
 * handed all but the snapshot on (app_world_job_stage_hand_over).
 */
static void
app_world_job_stage_release(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    assert(WorldRebuildJob_TasksDone(job));
    /* A minimap baked from this stage is the stage's (a commit has used it). */
    App_WorldMapPrebakeDrop();
    if( job->stage_builder )
    {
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
    app_world_region_drop(app);
}

static void
app_world_job_stage_free(struct App* app)
{
    app_world_job_stage_release(app);
    WorldRebuildJob_DropVarps(&app->world_job);
}

/*
 * The region a commit swapped out, freed after the commit frame, once the
 * frame's ledger has room (LEDGER_RETIRE): nothing references it once the swap
 * is made. A new job frees it at once.
 */
static struct
{
    struct World* world;
} g_retired;

static void
app_world_retired_free(void)
{
    if( g_retired.world )
        World_Free(g_retired.world);
    g_retired.world = NULL;
}

/* The commit's end. The swap left the old scene's World half on the staging
 * side: that World is retired (app_world_retired_free). The window goes with the
 * zones that are still to come of it (app_world_stream.c). */
static void
app_world_job_stage_hand_over(
    struct App* app,
    struct WorldZoneQueue queue)
{
    struct WorldRebuildJob* job = &app->world_job;

    app_world_retired_free();
    g_retired.world = job->stage_world;
    job->stage_world = NULL;
    WorldBuilder_Free(job->stage_builder);
    job->stage_builder = NULL;
    app_world_stream_begin(app, queue, job->t_begin_us);
    app_world_job_stage_free(app);
}

/* 1: its region is there, to be swapped in. */
static int
app_world_job_advance(struct App const* app)
{
    return WorldRebuildJob_TasksDone(&app->world_job);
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

/* There is no scene for the packets behind the REBUILD. */
static int
app_world_window_no_scene(struct App const* app)
{
    return !WorldLoadState_Active(&app->world_load) || !app->world || !app->world->load_complete;
}

int
App_WorldFirstWaits(struct App const* app)
{
    assert(app);
    return WorldRebuildJob_Pending(&app->world_job) && app_world_window_no_scene(app);
}

int
App_WorldWindowFull(struct App const* app)
{
    assert(app);
    return app_world_window_no_scene(app) ||
           app->rebuild_window.holds >= APP_REBUILD_WINDOW_HOLDS_MAX ||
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
    assert(app);
    assert(WorldRebuildJob_Pending(&app->world_job));
    assert(!App_WorldWindowFull(app));
    app_world_stream_note_anim(app, abs_x, abs_z, level, shape, seq_id, start_cycle);
    if( app->rebuild_window.loc_anim_count == APP_REBUILD_WINDOW_LOC_ANIMS_MAX )
        app_world_window_full_report(app);
}

void
app_world_stream_note_anim(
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
    /* The window ends at this bound (App_WorldWindowFull). After it, an anim
     * past it is shown on what is drawn and not started again. */
    if( app->rebuild_window.loc_anim_count == APP_REBUILD_WINDOW_LOC_ANIMS_MAX )
        return;
    rec = &app->rebuild_window.loc_anims[app->rebuild_window.loc_anim_count++];
    rec->abs_x = abs_x;
    rec->abs_z = abs_z;
    rec->level = level;
    rec->shape = shape;
    rec->seq_id = seq_id;
    rec->start_cycle = start_cycle;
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
    /* The LOC_ANIMs it showed start on the new scene's locs as those are
     * shown (app_world_stream.c). */
    if( committed )
        app->rebuild_window.holds = 0;
}

static struct ToriRS_Task*
app_world_job_gather(struct App* app);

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
    struct ToriRS_Task* task;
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
    /* Listed as the rebuild of the root view until its commit or cancel, and
     * the owner of the root view's built trigger for as long (the job's end,
     * app_world_job_end, is the one place it ends). */
    App_ViewRebuildBegin(
        app, &job->rebuild, WORLDVIEW_ROOT, ToriRS_TaskJobOwner(&job->job, "the background world rebuild"));
    /* The varps the scene is built against are the REBUILD's, as a build in
     * place at this packet would read them. */
    WorldRebuildJob_TakeVarps(job, &app->varps);

    job->whole = app->revconfig_profile.memory.world_stage_mb == 0;
    task = job->whole ? app_world_job_gather(app) : app_world_region_task(app);
    ToriRS_TaskJob_Start(&job->job, &app->background_runner, task);
    WorldRebuildJob_Started(job, task);
    app->rebuild_window.job_start_cycle = app->world ? app->world->cycle : 0;
    app->rebuild_window.packets = 0;
    app->rebuild_window.pump_waits = 0;
    app_rebuild_rig_job_started(app, zone_x, zone_z);
    /* While the window is translated (App_SceneFrame), the old World judges
     * the local player's scene-edge band in the scene the server addresses. */
    {
        struct RS_SceneFrame frame;

        App_SceneFrame(app, WORLDVIEW_ROOT, &frame);
        if( app_world_window_no_scene(app) )
        {
            app_world_window_reset(app);
            /* "Loading - please wait.", as for any world there is nothing of
             * yet; the commit's finish lands it. */
            WorldLoadState_Stall(&app->world_load);
        }
        else if( frame.translate )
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

/* A job with no memory for a second scene (WorldRebuildJob `whole`): the
 * records its window is made from. */
static struct ToriRS_Task*
app_world_job_gather(struct App* app)
{
    struct WorldRebuildJob* const job = &app->world_job;

    return CreateTask_WorldGather(
        app->provider,
        NULL,
        app->background_runner.queue,
        job->chunks,
        job->chunk_count,
        job->zone_x,
        job->zone_z,
        app_world_job_scene_size(app),
        job->have_zones ? job->zones : NULL,
        &job->report);
}

/* And its commit: built from them in the room the old scene leaves, in one
 * piece, against the varps of now. */
static void
app_world_job_build_whole(
    struct App* app,
    struct Worldview* root)
{
    struct WorldRebuildJob* const job = &app->world_job;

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

/* There is no room for the new region beside what is drawn: that goes first, and
 * the region is read into the room it leaves. One piece, at a commit. The last
 * picture is held, and the zones come in as any world's. */
static void
app_world_job_region_in_place(
    struct App* app,
    struct Worldview* root)
{
    WorldBuilder_PictureDrop(root->builder);
    /* To whoever asks next, not to the zones alone. */
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
    app_world_region_read_now(app);
}

/*
 * The new scene's region goes in, and with it everything the blocking flow does
 * after its await, in the same order (task_gameproto_exec.c's REBUILD branch):
 * the swap (WorldBuilder_RegionSwap), the entity shift, App_WorldLoadFinish.
 * The game is in the new window from here. Its zones come in after
 * (app_world_stream.c).
 */
static void
app_world_job_commit(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;
    struct WorldZoneQueue queue;
    struct Worldview* root;
    int had_world;
    int prev_base_x;
    int prev_base_z;
    int varps_moved = 0;
    int varps_replaced = 0;
    uint64_t t_commit;
    uint64_t t_swapped;
    uint64_t t_shifted;
    uint64_t t_finished;
    uint64_t t_varps;
    uint64_t t_done;

    assert(WorldRebuildJob_TasksDone(job));
    if( job->whole )
        WorldRebuildJob_StageBegin(job);
    assert(WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE);
    app_rebuild_rig_before_commit(app);
    root = WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT);
    /* What the window did while the job was out: packets executed onto the
     * old scene, and how often the pump stopped for a full window (the one
     * wait left, App_WorldWindowFull). */
    TORI_TELEM_EVENT(
        WEB_EVENTS,
        "world_job_commit",
        "{\"zone_x\":%d,\"zone_z\":%d,\"in_place\":%d,\"packets\":%d,\"pump_waits\":%d}",
        job->zone_x,
        job->zone_z,
        job->in_place,
        app->rebuild_window.packets,
        app->rebuild_window.pump_waits);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_job: window zone=%d,%d packets=%d pump_waits=%d\n",
            job->zone_x,
            job->zone_z,
            app->rebuild_window.packets,
            app->rebuild_window.pump_waits);
    assert(job->whole || job->in_place || job->stage_builder);
    /* A window before this one still coming in: what it showed is taken over,
     * what it had not made never comes. */
    app_world_stream_abort(app);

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
    app->world_stage_view = app_world_job_stage_view(app);
    if( job->whole )
        app_world_job_build_whole(app, root);
    else
    {
        if( job->in_place )
            app_world_job_region_in_place(app, root);
        WorldBuilder_RegionSwap(root->builder, job->stage_builder, &queue);
        ToriDraw_SceneSetDeferredPool(app->scene, -1);
        App_ClientTriggersSwapped(job->t_begin_us);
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
    t_finished = TaskRunner_Now(&app->background_runner);
    /* After the finish, where a varp written after a build in place would
     * land: its re-place runs behind the standing loc changes'. */
    if( !job->in_place && !job->whole )
        varps_moved = app_world_job_varps_reresolve(app, &varps_replaced);
    t_varps = TaskRunner_Now(&app->background_runner);
    /* The old scene's World goes, and the zones begin to come. */
    if( job->whole )
    {
        app_world_job_stage_free(app);
        app_world_stream_anims(app);
        App_WorldBuildCachesCleanup(app);
        app_world_digest_whole(app);
    }
    else
        app_world_job_stage_hand_over(app, queue);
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
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_job: timeline zone=%d,%d tasks_done@%.1f commit@%.1f\n",
            job->zone_x,
            job->zone_z,
            g_job_done_seen_us ? (double)(int64_t)(g_job_done_seen_us - job->t_begin_us) / 1000.0
                               : -1.0,
            (double)(int64_t)(t_commit - job->t_begin_us) / 1000.0);
        g_job_done_seen_us = 0;
    }
    app_slice_report(app);
    if( WorldBuilder_TimingOn() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "world_job: commit zone=%d,%d wall=%.1fms gather=%.1fms slices=%d slice_sum=%.1fms "
            "slice_max=%.2fms promoted=%d mode=%s build_slices=%d build_units=%d "
            "build_slice_max=%.2fms build_slice_sum=%.1fms swap=%.2fms shift=%.2fms finish=%.2fms "
            "varps_moved=%d replaced=%d trims_held=%d resumes=%d chunks=%d locs=%d models=%d "
            "textures=%d seqs=%d\n",
            job->zone_x,
            job->zone_z,
            (double)(t_done - job->t_begin_us) / 1000.0,
            job->report.done ? job->report.t_assets_ms - job->report.t_start_ms : -1.0,
            job->slices,
            (double)job->slice_us_sum / 1000.0,
            (double)job->slice_us_max / 1000.0,
            job->job.promoted,
            job->whole      ? "whole"
            : job->in_place ? "in_place"
                            : "beside",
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
            job->report.seqs);
    /*
     * What the world now drawn holds, said once a rebuild: a swap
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
            "world_swap: zone=%d,%d mode=%s scenery=%d pickable=%d interactive=%d terrain=%d "
            "minimap_ground=%d minimap_underlay=%d minimap_walls=%d minimap_locs=%d mapfuncs=%d "
            "mapscenes=%d "
            "sounds=%d sums=%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
            job->zone_x,
            job->zone_z,
            job->whole      ? "whole"
            : job->in_place ? "in_place"
                            : "beside",
            sum.scenery,
            sum.scenery_pickable,
            sum.scenery_interactive,
            sum.terrain,
            sum.minimap_ground,
            sum.minimap_underlay,
            sum.minimap_walls,
            sum.minimap_locs,
            sum.mapfuncs,
            sum.mapscenes,
            sum.area_sounds,
            sum.sum_scenery,
            sum.sum_heights,
            sum.sum_collision,
            sum.sum_tile_flags,
            sum.sum_obj_raise,
            sum.sum_minimap,
            sum.sum_icons);
        TORI_TELEM_EVENT(
            WORLD_SWAP,
            "world_swap",
            "{\"zone\":\"%d,%d\",\"swapped\":%d,\"scenery\":%d,\"pickable\":%d,"
            "\"interactive\":%d,\"minimap_ground\":%d,\"minimap_underlay\":%d,\"minimap_walls\":%d,"
            "\"sum_minimap\":\"%08x\",\"sum_scenery\":\"%08x\"}",
            job->zone_x,
            job->zone_z,
            !job->in_place && !job->whole,
            sum.scenery,
            sum.scenery_pickable,
            sum.scenery_interactive,
            sum.minimap_ground,
            sum.minimap_underlay,
            sum.minimap_walls,
            sum.sum_minimap,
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

/* What the commit and its first frames would otherwise do of the new World, as
 * far as this frame has time: called once its region is complete and nothing
 * writes it. */
static void
app_world_job_prepare_commit(struct App* app)
{
    struct WorldRebuildJob const* job = &app->world_job;

    if( !job->stage_world || !WorldRebuildJob_TasksDone(job) ||
        WorldRebuildJob_Phase(job) != WORLD_REBUILD_JOB_STAGE )
        return;
    /* The minimap (app_world_load.c, THE PREBAKE), the scenery's tile index,
     * which the carried-over loc changes look up by, and which locs have a
     * LOC_ADD script. */
    App_WorldMapPrebake(app, job->stage_world);
    World_SceneryTilesPrepare(job->stage_world);
    App_ClientTriggersPrepare(app, job->stage_world, job->t_begin_us);
}

/*
 * The job's region now, in the packet pump: its task, and the sealed work it
 * waits for, for as long as any of it can run, which on a desktop, where a read
 * is answered as it is asked for, is until the region is there. A frame-locked
 * run's: no worker has it. The one place the background queue is stepped from
 * inside the packet pump.
 */
static void
app_world_job_finish(struct App* app)
{
    struct WorldRebuildJob* const job = &app->world_job;

    if( WorldRebuildJob_Promote(job) )
        TORIRS_LOG(
            "world_job: zone %d,%d not %s when its window filled; finishing it now\n",
            job->zone_x,
            job->zone_z,
            WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_GATHER ? "made" : "read");
    app_background_entry_check(app, 1);
    App_TaskJobFinish(app, &job->job);
}

/*
 * TORIRS_WORLD_JOB_WINDOW_FRAMES (app_rebuild_rig.c): the window measured in
 * frames. The region is finished here, at the job's first poll -- a
 * frame-locked full window's path below, taken at once -- so nothing about the
 * window depends on the wall clock; the commit waits until the window's frames
 * have run.
 */
static int
app_world_job_poll_framed(struct App* app)
{
    struct WorldRebuildJob* job = &app->world_job;

    app_world_job_finish(app);
    /* It waits on reads only the platform answers, and the framed window
     * cannot be made of those. */
    if( !app_world_job_advance(app) )
        return 0;
    /* A full window (App_WorldWindowFull) commits now, as in a normal run;
     * so does the window's last frame. */
    if( !App_WorldWindowFull(app) &&
        FrameClockSerial_RunOnce(&app->frame_clock.serial) - app_rebuild_rig_window_start() <
            (uint64_t)app_rebuild_rig_window_frames() )
        return 0;
    app_world_job_commit(app);
    return 1;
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
         * DEADLINE): in real time in slices; frame locked, each pass to a
         * standstill. */
        if( !App_FrameLocked(app) )
            return 0;
        /* Frame locked, its window full: the pump waits on it, so it is
         * finished here, before the pump's next pop, rather than at the
         * frame's floor (no clock decides that: the packets that filled the
         * window do). */
        if( !App_WorldWindowFull(app) )
            return 0;
        app_world_job_finish(app);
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
    /* The region is there, and that is all the game needs. */
    if( WorldBuilder_TimingOn() && !g_job_done_seen_us )
        g_job_done_seen_us = TaskRunner_Now(&app->background_runner);
    app_world_job_commit(app);
    return 1;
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
    if( !restart )
        app_world_stream_abort(app);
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
    /* Its free lets the region go: what makes it stops at its next unit. */
    if( !WorldRebuildJob_TasksDone(job) )
        ToriRS_TaskQueue_Remove(app->background_runner.queue, job->task);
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
 * TORIRS_WORLD_JOB_DROP_AT=<n>: sever the session in the middle of the n-th
 * background rebuild -- the headless way to put a teardown there, which a
 * wall-clock drop (TORIRS_NET_DROP_MS) only hits by luck. The session ends by
 * the route a lost link takes (app_net_lost), so the job is cancelled by the
 * same call every real teardown makes. Fires once. TORIRS_WORLD_JOB_DROP_PHASE:
 * `gather` (or nothing) before anything is built, `build` with the region under
 * way or built, `zones` with the region in and its zones coming.
 */
/*
 * TORIRS_WORLD_JOB_SUPERSEDE_AT=<n>: the n-th background job is superseded by
 * a REBUILD of the same zone, forced, as task_gameproto_exec.c's REBUILD arm
 * does to a pending job -- in the middle of its region's build. Once.
 * Diagnostics.
 */
static void
app_world_job_supersede_requested(struct App* app)
{
    static long at = -2;
    struct WorldRebuildJob* job = &app->world_job;
    static long jobs_seen;
    static uint64_t last_begin_us;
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
    if( at <= 0 )
        return;
    if( job->t_begin_us != last_begin_us )
    {
        last_begin_us = job->t_begin_us;
        jobs_seen++;
    }
    if( jobs_seen != at || WorldRebuildJob_Phase(job) != WORLD_REBUILD_JOB_STAGE ||
        job->build_units < 2 )
        return;
    at = -1;
    memcpy(chunks, job->chunks, sizeof(chunks));
    memcpy(zones, job->zones, sizeof(zones));
    chunk_count = job->chunk_count;
    zone_x = job->zone_x;
    zone_z = job->zone_z;
    have_zones = job->have_zones;
    TORIRS_REPORT(
        "world_job: TORIRS_WORLD_JOB_SUPERSEDE_AT a REBUILD supersedes job %ld, %d units built\n",
        jobs_seen,
        job->build_units);
    App_WorldJobSupersede(app);
    if( App_WorldRebuildBegin(app, zone_x, zone_z, 1, App_WorldJobWanted(app)) && App_WorldJobWanted(app) )
        App_WorldJobStart(app, chunks, chunk_count, zone_x, zone_z, have_zones ? zones : NULL);
}

static void
app_world_job_drop_requested(struct App* app)
{
    static long drop_at = -2;
    static char const* phase;
    static long jobs_seen;
    static uint64_t last_begin_us;
    struct WorldRebuildJob const* job = &app->world_job;
    char const* now;

    if( drop_at == -2 )
    {
        char const* value = getenv("TORIRS_WORLD_JOB_DROP_AT");

        phase = getenv("TORIRS_WORLD_JOB_DROP_PHASE");
        phase = phase && phase[0] ? phase : "gather";
        drop_at = value && value[0] ? strtol(value, NULL, 0) : -1;
    }
    if( drop_at <= 0 )
        return;
    if( job->t_begin_us != last_begin_us )
    {
        last_begin_us = job->t_begin_us;
        jobs_seen++;
    }
    now = !WorldRebuildJob_Pending(job) ? (app->world_stream.open ? "zones" : "")
          : WorldRebuildJob_Phase(job) == WORLD_REBUILD_JOB_STAGE ? "build"
                                                                  : "gather";
    if( jobs_seen != drop_at || strcmp(now, phase) != 0 )
        return;
    drop_at = -1;
    TORIRS_REPORT(
        "world_job: TORIRS_WORLD_JOB_DROP_AT severing the session mid-%s (job %ld, %d build "
        "units)\n",
        phase,
        jobs_seen,
        job->build_units);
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
    t1 = TaskRunner_Now(&app->background_runner);
    if( WorldRebuildJob_Pending(job) )
    {
        if( g_job_tally.in_floor )
            g_job_tally.floor_slices++;
        else
            g_job_tally.slack_slices++;
        WorldRebuildJob_NoteSlice(job, t1 - t0, building);
        app_world_job_varp_poke(app);
        app_world_job_supersede_requested(app);
    }
    if( WorldRebuildJob_Pending(job) )
        app_world_job_prepare_commit(app);
    /* Zones landed and shown make room for more, in what is left of the
     * slice. */
    while( app_world_stream_step(app) && TaskRunner_Now(&app->background_runner) < deadline_us )
        (void)TaskRunner_RunUntil(&app->background_runner, deadline_us);
    app->background_runner.ledger = NULL;
    app_world_job_drop_requested(app);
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

/* What a swap left behind, last of all and not in the swap's own frame: the
 * old region, then the models a cleared picture buried. */
static void
app_slice_graveyard(struct App* app)
{
    if( g_retired.world && !app->ledger.kind[LEDGER_RETIRE].ran &&
        Ledger_Ask(&app->ledger, LEDGER_RETIRE, 1, 0) )
        app_world_retired_free();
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
        app_world_retired_free();
        while( app->scene && app->scene->graveyard_count > 0 )
            ToriDraw_SceneGraveyardDrain(app->scene, APP_GRAVEYARD_MODELS);
    }
    app_world_stream_frame(app);
    (void)app_world_stream_step(app);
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
    /* What has been made elsewhere since the frame began. */
    if( app->world_stream.open || WorldRebuildJob_Pending(&app->world_job) )
        CoopBridge_Pump(app->coop, App_WorkerThreadAllowed(app));
    /* The world's zones first. After a commit, which was this frame's share,
     * nothing else. */
    (void)app_world_stream_step(app);
    if( app->slice.commit_frame )
        return;
    app_slice_queues(app, 0);
    (void)app_world_stream_step(app);
    app_slice_graveyard(app);
}

bool
App_SlicedWaits(struct App const* app)
{
    assert(app);
    return app->background_runner.queue->head || RS_Pending_Working(app->pending) ||
           Platform_IO_BudgetHeld(app->frame_runner.px) > 0 || g_retired.world ||
           App_WorldStreaming(app) || (app->scene && app->scene->graveyard_count > 0);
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

/* Its zones are all in. */
void
app_world_digest_whole(struct App* app)
{
    assert(app);
    if( getenv("TORIRS_WORLD_DIGEST") )
        app_world_digest_report(app, "whole");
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
