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
/* A time on the loop's millisecond clock, on the microsecond one. */
static uint64_t
pacing_us_of_ms(uint64_t at_ms)
{
    uint64_t const now_ms = PlatformWindow_Ticks64();
    uint64_t const now_us = PlatformWindow_TicksUs();
    return at_ms > now_ms ? now_us + (at_ms - now_ms) * 1000u : now_us;
}

/*
 * Sleep until `until_ms`, a time inside a wait, and look for packets if a game cycle
 * ends by then (`*read_ms`, moved on to the next one: ToriRS_Pacer_NextRead). 1: one
 * came, and the wait is over; the next frame reads it. Only looked for, not read here:
 * what comes off the wire belongs to a frame (cmd/cmdbus.h, TORIRS_CMD_FRAME).
 */
static int
pacing_sleep_and_look(
    struct MainHost* host,
    uint64_t until_ms,
    uint64_t* read_ms)
{
    PlatformWindow_SleepUntil(until_ms);
    if( until_ms < *read_ms )
        return 0;
    *read_ms = ToriRS_Pacer_NextRead(&host->pacing.frame_pacer, *read_ms, until_ms);
    return host->sock && NetTransport_RecvWaits(host->sock);
}

/*
 * The ordinary wait. While the worker has work of ours it is slept a nap at a time too,
 * with the sliced step between: what has been made is taken, what it asks for is
 * answered and more is given to it as the frame's ledger allows, where it would stand
 * idle until the next frame. Nothing else moves, and the wait is as long as it was,
 * unless a packet comes (1: it did).
 */
static int
pacing_sleep(
    struct MainHost* host,
    uint64_t wait_until_ms,
    uint64_t read_ms)
{
    for( ;; )
    {
        uint64_t const now_ms = PlatformWindow_Ticks64();
        int const worker = App_WorkerBusy(&host->app);
        uint64_t until = worker ? now_ms + TORIRS_LOOP_NAP_MS : wait_until_ms;

        if( until > read_ms )
            until = read_ms;
        if( until >= wait_until_ms )
            break;
        if( pacing_sleep_and_look(host, until, &read_ms) )
            return 1;
        if( worker )
        {
            host->loop_trace.naps++;
            MainSlice_More(host);
        }
    }
    PlatformWindow_SleepUntil(wait_until_ms);
    return 0;
}

/*
 * A NAP wait (ToriRS_Pacer_LoopWait): the frame's work is queued and only
 * waits -- on a read the platform has not answered, a join on one, or
 * another queue. Sleep it out TORIRS_LOOP_NAP_MS at a time, and between naps
 * pump the queues the way the browser does when a batch lands
 * (torirs_web_io_pump): App_PumpAsync takes up whatever answers arrived, and
 * the sliced work goes on for as long as the frame's ledger still allows,
 * since an answer may be its. Back to the frames as soon as a pump runs anything, or nothing
 * is left queued: the next frame publishes what it did. Never a spin -- every
 * turn of this loop sleeps -- and never a frame late on an answer by more
 * than a nap. 1: a packet ended it, as it may end the ordinary wait.
 */
