#ifndef PACER_H
#define PACER_H

#include <stdint.h>

/*
 * The two ways this client can pace a frame, behind one interface.
 *
 * Both answer the same two questions once per loop iteration -- how many logic
 * ticks run before the draw, and how long the iteration waits afterwards -- and
 * they answer them differently enough that keeping both on the same build is
 * the only way to compare them.
 */
enum ToriRS_PacerKind
{
    /*
     * Jagex `GameShell.run()`, transcribed. A ten-iteration ring estimates the
     * achieved rate; that estimate (`ratio`) sets how many logic ticks run per
     * draw; and the wait is a DURATION with a floor of `mindel`.
     *
     * The floor is the part worth knowing about. On the Windows XP target the
     * Java client asks for its 1 ms floor on 100 % of in-world frames and the
     * OS charges it ~16 ms, because nothing there holds the timer period down
     * and the wait rounds up to a 15.625 ms clock tick -- 41 % of its frame,
     * measured 23.0 fps against 43.4 fps with the floor removed and the raster
     * work untouched. We do not inherit that even on this pacer, because
     * PlatformWin32Timing_SleepUntilMs requests timeBeginPeriod(1) itself: the
     * shape is faithful, the 16 ms is not.
     */
    TORIRS_PACER_GAMESHELL = 0,
    /*
     * Ours. Logic ticks come from the wall clock, the wait is to an ABSOLUTE
     * deadline, and a deadline already past costs nothing. Rounding the tick
     * count to nearest rather than flooring is what keeps a 19.6 ms frame from
     * beating against the 20 ms tick; see the comment in App_RunOnce.
     */
    TORIRS_PACER_DEADLINE = 1
};

enum
{
    /* GameShell's ring length. Its rate estimate therefore lags ten frames. */
    TORIRS_PACER_OTIM_COUNT = 10,
    /*
     * A loop that was not called for this long (a modal resize or move on
     * Windows, a frozen app, a debugger) has STALLED; it was not running
     * slowly. The GameShell estimator, which measures the last ten
     * iterations, would read the stall as a rate of ten iterations that ran
     * behind and pay it back at its catch-up ceiling for ten iterations --
     * forty cycles of a two-second stall replayed at five a frame. The App
     * already drops a stall past its catch-up bound (FrameClockStep_Pay: "a
     * stall costs the movers and the cycles the same"; at most 5 cycles paid);
     * the pacer re-seeds, as the reference does when its loop starts, so the
     * stall is not paid again over the frames after it.
     */
    TORIRS_PACER_STALL_MS = 1000,

    /*
     * The draw budget to fall back to when the base one cannot be met: 33 ms,
     * or ~30 fps. Chosen because it is the rate the reference client settles
     * at on hardware like this, and because it leaves real slack -- a 24 ms
     * frame sleeps 9 ms of every 33 instead of nothing at all.
     */
    TORIRS_PACER_FALLBACK_PERIOD_MS = 33,

    /*
     * Consecutive frames agreeing before the budget moves. Long enough that a
     * single expensive frame -- a region load, a model bake -- does not drop
     * the client to 30 fps for the rest of the session, short enough that
     * walking into a heavy scene is answered within a second.
     */
    TORIRS_PACER_ADAPT_FRAMES = 40,

    /* The timed retry of the base budget (struct ToriRS_Pacer retry_*): first
     * after 3 s at the fallback, doubling on each try that fails within the
     * probation, never more than a minute apart. */
    TORIRS_PACER_RETRY_MS = 3000,
    TORIRS_PACER_RETRY_MAX_MS = 60000,
    TORIRS_PACER_PROBATION_MS = 10000
};

struct ToriRS_Pacer
{
    enum ToriRS_PacerKind kind;
    int period_ms; /* GameShell's `deltime` */
    int mindel_ms; /* GameShell's `mindel`; the deadline pacer has no floor */

