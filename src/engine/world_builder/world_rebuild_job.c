#include "engine/world_builder/world_rebuild_job.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

void
WorldRebuildJob_Reset(struct WorldRebuildJob* job)
{
    assert(job);
    memset(job, 0, sizeof(*job));
}

void
WorldRebuildJob_Configure(
    struct WorldRebuildJob* job,
    int background,
    uint64_t deadline_us)
{
    assert(job);
    job->background = background;
    job->deadline_us = deadline_us;
}

int
WorldRebuildJob_Background(struct WorldRebuildJob const* job)
{
    assert(job);
    return job->background;
}

int
WorldRebuildJob_Wanted(
    struct WorldRebuildJob const* job,
    int editor,
    int scene_loaded)
{
    assert(job);
    if( !job->background )
        return 0;
    if( editor )
        return 0;
    if( !scene_loaded )
        return 0;
    /* The REBUILD arm cancels a pending job before it asks; a second job
     * would overwrite the first's record. */
    return !job->pending;
}

int
WorldRebuildJob_Pending(struct WorldRebuildJob const* job)
{
    assert(job);
    return job->pending;
}

int
WorldRebuildJob_Threaded(struct WorldRebuildJob const* job)
{
    assert(job);
    return job->pending && job->threaded;
}

int
WorldRebuildJob_Phase(struct WorldRebuildJob const* job)
{
    assert(job);
    return job->phase;
}

int
WorldRebuildJob_TasksDone(struct WorldRebuildJob const* job)
{
    assert(job);
    return ToriRS_TaskJob_Done(&job->job);
}

void
WorldRebuildJob_Begin(
    struct WorldRebuildJob* job,
    int const* chunks_xz,
    int chunk_count,
    int zone_x,
    int zone_z,
    int32_t const* zones,
    uint64_t now_us)
{
    assert(job);
    assert(chunks_xz);
    assert(chunk_count >= 0);
    assert(chunk_count <= WORLD_REBUILD_JOB_MAX_CHUNKS);
    assert(!job->pending);
    assert(job->phase == WORLD_REBUILD_JOB_IDLE);
    assert(!job->stage_world);

    memset(&job->report, 0, sizeof(job->report));
    job->zone_x = zone_x;
    job->zone_z = zone_z;
    job->chunk_count = chunk_count;
    memcpy(job->chunks, chunks_xz, (size_t)chunk_count * 2 * sizeof(int));
    job->have_zones = zones != NULL;
    if( zones )
        memcpy(job->zones, zones, sizeof(job->zones));
    job->stalled = 0;
    job->t_begin_us = now_us;
    job->slices = 0;
    job->slice_us_sum = 0;
    job->slice_us_max = 0;
    job->build_slices = 0;
    job->build_slice_us_sum = 0;
    job->build_slice_us_max = 0;
    job->build_units = 0;
    job->prep_frames = 0;
    job->stage_crowded = 0;
    job->stage_gate = WORLD_REBUILD_STAGE_FITS;
    job->thread_why = "";
    job->heap_at_start = 0u;
    job->heap_both = 0u;
    job->ended = WORLD_REBUILD_JOB_ENDED_NOT;
}

uint64_t
WorldRebuildJob_MustFinishBy(
    struct WorldRebuildJob const* job,
    uint64_t now_us)
{
    assert(job);
    return now_us + job->deadline_us;
}

void
WorldRebuildJob_GatherStarted(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* gather)
{
    assert(job);
    assert(gather);
    assert(!job->pending);
    assert(job->phase == WORLD_REBUILD_JOB_IDLE);
    job->gather = gather;
    job->phase = WORLD_REBUILD_JOB_GATHER;
    job->pending = 1;
    job->threaded = 0;
    job->thread_abandoned = 0;
}

void
WorldRebuildJob_ThreadAbandoned(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* gather)
{
    assert(job);
    assert(gather);
    assert(job->pending);
    assert(job->threaded);
    assert(job->thread_abandoned);
    assert(!job->client);
    assert(!job->stage_world);
    assert(ToriRS_TaskJob_Done(&job->job));
    job->gather = gather;
    job->phase = WORLD_REBUILD_JOB_GATHER;
    job->threaded = 0;
    job->thread_abandoned = 0;
    job->stage_crowded = 0;
}

