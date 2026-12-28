/*
 * The frame: App_RunOnce and the command drain, input ownership, and the
 * frame-time accessors.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "app/app_catalog_palette.h"
#include "app/app_record_thumbs.h"
#include "app/app_internal.h"
#include "platform/platform_window.h"
#include "platform/platform_worker_thread.h"
#include "coop/bridge/coop_bridge.h"
#include "app/app_frame_phases.h"
#include "platform/platform_web_telemetry.h"
#include "perf/frame_stats.h"
#include "perf/long_frame.h"
#include "engine/asset_load_task.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/rebuild_frame_stats.h"

#ifdef TORIRS_EMBED_SERVER
/* The party's frame audit and the one reader of TORIRS_LOGIC_CYCLES_PER_FRAME
 * (raid seam21, "Lockstep, pinned"): the frame loop is the only place that
 * knows a frame happened and how many cycles it paid. */
#include "torirsserver/torirs_server_embed.h"
#endif

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * The two All Settings BUTTON rows this client has to act on itself, named the
 * way the profile's `[setting:…]` sections name them.
 *
 * Both are in the Activities category and both reach the same apply hub, whose
 * switch has no case for either -- a button row has no varbit, and the panel's
 * only trace of it is the settings-changed varbit carrying the row's id. See
 * the drain below.
 */
#define APP_SETTING_CLEAR_TILE_MARKERS "clear_tile_markers"
#define APP_SETTING_CLEAR_NPC_TAGS "clear_npc_tags"

/* Did the last App_RunOnce leave async work queued?
 *
 * The frame loop asks so it can decline to sleep. See app.h for why the frame
 * cap must not pace the pipeline. */
/* What ToriRS_TaskWakes read when the parallel queue's last pump ended
 * (app_pump_parallel). A trigger fired, a count reaching zero or a clock
 * advancing after it makes a parked task ready without running it, so the
 * loop is told there is ready work on the parallel queue (below) rather than
 * napping through it. */
static uint32_t g_wakes_at_pump;

static int
app_woken_since_pump(const struct App* app)
{
    return ToriRS_TaskWakes(&app->trigger_state) != g_wakes_at_pump && TaskRunner_HasReady(&app->frame_runner);
}

static int
app_task_waits_on_work(struct ToriRS_Task const* task);

/* Is `task` part of a JOB's tree on the deferred queue (a world job's gather
 * or stage, a local load), not detached work: its root, up the parent links
 * (join_parent: the task awaiting it; inline_parent: the task running it
 * inline), is counted on something? App_WorldSettled is the question for a
 * job; a loader's decode half is its loader's (the loader is a table load on
 * the parallel queue, which the pump's report already covers). */
static int
app_deferred_not_detached(struct ToriRS_Task const* task)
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
    return task->join != NULL || !Task_Detached(task);
}

/* Is DETACHED work on the deferred queue still working -- ready, reading, or
 * parked on work (a load, a join, a trigger a task will fire) -- rather than
 * only on game time (a cycle) or on the server? It can still change what is
 * on screen or what a test reads. */
static int
app_detached_waits_on_work(const struct App* app)
{
    assert(app);
    assert(app->background_runner.queue);
    /* They are on no queue, and the loop is to give them what is left of the frame. */
    if( ToriRS_TaskQueue_SealedReady(app->background_runner.queue) )
        return 1;
    for( struct ToriRS_Task const* t = app->background_runner.queue->head; t; t = t->next )
    {
        if( app_deferred_not_detached(t) )
            continue;
        if( !t->parked || app_task_waits_on_work(t) )
            return 1;
    }
    return 0;
}

/*
 * PENDING: work the client is still doing that can change what is on screen
 * or what a test reads -- the frame-start pump's report (BootPumpStats: the
 * boot, a settle, the parallel queue's loads), a parallel task a wake readied
 * since, DETACHED work on the deferred queue that is not waiting only on game
 * time, and continuations of the same sort. Not a job's work: App_WorldSettled
 * answers for a rebuild, so a caller that waits on "pending" never starts
 * waiting on a sliced world job. Every caller wants this: content_test's
 * settled(), clock hold and observation gate, t.settle (DriveCore_Settled),
 * the agent API's "loads in flight", SIM_READY, the scene export, the draw
 * gate and the loop's naps (which give the deferred queue the slack).
 */
int
App_AsyncPending(const struct App* app)
{
    assert(app);
    return BootPumpStats_Pending(&app->pump_stats) || app_woken_since_pump(app) || app_detached_waits_on_work(app) ||
           (app->pending && RS_Pending_Working(app->pending));
}

/*
 * Is a task left on the parallel queue waiting on WORK? Every task the pump
 * leaves is done or parked (TaskRunner_PumpToStandstill), and what it is
 * parked on says whether anything is loading: a read, a load or a join
 * counted on it, a trigger is; a CYCLE waits on game time, which only the logic
 * tick moves.
 *
 * App_AsyncPending reports work, not time (nor does RS_Pending_Working): the
 * content test's virtual clock (content_test.c) advances only while nothing is
 * pending, so a widget icon waiting for its release tick held that clock still
 * across a settle frame and the quest driver's first command reached the server
 * a tick early.
 * What the frame contract and the settles wait for is not decided here.
 */
int
app_parallel_waits_on_work(struct App const* app)
{
    struct ToriRS_Task const* task;

    assert(app);
    assert(app->frame_runner.queue);
    for( task = app->frame_runner.queue->head; task; task = task->next )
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
 * (the parallel and background queues); the main queue runs its ready
 * tasks in a logic cycle, which a held clock does not give it. */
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
        if( app_task_waits_on_work(task) || (ready_counts && !task->parked) )
            return 1;
    return 0;
}

int
App_MainQueueWaitsOnWork(const struct App* app)
{
    assert(app);
    return app_queue_busy(&app->packet_runner, 0);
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
    if( !app->packet_runner.frame_settle_pending )
        return 0;
    head = app->packet_runner.queue->head;
    if( !head )
        return RS_CS2_RaisedCount(&app->host) > 0;
    return !head->parked;
}

int
App_ClientBusy(const struct App* app)
{
    assert(app);
    return App_MainQueueWaitsOnWork(app) || app_main_head_ready_for_settle(app) ||
           app_queue_busy(&app->frame_runner, 1) || app_queue_busy(&app->background_runner, 1) ||
           (app->pending && RS_Pending_Working(app->pending));
}

/* ...and could some of it run at once, without a read landing or another
 * queue moving? The loop sleeps through work that only waits, never through
 * this (ToriRS_Pacer_LoopWait): a parallel task a fire made ready since the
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
 * settle (App_DrainMain) -- also between frames, when a settle is owed
 * (App_PumpAsync from_frame 0, the native loop's naps) -- so a nap's pump
 * may resume it. Either way its answer lands on whichever queue next pumps
 * the platform, and the loop's nap ends when it has (main.c). */
int
App_MainQueueWaitsOnRead(const struct App* app)
{
    struct ToriRS_Task const* head;

    assert(app);
    head = app->packet_runner.queue->head;
    return head && head->parked && head->park.kind == TORIRS_TASK_WAIT_READ &&
           ToriRS_IO_AskOfTrigger(head->park.trigger)->item.pending;
}

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: what the frame side of the contract did since
 * the last report, for the loop's summary line (App_QueueContractTraceLine).
 * Process-wide like the trace itself; a client has one App.
 */
static struct
{
    int withheld[SETTLE_GATE_WITHHOLD_COUNT];
    int pumps;
    int pumps_between;
    int pumps_waiting;
    int floor_pumps;
    /* The between-frames pumps' passes of the other two queues: the main
     * queue's head going on, and the background queue's, which must stay 0
     * (TaskRunner_CheckBetweenFramesExit). */
    long between_main_passes;
    long between_background_passes;
} g_contract_tally;

void
app_contract_note_background_floor(void)
{
    g_contract_tally.floor_pumps++;
}

/*
 * TORIRS_TASKQ_STATS=<file>: the task-queue refactor's measurements, in a
 * TASK_PROFILING build only (nothing is opened or written without it). One
 * row per frame:
 *   F frame frame_us main_len parallel_len background_len parallel_passes
 *     background_passes parallel_reads background_reads parallel_reads_max
 *     background_reads_max background_steps floor_us floor_over_us cycle
 * (lengths after the frame's background floor; passes and reads since the
 * last row; *_reads_max the most one pass handed the platform; cycle the
 * client cycle the frame's logic reached), and one row
 * per continuation as it is released:
 *   C kind name detached_frame ended_frame cancelled cancel_cause applied
 *     detached_cycle ended_cycle applied_cycle waited
 * (cancel_cause RS_PENDING_PROF_CANCEL_*; the cycles are client cycles), and
 * one row per event a continuation's starter or body reports
 * (app_taskq_stats_event: a request and what came of it, a release):
 *   E what name frame cycle value
 */
