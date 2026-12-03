#include "telemetry/telemetry.h"
#include "main/main_internal.h"


/*
 * How the frame is paced. `--pacer=NAME` or TORIRS_PACER, NAME being
 * `gameshell` (default) or `deadline`; see src/pacer.h for what each
 * one does and what it costs.
 *
 * The flag wins over the environment: an env var is ambient and a flag is a
 * decision made for this run.
 */

/*
 * Milliseconds per drawn frame. 20 (50 fps) unless TORIRS_FRAME_MS says otherwise.
 *
 * This is a knob because the frame rate is not comparable between clients and
 * was assumed to be. The Java client on the XP target renders far below 50: its
 * GameShell paces `mainloop()` (logic) against `deltime` and lets `mainredraw()`
 * run once per iteration with only a 1 ms sleep. Ours pins the draw at 20 ms and
 * hits it. Comparing "% of one core" between a client doing 50 draws a second
 * and one doing 23 measures the frame rate, not the renderer.
 *
 * That 1 ms sleep is NOT free, which is where the earlier reading of this went
 * wrong: it concluded the Java draw rate "floats to whatever the machine
 * manages" and that the client was raster-bound down to 31. Instrumenting
 * GameShell's own loop on the box says otherwise -- in-world it asks for its
 * 1 ms floor on 100 % of frames and the OS charges it ~16 ms, 41 % of a 43 ms
 * frame, because nothing in that process holds the Windows timer period down
 * and the wait rounds up to a 15.625 ms tick. Removing only the floor, with the
 * raster work untouched, takes it 23.0 fps -> 43.4 fps. It is raster-bound to
 * ~44 and then sleep-bound the rest of the way.
 *
 * Per frame we are still the cheaper client, and by more than was thought: when
 * the Java client is actually running rather than idling it spends 20.7 CPU ms
 * per frame against our 14.96. The 16.23 ms once recorded here was an average
 * over a frame that is 41 % sleep.
 *
 * So this exists to hold the draw rate fixed while comparing, and to let the
 * deployed cap be set deliberately rather than by a literal buried in the pacer.
 */
int
MainPacing_FramePeriodMs(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_MS");
        int ms = (v && *v) ? atoi(v) : 20;
        /* A zero or negative period would spin the loop with no wait at all;
         * that is what --uncapped is for, and it says so explicitly. */
        cached = ms > 0 ? ms : 20;
    }
    return cached;
}

/*
 * GameShell's `mindel`: the floor under the wait, in ms. 1 is the reference's
 * value. 0 is the arm that removes the floor entirely -- on the XP target that
 * is worth 23.0 -> 43.4 fps in the Java client, so it is the first thing to
 * reach for when this pacer looks slow.
 */
int
MainPacing_MindelMs(void)
{
    char const* v = getenv("TORIRS_PACER_MINDEL");
    int ms;
    if( !v || !*v )
        return 1;
    ms = atoi(v);
    return ms > 0 ? ms : 0;
}

enum ToriRS_PacerKind
MainPacing_KindSelected(struct MainHost* host)
{
    assert(host);
    (void)host; /* read only on some lanes */
#if defined(TORIRS_PLATFORM_WEB)
    /*
     * The browser paces us -- requestAnimationFrame decides when a frame runs
     * and there is no wait here to own. A rate estimator that cannot act on its
     * estimate would only skew the logic clock, so web always takes the
     * wall-clock pacer regardless of what was asked for.
     */
    return TORIRS_PACER_DEADLINE;
#else
    char const* name = host->pacing.pacer_name_opt;
    int ok = 0;
    enum ToriRS_PacerKind kind;

    if( !name || !*name )
        name = getenv("TORIRS_PACER");
    if( !name || !*name )
        return TORIRS_PACER_GAMESHELL;

    kind = ToriRS_Pacer_KindFromName(name, &ok);
    if( !ok )
    {
        /* Naming a pacer that does not exist is a typo, and silently running
         * the default would hide it for the whole run -- which, for a knob
         * whose entire purpose is A/B measurement, invalidates the arm. */
        fprintf(stderr, "torirs: unknown pacer '%s' (expected 'gameshell' or 'deadline')\n", name);
        exit(2);
    }
    return kind;
#endif
}

