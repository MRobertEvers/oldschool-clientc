#include "main/main_internal.h"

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
 * The world clock of a WATCHED client (TORIRS_DRIVE_ON_DEMAND=1, raid seam23).
 *
 * The quest driver needs the in-process world (t.cheat, the server readers),
 * and the only way a NetTransport hands it out is NetTransport_TestClock --
 * which also puts the embedded server on the clock it is given. So this gives
 * it the clock the transport would have run on anyway: the wall clock
 * (PlatformWindow_Ticks64) for a person watching at real speed, or, under
 * TORIRS_EMBED_CLOCK_MS=n, n ms per frame -- the frame-locked clock a
 * headless proof uses -- exactly the step the transport's own poll clock
 * takes (net_transport_embed.c, embed_poll_clock_ms). Read once.
 *
 * A client frame-locked at run time (App_FrameLockEngage: the Scripts tab
 * hosting a party) leaves the wall clock where it stands and steps 20 ms a
 * frame from there on, the step a frame-locked launch is given, so the
 * world's clock never runs backwards across the switch.
 */
static unsigned long long
on_demand_world_clock(void)
{
    static int step_ms = -1;
    static unsigned long long frame_clock;

    if( step_ms < 0 )
    {
        char const* knob = getenv("TORIRS_EMBED_CLOCK_MS");
        step_ms = knob && knob[0] ? atoi(knob) : 0;
        if( step_ms < 0 )
            step_ms = 0;
    }
    if( step_ms == 0 && !App_FrameLocked() )
    {
        frame_clock = PlatformWindow_Ticks64();
        return frame_clock;
    }
    /* An unlocked client (App_SpeedUnlock) steps only on a frame that ran
     * its cycles, the rule the transport's own cycle clock keeps: a frame
     * that ran none (a loading screen, a settle pause) must not move the
     * world, or 30 cycles stop being one tick. The transport stretches the
     * step by k as it does every test clock's. */
    if( App_SpeedUnlocked() && step_ms == 0 )
    {
        static uint64_t cycles_seen;
        uint64_t const cycles = App_LogicCyclesRun();

        if( cycles != cycles_seen )
            frame_clock += 20u;
        cycles_seen = cycles;
        return frame_clock;
    }
    frame_clock += (unsigned long long)(step_ms > 0 ? step_ms : 20);
    return frame_clock;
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
 * render-skipped frame does) and WebGL2, which is handed the scene's load
 * events without a draw (MainRenderer_LearnHeldFrame). WebGL1 has no such path,
 * so a hidden WebGL1 tab keeps drawing -- at the hidden timer's rate -- rather
 * than let its scene events pile up against the queue's cap. A content test's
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

    if( !hidden )
    {
        if( hidden_frames && TaskRunner_ContractTrace() )
            fprintf(stderr, "queue_contract: trace web tab shown: %d frames ran while hidden, %d of them drawn\n",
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

    uint64_t now;
    /*
     * The clock App_RunOnce derives its logic tick count from. Equal to `now`
     * under the deadline pacer; under the GameShell pacer it is the pacer's own
     * clock, advanced by exactly the ticks its `ratio` owes this iteration.
     * Nothing else in the frame may use it -- input stamps, plugin frame starts
     * and animation all want real time.
     */
    uint64_t logic_now;
    int app_redraw;
    /* A replay seek's held frame on a renderer that is handed its scene
     * events without a draw (MainRenderer_LearnHeldFrame). */
    int held_learns = 0;
    /* A hidden browser tab's frame: run whole, not drawn (main_hidden_skip_draw). */
    int hidden_skip = 0;
    /* A frame with no surface on a lane that reads the scene directly: not
     * drawn, and spent as a skipped frame is (MainTrace_Surfaceless). */
    int surfaceless_spend = 0;
#if !defined(__EMSCRIPTEN__)
    enum ToriRS_LoopWait loop_wait;
#endif
    int app_committed = 0;
    uint64_t frame_start_us;
    /* When the screen is next allowed to be redrawn.
     *
     * Only consulted while the frame queue has work and the loop is
     * therefore not sleeping: without it, a loop spinning to drain IO would
     * present every iteration and spend on redraws exactly the time the spin
     * exists to give back. The present-skip that reads it is not native-only,
     * so neither is the deadline. */
    static uint64_t next_draw_ms;
#if !defined(__EMSCRIPTEN__)
    uint64_t frame_start_ms;
#endif

    /* Counted whether or not a cap is set: the TORIRS_SIM_* harness knobs
     * address frames by this number, and an uncapped run -- the only one
     * whose logic ticks are wall-clock, so the only one that behaves like a
     * player's -- used to leave it at zero and never fire them. */
    if( host->harness.sim_after_ready )
    {
        uint64_t const simulation_now = PlatformWindow_Ticks64();
        if( !host->harness.sim_ready )
        {
            if( RS_ClientPhase_Ready(&host->app.phase) && RS_ClientPhase_Screen(&host->app.phase) == APP_SCREEN_GAME &&
                !App_AsyncPending(&host->app) &&
                (!host->app.net || (host->app.net->state == TORIRS_NET_GAME && RS_RebuildRegion_CentreX(&host->app.rebuild_region) >= 0)) )
            {
                host->harness.sim_ready = 1;
                host->harness.frame_count = 0;
                host->harness.sim_next_frame_ms = simulation_now;
                TORIRS_REPORT(
                    "SIM_READY elapsed_ms=%llu tree_generation=%u\n",
                    (unsigned long long)(simulation_now - host->harness.sim_ready_start_ms),
                    host->app.tree ? host->app.tree->generation : 0);
                if( g_torirs_perf_enabled )
                {
                    TorirsPerf_Shutdown();
                    TorirsPerf_Init(1);
                    TORIRS_REPORT(
                        "SIM_PERF_BEGIN: native gameplay ready; startup samples excluded\n");
                }
            }
            else if( simulation_now - host->harness.sim_ready_start_ms > 60000 )
            {
                TORIRS_ERR("SIM_READY failed: gameplay did not become ready within 60 seconds\n");
                host->harness.sim_ready_failed = 1;
                return 0;
            }
        }
        /* Loading spins drain real IO; they are not scenario time. Advancing
         * this clock at most once per 20 ms also prevents a later async mount
         * from consuming the whole test before its server can answer. */
        if( host->harness.sim_ready && simulation_now >= host->harness.sim_next_frame_ms )
        {
            host->harness.frame_count++;
            host->harness.sim_next_frame_ms = simulation_now + 20;
        }
    }
    else
        host->harness.frame_count++;
    if( host->harness.max_frames > 0 && host->harness.frame_count > host->harness.max_frames )
    {
        ToriDraw_EipSampleStop("frames");
        ToriDraw_FrameAbDump("frames");
        return 0;
    }
    /* t.finish(code): same branch as TORIRS_MAX_FRAMES above, so a quest
     * script's own verdict stops the loop exactly the way a bounded smoke
     * run does. PluginDrive_Finished answers 0 (never finished) outside a
     * quest run and in every build without EMBED_SERVER -- see
     * torirs_plugin_drive.h. */
    {
        int code = 0;
        if( PluginDrive_Finished(&code) )
        {
            host->quest.quest_exit_pending = 1;
            host->quest.quest_exit_code = code;
            ToriDraw_EipSampleStop("frames");
            ToriDraw_FrameAbDump("frames");
            return 0;
        }
    }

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

#if !defined(__EMSCRIPTEN__)
    /* The pacing budget starts before any frame work. The input timestamp
     * below is intentionally separate: using it as the origin omitted the
     * pre-poll work and made nominal 20 ms frames longer than 20 ms. */
    frame_start_ms = PlatformWindow_Ticks64();
#endif
    /* The developer overlay's readout (App_NoteFrameTime), which measures the
     * same interval the perf harness calls a frame — and, like it, is closed
     * before the pacing sleep so the number is work and not the cap. Sampled
     * on every platform: the browser lane has no sleep to exclude but has the
     * same question to answer. */
    frame_start_us = PlatformWindow_TicksUs();
#if defined(TORIRS_HAVE_GL3) || defined(TORIRS_HAVE_WEBGL2) || defined(TORIRS_HAVE_GLES3) || \
    defined(TORIRS_HAVE_WEBGL1) || defined(TORIRS_HAVE_GLES2) || defined(TORIRS_HAVE_D3D9)
    host->pacing.s_timing_frame_start_us = frame_start_us;
#endif
#if defined(TORIRS_FRAME_TIMES)
    ToriRS_FrameTimes_Begin(frame_start_us);
#endif
    /* Carry the wall gap since the previous frame start, then open the frame:
     * FRAME_BEGIN moves the carry into this frame's bucket. Work and pace each
     * miss part of the loop, so only this is the period the player sees. */
    if( host->pacing.prev_frame_start_us != 0 && frame_start_us > host->pacing.prev_frame_start_us )
    {
        uint64_t period_us = frame_start_us - host->pacing.prev_frame_start_us;
        TORIRS_PERF_CARRY(TORIRS_PERF_STAGE_PERIOD, period_us * 1000u);
#if defined(TORIRS_PLATFORM_WEB)
        /* raf_baseline_us tracks the shortest raf-paced period seen as a
         * proxy for "one vsync". A period 50% past that baseline means at
         * least one requestAnimationFrame callback was skipped -- mark it
         * rather than leaving the next investigation to reconstruct it from
         * a raw trace. Timer-paced frames (boot drain, hidden tab) are
         * excluded from both sides of the check, and the 4ms floor (240Hz)
         * keeps a scheduling fluke on a raf frame from becoming a baseline
         * every honest frame would then appear to miss. A period is judged
         * by the mode that scheduled this callback (installed at the end of
         * the previous frame, MainPacing_WebPaceNextFrame); the flip logs its own
         * marker. */
        if( g_torirs_perf_enabled && host->pacing.paced_mode == EM_TIMING_RAF )
        {
            if( period_us >= 4000 && (host->pacing.raf_baseline_us == 0 || period_us < host->pacing.raf_baseline_us) )
                host->pacing.raf_baseline_us = period_us;
            else if( host->pacing.raf_baseline_us != 0 && period_us > host->pacing.raf_baseline_us + host->pacing.raf_baseline_us / 2 )
            {
                char label[96];
                snprintf(
                    label,
                    sizeof label,
                    "torirs-raf-miss period=%.1fms baseline=%.1fms frame=%ld",
                    (double)period_us / 1000.0,
                    (double)host->pacing.raf_baseline_us / 1000.0,
                    host->harness.frame_count);
                web_mark_frame_event(label);
            }
        }
        if( host->pacing.paced_mode == EM_TIMING_RAF && host->pacing.prev_paced_mode == EM_TIMING_RAF )
            ToriRS_DisplayPeriod_Note(&host->pacing.display_period, period_us);
#endif
    }
#if defined(TORIRS_PLATFORM_WEB)
    host->pacing.prev_paced_mode = host->pacing.paced_mode;
#endif
    host->pacing.prev_frame_start_us = frame_start_us;
    TORIRS_PERF_FRAME_BEGIN();

    /* TORIRS_BMP_SERIES=dir,start,step,count: write a numbered App_Render frame
     * every `step` loop iterations from `start` on — a film strip of a live
     * sequence. Single frames (TORIRS_EXIT_BMP) cannot catch a two-tick
     * animation whose start jitters with login time; a strip through the whole
     * window can. */
    {
        static char series_dir[512];
        static long series_start = -1, series_step = 1, series_count = 0, series_written = 0;
        static int series_parsed = 0;
        if( !series_parsed )
        {
            char const* env = getenv("TORIRS_BMP_SERIES");
            series_parsed = 1;
            if( env )
                sscanf(
                    env,
                    "%511[^,],%ld,%ld,%ld",
                    series_dir,
                    &series_start,
                    &series_step,
                    &series_count);
        }
        if( App_FrameSettled(&host->app) && series_start >= 0 && series_written < series_count &&
            host->harness.frame_count >= series_start &&
            (host->harness.frame_count - series_start) % (series_step > 0 ? series_step : 1) == 0 )
        {
            int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
            assert(pixels);
            char path[600];
            if( torirs_env_anim_debug() )
                TORIRS_LOG("bmp_series: frame_count=%ld\n", host->harness.frame_count);
            extern int g_torirs_painter_force;
            /* TORIRS_PAINTER_ALT=1: write frame_N.bmp painted by world3d AND
             * frame_N_bucket.bmp painted by the bucket painter, from the SAME
             * frame — same scene, same camera, same animation phase, so a
             * pixel diff is the painter alone. Without it, frame_N.bmp is the
             * default painter. */
            int alt = getenv("TORIRS_PAINTER_ALT") != NULL;
            g_torirs_painter_force = alt ? 1 : 0;
            App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            snprintf(path, sizeof(path), "%s/frame_%05ld.bmp", series_dir, host->harness.frame_count);
            bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            if( alt )
            {
                char path_b[600];
                g_torirs_painter_force = 2;
                App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
                snprintf(
                    path_b, sizeof(path_b), "%s/frame_%05ld_bucket.bmp", series_dir, host->harness.frame_count);
                bmp_write_file(path_b, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            }
            g_torirs_painter_force = 0;
            ToriMem_Free(ToriMem_Process(), pixels);
            series_written++;
        }
    }

    if( host->harness.boot_stats && !host->harness.boot_reported && RS_ClientPhase_Ready(&host->app.phase) )
    {
        host->harness.boot_reported = 1;
        TORIRS_ERR(
            "boot: %llums  frames=%d steps=%ld capped=%d\n",
            (unsigned long long)(PlatformWindow_Ticks64() - host->harness.boot_start_ms),
            BootPumpStats_BootFrames(&host->app.pump_stats),
            BootPumpStats_BootSteps(&host->app.pump_stats),
            BootPumpStats_BootFramesCapped(&host->app.pump_stats));
        ToriRS_BootTelemetry_Report(stderr, &host->app.frame_runner, &host->app.packet_runner);
    }
    /* The whole startup, once the world is in: the title's report above ends
     * before login, and the marks after it (login, world load) are what a
     * networked boot is mostly made of. */
    if( host->harness.boot_stats && !host->harness.world_reported && RS_ClientPhase_Ready(&host->app.phase) && WorldLoadState_Active(&host->app.world_load) )
    {
        host->harness.world_reported = 1;
        TORIRS_ERR("boot: world ready\n");
        ToriRS_BootTelemetry_Report(stderr, &host->app.frame_runner, &host->app.packet_runner);
    }
    if( host->harness.boot_stats && host->harness.frame_count == host->harness.max_frames - 1 )
        TORIRS_ERR(
            "post-boot: busy_frames=%d busy_steps=%ld (frames that used the "
            "whole budget with work still queued)\n",
            BootPumpStats_BusyFrames(&host->app.pump_stats),
            BootPumpStats_BusySteps(&host->app.pump_stats));

    if( host->harness.sim_openmain > 0 && !host->harness.sim_openmain_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openmain: opening main modal iface=%d\n", host->harness.sim_openmain);
        RS_UISlots_OpenMain(&host->app, host->harness.sim_openmain);
        host->harness.sim_openmain_done = 1;
    }

    if( host->harness.sim_openside > 0 && !host->harness.sim_openside_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openside: opening side panel iface=%d\n", host->harness.sim_openside);
        RS_UISlots_OpenSide(&host->app, host->harness.sim_openside);
        host->harness.sim_openside_done = 1;
    }

    if( host->harness.sim_openchat > 0 && !host->harness.sim_openchat_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openchat: opening chat dialog iface=%d\n", host->harness.sim_openchat);
        RS_UISlots_OpenChat(&host->app, host->harness.sim_openchat);
        host->harness.sim_openchat_done = 1;
    }

    if( host->harness.sim_settab && !host->harness.sim_settab_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        char* tab_sep = NULL;
        int tabno = (int)strtol(host->harness.sim_settab, &tab_sep, 0);
        int tab_iface = tab_sep && *tab_sep == ':' ? (int)strtol(tab_sep + 1, NULL, 0) : -1;
        TORIRS_LOG("sim_settab: tab=%d iface=%d\n", tabno, tab_iface);
        RS_UISlots_SetTab(&host->app, tabno, tab_iface);
        RS_UISlots_SetSideTab(&host->app, tabno);
        host->harness.sim_settab_done = 1;
    }

    if( host->harness.sim_setvarp && RS_ClientPhase_Ready(&host->app.phase) )
    {
        char const* cur = host->harness.sim_setvarp;
        while( *cur )
        {
            char* sep = NULL;
            long varp = strtol(cur, &sep, 0);
            long value = sep && *sep == ':' ? strtol(sep + 1, &sep, 0) : 0;
            VarPManager_SetVarpOptimistic(&host->app.varps, (int)varp, (int)value);
            while( sep && *sep && *sep != ',' )
                sep++;
            cur = sep && *sep == ',' ? sep + 1 : "";
        }
    }

    /* TORIRS_SIM_SETHIDE="com:0|1,...": replay IF_SETHIDE offline. The
     * chat dialogs ship both a narrow and a wide decoration layer and
     * the server picks one, so without this there is no way to see the
     * unhidden variant without a live session. */
    if( host->harness.sim_sethide && !host->harness.sim_sethide_done && RS_ClientPhase_Ready(&host->app.phase) && host->app.tree &&
        (host->harness.sim_openchat <= 0 || host->harness.sim_openchat_done) && (!host->harness.sim_settab || host->harness.sim_settab_done) )
    {
        char const* cur = host->harness.sim_sethide;
        while( *cur )
        {
            char* sep = NULL;
            long com = strtol(cur, &sep, 0);
            int hide = sep && *sep == ':' ? (int)strtol(sep + 1, &sep, 0) : 1;
            TORIRS_LOG("sim_sethide: com=%ld hide=%d\n", com, hide);
            App_IfHideSet(&host->app, (int)com, hide);
            while( sep && *sep && *sep != ',' )
                sep++;
            cur = sep && *sep == ',' ? sep + 1 : "";
        }
        App_RefreshAfterTreeMutation(&host->app);
        host->harness.sim_sethide_done = 1;
    }

    if( (host->harness.sim_song_id >= 0 || host->harness.sim_jingle_id >= 0) && RS_ClientPhase_Ready(&host->app.phase) &&
        !host->harness.sim_music_done )
    {
        if( host->harness.sim_song_id >= 0 )
        {
            TORIRS_LOG("sim_music: playing track %d\n", host->harness.sim_song_id);
            App_PlaySong(&host->app, host->harness.sim_song_id, true, 0, 0);
        }
        if( host->harness.sim_jingle_id >= 0 )
        {
            TORIRS_LOG("sim_music: playing jingle %d\n", host->harness.sim_jingle_id);
            App_PlayJingle(&host->app, host->harness.sim_jingle_id, 0);
        }
        host->harness.sim_music_done = 1;
    }

    /* TORIRS_SIM_SOUND=id[,loops[,every_ticks]]: queue a sound effect
     * once the client is up, and again every `every_ticks` ticks. The
     * only way to hear the audio path without a server, so it is the
     * check that "the sound plays" means a speaker and not a counter. */
    if( host->harness.sim_sound_id >= 0 && RS_ClientPhase_Ready(&host->app.phase) )
    {
        if( host->harness.sim_sound_next == 0 || (host->harness.sim_sound_every > 0 && host->harness.frame_count >= host->harness.sim_sound_next) )
        {
            TORIRS_LOG("sim_sound: queueing effect %d loops=%d\n", host->harness.sim_sound_id, host->harness.sim_sound_loops);
            App_PlaySound(&host->app, host->harness.sim_sound_id, host->harness.sim_sound_loops, 0);
            host->harness.sim_sound_next = host->harness.sim_sound_every > 0 ? host->harness.frame_count + host->harness.sim_sound_every : -1;
        }
    }

    if( host->cmd_replay )
    {
        if( !CmdReplay_PumpFrame(host->cmd_replay, &host->bus, &host->cmd_replay_now) )
            return 0; /* recording exhausted */
        now = host->cmd_replay_now;
        /* A recording carries its own clock and is not paced at all (the wait
         * below is skipped for `replay`). Feeding those timestamps to a rate
         * estimator would have it measure the recording rather than the
         * machine, and would make replay depend on which pacer was selected. */
        logic_now = now;
    }
    else
    {
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_INPUT_PREP)
        {
            now = ContentTest_Begin(&host->app, host->sock, &host->bus, PlatformWindow_Ticks64());
            /* A WATCHED client (TORIRS_DRIVE_ON_DEMAND=1, raid seam23): the
             * driver gets the two handles ContentTest_Begin hands a test run's
             * driver, and its frame boundary, here -- outside every plugin
             * callback. Without the knob nothing below runs. */
            if( PluginDrive_OnDemand() )
            {
                if( !ContentTest_Enabled() )
                    PluginDrive_OnDemandHandOver(
                        NetTransport_TestClock(host->sock, on_demand_world_clock()), &host->bus);
                PluginDrive_FrameBoundary();
            }
            /* Once per iteration, before any frame work: this is the sample
             * point the GameShell pacer's ten-iteration ring is built on. */
            logic_now = ContentTest_Enabled() ? now : ToriRS_Pacer_BeginFrame(&host->pacing.frame_pacer, now);
            CmdBus_PushFrame(&host->bus, now);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PLATFORM_POLL)
            {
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
                    /* The unlocked clock: the server's time is the cycles
                     * the client has run, so it is handed over before the
                     * poll that may tick it. */
                    if( host->rsprox_replay.path )
                        MainReplay_Frame(host);
                    else if( App_SpeedUnlocked() )
                        NetTransport_CycleClock(host->sock, App_LogicCyclesRun());
                    NetTransport_Poll(host->sock, host->app.net, &host->bus);
                }
            }

            /* Scheduled plugin settings edits use the normal validated config API. */
            {
                static int initialized;
                static char const* cursor;
                if( !initialized )
                {
                    cursor = getenv("TORIRS_SIM_PLUGIN_CONFIG");
                    initialized = 1;
                }
                if( cursor && *cursor )
                {
                    long at = -1;
                    char id[64] = { 0 }, key[64] = { 0 }, value[192] = { 0 };
                    if( sscanf(cursor, "%ld,%63[^,],%63[^,],%191[^;]", &at, id, key, value) != 4 ||
                        at < 0 )
                    {
                        TORIRS_REPORT("sim_plugin_config: invalid input\n");
                        cursor = NULL;
                    }
                    else if( host->harness.frame_count >= at && host->app.plugins )
                    {
                        int index = PluginHost_IndexOf(host->app.plugins, id);
                        int applied =
                            index >= 0 && PluginHost_ConfigSet(host->app.plugins, index, key, value);
                        TORIRS_REPORT(
                            "sim_plugin_config: frame=%ld id=%s key=%s applied=%d\n",
                            host->harness.frame_count,
                            id,
                            key,
                            applied);
                        char const* next = strchr(cursor, ';');
                        cursor = next ? next + 1 : NULL;
                    }
                }
            }

            /* Drive the same enable/disable operation used by plugin settings. */
            {
                static int initialized;
                static char const* cursor;
                if( !initialized )
                {
                    cursor = getenv("TORIRS_SIM_PLUGIN_TOGGLE");
                    initialized = 1;
                }
                if( cursor && *cursor )
                {
                    long at = -1;
                    int enabled = -1;
                    char id[64] = { 0 };
                    if( sscanf(cursor, "%ld,%63[^,],%d", &at, id, &enabled) != 3 || at < 0 ||
                        (enabled != 0 && enabled != 1) )
                    {
                        TORIRS_REPORT("sim_plugin_toggle: invalid input\n");
                        cursor = NULL;
                    }
                    else if( host->harness.frame_count >= at && host->app.plugins )
                    {
                        int index = PluginHost_IndexOf(host->app.plugins, id);
                        if( index >= 0 )
                            PluginHost_SetEnabled(host->app.plugins, index, enabled != 0);
                        TORIRS_REPORT(
                            "sim_plugin_toggle: frame=%ld id=%s enabled=%d applied=%d\n",
                            host->harness.frame_count,
                            id,
                            enabled,
                            index >= 0);
                        char const* next = strchr(cursor, ';');
                        cursor = next ? next + 1 : NULL;
                    }
                }
            }

            /* TORIRS_SIM_DRAG="frame,x0,y0,x1,y1[,repeats[,button[,steps]]]":
             * press at (x0,y0), move to (x1,y1) over `steps` frames (default
             * 20), release, and repeat
             * `repeats` times (default 1). The only way to exercise a drag
             * headlessly — SIM_CLICK_AT presses and releases in the same
             * place, which no drag handler reacts to — and the repeat is
             * what keeps a pan going long enough to show what a client does
             * when the view never settles. `button` is the LibToriRS_MouseButton
             * code (1 left, 2 middle, 3 right) and defaults to left; middle is
             * what drives the viewport's camera rotate. A small `steps` is a
             * click whose hand is already moving on when the button comes up
             * -- inside an inventory cell's dead time, so a click, not a drag. */
            {
                static long drag_frame = -2;
                static long drag_x0, drag_y0, drag_x1, drag_y1;
                static long drag_repeats = 1;
                static long drag_button = 1;
                static long drag_steps = 20;
                if( drag_frame == -2 )
                {
                    char const* spec = getenv("TORIRS_SIM_DRAG");
                    drag_frame = -1;
                    if( spec && *spec )
                    {
                        char* end = NULL;
                        long values[8];
                        int count = 0;
                        values[count++] = strtol(spec, &end, 0);
                        while( count < 8 && end && *end == ',' )
                            values[count++] = strtol(end + 1, &end, 0);
                        if( count >= 5 )
                        {
                            drag_frame = values[0];
                            drag_x0 = values[1];
                            drag_y0 = values[2];
                            drag_x1 = values[3];
                            drag_y1 = values[4];
                            drag_repeats = count > 5 && values[5] > 0 ? values[5] : 1;
                            drag_button = count > 6 && values[6] > 0 ? values[6] : 1;
                            drag_steps = count > 7 && values[7] > 0 ? values[7] : 20;
                        }
                    }
                }
                if( drag_frame >= 0 && host->harness.frame_count >= drag_frame )
                {
                    long step = host->harness.frame_count - drag_frame;
                    long const steps = drag_steps;
                    if( step == 0 )
                        CmdBus_PushMouseMove(&host->bus, (int)drag_x0, (int)drag_y0);
                    else if( step == 2 )
                        CmdBus_PushMouseButton(
                            &host->bus,
                            TORIRS_CMD_INPUT_MOUSE_DOWN,
                            (uint8_t)drag_button,
                            (int)drag_x0,
                            (int)drag_y0);
                    else if( step > 2 && step <= 2 + steps )
                    {
                        long i = step - 2;
                        int x = (int)(drag_x0 + (drag_x1 - drag_x0) * i / steps);
                        int y = (int)(drag_y0 + (drag_y1 - drag_y0) * i / steps);
                        CmdBus_PushMouseMove(&host->bus, x, y);
                    }
                    else if( step == 3 + steps )
                    {
                        CmdBus_PushMouseButton(
                            &host->bus,
                            TORIRS_CMD_INPUT_MOUSE_UP,
                            (uint8_t)drag_button,
                            (int)drag_x1,
                            (int)drag_y1);
                        TORIRS_LOG(
                            "sim_drag: %ld,%ld -> %ld,%ld button=%ld (%ld left)\n",
                            drag_x0,
                            drag_y0,
                            drag_x1,
                            drag_y1,
                            drag_button,
                            drag_repeats - 1);
                        if( --drag_repeats > 0 )
                        {
                            /* Alternate direction each repeat: panning one
                             * way clamps at the area edge after a couple of
                             * drags and the view stops moving, which is not
                             * the "never settles" case worth testing. */
                            long swap_x = drag_x0;
                            long swap_y = drag_y0;
                            drag_x0 = drag_x1;
                            drag_y0 = drag_y1;
                            drag_x1 = swap_x;
                            drag_y1 = swap_y;
                            drag_frame = host->harness.frame_count + 2;
                        }
                        else
                            drag_frame = -1;
                    }
                }
            }

            /* TORIRS_SIM_WHEEL="frame,x,y,notches[,repeats]": park the pointer
             * at (x,y) and turn the wheel `notches` (positive = up / toward the
             * screen, which zooms the viewport in) once per frame for `repeats`
             * frames. Wheel events carry no position of their own, so the move
             * has to land first — same reason SIM_CLICK_AT moves ahead of its
             * press. */
            {
                static long wheel_frame = -2;
                static long wheel_x, wheel_y, wheel_notches;
                static long wheel_repeats = 1;
                if( wheel_frame == -2 )
                {
                    char const* spec = getenv("TORIRS_SIM_WHEEL");
                    wheel_frame = -1;
                    if( spec && *spec )
                    {
                        char* end = NULL;
                        long values[5];
                        int count = 0;
                        values[count++] = strtol(spec, &end, 0);
                        while( count < 5 && end && *end == ',' )
                            values[count++] = strtol(end + 1, &end, 0);
                        if( count >= 4 )
                        {
                            wheel_frame = values[0];
                            wheel_x = values[1];
                            wheel_y = values[2];
                            wheel_notches = values[3];
                            wheel_repeats = count > 4 && values[4] > 0 ? values[4] : 1;
                        }
                    }
                }
                if( wheel_frame >= 0 && host->harness.frame_count >= wheel_frame )
                {
                    long step = host->harness.frame_count - wheel_frame;
                    if( step == 0 )
                        CmdBus_PushMouseMove(&host->bus, (int)wheel_x, (int)wheel_y);
                    else if( step <= 2 + wheel_repeats && step > 2 )
                    {
                        CmdBus_PushMouseWheel(&host->bus, (int16_t)wheel_notches);
                        if( step == 2 + wheel_repeats )
                        {
                            TORIRS_LOG(
                                "sim_wheel: %ld,%ld notches=%ld x%ld\n",
                                wheel_x,
                                wheel_y,
                                wheel_notches,
                                wheel_repeats);
                            wheel_frame = -1;
                        }
                    }
                }
            }

            /* TORIRS_SIM_PINCH="frame,scale,x,y[;frame,scale,x,y...]": a trackpad
             * pinch of `scale` (2 = fingers twice as far apart) centred on canvas
             * (x,y). The pointer moves there on the frame -- a trackpad's pinch
             * is centred on the pointer -- and the pinch lands three frames later,
             * the same TORIRS_CMD_INPUT_PINCH the platform pushes from
             * NSEventTypeMagnify / SDL_MULTIGESTURE / a browser's ctrl+wheel. */
            {
                static char const* pinch_cursor = NULL;
                static int pinch_init = 0;
                static long pinch_frame = -1, pinch_x, pinch_y;
                static double pinch_scale = 1.0;
                if( !pinch_init )
                {
                    pinch_init = 1;
                    pinch_cursor = getenv("TORIRS_SIM_PINCH");
                }
                if( pinch_frame < 0 && pinch_cursor && *pinch_cursor )
                {
                    char* end = NULL;
                    long const f = strtol(pinch_cursor, &end, 0);
                    double scale = 0.0;
                    long x = 0;
                    long y = 0;
                    if( end && *end == ',' )
                        scale = strtod(end + 1, &end);
                    if( end && *end == ',' )
                        x = strtol(end + 1, &end, 0);
                    if( end && *end == ',' )
                        y = strtol(end + 1, &end, 0);
                    pinch_cursor = (end && *end == ';') ? end + 1 : NULL;
                    if( scale > 0.0 )
                    {
                        pinch_frame = f;
                        pinch_scale = scale;
                        pinch_x = x;
                        pinch_y = y;
                    }
                }
                if( pinch_frame >= 0 && host->harness.frame_count >= pinch_frame )
                {
                    long const step = host->harness.frame_count - pinch_frame;
                    if( step == 0 )
                        CmdBus_PushMouseMove(&host->bus, (int16_t)pinch_x, (int16_t)pinch_y);
                    else if( step >= 3 )
                    {
                        CmdBus_PushPinch(&host->bus, pinch_scale, (int16_t)pinch_x, (int16_t)pinch_y, 0);
                        TORIRS_REPORT(
                            "sim_pinch: frame=%ld scale=%.3f at %ld,%ld\n",
                            (long)host->harness.frame_count,
                            pinch_scale,
                            pinch_x,
                            pinch_y);
                        pinch_frame = -1;
                    }
                }
            }

            /* TORIRS_SIM_SCROLL="frame,dx,dy[,trackpad][;...]": the wheel's exact
             * deltas at the pointer, canvas pixels in SDL's sign (+dy scroll up,
             * +dx scroll right), `trackpad` 1 for a two-finger scroll, 0 (the
             * default) for a mouse wheel. Pushed as the platform does: the
             * TORIRS_CMD_INPUT_SCROLL and the integer wheel notches rounded out
             * of it (48 px a notch, the desktop SDL lane's). */
            {
                static char const* scroll_cursor = NULL;
                static int scroll_init = 0;
                if( !scroll_init )
                {
                    scroll_init = 1;
                    scroll_cursor = getenv("TORIRS_SIM_SCROLL");
                }
                while( scroll_cursor && *scroll_cursor )
                {
                    char* end = NULL;
                    long const f = strtol(scroll_cursor, &end, 0);
                    double dx = 0.0;
                    double dy = 0.0;
                    long trackpad = 0;
                    if( f > host->harness.frame_count )
                        break;
                    if( end && *end == ',' )
                        dx = strtod(end + 1, &end);
                    if( end && *end == ',' )
                        dy = strtod(end + 1, &end);
                    if( end && *end == ',' )
                        trackpad = strtol(end + 1, &end, 0);
                    scroll_cursor = (end && *end == ';') ? end + 1 : NULL;
                    CmdBus_PushScroll(&host->bus, dx, dy, 48, trackpad != 0, 0);
                    if( (int)(dy / 48.0) != 0 )
                        CmdBus_PushMouseWheel(&host->bus, (int16_t)(int)(dy / 48.0));
                    TORIRS_REPORT(
                        "sim_scroll: frame=%ld d=%.1f,%.1f trackpad=%ld\n",
                        (long)host->harness.frame_count,
                        dx,
                        dy,
                        trackpad);
                }
            }

            /* TORIRS_SIM_HOOK="frame,com[;frame,com...]": dispatch a component's
             * onop (falling back to onclick) hook at that main-loop frame.
             *
             * The in-loop twin of the pre-loop TORIRS_SIM_CLICK, and it exists for
             * the same reason TORIRS_SIM_CLICK_AT does: the pre-loop block runs
             * before login completes, so it cannot reach anything the *server*
             * mounted — which at rev 230 is every side panel. Unlike SIM_CLICK_AT
             * this needs no coordinates and no visibility, so it can drive a
             * button on a panel whose tab is not selected. */
            {
                static char const* hook_cursor = NULL;
                static int hook_init = 0;
                static long hook_frame = -1;
                static long hook_com = 0;
                if( !hook_init )
                {
                    hook_init = 1;
                    hook_cursor = getenv("TORIRS_SIM_HOOK");
                }
                if( hook_frame < 0 && hook_cursor && *hook_cursor )
                {
                    char* end = NULL;
                    hook_frame = strtol(hook_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        hook_com = strtol(end + 1, &end, 0);
                        hook_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        hook_cursor = NULL;
                        hook_frame = -1;
                    }
                }
                if( hook_frame >= 0 && host->harness.frame_count >= hook_frame && host->app.tree )
                {
                    int32_t idx = UITree_FindByComponentId(host->app.tree, (int)hook_com);

                    if( idx >= 0 )
                    {
                        struct UITreeRuntimeScriptHook hook =
                            UITree_Hooks(&host->app.tree->components[idx])->on_op;
                        if( hook.script_id <= 0 )
                            hook = UITree_Hooks(&host->app.tree->components[idx])->on_click;
                        TORIRS_LOG("sim_hook: com=0x%lx script=%d\n", hook_com, hook.script_id);
                        /* A real op click latches which op it was; an onop script
                         * that switches on event_opindex (every list row does) is
                         * a no-op without it. 1 = the primary left-click op. */
                        host->app.host.event_op_index = 1;
                        RS_CS2_DispatchHook(&host->app.host, (int)hook_com, &hook);
                    }
                    else
                        TORIRS_ERR("sim_hook: component 0x%lx not found\n", hook_com);
                    hook_frame = -1;
                }
            }

            /* TORIRS_SIM_OPLOC="frame,op,x,z,loc": send one normal object-menu
             * operation once the mock session is live. Unlike a server diagnostic,
             * this traverses the client's net_out_oploc encoder and the server's
             * regular OPLOC route. All values stay in the invoking test, not C. */
            {
                static int sim_oploc_init = 0;
                static long sim_oploc_frame = -1;
                static long sim_oploc_op;
                static long sim_oploc_x;
                static long sim_oploc_z;
                static long sim_oploc_id;
                if( !sim_oploc_init )
                {
                    char const* spec = getenv("TORIRS_SIM_OPLOC");
                    char* end = NULL;
                    sim_oploc_init = 1;
                    if( spec && *spec )
                    {
                        sim_oploc_frame = strtol(spec, &end, 0);
                        if( end && *end == ',' )
                            sim_oploc_op = strtol(end + 1, &end, 0);
                        if( end && *end == ',' )
                            sim_oploc_x = strtol(end + 1, &end, 0);
                        if( end && *end == ',' )
                            sim_oploc_z = strtol(end + 1, &end, 0);
                        if( end && *end == ',' )
                            sim_oploc_id = strtol(end + 1, &end, 0);
                        else
                            sim_oploc_frame = -1;
                    }
                }
                if( sim_oploc_frame >= 0 && host->harness.frame_count >= sim_oploc_frame )
                {
                    /* TORIRS_REPORT and not TORIRS_LOG: @see the sim_varbit
                     * receipt below for why a drive lever's only receipt may
                     * not be compiled out of the build every capture uses. */
                    TORIRS_REPORT(
                        "sim_oploc: op=%ld tile=%ld,%ld loc=%ld\n",
                        sim_oploc_op,
                        sim_oploc_x,
                        sim_oploc_z,
                        sim_oploc_id);
                    App_SimulateLocOp(
                        &host->app,
                        (int)sim_oploc_op,
                        (int)sim_oploc_x,
                        (int)sim_oploc_z,
                        (int)sim_oploc_id);
                    sim_oploc_frame = -1;
                }
            }

            /* TORIRS_SIM_OPNPC="frame,op,npc": the npc counterpart of the above.
             * The npc is named by cache type, not by server slot — see
             * App_SimulateNpcOp for why that is the only stable handle a test has.
             * Same route as a world click: net_out_opnpc, then the server's
             * ordinary OPNPC trigger dispatch. */
            {
                static int sim_opnpc_init = 0;
                static long sim_opnpc_frame = -1;
                static long sim_opnpc_op;
                static long sim_opnpc_npc;
                if( !sim_opnpc_init )
                {
                    char const* spec = getenv("TORIRS_SIM_OPNPC");
                    char* end = NULL;
                    sim_opnpc_init = 1;
                    if( spec && *spec )
                    {
                        sim_opnpc_frame = strtol(spec, &end, 0);
                        if( end && *end == ',' )
                            sim_opnpc_op = strtol(end + 1, &end, 0);
                        if( end && *end == ',' )
                            sim_opnpc_npc = strtol(end + 1, &end, 0);
                        else
                            sim_opnpc_frame = -1;
                    }
                }
                if( sim_opnpc_frame >= 0 && host->harness.frame_count >= sim_opnpc_frame )
                {
                    int slot = App_SimulateNpcOp(&host->app, (int)sim_opnpc_op, (int)sim_opnpc_npc);

                    /* REPORT, not LOG: the harness reads this in the OPT build to
                     * tell "the op was sent" from "no such npc was in the scene". */
                    TORIRS_REPORT(
                        "sim_opnpc: op=%ld npc=%ld slot=%d\n", sim_opnpc_op, sim_opnpc_npc, slot);
                    /* Retry on the next frame while the npc has not arrived yet:
                     * the caller picks a frame, the server picks the tick its spawn
                     * lands on, and a one-shot would race that.
                     *
                     * TORIRS_SIM_OPNPC_EVERY=N re-issues the op every N frames
                     * after it first lands — a target that walks away from the
                     * player (a Nylocas Matomenos heading for the Maiden) is never
                     * reached by a single click, and "the player chases it and
                     * kills it" is the scenario a death-animation probe needs. */
                    if( slot >= 0 )
                    {
                        static long every = -1;
                        if( every < 0 )
                        {
                            char const* e = getenv("TORIRS_SIM_OPNPC_EVERY");
                            every = (e && *e) ? strtol(e, NULL, 0) : 0;
                        }
                        sim_opnpc_frame = every > 0 ? host->harness.frame_count + every : -1;
                    }
                }
            }

            /* TORIRS_SIM_RUNSCRIPT="frame,script[,arg0[,arg1...]][;frame,...]":
             * run a clientscript by id at that main-loop frame, with up to four
             * int args.
             *
             * TORIRS_SIM_HOOK covers "click this component", which is the right
             * harness whenever the component exists and its binding is in the
             * tree. This covers the rest: a script reached through a dropdown or a
             * menu whose component is a chore to address, and a script with no
             * binder at all. Same shape as the RUNCLIENTSCRIPT packet path, which
             * is also "run this id with these ints, no component".
             *
             * `3967,12,<mode>` is [clientscript,settings_set_dropdown] on the
             * Display panel's layout row — the case-12 arm that calls 3998 and so
             * the whole Fixed/Classic/Modern remount, from the content's own entry
             * point rather than from 3998 forced by hand. It only reaches 3998 in a
             * cache baked from the tree (docs/gameframe_layout_resize.md §8.3);
             * pristine cache.osrs239 has the arm missing and nothing happens. */
            {
                static char const* rs_cursor = NULL;
                static int rs_init = 0;
                static long rs_frame = -1;
                static long rs_script = 0;
                static int rs_argc = 0;
                static int rs_argv[4];
                if( !rs_init )
                {
                    rs_init = 1;
                    rs_cursor = getenv("TORIRS_SIM_RUNSCRIPT");
                }
                if( rs_frame < 0 && rs_cursor && *rs_cursor )
                {
                    char* end = NULL;
                    rs_frame = strtol(rs_cursor, &end, 0);
                    rs_argc = 0;
                    if( end && *end == ',' )
                    {
                        rs_script = strtol(end + 1, &end, 0);
                        while( rs_argc < 4 && end && *end == ',' )
                            rs_argv[rs_argc++] = (int)strtol(end + 1, &end, 0);
                        rs_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        rs_cursor = NULL;
                        rs_frame = -1;
                    }
                }
                /* TORIRS_SCREENSHOT=<name>: a picture of the frame from the
                 * renderer that is ACTUALLY drawing it -- glReadPixels on the GL
                 * lanes, GetRenderTargetData on D3D9, the canvas on soft3d.
                 *
                 * Distinct from TORIRS_EXIT_BMP, which re-renders through
                 * App_Render into a plain buffer: that is the software rasteriser
                 * no matter which renderer the run selected, so it cannot answer
                 * any question about GPU state and quietly looks like it can.
                 *
                 * TORIRS_SCREENSHOT_FRAME picks when; the default is late enough
                 * to be in the world rather than on the loading bar. */
                {
                    static int shot_done = 0;
                    /* Its own counter. frame_count only advances when
                     * TORIRS_MAX_FRAMES is set -- the ++ sits behind that
                     * short-circuit at the top of the loop -- so keying off it
                     * made this silently never fire in a time-bounded run. */
                    static long shot_frames = 0;
                    char const* shot_name = torirs_env_screenshot();

                    shot_frames++;
                    if( !shot_done && shot_name && *shot_name )
                    {
                        char const* at = getenv("TORIRS_SCREENSHOT_FRAME");
                        long shot_frame = at ? strtol(at, NULL, 0) : 400;
                        if( shot_frames >= shot_frame )
                        {
                            char path[512];
                            shot_done = 1;
                            if( App_RequestScreenshot(
                                    &host->app,
                                    getenv("TORIRS_SCREENSHOT_DIR"),
                                    shot_name,
                                    path,
                                    (int)sizeof(path)) &&
                                path[0] )
                                TORIRS_REPORT("screenshot: queued %s\n", path);
                            else
                                TORIRS_REPORT("screenshot: refused\n");
                        }
                    }
                }
                /* TORIRS_CS2_HARNESS=<cases.json>: run the cross-client case list
                 * once the client is far enough in to have a cache, a host and a
                 * runner, then leave. TORIRS_CS2_HARNESS_FRAME picks how far in;
                 * the default is late enough for login to have completed against
                 * ToriRSServer, because a case that reads a varp needs the varps.
                 * The run ends the way every other headless run here ends, with
                 * TORIRS_MAX_FRAMES — the harness does not invent a second exit
                 * path. */
                {
                    static int harness_done = 0;
                    char const* harness_cases = torirs_env_cs2_harness();
                    if( !harness_done && harness_cases && *harness_cases )
                    {
                        char const* at = getenv("TORIRS_CS2_HARNESS_FRAME");
                        long harness_frame = at ? strtol(at, NULL, 0) : 400;
                        if( host->harness.frame_count >= harness_frame )
                        {
                            char const* out = getenv("TORIRS_CS2_HARNESS_OUT");
                            harness_done = 1;
                            CS2Harness_Run(
                                &host->app.host,
                                MainSim_HarnessDrain,
                                &host->app,
                                harness_cases,
                                out && *out ? out : "/tmp/cs2_harness_c",
                                MainSim_HarnessShot,
                                &host->app);
                        }
                    }
                }

                if( rs_frame >= 0 && host->harness.frame_count >= rs_frame )
                {
                    TORIRS_LOG("sim_runscript: script=%ld argc=%d\n", rs_script, rs_argc);
                    RS_CS2_RunScript(
                        &host->app.host,
                        (int)rs_script,
                        rs_argc > 0 ? rs_argv : NULL,
                        rs_argc,
                        0,
                        NULL,
                        0);
                    rs_frame = -1;
                }
            }

            /*
             * TORIRS_SIM_VARBIT="<frame>,<id>,<value>[;<frame>,<id>,<value>...]":
             * write a client varbit at a frame.
             *
             * The All Settings rows are varbits, and nothing in the cache writes
             * one -- the panel's own row does, through a path that needs a real
             * click on a real mounted panel. That makes every one of the seventy-four
             * Activities rows unverifiable from a headless run without either a
             * click script per row or this. See NXT_CLIENT_PLUGINS.md.
             *
             * Optimistic, i.e. exactly what the panel's write is: the value stands
             * until the server says otherwise, which offline it never does.
             */
            {
                static char const* vb_cursor = NULL;
                static int vb_init = 0;
                static long vb_frame = -1;
                static long vb_id = 0;
                static long vb_value = 0;
                if( !vb_init )
                {
                    vb_init = 1;
                    vb_cursor = getenv("TORIRS_SIM_VARBIT");
                }
                if( vb_frame < 0 && vb_cursor && *vb_cursor )
                {
                    char* end = NULL;
                    vb_frame = strtol(vb_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        vb_id = strtol(end + 1, &end, 0);
                        vb_value = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                        vb_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        vb_cursor = NULL;
                        vb_frame = -1;
                    }
                }
                if( vb_frame >= 0 && host->harness.frame_count >= vb_frame )
                {
                    VarPManager_SetVarbitOptimistic(&host->app.varps, (int)vb_id, (int)vb_value);
                    RS_CS2Host_NotifyVarChanged(&host->app.host, -1);
                    /*
                     * Mirror it to the server too, exactly as a panel click would.
                     *
                     * Ten Activities rows are decided server-side, and this
                     * variable is the only way to reach any row from a headless
                     * run -- nothing in the cache writes these varbits. A simulated
                     * write the server never heard about would leave every one of
                     * those rows untestable, which is the state that made them look
                     * unimplementable in the first place.
                     */
                    RS_CS2Host_QueueSettingsMirror(&host->app.host, (int)vb_id, (int)vb_value);
                    /*
                     * TORIRS_REPORT, not TORIRS_LOG: this is the RECEIPT for a
                     * lever, not narration.
                     *
                     * Every screenshot in tools/porcelain_gate/shots is taken
                     * with an OPT=1 binary, which is -DNDEBUG, which compiles
                     * TORIRS_LOG away -- so the one line that says whether the
                     * write landed, and what the varbit read back as, was
                     * absent from every capture log while `sim_cmd:` beside it
                     * printed. A cannon capture whose threshold row was never
                     * written therefore looked exactly like one whose write had
                     * landed and done nothing, and the reads-back field is what
                     * separates "the profile has no such varbit" from "the
                     * value is too wide for its bits".
                     *
                     * It meets the channel's own test: it prints only because
                     * someone set TORIRS_SIM_VARBIT.
                     */
                    TORIRS_REPORT(
                        "sim_varbit: %ld = %ld (base varp %d, reads back %d)\n",
                        vb_id,
                        vb_value,
                        VarPManager_VarbitBaseVar(&host->app.varps, (int)vb_id),
                        VarPManager_GetVarbit(&host->app.varps, (int)vb_id));
                    vb_frame = -1;
                }
            }

            /* TORIRS_SIM_TYPE="frame,c97,c108,k84": push key events at consecutive
             * main-loop frames starting at `frame`. Same grammar as the pre-loop
             * TORIRS_SIM_KEYS (c<character>, k<OSRS key code>), in-loop for the
             * same reason as TORIRS_SIM_HOOK above — a text prompt a *script*
             * opened does not exist until the panel that opens it is mounted. */
            {
                static char const* type_cursor = NULL;
                static int type_init = 0;
                static long type_frame = -1;
                if( !type_init )
                {
                    type_init = 1;
                    type_cursor = getenv("TORIRS_SIM_TYPE");
                }
                /* Start (or restart, at a ';') a burst: read its frame number. */
                if( type_frame < 0 && type_cursor && *type_cursor )
                {
                    char* end = NULL;
                    type_frame = strtol(type_cursor, &end, 0);
                    type_cursor = (end && *end == ',') ? end + 1 : NULL;
                    if( !type_cursor )
                        type_frame = -1;
                }
                if( type_frame >= 0 && type_cursor && *type_cursor && host->harness.frame_count >= type_frame )
                {
                    char kind = *type_cursor++;
                    char* end = NULL;
                    long val = strtol(type_cursor, &end, 0);

                    if( kind == 'c' )
                        CmdBus_PushKeyEvent(&host->bus, -1, (int32_t)val, 0);
                    else
                        CmdBus_PushKeyEvent(&host->bus, (int32_t)val, 0, 0);
                    TORIRS_REPORT("sim_type: %c%ld at frame %ld\n", kind, val, host->harness.frame_count);

                    if( end && *end == ',' )
                    {
                        type_cursor = end + 1;
                        type_frame = host->harness.frame_count + 1;
                    }
                    else if( end && *end == ';' )
                    {
                        type_cursor = end + 1;
                        type_frame = -1; /* next burst names its own frame */
                    }
                    else
                    {
                        type_cursor = NULL;
                        type_frame = -1;
                    }
                }
            }

            /* TORIRS_SIM_HOTKEY: a chord at a main-loop frame -- grammar and
             * semantics on struct SimHotkey above.
             *
             * Separate from the pre-loop TORIRS_SIM_KEYS block because that one
             * runs before the frame loop and behind App_BootWait; a binding is only
             * live once the tree is baked and App_Interact is running. Pushed on
             * the bus before this iteration's drain, so the press lands in this
             * frame's LibToriRS_Input edges, and the state machine keys on
             * frame_count (not loop iterations), so a frame the SIM_READY clock
             * holds still does not press twice. */
            {
                static struct SimHotkey* hk_entries = NULL;
                static int hk_count = 0;
                static int hk_init = 0;
                static unsigned hk_mods_held = 0;
                if( !hk_init )
                {
                    char const* env = getenv("TORIRS_SIM_HOTKEY");
                    hk_init = 1;
                    if( env && *env )
                        hk_entries = MainSim_HotkeyParse(env, &hk_count);
                }
                if( hk_count > 0 )
                    MainSim_HotkeyStep(&host->bus, hk_entries, hk_count, &hk_mods_held, host->harness.frame_count);
            }

            /* TORIRS_SIM_GESTURE="<frame>,<kind>,<x>,<y>,<a>[,<b>][;...]": the
             * gesture frames (TORIRS_CMD_GESTURE_PAN / _PINCH / _TWIST) at
             * main-loop frames, for photographs of the editor's gestures. The
             * grammar, the phases a run of entries makes and the log line are
             * input/torirs_gesture.h's (ToriRS_SimGestureParse / _Step), where
             * a test holds them. Keyed on frame_count like SIM_HOTKEY above,
             * so a held frame does not push twice; a malformed entry stops the
             * run for the reason a bad chord does. */
            {
                static struct ToriRS_SimGesture* sg_entries = NULL;
                static int sg_count = 0;
                static int sg_init = 0;
                static struct ToriRS_SimGestureState sg_state;
                if( !sg_init )
                {
                    char const* env = getenv("TORIRS_SIM_GESTURE");
                    sg_init = 1;
                    ToriRS_SimGestureStateInit(&sg_state);
                    if( env && *env )
                    {
                        char err[192];
                        int const cap = ToriRS_SimGestureCapacity(env);
                        sg_entries = calloc((size_t)cap, sizeof(*sg_entries));
                        assert(sg_entries);
                        sg_count = ToriRS_SimGestureParse(env, sg_entries, cap, err, sizeof(err));
                        if( sg_count < 0 )
                        {
                            TORIRS_ERR("sim_gesture: %s\n", err);
                            TORIRS_ERR(
                                "sim_gesture: grammar is <frame>,<pan|pan<N>|pinch|twist>,<x>,<y>,"
                                "<a>[,<b>][;...] (pan: dx,dy; pinch: ratio; twist: radians; "
                                "touch-<kind> flags a touchscreen)\n");
                            exit(2);
                        }
                    }
                }
                if( sg_count > 0 )
                    ToriRS_SimGestureStep(sg_entries, sg_count, &sg_state, &host->bus, host->harness.frame_count);
            }

            /* TORIRS_SIM_CMD="frame,text[;frame,text...]": send a `::` command at
             * the given main-loop frame.
             *
             * A content lane's debug procs are the only entry to an encounter that
             * no click can reach — the QBD arena is behind `[debugproc,rs2012qbd]`
             * — and a headless run has no chatbox to type into. The frame number
             * matters: the command is a server script call, so it has to land after
             * login, which SIM_CLICK_AT's own comment explains at length. */
            {
                static char const* cmd_cursor = NULL;
                static int cmd_init = 0;
                if( !cmd_init )
                {
                    cmd_init = 1;
                    cmd_cursor = getenv("TORIRS_SIM_CMD");
                }
                while( cmd_cursor && *cmd_cursor )
                {
                    char* end = NULL;
                    long const at = strtol(cmd_cursor, &end, 0);
                    char const* body;
                    size_t len;

                    if( !end || *end != ',' )
                    {
                        cmd_cursor = NULL;
                        break;
                    }
                    if( host->harness.frame_count < at )
                        break; /* not yet; re-checked next frame */

                    body = end + 1;
                    len = strcspn(body, ";");
                    {
                        char text[128];
                        if( len >= sizeof(text) )
                            len = sizeof(text) - 1;
                        memcpy(text, body, len);
                        text[len] = '\0';
                        App_SendCommand(&host->app, text);
                        /* REPORT, not LOG: a harness that set TORIRS_SIM_CMD wants
                         * to see its commands go out, in the optimized build too. */
                        TORIRS_REPORT("sim_cmd: frame %ld sent ::%s\n", (long)host->harness.frame_count, text);
                    }
                    cmd_cursor = body[len] == ';' ? body + len + 1 : NULL;
                }
            }

            /*
             * TORIRS_SIM_SAFE_AREA="frame,left,top,right,bottom": the device's
             * safe area (TORIRS_CMD_SAFE_AREA), in window pixels of the window
             * the client has then, pushed once at that frame. Only a phone's
             * browser reports one, so this is the headless way to lay the mobile
             * toplevel out around a notch -- and to dump the boxes it gets.
             */
            {
                static int safe_init = 0;
                static long safe_frame = -1;
                static long safe_px[4];
                if( !safe_init )
                {
                    char const* spec = getenv("TORIRS_SIM_SAFE_AREA");
                    safe_init = 1;
                    if( spec && *spec &&
                        sscanf(spec, "%ld,%ld,%ld,%ld,%ld", &safe_frame, &safe_px[0],
                               &safe_px[1], &safe_px[2], &safe_px[3]) != 5 )
                        safe_frame = -1;
                }
                if( safe_frame >= 0 && host->harness.frame_count >= safe_frame )
                {
                    struct ToriRS_CmdSafeArea area = {
                        (int32_t)safe_px[0], (int32_t)safe_px[1], (int32_t)safe_px[2],
                        (int32_t)safe_px[3], host->app.client_scale.window_w, host->app.client_scale.window_h
                    };
                    TORIRS_REPORT(
                        "sim_safe_area: %ld,%ld,%ld,%ld of %dx%d\n", safe_px[0], safe_px[1],
                        safe_px[2], safe_px[3], (int)area.width, (int)area.height);
                    CmdBus_PushSafeArea(&host->bus, &area);
                    safe_frame = -1;
                }
            }

            /*
             * TORIRS_SIM_SONG="frame,id": start a music track at that frame.
             *
             * A track is server-driven -- a content script's `midi_song` -- so
             * a lane whose scripts never reach that op plays nothing, and the
             * longest load chain in the client goes unexercised. That is a
             * measurement hole rather than a content one: the music loader's
             * cost is its round trips (runner telemetry, MusicLoad), and there
             * was no headless way to make it pay them. Same shape and same
             * reason as TORIRS_SIM_CMD above; the frame must land after login,
             * since the load needs the cache the session opened.
             */
            {
                static int song_init = 0;
                static long song_frame = -1;
                static long song_id = -1;
                if( !song_init )
                {
                    char const* spec = getenv("TORIRS_SIM_SONG");
                    song_init = 1;
                    if( spec && *spec )
                    {
                        char* end = NULL;
                        song_frame = strtol(spec, &end, 0);
                        if( end && *end == ',' )
                            song_id = strtol(end + 1, NULL, 0);
                        else
                            song_frame = -1;
                    }
                }
                if( song_id >= 0 && song_frame >= 0 && host->harness.frame_count >= song_frame &&
                    RS_ClientPhase_Ready(&host->app.phase) )
                {
                    TORIRS_REPORT("sim_song: play %ld\n", song_id);
                    App_PlaySong(&host->app, (int)song_id, true, 0, 0);
                    song_id = -1;
                }
            }

            /*
             * TORIRS_SIM_KEYHOLD="<LibToriRS_KeyCode>[,<code>...]": press these
             * keys once, on the first frame, and never release them.
             *
             * Exists for the click sims below, which have no way to say "with
             * shift down" -- and shift is not a decoration on a right click, it is
             * what makes a whole class of rows appear at all. The cache's own
             * client ops ("Mark tile", "Tag") are shift-gated, and without this
             * there is no headless way to reach one.
             *
             * Held rather than pulsed because `key_held` is sticky until a key-up
             * (LibToriRS_Input_End): one press at the top of the run is the whole
             * mechanism, and nothing here ever wants to let go.
             */
            {
                static int keyhold_done = 0;
                static long keyhold_frame = -1;
                /* TORIRS_SIM_KEYHOLD_FRAME=N delays the press to loop iteration N:
                 * a key pressed on frame 1 lands on the title screen, and a held
                 * arrow there rotates no camera. */
                if( keyhold_frame < 0 )
                {
                    char const* at = getenv("TORIRS_SIM_KEYHOLD_FRAME");
                    keyhold_frame = at ? strtol(at, NULL, 0) : 1;
                    if( keyhold_frame < 1 )
                        keyhold_frame = 1;
                }
                if( !keyhold_done && host->harness.frame_count >= keyhold_frame )
                {
                    char const* spec = getenv("TORIRS_SIM_KEYHOLD");
                    keyhold_done = 1;
                    while( spec && *spec )
                    {
                        char* end = NULL;
                        long code = strtol(spec, &end, 0);
                        if( end == spec )
                            break;
                        CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)code);
                        TORIRS_REPORT("sim_keyhold: holding key %ld\n", code);
                        spec = (end && *end == ',') ? end + 1 : NULL;
                    }
                }
            }

            /*
             * TORIRS_SIM_CAMERA_YAW="<0..2047>" with
             * TORIRS_SIM_CAMERA_YAW_FRAME=N: park the follow camera at a known
             * yaw from loop frame N on, so a world overlay can be photographed
             * with its subject IN the viewport instead of beside it.
             *
             * The yaw lives in `orbit`, not in world_camera: the follow step
             * rebuilds world_camera.yaw from orbit.yaw every cycle, so a park
             * written to world_camera survives exactly one render. The
             * pre-loop block below got away with that because it renders and
             * exits; from inside the loop it would simply not turn the camera.
             * yaw_velocity goes to zero with it -- the reference's camera
             * coasts, and a park that leaves a velocity behind drifts away
             * from the angle the drive asked for over the frames that follow.
             *
             * This is the lever the entity-highlighter's live capture needed
             * and did not have. Its three tagged npcs stand 11-12 tiles north
             * and 5-8 tiles east of the only teleport that lane can reach;
             * `wanderrange` keeps them from walking off, which is what the job
             * comment argued, but nothing kept them in FRONT of a camera whose
             * reset yaw looks north -- two of the three projected past the
             * viewport's right edge and the drive had no way to say otherwise.
             */
            {
                static int yaw_done = 0;
                static long yaw_frame = -1;
                static char const* yaw_env = NULL;
                if( yaw_frame < 0 )
                {
                    char const* at = getenv("TORIRS_SIM_CAMERA_YAW_FRAME");
                    yaw_frame = at ? strtol(at, NULL, 0) : 1;
                    if( yaw_frame < 1 )
                        yaw_frame = 1;
                    yaw_env = getenv("TORIRS_SIM_CAMERA_YAW");
                    /* Both knobs or neither: without them there is nothing
                     * to do on any frame. */
                    if( !yaw_env || !at )
                        yaw_done = 1;
                }
                if( !yaw_done && host->harness.frame_count >= yaw_frame )
                {
                    yaw_done = 1;
                    host->app.world_views.frame->orbit.yaw = ToriDraw_NormalizeAngle(
                        (int)strtol(yaw_env, NULL, 0));
                    host->app.world_views.frame->orbit.yaw_velocity = 0;
                    /*
                     * Yaw only, and the pitch is deliberately NOT a second
                     * knob beside it. Measured on this lane: the reset pitch
                     * of 148 puts the highlighter's trio at y=13 and a park at
                     * 190 puts them off the top of the viewport at y=4, so the
                     * pitch band's flat end (128) is worth about four pixels
                     * of headroom and its steep end throws the subject away
                     * entirely. A knob that cannot move the picture in the
                     * direction a drive needs is a knob nobody can use.
                     *
                     * REPORT for the same reason sim_cmd is: a drive that
                     * asked for an angle wants the angle in the optimized
                     * build's log, not only in a debug one.
                     */
                    TORIRS_REPORT(
                        "sim_camera_yaw: frame %ld parked at %d\n",
                        (long)host->harness.frame_count,
                        host->app.world_views.frame->orbit.yaw);
                }
            }

            /* TORIRS_SIM_CLICK_AT="frame,x,y[,right][;frame,x,y...]":
             * inject a mouse click at the given main-loop frame — the
             * live-server harness (the pre-loop SIM_MOUSE_CLICK path runs
             * before login completes, too early to test the world). The
             * move lands 3 frames before the press so the hover pick set
             * (built during render) covers the click position. */
            {
                static char const* sim_at_cursor = NULL;
                static int sim_at_init = 0;
                static long pend_frame = -1, pend_x, pend_y, pend_right;
                if( !sim_at_init )
                {
                    sim_at_init = 1;
                    sim_at_cursor = getenv("TORIRS_SIM_CLICK_AT");
                }
                if( pend_frame < 0 && sim_at_cursor && *sim_at_cursor )
                {
                    char* end = NULL;
                    pend_frame = strtol(sim_at_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        pend_x = strtol(end + 1, &end, 0);
                        pend_y = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                        pend_right = 0;
                        if( end && *end == ',' )
                            pend_right = strtol(end + 1, &end, 0);
                        sim_at_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        sim_at_cursor = NULL;
                        pend_frame = -1;
                    }
                }
                if( pend_frame >= 0 && host->harness.frame_count >= pend_frame )
                {
                    long step = host->harness.frame_count - pend_frame;
                    uint8_t btn = pend_right ? 3 : 1;
                    if( step == 0 )
                    {
                        CmdBus_PushMouseMove(&host->bus, (int)pend_x, (int)pend_y);
                        TORIRS_REPORT(
                            "sim_click_at: frame=%ld move %ld,%ld right=%ld\n",
                            pend_frame,
                            pend_x,
                            pend_y,
                            pend_right);
                    }
                    else if( step == 3 )
                    {
                        CmdBus_PushMouseButton(
                            &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, btn, (int)pend_x, (int)pend_y);
                    }
                    else if( step >= 4 )
                    {
                        CmdBus_PushMouseButton(
                            &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, btn, (int)pend_x, (int)pend_y);
                        TORIRS_REPORT("sim_click_at: released %ld,%ld\n", pend_x, pend_y);
                        pend_frame = -1;
                    }
                }
            }

            /* TORIRS_SIM_CLICK_NPC="frame,npc_type[,right]": click the first live
             * npc of that cache type (-1: any npc) where it is DRAWN, inside the
             * world viewport. The pointer moves to the
             * npc's projected body on the frame, presses three frames later and
             * releases the frame after, like TORIRS_SIM_CLICK_AT; the projection
             * is asked again every frame until the npc is in the scene and on
             * screen. Wandering npcs make a fixed coordinate a coin toss, and a
             * right-click with TORIRS_SIM_KEYHOLD's shift is the only headless
             * way to a plugin's rows on an npc's menu. */
            {
                static int sim_npc_init = 0;
                static long npc_frame = -1, npc_type, npc_right, npc_step = -1;
                static int npc_x, npc_y, npc_followed_type = -1;
                if( !sim_npc_init )
                {
                    char const* spec = getenv("TORIRS_SIM_CLICK_NPC");
                    char* end = NULL;
                    sim_npc_init = 1;
                    if( spec && *spec )
                    {
                        npc_frame = strtol(spec, &end, 0);
                        if( end && *end == ',' )
                        {
                            npc_type = strtol(end + 1, &end, 0);
                            npc_right = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                        }
                        else
                            npc_frame = -1;
                    }
                }
                if( npc_frame >= 0 && host->harness.frame_count >= npc_frame )
                {
                    if( npc_step < 0 )
                    {
                        int found_type = -1;
                        int slot =
                            App_NpcScreenPosition(&host->app, (int)npc_type, &npc_x, &npc_y, &found_type);
                        if( slot >= 0 )
                        {
                            npc_step = 0;
                            npc_followed_type = found_type;
                            CmdBus_PushMouseMove(&host->bus, npc_x, npc_y);
                            TORIRS_REPORT(
                                "sim_click_npc: frame=%ld type=%d slot=%d move %d,%d right=%ld\n",
                                host->harness.frame_count,
                                found_type,
                                slot,
                                npc_x,
                                npc_y,
                                npc_right);
                        }
                    }
                    else
                    {
                        uint8_t btn = npc_right ? 3 : 1;
                        npc_step++;
                        /* Follow the body until the press: a wandering npc walks
                         * out from under a pointer parked three frames earlier,
                         * and the menu then belongs to the ground it stood on. */
                        if( npc_step < 3 )
                        {
                            int follow_type = -1;
                            int follow_x;
                            int follow_y;
                            if( App_NpcScreenPosition(
                                    &host->app, (int)npc_type, &follow_x, &follow_y, &follow_type) >= 0 &&
                                (npc_type >= 0 || follow_type == npc_followed_type) )
                            {
                                npc_x = follow_x;
                                npc_y = follow_y;
                                CmdBus_PushMouseMove(&host->bus, npc_x, npc_y);
                            }
                        }
                        if( npc_step == 3 )
                            CmdBus_PushMouseButton(
                                &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, btn, npc_x, npc_y);
                        else if( npc_step >= 4 )
                        {
                            CmdBus_PushMouseButton(
                                &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, btn, npc_x, npc_y);
                            TORIRS_REPORT("sim_click_npc: released %d,%d\n", npc_x, npc_y);
                            npc_frame = -1;
                        }
                    }
                }
            }

            /* TORIRS_SIM_MENU_ROW="frame,prefix": from that frame on, wait for an
             * open right-click menu with a row whose text starts with `prefix`
             * (colour tags included: "Tag @yel@") and left-click its centre with
             * the same move/press/release cadence as TORIRS_SIM_CLICK_AT. This is
             * how a plugin's retained menu row is picked headlessly: the menu's
             * position follows the click that opened it, so no fixed coordinate
             * can be written down in advance. */
            {
                static int sim_row_init = 0;
                static long row_frame = -1, row_step = -1;
                static char row_prefix[64];
                static int row_x, row_y;
                if( !sim_row_init )
                {
                    char const* spec = getenv("TORIRS_SIM_MENU_ROW");
                    char* end = NULL;
                    sim_row_init = 1;
                    if( spec && *spec )
                    {
                        row_frame = strtol(spec, &end, 0);
                        if( end && *end == ',' )
                            snprintf(row_prefix, sizeof(row_prefix), "%s", end + 1);
                        else
                            row_frame = -1;
                    }
                }
                if( row_frame >= 0 && host->harness.frame_count >= row_frame )
                {
                    if( row_step < 0 )
                    {
                        char text[128];
                        if( App_MinimenuRowCenter(
                                &host->app, row_prefix, &row_x, &row_y, text, sizeof(text)) )
                        {
                            row_step = 0;
                            CmdBus_PushMouseMove(&host->bus, row_x, row_y);
                            TORIRS_REPORT(
                                "sim_menu_row: frame=%ld row '%s' move %d,%d\n",
                                host->harness.frame_count,
                                text,
                                row_x,
                                row_y);
                        }
                    }
                    else
                    {
                        row_step++;
                        if( row_step == 3 )
                            CmdBus_PushMouseButton(
                                &host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, 1, row_x, row_y);
                        else if( row_step >= 4 )
                        {
                            CmdBus_PushMouseButton(
                                &host->bus, TORIRS_CMD_INPUT_MOUSE_UP, 1, row_x, row_y);
                            TORIRS_REPORT("sim_menu_row: released %d,%d\n", row_x, row_y);
                            row_frame = -1;
                        }
                    }
                }
            }

            /* TORIRS_SIM_MOVE_AT="frame,x,y[;frame,x,y...]": park the pointer at a
             * main-loop frame WITHOUT pressing anything. The hover-driven native
             * paths (the cache's mouse-over highlight groups, tooltips, hover
             * colours) need the pointer over a subject for many frames; a click
             * would also walk, talk or open a menu and change what is being
             * measured. */
            {
                static char const* sim_move_cursor = NULL;
                static int sim_move_init = 0;
                static long move_frame = -1, move_x, move_y;
                if( !sim_move_init )
                {
                    sim_move_init = 1;
                    sim_move_cursor = getenv("TORIRS_SIM_MOVE_AT");
                }
                if( move_frame < 0 && sim_move_cursor && *sim_move_cursor )
                {
                    char* end = NULL;
                    move_frame = strtol(sim_move_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        move_x = strtol(end + 1, &end, 0);
                        move_y = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
                        sim_move_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        sim_move_cursor = NULL;
                        move_frame = -1;
                    }
                }
                if( move_frame >= 0 && host->harness.frame_count >= move_frame )
                {
                    CmdBus_PushMouseMove(&host->bus, (int)move_x, (int)move_y);
                    TORIRS_REPORT(
                        "sim_move_at: frame=%ld move %ld,%ld\n", move_frame, move_x, move_y);
                    move_frame = -1;
                }
            }

            /* TORIRS_SIM_RESIZE="frame,WxH[;frame,WxH...]": inject a window
             * resize at the given main-loop frame. The only way to exercise
             * the resize path headlessly — SDL_VIDEODRIVER=dummy never
             * delivers a real SDL_WINDOWEVENT_SIZE_CHANGED, and the whole
             * point of the path is what the gameframe's onResize scripts do
             * after it, which is not observable from the window at all. */
            {
                static char const* sim_resize_cursor = NULL;
                static int sim_resize_init = 0;
                static long rz_frame = -1, rz_w, rz_h;
                if( !sim_resize_init )
                {
                    sim_resize_init = 1;
                    sim_resize_cursor = getenv("TORIRS_SIM_RESIZE");
                }
                if( rz_frame < 0 && sim_resize_cursor && *sim_resize_cursor )
                {
                    char* end = NULL;
                    rz_frame = strtol(sim_resize_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        rz_w = strtol(end + 1, &end, 0);
                        rz_h = (end && *end) ? strtol(end + 1, &end, 0) : 0;
                        sim_resize_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        sim_resize_cursor = NULL;
                        rz_frame = -1;
                    }
                    if( rz_w <= 0 || rz_h <= 0 )
                        rz_frame = -1;
                }
                if( rz_frame >= 0 && host->harness.frame_count >= rz_frame )
                {
                    TORIRS_LOG("sim_resize: frame=%ld %ldx%ld\n", rz_frame, rz_w, rz_h);
                    CmdBus_PushWindowResize(&host->bus, (int32_t)rz_w, (int32_t)rz_h);
                    rz_frame = -1;
                }
            }

            /* TORIRS_SIM_WINDOW="frame,WxH[;frame,WxH...]": drag the WINDOW's
             * corner, rather than pushing a canvas resize onto the bus.
             *
             * The difference from TORIRS_SIM_RESIZE above is the whole
             * fixed-vs-resizable question: this touches only the OS window, so
             * whether the client relayouts or keeps letterboxing a 765x503 canvas
             * is decided by the follow gate exactly as it is for a real user drag.
             * TORIRS_SIM_RESIZE walks straight past that gate and therefore cannot
             * tell the two modes apart. */
            {
                static char const* sim_window_cursor = NULL;
                static int sim_window_init = 0;
                static long wz_frame = -1, wz_w, wz_h;
                if( !sim_window_init )
                {
                    sim_window_init = 1;
                    sim_window_cursor = getenv("TORIRS_SIM_WINDOW");
                }
                if( wz_frame < 0 && sim_window_cursor && *sim_window_cursor )
                {
                    char* end = NULL;
                    wz_frame = strtol(sim_window_cursor, &end, 0);
                    if( end && *end == ',' )
                    {
                        wz_w = strtol(end + 1, &end, 0);
                        wz_h = (end && *end) ? strtol(end + 1, &end, 0) : 0;
                        sim_window_cursor = (end && *end == ';') ? end + 1 : NULL;
                    }
                    else
                    {
                        sim_window_cursor = NULL;
                        wz_frame = -1;
                    }
                    if( wz_w <= 0 || wz_h <= 0 )
                        wz_frame = -1;
                }
                if( wz_frame >= 0 && host->harness.frame_count >= wz_frame )
                {
                    TORIRS_LOG("sim_window: frame=%ld %ldx%ld\n", wz_frame, wz_w, wz_h);
                    PlatformWindow_SetWindowSize(host->platform, (int)wz_w, (int)wz_h);
                    wz_frame = -1;
                }
            }
        }
    }

