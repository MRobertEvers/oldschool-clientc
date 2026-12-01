/*
 * The frame: App_RunOnce and the command drain, input ownership, and the
 * frame-time accessors.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "mem/torirs_mem.h"
#include "app/app_catalog_palette.h"
#include "app/app_record_thumbs.h"
#include "app/app_internal.h"
#include "platform/platform_web_telemetry.h"
#include "perf_audit.h"
#include "perf/frame_stats.h"

#ifdef TORIRS_EMBED_SERVER
/* The party's frame audit and the one reader of TORIRS_LOGIC_CYCLES_PER_FRAME
 * (raid seam21, "Lockstep, pinned"): the frame loop is the only place that
 * knows a frame happened and how many cycles it paid. */
#include "torirsserver/torirs_server_embed.h"
#endif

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

/*
 * TORIRS_LOGIC_CYCLES_PER_FRAME=k (headless only; raid seam21). A bounded
 * headless frame (TORIRS_MAX_FRAMES) pays k 20 ms logic cycles in a row instead
 * of one, and the embed transport's clock moves k x 20 ms per poll, so a 600 ms
 * server tick is still 30 client cycles -- every clientscript clock, animation
 * and timer sees the same 50 Hz -- while the frame loop (net poll, Lua driver
 * step, plugin pump, bookkeeping) runs 30/k times per tick instead of 30. k
 * must divide 30. 1 is the default and changes nothing. A shot taken at k > 1
 * is of the frame's last cycle.
 */
static int
app_logic_cycles_per_frame(void)
{
#ifdef TORIRS_EMBED_SERVER
    return ToriRSServer_EmbedLogicCyclesPerFrame();
#else
    static int cached;

    if( cached == 0 )
    {
        char const* env = getenv("TORIRS_LOGIC_CYCLES_PER_FRAME");
        int k = env && env[0] ? atoi(env) : 1;

        if( k < 1 || k > 30 || 30 % k != 0 )
        {
            fprintf(stderr, "app: TORIRS_LOGIC_CYCLES_PER_FRAME=%s must divide 30\n",
                    env ? env : "");
            abort();
        }
        cached = k;
    }
    return cached;
#endif
}

/* The ms clock a frame hands its timers. At k > 1 a frame is k x 20 ms of
 * game time, so the frame clock (content_test.c's virtual clock steps 20 ms a
 * frame) is stretched by k about its first reading, the same way the embed
 * transport stretches its own (net_transport_embed.c embed_clock_step). k = 1
 * returns `now_ms` untouched. */
static uint64_t
app_frame_clock(uint64_t now_ms)
{
    static int origin_set;
    static uint64_t origin;
    int const k = app_logic_cycles_per_frame();

    if( k == 1 )
        return now_ms;
    if( !origin_set )
    {
        origin_set = 1;
        origin = now_ms;
    }
    return now_ms >= origin ? origin + (now_ms - origin) * (uint64_t)k : now_ms;
}

/* Private to this unit, declared up front so definition order is free. */
static void
app_frame_latch_note(
    struct App* app,
    char const* reason);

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

/* This frame's content-test clock is held (App_LogicClockHold). */
static int s_logic_clock_held = 0;

void
App_LogicClockHold(int held)
{
    s_logic_clock_held = held != 0;
}

int
App_LogicClockHeld(void)
{
    return s_logic_clock_held;
}

static int
app_woken_since_pump(const struct App* app)
{
    return ToriRS_TaskWakes() != g_wakes_at_pump && TaskRunner_HasReady(&app->frame_runner);
}

int
App_AsyncPending(const struct App* app)
{
    assert(app);
    return BootPumpStats_Pending(&app->pump_stats) || app_woken_since_pump(app);
}

/*
 * Is a task left on the parallel queue waiting on WORK? Every task the pump
 * leaves is done or parked (TaskRunner_PumpToStandstill), and what it is
 * parked on says whether anything is loading: a read, a load or a join
 * counted on it, a trigger is; a CYCLE (PT_CONTINUATION_AWAIT_CYCLE: a timed loc
 * merge, an icon's back-off, the widget-icon release a tick after the
 * script asked) waits on game time, which only the logic tick moves.
 *
 * App_AsyncPending reports work, not time: the content test's virtual clock
 * (content_test.c) advances only while nothing is pending, so a widget icon
 * parked for its release tick held that clock still across a settle frame
 * and the quest driver's first command reached the server a tick early.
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
        if( task->io.pending )
            return 1;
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
    if( task->io.pending )
        return 1;
    if( !task->parked || task->park.on == TORIRS_PARK_CYCLE )
        return 0;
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
 * A READY head on the main queue with a script settle owed: the frame's
 * settle (App_PumpAsync runs it whenever one is owed) will run it without a
 * logic cycle -- a client script, or what was posted ahead of one, the
 * paced catch-up's deadline stopped. Before the scripts moved onto the main
 * queue such a script was a ready task on the parallel queue, which
 * App_ClientBusy counted; this keeps that. A ready head with no settle owed
 * is a packet the next logic cycle's pump runs (not counted: a held clock
 * would hold it forever), and a head parked on game time is not work.
 */
static int
app_main_head_ready_for_settle(const struct App* app)
{
    struct ToriRS_Task const* head;

    assert(app);
    head = app->packet_runner.queue->head;
    return head && app->packet_runner.frame_settle_pending && !head->parked && !head->io.pending;
}

int
App_ClientBusy(const struct App* app)
{
    assert(app);
    return App_MainQueueWaitsOnWork(app) || app_main_head_ready_for_settle(app) ||
           app_queue_busy(&app->frame_runner, 1) || app_queue_busy(&app->background_runner, 1);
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
    return head && head->io.pending;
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
     * queue's while the boot runs there (the one thing a between-frames pump
     * may step besides the parallel queue), and the background queue's, which
     * must stay 0 (app_between_frames_exit_check). */
    long between_boot_passes;
    long between_background_passes;
} g_contract_tally;

void
app_contract_note_background_floor(void)
{
    g_contract_tally.floor_pumps++;
}

int
App_QueueParkedPrint(struct App const* app)
{
    int n = 0;

    assert(app);
    n += TaskRunner_PrintParked(&app->packet_runner, stderr);
    n += TaskRunner_PrintParked(&app->frame_runner, stderr);
    n += TaskRunner_PrintParked(&app->background_runner, stderr);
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
            "; parallel pumps=%d (between frames %d: main passes %ld, all the boot's; background passes %ld) "
            "ended waiting=%d; background floor pumps=%d",
            g_contract_tally.pumps,
            g_contract_tally.pumps_between,
            g_contract_tally.between_boot_passes,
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
    uint64_t frame_us)
{
    assert(app);

    PerfAudit_EndFrame(frame_us);
    FrameTimeRing_Add(&app->frame_clock.frame_times, frame_us);
    app_rebuild_frames_note(app, frame_us);
}

void
App_NoteFrameDrawn(struct App* app)
{
    assert(app);

    FrameClockFps_NoteDrawn(
        &app->frame_clock.fps, FrameClockSerial_LastFrameMs(&app->frame_clock.serial));
}

uint64_t
App_LastFrameUs(struct App const* app)
{
    assert(app);

    return FrameTimeRing_NewestUs(&app->frame_clock.frame_times);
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
                if( getenv("TORIRS_RESIZE_DEBUG") )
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
                    if( getenv("TORIRS_RESIZE_DEBUG") )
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
            if( getenv("TORIRS_DEVICE_DEBUG") )
                TORIRS_REPORT(
                    "device status -> battery %d%% charging %d network %d\n",
                    (int)cmd->battery_percent,
                    (int)cmd->battery_charging,
                    (int)cmd->network_kind);
            break;
        }
        case TORIRS_CMD_PLUGIN_CHROME_TOGGLE:
            assert(header.length == 0);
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

static void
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
 * One pump of the parallel queue to a standstill (TaskRunner_PumpToStandstill):
 * every task that can run gets a turn, and passes go on until every task is
 * done or parked (on its read, a trigger, a count or a cycle). Nothing else
 * ends it. `*progressed` says whether any pass ran anything.
 */
static enum TaskRunnerStat
app_pump_parallel(
    struct App* app,
    int booting,
    int* steps_out,
    int* progressed)
{
    enum TaskRunnerStat stat;
    int steps = 0;
    char const* site = App_QueueSiteEnter("the parallel pump");

    stat = TaskRunner_PumpToStandstill(&app->frame_runner, APP_ASYNC_STEP_LIMIT, &steps);
    App_QueueSiteLeave(site);
    if( stat == TASK_RUNNER_PROGRESSED )
        app_pump_backstop("parallel", steps, booting);
    /* Every task a wake readied before this point has had its turn. */
    g_wakes_at_pump = ToriRS_TaskWakes();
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
 * waiting for an npc's body parts, Task_WorldLoad waiting for a region's map
 * squares, a script waiting for its sprites, the boot for its preload.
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

static enum TaskRunnerStat
app_drain_main_body(
    struct App* app,
    uint64_t deadline_us);

enum TaskRunnerStat
App_DrainMain(
    struct App* app,
    uint64_t deadline_us)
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
    stat = app_drain_main_body(app, deadline_us);
#ifndef NDEBUG
    g_drain_main_depth--;
#endif
    return stat;
}

