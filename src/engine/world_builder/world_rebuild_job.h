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
 * is held, and no job is pending already. A job has no deadline: it goes on
 * until it is done (app_world_job.c NO DEADLINE). One the owner needs now --
 * a frame-locked run's full window, the rig's framed window -- is promoted:
 * finished there and then.
 *
 * Every slice the job is given is counted, summed and its longest kept, and
 * the staging build's slices again on their own, for the timing report at the
 * commit. The staged varps are the REBUILD's values, copied when the job
 * starts so one scene is built against one varp state; the copy shares the
 * live manager's type tables and owns only its values.
 *
 * Nothing here reads a clock, runs a task, touches a scene or prints. The
 * caller reads the environment for the mode, passes the time,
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
    /* Its region is being made. */
    WORLD_REBUILD_JOB_GATHER = 1,
    /* It is made, and being read into a world of the job's. */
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

    int pending;
    struct ToriRS_TaskJob job;
    /** What makes and reads the region, while it has not ended (job.join > 0). */
    struct ToriRS_Task* task;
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
    /** What the region is read into (phase STAGE, until the commit or a cancel):
     *  a World and a WorldBuilder of the job's own, then swapped in. */
    struct World* stage_world;
    struct WorldBuilder* stage_builder;
    /** The varps the staging build resolves multilocs against: the values at
     *  the job's start. Owns only `var` (stage_varps_taken). */
    struct VarPManager stage_varps;
    int stage_varps_taken;
    /** The old picture goes before the region is read, at the commit: there is
     *  no room for both, in memory or among the scene's element ids. */
    int in_place;
    /** The revision has no memory for two of anything ([memory] world_stage_mb
     *  = 0): its records are gathered, and the commit builds the whole world
     *  where the old one was. */
    int whole;
    /* The staging build's own slices. */
    int build_slices;
    uint64_t build_slice_us_sum;
    uint64_t build_slice_us_max;
    int build_units;
    /** How the last job ended (WORLD_REBUILD_JOB_ENDED_*): kept while idle,
     *  for the summary of its frames after the present. */
    int ended;
    /** The job listed in the pending index as the rebuild of the root view
     *  (RS_PENDING_KIND_REBUILD), from its start to its commit or cancel, so a
     *  continuation waits on it by name (PT_APP_CONTINUATION_AWAIT_VIEW_REBUILT). The
     *  App lists it (App_ViewRebuildBegin); nothing here touches it. */
    struct RS_Continuation rebuild;
};

/** No job, nothing counted, blocking mode. */
void
WorldRebuildJob_Reset(struct WorldRebuildJob* job);

/** The mode: background or blocking. */
void
WorldRebuildJob_Configure(
    struct WorldRebuildJob* job,
    int background);

int
WorldRebuildJob_Background(struct WorldRebuildJob const* job);

/**
 * Should the REBUILD about to be applied be a background job?
 *
 * `editor`: the editor is running (its scenes are its own). A first load is a
 * job too: with no scene to go on in, the packets behind it wait for its
 * region, and no longer. Nothing is held behind any other job,
 * so what the REBUILD's server tick holds or what scripts wait does not
 * matter to it. Not while one is pending: the REBUILD that arrives then
 * cancels it first (task_gameproto_exec.c).
 */
int
WorldRebuildJob_Wanted(
    struct WorldRebuildJob const* job,
    int editor);

int
WorldRebuildJob_Pending(struct WorldRebuildJob const* job);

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
 * pending until its task is started (WorldRebuildJob_Started).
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

/**
 * `task` was started on `job`: the job is pending, in phase
 * GATHER.
 */
void
WorldRebuildJob_Started(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* task);

/** Its region is made: phase STAGE. */
void
WorldRebuildJob_StageBegin(struct WorldRebuildJob* job);

/** Promote the job: the owner finishes it now. Returns 1 the first time, 0
 *  when it already was. */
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
