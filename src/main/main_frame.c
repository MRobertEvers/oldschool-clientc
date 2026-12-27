#include "telemetry/telemetry.h"
#include "main/main_internal.h"

#include "core/trspk_bake.h"

/**
 * @brief Frame at which EIP sampling begins; see the call site for why.
 *
 * Read once and cached. This sits on the per-frame path, and the whole point
 * of the sampler is that it does not perturb what it measures -- a getenv per
 * frame would be a small lie told nine hundred times.
 */
static long
eip_sample_warmup_frames(void)
{
    static long warmup = -1;
    const char* v;

    if( warmup >= 0 )
        return warmup;
    v = getenv("TORIDRAW_EIP_SAMPLE_WARMUP");
    warmup = v ? atol(v) : 100;
    if( warmup < 1 )
        warmup = 1;
    return warmup;
}
/*
 * TORIRS_BOOT_STATS: the loading screen as it is shown, one line each time
 * the bar's position or caption changes on a boot frame -- the check that the
 * boot, now on the main queue, still shows its progress frame by frame.
 */
static void
main_boot_bar_report(struct MainHost* host, int committed)
{
    assert(host);
    static int last_percent = -2;
    static char last_caption[96];
    int font = -1;
    int percent;
    char const* caption;

    if( !host->harness.boot_stats || !RS_ClientPhase_Booting(&host->app.phase) )
        return;
    percent = App_BootBarPercent(&host->app);
    caption = App_BootBarCaption(&host->app, &font);
    if( percent == last_percent && strcmp(caption ? caption : "", last_caption) == 0 )
        return;
    last_percent = percent;
    snprintf(last_caption, sizeof(last_caption), "%s", caption ? caption : "");
    TORIRS_ERR(
        "boot bar: frame %d committed=%d percent=%d caption='%s'\n",
        BootPumpStats_BootFrames(&host->app.pump_stats),
        committed,
        percent,
        last_caption);
}

/*
 * May this frame go undrawn because nobody can see it? Only on the web lane,
 * only while the document is hidden, and only where a frame that is not drawn
 * still spends what the draw would have: Soft3D (ToriDraw_SceneFrameEnd, as a
 * render-skipped frame does) and every GPU lane, which is handed the scene's
 * load events without a draw (MainRenderer_LearnHeldFrame) -- WebGL2 and WebGL1
 * here. A lane without such a path would keep drawing -- at the hidden timer's
 * rate -- rather than let its scene events pile up against the queue's cap. A content test's
 * forced draw is always drawn. TORIRS_QUEUE_CONTRACT_TRACE prints how many
 * frames ran hidden, and how many of them were drawn, when the tab is shown.
 */
static int
main_hidden_skip_draw(
    struct MainHost* host,
    int content_draw,
    int retained)
{
    assert(host);
    (void)host; /* read only on some lanes */
#if defined(TORIRS_PLATFORM_WEB)
    static int hidden_frames;
    static int hidden_drawn;
    int const hidden = web_document_hidden();
    int skip;

    LongFrame_NoteHidden(hidden);

    if( !hidden )
    {
        if( hidden_frames && TaskRunner_ContractTrace() )
            TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace web tab shown: %d frames ran while hidden, %d of them drawn\n",
                    hidden_frames, hidden_drawn);
        hidden_frames = 0;
        hidden_drawn = 0;
        return 0;
    }
    skip = !content_draw && (!retained || MainRenderer_CanLearnHeldFrame(host));
    hidden_frames++;
    if( !skip )
        hidden_drawn++;
    return skip;
#else
    (void)content_draw;
    (void)retained;
    return 0;
#endif
}