static enum TaskRunnerStat
app_drain_main_body(
    struct App* app,
    uint64_t deadline_us)
{
    enum TaskRunnerStat stat;
    int moved = 0;
    int parallel_rounds = 0;

    assert(app);
    /* Owed only to a task still queued: a request whose task has since ended
     * (the headless App_BootWait steps the boot past its requests, and the
     * first frame then finds the boot gone) holds nothing. */
    if( TaskRunner_RenderOwed(&app->packet_runner) && app->packet_runner.queue->head )
    {
        app->packet_runner.progressed = 0;
        TaskRunner_SetHadWork(&app->packet_runner, 1);
        return TASK_RUNNER_RENDER;
    }
    for( ;; )
    {
        stat = TaskRunner_SettleFrameUntil(&app->packet_runner, deadline_us);
        if( app->packet_runner.progressed )
        {
            moved = 1;
            parallel_rounds = 0;
        }
        if( stat != TASK_RUNNER_WAITING || !TaskRunner_HeadParked(&app->packet_runner) )
            break;
        (void)TaskRunner_Step(&app->frame_runner);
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
        if( !app->frame_runner.progressed )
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
    return stat;
}

/*
 * The MAIN queue while the client boots. The boot (app_open_tree) runs
 * there: before login there are no packets, and the main queue is the one
 * queue on which a task may ask for a frame. It is drained like every other
 * time (App_DrainMain): until a task asks for a frame (RENDER), its head
 * waits on a read, or it is empty, stepping the parallel queue while the
 * head is parked on its loads.
 */
static enum TaskRunnerStat
app_pump_boot_main(
    struct App* app,
    int* steps,
    int* moved_out)
{
    enum TaskRunnerStat stat;
    long const passes_before = app->packet_runner.telemetry.passes + app->frame_runner.telemetry.passes;
    long passes;

    stat = App_DrainMain(app, 0);
    passes = app->packet_runner.telemetry.passes + app->frame_runner.telemetry.passes - passes_before;
    BootPumpStats_NoteBootSteps(&app->pump_stats, (int)passes);
    *steps += (int)passes;
    if( app->packet_runner.progressed || stat == TASK_RUNNER_RENDER )
        *moved_out = 1;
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

/*
 * What a between-frames pump stepped besides the parallel queue
 * (TaskRunner_CheckBetweenFramesExit), and the trace's tally of it.
 */
static void
app_between_frames_exit_check(
    struct App const* app,
    int booting,
    int main_allowed,
    long main_passes,
    long background_passes)
{
    assert(app);
    g_contract_tally.between_background_passes += background_passes;
    if( booting )
        g_contract_tally.between_boot_passes += main_passes;
    TaskRunner_CheckBetweenFramesExit(
        main_allowed,
        main_passes,
        background_passes,
        app->packet_runner.queue->head ? app->packet_runner.queue->head->name : NULL);
}

/*
 * One pump: the main queue while booting (its drain, App_DrainMain), a
 * client script's settle when one is owed (which drains the main queue too,
 * and may do so between frames: the scripts, and whatever was posted ahead
 * of them), then the parallel queue to a standstill. It never pops a packet.
 *
 * Extracted from App_RunOnce so it has two callers. The frame calls it once,
 * as it always has. The browser platform calls it again between frames, from
 * the executor's landed hook (torirs_web_io_pump, main.c), the moment a batch
 * of reads has been answered -- so a task whose answer arrived does not wait
 * for the next animation frame, or the next 4 ms setTimeout, to be resumed.
 * On a cold boot the difference is the whole of a serial chain's latency:
 * a CS2 script resolving its sprites one per yield paid a frame per sprite.
 * That extra pump is the frame contract's, not an exception to it: the
 * parallel queue is drained "whenever possible", and a landed batch is such a
 * moment (app.h).
 *
 * `from_frame` says which caller this is. Both step the same way and update
 * the same flags; only the per-frame accounting (boot frames, busy frames)
 * belongs to the frame, because a pump is not a frame -- and so does the
 * main queue's render request. A boot task that asked for a frame
 * (TASK_RUNNER_RENDER: "show a frame before I am resumed") is not resumed
 * until a frame has run since it asked: the main queue owes that frame
 * (TaskRunner_RenderOwed) until App_RunOnce has run one to its end, which is
 * where it says so (TaskRunner_RenderShown) -- the platform draws what
 * App_RunOnce leaves. A request made by the frame's own pump is paid by that
 * frame; one made between frames (the browser's torirs_web_io_pump, the
 * native loop's naps) is paid by the NEXT frame, whose pump therefore does
 * not resume the boot either, or the stage it asked to show would be stepped
 * past before it was drawn. The parallel queue is drained either way, so the
 * boot's loads keep landing; only the boot's own next step waits for the
 * frame it asked for.
 *
 * Safe to run outside a frame for the same reason a task may yield at any
 * pass: nothing a task does assumes it is inside App_RunOnce. The CS2 settle
 * does its layout resolve here when it reaches its fixed point, which is
 * what the frame would do at the same point; publication of the tree stays
 * with the frame, which sees the frame runner's had_work latch cleared and
 * refreshes.
 *
 * THE PARALLEL QUEUE HAS NO LIMIT HERE. The bound this replaced came in with
 * 8f3028ede (2026-07-22) under the note "once READY a small budget keeps
 * frame pacing", and had the relationship backwards: what it did was cap the
 * async pipeline at budget-times-framerate -- 32 x 50 = 1600 steps a second
 * once past boot -- while this client streams its entire world through that
 * pipeline, 516 containers on a cold rev-289 boot. Nor does a task's request
 * end it (only the main queue's tasks may ask for a frame), nor a clock (the
 * post-commit pace is the packet pump's, app_net.c), nor a settle that
 * finished its scripts with ordinary tasks still able to move. The step
 * limit is a runaway backstop that aborts; main() does not sleep while work
 * is queued (App_AsyncPending), so a pump that ends with reads out is
 * resumed at once.
 */
enum TaskRunnerStat
App_PumpAsync(
    struct App* app,
    int from_frame)
{
    enum TaskRunnerStat result = TASK_RUNNER_IDLE;
    long main_passes_before;
    long background_passes_before;
    int booting_before;
    /* May a between-frames pump step the main queue: while the boot runs
     * there, or through a script settle it owed (App_DrainMain). */
    int main_allowed;

    assert(app);
    if( !from_frame )
        app_between_frames_entry_check(app);
    main_passes_before = app->packet_runner.telemetry.passes;
    background_passes_before = app->background_runner.telemetry.passes;
    booting_before = RS_ClientPhase_Booting(&app->phase);
    main_allowed = booting_before;
    app->frame_runner.telemetry.in_pump = !from_frame;
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_ASYNC)
    {
        int booting = RS_ClientPhase_Booting(&app->phase);
        enum TaskRunnerStat stat = TASK_RUNNER_IDLE;
        enum TaskRunnerStat settle = TASK_RUNNER_IDLE;
        int steps = 0;
        int moved = 0;
        int settling_cs2;

        /* Cleared here and set below, so it describes THIS frame. The caller
         * uses it to decide whether to sleep: work still queued means the
         * frame cap would be pacing the pipeline rather than the screen. */
        BootPumpStats_PassBegin(&app->pump_stats);
        if( !from_frame )
            g_contract_tally.pumps_between++;
        TaskProf_ComputeCheckOff(&app->frame_runner, booting);
        if( booting && TaskRunner_RenderOwed(&app->packet_runner) )
        {
            /* The frame the boot asked for has not run yet: the boot waits
             * for it; its loads are drained below. It can run as soon as
             * that frame has (the next one, for a request made between
             * frames), so the loop must not sleep through it. */
            BootPumpStats_SetRunnable(&app->pump_stats);
        }
        else if( booting )
        {
            int main_moved = 0;
            enum TaskRunnerStat main_stat = app_pump_boot_main(app, &steps, &main_moved);
            /* The boot asking for a frame is the one result that can run on
             * at once: the next frame is its. A boot that waits on a read, or
             * is joined on the parallel queue's loads, only waits. */
            if( main_stat == TASK_RUNNER_RENDER )
                BootPumpStats_SetRunnable(&app->pump_stats);
            else if( main_stat != TASK_RUNNER_IDLE )
                BootPumpStats_SetPending(&app->pump_stats);
            if( main_moved )
                BootPumpStats_SetMoved(&app->pump_stats);
        }
        /* A script settle is owed on the main queue (a script posted, a
         * transmit pumped, or an earlier settle left its head parked). */
        settling_cs2 = !booting && app->packet_runner.frame_settle_pending;
        main_allowed |= settling_cs2;

        if( settling_cs2 )
        {
            settle = app_settle_cs2_frame(app);
            if( app->packet_runner.progressed )
                BootPumpStats_SetMoved(&app->pump_stats);
        }
        /* The settle steps the parallel queue only under a parked head; the
         * rest is drained here, settle or not. */
        stat = app_pump_parallel(app, booting, &steps, &moved);
        if( moved )
            BootPumpStats_SetMoved(&app->pump_stats);
        /* A pump is not a frame; a boot frame counts. */
        BootPumpStats_NoteFrame(&app->pump_stats, from_frame, booting, settling_cs2, steps, APP_ASYNC_STEP_LIMIT);

        /* Anything left means the loop must not pace it with the frame cap
         * (main.c, ToriRS_Pacer_LoopWait). The parallel pump ends only with
         * every task done or parked (WAITING: on a read, a trigger, a count
         * or a cycle), and a settle that did not finish ended the same way,
         * so what they leave only waits: the loop waits for it in naps, never
         * spinning on it. */
        if( stat != TASK_RUNNER_IDLE && (stat != TASK_RUNNER_WAITING || app_parallel_waits_on_work(app)) )
            BootPumpStats_SetPending(&app->pump_stats);
        if( settling_cs2 && settle != TASK_RUNNER_IDLE )
        {
            /* A settle the paced catch-up stopped (PACED) waits for the next
             * frame's budget like a parked head waits for its read: pending,
             * not runnable -- the loop must not spin frames to hurry it. */
            if( settle == TASK_RUNNER_WAITING || settle == TASK_RUNNER_PACED )
                BootPumpStats_SetPending(&app->pump_stats);
            else
                BootPumpStats_SetRunnable(&app->pump_stats);
        }
        /* Tree-affecting async work (CS2 hooks/transmits) finished: refresh.
         * (Not finished: the drain latched the main queue, and the settle
         * stays owed.) */
        if( settling_cs2 && settle == TASK_RUNNER_IDLE )
            UITreeRefresh_Raise(&app->tree_refresh);
        result = settling_cs2 ? settle : stat;
    }
    app->frame_runner.telemetry.in_pump = 0;
    if( !from_frame )
        app_between_frames_exit_check(
            app,
            booting_before,
            main_allowed,
            app->packet_runner.telemetry.passes - main_passes_before,
            app->background_runner.telemetry.passes - background_passes_before);
    return result;
}

/*
 * The web black box's `world_click`: what a left click on the world had to
 * work with. Its menu is built from the pickset the LAST rendered frame
 * hittested (app_world_pick_finish), so a click whose set is empty, or was
 * stamped at another pixel, runs "Walk here" with nowhere to walk and sends
 * nothing. On the iPad (2026-11-16) the first tap after every relogin did that
 * while the swapped-in world was still unbaked; this says which it was.
 *
 *   picks/terrain/scenery/actors  what the set held, by kind
 *   stamp                         1 when the set answers a pixel, and which
 *   in_view, absent               the pointer latch the pick was armed from
 *   fallback                      the off-map ground tile was used
 *   held                          frames a finger's tap waited for its pick
 *                                 (App.world_tap); 0 = ran at once
 */
static void
app_world_click_report(
    struct App const* app,
    int click_x,
    int click_y,
    struct RS_MinimenuBuildCtx const* mctx,
    int held_frames)
{
    struct World_PickSet const* set;
    int terrain = 0;
    int scenery = 0;
    int actors = 0;

    assert(app);
    assert(mctx);
    set = &app->world_views.frame->world_pickset;
    for( int i = 0; i < set->count; i++ )
    {
        if( set->items[i].type == WORLD_PICK_TERRAIN )
            terrain++;
        else if( set->items[i].type == WORLD_PICK_SCENERY )
            scenery++;
        else if( set->items[i].type == WORLD_PICK_NPC || set->items[i].type == WORLD_PICK_PLAYER )
            actors++;
    }
    ToriPlatformWeb_Telemetry(
        "world_click",
        "{\"x\":%d,\"y\":%d,\"picks\":%d,\"terrain\":%d,\"scenery\":%d,\"actors\":%d,"
        "\"stamp\":%d,\"sx\":%d,\"sy\":%d,\"in_view\":%d,\"absent\":%d,\"fallback\":%d,"
        "\"held\":%d}",
        click_x,
        click_y,
        set->count,
        terrain,
        scenery,
        actors,
        set->mouse_valid,
        set->mouse_x,
        set->mouse_y,
        app->world_views.frame->world_mouse_in_viewport ? 1 : 0,
        app->world_views.frame->pointer_absent ? 1 : 0,
        mctx->ground_fallback_valid ? 1 : 0,
        held_frames);
}

/*
 * A left click over bare world (no UI component hit): run the default menu
 * entry from world rows only -- Walk here / nearest entity op (reference
 * chooseDefaultMenuEntry over the last rendered frame's pickset). Returns 1
 * when a clientscript ran. `held_frames` is how long a finger's tap waited for
 * the pick (App.world_tap), 0 for every other click.
 */
static int
app_world_left_click(
    struct App* app,
    int x,
    int y,
    int held_frames)
{
    int ran_cs2 = 0;

    assert(app);
    struct RS_MinimenuBuildCtx mctx = {
        .tree = app->tree,
        .ui_host = &app->ui_host,
        .provider = app->provider,
        .assets = app->assets,
        .invs = &app->invs,
        .chat = &app->chat_source,
        .events_for_component = app_minimenu_events_for_component,
        .events_user = app,
        .player_ops = (char const(*)[40])app->player_ops.text,
        .player_ops_primary = app->player_ops.primary,
        .player_attack_option = app->player_ops.player_attack_option,
        .npc_attack_option = app->player_ops.npc_attack_option,
        .attack_option_model = app->features.attack_option_model,
        .world = app->world,
        .world_pickset = &app->world_views.frame->world_pickset,
        .click_in_world = true,
        /* Honour an armed "Use"/spell selection so a left-click on a world
         * target casts/uses (the TGT and USEHELD_ON rows) instead of
         * falling back to the target's default op. Without this a left-click
         * on an NPC with a spell armed built the plain ops and defaulted to
         * Attack (walk-to-melee "run up"), while the right-click menu cast. */
        .selection = app_minimenu_selection(app),
        .plugin_io_down = app_plugin_io_down(app) != 0,
        .wevs = &app->wevs,
        .view_world_fn = app_minimenu_view_world,
        .view_world_user = app,
    };
    struct UIMinimenu scratch;
    int default_idx;

    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    app_minimenu_ctx_ground_fallback(app, &mctx, x, y);
    app_sailing_menu_context(app, &mctx, x, y);
    /* The side-apps' menu flags (the loc editor's locedit_active, the map
     * editor's mapedit_select_active). */
    SideApps_MenuFlags(app->side_apps, &mctx);
    RS_Minimenu_Build(&mctx, x, y, &scratch);
    app_minimenu_apply_modes(app, &scratch, 0);
    app_minimenu_stamp_node_identities(app, &scratch);
    app_plugin_menu_build(app, &scratch, 0);
    default_idx = RS_Minimenu_DefaultOptionIndex(&scratch);
    app_world_click_report(app, x, y, &mctx, held_frames);
    if( default_idx >= 0 )
    {
        struct UIMinimenu saved = *app->world_views.frame->minimenu;
        *app->world_views.frame->minimenu = scratch;
        if( app_minimenu_use_option(
                app, default_idx, x, y) )
            ran_cs2 = 1;
        *app->world_views.frame->minimenu = saved;
    }
    else if( UITargetSelect_Armed(&app->target_select) )
    {
        /* A world click with a use/spell mode armed but no valid target:
         * "Walk here" is suppressed while armed (rs_minimenu_world.c), so
         * the scratch menu is Cancel-only and default_idx < 0 — nothing
         * ran. The reference still runs doAction on that Cancel row, whose
         * tail (Client.ts:9506) clears useMode/targetMode. Without this the
         * selection stays armed forever: Walk here never returns, so every
         * later world click is also inert and the world reads as
         * "unclickable". Drop the armed selection and its white outline. */
        app_selection_clear(app);
    }
    return ran_cs2;
}

/* Has the pickset the menu reads been hittested at exactly this pixel? */
static int
app_world_pick_answers(struct App const* app, int x, int y)
{
    struct World_PickSet const* set;

    assert(app);
    set = &app->world_views.frame->world_pickset;
    return set->mouse_valid && set->mouse_x == x && set->mouse_y == y;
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
static int
app_frame_withheld(
    struct App* app,
    enum SettleGateWithhold why)
{
    char line[192];

    assert(app);
    g_contract_tally.withheld[why]++;
    if( TaskRunner_ContractTrace() >= 2 )
        fprintf(stderr, "queue_contract: trace frame %s\n", SettleGate_WithholdName(why));
    if( why == SETTLE_GATE_WITHHOLD_REPLAY_SEEK )
        return 0;
    if( !SettleGate_WithholdPacketSide(why) )
    {
        snprintf(line, sizeof(line), "frame %s is not the packet side's", SettleGate_WithholdName(why));
        TaskRunner_ContractBreach(line);
        assert(SettleGate_WithholdPacketSide(why));
        return 0;
    }
    if( why == SETTLE_GATE_WITHHOLD_SCRIPTS_LATCHED || why == SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING )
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
    int result;

    FrameStats_FrameEnd();
    if( t0 && !report_armed )
    {
        report_armed = 1;
        atexit(FrameStats_Report);
    }
    RebuildFrameStats_ClearMarks(&app->rebuild_frames);
    FrameClockSerial_NoteRunOnce(&app->frame_clock.serial);
    app_rebuild_mark(app, "start");
    g_app_run_once_depth++;
    result = app_run_once_body(app, now_ms, input);
    app_world_job_contract_frame(app, result);
    app_rebuild_mark(app, "body_rest");
    /* The CS2 jit pack's write-behind (docs/CS2_JIT.md 4.1): an ordinary
     * background task when a store is due, so the floor below gives it its
     * first slice. Outside the body for the same reason as the floor. */
    app_cs2jit_frame(app);
    /* Outside the body, so that none of its early returns (a latched frame,
     * a boot) can starve the background queue: every platform loop gives it
     * this floor, whatever else it does with its slack (App_RunBackground). */
    app_run_background_floor(app);
    /* The frame a main-queue task asked for (RENDER) has run: what it
     * leaves is what the platform draws, and the task may be resumed. Held
     * or not (a boot that keeps its last frame, App_BootHoldsLastFrame):
     * the request is "a frame before I am resumed", not "a committed one",
     * and a boot behind a held frame would otherwise never be resumed. */
    TaskRunner_RenderShown(&app->packet_runner);
    g_app_run_once_depth--;
    app_rebuild_mark(app, "bg_floor");
    FrameStats_Span(FRAME_STATS_FRAME, t0);
    return result;
}

/*
 * THE QUEUES A FRAME RUNS (the frame contract is app.h's, beside the
 * runners). The main queue (app->packet_runner: the packets in order, the
 * boot, and every client script, hook, timer fire and transmit handler,
 * first in first out) HOLDS the frame: nothing is published until it is
 * drained and its script settle has reached its fixed point. The parallel
 * queue (app->frame_runner) does NOT: a task on it (a loader, a
 * continuation, app/app_continuation.h) is carried across frames and a
 * frame published over it is a correct frame. Every phase that must have
 * the main queue's work done drains it through one function (App_DrainMain:
 * the packet pump, each script settle, the boot), which steps the parallel
 * queue while the main queue's head is parked on it. The parallel queue is
 * also pumped near the top of every frame until every task is done or
 * parked (App_PumpAsync), after the logic ticks, and last before the gate.
 * The background queue gets
 * one pump after the body (app_run_background_floor). Every `return 0`
 * below names its reason (app_frame_withheld), and a reason that is not
 * the packet side's is a breach.
 */
static int
app_run_once_body(
    struct App* app,
    uint64_t now_ms,
    struct LibToriRS_Input* input)
{
    /* Set below: the login form drained this frame's keys, so the in-game
     * key passes must not also act on them. */
    int title_captures_keys = 0;
    struct UIInteractOut out;
    int ran_cs2 = 0;
    int plugin_pointer_consumed = 0;

    assert(app);
    assert(input);

    /* The FRAME group's one reset site: a frame runs from one App_RunOnce to
     * the next, rendering included, in the live loop and every headless lane.
     * Whatever the last frame took from ToriMem_Frame() must have been freed
     * or rewound by now, and the reset checks it (src/mem/torirs_mem.h). */
    ToriMem_FrameEnd();

#ifdef TORIRS_EMBED_SERVER
    /* Exactly one frame per transport poll while a party link is up. */
    ToriRSServer_EmbedPartyAuditFrame();
#endif
    now_ms = app_frame_clock(now_ms);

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
     * geometry from on_frame gets it on screen this frame rather than next. */
    app_plugin_geometry_settle(app);
    /*
     * All Settings rows, drained here and not inside the VM.
     *
     * The builtins that implement the Activities category read their own
     * varbits and need nothing from this; what needs it is the pair of BUTTON
     * rows, which have no varbit to read. See RS_CS2Host_TakeSettingsAction.
     */
    {
        int setting_id;
        int setting_value;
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
            if( clear_tiles >= 0 && setting_id == clear_tiles )
                RS_HighlightClear(
                    &app->host.highlight, RS_HIGHLIGHT_TILE, RS_HIGHLIGHT_GROUP_TILE_MARKERS);
            else if( clear_npcs >= 0 && setting_id == clear_npcs )
                RS_HighlightClear(
                    &app->host.highlight, RS_HIGHLIGHT_NPC, RS_HIGHLIGHT_GROUP_NPC_TAGS);
        }
    }

    app_cs2_flush_settings_mirrors(app);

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
    ToriRSChrome_Tick(&app->dev_overlay->ui, (int64_t)now_ms);
    app_debug_overlay_tick(app, input);
    /* Right after the developer overlay, because it shares that instance: the
     * tick above is what routed this frame's mouse into dev_overlay->ui, and the
     * picker's own drain has to run against the activation that produced. */
    app_settings_colour_tick(app);
    app_settings_number_tick(app);
    /* Plugin settings beside the other developer chrome, and before the loc
     * editor for the same reason it runs before the map editor: whoever is
     * open drains the shared activation latch, so order decides who sees a
     * click first. This one only takes activations it owns. */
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

    if( RS_ClientPhase_Booting(&app->phase) )
    {
        /* Loading screen frame; no logic/interaction until the tree exists. */
        FrameClockStep_Skip(&app->frame_clock.step, now_ms);
        /* Unless this bake has a frame worth keeping behind it: no commit, so
         * the host presents the one it already has, and the redraw request stays
         * raised for the frame that finds the tree finished. @see
         * App_BootHoldsLastFrame. */
        if( App_BootHoldsLastFrame(app) )
            return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_BOOT);
        RedrawRequest_Clear(&app->redraw_request);
        RenderSkip_NoteEmit(&app->render_skip, app->tree ? app->tree->dirty_gen : 0u);
        TaskRunner_CheckPublishedAtStandstill(&app->frame_runner, "the boot frame");
        return 1;
    }

    /* A browser/cache request can be the one legitimate pause in a CS2 visual
     * transaction.  Do not run input against the partially-mutated tree, and
     * do not rebuild the emit list from it. THE SCRIPT LATCH
     * (SettleGate_ScriptsLatched): a script settle is owed, the last drain
     * left the main queue with work, and its head is a SCRIPT that waits --
     * App_PumpAsync has just tried the settle (it runs whenever one is owed),
     * so this is a script that could not finish: it waits on a read, or on
     * parallel work that cannot move yet. A packet-side head parked -- with
     * or without scripts queued behind it -- is the packet latch's, which
     * lets the logic ticks run (app_logic_tick holds its own hooks back);
     * the frame's settle and the gate below withhold the frame. */
    if( App_ScriptsLatched(app) )
    {
        app_frame_latch_note(app, "scripts_latched");
        return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_SCRIPTS_LATCHED);
    }

    app_rebuild_mark(app, "pre");
    /* Async completions: world load finish, texture publish, deferred seq
     * binds, and any queued tree refresh (relayout + CS1 + redraw). */
    app_async_polls(app);
    app_rebuild_mark(app, "async_polls");

    /* Logic ticks at 20ms with bounded catch-up after a stall
     * (FrameClockStep_Pay starts the clock on the first frame). */
    uint64_t const t_logic = FrameStats_Now();
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LOGIC)
    {
        /*
         * One clock, and it pays out in whole ticks while keeping the change.
         *
         * The simulation runs at a fixed 50 Hz. The frame's elapsed time goes
         * into an accumulator; whole 20 ms cycles are drawn out of it and the
         * remainder is carried. That is what makes the rate exactly 50 Hz no
         * matter how fast frames arrive -- an uncapped frame rate cannot run
         * the world faster than real time, because time it did not spend stays
         * in the accumulator instead of being rounded into a tick.
         *
         * This replaces a round-to-nearest divide. That existed to stop a
         * 19.6ms frame beating 0,2,0,2 against a 20ms tick, and it did -- but
         * it bought that by counting a short frame as a whole cycle, which is
         * time the simulation was given and had not elapsed. The accumulator
         * fixes the beat properly: 19.6ms pays 1,1,1... once the remainder
         * carries, and never pays more than really elapsed.
         *
         * `frame_cycles` for the movers is taken from the SAME elapsed value
         * below. Two clocks with different rounding and different clamps is
         * how an npc's legs get ahead of where its body actually is.
         */
        /* One clamp, shared: a stall must cost the movers and the animations
         * the same amount of time, or they resume out of step. */
        /* A sped-up replay (App_SpeedScaleSet) pays its multiple of a stall
         * too: 4x on a 50 ms frame is ten cycles, not the five a real-time
         * stall is held to. */
        int const catchup = APP_MAX_CATCHUP_TICKS * ((App_SpeedScale() + 999) / 1000);
        int ticks = FrameClockStep_Pay(&app->frame_clock.step, now_ms, APP_LOGIC_TICK_MS, catchup);
        /*
         * A bounded headless run ticks ONCE per frame, on the frame and not on
         * the wall clock.
         *
         * TORIRS_MAX_FRAMES=N exists to produce a comparable artefact -- a
         * screenshot, an emit dump -- and wall-clock pacing makes that artefact
         * non-reproducible for anything that reads `clientclock`. Two runs of
         * `ge_pricechecker` at three frames landed on cycle 102 and cycle 104,
         * so its pulsing overlay dumped a different transparency each time and
         * no comparison against it could ever be exact. One tick per frame
         * makes "three frames" mean the same three cycles every run.
         *
         * The accumulator is emptied rather than carried: leaving a remainder
         * would let a later frame pay a second tick and put the run back on
         * the wall clock this exists to leave. The movers are handed exactly
         * that one tick for the same reason.
         */
        /*
         * TORIRS_LOGIC_CYCLES_PER_FRAME=k makes that k cycles in a row (see
         * app_logic_cycles_per_frame), plus any a fence held back last frame.
         * It is a headless knob: without TORIRS_MAX_FRAMES the accumulator
         * pays whatever the wall clock says, and k would mean nothing.
         *
         * A replay seek sets k at run time (App_SetLogicCyclesPerFrame) while
         * it holds the frame lock; it is 0, and this the env's k, otherwise.
         */
        int const cycles_per_frame = App_FrameLocked() && App_LogicCyclesPerFrameSet() > 0
                                         ? App_LogicCyclesPerFrameSet()
                                         : app_logic_cycles_per_frame();

        if( App_FrameLocked() )
        {
            /* Plus the cycles a k > 1 frame was charged and did not run (the
             * settle fence stopped it part way). Always 0 at k = 1, where the
             * fence can only stop after the frame's one cycle. */
            ticks = App_LogicClockHeld() ? FrameClockStep_PayHeld(&app->frame_clock.step)
                                         : FrameClockStep_PayLocked(
                                               &app->frame_clock.step, cycles_per_frame, APP_LOGIC_TICK_MS);
        }
        else if( cycles_per_frame != 1 )
        {
            fprintf(stderr, "app: TORIRS_LOGIC_CYCLES_PER_FRAME=%d needs TORIRS_MAX_FRAMES "
                            "(it is a headless knob)\n",
                    cycles_per_frame);
            abort();
        }
        int const ticks_paid = ticks;
#ifdef TORIRS_EMBED_SERVER
        /* A party client's frame pays exactly k cycles (a fence's carry is
         * last frame's, not this one's); the accumulator's 0..N is refused. */
        ToriRSServer_EmbedPartyAuditCycles(App_FrameLocked() ? cycles_per_frame : ticks);
#endif

        /*
         * The touch marker, advanced ONCE per rendered frame by the time that
         * really elapsed -- not by the 20 ms simulation cycle above.
         *
         * It used to ride app_logic_tick, and that is why it "often doesn't
         * render at all". That loop runs `ticks` times per frame, and `ticks`
         * is whatever the accumulator paid out: 0 on a frame shorter than a
         * cycle, and a whole handful on a slow one. So on a phone drawing ~9
         * frames a second the marker's entire 400 ms life was spent inside one
         * or two frames -- five cycles charged at once, the marker retired
         * before the frame after it was ever drawn. It was on screen for two
         * frames, both showing frame 0, which is a flicker and not an
         * animation.
         *
         * A marker exists to be looked at, so its clock is the clock of the
         * frames it is looked at in. Advancing by the frame's length (the same
         * clamped elapsed the movers are paid from, so a stall costs it the
         * same) plays the whole 400 ms across however many frames the device
         * manages, and guarantees at least one drawn frame per touch.
         */
        if( UIInk_IsActive(&app->ink) )
        {
            UIInk_Tick(&app->ink, (int)FrameClockStep_FrameMs(&app->frame_clock.step));
            RedrawRequest_Raise(&app->redraw_request);
        }

        /* The chosen minimenu row's afterimage: the same clock as the marker,
         * for the same reason -- it exists to be looked at. */
        for( int view = 0; view < app->world_views.split.view_count; view++ )
        {
            if( UIMinimenu_AfterimageActive(app->world_views.views[view].minimenu) )
            {
                UIMinimenu_AfterimageTick(
                    app->world_views.views[view].minimenu, (int)FrameClockStep_FrameMs(&app->frame_clock.step));
                RedrawRequest_Raise(&app->redraw_request);
            }
        }

        if( ticks > 0 )
        {
            TORIRS_PERF_COUNT(TORIRS_PERF_CTR_LOGIC_TICKS, ticks);
            for( int t = 0; t < ticks; t++ )
            {
                TORIRS_PERF_SCOPE_CS2()
                {
                    /* A logic tick is the packet pump's turn (app_tick.c): it
                     * never steps the background queue. */
                    char const* site = App_QueueSiteEnter("a logic tick");
                    if( app_logic_tick(app) )
                        RedrawRequest_Raise(&app->redraw_request);
                    App_QueueSiteLeave(site);
                }
                app_rebuild_mark(app, "tick");

                /* A catch-up pass can process several server ticks in one
                 * App_RunOnce.  Settle tick N's client scripts before tick
                 * N+1 is allowed to apply, or the fence would be semantically
                 * crossed even though the packet runner stopped at it. */
                if( app->packet_runner.frame_settle_pending )
                {
                    enum TaskRunnerStat stat;

                    TORIRS_PERF_SCOPE_CS2()
                    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_CS2_SETTLE)
                    {
                        stat = app_settle_cs2_frame(app);
                    }
                    app_rebuild_mark(app, "tick_cs2run");
                    if( stat != TASK_RUNNER_IDLE )
                    {
                        /* A waiting SCRIPT at the head stops the catch-up
                         * (the script latch). A packet-side head parked, or
                         * the paced catch-up's deadline, does not: the
                         * settle stays owed, the packet latch holds this
                         * tick's hooks back (app_logic_tick), and the next
                         * tick's pump and settle resume it. No later tick
                         * crosses the fence: its packets queue behind. */
                        if( App_ScriptsLatched(app) )
                        {
                            ticks = t + 1;
                            break;
                        }
                        continue;
                    }
                    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LAYOUT)
                    {
                        UITree_LayoutResolve(
                            app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
                    }
                    app_rebuild_mark(app, "tick_layout");
                }
            }
            /* The settle fence above can stop the catch-up part way through.
             * The accumulator has already been charged for every tick it paid
             * out, so hand back the ones that did not run -- otherwise a frame
             * that stopped at the fence silently swallows simulation time and
             * the world falls behind the clock it is supposed to keep. */
            if( ticks < ticks_paid )
            {
                if( App_FrameLocked() )
                    /* The accumulator is emptied every frame on this path:
                     * owe the cycles to the next frame instead. */
                    FrameClockStep_Owe(&app->frame_clock.step, ticks_paid - ticks);
                else
                    FrameClockStep_Refund(&app->frame_clock.step, ticks_paid - ticks, APP_LOGIC_TICK_MS);
            }
        }
        else
        {
            ticks = 0;
        }
        /* The cycles that ran, not the ones paid: the unlocked clock ticks the
         * world off this count (App_SpeedUnlock), so a cycle the fence owed
         * to the next frame is counted when it runs there. */
        App_LogicCyclesNote(ticks);

        /* The movers interpolate the same elapsed time the tick accumulator
         * was just given -- already clamped, and measured off the same clock.
         * They read the fraction where the logic reads whole cycles, which is
         * the only difference between the two that should exist. */
        /*
         * The parallel queue, drained after this frame's logic ticks (the
         * frame contract's pump guarantee). The pump at the top of the frame
         * (App_PumpAsync) ran before them; the steps of the parallel queue
         * inside them -- the main queue's drain while its head is joined on
         * it (App_DrainMain, from the packet pump and each tick's script
         * settle), which stops once the head moves, not at a standstill --
         * can leave a task
         * that could run (a loader whose desktop read Process answered, a
         * continuation a packet added with its asset resident), and it
         * waited for the next frame's pump while this frame was published
         * without it. Here, ahead of the world's cycle, it applies in the
         * order it would have at the next frame's top: before the world
         * frame drains what it removed. A script it queues is settled below
         * (frame_settle_pending), before anything is published.
         */
        if( ticks > 0 )
        {
            int steps = 0;
            int moved = 0;

            (void)app_pump_parallel(app, 0, &steps, &moved);
        }
        app_world_frame(
            app, ticks, (float)FrameClockStep_FrameMs(&app->frame_clock.step) / (float)APP_LOGIC_TICK_MS);
    }
    FrameStats_Span(FRAME_STATS_LOGIC, t_logic);
    app_rebuild_mark(app, "logic");

    /* A logout inside one of those ticks took the gameframe down with it: the
     * tree below is empty and the bake that replaces it has asked for the last
     * frame to stand. Leave before the interaction pass rebuilds an emit list
     * from nothing -- this is the frame that would otherwise draw the boot bar
     * the hold exists to avoid, the early-out above catching only the frames
     * after it. @see App_BootHoldsLastFrame. */
    if( App_BootHoldsLastFrame(app) )
    {
        /* The frame still TOOK this input: the click it carried is the one
         * that logged out. Leaving it unconsumed would hold it over (a press
         * still held survives a BOOTING frame by design) and replay it on the
         * login form that is about to appear. */
        ToriRS_InputClaimsTakeFrame(&app->input_claims);
        return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_LOGOUT_HOLD);
    }

    /* Resume a parked packet pipeline at frame rate, not tick rate. A packet
     * task that yielded for an asynchronous cache read (the norm on web past
     * READY) has its response delivered by the platform pump at the top of
     * the very next frame; leaving the resume to the next 20ms logic tick
     * held the visual latch a full tick per read, and a hitsplat whose
     * sprite+sound chain was several reads deep froze the world for that
     * many ticks — every server cycle, in combat. When nothing is parked
     * and no new packet is queued, this does not run. Newly received packets
     * must also enter this pipeline: a paused client has no next logic tick to
     * start it, so publish-only server responses otherwise wait forever. This
     * drains the existing serial protocol queue without advancing simulation. */
    struct SettleGateInput settle;

    app_settle_gate_input(app, &settle);
    if( SettleGate_PacketPumpWanted(&settle) )
    {
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_TICK_PACKETS)
        {
            char const* site = App_QueueSiteEnter("the packet pump");
            if( app_pump_net_packets(app) )
                RedrawRequest_Raise(&app->redraw_request);
            App_QueueSiteLeave(site);
        }
    }
    app_rebuild_mark(app, "pump");

    /* Timer hooks, packet-fence RUNCLIENTSCRIPTs, and other tick work enqueue
     * CS2 before interaction.  Settle them now so hit testing sees one coherent
     * tree rather than the intermediate state of a yielding script. */
    if( ran_cs2 || app->packet_runner.frame_settle_pending )
    {
        enum TaskRunnerStat stat;

        TORIRS_PERF_SCOPE_CS2()
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_CS2_SETTLE)
        {
            stat = app_settle_cs2_frame(app);
        }
        if( stat != TASK_RUNNER_IDLE && App_ScriptsLatched(app) )
        {
            app_frame_latch_note(app, "cs2_pending");
            return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
        }
        /* Not finished, and not the scripts' doing: a packet-side head is
         * parked ahead of them, or the paced catch-up stopped the drain. The
         * main queue's latch is set, so the gate below withholds the frame
         * and names it (packet_runner_had_work). */
        if( stat != TASK_RUNNER_IDLE )
            assert(TaskRunner_HadWork(&app->packet_runner));
        else
        {
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LAYOUT)
            {
                UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            }
            ran_cs2 = 0;
        }
    }

    /* A server-pushed script is held until its tick fence so it observes all
     * state packets from that tick.  Its accompanying IF_SETHIDE/IF_SETTEXT
     * packets may already have mutated the live tree; retain the prior frame
     * until the script has actually been dispatched and settled. */
    app_settle_gate_input(app, &settle);
    if( !SettleGate_FrameSettled(&settle) )
    {
        app_frame_latch_note(app, SettleGate_ReasonName(SettleGate_FrameUnsettledReason(&settle)));
        return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_GATE);
    }
    /* Reconcile the gameframe only after the pre-interaction CS2 transaction
     * is complete. Applying it at the head of App_RunOnce made every later
     * CC_DELETEALL/CC_CREATE hand interaction a tree one generation newer
     * than the semantic bindings it was using. */
    { uint64_t const pa_w0 = PerfAudit_Now(); App_PluginLayoutTick(app);
      PA_ADD(layout_tick_ns, PerfAudit_Now() - pa_w0); }
    /* A popup retained from the previous frame must not keep native rows live
     * after that reconciliation suppressed or rebuilt their component. */
    app_minimenu_close_if_stale(app);
    if( app->world_views.split.attached )
    {
        app->world_views.frame = &app->world_views.views[APP_VIEW_PLAYER_CLIENT];
        app_minimenu_close_if_stale(app);
        app->world_views.frame = &app->world_views.views[APP_VIEW_RUNNER];
    }
    app_frame_latch_note(app, NULL);

    ToriRS_InputClaimsTakeFrame(&app->input_claims);
    /* The runner camera split: a frame whose game input is the watcher's
     * (Interact on, or the plugin chrome) is handled through the
     * PlayerClient view -- its pickset, its menu -- until the camera keys. */
    if( app->world_views.split.physical_frame )
        App_ViewSplitBindPlayerClient(app, 1);

    /* Per-frame interaction: returns intents; the app applies event context
     * and dispatches each hook through the game layer. */
    app_chat_lock_keys(app, input);
    /* Publish this frame's key state before any hook runs, so KEYHELD and
     * KEYPRESSED answer about the frame the script is reacting to. */
    RS_CS2_SyncKeyState(&app->host, input);
    RS_CS2_SyncMouseState(&app->host, input);

    /* Reference keyHeld[5]: read inside tryMove, so it applies to ground,
     * minimap AND interaction clicks. Latched here because the minimenu action
     * path that runs the last two has no input handle. */
    ToriRS_FrameModifiersLatchCtrl(
        &app->frame_modifiers, LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL));

    /* The cycle the widget timers just ran on. onMouseRepeat has to be paired
     * with them: the cache's mouseover container is torn down and rebuilt by a
     * per-cycle timer, and the repeat is what puts the tooltip back. */
    app->interact.client_cycle = FrameClockSerial_LogicCycle(&app->frame_clock.serial);

    app_rebuild_mark(app, "cs2_settle_plugins");
    uint64_t const t_interact = FrameStats_Now();
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_INTERACT)
    {
        UITree_InteractFrameWithPointerOwner(
            &app->interact,
            app->tree,
            &app->ui_host,
            input,
            now_ms,
            0,
            ToriRS_InputClaimsChromePointer(&app->input_claims),
            &out);
    }
    FrameStats_Span(FRAME_STATS_INTERACT, t_interact);
    app_rebuild_mark(app, "interact");
    plugin_pointer_consumed = out.minimenu_consumed_pointer;

    /* World hover: gate on the mouse being over the world element. The pick
     * itself runs inside App_Render (hittest right after each visible model
     * projects), so here we only latch the mouse point the next render picks
     * at; hover tile and pickset are the last rendered frame's (world frames
     * always raise the redraw request, so at most one frame stale). */
    app_update_world_viewport(app);
    /* A viewport that only appeared now (mounted interface, unhidden layer)
     * pulls the map in on first sight — the map is loaded iff the tree has a
     * world element, never eagerly. Networked boots wait for the server's
     * REBUILD_NORMAL instead (a default region load would race/clobber it). */
    if( app->world_views.emit_valid && !WorldLoadState_Attempted(&app->world_load) && !App_NetEnabled(app) )
        app_world_load_begin(app, NULL, 0);
    /*
     * `mouse_pointer_absent` is the touch host saying the finger that WAS the
     * pointer has lifted (LibToriRS_Input_PushMouseLeave). The position it left
     * behind is still needed -- the popup it opened is anchored there -- but
     * nothing is hovering it any more, so the hover markers and the pick that
     * feeds them go quiet. Without this the tile indicator keeps outlining the
     * tile of the last tap for as long as the client runs, and the world pick
     * keeps re-answering it every frame.
     */
    if( app->world_views.split.attached )
    {
        /* Each view latches ITS pointer: the runner's from its own events,
         * the watcher's from the physical ones; hover text follows whichever
         * moved last. */
        app_view_split_latch_pointers(app);
    }
    else
    {
        /* A held world tap keeps the finger "present" where it landed until a
         * frame has picked there: the lift's leave would otherwise reset the
         * set the tap is waiting on (App.world_tap). */
        int pointer_x;
        int pointer_y;
        int const tap_held = ToriRS_WorldTapPointer(
            &app->world_tap, input->curr.mouse_x, input->curr.mouse_y, &pointer_x, &pointer_y);

        app->world_views.frame->pointer_absent = input->mouse_pointer_absent && !tap_held;
        app->world_views.frame->world_mouse_in_viewport =
            !app->world_views.frame->pointer_absent && app_world_mouse_gate(app, pointer_x, pointer_y);
        app->world_views.frame->world_mouse_x = pointer_x;
        app->world_views.frame->world_mouse_y = pointer_y;
        if( !app->world_views.frame->world_mouse_in_viewport )
        {
            app->world_views.frame->world_hover_tile_x = -1;
            app->world_views.frame->world_hover_tile_z = -1;
            app->world_views.frame->world_hover_view = 0;
            World_PickSetReset(&app->world_views.frame->world_pickset);
        }

        /* Mouseover text before any click handling: the reference recomputes it
         * every cycle from the same menu the click paths build. */
        app_hover_text_update(app, input->curr.mouse_x, input->curr.mouse_y);
    }

    /*
     * A chat filter button, if nothing above took the click.
     *
     * Dispatched HERE and not in the interact walk that found it, because a
     * plugin layout may own that rectangle: the modern frames make these
     * buttons open and close the chatbox and leave the filter to the right
     * click, and a walk that cycled on the way past would have changed the
     * setting before the layout ever saw the press.
     */
    if( out.chat_button_filter >= 0 )
    {
        struct UITreeHostRequest cycle_req = {
            .kind = UITREE_HOST_CYCLE_CHAT_FILTER_MODE,
            .u.chat_filter.filter = out.chat_button_filter,
        };
        UITree_Host(&app->ui_host, &cycle_req);
    }

    /* Minimenu gesture results (see interact_minimenu): option selected on
     * mousedown -> dispatch; right press with no menu open -> build + show. */
    if( out.minimenu_select >= 0 )
    {
        /* Before the dispatch hides the popup: the afterimage is cut from the
         * popup's geometry. Only where the pointer is a finger -- a mouse has
         * the hover it watched turn yellow, and the reference shows nothing. */
        if( DeviceCaps_TouchUi(&app->device_caps) )
            UIMinimenu_AfterimageShow(app->world_views.frame->minimenu, out.minimenu_select);
        if( app_minimenu_use_option(
                app, out.minimenu_select, input->curr.mouse_x, input->curr.mouse_y) )
            ran_cs2 = 1;
    }
    if( out.right_click )
    {
        /* The menu ctx reads app->world_views.frame->world_pickset — the set the last rendered
         * frame hittested at the hover point (v1-style pickset-during-draw). */
        int click_in_world = app_world_mouse_gate(app, out.right_click_x, out.right_click_y);
        if( !click_in_world || !app_world_drawable(app) )
            World_PickSetReset(&app->world_views.frame->world_pickset);
        app_minimenu_open(app, out.right_click_x, out.right_click_y, click_in_world);
    }

    /* Left click executes the DEFAULT menu entry (reference
     * chooseDefaultMenuEntry): build the same menu the right click would show
     * and run its top normal-priority row, suppressing the legacy click
     * intent. Components with no menu rows keep the legacy hook path — for
     * them the scratch menu is Cancel-only and default_idx is -1. */
    /* Minimap click-to-walk (chrome gesture from interact_click). */
    if( out.minimap_click && !out.minimenu_closed && out.minimenu_select < 0 )
    {
        app_minimap_click(
            app,
            out.minimap_click_x,
            out.minimap_click_y,
            LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL));
        /* The minimap is a builtin widget with no component id, so this click
         * reaches neither the component default-row path nor the world/empty
         * space paths below — it is the one left click that bypasses every
         * doAction tail. Clicking it with a "Use"/spell armed is still clicking
         * off the selection, so disarm here. Done unconditionally, not only when
         * the walk was consumed: a click on the minimap frame or compass is just
         * as much a click away from the target. */
        app_selection_clear(app);
    }

    /* A left press over a filled inventory slot is owned by the slot machine
     * (app_inv_drag_tick): the reference freezes mouseLoop while objDragArea
     * is armed, so the release must not ALSO fire the generic default-entry
     * path here — the machine runs the default row itself on a short click. */
    struct UITreeObjCell pressed_cell;
    int const pressed_filled_obj =
        out.clicked_com_id >= 0 &&
        app_obj_cell_at(app, out.clicked_x, out.clicked_y, &pressed_cell);

    /*
     * An IF3 text-entry field takes the caret, and any other click gives it up.
     *
     * Ahead of the minimenu because a click on the field IS the whole action:
     * the box carries no op and no hook (`~torirs_cc_search_box` sets nothing
     * but a font, a colour and its input limits), so letting the click continue
     * would build a Cancel-only menu over it and, on a miss, walk the player.
     *
     * The blur half is not an afterthought: it fires the field's
     * `on_input_focus_changed` hook. (The hiscores panel used to search from
     * it, because that slot held the SUBMIT handler -- the two were swapped.
     * The client searches on Enter; a blur runs only its guard script.) Both
     * halves go through the host, which owns the hook dispatch -- see
     * RS_CS2_InputSetFocus.
     */
    int input_took_click = 0;
    if( (out.clicked_com_id >= 0 || out.clicked_node >= 0 || out.left_click_miss) &&
        !out.minimenu_closed && out.minimenu_select < 0 )
    {
        int const field =
            out.clicked_com_id >= 0
                ? UITree_InputHitTest(app->tree, &app->ui_host, out.clicked_x, out.clicked_y)
                : -1;
        int const had_focus = RS_CS2_InputFocusId(&app->host) >= 0;
        if( field >= 0 )
        {
            RS_CS2_InputSetFocus(&app->host, field);
            input_took_click = 1;
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        else if( had_focus )
        {
            RS_CS2_InputSetFocus(&app->host, -1);
            RedrawRequest_Raise(&app->redraw_request);
        }
        if( field >= 0 || had_focus )
            RS_CS2_PumpTransmits(&app->host);
    }

    /* Keyed on the clicked NODE, not only its component id: a plugin-owned
     * control has no component id, and keying on the id alone dropped its click
     * on the floor -- neither a UI click here nor a world click below, because
     * the interactive hit had already closed the world gate. */
    if( !input_took_click && app->inv_drag.component_id < 0 &&
        !pressed_filled_obj && (out.clicked_com_id >= 0 || out.clicked_node >= 0) &&
        !out.minimenu_closed && out.minimenu_select < 0 )
    {
        struct RS_MinimenuBuildCtx mctx = {
            .tree = app->tree,
            .ui_host = &app->ui_host,
            .provider = app->provider,
            .assets = app->assets,
            .invs = &app->invs,
            .chat = &app->chat_source,
            .events_for_component = app_minimenu_events_for_component,
            .events_user = app,
            .player_ops = (char const(*)[40])app->player_ops.text,
            .player_ops_primary = app->player_ops.primary,
            .player_attack_option = app->player_ops.player_attack_option,
            .npc_attack_option = app->player_ops.npc_attack_option,
            .attack_option_model = app->features.attack_option_model,
            .world = app->world,
            .world_pickset = NULL, /* UI hit: mouse was over a component */
            .click_in_world = false,
            /* Honour an armed "Use"/spell selection so the left-click default
             * row matches the right-click menu (reference doAction runs the
             * same chooseDefaultMenuEntry over the useMode/targetMode menu). */
            .selection = app_minimenu_selection(app),
            .plugin_io_down = app_plugin_io_down(app) != 0,
            .wevs = &app->wevs,
            .view_world_fn = app_minimenu_view_world,
            .view_world_user = app,
        };
        struct UIMinimenu scratch;
        int default_idx;

        UIMinimenu_Reset(&scratch);
        scratch.font_id = app->world_views.frame->minimenu->font_id;
        app_sailing_menu_context(app, &mctx, out.clicked_x, out.clicked_y);
        /* The side-apps' menu flags (the loc editor's locedit_active, the map
         * editor's mapedit_select_active). */
        SideApps_MenuFlags(app->side_apps, &mctx);
        RS_Minimenu_Build(&mctx, out.clicked_x, out.clicked_y, &scratch);
        app_minimenu_apply_modes(app, &scratch, 0);
        app_minimenu_stamp_node_identities(app, &scratch);
        app_plugin_menu_build(app, &scratch, 0);
        default_idx = RS_Minimenu_DefaultOptionIndex(&scratch);
        /*
         * TORIRS_CLICK_DEBUG=1: what the left click resolved to.
         *
         * A left click runs the *default row of the menu the right click would
         * have shown*, and every step of that is invisible: which rows were
         * built, which one is the default, and which component and op the row
         * points at. When a widget "does nothing", the question is always which
         * of those four went wrong, and the right-click menu looking correct
         * rules out only the first.
         */
        if( getenv("TORIRS_CLICK_DEBUG") )
        {
            TORIRS_LOG(
                "clickdbg: com=0x%x rows=%d default=%d\n",
                out.clicked_com_id,
                scratch.option_count,
                default_idx);
            for( int i = 0; i < scratch.option_count; i++ )
                TORIRS_LOG(
                    "  row[%d] '%s' action=%d idx=%d pick=%d id=0x%x\n",
                    i,
                    scratch.options[i].text,
                    scratch.options[i].action,
                    scratch.options[i].action_index,
                    (int)scratch.options[i].pick.kind,
                    scratch.options[i].pick.id);
        }
        if( default_idx >= 0 )
        {
            /* Steal the row set: use_option consumes interact.minimenu. */
            struct UIMinimenu saved = *app->world_views.frame->minimenu;
            *app->world_views.frame->minimenu = scratch;
            if( app_minimenu_use_option(app, default_idx, out.clicked_x, out.clicked_y) )
                ran_cs2 = 1;
            *app->world_views.frame->minimenu = saved;

            /* Drop the legacy click intent so the hook does not run twice;
             * hover/wheel/hold intents pass through untouched. Clicks carry
             * event_mouse too (slider tracks need it), so intent kind rather
             * than event context distinguishes them. */
            {
                int kept = 0;
                for( int i = 0; i < out.intent_count; i++ )
                {
                    struct UIIntent const* intent = &out.intents[i];
                    if( intent->is_click &&
                        (intent->component_id == out.clicked_com_id || intent->component_id < 0) )
                        continue;
                    out.intents[kept++] = out.intents[i];
                }
                out.intent_count = kept;
            }
        }
        else if( UITargetSelect_Armed(&app->target_select) )
        {
            /* The click landed on a component that offers no menu row (an empty
             * inventory slot, sidebar chrome — the general hit test resolves
             * these to the pass-through RS_INV/panel, so clicked_com_id is set
             * but the scratch menu is Cancel-only, default_idx < 0). The
             * reference still runs doAction on that Cancel row and its tail
             * (Client.ts:9506) clears useMode/targetMode; torirs's
             * DefaultOptionIndex returns -1 for a Cancel-only menu, so nothing
             * ran. Drop the armed selection here — clicking off any surface that
             * can't be a "use" target cancels and clears the white outline. */
            app_selection_clear(app);
        }
    }

    /* Left click over bare world (no UI component hit): run the default menu
     * entry from world rows only — Walk here / nearest entity op (reference
     * chooseDefaultMenuEntry over the last rendered frame's pickset). */
    if( torirs_env_net_debug() && (out.left_click_miss || out.clicked_com_id >= 0) )
        TORIRS_LOG(
            "click: miss=%d (%d,%d) com=0x%x gate=%d drawable=%d picks=%d\n",
            out.left_click_miss,
            out.left_click_miss_x,
            out.left_click_miss_y,
            out.clicked_com_id,
            out.left_click_miss
                ? app_world_mouse_gate(app, out.left_click_miss_x, out.left_click_miss_y)
                : -1,
            app_world_drawable(app),
            app->world_views.frame->world_pickset.count);
    {
        int const world_click =
            app->inv_drag.component_id < 0 && out.left_click_miss && !out.minimenu_closed &&
            out.minimenu_select < 0 &&
            app_world_mouse_gate(app, out.left_click_miss_x, out.left_click_miss_y) &&
            app_world_drawable(app);

        if( world_click )
        {
            /* A new click replaces a held one: the finger has moved on. A
             * finger's tap the pick has not reached yet waits for it
             * (App.world_tap). A mouse never does: it hovered its
             * click's pixel for frames, and the reference clicks on the last
             * frame's set whatever it holds. */
            if( ToriRS_WorldTapClick(
                    &app->world_tap,
                    out.left_click_miss_x,
                    out.left_click_miss_y,
                    input->last_touch,
                    app_world_pick_answers(app, out.left_click_miss_x, out.left_click_miss_y)) )
                RedrawRequest_Raise(&app->redraw_request);
            else if( app_world_left_click(app, out.left_click_miss_x, out.left_click_miss_y, 0) )
                ran_cs2 = 1;
        }
        else if( ToriRS_WorldTapHeld(&app->world_tap) )
        {
            int const tap_x = ToriRS_WorldTapX(&app->world_tap);
            int const tap_y = ToriRS_WorldTapY(&app->world_tap);

            if( ToriRS_WorldTapStep(&app->world_tap, app_world_pick_answers(app, tap_x, tap_y)) )
            {
                /* Still a click the world takes: a menu or a drag that began
                 * since, or the viewport gone, drops it as it would a fresh
                 * one. */
                if( app->inv_drag.component_id < 0 && !out.minimenu_closed &&
                    out.minimenu_select < 0 && app_world_mouse_gate(app, tap_x, tap_y) &&
                    app_world_drawable(app) &&
                    app_world_left_click(app, tap_x, tap_y, ToriRS_WorldTapFrames(&app->world_tap)) )
                    ran_cs2 = 1;
            }
            else
                RedrawRequest_Raise(&app->redraw_request);
        }
    }

    /* Left click on empty, non-world space — an inventory gap, the sidebar
     * chrome, the chat area — hits no component (RS_INV is pass-through, §21.4)
     * and no world default row runs, so none of the doAction paths above fire.
     * The reference still runs doAction there on a Cancel-only menu, whose tail
     * (Client.ts:9506) clears useMode/targetMode. Mirror just that: a plain left
     * click off anything that can be a "use" target drops the armed selection
     * and its white outline. (A world miss with a default row is consumed above
     * and already cleared; a filled slot is owned by the drag machine.) */
    if( app->inv_drag.component_id < 0 && out.left_click_miss && !out.minimenu_closed &&
        out.minimenu_select < 0 && UITargetSelect_Armed(&app->target_select) &&
        !(app_world_mouse_gate(app, out.left_click_miss_x, out.left_click_miss_y) &&
          app_world_drawable(app)) )
    {
        app_selection_clear(app);
    }

    UIInteraction_Publish(&app->interact, &out);
    if( out.need_redraw )
        RedrawRequest_Raise(&app->redraw_request);

    /* Inventory slot machine owns the press (reference freezes mouseLoop while
     * objDragArea != 0). InteractFrame still emits a deferred-click on_op
     * intent for IF3 cells that carry cc_setonop(cc_settrans_temporarily) —
     * which would dim the icon even when the short-click default is "Use"
     * (OPHELDT_START). Client-TS never sets selectedArea for Use. Drop those
     * click intents here; the machine runs the default row itself, and
     * OPHELD1-5 / INV_BUTTON / IF_BUTTON re-fire on_op from inv_action with the
     * op the action actually chose.
     *
     * `pressed_filled_obj` is the same statement for a press and its release in
     * ONE frame -- a finger's tap. The machine has not ticked yet when this
     * runs (app_inv_drag_tick is later in this function), so its own field is
     * still -1 and the intent survived. It then ran the cell's on_op with op
     * index 1, which on an inventory slot is the SHIFT-CLICK handler, and that
     * drops: a tap on a rune platebody sent the wear, was refused by the
     * server, and dropped the platebody in the same tick. */
    if( app->inv_drag.component_id >= 0 || pressed_filled_obj )
    {
        int kept = 0;
        for( int i = 0; i < out.intent_count; i++ )
        {
            struct UIIntent const* intent = &out.intents[i];
            if( intent->is_click )
                continue;
            out.intents[kept++] = out.intents[i];
        }
        out.intent_count = kept;
    }

    /* InteractFrame collected these against one tree snapshot, but menu/default
     * actions above may already have run CS2 and hidden or deleted a later
     * target.  Compact before touching any retained hook pointer. */
    {
        int kept = 0;
        for( int i = 0; i < out.intent_count; i++ )
        {
            if( !app_intent_targets_live(app, &out.intents[i]) )
                continue;
            out.intents[kept++] = out.intents[i];
        }
        out.intent_count = kept;
    }

    /* Snapshot hooks by value before dispatching anything: intent->hook points
     * into tree->components[], and an earlier intent's script can CC_CREATE
     * (realloc) or CC_DELETEALL (reclaim/reuse the slot), dangling the pointer. */
    {
        struct UITreeRuntimeScriptHook hook_copies[UI_INTENT_MAX];
        /* Drag hooks must not sit behind a yielding head on the main FIFO —
         * drag_visual updates the thumb middle every frame while on_drag (caps +
         * if_setscrollpos) would starve. Side-queue + drain matches the
         * reference's synchronous ScriptEvent invoke during drag: the hook's
         * task is built (RS_CS2_HookTask) and run here to its end, never
         * posted on the main queue. */
        struct ToriRS_TaskQueue* drag_queue = NULL;
        struct TaskRunner drag_runner;
        /* A widget dropped on a component the server armed as a drag target
         * (IF_SETEVENTS bit 20) is reported with the dual-endpoint packet,
         * after the source's onDragComplete has run -- the same order the
         * inventory drag keeps (app_minimenu.c, rev-230 "onDragComplete
         * first"). Collected here, sent once the side queue has drained. */
        /* Resolved before the hook runs: onDragComplete commonly redraws the
         * list it was dragged from (the Portal Nexus rows), freeing the
         * dragged child, so its (component, row) must be read first. */
        struct
        {
            int src_com, src_sub, src_obj, dst_com, dst_sub, dst_obj;
        } drops[UI_INTENT_MAX];
        int drop_count = 0;

        for( int i = 0; i < out.intent_count; i++ )
            if( out.intents[i].hook )
                hook_copies[i] = *out.intents[i].hook;

        for( int i = 0; i < out.intent_count; i++ )
        {
            struct UIIntent const* intent = &out.intents[i];
            int const drag = intent->has_drag_target;
            /* An earlier intent in this same batch can hide/delete this one.
             * Re-resolve at the last possible point before dispatch. */
            if( !app_intent_targets_live(app, intent) )
                continue;
            /* Set the op index explicitly per intent rather than relying on the
             * host default, so one intent's op cannot leak into the next.
             * Unset (0) means the primary left-click op, which is what every
             * mouse-driven dispatch reports; op-key matches carry their own. */
            RS_CS2_SetEventOp(&app->host, intent->op_index > 0 ? intent->op_index : 1, 0);
            if( intent->has_event_mouse )
                RS_CS2_SetEventMouse(&app->host, intent->event_mouse_x, intent->event_mouse_y);
            if( intent->has_drag_target )
            {
                RS_CS2_SetEventDragTarget(&app->host, app->tree, intent->drag_target_id);
                if( !drag_queue )
                {
                    drag_queue = ToriRS_TaskQueue_New();
                    /* Every other field zero, as the two other drag runners'
                     * designated initializers make them: left as the stack
                     * had it, the telemetry's row count walked the row
                     * table off the top of the main thread's stack in the
                     * first drain (SIGBUS in TaskRunner_Step's strcmp,
                     * conformance ui.drag on the jigsaw, 2026-11-22). */
                    drag_runner = (struct TaskRunner){
                        .queue = drag_queue,
                        .io = app->frame_runner.io,
                        .px = app->frame_runner.px,
                    };
                }
            }
            if( intent->is_drag_complete && intent->drag_target_id >= 0 &&
                intent->drag_target_id != intent->component_id &&
                (App_IfEventsGetEffective(app, intent->drag_target_id) & UITREE_FLAG_DRAG_ON) != 0 )
            {
                int32_t src_idx = UITree_FindByComponentId(app->tree, intent->component_id);
                int32_t dst_idx = UITree_FindByComponentId(app->tree, intent->drag_target_id);

                drops[drop_count].src_obj =
                    src_idx >= 0 ? app->tree->components[src_idx].item_id : UITREE_NO_OBJ;
                drops[drop_count].dst_obj =
                    dst_idx >= 0 ? app->tree->components[dst_idx].item_id : UITREE_NO_OBJ;
                UIIfEventTable_ButtonTarget(app->tree, intent->component_id,
                    &drops[drop_count].src_com, &drops[drop_count].src_sub);
                UIIfEventTable_ButtonTarget(app->tree, intent->drag_target_id,
                    &drops[drop_count].dst_com, &drops[drop_count].dst_sub);
                drop_count++;
            }
            if( drag )
            {
                struct UITreeRuntimeScriptHook const* drag_hook = intent->hook ? &hook_copies[i] : NULL;
                if( RS_CS2_HookIsSet(intent->component_id, drag_hook) )
                    ToriRS_TaskQueue_Add(
                        drag_queue, RS_CS2_HookTask(&app->host, intent->component_id, drag_hook));
            }
            else
                RS_CS2_DispatchHook(&app->host, intent->component_id, intent->hook ? &hook_copies[i] : NULL);
            ran_cs2 = 1;
        }

        if( drag_queue )
        {
            TaskRunner_Drain(&drag_runner);
            ToriRS_TaskQueue_Free(drag_queue);
        }
        for( int i = 0; i < drop_count && app->net; i++ )
        {
            APP_NET_SEND(
                app,
                net_out_inv_buttond(
                    app->net->rev,
                    app->net->random_out,
                    _nsbuf,
                    sizeof(_nsbuf),
                    drops[i].src_com,
                    drops[i].src_obj,
                    drops[i].src_sub,
                    drops[i].dst_com,
                    drops[i].dst_obj,
                    drops[i].dst_sub,
                    0));
        }
    }

    /* Chat input focus, before the keys are handed out: which onKey hooks may
     * see this frame's keys is a focus question, and the frame's own clicks and
     * Enter are part of the answer. */
    int chat_submit_pending = 0;
    int const chat_keys_suppressed =
        app_chat_focus_tick(app, input, plugin_pointer_consumed, &chat_submit_pending);

    /*
     * Plugins see the keyboard before the interface scripts do.
     *
     * Reported as transitions of the key_down/key_up arrays rather than from
     * the key-event stream, because those arrays are indexed by
     * LibToriRS_KeyCode -- the same space api->key_held answers in. The event
     * stream carries OSRS key codes instead, and handing a plugin two
     * different numbering schemes for "which key" is how a handler ends up
     * gating on the wrong one.
     *
     * CONSUME suppresses this frame's onKey broadcast, which is the whole of
     * what a key means to the interface layer. It deliberately does not reach
     * the chat focus decision above: that has already run, and a plugin
     * silently eating a keystroke the chat box was waiting for is a worse
     * failure than not being able to intercept it.
     */
    /*
     * A chrome field under the caret takes the keyboard from the game.
     *
     * The plugin window's text fields are the MODEL's -- the host routes keys
     * into them (app_chrome_route_keys) long before this point -- and nothing
     * downstream knew it. So typing a colour into a plugin's field also ran
     * every armed onKey script and typed the same characters into the chat
     * line, and an Enter meant to commit the field sent whatever was in the
     * chat box. Folded in beside the plugin-consume flag because it means the
     * same thing to everything below: these keys are already spoken for.
     */
    int const chrome_ate_keys = app_chrome_holds_keyboard(app);

    int plugin_ate_keys = 0;
    if( app->plugins )
    {
        for( int k = 0; k < TORIRSK_COUNT; k++ )
        {
            if( LibToriRS_Input_IsKeyDown(input, (enum LibToriRS_KeyCode)k) )
                plugin_ate_keys |= PluginHost_Key(app->plugins, k, 0, true);
            if( LibToriRS_Input_IsKeyUp(input, (enum LibToriRS_KeyCode)k) )
                plugin_ate_keys |= PluginHost_Key(app->plugins, k, 0, false);
        }
    }

    /*
     * A focused IF3 text-entry field eats the keyboard.
     *
     * Before the broadcast and instead of it, which is the point: the cache's
     * onKey handlers are the chatbox's typed line and the gameframe's F-key tab
     * switches, and a panel search box that let them run would type a player's
     * name into the chat box and change sidebar tabs on every `f`. The
     * cache-authored search boxes take the keyboard by calling
     * `~chatdefault_stopinput`; a type-12 field has no such call because in the
     * reference the caret itself is the claim. This is that claim.
     *
     * Every key is consumed while a focused field is available, including ones the field
     * does nothing with -- see RS_CS2_InputKey.
     */
    int input_ate_keys = 0;
    if( !plugin_ate_keys && !chrome_ate_keys && RS_CS2_InputFocusId(&app->host) >= 0 )
    {
        for( int e = 0; e < out.key_event_count; e++ )
        {
            input_ate_keys |= RS_CS2_InputKey(
                &app->host,
                &app->ui_host,
                out.key_events[e].key_typed,
                out.key_events[e].key_pressed);
        }
        if( input_ate_keys )
        {
            RS_CS2_PumpTransmits(&app->host);
            ran_cs2 = 1;
            RedrawRequest_Raise(&app->redraw_request);
        }
    }

    /* Keyboard broadcast: every event this frame times every visible onKey
     * handler, with nothing filtered out on the way -- which is the reference
     * client's dispatch exactly. Every registered hook gets every key and each
     * script decides for itself: the chatbox's takes the printable ones into
     * the typed line, the gameframe's takes the F-keys and switches tabs, and
     * a panel with a search box takes the keyboard by disarming the chatbox's
     * hook rather than by anything the client does. There is no client-side
     * chat focus at a cache revision to route them by, except the web's
     * closed chat line, which app_chat_lock_keys has already folded into the
     * queue. Unlike the intent loop above
     * this re-resolves each component id immediately before dispatching it
     * rather than snapshotting hooks up front -- a broadcast runs many scripts
     * in one frame, and an earlier one can CC_CREATE (realloc components[]) or
     * CC_DELETEALL (reclaim the slot), so a target collected during the scan may
     * be gone by its turn. Same reasoning as the on_timer loop. */
    for( int e = 0;
         e < out.key_event_count && !plugin_ate_keys && !chrome_ate_keys && !input_ate_keys;
         e++ )
    {
        for( int t = 0; t < out.key_target_count; t++ )
        {
            struct UIKeyTarget const* target = &out.key_targets[t];
            int32_t idx;
            if( !(target->hooks & UI_KEY_HOOK_TYPED) )
                continue;
            idx = target->node_index;
            if( idx < 0 || (uint32_t)idx >= app->tree->component_count ||
                app->tree->components[idx].freed ||
                app->tree->components[idx].incarnation != target->node_incarnation ||
                app->tree->components[idx].component_id != target->component_id ||
                UITree_NodeOrAncestorDisplayHidden(app->tree, idx) )
                continue;
            /* Re-check the hook too: the id may have been reclaimed and handed
             * to a different node since collection. */
            if( UITree_Hooks(&app->tree->components[idx])->on_key.script_id <= 0 )
                continue;
            RS_CS2_SetEventMouse(
                &app->host, out.key_mouse_x - target->abs_x, out.key_mouse_y - target->abs_y);
            RS_CS2_SetEventKey(
                &app->host, out.key_events[e].key_typed, out.key_events[e].key_pressed);
            if( torirs_env_key_debug() )
                TORIRS_LOG(
                    "key_dispatch: com=0x%08x script=%d typed=%d pressed=%d\n",
                    target->component_id,
                    UITree_Hooks(&app->tree->components[idx])->on_key.script_id,
                    out.key_events[e].key_typed,
                    out.key_events[e].key_pressed);
            RS_CS2_DispatchHook(
                &app->host,
                target->component_id,
                &UITree_Hooks(&app->tree->components[idx])->on_key);
            ran_cs2 = 1;
        }
    }

    /* Key-down and key-up broadcasts, the same shape as the onKey loop above
     * (re-resolve the id, re-check the hook) over the frame's pressed and
     * released key codes. These are what the inventory registers to rebuild
     * itself while shift is held: script6007 arms both, script6008 filters to
     * key 81 (shift) and re-runs the slot builder with shift down or up, and
     * script6012 then promotes the shift-click op to op 1. Only the code is
     * reported — the reference passes no character here, so `event_key` is set
     * and the char left at 0. */
    for( int pass = 0; pass < 2; pass++ )
    {
        int const down = pass == 0;
        int const code_count = down ? out.key_down_count : out.key_up_count;
        int const* codes = down ? out.key_down_codes : out.key_up_codes;
        int const want = down ? UI_KEY_HOOK_DOWN : UI_KEY_HOOK_UP;

        for( int e = 0; e < code_count; e++ )
        {
            for( int t = 0; t < out.key_target_count; t++ )
            {
                struct UIKeyTarget const* target = &out.key_targets[t];
                struct UITreeRuntimeScriptHook const* hook;
                int32_t idx;
                if( !(target->hooks & want) )
                    continue;
                idx = target->node_index;
                if( idx < 0 || (uint32_t)idx >= app->tree->component_count ||
                    app->tree->components[idx].freed ||
                    app->tree->components[idx].incarnation != target->node_incarnation ||
                    app->tree->components[idx].component_id != target->component_id ||
                    UITree_NodeOrAncestorDisplayHidden(app->tree, idx) )
                    continue;
                hook = down ? &UITree_Hooks(&app->tree->components[idx])->on_key_down
                            : &UITree_Hooks(&app->tree->components[idx])->on_key_up;
                if( hook->script_id <= 0 )
                    continue;
                RS_CS2_SetEventMouse(
                    &app->host, out.key_mouse_x - target->abs_x, out.key_mouse_y - target->abs_y);
                RS_CS2_SetEventKey(&app->host, codes[e], 0);
                if( torirs_env_key_debug() )
                    TORIRS_LOG(
                        "key_%s_dispatch: com=0x%08x script=%d key=%d\n",
                        down ? "down" : "up",
                        target->component_id,
                        hook->script_id,
                        codes[e]);
                RS_CS2_DispatchHook(&app->host, target->component_id, hook);
                ran_cs2 = 1;
            }
        }
    }

    /* Chat input: typed characters/backspace/return feed whichever chat
     * input line is open (reference handleInputKey — typing goes to the chat
     * line even while op-key bindings also fire). Only when a chat region
     * exists (dat1 gameframe), and not while the loc editor is open -- it
     * already forced every chat-focus flag off this frame, and W/A/S/D/R/
     * Space/Backspace are its keys while it's up, not chat's.
     *
     * Focus itself is not decided here: app_chat_focus_tick above owns it for
     * every revision, because a cache chatbox has a focus state too and only
     * its *typing* is a clientscript's. What is left below is the typing. */
    /*
     * The title screen takes every key, ahead of all the in-game routing.
     *
     * Ahead of it AND to the exclusion of it: the game's key passes are not
     * merely irrelevant on a login form, they are wrong. The chat branch below
     * would decline on its own (a title tree has no chat node), but the camera
     * keys and the hotkey passes further down would happily act on a keystroke
     * meant for a password.
     */
    title_captures_keys = RS_ClientPhase_OnTitle(&app->phase);
    if( title_captures_keys )
    {
        for( int e = 0; e < input->key_event_count; e++ )
        {
            if( RS_Title_HandleKey(
                    &app->title, input->key_events[e].key_typed, input->key_events[e].key_pressed) )
                app_title_state_changed(app);
        }
    }

    if( !title_captures_keys && app_chat_node_index(app) >= 0 &&
        !SideApps_AnyHoldsKeyboard(app->side_apps) )
    {
        int chat_captures =
            UIChatLine_InputActive(&app->chat_line) || app->chat.social_input_open ||
            app->chat.dialog_input_open;

        /* Straight from the input queue: out.key_events only fills when some
         * component carries an onKey hook, but chat typing must work without
         * any (the dat1 packs have none). A public-chat message submitted this
         * frame (input line empties, a new PUBLIC message from us appears at
         * the front) is forwarded to the server. */
        for( int e = 0; e < input->key_event_count; e++ )
        {
            /* Escape asks the server to close whatever modal is up — the same
             * CLOSE_MODAL the gameframe X's clientscript (29, if_close)
             * raises, so what actually closes stays the server's decision and
             * an idle Escape is a no-op there. Releasing the chat focus was
             * app_chat_focus_tick's, before the keys were routed. */
            if( input->key_events[e].key_typed == TORIRS_OSRSKEY_ESCAPE )
            {
                app->host.close_modal_requested = true;
                RedrawRequest_Raise(&app->redraw_request);
                continue;
            }
            /* A suppressed frame is one whose keys were focus commands (the
             * Enter that took focus, the Escape that dropped it); the line must
             * not type them as well. Nor may it type what a chrome field is
             * already taking. */
            if( chat_keys_suppressed || chrome_ate_keys || !chat_captures )
                continue;

            int had_input = app->chat.input[0] != '\0';
            /* Snapshot the input state a Return might submit, since HandleKey
             * clears it: a public line, a "::" cheat, a social prompt, or the
             * count/amount dialog. */
            char input_copy[sizeof(app->chat.input)];
            char social_copy[sizeof(app->chat.social_input)];
            char dialog_copy[sizeof(app->chat.dialog_input)];
            int was_social = app->chat.social_input_open;
            int social_type = app->chat.social_input_type;
            int was_dialog = app->chat.dialog_input_open;
            snprintf(input_copy, sizeof(input_copy), "%s", app->chat.input);
            snprintf(social_copy, sizeof(social_copy), "%s", app->chat.social_input);
            snprintf(dialog_copy, sizeof(dialog_copy), "%s", app->chat.dialog_input);

            if( RS_Chat_HandleKey(
                    &app->chat,
                    &app->social,
                    input->key_events[e].key_typed,
                    input->key_events[e].key_pressed) )
            {
                RedrawRequest_Raise(&app->redraw_request);

                /* Count/amount dialog submitted (was open, now closed). */
                if( was_dialog && !app->chat.dialog_input_open && dialog_copy[0] )
                    APP_NET_SEND(
                        app,
                        net_out_resume_countdialog(
                            app->net->rev,
                            app->net->random_out,
                            _nsbuf,
                            sizeof(_nsbuf),
                            (int)atol(dialog_copy)));
                /* Social prompt submitted: the local store op already ran in
                 * HandleKey; also notify the friend server. */
                else if( was_social && !app->chat.social_input_open && social_copy[0] )
                {
                    int64_t name37 = (int64_t)strtobase37(social_copy);
                    switch( social_type )
                    {
                    case RS_CHAT_SOCIAL_ADD_FRIEND:
                        APP_NET_SEND(
                            app,
                            net_out_friendlist_add(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                name37));
                        break;
                    case RS_CHAT_SOCIAL_DEL_FRIEND:
                        APP_NET_SEND(
                            app,
                            net_out_friendlist_del(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                name37));
                        break;
                    case RS_CHAT_SOCIAL_ADD_IGNORE:
                        APP_NET_SEND(
                            app,
                            net_out_ignorelist_add(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                name37));
                        break;
                    case RS_CHAT_SOCIAL_DEL_IGNORE:
                        APP_NET_SEND(
                            app,
                            net_out_ignorelist_del(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                name37));
                        break;
                    default:
                        break;
                    }
                }
                /* Public chat line submitted (had text, now cleared). "::" is
                 * a client-cheat command (reference), not a public message. */
                else if( had_input && app->chat.input[0] == '\0' && input_copy[0] )
                {
                    /*
                     * The reference keeps one cheat for itself: `::clientdrop`
                     * severs the connection locally so the lost-connection
                     * path can be exercised on demand (Client-TS
                     * Client.ts:3312). Without it the only way to reach that
                     * code is to genuinely lose a socket.
                     */
                    if( strcmp(input_copy, "::clientdrop") == 0 )
                        app_net_lost(app, "::clientdrop");
                    /* And one of ours, beside it: `::renderskip` (toggle),
                     * `::renderskip on|off` -- render skip (app_render.c),
                     * the live-session switch for what TORIRS_RENDER_SKIP=1
                     * starts with. The screen stops updating while it is on;
                     * the chatbox still takes the line that turns it off. */
                    else if(
                        strcmp(input_copy, "::renderskip") == 0 ||
                        strcmp(input_copy, "::renderskip on") == 0 ||
                        strcmp(input_copy, "::renderskip off") == 0 )
                    {
                        int const on = input_copy[12] == '\0' ? !App_RenderSkipEnabled(app)
                                                              : strcmp(input_copy + 13, "on") == 0;
                        App_RenderSkipSet(app, on);
                        RS_CS2Host_ChatAdd(
                            &app->host,
                            RS_CHAT_TYPE_GAME,
                            NULL,
                            NULL,
                            on ? "Render skip on: only screenshots and picks draw a frame "
                                 "(software renderer)."
                               : "Render skip off.");
                    }
                    else if( input_copy[0] == ':' && input_copy[1] == ':' &&
                             app_plugin_command(app, input_copy + 2) )
                    {
                        /* A plugin's command (on_command): never sent. */
                    }
                    else if( input_copy[0] == ':' && input_copy[1] == ':' )
                        APP_NET_SEND(
                            app,
                            net_out_client_cheat(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                input_copy + 2));
                    else if(
                        app->chat.message_count > 0 &&
                        app->chat.messages[0].type == RS_CHAT_TYPE_PUBLIC )
                    {
                        APP_NET_SEND(
                            app,
                            net_out_message_public(
                                app->net->rev,
                                app->net->random_out,
                                _nsbuf,
                                sizeof(_nsbuf),
                                app->chat.messages[0].text,
                                0));

                        /* Reference sets localPlayer.chatMessage on submit
                         * (Client.ts:3405) so our own overhead line shows
                         * immediately, before the server echoes it back through
                         * PLAYER_INFO. colour/effect default to 0/0 (no chat
                         * style selector ported yet). */
                        {
                            int local_idx = -1;
                            if( app->world &&
                                RS_EntitySync_FindPlayer(
                                    &app->esync,
                                    app->esync.local_pid >= 0 ? app->esync.local_pid : 2047,
                                    &local_idx,
                                    NULL) )
                                World_PlayerSetChat(
                                    app->world, local_idx, app->chat.messages[0].text, 0, 0);
                        }
                    }
                }
            }
        }

        /* Chat scrollbar: held left button over the scrollbar column drives the
         * arrows / grip (reference doScrollbar, gated on no chat dialog open —
         * the dialog pack replaces the message column + scrollbar). */
        {
            int rx = 0;
            int ry = 0;
            int rh = UI_CHATVIEW_NATIVE_HEIGHT;
            int left_held = LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT);
            if( left_held && !out.minimenu_consumed_pointer && app->slots.chat_com_id == -1 &&
                app_chat_region(app, &rx, &ry, &rh, NULL) )
            {
                struct RS_ChatFilters filters = app_chat_filters(app);
                if( RS_Chat_ScrollbarHeld(
                        &app->chat,
                        &filters,
                        rh,
                        input->curr.mouse_x - rx,
                        input->curr.mouse_y - ry) )
                    RedrawRequest_Raise(&app->redraw_request);
            }
            else
            {
                RS_Chat_ScrollbarRelease(&app->chat);
            }
        }

        /* Wheel over the chat region scrolls the message history. */
        if( input->curr.mouse_wheel_y != 0 )
        {
            int rx = 0;
            int ry = 0;
            int rh = UI_CHATVIEW_NATIVE_HEIGHT;
            if( app_chat_region(app, &rx, &ry, &rh, NULL) )
            {
                int32_t const chat_idx = app_chat_node_index(app);
                int bx = 0, by = 0, bw = 0, bh = 0;
                if( chat_idx >= 0 )
                {
                    struct UITreeComponent const* node = &app->tree->components[chat_idx];
                    UITree_LayoutGetBounds(&node->position, &bx, &by, &bw, &bh);
                    if( input->curr.mouse_x >= bx && input->curr.mouse_x < bx + bw &&
                        input->curr.mouse_y >= by && input->curr.mouse_y < by + bh )
                    {
                        struct RS_ChatFilters filters = app_chat_filters(app);
                        RS_Chat_Scroll(&app->chat, &filters, rh, input->curr.mouse_wheel_y);
                        RedrawRequest_Raise(&app->redraw_request);
                    }
                }
            }
        }
    }

    /* Click handlers can unhide tabs; pump immediately so the freshly visible
     * widgets populate this frame instead of one tick later. Early-outs when
     * nothing was unhidden. */
    if( out.intent_count > 0 || out.key_target_count > 0 )
        RS_CS2_PumpTransmits(&app->host);

    /* The line was sent this frame, so the focus goes with it: the next key
     * belongs to the hotkeys again until Enter asks for the line back. Applied
     * here rather than in the focus tick because the dat1 RS_Chat_HandleKey
     * loop had to have the frame's Enter first. Dead at a cache revision,
     * where there is no client-owned focus and `chat_submit_pending` is never
     * raised -- the chatbox's own onKey script owns submitting there. */
    if( chat_submit_pending && UIChatLine_InputActive(&app->chat_line) )
    {
        UIChatLine_SetInputActive(&app->chat_line, 0);
        RedrawRequest_Raise(&app->redraw_request);
    }

    /* Every one of these reads the same key queue the login form just drained;
     * none of them has anything to act on before a world exists. */
    if( app->world_views.split.menu_bound_to_player_client )
        App_ViewSplitBindPlayerClient(app, 0);
    if( !title_captures_keys )
    {
        if( app->world_views.split.attached )
        {
            /* The camera keys, middle button and wheel are the WATCHER's:
             * they steer the PlayerClient view from the physical events
             * alone. The runner turns its camera through its verbs. */
            app->world_views.frame = &app->world_views.views[APP_VIEW_PLAYER_CLIENT];
            app_world_camera_keys(app, &app->world_views.split.physical_input, &out);
            app_world_camera_mouse(app, &app->world_views.split.physical_input, &out);
            app->world_views.frame = &app->world_views.views[APP_VIEW_RUNNER];
        }
        else
        {
            app_world_camera_keys(app, input, &out);
            app_world_camera_mouse(app, input, &out);
        }
        /* Before the debug world hotkeys: a configured binding claims its key
         * so the same press cannot also spawn something. */
        app_ui_hotkeys(app, input);
        app_world_hotkeys(app, input, &out);
        app_inv_drag_tick(app, input, plugin_pointer_consumed);
        app_worldmap_drag_tick(app, input, plugin_pointer_consumed);
    }

    /* Idle timer (reference IDLE_TIMER after ~90s of no input). */
    if( FrameClockIdle_Note(
            &app->frame_clock.idle,
            input->key_event_count > 0 || input->curr.mouse_button_down[TORIRSM_LEFT] ||
                input->curr.mouse_button_down[TORIRSM_RIGHT]) )
    {
        APP_NET_SEND(
            app, net_out_idle_timer(app->net->rev, app->net->random_out, _nsbuf, sizeof(_nsbuf)));
    }

    if( ran_cs2 )
    {
        /* DispatchHook only enqueues. Settle so UI scripts (esp. on_drag →
         * scrollbar_vertical_drag's if_setscrollpos / cap cc_setposition) apply
         * before this frame's layout+emit. Reference runs ScriptEvents
         * synchronously while dragging; without this the middle thumb moves via
         * drag_visual while caps and the scroll layer stay a frame (or forever
         * under a busy queue) behind. */
        {
            enum TaskRunnerStat stat;

            TORIRS_PERF_SCOPE_CS2()
            {
                stat = app_settle_cs2_frame(app);
            }
            if( stat != TASK_RUNNER_IDLE )
            {
                return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
            }
            /* Press-time track onclick → cc_dragpickup stages pending during
             * the drain above. Consume it in the same frame so the thumb jumps
             * under the cursor now and keeps following it while held. */
            if( app->tree && app->tree->pending_drag_pickup )
            {
                int32_t node = UITree_ResolveRef(app->tree, app->tree->pending_drag_pickup_ref);
                if( node < 0 || app_displayable_component_node(
                                    app, app->tree->components[node].component_id) < 0 )
                    app->tree->pending_drag_pickup = 0;
            }
            if( app->tree && app->tree->pending_drag_pickup )
            {
                struct UIInteractOut pickup_out;
                int n = UITree_InteractConsumePendingDragPickup(
                    &app->interact, app->tree, &app->ui_host, input, &pickup_out);
                if( n > 0 )
                {
                    struct UITreeRuntimeScriptHook hook_copies[UI_INTENT_MAX];
                    struct ToriRS_TaskQueue* drag_queue = ToriRS_TaskQueue_New();
                    struct TaskRunner drag_runner = {
                        .queue = drag_queue,
                        .io = app->frame_runner.io,
                        .px = app->frame_runner.px,
                    };
                    for( int i = 0; i < pickup_out.intent_count; i++ )
                        if( pickup_out.intents[i].hook &&
                            app_intent_targets_live(app, &pickup_out.intents[i]) )
                            hook_copies[i] = *pickup_out.intents[i].hook;
                    for( int i = 0; i < pickup_out.intent_count; i++ )
                    {
                        struct UIIntent const* intent = &pickup_out.intents[i];
                        if( !app_intent_targets_live(app, intent) )
                            continue;
                        RS_CS2_SetEventOp(
                            &app->host, intent->op_index > 0 ? intent->op_index : 1, 0);
                        if( intent->has_event_mouse )
                            RS_CS2_SetEventMouse(
                                &app->host, intent->event_mouse_x, intent->event_mouse_y);
                        if( intent->has_drag_target )
                            RS_CS2_SetEventDragTarget(
                                &app->host, app->tree, intent->drag_target_id);
                        /* Same side-queue as the main intent loop — must not
                         * wait on a yielding main-queue head. */
                        struct UITreeRuntimeScriptHook const* drag_hook =
                            intent->hook ? &hook_copies[i] : NULL;
                        if( RS_CS2_HookIsSet(intent->component_id, drag_hook) )
                            ToriRS_TaskQueue_Add(
                                drag_queue, RS_CS2_HookTask(&app->host, intent->component_id, drag_hook));
                    }
                    TaskRunner_Drain(&drag_runner);
                    ToriRS_TaskQueue_Free(drag_queue);
                    if( pickup_out.need_redraw )
                        RedrawRequest_Raise(&app->redraw_request);
                }
            }
            /* cc_dragpickup's hook can itself raise resize/trigger/transmit
             * work.  It belongs to the same click transaction. */
            stat = app_settle_cs2_frame(app);
            if( stat != TASK_RUNNER_IDLE )
            {
                return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
            }
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LAYOUT)
            {
                UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            }
        }
    }

    /*
     * THE FRAME'S LAST PUMP. Since the drain after the logic ticks, three
     * things can still leave a parallel task ready: the publish-only packet
     * pump above (its packets add tasks whose assets may be resident), its
     * script settle, and the interaction settles (each drains the main
     * queue, not the parallel queue to a standstill). Drained here, just before the
     * gate, so every frame this path publishes is published over a parallel
     * queue at a standstill (TaskRunner_CheckPublishedAtStandstill at the
     * publish) instead of the task waiting for the next frame's top pump.
     * What the drain applies can queue a client script (a loc it places
     * fires its LOC_ADD trigger, app_tasks_locs.c) on the main queue, and
     * that script's settle can step the queue and leave a task ready again,
     * so the two alternate until the queue stands still with no settle owed.
     */
    /* A tree rebuilt last frame took every scripted overlay with it, and the
     * sweep that found it raised the refire (app_entity_overlay_layout):
     * the ADD triggers it re-fires queue a subject task and a client script
     * each, so they are fired here, ahead of the last pump and the gate, and
     * settled into this frame -- not after the gate, where they were left
     * for the next frame's pump. */
    if( RS_ClientTriggerRefire_Take(&app->client_trigger_refire) )
        app_client_triggers_refire(app);
    /* The heads the tree needs and that have no task are asked for here,
     * ahead of the last pump, not by the bind after it (app_if_head_poll),
     * whose task would be published ready. */
    app_if_head_wants(app);
    {
        int steps = 0;

        for( int rounds = 0;; rounds++ )
        {
            int moved = 0;
            enum TaskRunnerStat stat;

            if( rounds > APP_ASYNC_STEP_LIMIT )
                app_pump_backstop("parallel (the frame's last pump)", rounds, 0);
            (void)app_pump_parallel(app, 0, &steps, &moved);
            if( !app->packet_runner.frame_settle_pending )
                break;
            TORIRS_PERF_SCOPE_CS2()
            {
                stat = app_settle_cs2_frame(app);
            }
            if( stat != TASK_RUNNER_IDLE )
            {
                return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
            }
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LAYOUT)
            {
                UITree_LayoutResolve(app->tree, 0, 0, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            }
        }
    }

    /* Never publish a tree while a fenced server clientscript has not run.
     * This second gate covers a script request raised during interaction. */
    if( !App_FrameSettled(app) )
        return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_GATE);

    if( RedrawRequest_Pending(&app->redraw_request) )
    {
        /* The emit walk builds what is PRESENTED: its overlays, compass,
         * minimap and menu read the presented view (the watcher's while a
         * script is attached; the only view otherwise). */
        app->world_views.frame = App_PresentedView(app);
        /* Mounts/bakes bump tree->generation; server texts that landed while
         * the target interface was unmounted re-apply onto the fresh nodes
         * (reference: IF_SETTEXT persists on IfType.list). */
        if( app->if_texts.count > 0 &&
            app->tree->generation != app->if_texts.applied_generation )
        {
            app->if_texts.applied_generation = app->tree->generation;
            for( int i = 0; i < app->if_texts.count; i++ )
            {
                bool ok = UITree_ApplyText(
                    app->tree, app->if_texts.entries[i].com_id, app->if_texts.entries[i].text);
                if( !ok && torirs_env_net_debug() )
                    TORIRS_LOG(
                        "if_settext: reapply com=%d gen=%u missed\n",
                        app->if_texts.entries[i].com_id,
                        app->tree->generation);
            }
        }
        if( app->if_hides.count > 0 &&
            app->tree->generation != app->if_hides.applied_generation )
        {
            app->if_hides.applied_generation = app->tree->generation;
            for( int i = 0; i < app->if_hides.count; i++ )
            {
                int32_t const idx = UITree_FindByComponentId(app->tree, app->if_hides.entries[i].com_id);
                bool ok;
                /* U4: an unhide resumes the hooks deferred while hidden. */
                if( idx >= 0 && app->tree->components[idx].behavior.hide &&
                    !app->if_hides.entries[i].value )
                    app->host.widgets_loaded_dirty = 1;
                ok = UITree_ApplyHide(
                    app->tree, app->if_hides.entries[i].com_id, app->if_hides.entries[i].value);
                if( !ok && torirs_env_net_debug() )
                    TORIRS_LOG(
                        "if_sethide: reapply com=%d gen=%u missed\n",
                        app->if_hides.entries[i].com_id,
                        app->tree->generation);
            }
        }
        if( app->if_colours.count > 0 &&
            app->tree->generation != app->if_colours.applied_generation )
        {
            app->if_colours.applied_generation = app->tree->generation;
            for( int i = 0; i < app->if_colours.count; i++ )
            {
                bool ok = UITree_ApplyColour(
                    app->tree, app->if_colours.entries[i].com_id, app->if_colours.entries[i].value);
                if( !ok && torirs_env_net_debug() )
                    TORIRS_LOG(
                        "if_setcolour: reapply com=%d gen=%u missed\n",
                        app->if_colours.entries[i].com_id,
                        app->tree->generation);
            }
        }
        /* Rebind persistent models onto their (possibly newly mounted) nodes. */
        app_if_head_poll(app);
        app_if_player_model_poll(app);
        app_chat_build_view(app);
        app_chat_lock_paint(app);
        /* TORIRS_FORCE_SHOW_SLOT=<component_id> (debug): clear the hide flag on one
         * mounted node each frame so a panel the gameframe keeps hidden can still be
         * rendered for inspection — the sidebar tab-reveal CS2 is still a follow-on,
         * so e.g. the magic tab (161|82 = 0x00a10052) is otherwise never visible.
         * Only this node's own flag is forced; the subtree's own hide state stands. */
        {
            char const* force_show = torirs_env_force_show_slot();
            if( force_show )
            {
                int want = (int)strtol(force_show, NULL, 0);
                int32_t idx = UITree_FindByComponentId(app->tree, want);
                if( idx >= 0 )
                    (void)UITree_SetHideAt(app->tree, idx, 0);
            }
        }
        /* Interaction hooks and the persistent-state rebinds above can run a
         * second CS2/topology transaction. This is the publication fence: the
         * standing semantic declaration must name the exact incarnations the
         * emit walk is about to commit, never the tree from frame start. */
        { uint64_t const pa_w0 = PerfAudit_Now(); App_PluginLayoutTick(app);
      PA_ADD(layout_tick_ns, PerfAudit_Now() - pa_w0); }
        app_minimenu_close_if_stale(app);
        if( app->world_views.split.attached )
        {
            app->world_views.frame = App_RunnerView(app);
            app_minimenu_close_if_stale(app);
            app->world_views.frame = App_PresentedView(app);
        }
        /* Publication invariant: an emit list is a frame commit, not a view of
         * whatever intermediate state the cooperative schedulers reached. */
        assert(App_FrameSettled(app));
        /* A replay seek holds the screen (App_RenderSkipHold): no frame it
         * runs is drawn, so the overlay layout and the emit walk that build
         * one wait, the redraw request still raised, for the frame that releases it. */
        if( RenderSkip_Held(&app->render_skip) )
        {
            app->world_views.frame = App_RunnerView(app);
            return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_REPLAY_SEEK);
        }
