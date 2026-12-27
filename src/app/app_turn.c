/*
 * ONE TURN OF THE GAME: the packets, the ticks and the scripts, in their one
 * order (app_frame_turn). A frame takes a turn, then its input, then draws.
 *
 *     what the last turn left owed
 *     for each 20 ms tick owed:
 *         the clock                what runs whatever the packets do
 *         the packets              up to the server tick's end, or a wait
 *         the hooks                if no packet is half applied
 *         the settle               the scripts all of that raised
 *     the world, at frame rate
 *     the packets                  what came since, not left to the next tick
 *     the settle
 *
 * A head parked on the main queue -- on a read, or on parallel work that cannot
 * move yet -- does not stop the turn, whatever kind of task it is: the ticks run
 * under it with their hooks held back, and the gate at the end withholds the
 * frame, so no input runs against a tree that is half changed.
 *
 * One translation unit of the App layer; see app/app_frame_phases.h.
 */

#include "app/app_internal.h"
#include "app/app_frame_phases.h"
#include "perf/frame_stats.h"

#ifdef TORIRS_EMBED_SERVER
#include "torirsserver/torirs_server_embed.h"
#endif

#include <stdio.h>
#include <stdlib.h>

/*
 * The frame's logic cycles: what the 20 ms accumulator pays out of the
 * frame's elapsed time, or the fixed count a frame-locked (headless) run
 * pays per frame.
 */