static int
frame_input(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
    if( host->cmd_replay )
    {
        uint64_t recorded_ms = 0;
        struct GameClockFrame frame;

        if( !CmdReplay_PumpFrame(host->cmd_replay, &host->bus, &recorded_ms) )
            return 0; /* recording exhausted */
        /* A recording carries its own clock (GAME_CLOCK_RECORDED) and is not
         * paced at all (the wait below is skipped for `replay`). Feeding
         * those timestamps to a rate estimator would have it measure the
         * recording rather than the machine, and would make replay depend on
         * which pacer was selected. */
        GameClock_SetRecordedNow(&host->clock, recorded_ms);
        frame = GameClock_BeginFrame(&host->clock, PlatformWindow_Ticks64()); /* wall-clock: the game clock's input */
        f->now = frame.frame_ms;
        f->logic_now = frame.game_ms;
    }
    else
    {
        uint64_t const wall_ms = PlatformWindow_Ticks64(); /* wall-clock: the game clock's input */
        struct GameClockFrame frame;

        /* An RSProx replay's speed, unlock and seek pace are its transport's:
         * followed before the clock decides the frame, so the source in force
         * is decided once, by the clock (docs/archive/2026-12/GAME_CLOCK.md). */
        if( host->sock && host->rsprox_replay.path )
            MainReplay_Frame(host);
        /* A content test keeps its own virtual clock (GAME_CLOCK_VIRTUAL),
         * and sets the clock's hold. Every other run gives the clock the
         * pacer's estimate of the wall: this is the sample point the
         * GameShell pacer's ten-iteration ring is built on, once per
         * iteration before any frame work. The clock reads it only under
         * WALL; a frame-locked run's time is its cycles'. */
        if( ContentTest_Enabled() )
            GameClock_SetVirtualNow(&host->clock, ContentTest_Begin(&host->app, host->sock, &host->bus, &host->clock, wall_ms));
        else
            GameClock_SetPacedNow(&host->clock, ToriRS_Pacer_BeginFrame(&host->pacing.frame_pacer, wall_ms));
        /* How long the platform has put the client away (asleep, hidden):
         * the link watch's sign that a session came back from sleep. */
        GameClock_SetAsleepTotal(&host->clock, PlatformWindow_AsleepMs());
        frame = GameClock_BeginFrame(&host->clock, wall_ms);
        f->now = frame.frame_ms;
        f->logic_now = frame.game_ms;
        /* A WATCHED client (TORIRS_DRIVE_ON_DEMAND=1, raid seam23): the
         * driver gets the two handles ContentTest_Begin hands a test run's
         * driver, and its frame boundary, here -- outside every plugin
         * callback. Its world's clock is the game clock's watched rule
         * (GameClock_SetWorldWatched), handed over before the poll below.
         * Without the knob nothing below runs. */
        if( PluginDrive_OnDemand() )
        {
            if( !ContentTest_Enabled() )
                PluginDrive_OnDemandHandOver(host->sock ? NetTransport_EmbedServer(host->sock) : NULL, &host->bus);
            PluginDrive_FrameBoundary();
        }
        CmdBus_PushFrame(&host->bus, f->now);
        /*
         * Before the poll, so the fingers this drain interprets are
         * measured against the viewport the LAST frame actually drew.
         * Publishing it after would test a touch against a box that
         * does not exist on screen yet.
         *
         * And only while a world desc actually survived that walk:
         * world_views.emit_desc is not cleared when the world goes away, so a
         * login screen or a full-screen world map would otherwise hand
         * the camera gesture a box that is no longer on the canvas --
         * every other reader of the desc guards it the same way.
         */
        /* With the map editor open a one-finger drag is the armed
         * tool's, never the camera's (App_EditorOwnsTouch). */
        int const touch_world = host->app.world_views.emit_valid && !App_EditorOwnsTouch(&host->app);
        PlatformWindow_SetTouchViewport(
            host->platform,
            touch_world ? host->app.world_views.emit_desc.x : 0,
            touch_world ? host->app.world_views.emit_desc.y : 0,
            touch_world ? host->app.world_views.emit_desc.w : 0,
            touch_world ? host->app.world_views.emit_desc.h : 0);
        /* And two fingers are the editor's gesture frames (the World
         * camera, a GRAPH, a list), not the game's wheel notches and
         * arrow keys, which would pan and turn the World at once --
         * while the free camera is the World's. The follow camera
         * online keeps the notches and keys that turn it. */
        PlatformWindow_SetTouchGestureFrames(host->platform, App_EditorOwnsGestureFrames(&host->app));
        /* The map editor's grab pan (Space, or Option+Cmd under the
         * Unity scheme) shows the move cursor while armed or dragging. */
        PlatformWindow_SetCursor(host->platform, App_WantsPanCursor(&host->app) ? PLATFORM_CURSOR_PAN : PLATFORM_CURSOR_ARROW);
        PlatformWindow_PollCommands(host->platform, &host->bus);
        /* The editor's layout file remembers the window's box: told
         * every frame (a cached pair of SDL reads), written only when
         * it settles (app_map_editor_layout_tick). */
        if( App_MapEditorKeepsWindowBox(&host->app) )
        {
            int wx;
            int wy;
            int ww;
            int wh;
            if( PlatformWindow_WindowBox(host->platform, &wx, &wy, &ww, &wh) )
                App_MapEditorSetWindowBox(&host->app, wx, wy, ww, wh);
        }
        if( host->sock )
        {
            /* The world's clock, the game clock's decision alone, handed
             * over before the poll that may tick it. */
            if( host->rsprox_replay.path )
                NetTransport_ReplayClock(host->sock, GameClock_WorldMs(&host->clock));
            else if( NetTransport_IsEmbed(host->sock) )
            {
                /* A frame-locked client's world dates itself by its ticks
                 * (net_transport_embed.c). */
                NetTransport_EmbedClientFrameLocked(host->sock, GameClock_FrameLocked(&host->clock));
                NetTransport_WorldClock(host->sock, GameClock_World(&host->clock));
            }
            NetTransport_Poll(host->sock, host->app.net, &host->bus);
        }

        MainSim_Inject(host);
    }
    return 1;
}