    /*
     * The budget the SCREEN is paced to. Equal to period_ms until the machine
     * proves it cannot hold that, then TORIRS_PACER_FALLBACK_PERIOD_MS.
     *
     * Separate from period_ms because the simulation must not follow it. A
     * client drawing at 30 fps still ticks the world at 50 Hz; the two rates
     * are independent and conflating them would slow the game down instead of
     * the picture.
     */
    int draw_period_ms;
    /*
     * The CONFIGURED screen cap, in ms per drawn frame; 0 is none. Where the
     * adaptive budget above is what the machine can do, this is what the
     * profile or the player asked for -- revconfig's `[frame] cap_fps`, or the
     * cache's own Limit Framerate row when that profile hands the cap to CS2.
     * One number feeds both: ToriRS_Pacer_DrawPeriodMs answers the longer of
     * the two, and every draw decision reads that. A second cap path beside
     * the pacer is how the screen ended up gated at 15 fps while the loop,
     * the pacer trace and the FPS readout all said 50.
     */
    int cap_period_ms;
    /* TORIRS_PACER_ADAPT=0 pins the draw budget to period_ms. */
    int adapt;
    int adapt_behind; /* consecutive frames that did not fit */
    int adapt_ahead;  /* consecutive frames with room to spare */
    /*
     * The timed retry of the base budget. A frame at the fallback period runs
     * ~1.65 logic ticks, so its work overstates what a base-period frame
     * costs and the "room to spare" test alone could leave a phone at 30 fps
     * for good after one slow stretch (Moto X, 2026-12-03: work 19-20 ms at
     * 33 ms, 15-17 ms at 20 ms, the same scene). At `retry_at_us` the base
     * budget is tried again; a try that drops back within
     * TORIRS_PACER_PROBATION_MS doubles `retry_backoff_ms` (up to
     * TORIRS_PACER_RETRY_MAX_MS), one that holds resets it.
     */
    uint64_t retry_at_us;
    uint64_t probation_until_us;
    int retry_backoff_ms;
    int probation;

    /* GameShell state. Unused by TORIRS_PACER_DEADLINE. */
    uint64_t otim[TORIRS_PACER_OTIM_COUNT];
    int opos;
    int ratio;
    int del_ms;
    int count;
    uint64_t logic_ms;
    int seeded;
    /** When the last iteration began (BeginFrame): a gap past
     *  TORIRS_PACER_STALL_MS since it is a stall, not a rate. */
    uint64_t last_begin_ms;

    int last_logic_ticks;

    /* When the next picture is due: what ToriRS_Pacer_WaitDeadline said last.
     * 0 before the first wait. */
    uint64_t next_draw_ms;
    /* This iteration began before its picture was due: a packet or an answer
     * started it, and its wait says nothing of what a frame costs. */
    int began_early;
    /* This iteration's picture was drawn; one that was due had nothing new to
     * show, and is drawn as soon as something is. */
    int draw_taken;
    int draw_owed;

    /* ToriRS_Pacer_LockedDeadline's schedule: when the last frame was due to
     * end. 0 before the first locked frame. */
    uint64_t locked_due_ms;

    /*
     * TORIRS_PACER_TRACE=1. Answers the one question fps cannot: WHICH REGIME
     * the pacer is in. A frame that fits its budget and a frame that is behind
     * but waiting only `mindel` produce nearly the same frame rate, and only
     * one of them is the shape that collapses the Java client.
     */
    int trace;
    uint64_t trace_start_us;
    uint64_t trace_prev_us;
    uint64_t trace_wait_us;
    uint64_t trace_period_us;
    uint64_t trace_del_us;
    uint64_t trace_ratio_sum;
    uint64_t trace_frames;
    uint64_t trace_at_mindel;
};

/*
 * `period_ms` is the draw budget (20 for 50 fps). `mindel_ms` is the wait floor
 * and is GameShell-only; 0 reproduces the "no floor" arm.
 */
void ToriRS_Pacer_Init(
    struct ToriRS_Pacer* pacer, enum ToriRS_PacerKind kind, int period_ms, int mindel_ms);

/*
 * Name <-> kind, for `--pacer` and TORIRS_PACER. `*ok` is 0 on an unknown name,
 * and the returned kind is then meaningless -- the caller decides whether an
 * unknown name is a usage error or a fallback, because only the caller knows
 * whether it came from a flag or the environment.
 */
enum ToriRS_PacerKind ToriRS_Pacer_KindFromName(char const* name, int* ok);
char const* ToriRS_Pacer_KindName(enum ToriRS_PacerKind kind);