#if defined(TORIRS_UI_EMIT_PMU)
        ui_emit_pmu_begin();
        int overlay_motion_reused = 0;
#endif
        struct UITreeEmitRetainGate overlay_motion_gate;
        int overlay_motion_ready = 0;
        if( !app->plugins && !UIInk_IsActive(&app->ink) )
            (void)UITree_EmitOverlayMotionBegin(
                app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
        app_entity_overlay_layout(app);
        overlay_motion_ready =
            UITree_EmitOverlayMotionEnd(app->tree, &app->emit_gate, &overlay_motion_gate);
        /* Resolve before evaluating retention. Frame reconciliation and the
         * projected entity-overlay pass can both invalidate boxes without
         * changing an already-pruned node's filtered dirty mark; resolving here
         * advances layout_resolve_seq and makes the gate observe that change. */
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_LAYOUT)
        {
            UITree_EnsureLayout(app->tree);
        }
        app_ui_host_publish_inputs(app);
        /* Opt 11 retention, SHADOW MODE: work out whether this walk could have
         * been skipped, but always run it anyway, and check the verdict against
         * the byte compare below. `emit_gen_unsound` counts frames the gate
         * called quiet whose list nevertheless changed — i.e. skips that would
         * have served a stale list. It is the safety proof for turning the skip
         * on, and it must be 0 over a full replay.
         *
         * The tree half is `dirty_gen`; the host half is the dependency stamp
         * captured by the previous full walk and published immediately above. */
        int gate_quiet = 0;

        /* Per-frame, and cleared here rather than after the render: everything
         * downstream reads it as "THIS frame retained", and a flag that only
         * ever latches true would make every later frame claim a retention it
         * did not get. */
        UITree_EmitRetainGateSetRetained(&app->emit_gate, 0);
        {
            /* Three terms, not two. `dirty_gen` covers writes that claim to
             * change what a node draws; it does NOT cover layout re-resolving,
             * which moves resolved boxes (and therefore emitted clips) off
             * `layout_stale` / `layout_force_full` / a changed root box without
             * raising anyone's `is_dirty`. That is the one hole the unsound
             * counter found: emit #5 of a 2,000-frame run, clip.w 765 -> 807 on
             * the group-548 root, gate quiet, list changed. */
            /* A pending invalidation precedes the resolver sequence bump.  It
             * is therefore part of the identity itself: comparing only the
             * last completed sequence can otherwise retain stale geometry in
             * the frame between UITree_LayoutInvalidate and EmitWalk's
             * UITree_EnsureLayout. */
            gate_quiet = UITree_EmitRetainGateQuiet(
                app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
            /*
             * A running touch marker is never a quiet frame.
             *
             * The gate's two terms are the TREE's dirty generation and the
             * HOST's published dependency stamp, and the marker is in neither:
             * its whole state (position, colour, which of the eight frames) is
             * app-side, reached through UITREE_HOST_GET_INKWELL at walk time,
             * and it advances every frame without any node claiming to be
             * dirty. So the gate calls the frame quiet, the retained list --
             * the one already on screen -- is reused, and the marker is frozen
             * on whichever frame the last full walk happened to build.
             *
             * Measured on the phone: a tap produced two full walks, both
             * emitting frame 0, then eighteen more animation ticks with no walk
             * at all. On screen that is a blob that appears, does not animate,
             * and stays until something unrelated forces a rebuild -- which is
             * why it reads as "doesn't animate, often doesn't render".
             *
             * Stated here rather than by dirtying a node because the marker
             * does not belong to a node: it is host state that a component
             * renders, and the honest way to say that is that the frame is not
             * quiet while it is running. It costs a full walk only for the
             * ~400 ms a marker is alive, and only on a lane that declares one.
             */
            if( UIInk_IsActive(&app->ink) )
                gate_quiet = 0;

#if defined(TORIRS_UI_RETAIN_TRACE)
            /* Correctness/dependency census only, never a timing run. Count
             * failed retention inputs after startup; no per-node timer. */
            {
                static unsigned frames, quiet, dirty, layout, topology, hover, host, unrefreshable,
                    ink, domains[UITREE_HOST_INPUT_DOMAIN_COUNT];
                extern unsigned g_ui_retain_trace_mutations;
                if( frames == 600u )
                    g_ui_retain_trace_mutations = 48u;
                if( ++frames > 600u && frames <= 1800u )
                {
                    quiet += gate_quiet != 0;
                    dirty += app->tree->dirty_gen != app->emit_gate.dirty_gen;
                    layout += app->tree->layout_stale || app->tree->layout_force_full ||
                              app->tree->layout_resolve_seq != app->emit_gate.layout_resolve_seq;
                    topology += app->tree->generation != app->emit_gate.tree_generation;
                    hover += app->interact.published_hover_com_id != app->emit_gate.hovered_component_id;
                    host += !UITree_EmitBufferHostInputsCurrent(&app->emit, &app->ui_host);
                    unrefreshable += app->emit.volatile_unrefreshable != 0;
                    ink += UIInk_IsActive(&app->ink) != 0;
                    for( int d = 0; d < UITREE_HOST_INPUT_DOMAIN_COUNT; d++ )
                        domains[d] +=
                            (app->emit.host_input_stamp.dependencies & UITREE_HOST_INPUT_BIT(d)) &&
                            app->emit.host_input_stamp.epoch[d] != app->ui_host.input_epoch[d];
                    if( frames == 1800u )
                    {
                        TORIRS_REPORT(
                            "ui-retain-trace: frames=1200 quiet=%u dirty=%u layout=%u topology=%u "
                            "hover=%u host=%u unrefreshable=%u ink=%u\n",
                            quiet,
                            dirty,
                            layout,
                            topology,
                            hover,
                            host,
                            unrefreshable,
                            ink);
                        for( int d = 0; d < UITREE_HOST_INPUT_DOMAIN_COUNT; d++ )
                            TORIRS_REPORT(
                                "ui-retain-trace: host_domain=%d changed=%u\n", d, domains[d]);
                    }
                }
            }
#endif

            /* Every dirty_gen source was measured bursty (creates, hide flips,
             * child link/unlink — all interface-open work), so on a steady-state
             * frame the tree term should hold and the gate should fire. It fires
             * twice in 2,000 frames. These two counters say which term is
             * actually failing instead of assuming it is the tree one. */
            if( app->emit_gate.primed && app->tree->dirty_gen == app->emit_gate.dirty_gen )
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_GATE_TREE_QUIET, 1);
            if( app->emit_gate.primed && app->interact.published_hover_com_id == app->emit_gate.hovered_component_id )
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_GATE_HOVER_QUIET, 1);
            if( app->emit_gate.primed )
                TORIRS_PERF_COUNT(
                    TORIRS_PERF_CTR_EMIT_DIRTY_BUMPS,
                    (int)(app->tree->dirty_gen - app->emit_gate.dirty_gen));
        }
        /* Opt 11/12/14, emit half: nothing the walk reads has moved, so the list
         * it would produce is the one already in the buffer. Reuse it in place —
         * no copy, no compare, the buffer simply is not touched.
         *
         * Two guards, both necessary:
         *
         *  - Descs holding a host-owned pointer with same-frame lifetime are
         *    byte-identical frame to frame while the buffer behind them changes
         *    completely, so a plain skip would freeze a live minimap or health
         *    bar. Every quiet frame in this scene has at least one (the entity
         *    overlay), so a whole-list skip is worth exactly zero — measured, not
         *    assumed. `UITree_EmitRefreshVolatile` re-issues just those host
         *    requests in place, which is a few calls against a whole-tree DFS.
         *    Where a volatile desc cannot be re-issued from itself, the buffer
         *    says so and the full walk runs.
         *  - TORIRS_EMIT_VERIFY=1 forces the walk to run anyway, which keeps the
         *    `[emit-unsound]` detector below live over a full replay. That
         *    detector is the soundness proof for this skip; leaving it with no
         *    way to run once the skip exists would retire the proof along with
         *    the problem it proved.
         */
        {
            static int verify = -1;
            int retain;

            if( verify < 0 )
                verify = getenv("TORIRS_EMIT_VERIFY") ? 1 : 0;

            retain =
                gate_quiet && !verify && app->emit.count > 0 && !app->emit.volatile_unrefreshable;

            if( gate_quiet && !verify && app->emit.count > 0 && app->emit.volatile_unrefreshable )
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_RETAIN_BLOCKED, 1);

            if( overlay_motion_ready && !verify &&
                UITree_EmitOverlayMotionRefresh(
                    app->tree,
                    &app->ui_host,
                    &app->emit,
                    &app->interact.published_hover_com_id,
                    &overlay_motion_gate) )
            {
#if defined(TORIRS_UI_EMIT_PMU)
                overlay_motion_reused = 1;
#endif
                /* Moving overlays repaint; keep the retained flag false so
                 * damage presentation never treats their pixels as stable. */
#if defined(TORIRS_OVERLAY_RETAIN_VERIFY)
                struct UITreeEmitBuffer reference;
                UITree_EmitBufferInit(&reference);
                UITree_EmitWalk(app->tree, &app->ui_host, &reference, app->interact.published_hover_com_id);
                if( reference.count != app->emit.count ||
                    memcmp(
                        reference.cmds,
                        app->emit.cmds,
                        (size_t)reference.count * sizeof(*reference.cmds)) )
                {
                    TORIRS_REPORT(
                        "overlay-retain verification FAILED: reference=%d partial=%d\n",
                        reference.count,
                        app->emit.count);
                    abort();
                }
                UITree_EmitBufferFree(&reference);
                static unsigned matched;
                if( (++matched % 100u) == 0u )
                    TORIRS_REPORT(
                        "overlay-retain verification: %u full command lists matched\n", matched);
#endif
            }
            else if( retain )
            {
                int reusable = UITree_EmitRetainGateRefreshVolatile(
                    app->tree, &app->ui_host, &app->emit, &app->interact.published_hover_com_id, &app->emit_gate);
                if( reusable )
                {
                    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_RETAINED, 1);
                    /* The command list is the one already on screen, so the
                     * chrome pixels are unchanged and only the live regions
                     * need presenting. See App_PresentDamage. */
                    UITree_EmitRetainGateSetRetained(&app->emit_gate, 1);
                }
                else
                {
                    /* Defensive fallback for a volatile source that could not
                     * be refreshed safely. Rebuild once and retain normally
                     * again next frame. */
                    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_RETAIN_BLOCKED, 1);
                    app->emit.count = 0;
                    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_EMIT)
                    {
                        UITree_EmitWalk(app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id);
                    }
                }
            }
            else
            {
                app->emit.count = 0;
                TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_EMIT)
                {
                    UITree_EmitWalk(app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id);
                }
            }
        }
        /* Publish the identity after either the retained volatile refresh or
         * the full walk. A host callback or EnsureLayout inside those paths may
         * advance an input/tree epoch; capturing before publication would make
         * the next frame conservatively rebuild despite a settled result. */
        UITree_EmitRetainGateCapture(app->tree, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
#if defined(TORIRS_UI_EMIT_PMU)
        ui_emit_pmu_end(overlay_motion_reused, (unsigned)app->emit.count);
#endif
        /* DIAGNOSTIC (Opt 11 scoping, temporary): retaining the emit list only
         * pays if the list repeats, so measure the repeat rate before building
         * anything that could retain it. Every desc is memset before fill, so
         * the padding is deterministic and a byte compare is well defined.
         * The compare + copy is ~450 KB of traffic per frame — it inflates the
         * `emit` stage in any build carrying it. Read the counters, not the
         * clock. */
        if( g_torirs_perf_enabled )
        {
            static struct UITreeEmitDesc* prev = NULL;
            static int prev_count = -1;
            static int prev_cap = 0;
            static int emit_seq = 0;
            int n = app->emit.count;

            emit_seq++;

            if( prev_count == n &&
                (n == 0 || memcmp(prev, app->emit.cmds, (size_t)n * sizeof(*prev)) == 0) )
            {
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_LIST_SAME, 1);
                if( gate_quiet )
                    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_GEN_QUIET, 1);
            }
            else
            {
                /* The gate called this frame quiet and the list moved anyway:
                 * skipping here would have shown a stale panel. */
                if( gate_quiet )
                {
                    TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_GEN_UNSOUND, 1);
                    /* DIAGNOSTIC (temporary): an unsound frame is rare enough
                     * that naming the byte that moved is cheaper than reasoning
                     * about which of ~60 desc fields could have changed without
                     * touching dirty_gen or hover. The offset resolves to a
                     * field with pahole / offsetof. */
                    if( prev_count != n )
                    {
                        TORIRS_LOG("[emit-unsound] count %d -> %d\n", prev_count, n);
                    }
                    else
                    {
                        for( int u = 0; u < n; u++ )
                        {
                            unsigned char const* a = (unsigned char const*)&prev[u];
                            unsigned char const* b = (unsigned char const*)&app->emit.cmds[u];
                            if( memcmp(a, b, sizeof(*prev)) == 0 )
                                continue;
                            for( size_t k = 0; k < sizeof(*prev); k++ )
                            {
                                if( a[k] == b[k] )
                                    continue;
                                TORIRS_LOG(
                                    "[emit-unsound] emit#%d desc %d/%d kind %d "
                                    "com %d node %d first diff at byte %zu  "
                                    "clip.w %d -> %d\n",
                                    emit_seq,
                                    u,
                                    n,
                                    (int)app->emit.cmds[u].kind,
                                    app->emit.cmds[u].component_id,
                                    (int)app->emit.cmds[u].node_index,
                                    k,
                                    prev[u].clip.w,
                                    app->emit.cmds[u].clip.w);
                                break;
                            }
                            break;
                        }
                    }
                }

                int i;
                int diff = 0;

                for( i = 0; i < n; i++ )
                {
                    if( i >= prev_count ||
                        memcmp(&prev[i], &app->emit.cmds[i], sizeof(*prev)) != 0 )
                        diff++;
                }
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_LIST_DIFF, 1);
                TORIRS_PERF_COUNT(TORIRS_PERF_CTR_EMIT_DESC_DIFF, diff);

                if( prev_cap < n )
                {
                    ToriMem_Free(ToriMem_Process(), prev);
                    prev = ToriMem_Alloc(ToriMem_Process(), (size_t)n * sizeof(*prev));
                    assert(prev);
                    prev_cap = n;
                }
                if( n > 0 )
                    memcpy(prev, app->emit.cmds, (size_t)n * sizeof(*prev));
                prev_count = n;
            }
        }
        /* Keep painting while a server-driven rebuild is in flight so the
         * loading overlay refreshes (and picks up p12 once FontLoad lands). */
        if( WorldLoadState_ServerLoadBlanking(&app->world_load) )
            RedrawRequest_Raise(&app->redraw_request);
        else
            RedrawRequest_Clear(&app->redraw_request);
        app->world_views.frame = App_RunnerView(app);
        RenderSkip_NoteEmit(&app->render_skip, app->tree ? app->tree->dirty_gen : 0u);
        TaskRunner_CheckPublishedAtStandstill(&app->frame_runner, "the game frame");
        return 1;
    }
    return 0;
}

