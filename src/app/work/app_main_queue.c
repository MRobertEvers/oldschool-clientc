/*
 * THE MAIN QUEUE: what the picture waits for. It is run here and nowhere else, and a frame that
 * shows no new picture says here why.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * THE MAIN QUEUE'S DRAIN (app_work.h): the packet pump, the script
 * settle and the boot all run the main queue through here, and nothing else
 * steps it.
 *
 * The head is parked on work this queue does not own (a join, a trigger) --
 * in practice an asset the parallel queue is loading: Task_NpcMultiLoad
 * waiting for an npc's body parts, a script waiting for its sprites, the boot for its preload.
 * Resolve that io here rather than ending the frame: the parallel queue's
 * steps are what end the loads, and the last one's end makes the head ready.
 * One pass of the parallel queue, then the main queue again: the head
 * resumes as soon as what it waits for has landed.
 *
 * A task is only ever resumed against reads that have LANDED, and the
 * budgets those waits carry are counted in resumes, not in frames. Ending
 * the frame instead spends one pass of the budget per frame per waiting task
 * -- which, on a cold region rebuild that parks hundreds of them behind one
 * serial pipeline, is how every map square in the region reported "missing
 * archive" and every npc in it "models failed to load" out of a cache that
 * held all of them.
 *
 * A render request is the one thing that outranks finishing the io: the
 * whole point of that request is that this frame is seen, so a frame still
 * owed (TaskRunner_RenderOwed) is answered before anything is stepped.
 * Anything else keeps going until the parallel queue can no longer move,
 * which is the honest end of "resolve the io" -- and is bounded, because a
 * wait that outlives its own budget gives up on its own.
 *
 * Never entered from inside a task's step (of any queue: a task that drained
 * the main queue would step its own queue, or the queue under it, from
 * inside a pass), nor from inside itself. Asserted on the way in (the depth
 * exists only where asserts do: an NDEBUG build would set it and never read
 * it).
 */
#ifndef NDEBUG
static int g_drain_main_depth;
#endif

/*
 * One step of the main queue: the client scripts raised before the head was
 * posted (RS_CS2_RunNextRaised), each a call run to its end and what it asked
 * for done (app_cs2_deliver_outbox), then the head. A task
 * ends and what it raised runs before the task posted behind it, so scripts
 * and packets keep the one order they were raised in.
 */
enum TaskRunnerStat
App_MainStep(struct App* app)
{
    struct TaskRunner* main_queue;
    enum TaskRunnerStat stat;
    uint64_t head;
    int ran = 0;

    assert(app);
    main_queue = &app->packet_runner;
    head = TaskRunner_HeadNumber(main_queue);
    while( RS_CS2_RunNextRaised(&app->host, head) )
    {
        (void)app_cs2_deliver_outbox(app);
        ran = 1;
    }
    stat = TaskRunner_Step(main_queue);
    if( ran )
        main_queue->progressed = 1;
    if( stat == TASK_RUNNER_IDLE && RS_CS2_RaisedCount(&app->host) > 0 )
        return TASK_RUNNER_PROGRESSED;
    return stat;
}

/* The main queue until its head waits, asks for a frame, or it is empty. */
static enum TaskRunnerStat
app_main_settle(struct App* app)
{
    enum TaskRunnerStat stat;
    int progressed = 0;

    do
    {
        stat = App_MainStep(app);
        progressed |= app->packet_runner.progressed;
    } while( stat == TASK_RUNNER_PROGRESSED );
    app->packet_runner.progressed = progressed;
    return stat;
}

static enum TaskRunnerStat
app_drain_main_body(struct App* app);

enum TaskRunnerStat
App_DrainMain(struct App* app)
{
    enum TaskRunnerStat stat;

    assert(app);
    assert(!app->packet_runner.stepping);
    assert(!app->frame_runner.stepping);
    assert(!app->background_runner.stepping);
#ifndef NDEBUG
    assert(g_drain_main_depth == 0);
    g_drain_main_depth++;
#endif
    stat = app_drain_main_body(app);
#ifndef NDEBUG
    g_drain_main_depth--;
#endif
    return stat;
}