static int
app_frame_pay_ticks(
    struct App* app,
    uint64_t now_ms)
{
    assert(app);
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
    /* A sped-up replay (GameClock_SetSpeed) pays its multiple of a stall
     * too: 4x on a 50 ms frame is ten cycles, not the five a real-time
     * stall is held to. */
    struct GameClock const* const clock = app->game_clock;
    int const catchup = APP_MAX_CATCHUP_TICKS * ((GameClock_Speed(clock) + 999) / 1000);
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
     * TORIRS_LOGIC_CYCLES_PER_FRAME=k makes that k cycles in a row (the
     * game clock's k, GameClock_SetCyclesPerFrame), plus any a fence held
     * back last frame. It is a headless knob: without TORIRS_MAX_FRAMES the
     * accumulator pays whatever the wall clock says, and k would mean
     * nothing.
     *
     * A replay seek sets its own k at run time (GameClock_SetSeekCyclesPerFrame)
     * while it holds the frame lock; GameClock_CyclesPerFrame answers it then.
     */
    int const cycles_per_frame = GameClock_CyclesPerFrame(clock);

    if( GameClock_FrameLocked(clock) )
    {
        /* Plus any cycles owed to this frame (FrameClockStep_Owe). The
         * frame loop owes none: nothing on the main queue stops a catch-up
         * part way, so every cycle a frame is charged runs in it. */
        ticks = GameClock_Held(clock) ? FrameClockStep_PayHeld(&app->frame_clock.step)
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
#ifdef TORIRS_EMBED_SERVER
    /* A party client's frame pays exactly k cycles (a fence's carry is
     * last frame's, not this one's); the accumulator's 0..N is refused. */
    ToriRSServer_EmbedPartyAuditCycles(GameClock_FrameLocked(clock) ? cycles_per_frame : ticks);
#endif
    return ticks;
}

/*
 * The clocks that run at frame rate, not tick rate: the touch marker and
 * the chosen minimenu row's afterimage, each advanced by the frame's length.
 */
static void
app_frame_view_clocks(struct App* app)
{
    assert(app);
    /*
     * The touch marker, advanced ONCE per rendered frame by the time that
     * really elapsed -- not by the 20 ms simulation cycle above.
     *
     * It used to ride the logic tick, and that is why it "often doesn't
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
}

/*
 * Take the packets that are here and run them, in wire order, each with what it
 * waits for and what it raises (app_pump_net_packets says when it stops).
 * Returns 1 when none is left half applied.
 */
static int
app_turn_packets(struct App* app)
{
    struct SettleGateInput settle;

    if( app_pump_net_packets(app) )
        RedrawRequest_Raise(&app->redraw_request);
    app_settle_gate_input(app, &settle);
    return !SettleGate_PacketTransactionOpen(&settle);
}

/*
 * Run the scripts that have been raised, and what they raise, to a fixed point.
 * One that cannot finish -- a packet or a mount ahead of them waits -- stays owed
 * (frame_settle_pending): the main queue's latch holds the next tick's hooks
 * back, and that tick's packets and settle go on with it. No later server tick
 * is crossed: its packets queue behind.
 */
static void
app_turn_settle(
    struct App* app,
    char const* mark)
{
    if( !app->packet_runner.frame_settle_pending )
        return;
    if( app_frame_settle_and_layout(app, mark) != TASK_RUNNER_IDLE )
        assert(TaskRunner_HadWork(&app->packet_runner));
    else if( mark )
        app_rebuild_mark(app, "tick_layout");
}

/*
 * What the last turn left owed: scripts behind a head that had to wait
 * (App_PumpAsync has resumed it if it could), and those a landing raised. Before
 * anything of this turn, or its packets would run ahead of them.
 */
static void
app_turn_finish_last(struct App* app)
{
    if( !app->packet_runner.frame_settle_pending )
        return;
    app_turn_settle(app, NULL);
    if( !app->packet_runner.frame_settle_pending )
        UITreeRefresh_Raise(&app->tree_refresh);
}

/* One 20 ms tick. Settled before the next: a catch-up runs several server ticks
 * in one frame, and tick N's scripts must not see tick N+1's packets. */
static void
app_turn_tick(struct App* app)
{
    /* The packets' turn as far as the queues go: nothing in it steps the
     * background queue. */
    char const* const site = App_QueueSiteEnter("a logic tick");
    int open;

    if( app_tick_clock(app) )
        RedrawRequest_Raise(&app->redraw_request);
    open = !app_turn_packets(app);
    app_rebuild_mark(app, "tick_pump");
    if( open )
        app_tick_hooks_held(app);
    else if( app_tick_hooks(app) )
        RedrawRequest_Raise(&app->redraw_request);
    App_QueueSiteLeave(site);
    app_rebuild_mark(app, "tick");
    app_turn_settle(app, "tick_cs2run");
}

/* The ticks this frame owes, and the world's own frame after them. */
static void
app_turn_ticks(
    struct App* app,
    uint64_t now_ms)
{
    uint64_t const t_logic = FrameStats_Now();
    int const ticks = app_frame_pay_ticks(app, now_ms);

    assert(ticks >= 0);
    app_frame_view_clocks(app);
    for( int t = 0; t < ticks; t++ )
        app_turn_tick(app);
    /* The cycles that ran, not the ones paid: the game clock's CYCLES source
     * and a frame-locked world tick off this count. */
    GameClock_NoteCyclesRun(app->game_clock, ticks);
    /*
     * The parallel queue, drained after this frame's ticks (the frame
     * contract's pump guarantee): the pump at the top of the frame ran before
     * them, and what a tick left able to run (a loader whose read was answered,
     * a continuation a packet added with its asset resident) would wait for the
     * next frame's. Ahead of the world's frame, which drains what it removed.
     */
    if( ticks > 0 )
    {
        int steps = 0;
        int moved = 0;

        (void)app_pump_parallel(app, 0, &steps, &moved);
    }
    /* The movers interpolate the same elapsed time the tick accumulator was
     * just given -- already clamped, and measured off the same clock. They read
     * the fraction where the logic reads whole cycles. */
    app_world_frame(
        app, ticks, (float)FrameClockStep_FrameMs(&app->frame_clock.step) / (float)APP_LOGIC_TICK_MS);
    FrameStats_Span(FRAME_STATS_LOGIC, t_logic);
    app_rebuild_mark(app, "logic");
}

/*
 * A logout inside this frame's ticks took the gameframe down with it: the tree is
 * empty and the bake that replaces it has asked for the last frame to stand.
 * Returns 1 to go on; 0 when the frame ends here. @see App_BootHoldsLastFrame.
 */
static int
app_turn_logout_gate(
    struct App* app,
    struct AppFrame* f)
{
    if( !App_BootHoldsLastFrame(app) )
        return 1;
    /* The frame still TOOK this input: the click it carried is the one that
     * logged out. Leaving it unconsumed would hold it over (a press still held
     * survives a BOOTING frame by design) and replay it on the login form that
     * is about to appear. */
    ToriRS_InputClaimsTakeFrame(&app->input_claims);
    return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_LOGOUT_HOLD);
}

/*
 * The packets at frame rate, not tick rate. One that waited for a read (the norm
 * on the web) has its answer at the top of the very next frame; left to the next
 * tick, each read would hold the picture 20 ms, and a hitsplat whose sprite and
 * sound are several reads deep would freeze the world for as many ticks. A
 * packet that has just come enters here too: a paused client has no next tick.
 */
static void
app_turn_late_packets(struct App* app)
{
    struct SettleGateInput settle;

    app_settle_gate_input(app, &settle);
    if( SettleGate_PacketPumpWanted(&settle) )
    {
        char const* const site = App_QueueSiteEnter("the packet pump");

        (void)app_turn_packets(app);
        App_QueueSiteLeave(site);
    }
    app_rebuild_mark(app, "pump");
    app_turn_settle(app, NULL);
}

/*
 * The first gate: a server's script is held until its tick is whole, and the
 * packets beside it may already have changed the tree. No input runs, and no
 * frame is drawn, until it has run. Returns 1 to go on; 0 when the frame ends.
 */
static int
app_turn_gate(
    struct App* app,
    struct AppFrame* f)
{
    struct SettleGateInput settle;

    app_settle_gate_input(app, &settle);
    if( SettleGate_FrameSettled(&settle) )
        return 1;
    app_frame_latch_note(app, SettleGate_ReasonName(SettleGate_FrameUnsettledReason(&settle)));
    return app_frame_stop(app, f, SETTLE_GATE_WITHHOLD_GATE);
}

/* The turn (this file's head). Returns 1 to go on to the frame's input; 0 when
 * the frame ends here (f->result). */
int
app_frame_turn(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);

    app_rebuild_mark(app, "pre");
    app_turn_finish_last(app);
    /* Async completions: world load finish, texture publish, deferred seq
     * binds, and any queued tree refresh (relayout + redraw). */
    app_async_polls(app);
    app_rebuild_mark(app, "async_polls");

    app_turn_ticks(app, f->now_ms);
    if( !app_turn_logout_gate(app, f) )
        return 0;
    app_turn_late_packets(app);
    return app_turn_gate(app, f);
}
