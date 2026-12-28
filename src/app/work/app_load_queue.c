/*
 * THE LOAD QUEUE: reads, and what is decoded from them. Every pump runs it until each task has ended
 * or waits; which of its reads may wait for a later frame is decided here too.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "engine/asset_load_task.h"
#include "engine/world_builder/rebuild_frame_stats.h"
#include "engine/world_builder/world_builder.h"
#include "perf/long_frame.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * The runaway backstop on one pump: reaching it is a task that will not
 * converge, never a frame that had a lot to do. abort() rather than assert():
 * OPT=1 compiles -DNDEBUG, and this has to fail the same way in the build
 * people actually run.
 */
void
app_pump_backstop(
    char const* queue,
    int steps,
    int booting)
{
    TORIRS_ERR(
        "app: the %s queue ran %d passes in one pump without coming to a standstill "
        "(limit %d, booting=%d). A task is not converging.\n",
        queue,
        steps,
        (int)APP_ASYNC_STEP_LIMIT,
        booting);
    fflush(stderr);
    abort();
}

/*
 * The ledger the executor asks before it answers a cache read for the parallel
 * queue's pumps (platform/platform_io_budget.h) -- the loads a REBUILD's gather
 * fans out. It is given at the top of every frame (App_RunOnce) and of every
 * pump between frames (App_PumpAsync from_frame 0); the parallel pumps ask in
 * the BUDGETED scope (app_pump_parallel), and so do the main queue's drain's
 * passes of it (app_step_parallel_budgeted), which never hold what its parked head
 * waits for (app_waited.c); an owner that waits for the reads themselves asks in the
 * FLUSH scope (app_deferred_run_all); every other pass of
 * every queue is PLAIN. The browser's executor holds nothing and only counts
 * (platform/platform_web_io.h).
 *
 * None before the gameframe (the boot and the title), in a frame-locked run
 * (what is answered when must not be the wall clock's choice), or with
 * TORIRS_IO_BUDGET=0.
 */
static struct Ledger*
app_io_ledger(struct App* app)
{
    static int off = -1;

    assert(app);
    if( off < 0 )
    {
        char const* value = getenv("TORIRS_IO_BUDGET");
        off = value && value[0] == '0';
    }
    /* From the gameframe on (a login's interface build included): the boot
     * and the title stream their whole world through the main queue. */
    if( off || RS_ClientPhase_Screen(&app->phase) != APP_SCREEN_GAME || !App_SlicesWork(app) )
        return NULL;
    return &app->ledger;
}

static int
loads_a_sequence(struct ToriRS_Task const* task)
{
    struct AssetLoadTask const* const load = AssetLoadTask_Of(task);

    return load && load->key.kind == ASSET_KIND_SEQUENCE;
}

/*
 * What waits for `read`, a read of the store's: `*sequence`, whether a SEQUENCE's load
 * is among it. A sequence is not only
 * drawn: the world steps an actor's primary animation by its frames, and a
 * sequence that lands frames late changed the tick an animation ends on --
 * a player's (seq 11430) and three npcs' (9747, 9605, 9594) ended a tick
 * early in the rig's replay241_long with the budget forced on, their loads
 * held 1-3 windows (logs/taskq/frame1_io/NOTES.md). So nothing it needs waits
 * for a frame's time.
 */
static int
read_waiters(
    struct ToriRS_Task const* read,
    int* sequence)
{
    int waiting = 0;

    *sequence = 0;
    /* One of several that a decode needs may have none: it waits on another of
     * them. */
    for( struct ToriRS_Trigger const* wake = read->owner.primed; wake; wake = wake->owner_next )
        for( struct ToriRS_Task const* waiter = wake->subs; waiter; waiter = waiter->park_next )
        {
            *sequence |= loads_a_sequence(waiter);
            waiting = 1;
        }
    return waiting;
}

/*
 * Which reads the frame budget may hold (Platform_IO_SetHoldFilter, set in
 * App_Init): every cache read but a sequence's, and but what the main queue waits for.
 * Asked only of reads in the BUDGETED scope, which are the parallel queue's: a task waits for each.
 */
int
app_io_may_hold(
    void* ud,
    struct ToriRS_IOItem const* item)
{
    struct ToriRS_Task const* task;
    int sequence;

    (void)ud;
    assert(item);
    task = ToriRS_IO_AskOf(item)->landed.subs;
    assert(task);
    if( ToriRS_TaskWaited(task) )
        return 0;
    if( !CoopBridge_IsRead(task) )
        return !loads_a_sequence(task);
    return read_waiters(task, &sequence) && !sequence;
}

/*
 * When a group that was read is unpacked (CoopBridge_SetPatience). Before the
 * gameframe nothing on the screen is to be kept smooth but the loading bar: at once, or
 * on the worker. From then on whatever the budget may hold may wait, unless the main
 * queue waits for it. At once in a frame-locked run, where what is there when must not
 * be the wall clock's choice, and while an owner finishes work in place.
 */
int
app_unpack_when(
    void* ud,
    struct ToriRS_Task const* task)
{
    struct App* const app = ud;
    int sequence;
    int waiting;

