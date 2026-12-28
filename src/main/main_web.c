#include "telemetry/telemetry.h"
#include "main/main_internal.h"

/* --- the browser's side of the client ------------------------------------
 *
 * Everything the page calls (EMSCRIPTEN_KEEPALIVE, web/torirs_host.js) and
 * everything the client asks of the page (EM_JS). The frame loop itself is
 * MainFrame_Step(); the browser calls it through MainWeb_Tick once per
 * animation frame, where native spins it in main().
 *
 * The exports are called with no context, so they name main_host; nothing
 * else in this file does.
 */
#if defined(TORIRS_PLATFORM_WEB)
/* Is the page hidden? EM_JS rather than EM_ASM: the latter is rejected in
 * `-std=c*` modes, and this file is built as C11. */
// clang-format off
EM_JS(
    int,
    web_document_hidden,
    (void),
    { return (typeof document !== 'undefined' && document.hidden) ? 1 : 0; });
// clang-format on

/* Tell whoever embedded this page that the module will take commands now.
 *
 * An embedder can see the iframe load and the canvas appear well before the
 * runtime is far enough in to accept a cmdbus frame, and a harness that guesses
 * at that gap guesses wrong. Called once, where the loop begins: the exports
 * exist, the ring exists, and anything pushed from here on drains on the next
 * iteration. A page with no such hook is the ordinary case and costs the call.
 */
// clang-format off
EM_JS(
    void,
    web_announce_ready,
    (void),
    {
        if( typeof window !== 'undefined' && typeof window.torirsAnnounceReady === 'function' )
            window.torirsAnnounceReady();
    });
