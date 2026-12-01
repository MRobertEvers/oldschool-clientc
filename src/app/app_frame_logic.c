/*
 * The frame's logic phase (app_run_once_body, app/app_frame.c): the fixed
 * 50 Hz ticks paid out of the frame's elapsed time, and the world's frame.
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
 * The logic ticks: the 20 ms accumulator's payout, the frame-rate clocks of
 * the touch marker and the menu afterimage, each tick with the script settle
 * it owes before the next crosses its fence, the parallel pump after them and
 * the world's frame.
 */
void
app_frame_logic(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    uint64_t const now_ms = f->now_ms;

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
            /* Plus any cycles owed to this frame (FrameClockStep_Owe). The
             * frame loop owes none: nothing on the main queue stops a catch-up
             * part way, so every cycle a frame is charged runs in it. */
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
                        /* A parked head (a packet, a mount, a script) or the
                         * paced catch-up's deadline does not stop the
                         * catch-up: the settle stays owed, the main queue's
                         * latch holds the next tick's hooks back
                         * (app_logic_tick), and that tick's pump and settle
                         * resume it. No later tick crosses the fence: its
                         * packets queue behind. */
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
            /* Every tick paid out has run: nothing on the main queue stops
             * the catch-up part way, so nothing is handed back to the
             * accumulator. */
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
}
