/*
 * The background world rebuild's record, driven with made-up times, task
 * pointers and varps: no runner, no scene, no App.
 * `make -C src test-world-rebuild-job`.
 */
#include "engine/world_builder/world_rebuild_job.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

enum
{
    DEADLINE_US = 600000,
    START_AT = 1000000,
};

/* Stand-ins for the gather task: only their addresses are kept. */
static struct ToriRS_Task* const GATHER = (struct ToriRS_Task*)(uintptr_t)0x1000;

static int const CHUNKS[] = { 50, 50, 50, 51, 51, 50 };

static void
configured(
    struct WorldRebuildJob* job,
    int background)
{
    memset(job, 0x5a, sizeof(*job));
    WorldRebuildJob_Reset(job);
    WorldRebuildJob_Configure(job, background, DEADLINE_US);
}

/* A job through its gather's start: pending, GATHER, its task counted. */
static void
gathering(
    struct WorldRebuildJob* job,
    int32_t const* zones)
{
    WorldRebuildJob_Begin(job, CHUNKS, 3, 400, 410, zones, START_AT);
    /* What ToriRS_TaskJob_Start records. */
    job->job.join = 1;
    job->job.must_finish_by_us = WorldRebuildJob_MustFinishBy(job, START_AT);
    job->job.promoted = 0;
    WorldRebuildJob_GatherStarted(job, GATHER);
}

static void
test_a_reset_job_is_idle_and_blocking(void)
{
    struct WorldRebuildJob job;

    configured(&job, 0);
    WorldRebuildJob_Reset(&job);
    TEST_ASSERT(!WorldRebuildJob_Pending(&job), "a reset job is not pending");
    TEST_ASSERT(WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_IDLE, "a reset job is idle");
    TEST_ASSERT(!WorldRebuildJob_Background(&job), "a reset job is blocking");
    TEST_ASSERT(WorldRebuildJob_TasksDone(&job), "a reset job runs nothing");
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 0, 1), "blocking mode never wants a job");
}

static void
test_the_wanted_rule(void)
{
    struct WorldRebuildJob job;

    configured(&job, 1);
    TEST_ASSERT(WorldRebuildJob_Background(&job), "configured background");
    TEST_ASSERT(WorldRebuildJob_Wanted(&job, 0, 1), "a loaded scene, whatever its tick holds");
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 1, 1), "not for the editor");
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 0, 0), "not onto no scene");
    gathering(&job, NULL);
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 0, 1), "not while one is pending");

    configured(&job, 0);
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 0, 1), "blocking mode wants nothing");
}

static void
test_begin_records_the_zone_and_clears_the_last_job(void)
{
    struct WorldRebuildJob job;
    int32_t zones[WORLD_REBUILD_JOB_ZONES];

    configured(&job, 1);
    for( int i = 0; i < WORLD_REBUILD_JOB_ZONES; i++ )
        zones[i] = i * 7;
    job.slices = 9;
    job.slice_us_sum = 9;
    job.slice_us_max = 9;
    job.build_slices = 9;
    job.build_slice_us_sum = 9;
    job.build_slice_us_max = 9;
    job.build_units = 9;
    job.prep_frames = 9;
    job.stage_crowded = 1;
    job.stalled = 1;
    job.report.done = 1;
    job.report.locs = 9;

    WorldRebuildJob_Begin(&job, CHUNKS, 3, 400, 410, zones, START_AT);
    TEST_ASSERT(job.zone_x == 400 && job.zone_z == 410, "the centre zone");
    TEST_ASSERT(job.chunk_count == 3, "the square count");
    TEST_ASSERT(memcmp(job.chunks, CHUNKS, sizeof(CHUNKS)) == 0, "the squares");
    TEST_ASSERT(job.have_zones, "an instance grid was given");
    TEST_ASSERT(memcmp(job.zones, zones, sizeof(zones)) == 0, "the grid is copied");
    TEST_ASSERT(job.t_begin_us == START_AT, "the start time");
    TEST_ASSERT(job.slices == 0 && job.slice_us_sum == 0 && job.slice_us_max == 0, "slices cleared");
    TEST_ASSERT(
        job.build_slices == 0 && job.build_slice_us_sum == 0 && job.build_slice_us_max == 0,
        "build slices cleared");
    TEST_ASSERT(job.build_units == 0 && job.prep_frames == 0, "units and prep frames cleared");
    TEST_ASSERT(!job.stage_crowded && !job.stalled, "flags cleared");
    TEST_ASSERT(!job.report.done && job.report.locs == 0, "the report cleared");
    TEST_ASSERT(!WorldRebuildJob_Pending(&job), "not pending before its gather starts");

    zones[0] = -1;
    TEST_ASSERT(job.zones[0] == 0, "the caller's grid is not kept by reference");

    configured(&job, 1);
    job.zones[5] = 1234;
    WorldRebuildJob_Begin(&job, CHUNKS, 2, -1, -1, NULL, START_AT);
    TEST_ASSERT(!job.have_zones, "no grid");
    TEST_ASSERT(job.zones[5] == 1234, "no grid leaves the old one alone");
    TEST_ASSERT(job.zone_x == -1, "a square list load");
}