/*
 * Top of an iteration, before any frame work. Returns the clock to hand to
 * App_RunOnce, which derives its logic tick count from it.
 *
 * The deadline pacer returns `now_ms` untouched -- logic follows the wall clock
 * directly. The GameShell pacer returns its own clock, advanced by exactly the
 * number of ticks `ratio` says this iteration owes, so App_RunOnce runs that
 * many. Only App_RunOnce may be given this clock; everything else in the frame
 * wants real time.
 *
 * With pictures more than a cycle apart both follow the wall clock: iterations
 * are then of different lengths (a packet starts one between two pictures) and
 * the estimate, a mean of ten, would pay a short one as much as a long one.
 * The reference counts by the clock there too (class328.method7839).
 */
uint64_t ToriRS_Pacer_BeginFrame(struct ToriRS_Pacer* pacer, uint64_t now_ms);

/*
 * End of an iteration. Returns the absolute millisecond to wait until; a value
 * at or before `now_ms` means "do not wait".
 *
 * GameShell sleeps at the TOP of its loop and we wait at the bottom. The cycle
 * is the same either way, and the rate estimate is sampled at the same point
 * -- the top of the iteration -- in both.
 *
 * What it returns is also when the next PICTURE is due (ToriRS_Pacer_DrawDue):
 * one time for both, or a turn can wake for a picture that the gate then calls
 * early, and the wait after it makes that picture a whole period late. So an
 * iteration that began before its picture was due -- a wait ended by an
 * answer -- is told the same time again. Pictures of a capped screen are a
 * period apart on a schedule: one that ran late is followed by a shorter wait,
 * and more than a period late starts the schedule afresh. Asked once an
 * iteration, and also by one that will not wait.
 */
uint64_t ToriRS_Pacer_WaitDeadline(
    struct ToriRS_Pacer* pacer, uint64_t frame_start_ms, uint64_t now_ms);

/*
 * When a wait looks for packets next: the next game cycle, counted from the
 * iteration's begin. A picture may be more than a cycle long (a cap, a budget
 * that stepped down), and packets are read every cycle all the same, as the
 * reference does (rev-239 deob, class328.method7839: its capped loop sleeps to
 * the earlier of the next picture and the next cycle, and reads the socket in
 * every cycle). UINT64_MAX, never, where a picture is no longer than a cycle:
 * its iteration has read already.
 */
uint64_t ToriRS_Pacer_NextRead(
    struct ToriRS_Pacer const* pacer, uint64_t frame_start_ms, uint64_t now_ms);

/* The iteration that began at `frame_start_ms` has something to draw: is its
 * picture due? Judged by when it began, not by how long its work took before
 * it got to the picture. */
int ToriRS_Pacer_DrawDue(struct ToriRS_Pacer* pacer, uint64_t frame_start_ms);

/*
 * End of an iteration of a FRAME-LOCKED client (App_FrameLocked: every frame
 * pays one logic cycle, whatever either pacer above asks for). Returns the
 * absolute millisecond to wait until.
 *
 * Frames are due on a fixed schedule, period_ms apart, so a frame's world time
 * keeps step with the wall: a sleep that overshoots or a frame a little over
 * budget is made up by the next frames not waiting, and no frame ever runs
 * ahead of its slot. A frame more than a whole period past its slot -- a
 * party boundary blocked on a member, a load -- re-anchors the schedule at
 * now instead of racing to make the time up, so two lock-stepped clients
 * settle on one phase rather than one stalling on the other every tick.
 */
uint64_t ToriRS_Pacer_LockedDeadline(struct ToriRS_Pacer* pacer, uint64_t now_ms);

/* Logic ticks the last ToriRS_Pacer_BeginFrame asked for. */
int ToriRS_Pacer_LastLogicTicks(struct ToriRS_Pacer const* pacer);

/*
 * The budget the SCREEN is currently paced to, in ms. Equal to period_ms
 * unless the machine could not hold that rate; see draw_period_ms.
 */
int ToriRS_Pacer_DrawPeriodMs(struct ToriRS_Pacer const* pacer);

/**
 * State the configured screen cap: `fps` frames drawn per second at most, 0
 * for none. Idempotent and cheap, so the loop restates it every frame from
 * whatever owns the number (App_FrameCapFps). The world's tick rate is not
 * touched: a capped screen still simulates at period_ms.
 */
void ToriRS_Pacer_SetCapFps(struct ToriRS_Pacer* pacer, int fps);

/*
 * Close one iteration for the trace: `now_us` is the clock after the wait, and
 * `wait_us` is what the wait actually cost. No-op unless TORIRS_PACER_TRACE=1.
 *
 * `wait_us` is measured, not assumed. The whole Java finding was a requested
 * sleep costing sixteen times what it asked for, and a trace that prints the
 * request back to itself would have missed it.
 */
