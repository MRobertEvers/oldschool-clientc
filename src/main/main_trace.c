#include "main/main_internal.h"

/*
 * The UI tree scan meter's frame (@see UITREE_SCAN_METER). Its DECISION is
 * behaviour where something acts on it -- a debug build asserts, and
 * TORIRS_SCAN_METER_STRICT=1 aborts (tools/scan_meter_gate.sh) -- and is
 * otherwise only said: the uitree: line, through telemetry's scan_meter
 * source (on by default), with TORIRS_SCAN_METER_TRACE as its level (1: a
 * scan_meter: line a frame, 2: every site's). With none of the three the
 * meter is disarmed and a whole-tree walk costs one load and a branch.
 */
void
MainTrace_ScanMeterCheck(struct MainHost* host)
{
    assert(host);
    static int env_read;
    static int strict;
    static char const* reported[UITREE_SCAN_METER_SITES_MAX];
    static int reported_count;
    struct UITreeScanMeterReport report;
    int over;
    int known = 0;
    int trace;
    int armed;

    if( !host->app.tree )
        return;
    if( !env_read )
    {
        /* Behaviour, not telemetry: it aborts. */
        char const* value = getenv("TORIRS_SCAN_METER_STRICT");
        strict = value && value[0] == '1';
        env_read = 1;
    }
#if defined(NDEBUG)
    armed = strict || TORI_TELEM_ON(SCAN_METER);
#else
    armed = 1;
#endif
    g_uitree_scan_meter_armed = armed;
    if( !armed )
        return;
    trace = ToriTelemetry_Level(TORI_TELEM_SRC_SCAN_METER);
    if( trace == 2 )
    {
        int site_count;
        struct UITreeScanMeterSite const* sites = UITree_ScanMeterFrameSites(&site_count);
        for( int i = 0; i < site_count; i++ )
            TORI_TELEM_LINE(
                SCAN_METER,
                "scan_meter_site: %s scans=%u nodes=%llu\n",
                sites[i].site,
                sites[i].scans,
                (unsigned long long)sites[i].nodes);
    }
    over = UITree_ScanMeterEndFrame(host->app.tree, &report);
    /* What the meter judged, said where the gate can check it: a run that
     * never had a world on screen measured a title or welcome screen, and a
     * pass there certifies nothing about the game frame
     * (tools/scan_meter_gate.sh requires the in-world count). */
    if( strict )
    {
        static unsigned frames;
        static unsigned in_world;
        frames++;
        if( report.steady && host->app.world && host->app.world_views.emit_valid )
            in_world++;
        if( (frames % 256u) == 0u )
            TORI_TELEM_LINE(SCAN_METER, "scan_meter: frames=%u steady_in_world=%u\n", frames, in_world);
    }
    if( trace && report.scans )
        TORI_TELEM_LINE(
            SCAN_METER,
            "scan_meter: steady=%d walks=%.2f window=%.2f scans=%u nodes=%llu tree=%u top=%s x%u\n",
            report.steady,
            report.component_count ? (double)report.nodes / report.component_count : 0.0,
            report.window_walks,
            report.scans,
            (unsigned long long)report.nodes,
            report.component_count,
            report.top.site ? report.top.site : "-",
            report.top.scans);
    if( !over )
        return;
    for( int i = 0; i < reported_count; i++ )
        known |= reported[i] == report.top.site;
    if( !known || strict )
    {
#define MAIN_TRACE_UITREE_LINE                                                                     \
    "uitree: steady frames are walking the whole tree %.1f times each (last %d; "                  \
    "this one: %u scans, %llu of %u nodes each walk); heaviest site over them %s, %u scans. "      \
    "A lookup is re-deriving an answer that did not change -- cache it, misses "                   \
    "included.\n"
#define MAIN_TRACE_UITREE_ARGS                                                                     \
    report.window_walks, UITREE_SCAN_METER_WINDOW, report.scans, (unsigned long long)report.nodes, \
        report.component_count, report.top.site ? report.top.site : "(none this frame)", report.top.scans
        /* Strict: the error the abort below carries, said whatever telemetry
         * says. Otherwise the scan_meter source's report. */
        if( strict )
            TORIRS_ERR(MAIN_TRACE_UITREE_LINE, MAIN_TRACE_UITREE_ARGS);
        else
            TORI_TELEM_LINE(SCAN_METER, MAIN_TRACE_UITREE_LINE, MAIN_TRACE_UITREE_ARGS);
#undef MAIN_TRACE_UITREE_LINE
#undef MAIN_TRACE_UITREE_ARGS
        if( !known && reported_count < UITREE_SCAN_METER_SITES_MAX )
            reported[reported_count++] = report.top.site;
    }
    if( strict )
        abort();
    assert(!over && "steady frame re-walked the UI tree; see the uitree: line above");
}

