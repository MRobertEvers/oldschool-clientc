/*
 * WHAT HAS COME IS TAKEN, between two turns of the game: App_PumpAsync.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "task/workers/task_workers.h"
#include "platform/platform_worker_thread.h"

#include <assert.h>
#include <stdio.h>

/*
 * The between-frames pump (App_PumpAsync with from_frame 0, the browser's
 * torirs_web_io_pump) runs on an event-loop turn of its own: never inside a
 * frame, a pass of any queue, a script settle, or another pump. In a browser
 * that is structural -- one thread, the hook is a posted MessageChannel
 * macrotask, and the module has no ASYNCIFY to nest an event loop inside a
 * C call -- so this is a check, not a guard: a host that ever calls the hook
 * from anywhere else finds out here rather than as a queue stepped from
 * inside its own pass.
 */
static void
app_between_frames_entry_check(struct App const* app)
{
    char const* site = App_QueueSiteNow();
    char const* where;
    char line[192];

    assert(app);
    where = g_app_run_once_depth              ? "a frame (App_RunOnce)"
            : site                            ? site
            : app->main_queue.stepping     ? "a pass of the main queue"
            : app->load_queue.stepping      ? "a pass of the load queue"
            : app->later_queue.stepping ? "a pass of the later queue"
            : app->load_queue.in_pump       ? "a pump of the load queue"
            : app->later_queue.in_pump  ? "a pump of the later queue"
                                              : NULL;
    if( !where )
        return;
    snprintf(line, sizeof(line), "the between-frames pump was entered from inside %s", where);
    TaskRunner_ContractBreach(line);
    assert(!g_app_run_once_depth);
    assert(!site);
    assert(!app->main_queue.stepping);
    assert(!app->load_queue.stepping);
    assert(!app->later_queue.stepping);
    assert(!app->load_queue.in_pump);
    assert(!app->later_queue.in_pump);
}

/* What the worker thread sent and what the browser read, taken in one place:
 * between frames as well as in them, as landed reads are. An App a test built by
 * hand has no thread and no bridge (App_Init makes them). */
static void
app_take_arrivals(struct App* app)
{
    bool const allowed = App_WorkerThreadAllowed(app);

    if( app->load_queue.pass )
        ToriRS_IO_Settle(app->load_queue.pass->door);
    if( app->worker_thread )
        ToriPlatform_WorkerThread_SetAllowed(app->worker_thread, allowed);
    if( app->task_workers )
        TaskWorkers_Pump(app->task_workers, allowed);
}

/*
 * The main queue's head goes on if what it waited for is here: a packet, a
 * mount, the boot. No packet is popped. A head that asked for a frame waits for
 * it (App_MainQueueDrain): it can run as soon as that frame has, so the loop does not
 * sleep through it; one that waits on a read or a load only waits.
 */
static void
app_main_queue_resume(
    struct App* app,
    int* steps)
{
    long const passes_before = app->main_queue.passes + app->load_queue.passes;
    char const* site;
    enum TaskRunnerStat stat;
    int passes;

    if( !app->main_queue.queue->head )
        return;
    site = App_QueueSiteEnter("the main queue's resume");
    stat = App_MainQueueDrain(app);
    App_QueueSiteLeave(site);
    passes = (int)(app->main_queue.passes + app->load_queue.passes - passes_before);
    if( RS_ClientPhase_Booting(&app->phase) )
        BootPumpStats_NoteBootSteps(&app->pump_stats, passes);
    *steps += passes;
    if( stat == TASK_RUNNER_RENDER )
        BootPumpStats_SetRunnable(&app->pump_stats);
    else if( stat != TASK_RUNNER_IDLE )
        BootPumpStats_SetPending(&app->pump_stats);
    if( app->main_queue.progressed )
        BootPumpStats_SetMoved(&app->pump_stats);
}

/*
 * TAKE WHAT HAS COME, between two turns: the arrivals, the loads they ended (the
 * load queue, to a standstill), the continuations that waited for those,
 * and the main queue's head. The same for a packet, a mount and the boot, so the
 * boot moves as fast as its answers come. It runs no tick, no script that was
 * raised with nothing on the main queue, and pops no packet: those are the
 * turn's (app/app_turn.c), which begins with what the last one left owed.
 *
 * Two callers. The frame, once, before its turn (`from_frame` 1); and between
 * frames (0) the browser, from the executor's landed hook (torirs_web_io_pump),
 * and the native loop's naps, so that a chain of reads does not cost a frame a
 * link. A task that asked for a frame ("show a frame before I am resumed") is
 * not resumed until App_RunOnce has run one since it asked, whoever calls. Only
 * the per-frame counts (boot frames, busy frames) are the frame's alone.
 *
 * THE LOAD QUEUE HAS NO LIMIT HERE: not a count of steps a frame, which made
 * the client's loading speed its frame rate, not a clock, not a task's request.
 * The step limit is a runaway backstop that aborts.
 */
void
App_PumpAsync(
    struct App* app,
    int from_frame)
{
    int const booting = RS_ClientPhase_Booting(&app->phase);
    enum TaskRunnerStat stat;
    long later_passes;
    long main_passes;
    int steps = 0;
    int moved = 0;

    assert(app);
    app_task_order_begin(app);
    if( !from_frame )
    {
        app_between_frames_entry_check(app);
        /* A window of its own, so it may answer what the frame's left held. */
        app_io_window_open(app);
        g_contract_tally.pumps_between++;
    }
    app_take_arrivals(app);
    later_passes = TaskRunner_PassesUnasked(&app->later_queue);
    main_passes = app->main_queue.passes;
    app->load_queue.telemetry.in_pump = !from_frame;
    /* What follows describes THIS pump: the loop asks it whether to sleep. */
    BootPumpStats_PassBegin(&app->pump_stats);
    TaskProf_ComputeCheckOff(&app->load_queue, booting);
    stat = app_load_queue_pump(app, booting, &steps, &moved);
    App_ContinuationsLand(app);
    app_main_queue_resume(app, &steps);
    if( TaskRunner_HasReady(&app->load_queue) )
        stat = app_load_queue_pump(app, booting, &steps, &moved);
    if( moved )
        BootPumpStats_SetMoved(&app->pump_stats);
    BootPumpStats_NoteFrame(
        &app->pump_stats, from_frame, booting, app->main_queue.frame_settle_pending, steps, APP_ASYNC_STEP_LIMIT);
    /* The load-queue pump ends only with every task done or parked, so what it
     * leaves only waits: the loop waits for it in naps, never spinning on it. */
    if( stat != TASK_RUNNER_IDLE && (stat != TASK_RUNNER_WAITING || app_load_queue_waits_on_work(app)) )
        BootPumpStats_SetPending(&app->pump_stats);
    app->load_queue.telemetry.in_pump = 0;
    if( from_frame )
        return;
    /* Scripts whose turn is the next frame's: that frame need not wait. */
    if( !booting && app->main_queue.frame_settle_pending && !app->main_queue.queue->head )
        BootPumpStats_SetRunnable(&app->pump_stats);
    later_passes = TaskRunner_PassesUnasked(&app->later_queue) - later_passes;
    g_contract_tally.between_main_passes += app->main_queue.passes - main_passes;
#if defined(TORIRS_PLATFORM_WEB)
    /* Its passes are this pump's own, not a breach. */
    (void)app_later_queue_step_landed(app);
#endif
    g_contract_tally.between_later_passes += later_passes;
    TaskRunner_CheckBetweenFramesExit(later_passes);
    app_io_window_close(app, "between");
}