static int
frame_services(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
#if !defined(TORIRS_PLATFORM_WEB)
    if( host->executor_cfg.js5_enabled &&
        PlatformXIO_Js5Pump(host->app.frame_runner.px, PlatformWindow_Ticks64()) < 0 ) /* wall-clock: the JS5 pump's deadline */
    {
        TORIRS_ERR(
            "torirs: JS5 cache producer stopped (error=%d)\n",
            (int)PlatformXIO_Js5LastError(host->app.frame_runner.px));
        return 0;
    }
#endif

    /* The agent control server's frame: requests answered, and the input its
     * verbs inject pushed on the bus BEFORE this iteration's drain, where the
     * window's own events and the TORIRS_SIM_* levers are, so a click lands
     * in this frame's edges. */
    if( host->agent_server )
        AgentServer_Frame(host->agent_server, &host->app, &host->bus, host->platform);

    MainCanvas_ViewSplitSim(host);
    if( host->input_frame_pending )
        LibToriRS_Input_Continue(host->input, f->now);
    else
        LibToriRS_Input_Begin(host->input, f->now);
    App_DrainCommands(&host->app, &host->bus, host->input);
    LibToriRS_Input_End(host->input);
    MainTrace_HotkeyDebugEdges(host->input, host->harness.frame_count);
    return 1;
}