static FILE*
app_taskq_stats_file(void)
{
    static int opened;
    static FILE* file;

    if( !TASK_PROFILING )
        return NULL;
    if( !opened )
    {
        /* Telemetry's task_profile source (alias TORIRS_TASKQ_STATS). */
        char const* path = ToriTelemetry_AliasValue("TORIRS_TASKQ_STATS");

        opened = 1;
        if( path && path[0] )
        {
            file = fopen(path, "w");
            assert(file);
        }
    }
    return file;
}

/*
 * TORIRS_TASK_ORDER=<file>: every step of every queue and of the want table, in
 * the order they ran (task_order.h), in a TASK_PROFILING build only. The
 * process's first App is the one written. Asked at every pump, answered once.
 */
static void
app_task_order_begin(struct App* app)
{
    static struct TaskOrder order;
    static int asked;
    char const* path;

    if( !TASK_PROFILING || asked )
        return;
    asked = 1;
    /* Telemetry's task_profile source (alias TORIRS_TASK_ORDER). */
    path = ToriTelemetry_AliasValue("TORIRS_TASK_ORDER");
    if( !path || !path[0] )
        return;
    order.file = fopen(path, "w");
    assert(order.file);
    order.turn = &app->frame_clock.serial.logic_cycle;
    app->packet_runner.prof.order = &order;
    app->frame_runner.prof.order = &order;
    app->background_runner.prof.order = &order;
    RS_Pending_ProfSetOrder(app->pending, &order);
    CoopBridge_SetOrder(app->coop, &order);
}

static int
app_taskq_queue_len(struct TaskRunner const* runner)
{
    int n = 0;

    for( struct ToriRS_Task const* t = runner->queue ? runner->queue->head : NULL; t; t = t->next )
        n++;
    /* And the sealed ones that have their turns among them. */
    return n + (runner->queue && runner->queue->sealed ? runner->queue->sealed->count : 0);
}

/* The frame's deferred pass, as TORIRS_TASKQ_STATS reports it: how long it
 * ran and how far past its deadline it ended (0 with no deadline). Written
 * by app_deferred_floor_pass in a TASK_PROFILING build. */
static uint64_t g_stats_floor_us;
static uint64_t g_stats_floor_over_us;

static void
app_taskq_stats_frame(
    struct App* app,
    uint64_t frame_us)
{
    static long passes_par;
    static long passes_bg;
    static long runs_bg;
    FILE* file = app_taskq_stats_file();

    if( !file )
        return;
    fprintf(
        file,
        "F %u %llu %d %d %d %ld %ld %llu %llu %u %u %ld %llu %llu %u\n",
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned long long)frame_us,
        app_taskq_queue_len(&app->packet_runner),
        app_taskq_queue_len(&app->frame_runner),
        app_taskq_queue_len(&app->background_runner),
        app->frame_runner.passes - passes_par,
        app->background_runner.passes - passes_bg,
        (unsigned long long)app->frame_runner.prof.reads_sent,
        (unsigned long long)app->background_runner.prof.reads_sent,
        (unsigned)app->frame_runner.prof.reads_sent_pass_max,
        (unsigned)app->background_runner.prof.reads_sent_pass_max,
        app->background_runner.tasks_run - runs_bg,
        (unsigned long long)g_stats_floor_us,
        (unsigned long long)g_stats_floor_over_us,
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
    passes_par = app->frame_runner.passes;
    passes_bg = app->background_runner.passes;
    runs_bg = app->background_runner.tasks_run;
    g_stats_floor_us = 0;
    g_stats_floor_over_us = 0;
    app->frame_runner.prof.reads_sent = 0;
    app->frame_runner.prof.reads_sent_pass_max = 0;
    app->background_runner.prof.reads_sent = 0;
    app->background_runner.prof.reads_sent_pass_max = 0;
}

void
app_taskq_stats_continuation(
    struct App const* app,
    struct RS_Continuation const* cont)
{
    FILE* file = app_taskq_stats_file();

    assert(app);
    assert(cont);
    if( !file )
        return;
    fprintf(
        file,
        "C %u %s %u %u %u %u %u %u %u %u %u\n",
        (unsigned)cont->kind,
        cont->def ? cont->def->name : "-",
        (unsigned)cont->prof_listed_frame,
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned)cont->cancelled,
        (unsigned)cont->prof_cancel_cause,
        (unsigned)cont->prof_applied,
        (unsigned)cont->arrived_cycle,
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
        (unsigned)cont->prof_applied_cycle,
        (unsigned)cont->prof_waited);
}

void
app_taskq_stats_event(
    struct App const* app,
    char const* what,
    char const* name,
    int value)
{
    FILE* file = app_taskq_stats_file();

    assert(app);
    assert(what);
    assert(name);
    if( !file )
        return;
    fprintf(
        file,
        "E %s %s %u %u %d\n",
        what,
        name,
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
        value);
}

int
App_QueueParkedPrint(struct App const* app)
{
    int n = 0;

    assert(app);
    n += TaskRunner_PrintParked(&app->packet_runner, stderr);
    n += TaskRunner_PrintParked(&app->frame_runner, stderr);
    n += TaskRunner_PrintParked(&app->background_runner, stderr);
    /* And who awaits whom under the main queue's head (its inline child and
     * its spawned children, from the tasks' parent links). */
    {
        struct TaskRunner const* const others[2] = { &app->frame_runner, &app->background_runner };
        (void)TaskRunner_PrintTree(&app->packet_runner, others, 2, stderr);
    }
    return n;
}

int
App_QueueContractTraceLine(
    struct App const* app,
    char* out,
    int out_size)
{
    int len = 0;

    assert(app);
    assert(out);
    assert(out_size > 0);
    /* What is parked on what, every queue, each down to what it bottoms out
     * in (a read, a count, a cycle, a running owner). */
    (void)App_QueueParkedPrint(app);
    len += snprintf(out + len, (size_t)(out_size - len), "withheld");
    for( int i = 0; i < SETTLE_GATE_WITHHOLD_COUNT && len < out_size; i++ )
        if( g_contract_tally.withheld[i] )
            len += snprintf(
                out + len,
                (size_t)(out_size - len),
                " %s=%d",
                SettleGate_WithholdName((enum SettleGateWithhold)i),
                g_contract_tally.withheld[i]);
    if( len < out_size )
        len += snprintf(
            out + len,
            (size_t)(out_size - len),
            "; parallel pumps=%d (between frames %d: main passes %ld; background passes %ld) "
            "ended waiting=%d; background floor pumps=%d",
            g_contract_tally.pumps,
            g_contract_tally.pumps_between,
            g_contract_tally.between_main_passes,
            g_contract_tally.between_background_passes,
            g_contract_tally.pumps_waiting,
            g_contract_tally.floor_pumps);
    /* The longest step is a measurement (task_profiling.h). */
    if( len < out_size && !TASK_PROFILING )
        len += snprintf(out + len, (size_t)(out_size - len), " longest step " TASK_PROFILING_NOT_COMPILED_IN);
    else if( len < out_size )
        len += snprintf(
            out + len,
            (size_t)(out_size - len),
            " longest step %.2f ms (%s)",
            (double)TaskProf_LongestStepUs(&app->background_runner) / 1000.0,
            TaskProf_LongestStepName(&app->background_runner)[0] ? TaskProf_LongestStepName(&app->background_runner)
                                                                 : "-");
    memset(&g_contract_tally, 0, sizeof(g_contract_tally));
    return len;
}

void
App_NoteFrameTime(
    struct App* app,
    uint64_t frame_us,
    uint64_t start_us)
{
    assert(app);

    FrameHistory_Push(&app->frame_clock.frame_history, frame_us, start_us);
    app_rebuild_frames_note(app, frame_us);
}

void
App_NoteFrameDrawn(struct App* app)
{
    assert(app);

    app->slice.frame_drawn = 1;
    FrameClockFps_NoteDrawn(
        &app->frame_clock.fps, FrameClockSerial_LastFrameMs(&app->frame_clock.serial));
}

uint64_t
App_LastFrameUs(struct App const* app)
{
    assert(app);

    return FrameHistory_NewestUs(&app->frame_clock.frame_history);
}