#if !defined(__EMSCRIPTEN__)
/* The background queue's slack: App_RunBackground up to `until_ms`. Costs
 * nothing when the queue is empty. */
void
MainPacing_GiveBackgroundSlack(struct MainHost* host, uint64_t until_ms)
{
    assert(host);
    uint64_t const now_ms = PlatformWindow_Ticks64();
    uint64_t t0;

    if( until_ms <= now_ms || !host->app.background_runner.queue->head )
        return;
    t0 = PlatformWindow_TicksUs();
    App_RunBackground(&host->app, t0 + (until_ms - now_ms) * 1000u);
    host->loop_trace.slack_calls++;
    /* Read only for the queue_contract source's loop line: a clock read
     * nothing else wants. */
    if( TaskRunner_ContractTrace() )
        host->loop_trace.slack_us += PlatformWindow_TicksUs() - t0;
}

/*
 * A NAP wait (ToriRS_Pacer_LoopWait): the frame's work is queued and only
 * waits -- on a read the platform has not answered, a join on one, or
 * another queue. Sleep it out TORIRS_LOOP_NAP_MS at a time, and between naps
 * pump the queues the way the browser does when a batch lands
 * (torirs_web_io_pump): App_PumpAsync takes up whatever answers arrived, and
 * the background queue is given what is left of the slack, since an answer
 * may be its. Back to the frames as soon as a pump runs anything, or nothing
 * is left queued: the next frame publishes what it did. Never a spin -- every
 * turn of this loop sleeps -- and never a frame late on an answer by more
 * than a nap.
 */
void
MainPacing_WaitNapping(struct MainHost* host, uint64_t wait_until_ms)
{
    assert(host);
    int const main_waited = App_MainQueueWaitsOnRead(&host->app);

    for( ;; )
    {
        uint64_t const now_ms = PlatformWindow_Ticks64();
        uint64_t nap_until;

        if( now_ms >= wait_until_ms )
            return;
        nap_until = now_ms + TORIRS_LOOP_NAP_MS;
        if( nap_until > wait_until_ms )
            nap_until = wait_until_ms;
        PlatformWindow_SleepUntil(nap_until);
        host->loop_trace.naps++;
        (void)App_PumpAsync(&host->app, 0);
        MainPacing_GiveBackgroundSlack(host, wait_until_ms);
        if( App_AsyncMoved(&host->app) )
        {
            host->loop_trace.nap_pumps_moved++;
            return;
        }
        /* A packet's read landed: the next frame's packet pump resumes it. */
        if( main_waited && !App_MainQueueWaitsOnRead(&host->app) )
        {
            host->loop_trace.nap_pumps_moved++;
            return;
        }
        if( App_AsyncRunnable(&host->app) || (!App_AsyncPending(&host->app) && !main_waited) )
            return;
    }
}
#endif

#if defined(TORIRS_PLATFORM_WEB)
/*
 * How the browser schedules the NEXT frame: decided at the end of this one,
 * from what this frame left queued.
 *
 * It used to be decided at the top of the frame, right after PlatformWeb_Pump
 * took up the answers that had landed -- so the frame that consumed a boot
 * read always saw nothing on the wire, chose requestAnimationFrame, and then
 * issued the boot's next read itself. Every link of a serial chain then
 * waited out a compositor frame, and so did every boot stage that asked for
 * a frame (TASK_RUNNER_RENDER): the frame it asked for runs, the boot is
 * resumed by the pump after it (TaskRunner_RenderOwed), and when that was the
 * next frame's it was a vsync away although the boot could run at once. The
 * stage's frame is still run before the boot goes on; only the wait for the
 * display after it is gone, as it is on the native loop. Measured in headless
 * Chrome on SwiftShader, where a WebGL frame's composite is slow: 110-160 ms
 * of a cold boot to the title (lo-webboot, 2026-11-19). The native loop does
 * not wait in that state either (ToriRS_Pacer_LoopWait: work that can run
 * now -- no wait).
 *
 * Decided before the frame's background slack, which ends before the next
 * vsync only when the next frame is a raf one.
 */
