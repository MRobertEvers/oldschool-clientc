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
    TORIRS_REPORT(
        "pacer: %s (period %d ms, mindel %d ms)\n",
        ToriRS_Pacer_KindName(host->pacing.frame_pacer.kind),
        MainPacing_FramePeriodMs(),
        MainPacing_MindelMs());
}