static void
test_the_phases(void)
{
    struct WorldRebuildJob job;

    configured(&job, 1);
    gathering(&job, NULL);
    TEST_ASSERT(WorldRebuildJob_Pending(&job), "pending once its gather starts");
    TEST_ASSERT(WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_GATHER, "gathering");
    TEST_ASSERT(job.gather == GATHER, "the gather is kept");
    TEST_ASSERT(!WorldRebuildJob_TasksDone(&job), "the gather is running");
    TEST_ASSERT(
        job.job.must_finish_by_us == START_AT + DEADLINE_US, "the deadline counts from the start");

    job.job.join = 0;
    TEST_ASSERT(WorldRebuildJob_TasksDone(&job), "the gather ended");
    WorldRebuildJob_StageBegin(&job);
    TEST_ASSERT(WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_STAGE, "staging");
    TEST_ASSERT(job.gather == NULL, "the gather is gone");
    TEST_ASSERT(WorldRebuildJob_Pending(&job), "still pending while it stages");

    WorldRebuildJob_Committed(&job);
    TEST_ASSERT(!WorldRebuildJob_Pending(&job), "committed: not pending");
    TEST_ASSERT(WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_IDLE, "committed: idle");
}

static void
test_the_deadline_promotion_and_stall(void)
{
    struct WorldRebuildJob job;

    configured(&job, 1);
    gathering(&job, NULL);
    TEST_ASSERT(!WorldRebuildJob_Overdue(&job, START_AT + DEADLINE_US - 1), "before the deadline");
    TEST_ASSERT(WorldRebuildJob_Overdue(&job, START_AT + DEADLINE_US), "at the deadline");
    TEST_ASSERT(WorldRebuildJob_Promote(&job) == 1, "promoted the first time");
    TEST_ASSERT(job.job.promoted == 1, "the task job records it");
    TEST_ASSERT(WorldRebuildJob_Promote(&job) == 0, "promoted once");
    TEST_ASSERT(WorldRebuildJob_Stall(&job) == 1, "stalled the first time");
    TEST_ASSERT(WorldRebuildJob_Stall(&job) == 0, "stalled once");

    job.job.join = 0;
    WorldRebuildJob_StageBegin(&job);
    WorldRebuildJob_Committed(&job);
    TEST_ASSERT(job.stalled == 0, "the commit clears the stall");
}

static void
test_the_slice_counts(void)
{
    struct WorldRebuildJob job;

    configured(&job, 1);
    gathering(&job, NULL);
    WorldRebuildJob_NoteSlice(&job, 300, 0);
    WorldRebuildJob_NoteSlice(&job, 900, 0);
    WorldRebuildJob_NoteSlice(&job, 500, 1);
    WorldRebuildJob_NoteSlice(&job, 200, 1);
    TEST_ASSERT(job.slices == 4, "every slice is counted");
    TEST_ASSERT(job.slice_us_sum == 1900, "and summed");
    TEST_ASSERT(job.slice_us_max == 900, "and the longest kept");
    TEST_ASSERT(job.build_slices == 2, "the build's own slices are counted");
    TEST_ASSERT(job.build_slice_us_sum == 700, "and summed");
    TEST_ASSERT(job.build_slice_us_max == 500, "and the longest kept");

    WorldRebuildJob_NoteBuildUnit(&job);
    WorldRebuildJob_NoteBuildUnit(&job);
    WorldRebuildJob_NotePrepFrame(&job);
    TEST_ASSERT(job.build_units == 2, "build units");
    TEST_ASSERT(job.prep_frames == 1, "prep frames");
    TEST_ASSERT(!job.stage_crowded, "not crowded");
    WorldRebuildJob_MarkCrowded(&job);
    TEST_ASSERT(job.stage_crowded, "crowded");
}

