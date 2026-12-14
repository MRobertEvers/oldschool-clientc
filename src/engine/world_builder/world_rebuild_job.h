#ifndef SRC_ENGINE_WORLD_BUILDER_WORLD_REBUILD_JOB_H
#define SRC_ENGINE_WORLD_BUILDER_WORLD_REBUILD_JOB_H

/*
 * The background world rebuild: whether a REBUILD is done in the background
 * at all, what the job in progress is building, which phase it is in, and how
 * its slices have gone.
 *
 * In background mode a REBUILD onto a scene that is already loaded becomes a
 * job instead of a load awaited inline. The job records the zone it is for --
 * the square list, the centre zone, the instance grid when there is one --
 * and runs in two phases: GATHER, while the gather task reads what the new
 * scene needs, and STAGE, while a World and WorldBuilder of the job's own
 * build it beside the scene still drawn. The commit or a cancel ends it and
 * the job is idle again. Only one job is ever pending.
 *
 * A REBUILD is wanted in the background only when the mode says so, the
 * editor is not the one asking, there is a loaded scene to keep on screen, the
 * server tick it belongs to is not open on anything but varps, no clientscript
 * is held, and no job is pending already. In real time a job has no deadline:
 * it goes on in slices until it is done. A frame-locked run's job past its
 * deadline (the configured one, counted in frames from its start) is
 * promoted: finished there and then (app_world_job.c NO DEADLINE).
 *
 * Every slice the job is given is counted, summed and its longest kept, and
 * the staging build's slices again on their own, for the timing report at the
 * commit. The staged varps are the REBUILD's values, copied when the job
 * starts so one scene is built against one varp state; the copy shares the
 * live manager's type tables and owns only its values.
 *
 * Nothing here reads a clock, runs a task, touches a scene or prints. The
 * caller reads the environment for the mode and the deadline, passes the time,
 * answers the wanted rule's questions about the editor, the scene, the server
 * tick and the held scripts, creates and starts the gather and stage tasks on
 * its runner, builds and swaps the scene, cancels the tasks a cancelled job
 * still has queued, and prints what it wants to say about all of it.
 */

#include "engine/world_builder/task_world_load.h"
#include "game/rs_pending.h"
#include "task_runner.h"
#include "varp/varp_manager.h"

#include <stdint.h>

struct ToriRS_Task;
struct World;
struct WorldBuilder;

/* Where a job stands (WorldRebuildJob::phase). */
enum
{
    WORLD_REBUILD_JOB_IDLE = 0,
    /* `job` counts the gather. */
    WORLD_REBUILD_JOB_GATHER = 1,
    /* `job` counts the staging build. */
    WORLD_REBUILD_JOB_STAGE = 2,
};

/* How the last job ended (WorldRebuildJob::ended). */
enum
{
    WORLD_REBUILD_JOB_ENDED_NOT = 0,
    WORLD_REBUILD_JOB_ENDED_COMMITTED = 1,
    WORLD_REBUILD_JOB_ENDED_CANCELLED = 2,
};

/* The square list a job keeps: (mapx, mapz) pairs. */
#define WORLD_REBUILD_JOB_MAX_CHUNKS 64
/* The instance grid a job keeps: PKT_MAP_REBUILD_ZONES descriptors. */
#define WORLD_REBUILD_JOB_ZONES (4 * 13 * 13)

struct WorldRebuildJob
{
    /** Is a REBUILD done in the background at all? */
    int background;
    /** Frame locked only: a job still unfinished this long (on the frame
     *  clock) after its start is promoted. */
    uint64_t deadline_us;

    int pending;
    struct ToriRS_TaskJob job;
    /** The gather, while it has not ended (job.join > 0). */
    struct ToriRS_Task* gather;
    /** Task_WorldRebuild, the job's root (the world rebuild pair's client,
     *  taskworker/taskworker_world_rebuild.h), while it has not ended. */
    struct ToriRS_Task* client;
    /** The rebuild runs through the threaded implementation (the pair's
     *  conversation, `client`); 0: the inline one (live v3's gather, then the
     *  sliced staging build, `stage_task`). Chosen once at the start. */
    int threaded;
    /** The threaded conversation lost its thread: the rebuild starts again
     *  through the inline implementation when its client has ended. */
    int thread_abandoned;
    struct WorldLoadGatherReport report;
    int zone_x;
    int zone_z;
    int chunk_count;
    int chunks[WORLD_REBUILD_JOB_MAX_CHUNKS * 2];
    int have_zones;
    int32_t zones[WORLD_REBUILD_JOB_ZONES];
    /** The scene base before the rebuild: the entity-shift source. */
    int had_world;
    int prev_base_x;
    int prev_base_z;
    /** A promoted job waiting on a read only the platform can answer. */
    int stalled;
    /* What the job cost, reported at the commit. */
    uint64_t t_begin_us;
    int slices;
    uint64_t slice_us_sum;
    uint64_t slice_us_max;