static int
web_boot_can_run_now(struct MainHost* host)
{
    assert(host);
    struct ToriRS_Task const* head = host->app.packet_runner.queue->head;

    /* A boot queued during this frame after its pump (the title swap's bake,
     * app_title_swap_if_pending) has not been seen by any pump yet: it is
     * neither waiting on a read nor parked, so the next frame runs it. */
    return RS_ClientPhase_Booting(&host->app.phase) && head && !head->io.pending && !head->parked;
}

void
MainPacing_WebPaceNextFrame(struct MainHost* host)
{
    assert(host);
    /* Pace the loop by what it is waiting for.
     *
     * A task pipeline is serial: it issues one read, parks, and cannot resume
     * until the answer lands, so a frame consumes at most one round trip per
     * pipeline. At display rate that caps the client at ~120 archives a second
     * while its 20ms logic ticks keep queueing more work — and on a boot that
     * reads several hundred archives the queue grows faster than it drains.
     *
     * Logic ticks are driven by the wall clock, not by the loop, so running the
     * loop from the event loop instead of the display drains the backlog
     * without producing more of it. Back to requestAnimationFrame the moment
     * nothing is outstanding, so a settled client renders on frame boundaries
     * like any other page.
     *
     * Three regimes share one setting, so they are decided together:
     *
     *   boot backlog settimeout(0)  — drain as fast as the event loop will:
     *                                 reads on the wire, or a boot that can
     *                                 run on now
     *   hidden tab   settimeout(50) — keep the socket drained, don't draw
     *   visible play raf(1)         — a normal page on frame boundaries
     *
     * The backlog arm is gated to pre-READY on purpose, and the gate is a
     * jank fix, not thrift. Past READY the reads that remain are one or
     * two chain links deep — a server tick reveals an npc whose model is
     * not resident — and an async response only needs the event loop to
     * turn, which every animation-frame boundary already does; the read
     * resolves a frame later either way. Leaving raf for it cost two
     * callbacks run off vsync plus a raf re-registration that landed
     * mid-cycle: a 13-16ms presentation interval against an 8ms cadence,
     * once per 600ms server tick, visible as a periodic stutter whenever
     * the camera was moving. The backlog this arm exists for — hundreds
     * of serially-discovered boot archives — cannot recur once READY:
     * the bake state regresses only on a full gameframe re-root, which gets
     * the fast drain back along with its loading screen, and world/region
     * streaming (Task_WorldLoad) stays READY and rides raf. If a region
     * load's settle rate ever matters, drain it from the IO response
     * callback instead of re-pacing the frame loop.
     *
     * The hidden case is the other one worth explaining. A browser stops
     * calling requestAnimationFrame for a hidden tab, so the client stops
     * draining a socket the server keeps writing to; minutes later the
     * tab comes back to a backlog it can only fast-forward through.
     * Timers keep firing where animation frames do not — clamped to
     * about 1Hz in the background, which is still several times the
     * 600ms server tick, so a hidden tab keeps up instead of falling
     * behind. Asking for 50ms costs nothing when the clamp is the thing
     * that decides.
     *
     * This is not a guarantee: a browser that freezes the page entirely,
     * or an OS that suspends it, stops timers too. That case is what
     * app_net_link_watch is for — it notices the gap and drops the
     * session rather than replaying it.
     */
    int waiting = !RS_ClientPhase_Ready(&host->app.phase) &&
                  (PlatformWeb_PendingTotal() > 0 || App_AsyncRunnable(&host->app) || web_boot_can_run_now(host));
    int hidden = !waiting && web_document_hidden();
    /* An unlocked replay is the one browser run with no display rate to
     * keep: setImmediate (a posted message, so no 4 ms timer clamp) runs
     * the next frame as soon as this one returns, and the transport plays
     * the recording at whatever rate that is (MainReplay_Frame). */
    int fast = host->rsprox_replay.path && App_SpeedUnlocked();
    int mode = fast                  ? EM_TIMING_SETIMMEDIATE
               : (waiting || hidden) ? EM_TIMING_SETTIMEOUT
                                     : EM_TIMING_RAF;
    int value = fast ? 0 : waiting ? 0 : (hidden ? 50 : 1);

    if( mode != host->pacing.paced_mode || value != host->pacing.paced_value )
    {
        if( g_torirs_perf_enabled )
        {
            char label[96];
            snprintf(
                label,
                sizeof label,
                "torirs-pace %s(%d)->%s(%d) frame=%ld",
                host->pacing.paced_mode < 0                ? "init"
                : host->pacing.paced_mode == EM_TIMING_RAF ? "raf"
                                              : "settimeout",
                host->pacing.paced_value,
                mode == EM_TIMING_RAF ? "raf" : "settimeout",
                value,
                host->harness.frame_count);
            web_mark_frame_event(label);
        }
        host->pacing.paced_mode = mode;
        host->pacing.paced_value = value;
        emscripten_set_main_loop_timing(mode, value);
    }
}
#endif

