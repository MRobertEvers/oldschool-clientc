/*
 * THE SLICED STEP: the rest of a frame, once its picture is out, given to the
 * work nobody waits for. What of it runs is the frame ledger's to say
 * (ledger/ledger.h, App::ledger); this is when it runs, and in what order.
 *
 * NATIVE: after the present, before the loop's wait (MainPacing_Wait), up to
 * when the next frame is due; and again between the naps of a wait for a read.
 *
 * THE BROWSER: in a message posted at the end of the animation frame, not in
 * the frame's callback. The browser composites when the callback returns, so
 * work done inside it holds the picture back by as long as it takes: Chrome
 * 159 at 60 Hz showed a frame 1.5 ms after its refresh whatever a posted
 * message did next, and 13.6 ms after it with 11.7 ms of work in the callback.
 * A message that runs over delays the next frame's start by as much and no
 * more. Neither Chrome (0.06 ms) nor WebKit 26 (0.12 ms) waits for another
 * refresh to start a late frame, so there is no "rest of the next refresh" to
 * fill, and a small overrun costs no picture.
 *
 * A FRAME-LOCKED RUN has no sliced step: its sliced work is counted and done
 * inside the frame (app_slice_early).
 */
#include "main/main_internal.h"

#include "core/trspk_bake.h"

#if defined(TORIRS_PLATFORM_WEB)
#include <emscripten.h>
#endif

/* Everyone is asked, in this order: the renderer first, since one zone up is
 * worth more than three half read, then the App's queues, then its frees. (What
 * something is about to be heard or seen for had its turn before the picture:
 * app_slice_early.) */
static void
slice_ask(struct MainHost* host)
{
    trspk_bake_host_step(&host->app.ledger, PlatformWindow_CanPresent(host->platform));
    App_RunSliced(&host->app);
}

/* The client's pace is the game's cycle, 20 ms, and a display's is not: at that
 * pace the sliced work ends within a 60 Hz frame, less a tenth for the unit that
 * runs past what it was to cost. A slower pace is a machine that needs all of its
 * frame. */
#define SLICE_CYCLE_US 20000u
#define SLICE_DISPLAY_US 15000u

/* Slice until `next_frame_us`, when the next frame is due (0: at once). */
static void
slice_run(
    struct MainHost* host,
    uint64_t next_frame_us)
{
    struct Ledger* const ledger = &host->app.ledger;
    int starved;

    if( ledger->period_us <= SLICE_CYCLE_US && next_frame_us > ledger->start_us + SLICE_DISPLAY_US )
        next_frame_us = ledger->start_us + SLICE_DISPLAY_US;
    Ledger_Drawn(ledger, next_frame_us);
    starved = Ledger_Starved(ledger);
    if( starved != LEDGER_NO_KIND )
    {
        Ledger_Only(ledger, starved);
        slice_ask(host);
        Ledger_Only(ledger, LEDGER_NO_KIND);
    }
    slice_ask(host);
    host->loop_trace.slack_calls++;
    host->loop_trace.slack_us += ledger->frame.sliced_us;
}

void
MainSlice_More(struct MainHost* host)
{
    assert(host);
    if( !GameClock_FrameLocked(&host->clock) )
        App_RunSliced(&host->app);
}

#if defined(TORIRS_PLATFORM_WEB)
/* One message at a time: a frame that comes before its message has run asks
 * for no second one. */
static int slice_posted;
static uint64_t slice_next_frame_us;

EM_JS(void, slice_post_message, (void), {
    let channel = Module['torirsSliceChannel'];
    if( !channel )
    {
        channel = Module['torirsSliceChannel'] = new MessageChannel();
        channel.port1.onmessage = () => _torirs_web_slice();
    }
    channel.port2.postMessage(0);
});

EMSCRIPTEN_KEEPALIVE void
torirs_web_slice(void)
{
    slice_posted = 0;
    if( !web_pump_armed || GameClock_FrameLocked(&main_host->clock) )
        return;
    slice_run(main_host, slice_next_frame_us);
}
#endif

void
MainSlice_Run(
    struct MainHost* host,
    uint64_t next_frame_us)
{
    assert(host);
    if( GameClock_FrameLocked(&host->clock) )
        return;
#if defined(TORIRS_PLATFORM_WEB)
    slice_next_frame_us = next_frame_us;
    /* Nothing to do costs no message: the bookkeeping, here. */
    if( !slice_posted && !trspk_bake_host_waits() && !App_SlicedWaits(&host->app) )
        slice_run(host, next_frame_us);
    else if( !slice_posted )
    {
        slice_posted = 1;
        slice_post_message();
    }
#else
    slice_run(host, next_frame_us);
#endif
}