void
WorldRebuildJob_ClientStarted(
    struct WorldRebuildJob* job,
    struct ToriRS_Task* client)
{
    assert(job);
    assert(client);
    assert(!job->pending);
    assert(job->phase == WORLD_REBUILD_JOB_IDLE);
    job->client = client;
    job->gather = NULL;
    job->phase = WORLD_REBUILD_JOB_GATHER;
    job->pending = 1;
    job->threaded = 1;
    job->thread_abandoned = 0;
}

void
WorldRebuildJob_ClientStaging(struct WorldRebuildJob* job)
{
    assert(job);
    assert(job->client);
    assert(job->phase == WORLD_REBUILD_JOB_GATHER);
    assert(!job->stage_world);
    job->phase = WORLD_REBUILD_JOB_STAGE;
}

void
WorldRebuildJob_StageBegin(struct WorldRebuildJob* job)
{
    assert(job);
    assert(job->phase == WORLD_REBUILD_JOB_GATHER);
    assert(ToriRS_TaskJob_Done(&job->job));
    assert(!job->stage_world);
    assert(!job->stage_builder);
    job->gather = NULL;
    job->phase = WORLD_REBUILD_JOB_STAGE;
}

int
WorldRebuildJob_Overdue(
    struct WorldRebuildJob const* job,
    uint64_t now_us)
{
    assert(job);
    return now_us >= job->job.must_finish_by_us;
}

int
WorldRebuildJob_Promote(struct WorldRebuildJob* job)
{
    assert(job);
    if( job->job.promoted )
        return 0;
    job->job.promoted = 1;
    return 1;
}

int
WorldRebuildJob_Stall(struct WorldRebuildJob* job)
{
    assert(job);
    if( job->stalled )
        return 0;
    job->stalled = 1;
    return 1;
}

void
WorldRebuildJob_NoteSlice(
    struct WorldRebuildJob* job,
    uint64_t us,
    int building)
{
    assert(job);
    job->slices++;
    job->slice_us_sum += us;
    if( us > job->slice_us_max )
        job->slice_us_max = us;
    if( building )
    {
        job->build_slices++;
        job->build_slice_us_sum += us;
        if( us > job->build_slice_us_max )
            job->build_slice_us_max = us;
    }
}

void
WorldRebuildJob_NoteBuildUnit(struct WorldRebuildJob* job)
{
    assert(job);
    job->build_units++;
}

enum WorldRebuildSwap
WorldRebuildJob_SwapWhen(
    int staged,
    int prepared,
    int forced,
    int window_full,
    uint64_t now_us,
    uint64_t swap_by_us)
{
    if( !staged )
        return WORLD_REBUILD_SWAP_NOTHING_STAGED;
    if( prepared )
        return WORLD_REBUILD_SWAP_PREPARED;
    if( forced )
        return WORLD_REBUILD_SWAP_FORCED_RIG;
    if( window_full )
        return WORLD_REBUILD_SWAP_FORCED_WINDOW;
    if( now_us >= swap_by_us )
        return WORLD_REBUILD_SWAP_FORCED_DEADLINE;
    return WORLD_REBUILD_SWAP_WAIT;
}

char const*
WorldRebuildJob_SwapName(enum WorldRebuildSwap swap)
{
    static char const* const names[] = {
        "wait", "nothing_staged", "prepared", "forced_rig", "forced_window", "forced_deadline",
    };
    assert((unsigned)swap < sizeof(names) / sizeof(names[0]));
    return names[swap];
}

void
WorldRebuildJob_NotePrepFrame(struct WorldRebuildJob* job)
{
    assert(job);
    job->prep_frames++;
}

void
WorldRebuildJob_MarkCrowded(struct WorldRebuildJob* job)
{
    assert(job);
    job->stage_crowded = 1;
}

enum WorldRebuildStageGate
WorldRebuildJob_StageDecide(struct WorldRebuildStageAsk const* ask)
{
    assert(ask);
    assert(ask->elements_limit > 0);
    assert(ask->elements_headroom >= 0);
    if( ask->config_off )
        return WORLD_REBUILD_STAGE_GATE_CONFIG;
    if( (int64_t)ask->elements_live + ask->elements_estimate + ask->elements_headroom > ask->elements_limit )
        return WORLD_REBUILD_STAGE_GATE_ELEMENTS;
    if( ask->heap_budget > 0u &&
        (ask->heap_budget <= ask->heap_margin ||
            ask->heap_in_use + ask->heap_need > ask->heap_budget - ask->heap_margin) )
        return WORLD_REBUILD_STAGE_GATE_HEAP;
    if( ask->device_cap > 0u &&
        (ask->device_need > ask->device_cap || ask->device_in_use > ask->device_cap - ask->device_need) )
        return WORLD_REBUILD_STAGE_GATE_DEVICE;
    return WORLD_REBUILD_STAGE_FITS;
}