int
App_InputFrameConsumed(struct App const* app)
{
    assert(app);
    return ToriRS_InputClaimsFrameTaken(&app->input_claims);
}

int
App_PointerOwnedByUi(
    struct App* app,
    int x,
    int y)
{
    assert(app);
    /*
     * Everything drawn over the 3D world that owns what lands on it: the
     * client's own chrome, AND the game's interfaces, which
     * App_ChromePointerOwned knows nothing about.
     *
     * The touch layer asks this to decide whether a one-finger drag turns the
     * CAMERA or presses a widget. Chrome alone was not enough: a finger that
     * came down on the All Settings window, an inventory list or a dropdown
     * still started a camera drag, because the interface it landed on is not
     * chrome -- so the widget never saw a press and nothing could be dragged
     * or swiped anywhere over the viewport.
     *
     * The question "is this point the world" already has one answer in this
     * file, and it is the one the click-to-walk and the minimenu use; asking
     * it here is what keeps the drag and the click agreeing about who owns a
     * pixel.
     */
    if( app_chrome_wants_pointer(app, x, y) )
        return 1;
    /* An open minimenu over the world: a finger dragged on it is scrolling
     * its rows (interact_minimenu_scroll), which needs the LEFT button the
     * touch layer gives a drag on a window -- MIDDLE would turn the camera. */
    if( app->world_views.frame )
    {
        struct UIMinimenu const* menu = app->world_views.frame->minimenu;
        if( menu->visible && x >= menu->x && x < menu->x + menu->width && y >= menu->y &&
            y < menu->y + menu->height )
            return 1;
    }
    return !app_world_mouse_gate(app, x, y);
}

int
App_ChromePointerOwned(
    struct App const* app,
    int x,
    int y)
{
    assert(app);
    /* Asked LIVE rather than answered from the pointer claim: that
     * field is this frame's pointer, latched once, and the caller here is the
     * touch layer asking about a point of its own. */
    return app_chrome_wants_pointer(app, x, y);
}
/*
 * The frame: draining the command bus, and one pass of App_RunOnce.
 *
 * Included into app.c rather than compiled on its own. This is the client's
 * per-frame top level -- it reads most of App and calls most of the file -- so
 * it is not a module and the split is for READING, not for linkage. The
 * translation unit, the statics and the definition order are unchanged.
 */

static void
app_drain_command(
    struct App* app,
    struct ToriRS_CmdHeader const* header_in,
    uint8_t const* payload,
    struct LibToriRS_Input* input);

void
App_DrainCommands(
    struct App* app,
    struct ToriRS_CmdBus* bus,
    struct LibToriRS_Input* input)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    assert(app);
    assert(bus);
    assert(input);

    /* The runner camera split (struct App_ViewSplit): this bus is the
     * PHYSICAL one -- the window's events and the TORIRS_SIM_* pushes -- and
     * the driver has its own, drained after it. One branch while detached. */
    if( app->world_views.split.attached )
    {
        app_view_split_drain_begin(app, input);
        while( CmdBus_Pop(bus, &header, payload) )
        {
            if( App_ViewSplitPhysicalCommand(app, &header, payload, input) )
                continue;
            app_drain_command(app, &header, payload, input);
        }
        while( CmdBus_Pop(app->world_views.split.runner_bus, &header, payload) )
        {
            app_view_split_note_runner_command(app, &header, payload);
            app_drain_command(app, &header, payload, input);
        }
        app_view_split_drain_end(app);
        return;
    }
    while( CmdBus_Pop(bus, &header, payload) )
        app_drain_command(app, &header, payload, input);
}

/* One command off a bus: input into `input`, everything else dispatched. */
static void
app_drain_command(
    struct App* app,
    struct ToriRS_CmdHeader const* header_in,
    uint8_t const* payload,
    struct LibToriRS_Input* input)
{
    struct ToriRS_CmdHeader header = *header_in;

    {
        if( ToriRS_Input_ApplyCmd(input, &header, payload) )
            return;

        switch( header.type )
        {
        case TORIRS_CMD_FRAME:
            break; /* record/replay delimiter only */
        case TORIRS_CMD_NET_CONNECT:
        case TORIRS_CMD_NET_RECV:
        case TORIRS_CMD_NET_STATUS:
            if( app->net )
                ToriRS_Network_HandleCmd(app->net, header.type, payload, header.length);
            break;
        case TORIRS_CMD_WINDOW_RESIZE:
            if( header.length >= sizeof(struct ToriRS_CmdWindowResize) )
            {
                struct ToriRS_CmdWindowResize const* cmd =
                    (struct ToriRS_CmdWindowResize const*)payload;
                /* A resizable push is latched before scaling divides it: the
                 * canvas is what the client draws, but the window is what a
                 * later setting change has to be recomputed from. Leaving fixed
                 * pushes the real window size through this same command. */
                if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
                    TORIRS_REPORT("resize: game area %dx%d (%s)\n", (int)cmd->width, (int)cmd->height,
                        App_WindowMode(app) == CS2VM_WINDOW_MODE_RESIZABLE ? "resizable" : "fixed");
                if( App_WindowMode(app) == CS2VM_WINDOW_MODE_RESIZABLE && cmd->width > 0 &&
                    cmd->height > 0 )
                {
                    /* The resize re-derives the canvas from every setting, so a
                     * pending change is applied by it. */
                    app->host.client_scale_dirty = false;
                    App_ApplyWindowLayout(app, cmd->width, cmd->height);
                }
                else
                {
                    /* Fixed: the shell pushes the frame's own size on the way
                     * in, and scaling that would only be undone by the floor.
                     * The flag stays for the shell's fixed-window branch. */
                    App_SetCanvasSize(app, cmd->width, cmd->height);
                }
            }
            break;
        case TORIRS_CMD_SAFE_AREA:
            if( header.length >= sizeof(struct ToriRS_CmdSafeArea) )
                App_SetSafeArea(app, (struct ToriRS_CmdSafeArea const*)payload);
            break;
        case TORIRS_CMD_KEYBOARD_INSET:
            if( header.length >= sizeof(struct ToriRS_CmdKeyboardInset) )
            {
                struct ToriRS_CmdKeyboardInset const* cmd =
                    (struct ToriRS_CmdKeyboardInset const*)payload;
                /* A fall to zero is the keyboard going away under us -- the
                 * person pressed the system's Back, which the client is never
                 * told about any other way -- and the gate retracts a
                 * script's standing request to show it; leaving it standing
                 * kept the client asking for a keyboard nobody wanted, and
                 * the inset with it. */
                if( TextInputGate_SetKeyboardInset(&app->text_input_gate, (int)cmd->bottom) )
                {
                    int const inset = TextInputGate_KeyboardInset(&app->text_input_gate);
                    if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
                        TORIRS_REPORT("keyboard inset -> %d canvas rows\n", inset);
                    /* The band the layout hands to every row whose profile
                     * declared `safe_area=os:bottom` -- the login box on the
                     * profiles that state it, and nothing at all on the ones
                     * that do not. */
                    UITree_LayoutSetSafeBottomInset(inset);
                    if( app->tree )
                        UITree_LayoutInvalidate(app->tree);
                    /* And the title screen's, whose emit walk would otherwise
                     * reuse last frame's command buffer and draw the box at
                     * its old place. */
                    app_title_state_changed(app);
                    RedrawRequest_Raise(&app->redraw_request);
                }
            }
            break;
        case TORIRS_CMD_DEVICE_STATUS:
        {
            /* The CS2 scripts read the battery and the link through three
             * opcodes; without this the host answers with the constants it was
             * seeded with, and a phone on cellular at 4% still reads as
             * plugged in on wifi. Pushed on change by the touch backends
             * only. */
            struct ToriRS_CmdDeviceStatus const* cmd =
                (struct ToriRS_CmdDeviceStatus const*)payload;
            assert(header.length >= sizeof(*cmd));
            RS_CS2Host_SetDeviceStatus(
                &app->host,
                (int)cmd->battery_percent,
                (int)cmd->battery_charging,
                (int)cmd->network_kind);
            if( ToriTelemetry_DebugEnv("TORIRS_DEVICE_DEBUG") )
                TORIRS_REPORT(
                    "device status -> battery %d%% charging %d network %d\n",
                    (int)cmd->battery_percent,
                    (int)cmd->battery_charging,
                    (int)cmd->network_kind);
            break;
        }
        case TORIRS_CMD_PLUGIN_CHROME_TOGGLE:
            assert(header.length == 0);
            /* plugins=none: there is no window to toggle. */
            if( app->plugin_win )
                app_plugin_window_set_open(app, !app->plugin_win->visible);
            break;
        /*
         * Host commands. Each is the same call the equivalent TORIRS_SIM_*
         * harness makes, reached from the drain instead of from a pre-loop
         * environment read, so an embedded client can be driven after boot and
         * on the web lane at all (docs/web_build.md: the SIM harnesses call
         * App_BootWait, which never returns against an async IO backend).
         *
         * A short frame is a producer bug — every one of these is written by
         * CmdBus_Push*, which sizes it — so the length is asserted rather than
         * quietly skipped. It is the same reasoning as anywhere else here: a
         * dropped command surfaces later as an interface that did not open.
         */
        case TORIRS_CMD_UI_OPEN_ROOT:
        {
            struct ToriRS_CmdUiOpenRoot const* cmd = (struct ToriRS_CmdUiOpenRoot const*)payload;
            assert(header.length >= sizeof(*cmd));
            App_OpenRootInterface(app, cmd->interface_id);
            break;
        }
        case TORIRS_CMD_UI_SET_VARP:
        case TORIRS_CMD_UI_SET_VARBIT:
        {
            struct ToriRS_CmdUiSetVar const* cmd = (struct ToriRS_CmdUiSetVar const*)payload;
            assert(header.length >= sizeof(*cmd));
            /* Optimistic, which is what a panel's own write is: the value
             * stands until the server says otherwise, and offline it never
             * does. A varbit notifies with -1 because the transmit pump keys on
             * the BASE varp, which the caller does not know. */
            if( header.type == TORIRS_CMD_UI_SET_VARP )
            {
                VarPManager_SetVarpOptimistic(&app->varps, cmd->id, cmd->value);
                RS_CS2Host_NotifyVarChanged(&app->host, cmd->id);
            }
            else
            {
                VarPManager_SetVarbitOptimistic(&app->varps, cmd->id, cmd->value);
                RS_CS2Host_NotifyVarChanged(&app->host, -1);
            }
            break;
        }
        case TORIRS_CMD_UI_RUNSCRIPT:
        {
            struct ToriRS_CmdUiRunScript const* cmd = (struct ToriRS_CmdUiRunScript const*)payload;
            assert(header.length >= offsetof(struct ToriRS_CmdUiRunScript, args));
            assert(cmd->argc >= 0);
            assert(cmd->argc <= TORIRS_CMD_UI_RUNSCRIPT_MAX_ARGS);
            assert(header.length >= CmdBus_UiRunScriptBytes(cmd->argc));
            RS_CS2_RunScript(
                &app->host,
                cmd->script_id,
                cmd->argc > 0 ? cmd->args : NULL,
                cmd->argc,
                0,
                NULL,
                0);
            break;
        }
        /* The page's password-manager form (platform_credential_form.h).
         * Built by page script, not by this program, so a malformed frame is
         * refused rather than asserted -- torirs_cmdbus_push_bytes's rule. */
        case TORIRS_CMD_INPUT_CREDENTIAL_TEXT:
        {
            char text[TORIRS_CMD_MAX_PAYLOAD + 1];

            if( header.length < 1 || payload[0] > 1 )
            {
                TORIRS_ERR("cmd: malformed CREDENTIAL_TEXT frame (length %u)\n",
                           (unsigned)header.length);
                break;
            }
            memcpy(text, payload + 1, (size_t)header.length - 1);
            text[header.length - 1] = '\0';
            App_CredentialInput(app, payload[0], text);
            break;
        }
        case TORIRS_CMD_INPUT_CREDENTIAL_FOCUS:
            if( header.length < 1 || payload[0] > 1 )
            {
                TORIRS_ERR("cmd: malformed CREDENTIAL_FOCUS frame\n");
                break;
            }
            App_CredentialFocus(app, payload[0]);
            break;
        case TORIRS_CMD_INPUT_CREDENTIAL_SUBMIT:
            App_CredentialSubmit(app);
            break;
        case TORIRS_CMD_EXEC_TEXT:
        {
            /* Not NUL-terminated on the wire; the header's length is the
             * string's. App_SendCommand answers false until the connection
             * reaches TORIRS_NET_GAME — a debugproc is a server-side script
             * call, so before login there is nothing to send it to, and saying
             * so is more use than a silent drop. */
            char text[TORIRS_CMD_MAX_PAYLOAD + 1];
            size_t length = header.length;
            assert(length <= TORIRS_CMD_MAX_PAYLOAD);
            memcpy(text, payload, length);
            text[length] = '\0';
            if( !App_SendCommand(app, text) )
                fprintf(stderr, "cmdbus: exec_text '%s' dropped, not in game yet\n", text);
            break;
        }
        default:
            TORIRS_LOG("cmdbus: unhandled command type %u\n", header.type);
            break;
        }
    }
}