// clang-format on
#endif

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The host's way in: a batch of cmdbus frames, straight from the page.
 *
 * The client is embedded — a dev tool, an editor, a test page — and the host
 * wants to say "open interface 600" or "set varp 300", which no synthesised
 * click expresses. The TORIRS_SIM_* harnesses answer that natively but are read
 * once before the loop, and several call App_BootWait, which spins on
 * TaskRunner_Step and never returns against this lane's asynchronous IO. So the
 * seam has to be the thing that is already drained once per iteration.
 *
 * The wire is src/web/torirs_channel.js's, which is cmdring.h's, which is the
 * record-file format: [u32 type][u16 length][payload], little-endian, several
 * concatenated. A host-driven session therefore records and replays like any
 * other, with its commands at the frames the input around them landed on.
 *
 * VALIDATED, NOT ASSERTED. Everywhere else in this file a malformed frame would
 * be a bug in our own producer and would assert. These bytes are written by a
 * separate implementation in another language, and OPT=1 compiles asserts out
 * anyway (src/makefile's -DNDEBUG note), so a truncated batch has to be caught
 * here or it walks the heap. Refusing is not a silent failure: it returns the
 * count accepted and says what it rejected.
 *
 * Returns frames accepted, or -1 if the batch was malformed (frames before the
 * bad header are still accepted — the ring took them and the drain will run
 * them). A full ring also stops the walk; the count says how far it got.
 */
EMSCRIPTEN_KEEPALIVE int
torirs_cmdbus_push_bytes(
    const uint8_t* data,
    int length)
{
    struct MainHost* host = main_host;
    /* cmdring.h's header, restated as offsets rather than as the struct,
     * because what crosses is a byte layout and reading it as one is what makes
     * the two implementations agree. */
    enum
    {
        HEADER_BYTES = 6
    };
    int offset = 0;
    int accepted = 0;

    /* null-sentinel: called from JavaScript */
    if( !data || length < 0 )
    {
        fprintf(stderr, "cmdbus: push_bytes given no batch\n");
        return -1;
    }

    while( offset < length )
    {
        uint32_t type;
        uint32_t payload_length;

        if( length - offset < HEADER_BYTES )
        {
            fprintf(
                stderr,
                "cmdbus: push_bytes truncated header at %d of %d, %d frames in\n",
                offset,
                length,
                accepted);
            return -1;
        }
        type = (uint32_t)data[offset] | ((uint32_t)data[offset + 1] << 8) |
               ((uint32_t)data[offset + 2] << 16) | ((uint32_t)data[offset + 3] << 24);
        payload_length = (uint32_t)data[offset + 4] | ((uint32_t)data[offset + 5] << 8);
        offset += HEADER_BYTES;

        if( payload_length > TORIRS_CMD_MAX_PAYLOAD ||
            payload_length > (uint32_t)(length - offset) )
        {
            fprintf(
                stderr,
                "cmdbus: push_bytes frame type %u claims %u bytes, %d remain\n",
                type,
                payload_length,
                length - offset);
            return -1;
        }

        if( !CmdBus_Push(&host->bus, type, data + offset, (uint16_t)payload_length) )
        {
            /* The ring is full. Not an error in the batch: the host is ahead of
             * the frame loop, and the frames it already gave us will drain. */
            fprintf(stderr, "cmdbus: push_bytes ring full, %d of the batch accepted\n", accepted);
            return accepted;
        }
        offset += (int)payload_length;
        accepted++;
    }
    return accepted;
}

/*
 * A phone's soft keyboard, from the page (index.html, torirsSoftKeyboard):
 * what was typed into its hidden field, onto the command bus as the frames a
 * hardware keyboard's events make (the SDL_TEXTINPUT and SDL_KEYDOWN/UP arms of
 * platform_sdl2.c), so typing on a phone records and replays like any other.
 *
 * Here and not in the page because the frames carry the client's own key
 * numbering (TORIRSK_*, the OSRS key map), which a second copy in JavaScript
 * would let drift.
 */
EMSCRIPTEN_KEEPALIVE void
torirs_web_text_input(char const* text)
{
    struct MainHost* host = main_host;
    unsigned char const* scan = (unsigned char const*)text;

    assert(text);
    while( *scan )
    {
        int codepoint = *scan;
        int len = 1;

        if( (*scan & 0xE0) == 0xC0 && (scan[1] & 0xC0) == 0x80 )
        {
            codepoint = ((scan[0] & 0x1F) << 6) | (scan[1] & 0x3F);
            len = 2;
        }
        else if( (*scan & 0xF0) == 0xE0 )
            len = 3;
        else if( (*scan & 0xF8) == 0xF0 )
            len = 4;
        /* Latin-1 only, as the TEXTINPUT arm clamps: RS fonts have no
         * glyphs beyond it. */
        if( len <= 2 && codepoint >= 32 && codepoint <= 255 )
            CmdBus_PushKeyEvent(&host->bus, -1, codepoint, 0);
        while( len-- > 0 && *scan )
            scan++;
    }
}

/* An editing key from the page's field, pressed and released: 0 Backspace,
 * 1 Enter. */
EMSCRIPTEN_KEEPALIVE void
torirs_web_key(int which)
{
    struct MainHost* host = main_host;
    int const key = which == 1 ? TORIRSK_RETURN : TORIRSK_BACKSPACE;
    int const osrs = LibToriRS_OsrsKeyFromVk(which == 1 ? TORIRS_VK_ENTER : TORIRS_VK_BACKSPACE);

    assert(which == 0 || which == 1);
    CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)key);
    if( osrs >= 0 )
    {
        CmdBus_PushOsrsKey(&host->bus, osrs, 1, 1);
        CmdBus_PushKeyEvent(&host->bus, osrs, 0, 0);
    }
    CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)key);
    if( osrs >= 0 )
        CmdBus_PushOsrsKey(&host->bus, osrs, 0, 0);
}
#endif

#if defined(__EMSCRIPTEN__)
/*
 * May the platform step the runner between frames?
 *
 * Set the moment the frame loop is handed to the browser and cleared when it
 * ends, so a pump can never run against an App that is still being built or
 * has been torn down. Everything before the loop is main() running to
 * completion on one JavaScript task, which nothing can interleave with.
 */
int web_pump_armed;

/*
 * The executor's landed hook: reads have been answered, step whatever they
 * unblocked NOW rather than on the next animation frame.
 *
 * Called from platform_web_io.js (TORIRS_WEB_IO.pumpNow) on a MessageChannel
 * task it posts after answering a batch -- a macrotask, so it runs after
 * every promise continuation of the turn that delivered the bytes and never
 * from inside a C call. A 4 ms setTimeout clamp, which is what the boot's
 * settimeout(0) pacing degrades to once nested, is exactly the latency this
 * exists to remove: a task chain that asks for one group at a time paid it
 * per link.
 *
 * What it steps is App_PumpAsync's between-frames pump, and that is the
 * frame contract's (app_work.h): the parallel queue drained to a standstill, the
 * continuations that waited for it, the main queue's head -- a packet, a mount,
 * the boot -- unless it asked for a frame that has not been shown yet, which it
 * then waits for; then the deferred tasks whose own reads landed take their
 * step, as the frame's ledger allows (app_deferred_step_landed). Never the
 * scripts' settle, which is the next turn's, never the packet
 * pump (no packet is popped here), never a deferred pump, never a frame
 * published: those are MainFrame_Step's.
 *
 * Returns 1 when it stepped anything, 0 when it was not armed.
 */
