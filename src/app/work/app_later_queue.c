/*
 * THE LATER QUEUE: work nobody waits for. A task is put on it here, and it is run here: a unit at a
 * time, while the frame's ledger says that there is room.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "telemetry/telemetry.h"

#include <assert.h>

void
App_TaskDetach(
    struct App* app,
    struct ToriRS_Task* task)
{
    assert(app);
    assert(task);
    assert(app->background_runner.queue);
    assert(app->background_runner.queue->deferred);
    /* THE ONE PLACE a detached task is queued: the DEFERRED queue (the
     * background queue). Nothing awaits it, so nothing holds a frame for it:
     * the queue's one slice a frame, after the draw, steps every ready task
     * at least once and goes round again while the slice lasts. What it
     * awaits by Task_Spawn or inline goes with it; what it asks the assets
     * table for does not -- those are table loads on the parallel queue,
     * always pumped, and it simply waits on them. It never changes queue. */
    ToriRS_TaskQueue_Add(app->background_runner.queue, task);
}

void
App_TaskDetachSave(
    struct App* app,
    struct ToriRS_Task* task)
{
    assert(app);
    assert(task);
    task->finish_at_exit = 1;
    App_TaskDetach(app, task);
}

/* The root of `task`'s tree: up its parent links (join_parent: the task
 * awaiting it; inline_parent: the task running it inline) to the queued task
 * nothing on the queue awaits. */
static struct ToriRS_Task const*
app_tree_root(struct ToriRS_Task const* task)
{
    assert(task);
    for( int hops = 0; hops < 256; hops++ )
    {
        if( task->join_parent )
            task = task->join_parent;
        else if( task->inline_parent )
            task = task->inline_parent;
        else
            break;
    }
    return task;
}

/* Is `task` in the tree of a detached SAVE (App_TaskDetachSave marked its
 * root: ToriRS_Task::finish_at_exit)? */
static int
app_detached_work_has(
    void* ud,
    struct ToriRS_Task const* task)
{
    (void)ud;
    return app_tree_root(task)->finish_at_exit;
}

static int
app_detached_work_count(struct App const* app)
{
    int n = 0;

    for( struct ToriRS_Task const* t = app->background_runner.queue->head; t; t = t->next )
        if( app_detached_work_has(NULL, t) )
            n++;
    return n;
}

void
App_TaskDetachedFinish(struct App* app)
{
    int left = 0;

    assert(app);
    assert(app->background_runner.queue);
    /* At exit: the detached SAVES (App_TaskDetachSave) are run to their end
     * here, with no limit -- before the deferred queue every detached task
     * ran to a standstill in the frame that queued it, and a save queued in
     * the last frame must still reach the disk. Nothing else: reads,
     * continuations, launches and the world job are left to the teardown,
     * and the parallel queue is not pumped (a save waits on its own write,
     * not on a table load). */
    left = app_detached_work_count(app);
    if( left > 0 )
        (void)TaskRunner_RunTree(&app->background_runner, app_detached_work_has, NULL, &left);
    /* It stopped with both queues still: whatever is left waits on what
     * nothing here can answer. */
    left = app_detached_work_count(app);
    if( left > 0 )
        TORIRS_LOG("app: %d detached task(s) unfinished at exit\n", left);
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
    if( !App_SlicesWork(app) )
        return APP_BACKGROUND_DEADLINE_NEVER;
    return TaskRunner_Now(&app->background_runner) + slice_us;
}