/*
 * TORIRS_FRAME_LATCH=1 -- report the visual latch, one line per episode.
 *
 * App_RunOnce withholds a frame (returns 0) whenever a server-tick UI
 * transaction is mid-flight, and the shell then re-presents the last committed
 * frame. One or two frames of that is the mechanism working; a run of them is a
 * visible freeze, and the trace alone cannot say which of the three exits held
 * it. This counts the run and names the exits that made it up.
 */
/* TORIRS_FRAME_LATCH, read once: asked on every parallel pass under a parked
 * main-queue head (App_DrainMain), and getenv walks the environment. */
static int
app_frame_latch_on(void)
{
    static int enabled = -1;

    if( enabled < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_LATCH");
        enabled = (v && v[0] && v[0] != '0') ? 1 : 0;
    }
    return enabled;
}

void
app_frame_latch_note(
    struct App* app,
    char const* reason)
{
    static int frames;
    static int logic_at_open;
    static char const* reasons[8];
    static int counts[8];
    static int nreasons;

    if( !app_frame_latch_on() )
        return;

    if( reason )
    {
        int i;

        if( !frames )
        {
            nreasons = 0;
            logic_at_open = (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial);
        }
        frames++;
        for( i = 0; i < nreasons; i++ )
            if( reasons[i] == reason )
                break;
        if( i == nreasons && nreasons < (int)(sizeof reasons / sizeof reasons[0]) )
        {
            reasons[nreasons] = reason;
            counts[nreasons] = 0;
            nreasons++;
        }
        if( i < (int)(sizeof counts / sizeof counts[0]) )
            counts[i]++;
        return;
    }

    if( frames )
    {
        char line[256];
        int n = snprintf(
            line,
            sizeof line,
            "frame_latch: held %d frames, %d logic ticks:",
            frames,
            (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial) - logic_at_open);
        for( int i = 0; i < nreasons && n < (int)sizeof line; i++ )
            n += snprintf(line + n, sizeof line - n, " %s=%d", reasons[i], counts[i]);
        TORIRS_LOG("%s\n", line);
        frames = 0;
    }
}

/*
 * The runaway backstop on one pump: reaching it is a task that will not
 * converge, never a frame that had a lot to do. abort() rather than assert():
 * OPT=1 compiles -DNDEBUG, and this has to fail the same way in the build
 * people actually run.
 */
static void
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
 * passes of it (app_step_parallel_budgeted), after answering at once every held
 * read its parked head waits on (app_io_expedite_head); an owner finishing work
 * in place asks in the FLUSH scope (app_deferred_finish); every other pass of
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
 * App_Init): every cache read but a sequence's. Asked only of reads in
 * the BUDGETED scope, which are the parallel queue's: a task waits for each.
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
    if( (!waiting && Task_QueueOf(task) != app->background_runner.queue) || sequence || App_TaskNeededNow(app, task) )
        return COOP_NOW;
    return COOP_WHEN_THERE_IS_TIME;
}

static void
app_io_window_open(struct App* app)
{
    assert(app);
    assert(app->frame_runner.px);
    Platform_IO_BudgetWindow(app->frame_runner.px, app_io_ledger(app));
}

static void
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

/* What the parked main head waits on, a held read or a group being unpacked: now. */
static void
app_io_expedite_read(
    void* ud,
    struct ToriRS_Task* task)
{
    struct App* app = ud;

    assert(app);
    assert(task);
    if( task->park.kind == TORIRS_TASK_WAIT_READ )
        (void)Platform_IO_Expedite(app->frame_runner.px, &ToriRS_IO_AskOfTrigger(task->park.trigger)->item);
    else
        (void)CoopBridge_Hurry(app->coop, task);
}

/*
 * The main queue's head is parked: answer, now, every held read the chain
 * under it reaches (AssetNeededNow_ForEachRead), and unpack what is being
 * unpacked for it. Work the main queue waits
 * for is never budgeted. A walk cut at its depth bound may have missed one,
 * so then everything held is answered (FLUSH), as it would have been with no
 * budget. Returns 1 when it answered anything.
 */