    /** WORLD_REBUILD_JOB_IDLE, _GATHER or _STAGE. */
    int phase;
    /**
     * The staging scene (phase STAGE, until the commit or a cancel): a World
     * and a WorldBuilder of the job's own, built a unit at a time beside the
     * scene still drawn, then swapped in whole. NULL outside a staging build.
     */
    struct World* stage_world;
    struct WorldBuilder* stage_builder;
    /** The stage task (the inline implementation), while it is queued. */
    struct ToriRS_Task* stage_task;
    /** The varps the staging build resolves multilocs against: the values at
     *  the job's start. Owns only `var` (stage_varps_taken). */
    struct VarPManager stage_varps;
    int stage_varps_taken;
    /** The provider's derived caches are held from the gather's end to the
     *  build's. */
    int trim_held;
    /** The scene's element space could not hold the staging scene beside the
     *  live one: the commit builds in place instead. */
    int stage_crowded;
    /* The staging build's own slices. */
    int build_slices;
    uint64_t build_slice_us_sum;
    uint64_t build_slice_us_max;
    int build_units;
    /* Frames the job waited for the renderer's staged batch. */
    int prep_frames;
    /** The last stage decision (WorldRebuildJob_StageDecide's gate), and why
     *  the job is not threaded ("" when it is); the per-rebuild summary reads
     *  them (main_long_frame.c). Static strings. */
    int stage_gate;
    char const* thread_why;
    /** The tracked heap (the memory tree's process total) at the job's start,
     *  and just before the commit freed the old scene: the stage's cost. */
    uint64_t heap_at_start;
    uint64_t heap_both;
    /** How the last job ended (WORLD_REBUILD_JOB_ENDED_*): kept while idle,
     *  for the summary of its frames after the present. */
    int ended;
    /** The job listed in the pending index as the rebuild of the root view
     *  (RS_PENDING_KIND_REBUILD), from its start to its commit or cancel, so a
     *  continuation waits on it by name (PT_APP_CONTINUATION_AWAIT_VIEW_REBUILT). The
     *  App lists it (App_ViewRebuildBegin); nothing here touches it. */
    struct RS_Continuation rebuild;
};

/** No job, nothing counted, blocking mode, no deadline. */
void
WorldRebuildJob_Reset(struct WorldRebuildJob* job);

/** The mode (background or blocking) and the deadline a job is given. */
void
WorldRebuildJob_Configure(
    struct WorldRebuildJob* job,
    int background,
    uint64_t deadline_us);

int
WorldRebuildJob_Background(struct WorldRebuildJob const* job);

/**
 * Should the REBUILD about to be applied be a background job?
 *
 * `editor`: the editor is running (its scenes are its own). `scene_loaded`:
 * there is a loaded scene to keep on screen. Nothing is held behind a job,
 * so what the REBUILD's server tick holds or what scripts wait does not
 * matter to it. Not while one is pending: the REBUILD that arrives then
 * cancels it first (task_gameproto_exec.c).
 */
int
WorldRebuildJob_Wanted(
    struct WorldRebuildJob const* job,
    int editor,
    int scene_loaded);

int
WorldRebuildJob_Pending(struct WorldRebuildJob const* job);

/**
 * Is a job pending that runs through the threaded implementation -- its
 * build on the platform's worker thread? On a two-core phone that thread
 * and the dual-core renderer lane's worker want the same second core, and
 * main asks this every frame to hold the lane's
 * (ToriPlatformAndroid_Renderer_DualCore_SetHold).
 */
int
WorldRebuildJob_Threaded(struct WorldRebuildJob const* job);

/** WORLD_REBUILD_JOB_IDLE, _GATHER or _STAGE. */
int
WorldRebuildJob_Phase(struct WorldRebuildJob const* job);

/** Has everything the job's current phase runs ended? */
int
WorldRebuildJob_TasksDone(struct WorldRebuildJob const* job);