/* The frame pacer (--pacer / TORIRS_PACER) and its knobs, reported once. */
void
MainPacing_Init(struct MainHost* host)
{
    assert(host);
    /* TORIRS_PACE_SPIN=1: spin the 50 fps wait rather than sleeping it. */
    host->pacing.pace_spin = getenv("TORIRS_PACE_SPIN") && atoi(getenv("TORIRS_PACE_SPIN")) != 0;

    ToriRS_Pacer_Init(
        &host->pacing.frame_pacer, MainPacing_KindSelected(host), MainPacing_FramePeriodMs(), MainPacing_MindelMs());
    /* REPORT, not LOG: TORIRS_LOG compiles out under NDEBUG, which is
     * exactly the optimized build every measurement is taken on. An arm
     * that cannot say which pacer it ran is not a result. */
    TORI_TELEM_LINE(PACER,
        "pacer: %s (period %d ms, mindel %d ms)\n",
        ToriRS_Pacer_KindName(host->pacing.frame_pacer.kind),
        MainPacing_FramePeriodMs(),
        MainPacing_MindelMs());
}

void
MainPacing_FrameBegin(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
#if !defined(__EMSCRIPTEN__)
    /* The pacing budget starts before any frame work. The input timestamp
     * below is intentionally separate: using it as the origin omitted the
     * pre-poll work and made nominal 20 ms frames longer than 20 ms. */
    f->frame_start_ms = PlatformWindow_Ticks64();
#endif
    /* The developer overlay's readout (App_NoteFrameTime), which measures the
     * same interval the perf harness calls a frame — and, like it, is closed
     * before the pacing sleep so the number is work and not the cap. Sampled
     * on every platform: the browser lane has no sleep to exclude but has the
     * same question to answer. */
    f->frame_start_us = PlatformWindow_TicksUs();
    /* The one read of the frame's begin: telemetry's readers take it from
     * here (ToriTelemetry_FrameBeginUs) rather than read a clock of their own. */
    ToriTelemetry_FrameBegin(f->frame_start_us);
#if defined(TORIRS_HAVE_GL3) || defined(TORIRS_HAVE_WEBGL2) || defined(TORIRS_HAVE_GLES3) || \
    defined(TORIRS_HAVE_WEBGL1) || defined(TORIRS_HAVE_GLES2) || defined(TORIRS_HAVE_D3D9)
    host->pacing.s_timing_frame_start_us = f->frame_start_us;
#endif
#if defined(TORIRS_FRAME_TIMES)
    ToriRS_FrameTimes_Begin(f->frame_start_us);
#endif
    /* Carry the wall gap since the previous frame start, then open the frame:
     * FRAME_BEGIN moves the carry into this frame's bucket. Work and pace each
     * miss part of the loop, so only this is the period the player sees. */
    if( host->pacing.prev_frame_start_us != 0 && f->frame_start_us > host->pacing.prev_frame_start_us )
    {
        uint64_t period_us = f->frame_start_us - host->pacing.prev_frame_start_us;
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
    host->pacing.prev_frame_start_us = f->frame_start_us;
}

/* The browser paces us: emscripten_set_main_loop is backed by
 * requestAnimationFrame, and a blocking sleep here would stall the page's
 * whole main thread rather than yield it. */
void
MainPacing_Wait(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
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
        f->loop_wait = ToriRS_Pacer_LoopWait(&wait_in);
    }
    /* A frame-locked run (App_FrameLocked) sleeps a NAP out whole: the
     * pumps between naps would move the parallel and background queues by
     * however many naps the wall clock fitted in, and such a run's frames
     * must not depend on that (app_background_deadline). The next frame's
     * pumps take up whatever answered meanwhile. */
    if( f->loop_wait == TORIRS_LOOP_WAIT_NAP && App_FrameLocked() )
        f->loop_wait = TORIRS_LOOP_WAIT_SLEEP;
    /* TORIRS_LOOP_NAP=0: the A/B for the nap -- work that only waits goes
     * straight into the next frame, as the loop did before it napped. */
    {
        static int nap = -1;
        if( nap < 0 )
        {
            char const* env = getenv("TORIRS_LOOP_NAP");
            nap = env && env[0] == '0' ? 0 : 1;
        }
        if( f->loop_wait == TORIRS_LOOP_WAIT_NAP && !nap )
            f->loop_wait = TORIRS_LOOP_WAIT_NONE;
    }
    host->loop_trace.waits[f->loop_wait]++;
    if( TaskRunner_ContractTrace() >= 3 )
        TORI_TELEM_LINE(QUEUE_CONTRACT,
            "queue_contract: trace loop frame t=%.3fs committed=%d wait=%s pending=%d runnable=%d main_read=%d "
            "main_head=%s\n",
            (double)(PlatformWindow_TicksUs() - host->loop_trace.start_us) / 1e6,
            f->app_committed,
            ToriRS_Pacer_LoopWaitName(f->loop_wait),
            App_AsyncPending(&host->app),
            App_AsyncRunnable(&host->app),
            App_MainQueueWaitsOnRead(&host->app),
            host->app.packet_runner.queue->head ? host->app.packet_runner.queue->head->name : "-");
    if( f->loop_wait != TORIRS_LOOP_WAIT_NONE )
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
                : ToriRS_Pacer_WaitDeadline(&host->pacing.frame_pacer, f->frame_start_ms, PlatformWindow_Ticks64());

        /* The slack before the deadline is the background queue's before it
         * is the sleep's: work nothing in the frame waits on, run until the
         * frame would have woken anyway (App_RunBackground; nothing queued
         * costs nothing). The pace timer restarts after it, so the PACE stage
         * stays the wait and not the work. Not in a frame-locked run: its
         * floor already ran the queue to a standstill, and slack measured
         * on the wall clock is the machine's to give. */
        uint64_t const slack_begin_us = PlatformWindow_TicksUs();
        if( !App_FrameLocked() )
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
        else if( f->loop_wait == TORIRS_LOOP_WAIT_NAP )
            MainPacing_WaitNapping(host, wait_until_ms);
        else
            PlatformWindow_SleepUntil(wait_until_ms);

        {
            uint64_t const pace_end_us = PlatformWindow_TicksUs();
            TORIRS_PERF_CARRY(TORIRS_PERF_STAGE_PACE, (pace_end_us - pace_begin_us) * 1000u);
            /* The pacer is told the slack, not the sleep: what the
             * background queue was given was the frame's to give, and it
             * stops at the deadline. Measured from after it, a frame whose
             * slack the queue had used read as "did not fit", so 40 frames of
             * a busy background queue (a world job's window) could drop a
             * phone to 33 ms with frames that fit (Moto X, 2026-12-03: the
             * threaded rebuild tripped it, the inline one did not). */
            ToriRS_Pacer_NoteFrame(&host->pacing.frame_pacer, pace_end_us, pace_end_us - slack_begin_us);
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
            period_us > 0 ? ToriRS_Pacer_SlackEndUs(f->frame_start_us, period_us, display_us, PlatformWindow_TicksUs()) : 0;
        /* None in a frame-locked run, as on the native loop. */
        if( slack_end_us && !App_FrameLocked() )
            App_RunBackground(&host->app, slack_end_us);
    }
#endif
}