static void
test_a_cancel(void)
{
    struct WorldRebuildJob job;

    configured(&job, 1);
    gathering(&job, NULL);
    job.job.join = 0;
    TEST_ASSERT(WorldRebuildJob_Cancelled(&job) == 0, "it had not stalled");
    TEST_ASSERT(!WorldRebuildJob_Pending(&job), "cancelled: not pending");
    TEST_ASSERT(WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_IDLE, "cancelled: idle");
    TEST_ASSERT(job.gather == NULL, "cancelled: no gather");

    gathering(&job, NULL);
    TEST_ASSERT(WorldRebuildJob_Stall(&job), "stalls");
    job.job.join = 0;
    WorldRebuildJob_StageBegin(&job);
    TEST_ASSERT(WorldRebuildJob_Cancelled(&job) == 1, "a stalled job says so");
    TEST_ASSERT(job.stalled == 0, "and the stall is cleared");
}

/* One rebuild at a time: a REBUILD arriving while a job is pending is not
 * a second job (Wanted refuses while one is pending); the REBUILD arm cancels
 * the pending one first, and the record then takes the new one from clean --
 * its zone, a fresh deadline, no stall carried over. */
static void
test_a_cancel_then_a_new_job(void)
{
    struct WorldRebuildJob job;
    int32_t zones[WORLD_REBUILD_JOB_ZONES];

    configured(&job, 1);
    gathering(&job, NULL);
    TEST_ASSERT(!WorldRebuildJob_Wanted(&job, 0, 1), "no second job while one is pending");
    TEST_ASSERT(WorldRebuildJob_Stall(&job), "the first stalls");
    job.job.join = 0;
    (void)WorldRebuildJob_Cancelled(&job);
    TEST_ASSERT(WorldRebuildJob_Wanted(&job, 0, 1), "cancelled: the new REBUILD may be a job");

    memset(zones, 0, sizeof(zones));
    WorldRebuildJob_Begin(&job, CHUNKS, 3, 370, 422, zones, START_AT + 3000);
    job.job.join = 1;
    job.job.must_finish_by_us = WorldRebuildJob_MustFinishBy(&job, START_AT + 3000);
    WorldRebuildJob_GatherStarted(&job, GATHER);
    TEST_ASSERT(WorldRebuildJob_Pending(&job) && WorldRebuildJob_Phase(&job) == WORLD_REBUILD_JOB_GATHER,
        "the new job is gathering");
    TEST_ASSERT(job.zone_x == 370 && job.zone_z == 422, "for the new zone");
    TEST_ASSERT(!job.stalled, "with no stall carried over");
    TEST_ASSERT(job.job.must_finish_by_us == START_AT + 3000 + DEADLINE_US, "and its own deadline");
}

static void
test_the_staged_varps(void)
{
    struct WorldRebuildJob job;
    struct VarPManager live;
    struct VarPType types[3];
    int values[3] = { 4, 5, 6 };
    int serv[3] = { 1, 1, 1 };

    configured(&job, 1);
    memset(&live, 0, sizeof(live));
    memset(types, 0, sizeof(types));
    live.varp_types = types;
    live.varp_type_count = 3;
    live.varp_count = 3;
    live.var = values;
    live.var_serv = serv;
    live.var_long_count = 2;
    live.change_userdata = &live;
    live.server_update_userdata = &live;

    WorldRebuildJob_DropVarps(&job);
    TEST_ASSERT(!job.stage_varps_taken, "dropping nothing is nothing");

    WorldRebuildJob_TakeVarps(&job, &live);
    TEST_ASSERT(job.stage_varps_taken, "taken");
    TEST_ASSERT(job.stage_varps.varp_types == types, "the type tables are shared");
    TEST_ASSERT(job.stage_varps.varp_count == 3, "the count is the live one");
    TEST_ASSERT(job.stage_varps.var != values, "the values are the job's own");
    TEST_ASSERT(memcmp(job.stage_varps.var, values, sizeof(values)) == 0, "copied");
    TEST_ASSERT(job.stage_varps.var_serv == NULL, "no server values");
    TEST_ASSERT(job.stage_varps.var_long_count == 0, "no long arm");
    TEST_ASSERT(job.stage_varps.change_userdata == NULL, "no change callback");
    TEST_ASSERT(job.stage_varps.server_update_userdata == NULL, "no server callback");
    values[1] = 99;
    TEST_ASSERT(job.stage_varps.var[1] == 5, "a later write does not reach the copy");

    WorldRebuildJob_DropVarps(&job);
    TEST_ASSERT(!job.stage_varps_taken, "dropped");
    TEST_ASSERT(job.stage_varps.var == NULL, "the values are freed");

    live.varp_count = 0;
    WorldRebuildJob_TakeVarps(&job, &live);
    TEST_ASSERT(job.stage_varps_taken, "taken with no values");
    TEST_ASSERT(job.stage_varps.var == NULL, "nothing to copy");
    WorldRebuildJob_DropVarps(&job);
}