char const*
WorldRebuildJob_StageGateName(enum WorldRebuildStageGate gate)
{
    static char const* const names[] = { "fits", "config", "elements", "heap", "device" };
    assert((unsigned)gate < sizeof(names) / sizeof(names[0]));
    return names[gate];
}

void
WorldRebuildJob_StageCostNote(
    struct WorldRebuildStageCost* cost,
    uint64_t heap_start,
    uint64_t heap_both,
    int elements)
{
    uint64_t per;

    assert(cost);
    /* Nothing staged, or the heap fell meanwhile (a trim): nothing learnt. */
    if( elements <= 0 || heap_both <= heap_start )
        return;
    per = (heap_both - heap_start) / (uint64_t)elements;
    cost->per_element[cost->next] = per > UINT32_MAX ? UINT32_MAX : (uint32_t)per;
    cost->next = (cost->next + 1) % WORLD_REBUILD_STAGE_COST_KEPT;
    if( cost->count < WORLD_REBUILD_STAGE_COST_KEPT )
        cost->count++;
}

uint32_t
WorldRebuildJob_StageCostPerElement(
    struct WorldRebuildStageCost const* cost,
    uint32_t seed,
    int* out_measured)
{
    uint32_t most = 0u;

    assert(cost);
    assert(out_measured);
    *out_measured = cost->count > 0;
    if( cost->count == 0 )
        return seed;
    for( int i = 0; i < cost->count; i++ )
        if( cost->per_element[i] > most )
            most = cost->per_element[i];
    return most;
}

void
WorldRebuildJob_TakeVarps(
    struct WorldRebuildJob* job,
    struct VarPManager const* live)
{
    assert(job);
    assert(live);
    assert(!job->stage_varps_taken);
    /* The type tables are the live manager's and outlive the job; only the
     * values are the job's. Nothing writes through the copy: the builder
     * reads varbits and varps and nothing else (VarPManager_ResolveTransform),
     * so the long arm, the server values and the callbacks stay empty. */
    job->stage_varps = *live;
    job->stage_varps.var = NULL;
    job->stage_varps.var_serv = NULL;
    job->stage_varps.var_long = NULL;
    job->stage_varps.var_long_serv = NULL;
    job->stage_varps.var_long_set = NULL;
    job->stage_varps.var_long_count = 0;
    job->stage_varps.change_fn = NULL;
    job->stage_varps.change_userdata = NULL;
    job->stage_varps.server_update_fn = NULL;
    job->stage_varps.server_update_userdata = NULL;
    if( live->varp_count > 0 )
    {
        size_t const bytes = (size_t)live->varp_count * sizeof(int);
        job->stage_varps.var = ToriMem_Alloc(ToriMem_Scene(), bytes);
        assert(job->stage_varps.var);
        memcpy(job->stage_varps.var, live->var, bytes);
    }
    job->stage_varps_taken = 1;
}

void
WorldRebuildJob_DropVarps(struct WorldRebuildJob* job)
{
    assert(job);
    if( !job->stage_varps_taken )
        return;
    ToriMem_Free(ToriMem_Scene(), job->stage_varps.var);
    memset(&job->stage_varps, 0, sizeof(job->stage_varps));
    job->stage_varps_taken = 0;
}

void
WorldRebuildJob_Committed(struct WorldRebuildJob* job)
{
    assert(job);
    assert(job->pending);
    assert(job->phase == WORLD_REBUILD_JOB_STAGE);
    job->pending = 0;
    job->stalled = 0;
    job->phase = WORLD_REBUILD_JOB_IDLE;
    job->ended = WORLD_REBUILD_JOB_ENDED_COMMITTED;
}

int
WorldRebuildJob_Cancelled(struct WorldRebuildJob* job)
{
    int stalled;

    assert(job);
    assert(job->pending);
    assert(ToriRS_TaskJob_Done(&job->job));
    assert(!job->client);
    job->gather = NULL;
    job->pending = 0;
    job->phase = WORLD_REBUILD_JOB_IDLE;
    job->ended = WORLD_REBUILD_JOB_ENDED_CANCELLED;
    stalled = job->stalled;
    job->stalled = 0;
    return stalled;
}