EMSCRIPTEN_KEEPALIVE int
torirs_web_io_pump(void)
{
    struct MainHost* host = main_host;
    if( !web_pump_armed )
        return 0;
    App_PumpAsync(&host->app, 0);
    return 1;
}

#if defined(TORIRS_PLATFORM_WEB)
/* Loop restarts MainWeb_VisibilityChanged made (the contract trace's count). */
static int web_hidden_restarts;

/*
 * The tab was hidden: keep the loop running, on a timer.
 *
 * MainFrame_Step paces a hidden tab with settimeout(50) (the pacing block:
 * "keep the socket drained, don't draw"), but it can only choose that from
 * inside a frame, and a tab hidden while the loop is on requestAnimationFrame
 * has no next frame: the browser never fires the callback it has already
 * registered. Measured (pf_web_run, 2026-11-19, headless Chrome, window
 * minimized): every runner's pass count stood still for the whole 40 s hide
 * -- no packet popped, no parallel or background step, nothing drained from
 * the socket -- and on return the link watch dropped the session (its stall
 * detector then; the hidden time is now PlatformWindow_AsleepMs, and coming
 * back asks the server rather than dropping) and the client came back through
 * GAMERECONNECT and a full rebuild.
 *
 * So the switch is made here, on the visibilitychange event, which a hidden
 * tab still gets: the timing goes to settimeout(50) and the loop is paused and
 * resumed, which retires the rAF callback that will not fire (a resumed loop
 * is a new loop id, so the old callback returns at once if the tab comes back
 * before the timer) and schedules the timer's. From then on each frame runs
 * App_RunOnce whole -- the logic ticks and their packets on the main queue,
 * the parallel queue drained, the sliced work -- and is not drawn
 * (main_hidden_skip_draw). The browser clamps a hidden tab's timers (about
 * 1 Hz), which still outpaces the 600 ms server tick's needs, and the
 * between-frames pump keeps taking reads as they land. When the tab is shown
 * again the next timer frame finds it visible and goes back to rAF itself.
 * An event that finds the loop already on a timer changes nothing: timers
 * keep firing for a hidden tab.
 */
EM_BOOL
MainWeb_VisibilityChanged(
    int event_type,
    EmscriptenVisibilityChangeEvent const* event,
    void* user)
{
    struct MainHost* host = main_host;
    (void)event_type;
    (void)user;
    assert(event);
    if( !web_pump_armed || !event->hidden )
        return EM_FALSE;
    /* A phone may end a hidden tab without another word: a setting changed in the last
     * half second is written now, as when the page goes (torirs_web_save_pending). */
    App_SavePending(&host->app);
    if( host->pacing.paced_mode != EM_TIMING_RAF )
        return EM_FALSE;
    host->pacing.paced_mode = EM_TIMING_SETTIMEOUT;
    host->pacing.paced_value = 50;
    /* The next callback is a timer's: its period is not a vsync. */
    host->pacing.prev_paced_mode = EM_TIMING_SETTIMEOUT;
    emscripten_set_main_loop_timing(EM_TIMING_SETTIMEOUT, 50);
    emscripten_pause_main_loop();
    emscripten_resume_main_loop();
    web_hidden_restarts++;
    if( TaskRunner_ContractTrace() )
        TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace web tab hidden: loop moved from raf to settimeout(50) (restart %d)\n",
                web_hidden_restarts);
    return EM_FALSE;
}
#endif

#if defined(TORIRS_PLATFORM_WEB)
/* The page is going, closed or for another one: what is waiting to be saved is written
 * now (web/torirs_idb.js: where a write still counts then). */