/*
 * TORIRS_HOTKEY_DEBUG=1: one `hotkey_edges:` line per frame on which any
 * platform-neutral key went down or up, listing the frame's down and up edges
 * and every key held after LibToriRS_Input_End -- what the editor's hotkey
 * table and the manifest's [debug:hotkeys] will see. Silent otherwise.
 */
void
MainTrace_HotkeyDebugEdges(
    struct LibToriRS_Input const* input,
    long frame)
{
    static int enabled = -1;
    char line[512];
    size_t used = 0;
    int any_edge = 0;

    assert(input);
    if( enabled < 0 )
    {
        char const* env = getenv("TORIRS_HOTKEY_DEBUG");
        enabled = (env && *env && strcmp(env, "0") != 0) ? 1 : 0;
    }
    if( !enabled )
        return;
    for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
        if( input->curr.key_down[k] || input->curr.key_up[k] )
            any_edge = 1;
    if( !any_edge )
        return;

    line[0] = '\0';
    for( int pass = 0; pass < 3; pass++ )
    {
        static char const* const label[3] = { "down", "up", "held" };
        used += (size_t)snprintf(
            line + used, used < sizeof(line) ? sizeof(line) - used : 0, " %s=", label[pass]);
        for( int k = TORIRSK_UNKNOWN + 1; k < TORIRSK_COUNT; k++ )
        {
            int on = pass == 0   ? input->curr.key_down[k]
                     : pass == 1 ? input->curr.key_up[k]
                                 : input->key_held[k];
            if( on )
                used += (size_t)snprintf(
                    line + used,
                    used < sizeof(line) ? sizeof(line) - used : 0,
                    "%s,",
                    LibToriRS_KeyCodeName((enum LibToriRS_KeyCode)k));
            if( used >= sizeof(line) )
                used = sizeof(line) - 1;
        }
        if( used >= sizeof(line) )
            used = sizeof(line) - 1;
    }
    TORIRS_REPORT("hotkey_edges: frame %ld%s\n", frame, line);
}

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: the native loop's half of the frame contract,
 * summed over MAIN_LOOP_TRACE_FRAMES iterations and printed as one line with
 * the App's half (App_QueueContractTraceLine): how each iteration waited
 * (ToriRS_Pacer_LoopWait), the naps and the pumps between them, and the slack
 * the background queue was given. Also printed when the loop ends.
 */


void
MainTrace_LoopFlush(struct MainHost* host, int at_end)
{
    assert(host);
    char app_line[512];

    if( !TaskRunner_ContractTrace() || host->loop_trace.frames == 0 )
        return;
    if( !at_end && host->loop_trace.frames < MAIN_LOOP_TRACE_FRAMES )
        return;
    (void)App_QueueContractTraceLine(&host->app, app_line, (int)sizeof(app_line));
    if( host->loop_trace.start_us == 0 )
        host->loop_trace.start_us = PlatformWindow_TicksUs();
    fprintf(
        stderr,
        "queue_contract: loop t=%.2fs frames=%d committed=%d wait none=%d sleep=%d nap=%d naps=%d (moved %d) "
        "slack=%d (%.1f ms) cycles=%llu (%.2f a frame); %s\n",
        (double)(PlatformWindow_TicksUs() - host->loop_trace.start_us) / 1e6,
        host->loop_trace.frames,
        host->loop_trace.committed,
        host->loop_trace.waits[TORIRS_LOOP_WAIT_NONE],
        host->loop_trace.waits[TORIRS_LOOP_WAIT_SLEEP],
        host->loop_trace.waits[TORIRS_LOOP_WAIT_NAP],
        host->loop_trace.naps,
        host->loop_trace.nap_pumps_moved,
        host->loop_trace.slack_calls,
        (double)host->loop_trace.slack_us / 1000.0,
        (unsigned long long)(FrameClockSerial_LogicCycle(&host->app.frame_clock.serial) - host->loop_trace.cycle_start),
        (double)(FrameClockSerial_LogicCycle(&host->app.frame_clock.serial) - host->loop_trace.cycle_start) /
            (double)host->loop_trace.frames,
        app_line);
    {
        uint64_t const start_us = host->loop_trace.start_us;
        memset(&host->loop_trace, 0, sizeof(host->loop_trace));
        host->loop_trace.start_us = start_us;
    }
}