static int
app_io_expedite_head(struct App* app)
{
    Platform_IO* px;
    int held_before;
    int unpacking_before;
    int truncated;

    assert(app);
    px = app->frame_runner.px;
    /* Without a ledger nothing waits for a frame's time: what is unpacked on the
     * worker then (behind the loading bar) may stay there. */
    if( !app_io_ledger(app) || !app->packet_runner.queue->head )
        return 0;
    held_before = Platform_IO_BudgetHeld(px);
    unpacking_before = CoopBridge_Unpacking(app->coop);
    if( held_before == 0 && unpacking_before == 0 )
        return 0;
    truncated = AssetNeededNow_ForEachRead(
        app->packet_runner.queue->head,
        app->frame_runner.queue,
        app->background_runner.queue,
        app->assets,
        app_io_expedite_read,
        app);
    if( truncated )
        (void)CoopBridge_HurryAll(app->coop);
    if( truncated && Platform_IO_BudgetHeld(px) > 0 )
    {
        int const was = Platform_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);

        TORIRS_REPORT(
            "io_budget: the walk under main head %s was cut; answering all %d held reads\n",
            app->packet_runner.queue->head->name,
            Platform_IO_BudgetHeld(px));
        Platform_IO_Pump(px);
        (void)Platform_IO_BudgetScope(px, was);
    }
    ToriRS_IO_Settle(app->frame_runner.pass->door);
    return Platform_IO_BudgetHeld(px) != held_before || unpacking_before > 0;
}

/* One pass of the parallel queue in the BUDGETED scope (FLUSH stays FLUSH):
 * the main queue's drain's pass under its parked head. */
static void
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
 * The parked main head could not be moved and reads are held: answer every
 * one (FLUSH). The walk (app_io_expedite_head) answers the head's own; this
 * is for a chain it did not follow, so it is said, with the head's name.
 * What is being unpacked is unpacked likewise. Returns 1 when it did anything.
 */
static int
app_io_flush_for_head(struct App* app)
{
    Platform_IO* px;
    int held;
    int scope;

    assert(app);
    if( !app_io_ledger(app) || !app->packet_runner.queue->head )
        return 0;
    px = app->frame_runner.px;
    held = Platform_IO_BudgetHeld(px);
    if( held == 0 )
        return CoopBridge_HurryAll(app->coop) > 0;
    TORIRS_REPORT(
        "io_budget: main head %s cannot move with %d reads held; answering them all\n",
        app->packet_runner.queue->head->name,
        held);
    scope = Platform_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
    Platform_IO_Pump(px);
    ToriRS_IO_Settle(app->frame_runner.pass->door);
    (void)Platform_IO_BudgetScope(px, scope);
    return Platform_IO_BudgetHeld(px) != held;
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

/*
 * THE MAIN QUEUE'S DRAIN (app_internal.h): the packet pump, the script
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
        /* A read the head waits on that the frame budget holds is answered
         * now: the main queue's work is never budgeted. The rest of the
         * parallel queue's pass is the frame's (BUDGETED): it runs every ready
         * task, and a gather's loads are among them. */
        (void)app_io_expedite_head(app);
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
        /* The parallel queue cannot move the head: what it waits on may be a
         * loader's heavy half on the deferred queue, which is needed now
         * (App_TaskNeededNowFinish) -- finished here, without the clock. */
        if( !app->frame_runner.progressed && !App_TaskNeededNowFinish(app) )
        {
            /* Nothing moves the head and reads are held: one the walk did not
             * reach may be its. Answer them all, as with no budget, rather
             * than let the main queue wait for a window. */
            if( !app_io_flush_for_head(app) )
                break;
        }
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
        App_TaskNeededNowCheck(app);
    return stat;
}

/* App_RunOnce is on the stack (a counter, not a flag: the hover frames are
 * sequential App_RunOnce calls, never nested ones, but a count cannot be
 * left wrong by either). */
static int g_app_run_once_depth;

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
            : app->packet_runner.stepping     ? "a pass of the main queue"
            : app->frame_runner.stepping      ? "a pass of the parallel queue"
            : app->background_runner.stepping ? "a pass of the background queue"
            : app->frame_runner.in_pump       ? "a pump of the parallel queue"
            : app->background_runner.in_pump  ? "a pump of the background queue"
                                              : NULL;
    if( !where )
        return;
    snprintf(line, sizeof(line), "the between-frames pump was entered from inside %s", where);
    TaskRunner_ContractBreach(line);
    assert(!g_app_run_once_depth);
    assert(!site);
    assert(!app->packet_runner.stepping);
    assert(!app->frame_runner.stepping);
    assert(!app->background_runner.stepping);
    assert(!app->frame_runner.in_pump);
    assert(!app->background_runner.in_pump);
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
static void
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

/* What the worker thread sent and what the browser read, taken in one place:
 * between frames as well as in them, as landed reads are. An App a test built by
 * hand has no thread and no bridge (App_Init makes them). */
static void
app_take_arrivals(struct App* app)
{
    bool const allowed = App_WorkerThreadAllowed(app);

    if( app->frame_runner.pass )
        ToriRS_IO_Settle(app->frame_runner.pass->door);
    if( app->worker_thread )
        ToriPlatform_WorkerThread_SetAllowed(app->worker_thread, allowed);
    if( app->coop )
        CoopBridge_Pump(app->coop, allowed);
}

/*
 * The main queue's head goes on if what it waited for is here: a packet, a
 * mount, the boot. No packet is popped. A head that asked for a frame waits for
 * it (App_DrainMain): it can run as soon as that frame has, so the loop does not
 * sleep through it; one that waits on a read or a load only waits.
 */
static void
app_resume_main(
    struct App* app,
    int* steps)
{
    long const passes_before = app->packet_runner.passes + app->frame_runner.passes;
    char const* site;
    enum TaskRunnerStat stat;
    int passes;

    if( !app->packet_runner.queue->head )
        return;
    site = App_QueueSiteEnter("the main queue's resume");
    stat = App_DrainMain(app);
    App_QueueSiteLeave(site);
    passes = (int)(app->packet_runner.passes + app->frame_runner.passes - passes_before);
    if( RS_ClientPhase_Booting(&app->phase) )
        BootPumpStats_NoteBootSteps(&app->pump_stats, passes);
    *steps += passes;
    if( stat == TASK_RUNNER_RENDER )
        BootPumpStats_SetRunnable(&app->pump_stats);
    else if( stat != TASK_RUNNER_IDLE )
        BootPumpStats_SetPending(&app->pump_stats);
    if( app->packet_runner.progressed )
        BootPumpStats_SetMoved(&app->pump_stats);
}

/*
 * TAKE WHAT HAS COME, between two turns: the arrivals, the loads they ended (the
 * parallel queue, to a standstill), the continuations that waited for those,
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
 * THE PARALLEL QUEUE HAS NO LIMIT HERE: not a count of steps a frame, which made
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
    long background_passes;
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
    background_passes = app->background_runner.passes;
    main_passes = app->packet_runner.passes;
    app->frame_runner.telemetry.in_pump = !from_frame;
    /* What follows describes THIS pump: the loop asks it whether to sleep. */
    BootPumpStats_PassBegin(&app->pump_stats);
    TaskProf_ComputeCheckOff(&app->frame_runner, booting);
    stat = app_pump_parallel(app, booting, &steps, &moved);
    App_ContinuationsLand(app);
    app_resume_main(app, &steps);
    if( TaskRunner_HasReady(&app->frame_runner) )
        stat = app_pump_parallel(app, booting, &steps, &moved);
    if( moved )
        BootPumpStats_SetMoved(&app->pump_stats);
    BootPumpStats_NoteFrame(
        &app->pump_stats, from_frame, booting, app->packet_runner.frame_settle_pending, steps, APP_ASYNC_STEP_LIMIT);
    /* The parallel pump ends only with every task done or parked, so what it
     * leaves only waits: the loop waits for it in naps, never spinning on it. */
    if( stat != TASK_RUNNER_IDLE && (stat != TASK_RUNNER_WAITING || app_parallel_waits_on_work(app)) )
        BootPumpStats_SetPending(&app->pump_stats);
    app->frame_runner.telemetry.in_pump = 0;
    if( from_frame )
        return;
    /* Scripts whose turn is the next frame's: that frame need not wait. */
    if( !booting && app->packet_runner.frame_settle_pending && !app->packet_runner.queue->head )
        BootPumpStats_SetRunnable(&app->pump_stats);
    background_passes = app->background_runner.passes - background_passes;
    g_contract_tally.between_main_passes += app->packet_runner.passes - main_passes;