static void
test_the_swap_waits_only_for_the_renderer_and_never_past_a_forced_swap(void)
{
    uint64_t const by = 3000000u;

    printf("TEST: the swap waits for \"prepared\", and a forced swap goes unprepared\n");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(0, 0, 0, 0, 0u, by) == WORLD_REBUILD_SWAP_NOTHING_STAGED,
        "nothing staged: swap at once");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 0, 0, 0, by - 1u, by) == WORLD_REBUILD_SWAP_WAIT,
        "staged, unprepared, nothing forcing: wait");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 1, 0, 0, 0u, by) == WORLD_REBUILD_SWAP_PREPARED, "prepared: swap");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 1, 1, 1, by, by) == WORLD_REBUILD_SWAP_PREPARED,
        "prepared wins over a forced swap (it is drawn whole)");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 0, 0, 1, 0u, by) == WORLD_REBUILD_SWAP_FORCED_WINDOW,
        "a full window (or the player off the old scene) swaps now, unprepared");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 0, 0, 0, by, by) == WORLD_REBUILD_SWAP_FORCED_DEADLINE,
        "the swap's deadline swaps now, unprepared");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(1, 0, 1, 0, 0u, by) == WORLD_REBUILD_SWAP_FORCED_RIG,
        "the rig's framed window swaps at its end, unprepared");
    TEST_ASSERT(WorldRebuildJob_SwapWhen(0, 0, 1, 1, by, by) == WORLD_REBUILD_SWAP_NOTHING_STAGED,
        "nothing staged is not a forced swap");
    TEST_ASSERT(strcmp(WorldRebuildJob_SwapName(WORLD_REBUILD_SWAP_FORCED_WINDOW), "forced_window") == 0, "names");
}

/* The decision's inputs for a dense region (Varrock, the recording of
 * 2026-12-13) on a phone's 512 MB reservation: 29,314 elements live, about
 * as many staged, a 104-tile scene's headroom. */
static struct WorldRebuildStageAsk
a_varrock_ask(void)
{
    struct WorldRebuildStageAsk ask;

    memset(&ask, 0, sizeof(ask));
    ask.elements_live = 29314;
    ask.elements_estimate = 29275;
    ask.elements_headroom = 104 * 104 + 4096;
    ask.elements_limit = 131072;
    ask.heap_in_use = 212ull << 20;
    ask.heap_budget = 512ull << 20;
    ask.heap_margin = 64ull << 20;
    ask.heap_need = 60ull << 20;
    return ask;
}