static enum TaskRunnerStat
app_drain_main_body(struct App* app)
{
    enum TaskRunnerStat stat;
    int moved = 0;
    int parallel_rounds = 0;

    assert(app);
    if( TaskRunner_RenderOwed(&app->packet_runner) )
    {
        app->packet_runner.progressed = 0;
        TaskRunner_SetHadWork(&app->packet_runner, 1);
        return TASK_RUNNER_RENDER;
    }
    for( ;; )
    {
        stat = app_main_settle(app);
        if( app->packet_runner.progressed )
        {
            moved = 1;
            parallel_rounds = 0;
        }
        if( stat != TASK_RUNNER_WAITING || !TaskRunner_HeadParked(&app->packet_runner) )
            break;
        /* What the head waits for is never held (app_waited.c). The rest of the parallel
         * queue's pass is the frame's (BUDGETED): it runs every ready task, and a
         * gather's loads are among them. */
        app_step_parallel_budgeted(app);
        if( app_frame_latch_on() )
        {
            int n = 0;
            for( struct ToriRS_Task* t = app->frame_runner.queue->head; t; t = t->next )
                n++;
            TORIRS_REPORT(
                "frame_latch: parked main head %s -> parallel pass progressed=%d queued=%d "
                "reads_out=%d cycle=%d\n",
                app->packet_runner.queue->head->name,
                app->frame_runner.progressed,
                n,
                TaskRunner_ReadsOutstanding(&app->frame_runner),
                (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
        }
        /* The parallel queue cannot move the head: what it waits for may be a loader's
         * heavy half on the background queue, which is run here, without the clock. */
        if( !app->frame_runner.progressed && !TaskRunner_RunWaited(&app->background_runner) )
            break;
        moved = 1;
        /* The runaway backstop every pump of the parallel queue has
         * (app_pump_backstop): passes that go on moving while the head never
         * does are a task that will not converge, and this loop is inside one
         * call, where nothing else would stop it. abort(), not assert():
         * OPT=1 builds -DNDEBUG. */
        if( ++parallel_rounds > APP_ASYNC_STEP_LIMIT )
        {
            TORIRS_ERR(
                "app: the parallel queue ran %d passes under the parked main-queue head %s "
                "without the head moving (limit %d). A task is not converging.\n",
                parallel_rounds,
                app->packet_runner.queue->head ? app->packet_runner.queue->head->name : "(none)",
                (int)APP_ASYNC_STEP_LIMIT);
            fflush(stderr);
            abort();
        }
    }
    app->packet_runner.progressed = moved;
    TaskRunner_SetHadWork(&app->packet_runner, stat != TASK_RUNNER_IDLE);
    if( TaskRunner_HeadParked(&app->packet_runner) )
        app_waited_check(app);
    return stat;
}

/*
 * App_RunOnce returns no commit, and says why: the frame contract's first
 * run-time check (app_work.h). Every reason is named and classed
 * (SettleGate_WithholdPacketSide); a reason that is not the packet side's is
 * a breach -- one `queue_contract:` line, a debug-build assert, an abort
 * under TORIRS_QUEUE_CONTRACT_STRICT -- except the replay seek's hold, which
 * is a driver's mode and is left out by name. A packet-side reason must also
 * be backed by what it names: a script withhold by work on the main queue
 * (or a script settle still owed there), the packet latch by a task on the
 * main queue. A latch left standing with nothing behind it is an ordinary
 * task holding the frame, which is the breach the rule exists for.
 * Returns 0, the value every caller returns.
 */
int
app_frame_withheld(
    struct App* app,
    enum SettleGateWithhold why)
{
    char line[192];

    assert(app);
    g_contract_tally.withheld[why]++;
    if( TaskRunner_ContractTrace() >= 2 )
        TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace frame %s\n", SettleGate_WithholdName(why));
    if( why == SETTLE_GATE_WITHHOLD_REPLAY_SEEK )
        return 0;
    if( !SettleGate_WithholdPacketSide(why) )
    {
        snprintf(line, sizeof(line), "frame %s is not the packet side's", SettleGate_WithholdName(why));
        TaskRunner_ContractBreach(line);
        assert(SettleGate_WithholdPacketSide(why));
        return 0;
    }
    if( why == SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING )
    {
        int const backed = app->packet_runner.queue->head != NULL || app->packet_runner.frame_settle_pending;
        if( !backed )
        {
            snprintf(
                line,
                sizeof(line),
                "frame %s with the main queue empty and no script settle owed: an ordinary task held it",
                SettleGate_WithholdName(why));
            TaskRunner_ContractBreach(line);
            assert(backed);
        }
    }
    if( why == SETTLE_GATE_WITHHOLD_GATE )
    {
        struct SettleGateInput in;
        enum SettleGateReason reason;

        app_settle_gate_input(app, &in);
        if( SettleGate_FrameSettled(&in) )
            return 0;
        reason = SettleGate_FrameUnsettledReason(&in);
        if( reason == SETTLE_GATE_REASON_PACKET_RUNNER_HAD_WORK && !app->packet_runner.queue->head &&
            !RS_ClientPhase_Booting(&app->phase) )
        {
            snprintf(line, sizeof(line), "frame %s with the main queue empty", SettleGate_ReasonName(reason));
            TaskRunner_ContractBreach(line);
            assert(app->packet_runner.queue->head);
        }
    }
    return 0;
}