static void
frame_run_app(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
    /* When the screen is next allowed to be redrawn.
     *
     * Only consulted while the frame queue has work and the loop is
     * therefore not sleeping: without it, a loop spinning to drain IO would
     * present every iteration and spend on redraws exactly the time the spin
     * exists to give back. The present-skip that reads it is not native-only,
     * so neither is the deadline. */
    static uint64_t next_draw_ms;
    f->app_redraw = 0;
    if( host->loop_trace.frames == 0 )
        host->loop_trace.cycle_start = FrameClockSerial_LogicCycle(&host->app.frame_clock.serial);
    /* The frame's game time (GameClock_BeginFrame in frame_input). */
    f->app_redraw = App_RunOnce(&host->app, f->logic_now, host->input);
    f->app_committed = f->app_redraw;
    main_boot_bar_report(host, f->app_committed);
    if( host->loop_trace.start_us == 0 )
        host->loop_trace.start_us = PlatformWindow_TicksUs();
    host->loop_trace.frames++;
    if( f->app_committed )
        host->loop_trace.committed++;
    /* Acceptance sessions rasterize explicit checkpoints; logic still runs at 50 Hz. */
    static int checkpoints = -1;
    if( checkpoints < 0 )
        checkpoints = getenv("TORIRS_CONTENT_TEST_CHECKPOINTS") != NULL;
    if( ContentTest_Enabled() && checkpoints )
    {
        int capture_pending = 0;
        capture_pending = PluginScreenshots_Waiting(&host->app.plugin_screenshots) != 0;
        if( !capture_pending )
            f->app_redraw = 0;
    }

    /*
     * While the frame queue has work, this loop stops waiting out the
     * frame cap (see the pacing block at the end) and iterates as fast as
     * the work allows. The SCREEN must not follow it there -- redrawing
     * every iteration would spend on presents exactly the time the spin
     * exists to give back to the IO.
     *
     * So the present keeps the cap even when the loop does not: it is
     * allowed through when its own deadline has passed, and otherwise the
     * frame's work is done without drawing it. A frame with no outstanding
     * IO paces as it always did and reaches this with the deadline already
     * behind it.
     */
    /*
     * Two reasons the present skips a frame the loop just ran, and they
     * share one deadline.
     *
     * The async one is above: a loop spinning to drain IO must not spend
     * the time it saves on redraws.
     *
     * The other is a machine that cannot hold the frame rate. The pacer
     * steps its DRAW budget down when frames stop fitting (pacer.c), and
     * the present has to honour that or the step-down buys nothing -- the
     * loop would draw every iteration exactly as before and the longer
     * wait would never be reached. The world keeps ticking at period_ms
     * either way; only the screen slows down.
     */
    /*
     * And the third: the Display panel's "Limit Framerate" row, which the
     * person chose. It joins the pacer's own budget by taking whichever
     * asks for the longer gap -- a 15 fps cap on a machine already stepped
     * down to 30 is still 15, and a 60 fps cap does not undo a step-down
     * to 30.
     *
     * It caps the SCREEN and nothing else, exactly like the step-down
     * above it: the world still ticks at period_ms, so a capped client
     * plays at the same speed and simply draws less. That is the whole
     * point of the row on a phone, where the draw is the battery.
     */
    /* ONE lever. The configured cap -- revconfig's, or the cache's Limit
     * Framerate row where the profile hands it to CS2 -- is restated on
     * the pacer every frame and folded into the same draw budget its
     * adaptive step-down uses. There is no second cap path here any more:
     * the one there was gated the screen at 15 fps while the pacer, its
     * trace and the FPS readout all reported 50. */
    int draw_period_ms;
    ToriRS_Pacer_SetCapFps(&host->pacing.frame_pacer, App_FrameCapFps(&host->app));
    draw_period_ms = ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer);
    /* Not on a frame-locked client (the content test): its frames are
     * virtual time, and a gate on the WALL clock made which frames were
     * drawn -- and so what a screenshot showed -- depend on how fast the
     * machine ran them (pm-fx3-win P2). Its draws are decided by frame
     * (render skip) alone. */
    if( f->app_redraw && !host->pacing.uncapped && !host->cmd_replay && !GameClock_FrameLocked(&host->clock) &&
        (App_AsyncPending(&host->app) || draw_period_ms > host->pacing.frame_pacer.period_ms) )
    {
        uint64_t const draw_now = PlatformWindow_Ticks64(); /* wall-clock: the draw pace */
        if( draw_now < next_draw_ms )
            f->app_redraw = 0;
        else
        {
            /*
             * The next deadline comes off the LAST one, not off now.
             *
             * A draw can only land on a loop iteration, and iterations are
             * period_ms apart, so `now + budget` always rounds the gap UP
             * to the next iteration: a 15 fps cap (66 ms) drew every 80 ms
             * and measured 13.5 fps on the phone. Advancing the deadline
             * itself lets the error alternate instead of accumulating --
             * 80, 60, 60, 80 -- and the average is the rate that was
             * asked for. A deadline already in the past (the client was
             * busy, or had stopped drawing) resyncs to now rather than
             * trying to catch up with a burst.
             */
            uint64_t const next = next_draw_ms + (uint64_t)draw_period_ms;
            next_draw_ms = next > draw_now ? next : draw_now + (uint64_t)draw_period_ms;
        }
    }
}