#if defined(TORIRS_PLATFORM_WEB)
    /* Its passes are this pump's own, not a breach. */
    (void)app_deferred_step_landed(app);
#endif
    g_contract_tally.between_background_passes += background_passes;
    TaskRunner_CheckBetweenFramesExit(background_passes);
    app_io_window_close(app, "between");
}

/*
 * App_RunOnce returns no commit, and says why: the frame contract's first
 * run-time check (app.h). Every reason is named and classed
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

static int
app_run_once_body(
    struct App* app,
    uint64_t now_ms,
    struct LibToriRS_Input* input);

int
App_RunOnce(
    struct App* app,
    uint64_t now_ms,
    struct LibToriRS_Input* input)
{
    /* TORIRS_EDITOR_FRAME_STATS=1 (perf/frame_stats.h): the frame that just
     * ended is one sample; this one's RunOnce span joins the frame phase,
     * App_Render adds its own. */
    static int report_armed = 0;
    uint64_t const t0 = FrameStats_Now();
    int const alone = !app->slice.frame_open;
    int result;
    uint64_t const stats_t0 = TASK_PROFILING ? TaskRunner_Now(&app->background_runner) : 0;

    if( alone )
        App_FrameOpen(app, PlatformWindow_TicksUs(), APP_LOGIC_TICK_MS * 1000u, false);
    app->slice.frame_open = 0;
    FrameStats_FrameEnd();
    if( t0 && !report_armed )
    {
        report_armed = 1;
        atexit(FrameStats_Report);
    }
    RebuildFrameStats_ClearMarks(&app->rebuild_frames);
    FrameClockSerial_NoteRunOnce(&app->frame_clock.serial);
    app_io_window_open(app);
    app_rebuild_mark(app, "start");
    g_app_run_once_depth++;
    result = app_run_once_body(app, now_ms, input);
    app_world_job_contract_frame(app, result);
    app_rebuild_mark(app, "body_rest");
    /* The CS2 jit pack's write-behind (docs/archive/2026-11/CS2_JIT.md 4.1): an ordinary
     * background task when a store is due. Outside the body for the same
     * reason as the sliced work below. */
    app_cs2jit_frame(app);
    App_ContinuationsAsk(app);
    /* Outside the body, so that none of its early returns (a latched frame,
     * a boot) can starve the background queue. */
    app_slice_early(app);
    if( alone && App_SlicesWork(app) )
    {
        Ledger_Drawn(&app->ledger, 0);
        App_RunSliced(app);
    }
    /* The frame a main-queue task asked for (RENDER) has run: what it
     * leaves is what the platform draws, and the task may be resumed. Held
     * or not (a boot that keeps its last frame, App_BootHoldsLastFrame):
     * the request is "a frame before I am resumed", not "a committed one",
     * and a boot behind a held frame would otherwise never be resumed. */
    TaskRunner_RenderShown(&app->packet_runner);
    g_app_run_once_depth--;
    app_rebuild_mark(app, "bg_early");
    app_io_window_close(app, "frame");
    FrameStats_Span(FRAME_STATS_FRAME, t0);
    app_taskq_stats_frame(app, TASK_PROFILING ? TaskRunner_Now(&app->background_runner) - stats_t0 : 0);
    return result;
}

/* A phase ends the frame: App_RunOnce returns `why`'s withheld result. */
int
app_frame_stop(
    struct App* app,
    struct AppFrame* f,
    enum SettleGateWithhold why)
{
    assert(f);
    f->result = app_frame_withheld(app, why);
    return 0;
}

/*
 * Settle the main queue's client scripts (app_settle_cs2_frame) and, when
 * they reached their fixed point, resolve the layout they left. `mark`, when
 * given, is the rebuild mark noted between the two (app_rebuild_mark).
 * Returns the settle's status: anything but TASK_RUNNER_IDLE leaves the
 * layout unresolved, for the caller to withhold the frame or carry on.
 */
enum TaskRunnerStat
app_frame_settle_and_layout(
    struct App* app,
    char const* mark)
{
    enum TaskRunnerStat stat;

    assert(app);
    stat = app_settle_cs2_frame(app);
    if( mark )
        app_rebuild_mark(app, mark);
    if( stat != TASK_RUNNER_IDLE )
        return stat;
    UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    return stat;
}

/*
 * All Settings rows, drained here and not inside the VM.
 *
 * The builtins that implement the Activities category read their own
 * varbits and need nothing from this; what needs it is the pair of BUTTON
 * rows, which have no varbit to read. See RS_CS2Host_TakeSettingsAction.
 */
static void
app_frame_settings_actions(struct App* app)
{
    int setting_id;
    int setting_value;

    assert(app);
    while( RS_CS2Host_TakeSettingsAction(&app->host, &setting_id, &setting_value) )
    {
        /*
         * The two BUTTON rows, which the cache does not act on itself.
         *
         * "Clear your highlighted tiles" and "Clear your highlighted
         * NPCs" both reach the settings apply hub, whose switch has no
         * case for either -- the only thing it does for them is write the
         * setting id to the settings-changed varbit, which is how they get
         * here at all. The reference clears the group natively; so does
         * this.
         *
         * Which group each is, and why they are different groups even
         * though both are 6, is stated once in rs_highlight.h beside the
         * two constants -- a cache id this client has to know by number
         * belongs where it can be checked against the cache.
         */
        int const clear_tiles = app_setting_id(app, APP_SETTING_CLEAR_TILE_MARKERS);
        int const clear_npcs = app_setting_id(app, APP_SETTING_CLEAR_NPC_TAGS);
        /* Both tested for >= 0 first: an undeclared row is -1, and the id
         * on the wire must never be allowed to match "there is no such
         * row". */
        /* A settings row is only ever recorded by a CS2 revision's script
         * (rs_cs2_settings_record_action), and the highlight groups are its
         * tables (RS_CS2HostTables). */
        assert(app->host.tables);
        if( clear_tiles >= 0 && setting_id == clear_tiles )
            RS_HighlightClear(
                &app->host.tables->highlight, RS_HIGHLIGHT_TILE, RS_HIGHLIGHT_GROUP_TILE_MARKERS);
        else if( clear_npcs >= 0 && setting_id == clear_npcs )
            RS_HighlightClear(
                &app->host.tables->highlight, RS_HIGHLIGHT_NPC, RS_HIGHLIGHT_GROUP_NPC_TAGS);
    }
}

/*
 * The frame's prologue: the FRAME memory group, the clock, the input claims,
 * the plugins' frame start, the settings drain, and the developer chrome and
 * side-apps that read input ahead of the game. Runs on every frame, boot
 * included -- a toggle here has to latch while the tree is still baking.
 */
static void
app_frame_begin(
    struct App* app,
    struct AppFrame* f,
    uint64_t now_ms)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /* The FRAME group's one reset site: a frame runs from one App_RunOnce to
     * the next, rendering included, in the live loop and every headless lane.
     * Whatever the last frame took from ToriMem_Frame() must have been freed
     * or rewound by now, and the reset checks it (src/mem/torirs_mem.h). */
    ToriMem_FrameEnd();

#ifdef TORIRS_EMBED_SERVER
    /* Exactly one frame per transport poll while a party link is up. */
    ToriRSServer_EmbedPartyAuditFrame();
