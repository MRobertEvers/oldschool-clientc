#ifndef SRC_ENGINE_WORLD_BUILDER_WORLD_REBUILD_JOB_H
#define SRC_ENGINE_WORLD_BUILDER_WORLD_REBUILD_JOB_H

/*
 * The background world rebuild, as the game sees one: whether a REBUILD is done in
 * the background at all, and what the pending one is for.
 *
 * In background mode a REBUILD becomes a job instead of a load awaited inline. The
 * job records the zone it is for -- the square list, the centre zone, the instance
 * grid when there is one -- and is pending until the commit or a cancel ends it.
 * Only one is ever pending. How far it has come, and what is done for it next, is the
 * world stream's (src/worldstream, app/app_world_stream.c), not this record's.
 *
 * A job has no deadline: it goes on until it is done (app_world_job.c NO DEADLINE).
 * One whose records are gathered here (`whole`) and that the owner needs now is
 * promoted: finished there and then.
 *
 * Every slice the background queue is given meanwhile is counted, summed and its
 * longest kept, for the timing report at the commit. The staged varps are the
 * REBUILD's values, copied when the job starts so one scene is built against one
 * varp state; the copy shares the live manager's type tables and owns only its
 * values.
 *
 * Nothing here reads a clock, runs a task, touches a scene or prints.
 */

#include "engine/world_builder/task_world_load.h"
#include "game/rs_pending.h"
#include "task_runner.h"
#include "varp/varp_manager.h"

#include <stdint.h>

struct ToriRS_Task;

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
    /** `whole`: what gathers its records, while it has not ended (job.join > 0). */
    struct ToriRS_Task* task;
    struct WorldLoadGatherReport report;
    int zone_x;
    int zone_z;
    int chunk_count;
    int chunks[WORLD_REBUILD_JOB_MAX_CHUNKS * 2];
    int have_zones;
    int32_t zones[WORLD_REBUILD_JOB_ZONES];
    /** A promoted job waiting on a read only the platform can answer. */
    int stalled;
    /* What the job cost, reported at the commit. */
    uint64_t t_begin_us;
    int slices;
    uint64_t slice_us_sum;
    uint64_t slice_us_max;

    /** The varps its multilocs are resolved against: the values at
     *  the job's start. Owns only `var` (stage_varps_taken). */
    struct VarPManager stage_varps;
    int stage_varps_taken;
    /** The revision has no memory for two of anything ([memory] world_stage_mb
     *  = 0): its records are gathered, and the commit builds the whole world
     *  where the old one was. */
    int whole;
    /* The units its region was made in. */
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

/** The job is pending. `task`: what gathers its records was started on `job`; NULL,
 *  its region is asked for elsewhere. */
void
WorldRebuildJob_Started(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* task);

/** Promote the job: the owner finishes it now. Returns 1 the first time, 0
 *  when it already was. */
int
WorldRebuildJob_Promote(struct WorldRebuildJob* job);

/** The promoted job is waiting on a read. Returns 1 the first time. */
int
WorldRebuildJob_Stall(struct WorldRebuildJob* job);

/** One slice of `us` the background queue was given while it is pending. */
void
WorldRebuildJob_NoteSlice(
    struct WorldRebuildJob* job,
    uint64_t us);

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
