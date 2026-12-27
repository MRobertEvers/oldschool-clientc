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
 * work done inside it holds the picture back by as long as it takes (12 ms of
 * it: the picture 12 ms later), while a posted message runs after the picture
 * has gone (measured in Chrome, docs/FRAME_PACING.md). A message that runs over
 * delays the next frame's start by as much and no more: neither Chrome nor
 * WebKit waits for another refresh.
 *
 * A FRAME-LOCKED RUN has no sliced step: its sliced work is counted and done
 * inside the frame (app_slice_early).
 */
#include "main/main_internal.h"

#if defined(TORIRS_PLATFORM_WEB)
#include <emscripten.h>
#endif

/* Slice until `next_frame_us`, when the next frame is due (0: at once). */
static void
slice_run(
    struct MainHost* host,
    uint64_t next_frame_us)
{
    struct App* app = &host->app;

    Ledger_Drawn(&app->ledger, next_frame_us);
    App_RunSliced(app);
    host->loop_trace.slack_calls++;
    host->loop_trace.slack_us += app->ledger.frame.sliced_us;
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
    if( !slice_posted )
    {
        slice_posted = 1;
        slice_post_message();
    }
#else
    slice_run(host, next_frame_us);
#endif
}