EMSCRIPTEN_KEEPALIVE void
torirs_web_save_pending(void)
{
    struct MainHost* host = main_host;
    if( web_pump_armed )
        App_SavePending(&host->app);
}
#endif

/*
 * The replay's controls, for the page that embeds a replaying client
 * (rsprox-index's replay view). Both answer 0 / NULL until the transport
 * exists, which is a boot that has not got that far yet rather than a
 * mistake: the page polls from its first frame.
 */
EMSCRIPTEN_KEEPALIVE int
torirs_replay_set_unlocked(int unlocked)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    NetTransport_ReplaySetUnlocked(host->sock, unlocked);
    return 1;
}

/* The locked pace in thousandths of real time (the page's speed select: 1000,
 * 1500, 2000, 4000); unlocking is torirs_replay_set_unlocked. 0 for a value
 * out of range. */
EMSCRIPTEN_KEEPALIVE int
torirs_replay_set_speed(int speed_milli)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    if( speed_milli < NET_TRANSPORT_REPLAY_SPEED_MIN || speed_milli > NET_TRANSPORT_REPLAY_SPEED_MAX )
        return 0;
    NetTransport_ReplaySetSpeed(host->sock, speed_milli);
    return 1;
}

/*
 * The scrubber (replay/replay_scrub.h, the page's seek / step / hold / run).
 * Each answers 1 when the transport took it. A seek from a client the
 * recording's end logged out logs it back in (MainReplay_Relogin).
 */
EMSCRIPTEN_KEEPALIVE int
torirs_replay_seek(int tick)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    NetTransport_ReplaySeek(host->sock, tick);
    MainReplay_Relogin(host);
    return 1;
}

EMSCRIPTEN_KEEPALIVE int
torirs_replay_step(int ticks)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    NetTransport_ReplayStep(host->sock, ticks);
    MainReplay_Relogin(host);
    return 1;
}

EMSCRIPTEN_KEEPALIVE int
torirs_replay_hold(void)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    NetTransport_ReplayHold(host->sock);
    return 1;
}

EMSCRIPTEN_KEEPALIVE int
torirs_replay_run(void)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return 0;
    NetTransport_ReplayRun(host->sock);
    return 1;
}

/* {"phase","tick","ticks","clock_ms","duration_ms","unlocked","speed","waiting_map",
 * "revision","world","sessions","held","seeking","seek_target","seek_from",
 * "seek_phase","timestamp_ms"}, malloc'd; the page frees it with _free. */
EMSCRIPTEN_KEEPALIVE char*
torirs_replay_status_json(void)
{
    struct MainHost* host = main_host;
    struct NetTransportReplayStatus st;
    char* json;
    int const cap = 512;

    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return NULL;
    NetTransport_ReplayGetStatus(host->sock, &st);
    /* torimem-bare: the JSON goes to the web page, which frees it with _free */
    json = malloc((size_t)cap);
    assert(json);
    snprintf(json, (size_t)cap,
             "{\"phase\":\"%s\",\"tick\":%d,\"ticks\":%d,\"clock_ms\":%llu,"
             "\"duration_ms\":%llu,\"unlocked\":%d,\"speed\":%d,\"waiting_map\":%d,\"revision\":%d,"
             "\"world\":%d,\"sessions\":%d,\"held\":%d,\"seeking\":%d,\"seek_target\":%d,"
             "\"seek_from\":%d,\"seek_phase\":\"%s\",\"timestamp_ms\":%lld}",
             st.phase, st.tick, st.tick_count, st.clock_ms, st.duration_ms, st.unlocked,
             st.speed_milli, st.waiting_map, st.revision, st.world, st.sessions, st.held, st.seeking,
             st.seek_target, st.seek_from, st.seek_phase, st.timestamp_ms);
    return json;
}

/* The page's timeline() object (replay/replay_timeline.h), malloc'd; the page
 * parses it once and frees it with _free. */
EMSCRIPTEN_KEEPALIVE char*
torirs_replay_timeline_json(void)
{
    struct MainHost* host = main_host;
    if( !host->sock || !NetTransport_IsReplay(host->sock) )
        return NULL;
    return NetTransport_ReplayTimelineJson(host->sock);
}

/* The boot marks and both runners' counters as JSON, malloc'd; the page
 * frees it with _free. See boot_telemetry.h. */