#endif
    /* `now_ms` is the game clock's game_ms (clock/game_clock.h): already
     * stretched by k, already on the replay's speed limit. */
    f->now_ms = now_ms;

    /* The shell keeps this input frame intact when settlement returns before
     * interaction. Mark it consumed only after the stable-tree gate below; a
     * post-interaction async yield must not replay the same click. */
    ToriRS_InputClaimsBeginFrame(&app->input_claims);

    /* Park this frame's input where the plugin api can reach it: a handler
     * fires from inside the overlay and menu builds, far below the frame that
     * owns the pointer. Cleared at the end of the frame, so a plugin can never
     * read a stale one. */
    ToriRS_FrameModifiersParkInput(&app->frame_modifiers, input);

    /* Plugins before the built-in developer tools, for the same reason those
     * run first: a plugin panel's toggle has to latch during a boot, and
     * anything it changes has to be visible to this frame's emit rebuild. */
    app->overlays.batch_started = false;
    PluginHost_FrameStart(app->plugins, now_ms, FrameClockFps_Drawn(&app->frame_clock.fps));
    /* After the frame handlers, not before: a plugin that re-authors its
     * geometry from on_frame gets it on screen this frame rather than next.
     * No geometry under plugins=none: nothing could have authored any. */
    if( app->plugin_geometry )
        app_plugin_geometry_settle(app);
    app_frame_settings_actions(app);

    /* Not left to the tick: a test clock may be paused, and what a plugin or the
     * settings panel asked just now is still due. */
    (void)app_cs2_deliver_outbox(app);

    /* The side-apps' first key readers (the map editor's hotkeys), before
     * every other: a chord one claims (Ctrl+S) must be withheld from the
     * manifest's debug hotkeys the overlay, the loc editor and the camera
     * read below, and its keys stay consumed for the world hotkeys. */
    SideApps_Frame(app->side_apps, SIDE_APP_PHASE_FIRST_KEYS, app_side_app_host(app), input);

    /* Developer overlay first: its toggle key has to latch during a boot too,
     * and its readout has to be current before this frame's emit rebuild. */
    /* The developer chrome's clock: a hovered widget's tooltip shows after
     * TORIRS_CHROME_TOOLTIP_DELAY_MS of it (ui/ owns no clock). */
    uint64_t const t_ui = FrameStats_Now();
    /* No developer chrome ([memory] debug=0): none of this runs. */
    if( app->dev_overlay )
    {
        ToriRSChrome_Tick(&app->dev_overlay->ui, (int64_t)now_ms);
        app_debug_overlay_tick(app, input);
    }
    /* Right after the developer overlay, because it shares that instance: the
     * tick above is what routed this frame's mouse into dev_overlay->ui, and the
     * picker's own drain has to run against the activation that produced. */
    if( app->dev_overlay )
    {
        app_settings_colour_tick(app);
        app_settings_number_tick(app);
    }
    /* Plugin settings beside the other developer chrome, and before the loc
     * editor for the same reason it runs before the map editor: whoever is
     * open drains the shared activation latch, so order decides who sees a
     * click first. This one only takes activations it owns. */
    /* plugins=none: no window to tick. */
    if( app->plugin_win )
        app_plugin_panel_tick(app, input);
    /* The dev panels next (the loc editor's among them), same reasoning --
     * and they have to run before anything downstream reads the frame claim
     * for click-to-walk. */
    app_dev_panels_tick(app, input);
    /* Who owns this frame's pointer, latched after the chrome ticks that may
     * have moved, opened or closed a panel and before anything else acts on
     * it -- so every consumer below answers the question the same way. */
    ToriRS_InputClaimsLatchChromePointer(
        &app->input_claims, app_chrome_wants_pointer(app, input->curr.mouse_x, input->curr.mouse_y));
    /* The side-apps' frame work on the latched pointer (the map editor's
     * panel, after the loc editor for the same reason and in the same order
     * it is drawn: both read this frame's hover, and the map editor acts on
     * activations the overlay latched during the calls above). */
    SideApps_Frame(app->side_apps, SIDE_APP_PHASE_POINTER_LATCHED, app_side_app_host(app), input);
    FrameStats_Span(FRAME_STATS_EDITOR_UI, t_ui);

    /*
     * Is the link still worth talking to?
     *
     * Ahead of everything else, and ahead of the BOOTING early-out, because
     * one of the things it measures is the gap since the last frame — a frame
     * that concludes the client was asleep must reach that conclusion before
     * it spends the frame draining what arrived while it was.
     */
    app_net_link_watch(app, now_ms);
    FrameClockSerial_NoteFrameAt(&app->frame_clock.serial, now_ms);
    /* The monotonic clock the idle-time and trading-post age commands read. */
    app->host.client.now_ms = (int64_t)now_ms;
}

/*
 * The parallel queue's pump at the top of the frame (App_PumpAsync), and the
 * title swap that has to precede the BOOTING test.
 */
static void
app_frame_pump_top(struct App* app)
{
    assert(app);

    {
        uint64_t const t_pump = FrameStats_Now();
        App_PumpAsync(app, 1);
        /* A local load whose gather has ended on the background queue is
         * built and finished here, where the parallel pump used to finish
         * it when it ran there. */
        app_world_local_load_poll(app);
        FrameStats_Span(FRAME_STATS_PUMP, t_pump);
    }
    /* Before the BOOTING test: the swap puts the session straight back into
     * BOOTING for the title bake, so the frame that saw the warm gameframe
     * bake settle still renders a loading screen, never the gameframe. */
    app_title_swap_if_pending(app);
}

/*
 * A BOOTING frame stops here: no logic and no interaction until the tree
 * exists. Returns 1 to go on; 0 when the frame ends (f->result).
 */
static int
app_frame_boot_gate(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    uint64_t const now_ms = f->now_ms;

    if( RS_ClientPhase_Booting(&app->phase) )
    {
        /* Loading screen frame; no logic/interaction until the tree exists. */
        FrameClockStep_Skip(&app->frame_clock.step, now_ms);
        /* Unless this bake has a frame worth keeping behind it: no commit, so
         * the host presents the one it already has, and the redraw request stays
         * raised for the frame that finds the tree finished. @see
         * App_BootHoldsLastFrame. */
        if( App_BootHoldsLastFrame(app) )
            return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_BOOT);
        RedrawRequest_Clear(&app->redraw_request);
        RenderSkip_NoteEmit(&app->render_skip, app->tree ? app->tree->dirty_gen : 0u);
        TaskRunner_CheckPublishedAtStandstill(&app->frame_runner, "the boot frame");
        /* Published: the loading screen is this frame. */
        f->result = 1;
        return 0;
    }
    return 1;
}

/*
 * Reconcile the plugin layout with the settled tree (App_PluginLayoutTick),
 * and close any minimenu whose rows that reconciliation took away: the
 * current view's, then -- under the runner camera split -- `other`'s, leaving
 * `back` as the frame's view. Run twice a frame: before interaction, and as
 * the publication fence after it.
 */
void
app_frame_reconcile(
    struct App* app,
    struct App_WorldView* other,
    struct App_WorldView* back)
{
    assert(app);
    assert(other);
    assert(back);

    App_PluginLayoutTick(app);
    /* A popup retained from the previous frame must not keep native rows live
     * after that reconciliation suppressed or rebuilt their component. */
    app_minimenu_close_if_stale(app);
    if( app->world_views.split.attached )
    {
        app->world_views.frame = other;
        app_minimenu_close_if_stale(app);
        app->world_views.frame = back;
    }
}

/*
 * Everything after the input passes that reads the frame's keys and pointer:
 * the transmits they raised, the chat line a submit released, the camera,
 * the hotkeys, the drag machines and the idle timer.
 */