#if !defined(TORIRS_PLATFORM_WEB)
    if( host->executor_cfg.js5_enabled &&
        PlatformXIO_Js5Pump(host->app.frame_runner.px, PlatformWindow_Ticks64()) < 0 )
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
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_COMMAND_DRAIN)
    {
        if( host->input_frame_pending )
            LibToriRS_Input_Continue(host->input, now);
        else
            LibToriRS_Input_Begin(host->input, now);
        App_DrainCommands(&host->app, &host->bus, host->input);
        LibToriRS_Input_End(host->input);
        MainTrace_HotkeyDebugEdges(host->input, host->harness.frame_count);
    }

    /* Reconcile the presentation surfaces with the canvas the drain just
     * settled on. The canvas is the authority (App_SetCanvasSize clamps it to a
     * floor the window does not respect), so the backbuffer is sized from it
     * and never from the raw window — App_Render writes exactly
     * UITREE_LAYOUT_ROOT_W x _H ints, so any disagreement here is a buffer
     * overrun rather than a cosmetic bug. Below the floor the window letterboxes
     * the clamped canvas, which is also what fixed mode does. */
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_SURFACE_SYNC)
    {
        /*
         * The touch marker is sized in POINTS, so it follows the DISPLAY's
         * density and not the chrome ladder below.
         *
         * Those are two different questions, and the ladder answers the other
         * one: it asks how much ROOM there is and scales panels to fill it, so
         * on a large 1x window it returns 2 or 3 with no display density
         * involved at all. A marker has nothing to do with room -- it is sized
         * against the finger that made it -- so it takes the raw density and
         * lets the chrome take the product. Idempotent, and unconditional for
         * the same reason the block below is: a window dragged onto a display
         * of a different density raises no event that says so.
         */
        ToriRSInkwell_SetDensity(PlatformWindow_PixelDensity(host->platform));

        /*
         * On this platform the pointer IS a finger, so the finger may turn the
         * camera whatever the revision's desktop `controls=` list says.
         *
         * Set here rather than compiled into app.c so a desktop run can turn it
         * on -- a touchscreen laptop, or a test that wants the gesture without
         * a phone -- and so app.c is left stating the rule instead of the
         * platform. @see platform/device_caps.h.
         */
#if defined(TORIRS_PLATFORM_ANDROID)
        DeviceCaps_SetTouchCamera(&host->app.device_caps, 1);
#elif defined(TORIRS_PLATFORM_WEB)
        DeviceCaps_SetTouchCamera(&host->app.device_caps, PlatformWeb_MobileDevice() != 0);
#endif
        /*
         * touch_ui is NOT set here any more, and neither is touch_scroll.
         *
         * Both are resolved in App_Init, beside the clientscript identity
         * they follow. This block runs from the frame loop, which is after
         * PluginHost_Start, so the capability a plugin reads at on_start --
         * the only place a key declaration can be made -- was false on every
         * lane and true from frame one onwards, with nobody listening by
         * then. Measured: CAPPROBE at=start touch=0, at=frame60 touch=1.
         */

        /* Cheap and unconditional: a window dragged from a Retina display to
         * an ordinary one changes density with no event that says so, and
         * App_SetChromeScale returns immediately when nothing moved. */
        /* Every frame, whatever pinned it: a drag onto a display of a
         * different ratio re-picks the scale (dynamic, unset), and the
         * editor's View > Chrome scale lands the frame after it was chosen.
         * A pin re-derives the same value and changes nothing. */
        {
            int const q = MainCanvas_ChromeScaleQ(&host->app, host->platform, host->app.cfg.chrome_scale);
            if( MainCanvas_ChromeScaleApply(&host->app, host->platform, q) && getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_LOG(
                    "chrome: scale %d%% (canvas %dx%d, display %d%%)\n",
                    ToriRSChromeScaleQ_Percent(q),
                    UITREE_LAYOUT_ROOT_W,
                    UITREE_LAYOUT_ROOT_H,
                    PlatformWindow_ChromeDensityPercent(host->platform));
        }
        /*
         * The layout is the pointer's space and the frame's shape; the
         * buffer is what the renderer draws. A GPU renderer sizes its own
         * target from the same arithmetic (ClientScale_Present), so only the
         * software buffer is sized here -- to the render size, which is the
         * layout only at 100% interface scaling.
         */
        PlatformWindow_SetLayoutSize(host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        {
            int buffer_w = UITREE_LAYOUT_ROOT_W;
            int buffer_h = UITREE_LAYOUT_ROOT_H;
            bool gpu = false;
#if defined(TORIRS_HAVE_D3D9)
            gpu = gpu || host->renderer.d3d9;
#endif
#if defined(TORIRS_HAVE_GL3)
            gpu = gpu || host->renderer.gl3;
#endif
#if defined(TORIRS_HAVE_GLES2)
            gpu = gpu || host->renderer.gles2;
#endif
            if( !gpu )
                MainRenderer_SoftwareBufferSize(&host->app, host->platform, &buffer_w, &buffer_h);
            PlatformWindow_Resize(host->platform, buffer_w, buffer_h);
        }
#if defined(TORIRS_HAVE_D3D9)
        if( host->renderer.d3d9 )
            ToriPlatformWin32_Renderer_D3D9_SetViewport(host->renderer.d3d9, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GL3)
        if( host->renderer.gl3 )
            ToriPlatformSDL2_Renderer_GL3_SetViewport(host->renderer.gl3, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GLES2)
        if( host->renderer.gles2 )
            ToriPlatformAndroid_Renderer_GLES2_SetViewport(host->renderer.gles2, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_WEBGL2)
        if( host->renderer.webgl2 )
            ToriPlatformWeb_Renderer_WebGL2_SetViewport(host->renderer.webgl2, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_WEBGL1)
        if( host->renderer.webgl1 )
            ToriPlatformWeb_Renderer_WebGL1_SetViewport(host->renderer.webgl1, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GLES3)
        if( host->renderer.gles3 )
            ToriPlatformAndroid_Renderer_GLES3_SetViewport(host->renderer.gles3, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
    }

    app_redraw = 0;
    if( host->loop_trace.frames == 0 )
        host->loop_trace.cycle_start = FrameClockSerial_LogicCycle(&host->app.frame_clock.serial);
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_APP_RUN)
    {
        /* The frame's time on the replay's speed limit: the wall clock's own
         * unless a replay is sped up (App_SpeedScaleSet). */
        app_redraw = App_RunOnce(&host->app, App_SpeedScaleClock(logic_now), host->input);
        app_committed = app_redraw;
        main_boot_bar_report(host, app_committed);
        if( host->loop_trace.start_us == 0 )
            host->loop_trace.start_us = PlatformWindow_TicksUs();
        host->loop_trace.frames++;
        if( app_committed )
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
                app_redraw = 0;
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
        if( app_redraw && !host->pacing.uncapped && !host->cmd_replay && !App_FrameLocked() &&
            (App_AsyncPending(&host->app) || draw_period_ms > host->pacing.frame_pacer.period_ms) )
        {
            uint64_t const draw_now = PlatformWindow_Ticks64();
            if( draw_now < next_draw_ms )
                app_redraw = 0;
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
    int const surfaceless = !PlatformWindow_CanPresent(host->platform);
    if( surfaceless )
        app_redraw = 0;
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
        static int debug_draw = -1;
        static int debug_frames = 0;
        static int debug_rendered = 0;
        static uint64_t debug_work_us = 0;
        static int debug_work_frames = 0;
        if( debug_draw < 0 )
            debug_draw = getenv("TORIRS_SWAP_DEBUG") != NULL;
        if( debug_draw )
        {
            debug_rendered += app_redraw ? 1 : 0;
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
                fprintf(
                    stderr,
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
            app_redraw = 1;
        /* Only the software lane can skip. A retained (GPU) renderer learns
         * the scene from the load events the draw drains, and a skipped
         * frame would leave them to pile up against the queue's cap and be
         * dropped; Soft3D reads the scene directly, so the skipped frame's
         * own ToriDraw_SceneFrameEnd below is all it is owed. A replay seek's
         * held frame is the exception where the renderer can be handed its
         * events without a frame (MainRenderer_LearnHeldFrame): it is not
         * drawn on that lane either. */
        int const retained = !MainRenderer_IsSoftware(host->renderer.active);

        hidden_skip = main_hidden_skip_draw(host, content_draw, retained);
        held_learns = (RenderSkip_Held(&host->app.render_skip) || hidden_skip) && retained && MainRenderer_CanLearnHeldFrame(host);
        app_redraw = App_RenderSkipFrame(&host->app, app_redraw, content_draw || (retained && !held_learns));
        if( hidden_skip )
            app_redraw = 0;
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
            ToriRS_SurfacePlan_Frame(&host->renderer.surface_plan, !surfaceless, retained, app_redraw);

        if( !surface_frame.draw )
            app_redraw = 0;
        surfaceless_spend = surface_frame.spend;
        if( surface_frame.rebake )
            MainRenderer_Rebake(host, frames_without);
    }
    MainTrace_Surfaceless(host, surfaceless, surfaceless_spend);
    /* The runner camera split: the offscreen runner frame a driver push owed
     * is drawn here, BEFORE the presented one (one branch while detached). */
    MainCanvas_ViewSplitStep(host, app_committed);
    if( app_redraw )
    {
        /* The presented frame is drawn -- and picked, at the physical pointer
         * -- through the presented view (the watcher's while a script is
         * attached, the only view otherwise). */
        host->app.world_views.frame = App_PresentedView(&host->app);
        if( host->app.world_views.split.attached )
            host->app.world_views.split.presented_frames++;
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_DISPLAY)
        {
            MainPresent_Frame(host, 
                &host->app, host->platform, host->renderer.gl3, host->renderer.d3d9, host->renderer.gles2, host->renderer.webgl2, host->renderer.webgl1, host->renderer.gles3,
                MainRenderer_ActiveIsDepth(host), MainRenderer_ActiveOsrs(host));
        }
        host->app.world_views.frame = App_RunnerView(&host->app);
    }
    else if( hidden_skip || surfaceless_spend || App_RenderSkipEnabled(&host->app) || RenderSkip_Held(&host->app.render_skip) )
    {
        /* Not drawn, on a lane that learns the scene from its draws: what the
         * draw would have handed it, without the draw. */
        if( held_learns )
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
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
            MainPresent_Retained(host->platform, host->renderer.gl3, host->renderer.d3d9, host->renderer.gles2, host->renderer.webgl2, host->renderer.webgl1, host->renderer.gles3);
        }
    }

    MainCanvas_ViewSplitTrace(host);
    /* Here, after the present: a frame is never half drawn by one renderer
     * and finished by another, and the drawn frame has just emptied the scene
     * queue the new renderer's replay goes into. */
    MainRenderer_FollowRequest(host);

    /* Fixed mode: script 5355 carves the popout strip from the canvas. Grow the
     * canvas by the measured strip so the classic frame stays APP_CANVAS_MIN_W
     * and the strip sits outside it. Must run after App_RunOnce so open/close
     * layout (5354) has already widened/collapsed the strip. The next frame's
     * drain/resize/present picks up the new size. */
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_WINDOW_SYNC)
    {
        /* "Interface scaling" (device option 27) on a RESIZABLE lane shrinks the
         * canvas the window is letterboxed from, so it is a canvas change and
         * nothing else — no window call, and no bus round trip, because the
         * click that caused it is already in the recorded stream and the canvas
         * is a pure function of it and the window size. The surface reconcile
         * at the top of the next frame picks up the new backbuffer size.
         *
         * A FIXED lane cannot shrink its canvas, so the branch below grows the
         * window instead. */
        /* The display the window is on, before the scale is synced against it:
         * a window dragged to a monitor of another density re-lays out in the
         * same frame. */
        App_SetDisplayDensity(&host->app, PlatformWindow_DisplayDensityPercent(host->platform));
        App_SyncClientScale(&host->app);

        /* The inset sync runs first and unconditionally: a `&&`/`||` that
         * short-circuited past it would stop the strip from ever measuring. */
        int const fixed_inset_changed =
            App_WindowMode(&host->app) == CS2VM_WINDOW_MODE_FIXED ? App_SyncFixedChromeInset(&host->app) : 0;
        if( App_WindowMode(&host->app) == CS2VM_WINDOW_MODE_FIXED &&
            (fixed_inset_changed || host->app.host.client_scale_dirty) )
        {
            int const window_w = App_FixedWindowWidth(&host->app);
            int const window_h = App_FixedWindowHeight(&host->app);
            host->app.host.client_scale_dirty = false;
            /*
             * Clearing the follow gate IS the snap: with follow=false the
             * platform states the floor and sizes the window to it, in that
             * order, and it is the one path that caps both at the display.
             * The frame times the interface scale is not a size any display
             * has to hold -- at 300% it is 2295x1509 points, and the window
             * that came back from a screen change was larger than the desk,
             * with a minimum size to match. @see platform_window.h.
             *
             * It also has to run BEFORE anything else resizes the window:
             * leaving resizable is where the platform records the size to
             * hand back on the way in again (`resizable_w`), and it records
             * what SDL reports at that moment. A snap first meant it read the
             * already-snapped 765x503, remembered nothing, and a later return
             * to resizable restored the fixed frame's size instead of the
             * window the user had. Visible the moment a lane pins fixed
             * before a resizable plugin frame commits: the Modern Resizable
             * layout came up in a 765x503 window on a 1200x800 desktop.
             */
            PlatformWindow_SetCanvasFollowsWindow(host->platform, &host->bus, false, window_w, window_h);
            if( getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_REPORT(
                    "fixed-chrome: canvas %dx%d window %dx%d (scale %d%%)\n",
                    UITREE_LAYOUT_ROOT_W,
                    UITREE_LAYOUT_ROOT_H,
                    window_w,
                    window_h,
                    RS_CS2Host_UiScalePercent(&host->app.host));
        }
        /*
         * Resizable mode: the SAME strip, carved from a canvas nobody grew.
         *
         * Both resizable toplevels dock interface 728's rail inside the canvas
         * and lay themselves out beside it, so a window at the 765x503 minimum
         * gave the frame 723 columns -- below the floor the whole frame is
         * authored to, and the chatbox ran under the sidebar. The floor is the
         * frame's, so the WINDOW has to carry the strip on top of it at 100%;
         * when it is too small for that, ask the window for it, exactly as the
         * fixed branch does. A window that refuses (maximised, or no room on
         * the display) lays the frame out in what it has.
         *
         * The floor is the frame at the CHOSEN interface scale, and it is the
         * window's minimum as well as a growth: at 100% only, a 200% scale on
         * a Retina display laid the login screen out in a quarter of itself.
         * The platform caps it at the display; what that leaves short, the
         * layout lowers the scale for (platform/client_scale.h rule 5).
         *
         * The window is asked in points: on a 2x display the two differ by the
         * density, and asking for pixels there would double a window that only
         * needed 42 more columns.
         */
        else
        {
            int floor_w = 0;
            int floor_h = 0;
            if( App_ResizableWindowFloor(&host->app, &floor_w, &floor_h) )
            {
                int const density = PlatformWindow_DisplayDensityPercent(host->platform);
                assert(density > 0);
                PlatformWindow_SetGameAreaFloor(
                    host->platform,
                    (int)(((long long)floor_w * 100 + density - 1) / density),
                    (int)(((long long)floor_h * 100 + density - 1) / density));
            }
        }

        /*
         * A clientscript changed the window mode (the Display panel's client-mode
         * dropdown is [clientscript,settings_client_mode], and its whole body is
         * setwindowmode + setdefaultwindowmode). The App cannot act on it — it has
         * no window — so the shell does:
         *
         *   resizable -> the canvas tracks the window from now on, starting with
         *                the size the window already is
         *   fixed     -> stop tracking and pin the canvas back to the fixed frame,
         *                which the window then letterboxes
         *
         * Both go out as TORIRS_CMD_WINDOW_RESIZE rather than a direct call, so a
         * mode flip is in the recorded stream and replays at the frame it happened.
         */
        {
            int keyboard_on = 0;
            if( App_TakeTextInputChange(&host->app, &keyboard_on) )
                PlatformWindow_SetTextInput(host->platform, keyboard_on);
        }
        {
            /* The login form for a browser's password manager: only changes
             * cross, and only the browser does anything with them. */
            struct PlatformCredentialForm credential_form;
            if( App_TakeCredentialForm(&host->app, &credential_form) )
                PlatformWindow_SetCredentialForm(host->platform, &credential_form);
        }
        {
            char url[512];
            if( App_TakeOpenUrl(&host->app, url, (int)sizeof(url)) )
            {
                /* A replay's URL_OPEN is what a server once sent the session
                 * that was recorded. Playing it back must not act on the
                 * viewer's browser: every headless replay run opened a tab. */
                if( host->rsprox_replay.path )
                    TORIRS_LOG("replay: URL_OPEN dropped '%s'\n", url);
                else
                    PlatformWindow_OpenUrl(host->platform, url);
            }
        }
        {
            /*
             * TORIRS_SHOT_TICKS=<t1,t2,...> with TORIRS_SHOT_TICK_PREFIX=<path>:
             * photograph the presented frame once the server tick counter has
             * reached each tick, to <path>_<tick>.bmp. Keyed by tick rather than
             * by frame (TORIRS_PRESENT_BMP_FRAME) so two runs that applied the
             * same packets at different frames -- a background rebuild's hold
             * moves every later packet -- are photographed at the same state.
             * Diagnostics.
             */
            static char const* ticks = NULL;
            static int ticks_read;
            if( !ticks_read )
            {
                ticks_read = 1;
                ticks = getenv("TORIRS_SHOT_TICKS");
            }
            while( ticks && *ticks )
            {
                long const tick = strtol(ticks, NULL, 10);
                char path[1024];

                if( (long)RS_ServerTick_Serial(&host->app.server_tick) < tick || !App_WorldSettled(&host->app) )
                    break;
                snprintf(
                    path,
                    sizeof(path),
                    "%s_%ld.bmp",
                    getenv("TORIRS_SHOT_TICK_PREFIX") ? getenv("TORIRS_SHOT_TICK_PREFIX") : "shot",
                    tick);
                PlatformWindow_RequestCapture(host->platform, path);
                TORIRS_LOG("shot_tick: tick %ld at server tick %u -> %s\n", tick, RS_ServerTick_Serial(&host->app.server_tick), path);
                ticks = strchr(ticks, ',');
                if( ticks )
                    ticks++;
                break;
            }
        }
        {
            /* The App's requests of the platform. */
            struct ToriRS_CmdHeader header;
            static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
            while( CmdBus_Pop(&host->platform_bus, &header, payload) )
            {
                if( header.type == TORIRS_CMD_PLATFORM_PLUGIN_CHROME )
                {
                    struct ToriRS_CmdPluginChrome request;
                    assert(header.length == sizeof(request));
                    memcpy(&request, payload, sizeof(request));
                    TORIRS_LOG("plugin chrome: platform asked for the %s\n",
                        request.style == TORIRS_PLUGIN_CHROME_EDGE_TAB ? "edge tab" : "sidebar");
                    PlatformWindow_PluginChromeShow(host->platform, request.style);
                }
                else if( header.type == TORIRS_CMD_PLATFORM_CORNER_YIELD )
                {
                    struct ToriRS_CmdCornerYield request;
                    assert(header.length == sizeof(request));
                    memcpy(&request, payload, sizeof(request));
                    TORIRS_LOG("plugin chrome: the game %s the tab's corner\n",
                        request.yield ? "takes" : "gives back");
                    PlatformWindow_PluginCornerYield(host->platform, request.yield);
                }
            }
        }
        /* The device lock's report and chat line (app/app_device_lock.h),
         * before the window mode drain so a refused switch never reaches it. */
        App_DeviceLockTick(&host->app);
        /* TORIRS_SCENE_EXPORT=<path> (app/app_scene_export.c): the scene's
         * geometry, once, ~150 frames after the load settles. */
        {
            static int scene_export_wait = -1;
            char const* export_path = torirs_env_scene_export();
            if( export_path && scene_export_wait != -2 && host->app.world && host->app.world->load_complete &&
                !App_AsyncPending(&host->app) )
            {
                if( scene_export_wait < 0 )
                    scene_export_wait = 150;
                else if( --scene_export_wait == 0 )
                {
                    App_SceneExport(&host->app, export_path);
                    scene_export_wait = -2;
                }
            }
        }
        {
            int new_mode = 0;
            if( App_TakeWindowModeChange(&host->app, &new_mode) )
            {
                bool const resizable = new_mode == CS2VM_WINDOW_MODE_RESIZABLE;
                TORIRS_LOG("windowmode: %s\n", resizable ? "resizable" : "fixed");
                /* Resizable reads these as the window's floor only; fixed
                 * snaps the window to them, so they carry the scale. */
                PlatformWindow_SetCanvasFollowsWindow(
                    host->platform,
                    &host->bus,
                    resizable,
                    resizable ? APP_CANVAS_MIN_W : App_FixedWindowWidth(&host->app),
                    resizable ? APP_CANVAS_MIN_H : App_FixedWindowHeight(&host->app));
                if( !resizable )
                    CmdBus_PushWindowResize(&host->bus, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
                /* Strip inset is applied next frame once layout has measured it. */
            }
            {
                int layout_mode = 0;
                if( App_TakeClientLayoutChange(&host->app, &layout_mode) )
                {
                    TORIRS_LOG("client_layout: mode=%d\n", layout_mode);
                    if( host->app.net && host->app.net->state == TORIRS_NET_GAME )
                    {
                        uint8_t nsbuf[32];
                        int nslen = net_out_window_status(
                            host->app.net->rev,
                            host->app.net->random_out,
                            nsbuf,
                            (int)sizeof(nsbuf),
                            layout_mode,
                            UITREE_LAYOUT_ROOT_W,
                            UITREE_LAYOUT_ROOT_H);
                        if( nslen > 0 )
                            ToriRS_Network_SendRaw(host->app.net, nsbuf, nslen);
                    }
                }
            }
        }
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
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_FRAME_POST)
    {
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
    }
    /* Close the work timer before pacing sleeps — otherwise capped runs always
     * report ~20 ms (sleep fills the residual) and uncapped Delay(1) adds a
     * flat 1 ms that hides real drift. */
    TORIRS_PERF_FRAME_END();
    /* Whatever this frame had to say leaves as one write, after the work timer
     * closed and before the pacing wait absorbs it. Free on a frame that logged
     * nothing: fflush on an empty buffer writes nothing. See the setvbuf in
     * main(). */
    fflush(stderr);
    App_NoteFrameTime(&host->app, PlatformWindow_TicksUs() - frame_start_us);
#if defined(TORIRS_FRAME_TIMES)
    ToriRS_FrameTimes_End(PlatformWindow_TicksUs());
#endif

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
            if( app_redraw )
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
    /* The browser paces us: emscripten_set_main_loop is backed by
     * requestAnimationFrame, and a blocking sleep here would stall the page's
     * whole main thread rather than yield it. */
#if !defined(__EMSCRIPTEN__)
    /* The frame cap. The selected pacer owns where the wait ends: the deadline
     * pacer returns an absolute deadline, so an early wakeup is retried and the
     * frame's complete workload counts against its 20 ms budget; the GameShell
     * pacer returns now-plus-`del`, which is a duration and cannot recover the
     * time an overrun cost. --uncapped performs no artificial wait at all. */
    /*
     * The cap paces the screen, not the pipeline.
     *
     * App_RunOnce pumps the parallel queue to a standstill every frame (no
     * bound: APP_ASYNC_STEP_LIMIT is a runaway backstop that aborts), and it
     * ends with work left only when that work waits -- on a read the
     * platform has not answered, or on a join. Sleeping out the rest of the
     * frame then would make the frame cap decide when those answers are
     * taken up, which on a cold boot is the client's whole world download:
     * the reason an uncapped run once reached the world visibly sooner than
     * a capped one on the same machine. Nor does it go straight on: work
     * that only waits cannot be moved by another frame, and a loop that
     * went round again for it spun the parallel queue against reads still
     * on the wire. So the wait is decided by what is queued
     * (ToriRS_Pacer_LoopWait, pacer.h): nothing -- the ordinary sleep; work
     * that can run now (the boot asked for its next frame) -- no wait; work
     * that only waits -- the wait slept in naps with a pump between them
     * (MainPacing_WaitNapping), ended the moment a pump moves anything.
     *
     * The background queue's slack below is taken whenever the loop waits.
     * A frame that does not wait gives it the floor slice alone
     * (app_run_background_floor), which every App_RunOnce pays.
     */
    ContentTest_End(&host->app, host->sock);
    {
        struct ToriRS_LoopWaitInput const wait_in = {
            .uncapped = host->pacing.uncapped,
            .replay = host->cmd_replay ? 1 : 0,
            .content_test = ContentTest_Enabled() ? 1 : 0,
            .async_pending = App_AsyncPending(&host->app),
            .async_runnable = App_AsyncRunnable(&host->app),
            .main_waits_on_read = App_MainQueueWaitsOnRead(&host->app),
        };
        loop_wait = ToriRS_Pacer_LoopWait(&wait_in);
    }
    /* TORIRS_LOOP_NAP=0: the A/B for the nap -- work that only waits goes
     * straight into the next frame, as the loop did before it napped. */
    {
        static int nap = -1;
        if( nap < 0 )
        {
            char const* env = getenv("TORIRS_LOOP_NAP");
            nap = env && env[0] == '0' ? 0 : 1;
        }
        if( loop_wait == TORIRS_LOOP_WAIT_NAP && !nap )
            loop_wait = TORIRS_LOOP_WAIT_NONE;
    }
    host->loop_trace.waits[loop_wait]++;
    if( TaskRunner_ContractTrace() >= 3 )
        fprintf(
            stderr,
            "queue_contract: trace loop frame t=%.3fs committed=%d wait=%s pending=%d runnable=%d main_read=%d "
            "main_head=%s\n",
            (double)(PlatformWindow_TicksUs() - host->loop_trace.start_us) / 1e6,
            app_committed,
            ToriRS_Pacer_LoopWaitName(loop_wait),
            App_AsyncPending(&host->app),
            App_AsyncRunnable(&host->app),
            App_MainQueueWaitsOnRead(&host->app),
            host->app.packet_runner.queue->head ? host->app.packet_runner.queue->head->name : "-");
    if( loop_wait != TORIRS_LOOP_WAIT_NONE )
    {
        uint64_t pace_begin_us = PlatformWindow_TicksUs();
        /*
         * A frame-locked client pays one logic cycle a frame whatever the
         * pacer asks for (app_frame.c), so GameShell's catch-up -- a 1 ms wait
         * while it believes extra cycles are making up the time -- only runs
         * the frame clock ahead of the wall. In a party that lands the leader
         * on every boundary as a stall waiting for READY, and the stall itself
         * reads as the next overrun.
         */
        uint64_t wait_until_ms =
            App_FrameLocked()
                ? ToriRS_Pacer_LockedDeadline(&host->pacing.frame_pacer, PlatformWindow_Ticks64())
                : ToriRS_Pacer_WaitDeadline(&host->pacing.frame_pacer, frame_start_ms, PlatformWindow_Ticks64());

        /* The slack before the deadline is the background queue's before it
         * is the sleep's: work nothing in the frame waits on, run until the
         * frame would have woken anyway (App_RunBackground; nothing queued
         * costs nothing). The pace timer restarts after it, so the PACE stage
         * stays the wait and not the work. */
        MainPacing_GiveBackgroundSlack(host, wait_until_ms);
        pace_begin_us = PlatformWindow_TicksUs();

        if( host->pacing.pace_spin )
        {
            /* TORIRS_PACE_SPIN=1 holds the core busy across the wait instead of
             * sleeping. Diagnostic only — it pins a core at 100% — but it is the
             * only way to separate the cap's own cost from the cost of resuming
             * a CPU that Windows parked during the sleep. */
            while( PlatformWindow_Ticks64() < wait_until_ms )
                ;
        }
        else if( loop_wait == TORIRS_LOOP_WAIT_NAP )
            MainPacing_WaitNapping(host, wait_until_ms);
        else
            PlatformWindow_SleepUntil(wait_until_ms);

        {
            uint64_t const pace_end_us = PlatformWindow_TicksUs();
            TORIRS_PERF_CARRY(TORIRS_PERF_STAGE_PACE, (pace_end_us - pace_begin_us) * 1000u);
            ToriRS_Pacer_NoteFrame(&host->pacing.frame_pacer, pace_end_us, pace_end_us - pace_begin_us);
        }
    }
#else
    /* The browser has no wait to fill, so its slack is what is left after
     * this frame's work before the next frame is due: the background queue's
     * (App_RunBackground). Due is the draw period from the frame's start and,
     * on requestAnimationFrame, no later than the display's next vsync less
     * the compositor's share (ToriRS_Pacer_SlackEndUs) -- a 20 ms period on a
     * 60 Hz display ran every callback 3 ms past its vsync while a background
     * job had work, which costs the next frame, and the background queue
     * never withholds one. A frame that has overrun has no slack and gives
     * none: the floor in App_RunOnce has already stepped every background
     * task once, whatever the clock said. */
    {
        uint64_t const period_us = (uint64_t)ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer) * 1000u;
        uint64_t display_us;
        uint64_t slack_end_us;

        /* The next frame's timing first: the slack ends before the next
         * vsync only when the next frame is a raf one. */
        MainPacing_WebPaceNextFrame(host);
        display_us = host->pacing.paced_mode == EM_TIMING_RAF ? host->pacing.display_period.estimate_us : 0;
        slack_end_us =
            period_us > 0 ? ToriRS_Pacer_SlackEndUs(frame_start_us, period_us, display_us, PlatformWindow_TicksUs()) : 0;
        if( slack_end_us )
            App_RunBackground(&host->app, slack_end_us);
    }
#endif
    MainTrace_ScanMeterCheck(host);
    MainTrace_LoopFlush(host, 0);
    return 1;
}