static int
pacing_wait_napping(
    struct MainHost* host,
    uint64_t wait_until_ms,
    uint64_t read_ms)
{
    assert(host);
    int const main_waited = App_MainQueueWaitsOnRead(&host->app);

    for( ;; )
    {
        uint64_t const now_ms = PlatformWindow_Ticks64();
        uint64_t nap_until;

        if( now_ms >= wait_until_ms )
            return 0;
        nap_until = now_ms + TORIRS_LOOP_NAP_MS;
        if( nap_until > wait_until_ms )
            nap_until = wait_until_ms;
        if( pacing_sleep_and_look(host, nap_until, &read_ms) )
            return 1;
        host->loop_trace.naps++;
        (void)App_PumpAsync(&host->app, 0);
        MainSlice_More(host);
        if( App_AsyncMoved(&host->app) )
        {
            host->loop_trace.nap_pumps_moved++;
            return 0;
        }
        /* A packet's read landed: the next frame's packet pump resumes it. */
        if( main_waited && !App_MainQueueWaitsOnRead(&host->app) )
        {
            host->loop_trace.nap_pumps_moved++;
            return 0;
        }
        if( App_AsyncRunnable(&host->app) || (!App_AsyncPending(&host->app) && !main_waited) )
            return 0;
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
 * Decided before the frame's sliced work, which has until the next refresh
 * only when the next frame is a raf one.
 */
static int
web_boot_can_run_now(struct MainHost* host)
{
    assert(host);
    struct ToriRS_Task const* head = host->app.main_queue.queue->head;

    /* A boot queued during this frame after its pump (the title swap's bake,
     * app_title_swap_if_pending) has not been seen by any pump yet: it is
     * neither waiting on a read nor parked, so the next frame runs it. */
    return RS_ClientPhase_Booting(&host->app.phase) && head && !head->parked;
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
     * streaming stays READY and rides raf. If a region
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
    int fast = host->rsprox_replay.path && GameClock_Unlocked(&host->clock);
    int mode = fast                  ? EM_TIMING_SETIMMEDIATE
               : (waiting || hidden) ? EM_TIMING_SETTIMEOUT
                                     : EM_TIMING_RAF;
    int value = fast ? 0 : waiting ? 0 : (hidden ? 50 : 1);

    if( mode != host->pacing.paced_mode || value != host->pacing.paced_value )
    {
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

#if defined(TORIRS_PLATFORM_WEB)
/* The display's period: measured, or 60 Hz until the first frames have said. */
static uint32_t
web_display_period_us(struct MainHost const* host)
{
    uint64_t const measured = host->pacing.display_period.estimate_us;
    return measured > 0 ? (uint32_t)measured : 16667u;
}

/* The time of the refresh this callback is for: requestAnimationFrame's own
 * argument, which Emscripten does not pass on. */
EM_JS(double, web_animation_frame_ms, (void), {
    const at = document.timeline ? document.timeline.currentTime : null;
    return typeof at === 'number' ? at : 0;
});

/* 0 when it is not to be believed: not a frame of the last few. */
static uint64_t
web_refresh_us(uint64_t frame_start_us)
{
    double const ms = web_animation_frame_ms();
    uint64_t const at_us = ms > 0 ? (uint64_t)(ms * 1000.0) : 0u;
    return at_us <= frame_start_us && at_us + 100000u > frame_start_us ? at_us : 0u;
}

/* When the frame after this one is due, as MainPacing_WebPaceNextFrame has just
 * set it. */
static uint64_t
web_next_frame_us(
    struct MainHost const* host,
    struct MainFrame const* f)
{
    if( host->pacing.paced_mode == EM_TIMING_RAF )
        return (host->pacing.refresh_us ? host->pacing.refresh_us : f->frame_start_us) + web_display_period_us(host);
    if( host->pacing.paced_mode == EM_TIMING_SETIMMEDIATE )
        return 0;
    if( host->pacing.paced_value > 0 )
        return f->frame_start_us + (uint64_t)host->pacing.paced_value * 1000u;
    return f->frame_start_us + (uint64_t)ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer) * 1000u;
}
#endif

void
MainPacing_FrameBegin(struct MainHost* host, struct MainFrame* f)
{
    assert(host);
    /* The pacing budget starts before any frame work. The input timestamp
     * below is intentionally separate: using it as the origin omitted the
     * pre-poll work and made nominal 20 ms frames longer than 20 ms. */
    f->frame_start_ms = PlatformWindow_Ticks64();
    /* The developer overlay's readout (App_NoteFrameTime): closed before the
     * pacing sleep, so the number is work and not the cap. Sampled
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
#if defined(TORIRS_PLATFORM_WEB)
    /* The display's period: the gap between two refreshes whose both ends
     * were raf callbacks (a period is judged by the mode that scheduled this
     * callback, installed at the end of the previous frame by
     * MainPacing_WebPaceNextFrame). */
    host->pacing.prev_refresh_us = host->pacing.refresh_us;
    host->pacing.refresh_us =
        host->pacing.paced_mode == EM_TIMING_RAF ? web_refresh_us(f->frame_start_us) : 0u;
    if( host->pacing.prev_frame_start_us != 0 && f->frame_start_us > host->pacing.prev_frame_start_us &&
        host->pacing.paced_mode == EM_TIMING_RAF && host->pacing.prev_paced_mode == EM_TIMING_RAF )
        ToriRS_DisplayPeriod_Note(
            &host->pacing.display_period,
            host->pacing.refresh_us > host->pacing.prev_refresh_us && host->pacing.prev_refresh_us > 0
                ? host->pacing.refresh_us - host->pacing.prev_refresh_us
                : f->frame_start_us - host->pacing.prev_frame_start_us);
    {
        bool const display_paced =
            host->pacing.paced_mode == EM_TIMING_RAF && host->pacing.prev_paced_mode == EM_TIMING_RAF;
        uint32_t const period_us = host->pacing.paced_mode == EM_TIMING_RAF
                                       ? web_display_period_us(host)
                                       : (uint32_t)ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer) * 1000u;
        App_FrameOpen(&host->app, f->frame_start_us, period_us, display_paced);
    }
    host->pacing.prev_paced_mode = host->pacing.paced_mode;
    host->pacing.prev_frame_start_us = f->frame_start_us;
#else
    App_FrameOpen(
        &host->app, f->frame_start_us, (uint32_t)ToriRS_Pacer_DrawPeriodMs(&host->pacing.frame_pacer) * 1000u, false);
#endif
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
     * App_RunOnce pumps the load queue to a standstill every frame (no
     * bound: APP_ASYNC_STEP_LIMIT is a runaway backstop that aborts), and it
     * ends with work left only when that work waits -- on a read the
     * platform has not answered, or on a join. Sleeping out the rest of the
     * frame then would make the frame cap decide when those answers are
     * taken up, which on a cold boot is the client's whole world download:
     * the reason an uncapped run once reached the world visibly sooner than
     * a capped one on the same machine. Nor does it go straight on: work
     * that only waits cannot be moved by another frame, and a loop that
     * went round again for it spun the load queue against reads still
     * on the wire. So the wait is decided by what is queued
     * (ToriRS_Pacer_LoopWait, pacer.h): nothing -- the ordinary sleep; work
     * that can run now (the boot asked for its next frame) -- no wait; work
     * that only waits -- the wait slept in naps with a pump between them
     * (pacing_wait_napping), ended the moment a pump moves anything. Either
     * wait is ended by a packet too, looked for once a game cycle.
     *
     * The sliced work below has what is left before the wait ends; a frame
     * that does not wait gives it the ledger's floor alone.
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
    /* What the frame has left is a ready sealed task's, and only a wait in naps gives it
     * more than one slice. A frame-locked run decides this too, and gives it no more. */
    if( f->loop_wait == TORIRS_LOOP_WAIT_SLEEP &&
        ToriRS_TaskQueue_SealedReady(host->app.later_queue.queue) )
    {
        TaskRunner_ContractBreach("the loop sleeps a frame out with a sealed task ready (App_AsyncPending)");
        assert(0 && "the loop sleeps with a sealed task ready");
    }
    /* A frame-locked run (GameClock_FrameLocked) sleeps a NAP out whole: the
     * pumps between naps would move the load and later queues by
     * however many naps the wall clock fitted in, and such a run's frames
     * must not depend on that (app_later_queue_deadline). The next frame's
     * pumps take up whatever answered meanwhile. */
    if( f->loop_wait == TORIRS_LOOP_WAIT_NAP && GameClock_FrameLocked(&host->clock) )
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
            host->app.main_queue.queue->head ? host->app.main_queue.queue->head->name : "-");
    if( f->loop_wait != TORIRS_LOOP_WAIT_NONE )
    {
        /*
         * A frame-locked client pays one logic cycle a frame whatever the
         * pacer asks for (app_frame.c), so GameShell's catch-up -- a 1 ms wait
         * while it believes extra cycles are making up the time -- only runs
         * the frame clock ahead of the wall. In a party that lands the leader
         * on every boundary as a stall waiting for READY, and the stall itself
         * reads as the next overrun.
         */
        uint64_t wait_until_ms =
            GameClock_FrameLocked(&host->clock)
                ? ToriRS_Pacer_LockedDeadline(&host->pacing.frame_pacer, PlatformWindow_Ticks64())
                : ToriRS_Pacer_WaitDeadline(&host->pacing.frame_pacer, f->frame_start_ms, PlatformWindow_Ticks64());

        /* The time before the deadline is the sliced work's before it is
         * the sleep's (not in a frame-locked run: MainSlice_Run). */
        uint64_t const wait_until_us = pacing_us_of_ms(wait_until_ms);
        uint64_t const slack_begin_us = PlatformWindow_TicksUs();
        MainSlice_Run(host, wait_until_us);

        /* A frame-locked run's frames do not turn on when a packet came. */
        uint64_t const read_ms =
            GameClock_FrameLocked(&host->clock)
                ? wait_until_ms
                : ToriRS_Pacer_NextRead(&host->pacing.frame_pacer, f->frame_start_ms, PlatformWindow_Ticks64());
        int packet_came = 0;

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
            packet_came = pacing_wait_napping(host, wait_until_ms, read_ms);
        else
            packet_came = pacing_sleep(host, wait_until_ms, read_ms);

        {
            uint64_t const pace_end_us = PlatformWindow_TicksUs();
            /* The pacer is told the slack, not the sleep: what the sliced
             * work was given was the frame's to give. Measured from after
             * it, a frame whose slack that work had used read as "did not
             * fit", so 40 frames of a world job's window could drop a phone
             * to 33 ms with frames that fit (Moto X, 2026-12-03). What it ran
             * past the deadline (the ledger's floor) was not slack. A wait a
             * packet ended was slack to its end all the same. */
            uint64_t const slack_end_us = !packet_came && pace_end_us < wait_until_us ? pace_end_us : wait_until_us;
            ToriRS_Pacer_NoteFrame(
                &host->pacing.frame_pacer, pace_end_us, slack_end_us > slack_begin_us ? slack_end_us - slack_begin_us : 0u);
        }
    }
    else
    {
        /* No wait, but the next picture is due when it was (ToriRS_Pacer_DrawDue). */
        (void)ToriRS_Pacer_WaitDeadline(&host->pacing.frame_pacer, f->frame_start_ms, PlatformWindow_Ticks64());
        /* Uncapped, the next frame is due now, and a work slice may still be over what
         * this one has taken; work that can run in the next one wants that one. */
        MainSlice_Run(
            host,
            host->pacing.uncapped && !App_AsyncRunnable(&host->app) ? PlatformWindow_TicksUs() : 0u);
    }
#else
    /* The display ends the wait; this says which of its refreshes draw. */
    (void)ToriRS_Pacer_WaitDeadline(&host->pacing.frame_pacer, f->frame_start_ms, PlatformWindow_Ticks64());
    /* The browser has no wait to fill: the sliced work has what is left
     * before the next frame is due. On requestAnimationFrame that is the
     * display's next refresh, whatever the draw period; on a timer, the
     * timer's. The next frame's timing first, since that is what says which. */
    MainPacing_WebPaceNextFrame(host);
    MainSlice_Run(host, web_next_frame_us(host, f));
#endif
}