/**
 * Record a new job, started at `now_us`, for a zone: the square list
 * (`chunk_count` pairs), the centre zone, and the instance grid when `zones`
 * is not NULL. Everything the last job counted is cleared. The job is not
 * pending until its gather is started (WorldRebuildJob_GatherStarted).
 */
void
WorldRebuildJob_Begin(
    struct WorldRebuildJob* job,
    int const* chunks_xz,
    int chunk_count,
    int zone_x,
    int zone_z,
    int32_t const* zones,
    uint64_t now_us);

/** The deadline for a job started at `now_us`. */
uint64_t
WorldRebuildJob_MustFinishBy(
    struct WorldRebuildJob const* job,
    uint64_t now_us);

/**
 * The gather `gather` was started on `job`: the job is pending, in phase
 * GATHER.
 */
void
WorldRebuildJob_GatherStarted(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* gather);

/** The gather has ended: the job is in phase STAGE, its gather gone. */
void
WorldRebuildJob_StageBegin(struct WorldRebuildJob* job);

/** The job's client `client` was started: the job is pending, in phase
 *  GATHER (its client gathers and has the scene built). */
void
WorldRebuildJob_ClientStarted(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* client);

/** The threaded client ended having lost its thread (thread_abandoned):
 *  the rebuild starts again inline from its gather, `gather` the job's new
 *  root. Phase GATHER again; the varps it took stay. */
void
WorldRebuildJob_ThreadAbandoned(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* gather);

/** Its client has begun reading the built scene into the staging World:
 *  phase STAGE, the client still running. */
void
WorldRebuildJob_ClientStaging(struct WorldRebuildJob* job);

/** Is `now_us` past the job's deadline? */
int
WorldRebuildJob_Overdue(
    struct WorldRebuildJob const* job,
    uint64_t now_us);

/** Promote the job. Returns 1 the first time, 0 when it already was. */
int
WorldRebuildJob_Promote(struct WorldRebuildJob* job);

/** The promoted job is waiting on a read. Returns 1 the first time. */
int
WorldRebuildJob_Stall(struct WorldRebuildJob* job);

/** One slice of `us` the job was given; `building`: in the staging build. */
void
WorldRebuildJob_NoteSlice(
    struct WorldRebuildJob* job,
    uint64_t us,
    int building);

/** One unit of the staging build ran. */
void
WorldRebuildJob_NoteBuildUnit(struct WorldRebuildJob* job);

/** One frame waited for the renderer's staged batch. */
void
WorldRebuildJob_NotePrepFrame(struct WorldRebuildJob* job);

/**
 * When a built job's swap happens (App_WorldJobPoll, app_world_job.c). The
 * swap waits for the renderer to have the staged scene prepared -- baked and on
 * the GPU whole -- and that wait holds no packet; it ends early, unprepared,
 * when the swap must happen now. Unprepared, the new scene takes the replace
 * path (nothing of it drawn until it is whole).
 */
enum WorldRebuildSwap
{
    WORLD_REBUILD_SWAP_WAIT,
    WORLD_REBUILD_SWAP_NOTHING_STAGED, /* built in place, unstaged, or forgotten */
    WORLD_REBUILD_SWAP_PREPARED,
    WORLD_REBUILD_SWAP_FORCED_RIG, /* the rig's framed window has ended */
    WORLD_REBUILD_SWAP_FORCED_WINDOW, /* full, or the local player left the old scene */
};

/** `staged`: a stage is open on the renderer for this job; `prepared`: the
 *  renderer says it is whole and up; `forced` (the rig) and `window_full` end
 *  the wait now. No clock ends it: a background rebuild swaps when it is
 *  ready, however long that takes (the owner, 2026-12-14). Pure. */
enum WorldRebuildSwap
WorldRebuildJob_SwapWhen(
    int staged,
    int prepared,
    int forced,
    int window_full);

/** "prepared", "forced_window", ...: the reports' name. */
char const*
WorldRebuildJob_SwapName(enum WorldRebuildSwap swap);

/** The staging scene cannot be held beside the live one. */
void
WorldRebuildJob_MarkCrowded(struct WorldRebuildJob* job);