/*
 * Nowhere to draw: no draw. The world and the network have already ticked
 * above; what is skipped is App_Render and the present, the whole of the
 * frame's cost on a phone. This is the state a phone-width plugin page
 * puts the client in -- the chrome takes the surface and the game is
 * hidden until it collapses -- and, measured, the client went on painting
 * the hidden world at ~0.6 of a core for as long as the page was up.
 * Retained presents are skipped for the same reason: there is no
 * retained frame to show and no surface to show it on.
 */
static void
frame_draw(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
    /* The retained renderer's bake is the frame step's: under the frame-locked
     * rule when the frames are not the wall clock's, and stepped below on a
     * frame its renderer did not reach (core/trspk_bake.h). */
    trspk_bake_host_frame_begin(GameClock_FrameLocked(&host->clock) != 0);
    f->surfaceless = !PlatformWindow_CanPresent(host->platform);
    if( f->surfaceless )
        f->app_redraw = 0;
    /*
     * An input frame App_RunOnce did not consume is held over to the next
     * iteration (LibToriRS_Input_Continue) instead of being started fresh, so a
     * settlement wait cannot swallow the click that arrived during it.
     *
     * BOOTING is deliberately outside that: it returns before interaction too,
     * but it is a loading screen, and a click aimed at a screen that is gone by
     * the time the client can act on it is better dropped than replayed.
     *
     * A press whose release has not happened yet is not that. It is a gesture
     * still in progress -- the finger or the button is down NOW -- and dropping
     * its press edge does not drop the click, it splits it: `mouse_button_held`
     * survives Begin(), so the release still arrives as a click, only with
     * nothing pressed under it. The tree answers `clicked=-1` and the release
     * falls through to the world as a walk-here. Measured on the boot: the same
     * press-and-release on the same login toggle resolves to the component when
     * the press lands after READY and to nothing when it lands one frame
     * earlier.
     */
    host->input_frame_pending =
        !App_InputFrameConsumed(&host->app) &&
        (RS_ClientPhase_Ready(&host->app.phase) || LibToriRS_Input_IsMouseHeld(host->input, TORIRSM_LEFT) ||
         LibToriRS_Input_IsMouseHeld(host->input, TORIRSM_MIDDLE) ||
         LibToriRS_Input_IsMouseHeld(host->input, TORIRSM_RIGHT));
    /* TORIRS_SWAP_DEBUG=1: how many of the last 300 loop iterations actually
     * re-rendered, beside the present cadence the platform prints. A screen
     * that updates less often than the loop runs is one of these two numbers
     * being low, and they name different culprits. */
    {
        static int debug_frames = 0;
        static int debug_rendered = 0;
        static uint64_t debug_work_us = 0;
        static int debug_work_frames = 0;
        /* Telemetry's draw_summary source (alias TORIRS_SWAP_DEBUG). */
        if( TORI_TELEM_ON(DRAW_SUMMARY) )
        {
            debug_rendered += f->app_redraw ? 1 : 0;
            {
                /* Zero on a host that never called App_NoteFrameTime; such a
                 * frame is left out of the mean rather than counted as free. */
                uint64_t work = App_LastFrameUs(&host->app);
                if( work )
                {
                    debug_work_us += work;
                    debug_work_frames++;
                }
            }
            if( ++debug_frames == 300 )
            {
                /*
                 * WORK, not cadence. Under a cap the wall time between two of
                 * these lines is the cap and says nothing about the renderer;
                 * what a capped run can still compare is how much of the
                 * budget each frame spent. This is the same number the
                 * developer overlay draws as "Frame" -- App_NoteFrameTime
                 * closes it before the pacing sleep -- summed here so a run
                 * needs no screenshot to be read, and reading it needs no adb
                 * command that would perturb what it measures.
                 */
                TORI_TELEM_LINE(DRAW_SUMMARY,
                    "draw: %d of %d loop iterations re-rendered "
                    "(cap %d fps, draw period %d ms, async %d) work mean %.2f ms "
                    "over %d frames\n",
                    debug_rendered,
                    debug_frames,
                    App_FrameCapFps(&host->app),
                    ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer),
                    App_AsyncPending(&host->app) ? 1 : 0,
                    debug_work_frames ? (double)debug_work_us / debug_work_frames / 1000.0 : 0.0,
                    debug_work_frames);
                debug_frames = 0;
                debug_rendered = 0;
                debug_work_us = 0;
                debug_work_frames = 0;
            }
        }
    }
    {
        /* Last word on the draw: render skip (App::render_skip) keeps only
         * the frames something must see -- a capture, a pickset read, a
         * forced content-test draw -- and is a pass-through while off. */
        int const content_draw = ContentTest_DrawRequested(&host->app);
        if( content_draw )
            f->app_redraw = 1;
        /* Only the software lane can skip. A retained (GPU) renderer learns
         * the scene from the load events the draw drains, and a skipped
         * frame would leave them to pile up against the queue's cap and be
         * dropped; Soft3D reads the scene directly, so the skipped frame's
         * own ToriDraw_SceneFrameEnd below is all it is owed. A replay seek's
         * held frame is the exception where the renderer can be handed its
         * events without a frame (MainRenderer_LearnHeldFrame): it is not
         * drawn on that lane either. */
        int const retained = !MainRenderer_IsSoftware(host->renderer.active);

        f->hidden_skip = main_hidden_skip_draw(host, content_draw, retained);
        f->held_learns = (RenderSkip_Held(&host->app.render_skip) || f->hidden_skip) && retained && MainRenderer_CanLearnHeldFrame(host);
        f->app_redraw = App_RenderSkipFrame(&host->app, f->app_redraw, content_draw || (retained && !f->held_learns));
        if( f->hidden_skip )
            f->app_redraw = 0;
        /*
         * No surface: nothing is drawn, and the scene's load-event queue and
         * the models held for this frame's poses are spent
         * (ToriDraw_SceneFrameEnd below), exactly as a skipped frame does, on
         * every lane. Without it nothing spent them until a surface returned:
         * the queue filled to its cap and every event after it was dropped --
         * among them the sound loads audio reads from it on the tick. A
         * retained lane (GLES2/GLES3) learns the scene only from those
         * events, so it is re-baked when the surface comes back, before it
         * draws (platform/surface_plan.h, MainRenderer_Rebake).
         */
        /* Read before the frame's decision, which restarts the count. */
        int const frames_without = host->renderer.surface_plan.frames_without;
        struct ToriRS_SurfaceFrame const surface_frame =
            ToriRS_SurfacePlan_Frame(&host->renderer.surface_plan, !f->surfaceless, retained, f->app_redraw);

        if( !surface_frame.draw )
            f->app_redraw = 0;
        f->surfaceless_spend = surface_frame.spend;
        if( surface_frame.rebake )
            MainRenderer_Rebake(host, frames_without);
    }
    MainTrace_Surfaceless(host, f->surfaceless, f->surfaceless_spend);
    /* The runner camera split: the offscreen runner frame a driver push owed
     * is drawn here, BEFORE the presented one (one branch while detached). */
    MainCanvas_ViewSplitStep(host, f->app_committed);
    if( f->app_redraw )
    {
        /* The presented frame is drawn -- and picked, at the physical pointer
         * -- through the presented view (the watcher's while a script is
         * attached, the only view otherwise). */
        host->app.world_views.frame = App_PresentedView(&host->app);
        if( host->app.world_views.split.attached )
            host->app.world_views.split.presented_frames++;
        MainRenderer_PresentFrame(host);
        host->app.world_views.frame = App_RunnerView(&host->app);
    }
    else if( f->hidden_skip || f->surfaceless_spend || App_RenderSkipEnabled(&host->app) || RenderSkip_Held(&host->app.render_skip) )
    {
        /* Not drawn, on a lane that learns the scene from its draws: what the
         * draw would have handed it, without the draw. */
        if( f->held_learns )
            MainRenderer_LearnHeldFrame(host);
        /* A skipped frame -- or one a replay seek holds -- presents nothing
         * either: re-uploading the last
         * picture is the present's whole cost, for a screen that has not
         * changed. What Soft3D's own frame end (ToriRS_FrameEnd) would have
         * done still happens: the scene's load-event queue is spent (audio
         * drained it during the tick) and the models held for this frame's
         * poses are released, or a long skip fills the queue to its cap. */
        ToriDraw_SceneFrameEnd(host->app.scene);
    }
    else
    {
        MainRenderer_PresentRetained(host);
    }

    MainCanvas_ViewSplitTrace(host);
    /* A skipped, held or hidden frame bakes too. */
    trspk_bake_host_frame_end(!f->surfaceless);
    /* Here, after the present: a frame is never half drawn by one renderer
     * and finished by another, and the drawn frame has just emptied the scene
     * queue the new renderer's replay goes into. */
    MainRenderer_FollowRequest(host);
}