EMSCRIPTEN_KEEPALIVE char*
torirs_telemetry_json(void)
{
    struct MainHost* host = main_host;
    return ToriRS_BootTelemetry_Json(&host->app.frame_runner, &host->app.packet_runner);
}

/* Where the heap is: ToriMem's group tree, five levels deep, groups of 1 MB
 * and more, as JSON (ToriMem_TreeJson). The black box
 * (src/web/torirs_telemetry.js) takes one after the heap grows and after a
 * world build, so a tab that later runs out of memory says what held it.
 * malloc'd; the page frees it with _free. */
EMSCRIPTEN_KEEPALIVE char*
torirs_mem_tree_json(void)
{
    return ToriMem_TreeJson(5, 1024 * 1024);
}

/* The page asks for a renderer: 0 is the launch's own, otherwise enum
 * ToriRS_RendererKind + 1 -- the value Client Settings stores, under the same
 * two refusals (app_plugin_display_setting_set): one this lane does not
 * offer is refused. The switch happens at the next frame boundary
 * (MainRenderer_FollowRequest). 1: asked. For the page's own recovery, and for
 * driving a switch from a browser test.
 *
 * Held apart from the store (renderer_page_request), not written into it as
 * the player's pick: preferences load a few seconds into a boot and replace
 * the store, so a renderer failure early in a boot switched to software and
 * then straight back to the saved pick's GPU renderer -- reported as a pick,
 * which cleared the page's failure note (the owner's rule: software until
 * the PLAYER asks for the renderer again). */
EMSCRIPTEN_KEEPALIVE int
torirs_web_renderer_request(int value)
{
    struct MainHost* host = main_host;
    if( host->app.host.renderer_active < 0 || value < RS_CS2_RENDERER_LAUNCH_DEFAULT ||
        value > RS_CS2_RENDERER_MAX )
        return 0;
    if( value != RS_CS2_RENDERER_LAUNCH_DEFAULT &&
        !(host->app.host.renderer_available & (1u << (unsigned)(value - 1))) )
        return 0;
    host->app.host.renderer_page_request = value;
    return 1;
}

/* Bytes malloc has handed out and not had back, its own headers included.
 * The heap's size less this is what is free INSIDE it: the measure of how
 * much of a grown heap is holes. Walks the allocator's chunks, so the page
 * asks at most once every few seconds. */
EMSCRIPTEN_KEEPALIVE double
torirs_heap_in_use(void)
{
    struct mallinfo const info = mallinfo();
    return (double)(unsigned)info.uordblks;
}

/* The most the heap's allocator has ever taken from the heap (dlmalloc's
 * max_footprint, which mallinfo reports as usmblks): the high-water mark of a
 * boot, world builds included, that a snapshot taken between frames cannot
 * see. Holes count, because they are pages the device had to hold. */
EMSCRIPTEN_KEEPALIVE double
torirs_heap_peak(void)
{
    struct mallinfo const info = mallinfo();
    return (double)(unsigned)info.usmblks;
}

/* The two numbers above from ONE walk. mallinfo() visits every chunk the
 * allocator holds (10-16 ms on a 400 MB heap), so a page that wants both asks
 * here once and reads the peak of that same walk from
 * torirs_heap_peak_measured(), instead of walking twice in one frame. */
static double s_heap_peak_measured = -1.0;

EMSCRIPTEN_KEEPALIVE double
torirs_heap_measure(void)
{
    struct mallinfo const info = mallinfo();
    s_heap_peak_measured = (double)(unsigned)info.usmblks;
    return (double)(unsigned)info.uordblks;
}

EMSCRIPTEN_KEEPALIVE double
torirs_heap_peak_measured(void)
{
    assert(s_heap_peak_measured >= 0.0);
    return s_heap_peak_measured;
}

/* The browser owns the frame clock, so the loop is inverted: instead of the
 * client calling the platform once per iteration, the platform calls the
 * client. Same step function either way. `arg` is main_host, handed to
 * emscripten_set_main_loop_arg by main(). */
void
MainWeb_Tick(void* arg)
{
    struct MainHost* host = (struct MainHost*)arg;
    assert(host);
    if( MainFrame_Step(host) )
        return;
    web_pump_armed = 0;
    emscripten_cancel_main_loop();
    MainTeardown_FrameLoop(host);
    MainTeardown_Shutdown(host, &host->app);
}
#endif

