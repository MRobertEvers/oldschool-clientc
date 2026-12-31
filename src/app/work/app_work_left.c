/*
 * IS THERE WORK LEFT, and of what sort: what the loop, a test and a tool ask before they sleep or go on.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"

#include <assert.h>

/* What ToriRS_TaskWakes read when the load queue's last pump ended
 * (app_load_queue_pump). A trigger fired, a count reaching zero or a clock
 * advancing after it makes a parked task ready without running it, so the
 * loop is told there is ready work on the load queue (below) rather than
 * napping through it. */
uint32_t g_wakes_at_pump;

static int
app_woken_since_pump(const struct App* app)
{
    return ToriRS_TaskWakes(&app->trigger_state) != g_wakes_at_pump && TaskRunner_HasReady(&app->load_queue);
}

static int
app_task_waits_on_work(struct ToriRS_Task const* task);

static int
app_queue_busy(
    struct TaskRunner const* runner,
    int ready_counts);

/* Is `task` part of a JOB's tree on the later queue (a world job's gather
 * or stage, a local load), not later work: its root, up the parent links
 * (join_parent: the task awaiting it; inline_parent: the task running it
 * inline), is counted on something, or its owner answers for it (the zones the world
 * stream has made)? App_WorldSettled is the question for a
 * job; a loader's decode half is its loader's (the loader is a table load on
 * the load queue, which the pump's report already covers). */
static int
app_later_task_is_a_jobs(struct ToriRS_Task const* task)
{
    for( int hops = 0; hops < 256; hops++ )
    {
        if( task->join_parent )
            task = task->join_parent;
        else if( task->inline_parent )
            task = task->inline_parent;
        else
            break;
    }
    return task->join != NULL || task->owner_answers || !Task_OnLaterQueue(task);
}

/* Is LATER work on the later queue still working -- ready, reading, or
 * parked on work (a load, a join, a trigger a task will fire) -- rather than
 * only on game time (a cycle) or on the server? It can still change what is
 * on screen or what a test reads. */
static int
app_later_queue_waits_on_work(const struct App* app)
{
    assert(app);
    assert(app->later_queue.queue);
    /* They are on no queue, and the loop is to give them what is left of the frame. */
    if( ToriRS_TaskQueue_SealedReady(app->later_queue.queue) )
        return 1;
    for( struct ToriRS_Task const* t = app->later_queue.queue->head; t; t = t->next )
    {
        if( app_later_task_is_a_jobs(t) )
            continue;
        if( !t->parked || app_task_waits_on_work(t) )
            return 1;
    }
    return 0;
}

/* Did the last App_RunOnce leave async work queued?
 *
 * The frame loop asks so it can decline to sleep. See app.h for why the frame
 * cap must not pace the pipeline. */
/*
 * PENDING: work the client is still doing that can change what is on screen
 * or what a test reads -- the frame-start pump's report (BootPumpStats: the
 * boot, a settle, the load queue's loads), a load-queue task a wake readied
 * since, LATER work on the later queue that is not waiting only on game
 * time, and continuations of the same sort. Not a job's work: App_WorldSettled
 * answers for a rebuild, so a caller that waits on "pending" never starts
 * waiting on a sliced world job. Every caller wants this: content_test's
 * settled(), clock hold and observation gate, t.settle (DriveCore_Settled),
 * the agent API's "loads in flight", SIM_READY, the scene export, the draw
 * gate and the loop's naps (which give the later queue the slack).
 */
int
App_AsyncPending(const struct App* app)
{
    assert(app);
    return BootPumpStats_Pending(&app->pump_stats) || app_woken_since_pump(app) || app_later_queue_waits_on_work(app) ||
           app_queue_busy(&app->landing_queue, 1);
}

/*
 * Is a task left on the load queue waiting on WORK? Every task the pump
 * leaves is done or parked (TaskRunner_PumpToStandstill), and what it is
 * parked on says whether anything is loading: a read, a load or a join
 * counted on it, a trigger is; a CYCLE waits on game time, which only the logic
 * tick moves.
 *
 * App_AsyncPending reports work, not time (nor does App_LandingWaitsOnWork): the
 * content test's virtual clock (content_test.c) advances only while nothing is
 * pending, so a widget icon waiting for its release tick held that clock still
 * across a settle frame and the quest driver's first command reached the server
 * a tick early.
 * What the frame contract and the settles wait for is not decided here.
 */