/*
 * The frames that ran with nowhere to put a picture (PlatformWindow_CanPresent
 * false: Android while its activity is stopped or its SurfaceView is being
 * recreated). Called once a frame, before the draw decision spends anything.
 * TORIRS_QUEUE_CONTRACT_TRACE prints, when the surface comes back, how many
 * frames ran without one, how many of them spent the scene's queue as a
 * skipped frame does (all of them, on every lane: platform/surface_plan.h),
 * and the most scene events the queue held: how close the queue came to its
 * cap (TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE), past which td_scene_emit drops
 * events.
 */
void
MainTrace_Surfaceless(
    struct MainHost* host,
    int surfaceless,
    int spent)
{
    assert(host);
    static int frames;
    static int spent_frames;
    static int events_high;
    struct ToriDraw_EventQueue const* events;

    if( !surfaceless )
    {
        if( frames && TaskRunner_ContractTrace() )
            fprintf(stderr,
                    "queue_contract: trace surface back: %d frames ran with no surface, %d of them spent the "
                    "scene's queue, most events queued %d\n",
                    frames, spent_frames, events_high);
        frames = 0;
        spent_frames = 0;
        events_high = 0;
        return;
    }
    frames++;
    if( spent )
        spent_frames++;
    events = ToriDraw_SceneEvents(host->app.scene);
    assert(events);
    if( events->count > events_high )
        events_high = events->count;
}

/*
 * TORIRS_FPS_REPORT=1: frames per second, every two seconds.
 *
 * Not a nicety. A CPU percentage is only comparable between two clients
 * that are drawing at the same rate, and that was assumed rather than
 * checked for a long time -- the Java client turned out to be rendering 31
 * fps against our 50, which invalidated every "% of one core" comparison
 * made against it. It also decides whether an ablation is readable at all:
 * a client that is missing its frame cap absorbs a deleted phase as frame
 * time instead of as CPU, and the arm then shows no saving at all.
 *
 * So every measured arm should be able to state its own frame rate.
 */
void
MainTrace_FpsReport(struct MainFrame const* f)
{
    assert(f);
    {
        static int report = -1;
        static uint64_t win_start_ms;
        static int win_frames;

        if( report < 0 )
            report = getenv("TORIRS_FPS_REPORT") ? 1 : 0;
        if( report )
        {
            uint64_t now_ms = PlatformWindow_Ticks64();
            if( win_start_ms == 0 )
                win_start_ms = now_ms;
            /*
             * Frames PRESENTED, not iterations run.
             *
             * These were the same number until the loop learned to skip a
             * draw -- once while the frame queue is draining, and again
             * when the pacer steps the draw budget down on a machine that
             * cannot hold the rate. Counting iterations after that reports a
             * frame rate nobody is looking at: the loop can spin at 49/s
             * while the screen updates 30 times, and the fps line would say
             * 49.
             *
             * That matters more than a cosmetic mislabel, because this number
             * is what says whether two clients are comparable at all -- the
             * whole reason it exists (see above). A draw rate inflated by
             * skipped presents would put the comparison back exactly where
             * that comment says it was.
             */
            if( f->app_redraw )
                win_frames++;
            if( now_ms - win_start_ms >= 2000 )
            {
                TORIRS_REPORT(
                    "[fps] %.1f\n", (double)win_frames * 1000.0 / (double)(now_ms - win_start_ms));
                win_start_ms = now_ms;
                win_frames = 0;
            }
        }
    }
}