static void
app_frame_after_input(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /* Click handlers can unhide tabs; pump immediately so the freshly visible
     * widgets populate this frame instead of one tick later. Early-outs when
     * nothing was unhidden. */
    if( f->out.intent_count > 0 || f->out.key_target_count > 0 )
        RS_CS2_PumpTransmits(&app->host);

    /* The line was sent this frame, so the focus goes with it: the next key
     * belongs to the hotkeys again until Enter asks for the line back. Applied
     * here rather than in the focus tick because the dat1 RS_Chat_HandleKey
     * loop had to have the frame's Enter first. Dead at a cache revision,
     * where there is no client-owned focus and `f->chat_submit_pending` is never
     * raised -- the chatbox's own onKey script owns submitting there. */
    if( f->chat_submit_pending && UIChatLine_InputActive(&app->chat_line) )
    {
        UIChatLine_SetInputActive(&app->chat_line, 0);
        RedrawRequest_Raise(&app->redraw_request);
    }

    /* Every one of these reads the same key queue the login form just drained;
     * none of them has anything to act on before a world exists. */
    if( app->world_views.split.menu_bound_to_player_client )
        App_ViewSplitBindPlayerClient(app, 0);
    if( !f->title_captures_keys )
    {
        if( app->world_views.split.attached )
        {
            /* The camera keys, middle button and wheel are the WATCHER's:
             * they steer the PlayerClient view from the physical events
             * alone. The runner turns its camera through its verbs. */
            app->world_views.frame = &app->world_views.views[APP_VIEW_PLAYER_CLIENT];
            app_world_camera_keys(app, &app->world_views.split.physical_input, &f->out);
            app_world_camera_mouse(app, &app->world_views.split.physical_input, &f->out);
            app->world_views.frame = &app->world_views.views[APP_VIEW_RUNNER];
        }
        else
        {
            app_world_camera_keys(app, input, &f->out);
            app_world_camera_mouse(app, input, &f->out);
        }
        /* Before the debug world hotkeys: a configured binding claims its key
         * so the same press cannot also spawn something. */
        app_ui_hotkeys(app, input);
        app_world_hotkeys(app, input, &f->out);
        app_inv_drag_tick(app, input, f->out.minimenu_consumed_pointer);
        app_worldmap_drag_tick(app, input, f->out.minimenu_consumed_pointer);
    }

    /*
     * The client's idle logout (deob client.java:9616; Client-TS
     * `idleCycles > 4500`): no mouse and no keyboard for the era's
     * idle_logout_cycles (revconfig [features]), and it opens its own 250-cycle
     * logout window and sends IDLE, which the server answers with a logout
     * (reason `kicked`) once nothing holds it. A test driver's calls count as
     * input (App::drive_activity): it acts without the pointer.
     */
    {
        int had_input = input->key_event_count > 0 || input->curr.mouse_button_down[TORIRSM_LEFT] ||
                        input->curr.mouse_button_down[TORIRSM_RIGHT] ||
                        input->curr.mouse_x != input->prev.mouse_x ||
                        input->curr.mouse_y != input->prev.mouse_y || app->drive_activity;

        /* A clientscript's idletimer_reset (3329) stamps the host's clock
         * past the frame clock's last input: the same as input. */
        if( app->host.client.last_input_ms > 0 &&
            (uint64_t)app->host.client.last_input_ms > app->frame_clock.idle.last_input_ms )
            had_input = 1;

        app->drive_activity = 0;
        uint64_t const idle_timeout_ms =
            (uint64_t)ToriRS_Features_IdleLogoutCycles(&app->features) *
            TORIRS_IDLE_LOGOUT_CYCLE_MS;
        int const idle_due = FrameClockIdle_Note(
                &app->frame_clock.idle,
                had_input,
                FrameClockSerial_LastFrameMs(&app->frame_clock.serial),
                idle_timeout_ms);
        /* What idletimer_get (3328) counts down from. */
        app->host.client.last_input_ms = app->frame_clock.idle.last_input_ms
                                             ? (int64_t)app->frame_clock.idle.last_input_ms
                                             : -1;
        app->host.client.idle_timeout_ms = (int64_t)idle_timeout_ms;
        if( idle_due && app->net && app->net->state == TORIRS_NET_GAME )
        {
            SessionEnd_RequestLogout(&app->session_end);
            APP_NET_SEND(
                app, net_out_idle_timer(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf)));
        }
    }
}

/*
 * The scripts the input passes dispatched, settled into this frame, with the
 * drag pickup they staged. Returns 1 to go on; 0 when the frame ends
 * (f->result).
 */
static int
app_frame_settle_after_input(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);

    if( !f->ran_cs2 )
        return 1;
    /* A hook dispatched by the input passes is only raised. Its script applies
     * before this frame's layout and emit -- the reference runs it on the spot --
     * or a dragged thumb would move while its caps and the scroll layer stayed a
     * frame behind. Twice: a press on a scrollbar's track stages a drag pickup
     * (cc_dragpickup), taken in this same frame so that the thumb jumps under
     * the cursor now, and the pickup's own hook can raise more. */
    for( int pass = 0; pass < 2; pass++ )
    {
        if( app_frame_settle_and_layout(app, NULL) != TASK_RUNNER_IDLE )
            return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
        if( pass == 0 )
            app_frame_drag_pickup(app, f->input);
    }
    return 1;
}

/*
 * The value scripts of the CS1 interfaces: which components are active and what
 * their %N stand for, from the varps, stats and inventories as this frame's
 * packets, ticks and clicks have left them. The reference asks as it draws; here
 * it is the end of the frame's settle, once a frame, and the emit reads the
 * answers. Returns 1 when an inventory opcode mounted the interface it names,
 * whose loads the frame's pump has not seen.
 */
static int
app_frame_eval_value_scripts(struct App* app)
{
    uint32_t const generation = app->tree->generation;

    if( RS_CS1Host_EvalTree(&app->cs1_host) )
        RedrawRequest_Raise(&app->redraw_request);
    if( app->tree->generation == generation )
        return 0;
    UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    return 1;
}

/*
 * The end of the turn, before the gate: the scripts still owed and the value
 * scripts, to a fixed point, then the parallel queue once. Returns 1 to go on; 0
 * when the frame ends (f->result).
 *
 * The pump is last because every one of those can ask for a load, and a frame is
 * published over a parallel queue at a standstill
 * (TaskRunner_CheckPublishedAtStandstill). It can raise no script: a load that
 * ends applies nothing by itself, what waited for it lands between turns.
 */
static int
app_frame_last_pump(
    struct App* app,
    struct AppFrame* f)
{
    int steps = 0;
    int moved = 0;

    assert(app);
    assert(f);

    /* A tree rebuilt last frame took every scripted overlay with it, and the
     * sweep that found it raised the refire (app_entity_overlay_layout):
     * the ADD triggers it re-fires queue a subject task and a client script
     * each, so they are fired here and settled into this frame. */
    if( RS_ClientTriggerRefire_Take(&app->script_watch.trigger_refire) )
        app_client_triggers_refire(app);
    /* The heads the tree needs and that nothing is loading are asked for here,
     * not by the bind after the pump (app_if_head_poll). */
    app_if_head_wants(app);
    for( int rounds = 0;; rounds++ )
    {
        if( rounds > APP_ASYNC_STEP_LIMIT )
            app_pump_backstop("value script", rounds, 0);
        if( app->packet_runner.frame_settle_pending &&
            app_frame_settle_and_layout(app, NULL) != TASK_RUNNER_IDLE )
            return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
        /* An interface it mounted has value scripts of its own, and may have
         * raised a load script. */
        if( !app_frame_eval_value_scripts(app) )
            break;
    }
    (void)app_pump_parallel(app, 0, &steps, &moved);
    assert(!app->packet_runner.frame_settle_pending && "a load raised a client script");
    return 1;
}

/*
 * THE QUEUES A FRAME RUNS (the frame contract is app.h's, beside the
 * runners). The main queue (app->packet_runner: the packets in order, the
 * boot, and every client script, hook, timer fire and transmit handler,
 * first in first out) HOLDS the frame: nothing is published until it is
 * drained and its script settle has reached its fixed point. The parallel
 * queue (app->frame_runner) does NOT: a task on it (a loader) is carried across
 * frames and a frame published over it is a correct frame, as it is over a
 * continuation that has not landed (app/app_continuation.h). Every phase that must have
 * the main queue's work done drains it through one function (App_DrainMain:
 * the packet pump, each script settle, the boot), which steps the parallel
 * queue while the main queue's head is parked on it. The parallel queue is
 * also pumped near the top of every frame until every task is done or
 * parked (App_PumpAsync), after the logic ticks, and last before the gate.
 * The background queue gets one pump after the body (app_slice_early) and one
 * after the picture (App_RunSliced). Every `return 0` below names its reason (app_frame_withheld), and a reason that is not
 * the packet side's is a breach.
 */
static int
app_run_once_body(
    struct App* app,
    uint64_t now_ms,
    struct LibToriRS_Input* input)
{
    struct AppFrame f = { .input = input };

    assert(app);
    assert(input);

    app_frame_begin(app, &f, now_ms);
    app_frame_pump_top(app);
    if( !app_frame_boot_gate(app, &f) )
        return f.result;

    if( !app_frame_turn(app, &f) )
        return f.result;
    /* Reconcile the gameframe only after the pre-interaction CS2 transaction
     * is complete. Applying it at the head of App_RunOnce made every later
     * CC_DELETEALL/CC_CREATE hand interaction a tree one generation newer
     * than the semantic bindings it was using. */
    app_frame_reconcile(
        app, &app->world_views.views[APP_VIEW_PLAYER_CLIENT], &app->world_views.views[APP_VIEW_RUNNER]);
    app_frame_latch_note(app, NULL);

    app_frame_interact(app, &f);
    app_frame_route_clicks(app, &f);
    UIInteraction_Publish(&app->interact, &f.out);
    if( f.out.need_redraw )
        RedrawRequest_Raise(&app->redraw_request);
    app_frame_dispatch_intents(app, &f);
    app_frame_route_keys(app, &f);
    app_frame_after_input(app, &f);

    if( !app_frame_settle_after_input(app, &f) )
        return f.result;
    if( !app_frame_last_pump(app, &f) )
        return f.result;

    /* Never publish a tree while a fenced server clientscript has not run.
     * This second gate covers a script request raised during interaction. */
    if( !App_FrameSettled(app) )
        return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_GATE);

    return app_frame_publish(app);
}