void
App_RunBackground(
    struct App* app,
    uint64_t deadline_us)
{
    struct AppWorldJob* job;
    uint64_t t0;

    assert(app);
    /* The common case, every frame: nothing queued, nothing read. */
    if( ToriRS_TaskQueue_Empty(app->background_runner.queue) )
        return;
    app_background_entry_check(app, 0);
    t0 = TaskRunner_Now(&app->background_runner);
    /* A slice already over still gets its pump: every task on the queue is
     * stepped once whatever the clock says (the pump guarantee), so the
     * background queue moves on a frame that missed its deadline. */
    if( deadline_us <= t0 )
        deadline_us = t0 + 1;
    job = &app->world_job;
    app->background_runner.ledger = App_SlicesWork(app) ? &app->ledger : NULL;
    (void)TaskRunner_RunUntil(&app->background_runner, deadline_us);
    app->background_runner.ledger = NULL;
    if( job->pending )
    {
        if( g_job_tally.in_floor )
            g_job_tally.floor_slices++;
        else
            g_job_tally.slack_slices++;
        uint64_t const us = TaskRunner_Now(&app->background_runner) - t0;

        job->slices++;
        job->slice_us_sum += us;
        job->slice_us_max = us > job->slice_us_max ? us : job->slice_us_max;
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

/* The deferred pass's idle hook (TaskRunner::idle): every deferred task is
 * parked; pump the parallel queue for the loads they asked for (to a
 * standstill, as always: loads are never sliced). 1 when that readied a
 * deferred task. */
static int
app_deferred_pump_loads(void* ud)
{
    struct App* app = ud;
    int steps = 0;
    int moved = 0;

    assert(app);
    if( !TaskRunner_HasReady(&app->frame_runner) )
        return 0;
    (void)app_pump_parallel(app, RS_ClientPhase_Booting(&app->phase), &steps, &moved);
    return moved && TaskRunner_HasReady(&app->background_runner);
}

/*
 * THE FRAME'S DEFERRED PASS: ONE slice for the whole deferred queue, after
 * the draw (the owner's rule): every ready task is stepped at least once
 * whatever the clock says, then round again only until the slice runs out.
 *
 * A detached task asks the assets table for what it needs when it first runs
 * -- here -- and those are table loads on the parallel queue, which the
 * frame has already pumped. So inside the one pump, when every deferred task
 * is parked and the slice has time left, the parallel queue is pumped for
 * those loads (TaskRunner::idle) and the pump goes on: a task whose load landed
 * has had its turn, so it is stepped again only while the slice lasts -- in a
 * frame-locked run, which has no deadline, always. Past the deadline nothing on
 * the deferred queue is stepped again; the loads it asked for are pumped once
 * more on the way out (they are always pumped; the next frame's pump would run
 * them anyway).
 */
static void
app_deferred_floor_pass_body(
    struct App* app,
    uint64_t deadline_us);

void
app_deferred_floor_pass(
    struct App* app,
    uint64_t deadline_us)
{
    uint64_t const stats_t0 = TASK_PROFILING ? TaskRunner_Now(&app->background_runner) : 0;

    assert(app);
    app_deferred_floor_pass_body(app, deadline_us);
    /* TORIRS_TASKQ_STATS: the pass's length and its overrun. */
    if( TASK_PROFILING )
    {
        uint64_t const t1 = TaskRunner_Now(&app->background_runner);

        g_stats_floor_us += t1 - stats_t0;
        if( deadline_us != UINT64_MAX && t1 > deadline_us )
            g_stats_floor_over_us += t1 - deadline_us;
    }
}

static void
app_deferred_floor_pass_body(
    struct App* app,
    uint64_t deadline_us)
{
    assert(app);
    assert(app->background_runner.queue);
    assert(!app->background_runner.idle);
    app->background_runner.idle = app_deferred_pump_loads;
    app->background_runner.idle_ud = app;
    App_RunBackground(app, deadline_us);
    app->background_runner.idle = NULL;
    app->background_runner.idle_ud = NULL;
    if( TaskRunner_HasReady(&app->frame_runner) )
    {
        int steps = 0;
        int moved = 0;

        (void)app_pump_parallel(app, RS_ClientPhase_Booting(&app->phase), &steps, &moved);
    }
}

/* The queue's pump for the frame, `before_picture` or after it. In a
 * frame-locked run it has no limit (APP_BACKGROUND_DEADLINE_NEVER);
 * otherwise the frame's ledger says what of it may run. */
void
app_slice_background(
    struct App* app,
    int before_picture)
{
    if( ToriRS_TaskQueue_Empty(app->background_runner.queue) )
        return;
    app_contract_note_background_floor();
    g_job_tally.in_floor = before_picture;
    app_deferred_floor_pass(app, APP_BACKGROUND_DEADLINE_NEVER);
    g_job_tally.in_floor = 0;
    app_background_step_report(app);
}

void
app_deferred_run_all(struct App* app)
{
    /* Whoever waits for it waits for its reads. */
    int const scope = Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_FLUSH);

    assert(app->background_runner.queue);
    assert(!app->background_runner.idle);
    if( app->coop )
        CoopBridge_Pump(app->coop, 0);
    app->background_runner.idle = app_deferred_pump_loads;
    app->background_runner.idle_ud = app;
    (void)TaskRunner_RunUntil(&app->background_runner, 0);
    app->background_runner.idle = NULL;
    app->background_runner.idle_ud = NULL;
    (void)Platform_IO_BudgetScope(app->frame_runner.px, scope);
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * THE WEB'S DEFERRED STEP BETWEEN FRAMES. The browser has no naps (the native
 * loop's): its deferred queue runs in App_RunOnce and in the sliced step after
 * the picture, and a task's own read that lands after those would wait for the
 * next frame to be taken up. So the between-frames pump (torirs_web_io_pump,
 * after its drains) lets the deferred tasks whose reads have landed take their
 * step (TaskRunner_StepLanded), as the frame's ledger, still open, allows.
 * Their asset loads need none of this: those are the parallel queue's, which
 * this pump drains. Never inside a main drain or a settle.
 */
void
app_deferred_step_landed(struct App* app)
{
    assert(app);
    if( !TaskRunner_HasLanded(&app->background_runner) || Ledger_Over(&app->ledger) )
        return;
    app->background_runner.ledger = App_SlicesWork(app) ? &app->ledger : NULL;
    (void)TaskRunner_StepLanded(&app->background_runner, UINT64_MAX);
    app->background_runner.ledger = NULL;
}
#endif