/*
 * The game asked; the platform plays. Once per frame, after the tick that
 * queued the requests -- a command's PCM is borrowed for exactly the
 * duration of the submit, which the backend copies inside.
 *
 * Then Update mixes and feeds the device, and Feedback reports how far
 * ahead the music stream is so the *next* tick knows how much to
 * synthesise. That ordering is the whole contract; see
 * platform/platform_audio.h.
 */
static void
frame_post(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
    struct ToriRS_AudioFeedback audio_feedback;

    PlatformAudio_SubmitAll(
        host->audio, host->audio_commands, App_DrainAudio(&host->app, host->audio_commands, TORIRS_AUDIO_QUEUE_MAX));
    /* A replay's seek is silent (main_rsprox_replay_seek_frame) and runs
     * as many frames a second as the machine allows: mixing a muted
     * stream every one of them was 7% of a browser seek (CDP profile,
     * 2026-11-12). The stream is fed again from the frame the seek lands. */
    if( !host->rsprox_replay.seek.active )
        PlatformAudio_Update(host->audio);
    PlatformAudio_Feedback(host->audio, &audio_feedback);
    App_SetAudioFeedback(&host->app, &audio_feedback);
    /* Whatever this frame had to say leaves as one write, before
     * the pacing wait absorbs it. Free on a frame that logged
     * nothing: fflush on an empty buffer writes nothing. See the setvbuf in
     * main(). */
    fflush(stderr);
    {
        /* The frame's work ends here, read once: the frame history and
         * telemetry's readers share it (ToriTelemetry_FrameWorkEndUs). */
        uint64_t const work_end_us = PlatformWindow_TicksUs();
        ToriTelemetry_FrameWorkEnd(work_end_us);
        App_NoteFrameTime(&host->app, work_end_us - f->frame_start_us, f->frame_start_us);
    }
}

