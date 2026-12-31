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
#include "task/workers/task_workers.h"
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
    uint64_t const stats_t0 = TASK_PROFILING ? TaskRunner_Now(&app->later_queue) : 0;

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
     * later-queue task when a store is due. Outside the body for the same
     * reason as the sliced work below. */
    app_cs2jit_frame(app);
    App_ContinuationsAsk(app);
    /* Outside the body, so that none of its early returns (a latched frame,
     * a boot) can starve the later queue. */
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
    TaskRunner_RenderShown(&app->main_queue);
    g_app_run_once_depth--;
    app_rebuild_mark(app, "bg_early");
    app_io_window_close(app, "frame");
    FrameStats_Span(FRAME_STATS_FRAME, t0);
    app_taskq_stats_frame(app, TASK_PROFILING ? TaskRunner_Now(&app->later_queue) - stats_t0 : 0);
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
 * The load queue's pump at the top of the frame (App_PumpAsync), and the
 * title swap that has to precede the BOOTING test.
 */
static void
app_frame_pump_top(struct App* app)
{
    assert(app);

    {
        uint64_t const t_pump = FrameStats_Now();
        App_PumpAsync(app, 1);
        /* A local load whose gather has ended on the later queue is
         * built and finished here, where the load-queue pump used to finish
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
        TaskRunner_CheckPublishedAtStandstill(&app->load_queue, "the boot frame");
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
 * scripts, to a fixed point, then the load queue once. Returns 1 to go on; 0
 * when the frame ends (f->result).
 *
 * The pump is last because every one of those can ask for a load, and a frame is
 * published over a load queue at a standstill
 * (TaskRunner_CheckPublishedAtStandstill). It can raise no script: a load that
 * ends applies nothing by itself, and of what waited for it only what the
 * interface draws lands here (App_ContinuationsLandDrawn), which raises none.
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
        if( app->main_queue.frame_settle_pending &&
            app_frame_settle_and_layout(app, NULL) != TASK_RUNNER_IDLE )
            return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_SCRIPTS_PENDING);
        /* An interface it mounted has value scripts of its own, and may have
         * raised a load script. */
        if( !app_frame_eval_value_scripts(app) )
            break;
    }
    (void)app_load_queue_pump(app, 0, &steps, &moved);
    /* A chathead, a widget's model: in this frame if all of it is in memory. */
    App_ContinuationsLandDrawn(app);
    assert(!app->main_queue.frame_settle_pending && "a load or a landing raised a client script");
    return 1;
}

/*
 * THE QUEUES A FRAME RUNS (the frame contract is app_work.h's, over the
 * runners). The main queue (app->main_queue: the packets in order, the
 * boot, and every client script, hook, timer fire and transmit handler,
 * first in first out) HOLDS the frame: nothing is published until it is
 * drained and its script settle has reached its fixed point. The load
 * queue (app->load_queue) does NOT: a task on it (a loader) is carried across
 * frames and a frame published over it is a correct frame, as it is over a
 * continuation that has not landed (app/app_continuation.h). Every phase that must have
 * the main queue's work done drains it through one function (App_MainQueueDrain:
 * the packet pump, each script settle, the boot), which steps the load
 * queue while the main queue's head is parked on it. The load queue is
 * also pumped near the top of every frame until every task is done or
 * parked (App_PumpAsync), after the logic ticks, and last before the gate.
 * The later queue gets one pump after the body (app_slice_early) and one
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