/*
 * THE STAGE DECISION: may the next scene be built beside the drawn one (the
 * background stage), or must the commit build it in place (one long frame)?
 * Asked on what is MEASURED, each gate protecting one thing, in this order:
 *
 *   config    [memory] world_stage_mb=0: the revision never holds two scenes
 *             (a 64 MB client). A statement, not a measurement.
 *   elements  the scene's element id space (TORIDRAW_SCENE_MAX_ELEMENTS):
 *             live + the stage's estimate + the headroom one build unit and
 *             the live scene's spawns need <= the limit. Running out mid-
 *             build is not recoverable; it is an id space, not memory, so it
 *             is the same whatever the memory mode.
 *   heap      the heap's fixed budget (the web page's reservation; 0 where
 *             the heap is not a fixed reservation): the heap in use (the
 *             memory tree's process total, or the web allocator's break when
 *             higher) + the estimated CPU bytes of
 *             the second scene <= budget - margin. The margin covers what the
 *             tree does not track (the allocator's holes and headers, bare
 *             mallocs) and is larger in low memory mode. The absolute
 *             protection against growing the heap past what was reserved.
 *   device    a device that states its memory and has no fixed heap
 *             (Android): the world bytes two scenes hold <= the device's
 *             share (heap and GPU are one RAM there).
 *
 * The GPU's cap is NOT a gate: kept zones cost nothing and the renderer
 * bounds the stage's prebake by the cap itself, zone by zone
 * (trspk_bake.h, THE STAGE); what does not fit is baked after the present.
 * Pure: the caller measures, this compares.
 */
enum WorldRebuildStageGate
{
    WORLD_REBUILD_STAGE_FITS = 0,
    WORLD_REBUILD_STAGE_GATE_CONFIG,
    WORLD_REBUILD_STAGE_GATE_ELEMENTS,
    WORLD_REBUILD_STAGE_GATE_HEAP,
    WORLD_REBUILD_STAGE_GATE_DEVICE,
};

struct WorldRebuildStageAsk
{
    /** [memory] world_stage_mb=0. */
    int config_off;
    int elements_live;
    int elements_estimate;
    int elements_headroom;
    int elements_limit;
    /** Tracked heap in use (the memory tree's process total). */
    uint64_t heap_in_use;
    /** The heap's fixed budget; 0: none (the heap gate is not asked). */
    uint64_t heap_budget;
    uint64_t heap_margin;
    /** The second scene's estimated CPU bytes. */
    uint64_t heap_need;
    /** The device's rule; `device_cap` 0: none (not asked). */
    uint64_t device_in_use;
    uint64_t device_need;
    uint64_t device_cap;
};

enum WorldRebuildStageGate
WorldRebuildJob_StageDecide(struct WorldRebuildStageAsk const* ask);

/** "fits", "config", "elements", "heap", "device": the reports' name. */
char const*
WorldRebuildJob_StageGateName(enum WorldRebuildStageGate gate);

/*
 * The CPU bytes a staged scene costs, per element, as the session measured
 * it: the tracked heap just before the commit freed the old scene less the
 * tracked heap at the job's start (the second scene's elements, models,
 * world and whatever its gather made resident), over the staged scene's
 * elements. The decision uses the largest of the last few measured, or
 * `seed` before any (a figure measured offline; app_world_job.c says where).
 */
#define WORLD_REBUILD_STAGE_COST_KEPT 4

struct WorldRebuildStageCost
{
    uint32_t per_element[WORLD_REBUILD_STAGE_COST_KEPT];
    int count;
    int next;
};

void
WorldRebuildJob_StageCostNote(
    struct WorldRebuildStageCost* cost,
    uint64_t heap_start,
    uint64_t heap_both,
    int elements);

/** Bytes an element, the largest kept; `seed` with none. `*out_measured`: 1
 *  when it is a measurement. */
uint32_t
WorldRebuildJob_StageCostPerElement(
    struct WorldRebuildStageCost const* cost,
    uint32_t seed,
    int* out_measured);

/**
 * Copy `live`'s values for the staging build. The copy shares `live`'s type
 * tables, which must outlive it, and has no long arm, server values or
 * callbacks.
 */
void
WorldRebuildJob_TakeVarps(
    struct WorldRebuildJob* job,
    struct VarPManager const* live);

/** Free the staged values, when there are any. */
void
WorldRebuildJob_DropVarps(struct WorldRebuildJob* job);

/** The job was committed: it is idle. */
void
WorldRebuildJob_Committed(struct WorldRebuildJob* job);

/**
 * The pending job was cancelled, its tasks already gone: it is idle, with no
 * gather. Returns 1 when it had stalled (the caller
 * clears what the stall set).
 */
int
WorldRebuildJob_Cancelled(struct WorldRebuildJob* job);

#endif