/** One iteration of the frame loop. Returns 0 when the client should stop. */
int
MainFrame_Step(struct MainHost* host)
{
    assert(host);
#if MAIN_LAUNCH_SERVICE
    MainLaunch_Tick();
#endif
#if defined(TORIRS_PLATFORM_WEB)
    /* Carry last frame's queued cache reads to the IO server and take delivery
     * of whatever came back. Nothing else in the process runs every frame, and
     * a request nobody carries parks the task queue forever. */
    PlatformWeb_Pump();

    /*
     * Let the boot block on its reads, and never let the live client.
     *
     * A blocking read returns inside the frame that asked for it, which is what
     * keeps the boot's serial chain of archives from costing an event-loop turn
     * apiece. But it freezes the main thread for longer than the request takes,
     * and past APP_STATE_READY the reads that remain are precisely the ones
     * that coincide with something new on screen — the first play of an npc's
     * hit sound is a fetch on the frame its hitsplat is drawn, and that reads
     * as the hitsplat being slow. After READY the read is queued instead and
     * the pacing below drains it at event-loop rate.
     */
    PlatformWeb_SetBlockingReads(!RS_ClientPhase_Ready(&host->app.phase));

#endif
    /* A popped-out editor window's Dock button ends it as its OS close box
     * would (editor_view.h EditorView_RequestExit). */
    if( PlatformWindow_QuitRequested(host->platform) || EditorView_ExitRequested() )
    {
        /* Both dumps are no-ops unless their env knob asked for them, and
         * both are idempotent, so the two exits below can each call them
         * without agreeing on which one runs. */
        ToriDraw_EipSampleStop("quit");
        ToriDraw_FrameAbDump("quit");
        return 0;
    }

    struct MainFrame frame = { 0 };
    struct MainFrame* f = &frame;

    if( !MainSim_FrameGate(host) )
        return 0;

    /*
     * Switch the EIP sampler on once the run has reached steady state.
     *
     * The first frames of a bounded run are scene load-in: cold caches, cache
     * archives being decompressed, models being built. Sampling those charges
     * the frame's composition to code that runs a hundred times in a
     * nine-hundred-frame run, which is precisely the misattribution the
     * sampler exists to avoid. TORIDRAW_EIP_SAMPLE_WARMUP=N moves the line;
     * the default is deliberately generous, since 100 of 900 frames is 11% of
     * the run and the steady state is what the remaining 89% measures.
     *
     * Start, not Stop, carries the warmup: stopping is driven by the exits
     * above, which is where the run actually ends.
     */
    if( host->harness.frame_count == eip_sample_warmup_frames() )
        ToriDraw_EipSampleStart();

    /* Unconditional, unlike frame_count above, which only moves when the
     * run was bounded. TORIRS_WEDGE_CAM_PATH phases off this, and a camera
     * that only moved under TORIRS_MAX_FRAMES would be a knob you could not
     * eyeball before trusting it. */
    {
        extern long g_torirs_frame_no;
        g_torirs_frame_no++;
    }

    MainPacing_FrameBegin(host, f);
    /* Judged off the frame's begin MainPacing_FrameBegin just read. */
    MainLongFrame_Begin(host);

    MainSim_BeforeInput(host);

    if( !frame_input(host, f) )
        return 0;
    LongFrame_Mark("input");

    if( !frame_services(host, f) )
        return 0;
    LongFrame_Mark("services");

    MainCanvas_Reconcile(host);

    frame_run_app(host, f);
    LongFrame_Mark("run_tail");
    frame_draw(host, f);
    LongFrame_Mark("draw");

    MainCanvas_AfterRun(host);

    frame_post(host, f);
    LongFrame_Mark("post");

    MainTrace_FpsReport(f);
    MainPacing_Wait(host, f);
    LongFrame_Mark("pace");
    MainTrace_ScanMeterCheck(host);
    MainTrace_LoopFlush(host, 0);
    MainLongFrame_End();
    return 1;
}