void ToriRS_Pacer_NoteFrame(struct ToriRS_Pacer* pacer, uint64_t now_us, uint64_t wait_us);

/*
 * What a native frame loop does between one App_RunOnce and the next
 * (main/main_frame.c MainFrame_Step): the loop's half of the frame contract (app_work.h,
 * beside the runners). Every lane that runs the shared loop -- macos, linux,
 * win32, win64, android -- decides here; the browser has no wait of its own
 * (its pacing is the event loop's).
 *
 *   NONE   straight into the next frame. A mode with no cap to keep
 *          (--uncapped, a replay, a content test), or work queued that can
 *          run now (the boot asked for its next frame): sleeping through it
 *          would pace the work instead of the screen.
 *   SLEEP  the ordinary wait: the sliced work is given what is left before
 *          the deadline (main/main_slice.c), then the loop sleeps out the
 *          rest.
 *   NAP    work is queued that only WAITS -- a read the platform has not
 *          answered, a join on one, another queue's state -- or the main
 *          queue's head waits on a read (a packet). Nothing can move
 *          it but the answer, so going straight on would spin the load
 *          queue against reads still on the wire; sleeping out the whole wait
 *          would leave a landed answer untaken until the next frame. The
 *          sliced work is given what is left, then the wait is slept in
 *          naps of TORIRS_LOOP_NAP_MS with a pump between them (App_PumpAsync,
 *          what the browser's torirs_web_io_pump does when a batch lands),
 *          and the wait ends the moment a pump moves anything.
 *
 * A mode with no wait still feeds the sliced work: the ledger's floor.
 */
enum ToriRS_LoopWait
{
    TORIRS_LOOP_WAIT_NONE = 0,
    TORIRS_LOOP_WAIT_SLEEP,
    TORIRS_LOOP_WAIT_NAP,
};

/* One nap of a NAP wait, in ms: the most a landed answer waits to be taken
 * up between frames. The pre-loop JS5 and launch waits in main.c nap the
 * same 1 ms. */
#define TORIRS_LOOP_NAP_MS 1u

struct ToriRS_LoopWaitInput
{
    /** --uncapped: no artificial wait at all. */
    int uncapped;
    /** An RSProx or command-bus replay, which paces itself. */
    int replay;
    /** A content test (ContentTest_Enabled), which runs as fast as it can. */
    int content_test;
    /** The last pump left work queued (App_AsyncPending). */
    int async_pending;
    /** ...some of which can run at once (App_AsyncRunnable). */
    int async_runnable;
    /** The main queue's head waits on a read (App_MainQueueWaitsOnRead): a
     *  packet the next frame's pump resumes the moment its answer lands. */
    int main_waits_on_read;
};

enum ToriRS_LoopWait ToriRS_Pacer_LoopWait(struct ToriRS_LoopWaitInput const* in);
char const* ToriRS_Pacer_LoopWaitName(enum ToriRS_LoopWait wait);

/*
 * THE DISPLAY'S PERIOD, where the platform paces the loop to it and does not
 * say what it is: the browser's requestAnimationFrame. The gap between two
 * callbacks is one refresh (16.7 ms at 60 Hz, 8.3 at 120), or several when a
 * frame overran, or less than one: a frame that starts late starts at once,
 * and the next is on time again. So neither the shortest gap nor the mean is
 * the period; the gap a quarter of a window's are shorter than is, as long as
 * a quarter of its frames took one refresh. A window rather than all time: a
 * display that changes rate (a laptop dropping to 60 Hz on battery) is
 * followed within one. 0 until the first window has closed.
 */
enum
{
    TORIRS_DISPLAY_PERIOD_WINDOW = 32,
    /* Shorter than any display this client meets (240 Hz is 4.2 ms): a period
     * under it is two callbacks the browser ran back to back, not a vsync. */
    TORIRS_DISPLAY_PERIOD_MIN_US = 4000,
};

struct ToriRS_DisplayPeriod
{
    uint64_t estimate_us;
    uint64_t window_us[TORIRS_DISPLAY_PERIOD_WINDOW];
    int window_count;
};

/* One period between two display-paced frame starts. */
void ToriRS_DisplayPeriod_Note(struct ToriRS_DisplayPeriod* display, uint64_t period_us);

#endif /* PACER_H */