static void
test_the_stage_decision_is_on_what_is_measured(void)
{
    struct WorldRebuildStageAsk ask;

    printf("TEST: the stage decision, gate by gate, on measured memory\n");
    ask = a_varrock_ask();
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS,
        "the phone's Varrock rebuild stages: 73,501 of 131,072 elements, 212 + 60 MB of 512 - 64");
    ask.elements_limit = 65536;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_ELEMENTS,
        "the old low-memory bound of 65,536 elements is what refused it (73,501)");

    ask = a_varrock_ask();
    ask.elements_live = 131072 - 29275 - 14912;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS, "the id space exactly full fits");
    ask.elements_live++;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_ELEMENTS, "one more slot does not");

    ask = a_varrock_ask();
    ask.heap_in_use = (512ull - 64ull - 60ull) << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS, "the heap exactly to its margin fits");
    ask.heap_in_use += 1u;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_HEAP, "a byte into the margin does not");
    ask.heap_margin = 128ull << 20;
    ask.heap_in_use = 212ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS,
        "low memory's larger margin still stages the phone's rebuild (212 + 60 <= 384)");
    ask.heap_in_use = 330ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_HEAP,
        "...and refuses it once the heap is fuller (330 + 60 > 384)");
    ask.heap_budget = 0u;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS,
        "no fixed heap budget (native): the heap gate is not asked");
    ask.heap_budget = 64ull << 20;
    ask.heap_margin = 64ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_HEAP,
        "a budget no larger than its margin holds no stage");

    ask = a_varrock_ask();
    ask.heap_budget = 0u;
    ask.device_cap = 256ull << 20;
    ask.device_in_use = 57ull << 20;
    ask.device_need = 57ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_FITS, "a 2 GB device stages two 57 MB scenes");
    ask.device_in_use = 200ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_DEVICE,
        "...not past an eighth of its memory");
    ask.device_in_use = 0u;
    ask.device_need = 300ull << 20;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_DEVICE,
        "a need larger than the cap alone is refused (no wrap)");

    ask = a_varrock_ask();
    ask.config_off = 1;
    ask.elements_live = 1000000;
    TEST_ASSERT(WorldRebuildJob_StageDecide(&ask) == WORLD_REBUILD_STAGE_GATE_CONFIG,
        "[memory] world_stage_mb=0 is named first, before any measurement");
    TEST_ASSERT(strcmp(WorldRebuildJob_StageGateName(WORLD_REBUILD_STAGE_GATE_HEAP), "heap") == 0, "names");
    TEST_ASSERT(strcmp(WorldRebuildJob_StageGateName(WORLD_REBUILD_STAGE_FITS), "fits") == 0, "names");
}

static void
test_the_stage_cost_is_learnt_from_staged_rebuilds(void)
{
    struct WorldRebuildStageCost cost;
    int measured = -1;

    printf("TEST: a staged scene's CPU bytes an element, measured, largest of the last few\n");
    memset(&cost, 0, sizeof(cost));
    TEST_ASSERT(WorldRebuildJob_StageCostPerElement(&cost, 2000u, &measured) == 2000u && !measured,
        "nothing measured: the seed, said to be one");
    WorldRebuildJob_StageCostNote(&cost, 200u << 20, 260u << 20, 30000);
    TEST_ASSERT(WorldRebuildJob_StageCostPerElement(&cost, 2000u, &measured) == (60u << 20) / 30000u && measured,
        "one staged rebuild: its growth over its elements");
    WorldRebuildJob_StageCostNote(&cost, 200u << 20, 220u << 20, 30000);
    TEST_ASSERT(WorldRebuildJob_StageCostPerElement(&cost, 2000u, &measured) == (60u << 20) / 30000u,
        "a cheaper one does not lower it: the largest kept");
    WorldRebuildJob_StageCostNote(&cost, 300u << 20, 250u << 20, 30000);
    WorldRebuildJob_StageCostNote(&cost, 300u << 20, 400u << 20, 0);
    TEST_ASSERT(cost.count == 2, "a heap that fell, or nothing staged, teaches nothing");
    for( int i = 0; i < WORLD_REBUILD_STAGE_COST_KEPT; i++ )
        WorldRebuildJob_StageCostNote(&cost, 0u, 10000u, 10);
    TEST_ASSERT(WorldRebuildJob_StageCostPerElement(&cost, 2000u, &measured) == 1000u,
        "the oldest are forgotten once the last few are cheaper");
}

int
main(void)
{
    test_the_stage_decision_is_on_what_is_measured();
    test_the_stage_cost_is_learnt_from_staged_rebuilds();
    test_a_reset_job_is_idle_and_blocking();
    test_the_wanted_rule();
    test_begin_records_the_zone_and_clears_the_last_job();
    test_the_phases();
    test_the_deadline_promotion_and_stall();
    test_the_slice_counts();
    test_a_cancel();
    test_a_cancel_then_a_new_job();
    test_the_staged_varps();
    test_the_swap_waits_only_for_the_renderer_and_never_past_a_forced_swap();
    if( g_failures )
    {
        printf("world_rebuild_job_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("world_rebuild_job_test: ok\n");
    return 0;
}