int
app_load_queue_waits_on_work(struct App const* app)
{
    struct ToriRS_Task const* task;

    assert(app);
    assert(app->load_queue.queue);
    for( task = app->load_queue.queue->head; task; task = task->next )
    {
        if( !task->parked || task->park.on != TORIRS_PARK_CYCLE )
            return 1;
    }
    return 0;
}

/* Is `task` waiting on work the client finishes by itself: a read, a join
 * or count, a trigger a task or a job will fire? See App_ClientBusy. */
static int
app_task_waits_on_work(struct ToriRS_Task const* task)
{
    assert(task);
    if( !task->parked || task->park.on == TORIRS_PARK_CYCLE )
        return 0;
    if( task->park.kind == TORIRS_TASK_WAIT_READ )
        return 1;
    if( task->park.on == TORIRS_PARK_TRIGGER )
        return task->park.trigger && task->park.trigger->owner &&
               task->park.trigger->owner->kind != TORIRS_OWNER_EXTERNAL;
    return 1;
}

/* `ready_counts`: a ready task is work too, on a queue every frame pumps
 * (the load and later queues); the main queue runs its ready
 * tasks in a logic cycle, which a held clock does not give it. One whose owner answers
 * for it is not asked about here. */
static int
app_queue_busy(
    struct TaskRunner const* runner,
    int ready_counts)
{
    struct ToriRS_Task const* task;

    assert(runner);
    if( !runner->queue )
        return 0;
    if( ready_counts && ToriRS_TaskQueue_SealedReady(runner->queue) )
        return 1;
    for( task = runner->queue->head; task; task = task->next )
        if( !task->owner_answers && (app_task_waits_on_work(task) || (ready_counts && !task->parked)) )
            return 1;
    return 0;
}

int
App_LandingWaitsOnWork(struct App const* app)
{
    assert(app);
    return app_queue_busy(&app->landing_queue, 1);
}

int
App_MainQueueWaitsOnWork(const struct App* app)
{
    assert(app);
    return app_queue_busy(&app->main_queue, 0);
}

/*
 * Work the frame's settle will do without a logic cycle (App_PumpAsync runs it
 * whenever one is owed): a raised client script, or a ready head. A ready head
 * with no settle owed is a packet the next logic cycle's pump runs (not
 * counted: a held clock would hold it forever), and a head parked on game time
 * is not work.
 */
static int
app_main_head_ready_for_settle(const struct App* app)
{
    struct ToriRS_Task const* head;

    assert(app);
    if( !app->main_queue.frame_settle_pending )
        return 0;
    head = app->main_queue.queue->head;
    if( !head )
        return RS_CS2_RaisedCount(&app->host) > 0;
    return !head->parked;
}

int
App_ClientBusy(const struct App* app)
{
    assert(app);
    return App_MainQueueWaitsOnWork(app) || app_main_head_ready_for_settle(app) ||
           app_queue_busy(&app->load_queue, 1) || app_queue_busy(&app->later_queue, 1) ||
           app_queue_busy(&app->landing_queue, 1);
}

/* ...and could some of it run at once, without a read landing or another
 * queue moving? The loop sleeps through work that only waits, never through
 * this (ToriRS_Pacer_LoopWait): a load-queue task a fire made ready since the
 * last pump is such work. */
int
App_AsyncRunnable(const struct App* app)
{
    assert(app);
    return BootPumpStats_Runnable(&app->pump_stats) || app_woken_since_pump(app);
}

/* Did the last pump run any task at all? */
int
App_AsyncMoved(const struct App* app)
{
    assert(app);
    return BootPumpStats_Moved(&app->pump_stats);
}

/* Is the main queue's head parked on a read the platform has not answered?
 * Once the client is in, the packet pump steps it, and so does the script
 * settle (App_MainQueueDrain) -- also between frames, when a settle is owed
 * (App_PumpAsync from_frame 0, the native loop's naps) -- so a nap's pump
 * may resume it. Either way its answer lands on whichever queue next pumps
 * the platform, and the loop's nap ends when it has (main.c). */
int
App_MainQueueWaitsOnRead(const struct App* app)
{
    struct ToriRS_Task const* head;

    assert(app);
    head = app->main_queue.queue->head;
    return head && head->parked && head->park.kind == TORIRS_TASK_WAIT_READ &&
           ToriRS_IO_AskOfTrigger(head->park.trigger)->item.pending;
}