    if( !App_SlicesWork(app) )
        return COOP_NOW;
    if( !app_io_ledger(app) )
        return COOP_NOW_OR_AWAY;
    waiting = read_waiters(task, &sequence);
    /* A read of the background queue is for work that waits in slices itself, a
     * worker's too. */
    if( (!waiting && Task_QueueOf(task) != app->background_runner.queue) || sequence || ToriRS_TaskWaited(task) )
        return COOP_NOW;
    return COOP_WHEN_THERE_IS_TIME;
}

void
app_io_window_open(struct App* app)
{
    assert(app);
    assert(app->frame_runner.px);
    Platform_IO_BudgetWindow(app->frame_runner.px, app_io_ledger(app));
}

void
app_io_window_close(
    struct App* app,
    char const* what)
{
    struct PlatformIOBudgetStats s;

    assert(app);
    assert(what);
    Platform_IO_BudgetStats(app->frame_runner.px, &s);
    /* The long_frame event's counts: charged to the frame this window ran
     * in, or (between frames) the one before it, as every between-frames
     * count is (perf/long_frame.h). */
    LongFrame_Count(LONG_FRAME_IO_ITEMS, (uint64_t)s.items);
    LongFrame_Count(LONG_FRAME_IO_US, s.us);
    LongFrame_Max(LONG_FRAME_IO_CALL_US, s.call_us_max);
    LongFrame_Max(LONG_FRAME_IO_HELD, (uint64_t)s.held_now);
    /* TORIRS_REBUILD_TIMING: every window that answered or holds anything,
     * while a rebuild's frames are kept -- the frame-1 table's executor
     * columns. */
    if( WorldBuilder_TimingOn() && (s.items > 0 || s.held_now > 0) &&
        RebuildFrameStats_WantsMark(&app->rebuild_frames) )
        TORI_TELEM_LINE(IO_BUDGET,
            "io_budget: %s run_once=%llu items=%d us=%llu plain_items=%d plain_us=%llu walk_us=%llu calls=%d "
            "call_max_us=%llu call_max_items=%d held=%d held_total=%llu expedited=%llu flushed=%llu wait_max_us=%llu "
            "wait_max_windows=%u\n",
            what,
            (unsigned long long)FrameClockSerial_RunOnce(&app->frame_clock.serial),
            s.items,
            (unsigned long long)s.us,
            s.plain_items,
            (unsigned long long)s.plain_us,
            (unsigned long long)s.walk_us,
            s.calls,
            (unsigned long long)s.call_us_max,
            s.call_items_max,
            s.held_now,
            (unsigned long long)s.held_total,
            (unsigned long long)s.expedited,
            (unsigned long long)s.flushed,
            (unsigned long long)s.wait_us_max,
            (unsigned)s.wait_windows_max);
}

/* One pass of the parallel queue in the BUDGETED scope (FLUSH stays FLUSH):
 * the main queue's drain's pass under its parked head. */
void
app_step_parallel_budgeted(struct App* app)
{
    int const scope = Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_BUDGETED);

    if( scope == PLATFORM_IO_SCOPE_FLUSH )
        (void)Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_FLUSH);
    (void)TaskRunner_Step(&app->frame_runner);
    (void)Platform_IO_BudgetScope(app->frame_runner.px, scope);
    Ledger_Done(&app->ledger);
}

/*
 * One pump of the parallel queue to a standstill (TaskRunner_PumpToStandstill):
 * every task that can run gets a turn, and passes go on until every task is
 * done or parked (on its read, a trigger, a count or a cycle). Nothing else
 * ends it. `*progressed` says whether any pass ran anything.
 *
 * Its reads are answered within the executor's frame budget (BUDGETED),
 * unless an owner is finishing work in place around it (FLUSH stays FLUSH).
 */
enum TaskRunnerStat
app_pump_parallel(
    struct App* app,
    int booting,
    int* steps_out,
    int* progressed)
{
    enum TaskRunnerStat stat;
    int steps = 0;
    char const* site = App_QueueSiteEnter("the parallel pump");
    int const scope = Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_BUDGETED);

    if( scope == PLATFORM_IO_SCOPE_FLUSH )
        (void)Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_FLUSH);
    stat = TaskRunner_PumpToStandstill(&app->frame_runner, APP_ASYNC_STEP_LIMIT, &steps);
    (void)Platform_IO_BudgetScope(app->frame_runner.px, scope);
    Ledger_Done(&app->ledger);
    App_QueueSiteLeave(site);
    if( stat == TASK_RUNNER_PROGRESSED )
        app_pump_backstop("parallel", steps, booting);
    /* Every task a wake readied before this point has had its turn. */
    g_wakes_at_pump = ToriRS_TaskWakes(&app->trigger_state);
    g_contract_tally.pumps++;
    if( stat == TASK_RUNNER_WAITING )
        g_contract_tally.pumps_waiting++;
    if( booting )
        BootPumpStats_NoteBootSteps(&app->pump_stats, steps);
    *progressed = app->frame_runner.progressed;
    *steps_out += steps;
    return stat;
}
