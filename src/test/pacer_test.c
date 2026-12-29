#include "pacer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define TEST_ASSERT(cond, msg)                                                                 \
    do                                                                                         \
    {                                                                                          \
        if( !(cond) )                                                                          \
        {                                                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                    \
            failures++;                                                                        \
        }                                                                                      \
    } while( 0 )

/*
 * Drive `frames` iterations that each take exactly `period_ms` of real time and
 * report how much LOGIC time the pacer handed out across them.
 *
 * This is the property that matters and the one the two pacers are supposed to
 * share: however slowly the machine draws, the world must still advance at 50
 * ticks a second. A pacer that returns fewer ticks than the wall clock owes is
 * a client whose game runs in slow motion.
 *
 * `warmup` iterations run first and are not counted. GameShell's ring is ten
 * iterations long and starts full of the seed timestamp, so until it has turned
 * over once the estimate reads "no time has passed" and the pacer issues one
 * tick per draw whatever the real rate is. That start-up deficit is a fixed
 * one-off, not a drift, and measuring through it would hide the steady-state
 * rate this is actually asserting.
 */
static uint64_t
run_frames(
    struct ToriRS_Pacer* pacer, int warmup, int frames, int period_ms, int* total_ticks)
{
    uint64_t now = 1000;
    uint64_t first_logic = 0;
    uint64_t logic = 0;

    *total_ticks = 0;
    for( int i = 0; i < warmup; i++ )
    {
        ToriRS_Pacer_BeginFrame(pacer, now);
        now += (uint64_t)period_ms;
    }
    for( int i = 0; i < frames; i++ )
    {
        logic = ToriRS_Pacer_BeginFrame(pacer, now);
        if( i == 0 )
            first_logic = logic;
        *total_ticks += ToriRS_Pacer_LastLogicTicks(pacer);
        now += (uint64_t)period_ms;
    }
    return logic - first_logic;
}

static void
test_names(void)
{
    int ok = 0;

    ToriRS_Pacer_KindFromName("gameshell", &ok);
    TEST_ASSERT(ok, "'gameshell' is a known pacer name");

    ok = 0;
    TEST_ASSERT(
        ToriRS_Pacer_KindFromName("deadline", &ok) == TORIRS_PACER_DEADLINE,
        "'deadline' maps to the deadline pacer");
    TEST_ASSERT(ok, "'deadline' is a known pacer name");

    ok = 1;
    ToriRS_Pacer_KindFromName("gamshell", &ok);
    TEST_ASSERT(!ok, "a misspelled pacer name is reported as unknown");

    TEST_ASSERT(
        strcmp(ToriRS_Pacer_KindName(TORIRS_PACER_GAMESHELL), "gameshell") == 0,
        "gameshell kind names itself");
    TEST_ASSERT(
        strcmp(ToriRS_Pacer_KindName(TORIRS_PACER_DEADLINE), "deadline") == 0,
        "deadline kind names itself");
}

static void
test_deadline_pacer(void)
{
    struct ToriRS_Pacer pacer;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_DEADLINE, 20, 1);

    TEST_ASSERT(
        ToriRS_Pacer_BeginFrame(&pacer, 12345) == 12345,
        "the deadline pacer hands App_RunOnce the wall clock untouched");
    TEST_ASSERT(
        ToriRS_Pacer_LastLogicTicks(&pacer) == 0,
        "the deadline pacer counts no ticks of its own -- App_RunOnce does that");
    TEST_ASSERT(
        ToriRS_Pacer_WaitDeadline(&pacer, 1000, 1017) == 1020,
        "the deadline pacer waits to frame start + period, not to now + period");
    TEST_ASSERT(
        ToriRS_Pacer_WaitDeadline(&pacer, 1000, 1099) == 1020,
        "a deadline already past stays past, so an overrun costs no extra wait");
}

static void
test_locked_deadline(void)
{
    struct ToriRS_Pacer pacer;
    uint64_t due;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);

    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1000) == 1000,
        "the first locked frame anchors the schedule at now");
    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1005) == 1020,
        "a locked frame on time waits to its slot");
    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1023) == 1040,
        "a sleep that overshot its slot does not move the next one");
    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1075) == 1060,
        "a frame less than a period late is made up by not waiting");
    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1079) == 1080,
        "and the frame after it is back on the schedule");

    due = ToriRS_Pacer_LockedDeadline(&pacer, 1250);
    TEST_ASSERT(due == 1250, "a frame stalled past a whole period re-anchors at now");
    TEST_ASSERT(
        ToriRS_Pacer_LockedDeadline(&pacer, 1252) == 1270,
        "the re-anchored schedule does not race to make the stall up");

    uint64_t now = 2000;
    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    ToriRS_Pacer_LockedDeadline(&pacer, now);
    for( int i = 0; i < 300; i++ )
    {
        /* 4 ms of work, and every sleep overshoots by 3 ms */
        now += 4;
        due = ToriRS_Pacer_LockedDeadline(&pacer, now);
        now = (due > now ? due : now) + 3;
    }
    TEST_ASSERT(
        due == 2000 + 300 * 20,
        "300 locked frames with 3 ms overshoot each still take 300 periods");
}

/* On budget the reference runs exactly one logic tick per draw. */
static void
test_gameshell_on_budget(void)
{
    struct ToriRS_Pacer pacer;
    int ticks = 0;
    uint64_t logic;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    logic = run_frames(&pacer, 20, 200, 20, &ticks);

    TEST_ASSERT(pacer.ratio == 256, "a client meeting its 20 ms budget settles at ratio 256");
    TEST_ASSERT(ticks == 200, "one logic tick per draw when every frame fits the budget");
    TEST_ASSERT(logic == 200 * 20 - 20, "the logic clock advances 20 ms per tick");
}

/*
 * Half rate. The draw rate halves and the tick count per draw doubles, which is
 * the whole point of the design: logic is still 50 a second.
 */
static void
test_gameshell_catches_up(void)
{
    struct ToriRS_Pacer pacer;
    int ticks = 0;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    run_frames(&pacer, 20, 200, 40, &ticks);

    TEST_ASSERT(pacer.ratio == 128, "a client at half rate settles at ratio 128");
    TEST_ASSERT(ticks == 400, "two logic ticks per draw at half the draw rate");
}

/*
 * The rate need not divide the tick evenly. At 30 ms a frame the tick count
 * alternates, and only the AVERAGE is right -- which is what `count` carrying
 * its remainder across iterations buys.
 */
static void
test_gameshell_holds_logic_rate(void)
{
    int const periods[] = {20, 25, 30, 40, 55, 80};

    for( int i = 0; i < (int)(sizeof periods / sizeof periods[0]); i++ )
    {
        struct ToriRS_Pacer pacer;
        int ticks = 0;
        int const frames = 400;
        int const elapsed_ms = frames * periods[i];
        int expected = elapsed_ms / 20;
        int drift;

        ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
        run_frames(&pacer, 20, frames, periods[i], &ticks);

        drift = ticks - expected;
        if( drift < 0 )
            drift = -drift;
        /* Two ticks of slack for the `count` remainder in flight at either end
         * of the window; anything beyond that is the logic clock genuinely
         * losing time against the wall clock. */
        TEST_ASSERT(drift <= 2, "logic ticks track the wall clock at every draw rate");
    }
}

/*
 * The floor under the wait, and the reason the Java client gives up 41 % of its
 * frame on the XP box. `mindel` is what it cannot go below; 0 removes it.
 */
static void
test_gameshell_mindel_floor(void)
{
    struct ToriRS_Pacer pacer;
    int ticks = 0;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    run_frames(&pacer, 20, 50, 40, &ticks);
    TEST_ASSERT(pacer.del_ms == 1, "a client that is behind falls back to the mindel floor");
    TEST_ASSERT(
        ToriRS_Pacer_WaitDeadline(&pacer, 1000, 5000) == 5001,
        "the gameshell wait is a duration from now, not a deadline from frame start");

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 5);
    run_frames(&pacer, 20, 50, 40, &ticks);
    TEST_ASSERT(pacer.del_ms == 5, "a larger mindel raises the floor a behind frame waits");

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 0);
    run_frames(&pacer, 20, 50, 40, &ticks);
    TEST_ASSERT(pacer.del_ms == 0, "mindel 0 removes the floor");
    TEST_ASSERT(
        ToriRS_Pacer_WaitDeadline(&pacer, 1000, 5000) == 5000,
        "with no floor a client that is behind does not wait at all");
}

static void
test_loop_wait(void)
{
    struct ToriRS_LoopWaitInput in;

    memset(&in, 0, sizeof(in));
    TEST_ASSERT(ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_SLEEP, "nothing queued: the ordinary wait");

    in.async_pending = 1;
    TEST_ASSERT(
        ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NAP,
        "work that only waits is waited for in naps, never spun on");

    in.async_runnable = 1;
    TEST_ASSERT(
        ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NONE, "work that can run now is not slept through");

    memset(&in, 0, sizeof(in));
    in.main_waits_on_read = 1;
    TEST_ASSERT(
        ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NAP,
        "a packet waiting on a read is napped through, so its answer is taken up before the deadline");

    memset(&in, 0, sizeof(in));
    in.uncapped = 1;
    TEST_ASSERT(ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NONE, "--uncapped never waits");
    in.uncapped = 0;
    in.replay = 1;
    in.async_pending = 1;
    TEST_ASSERT(ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NONE, "a replay never waits, queued work or not");
    in.replay = 0;
    in.content_test = 1;
    TEST_ASSERT(ToriRS_Pacer_LoopWait(&in) == TORIRS_LOOP_WAIT_NONE, "a content test never waits");

    TEST_ASSERT(strcmp(ToriRS_Pacer_LoopWaitName(TORIRS_LOOP_WAIT_NAP), "nap") == 0, "names");
}

/* The browser lane's refresh, from the gaps between its frames. */
static void
test_display_period(void)
{
    struct ToriRS_DisplayPeriod display;

    memset(&display, 0, sizeof(display));
    for( int i = 0; i < TORIRS_DISPLAY_PERIOD_WINDOW - 1; i++ )
        ToriRS_DisplayPeriod_Note(&display, i % 3 ? 33333 : 16667);
    TEST_ASSERT(display.estimate_us == 0, "no estimate before the first window closes");
    /* A back-to-back pair of callbacks is not a vsync. */
    ToriRS_DisplayPeriod_Note(&display, 900);
    TEST_ASSERT(display.estimate_us == 0, "a period under the floor is not counted");
    ToriRS_DisplayPeriod_Note(&display, 33333);
    TEST_ASSERT(display.estimate_us == 16667, "the window's shortest period is the display's");
    /* The display slows to 30 Hz: the next window follows it. */
    for( int i = 0; i < TORIRS_DISPLAY_PERIOD_WINDOW; i++ )
        ToriRS_DisplayPeriod_Note(&display, 33333);
    TEST_ASSERT(display.estimate_us == 33333, "a display that changes rate is followed within a window");
    /* Every fifth frame starts late, so the gap after it is short. */
    for( int i = 0; i < TORIRS_DISPLAY_PERIOD_WINDOW; i++ )
        ToriRS_DisplayPeriod_Note(&display, i % 5 == 0 ? 22000 : i % 5 == 1 ? 11333 : 16667);
    TEST_ASSERT(display.estimate_us == 16667, "a late frame's short successor is not the display's period");
}

/*
 * The adaptive draw budget on a synthetic frame series. `work_us` is what a
 * frame costs; the wait is whatever is left of the current draw period. A
 * frame at the fallback period carries ~1.65 logic ticks, which the series
 * models as `fallback_extra_us` of extra work -- the reason the "room to
 * spare" test alone could never bring a phone back (Moto X, 2026-12-03).
 */
static int
adapt_run(struct ToriRS_Pacer* pacer, uint64_t* now_us, int ms, uint64_t work_us, uint64_t fallback_extra_us,
    int* periods_20, int* switches)
{
    int frames = 0;
    uint64_t const end = *now_us + (uint64_t)ms * 1000u;
    int last = ToriRS_Pacer_DrawPeriodMs(pacer);
    while( *now_us < end )
    {
        int const period = ToriRS_Pacer_DrawPeriodMs(pacer);
        uint64_t const budget = (uint64_t)period * 1000u;
        uint64_t const work = work_us + (period > 20 ? fallback_extra_us : 0u);
        uint64_t const wait = work >= budget ? 0u : budget - work;
        *now_us += work + wait;
        ToriRS_Pacer_NoteFrame(pacer, *now_us, wait);
        if( periods_20 && ToriRS_Pacer_DrawPeriodMs(pacer) == 20 )
            (*periods_20)++;
        if( switches && ToriRS_Pacer_DrawPeriodMs(pacer) != last )
            (*switches)++;
        last = ToriRS_Pacer_DrawPeriodMs(pacer);
        frames++;
    }
    return frames;
}

static void
test_adapt_recovers_after_burst(void)
{
    struct ToriRS_Pacer pacer;
    uint64_t now = 1000000u;
    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_DEADLINE, 20, 0);
    pacer.adapt = 1;
    adapt_run(&pacer, &now, 1000, 15000u, 0u, NULL, NULL);
    TEST_ASSERT(ToriRS_Pacer_DrawPeriodMs(&pacer) == 20, "a 15 ms scene holds 20 ms");
    /* A rebuild window: 3 s of 28 ms frames. */
    adapt_run(&pacer, &now, 3000, 28000u, 0u, NULL, NULL);
    TEST_ASSERT(ToriRS_Pacer_DrawPeriodMs(&pacer) == 33, "a 3 s burst of 28 ms frames falls back to 33 ms");
    /* Then 16 ms of work at 20 ms -- 20 ms at 33 ms, its extra ticks: the
     * "room to spare" test never passes; the retry must bring it back. */
    adapt_run(&pacer, &now, 4000, 16000u, 4000u, NULL, NULL);
    TEST_ASSERT(ToriRS_Pacer_DrawPeriodMs(&pacer) == 20, "back at 20 ms within 4 s of the burst ending");
    {
        int at20 = 0;
        int frames = adapt_run(&pacer, &now, 20000, 16000u, 4000u, &at20, NULL);
        TEST_ASSERT(at20 == frames, "and it stays there");
    }
}

static void
test_adapt_heavy_scene_does_not_flap(void)
{
    struct ToriRS_Pacer pacer;
    uint64_t now = 1000000u;
    int switches = 0;
    int at20 = 0;
    int frames;
    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_DEADLINE, 20, 0);
    pacer.adapt = 1;
    adapt_run(&pacer, &now, 3000, 24000u, 2000u, NULL, NULL);
    TEST_ASSERT(ToriRS_Pacer_DrawPeriodMs(&pacer) == 33, "a 24 ms scene settles at 33 ms");
    frames = adapt_run(&pacer, &now, 120000, 24000u, 2000u, &at20, &switches);
    /* Retries back off 3, 6, 12, 24, 48, 60 s: a handful of tries in two
     * minutes, each 40 frames long (~6.5% of the frames), nowhere near
     * flapping. */
    TEST_ASSERT(switches <= 12, "a 24 ms scene tries 20 ms at most a few times in two minutes");
    TEST_ASSERT(at20 * 10 < frames, "and spends under 10% of its frames at 20 ms");
}

/*
 * A capped screen: iterations of the given work, each waiting to the deadline
 * unless an answer ends its wait after `nap_ms`. Every one reaches its picture
 * with all its work done, as the loop does. Returns the longest time between
 * two pictures.
 */
static int
longest_gap(
    int cap_fps, int const* work_ms, int const* nap_ms, int count, int* pictures)
{
    struct ToriRS_Pacer pacer;
    uint64_t now = 100000;
    uint64_t drawn = 0;
    int longest = 0;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    ToriRS_Pacer_SetCapFps(&pacer, cap_fps);
    *pictures = 0;
    for( int i = 0; i < count; i++ )
    {
        uint64_t const start = now;
        uint64_t until;
        ToriRS_Pacer_BeginFrame(&pacer, now);
        now += (uint64_t)work_ms[i];
        if( ToriRS_Pacer_DrawDue(&pacer, start) )
        {
            if( drawn && (int)(now - drawn) > longest )
                longest = (int)(now - drawn);
            drawn = now;
            (*pictures)++;
        }
        until = ToriRS_Pacer_WaitDeadline(&pacer, start, now);
        if( nap_ms[i] && now + (uint64_t)nap_ms[i] < until )
            until = now + (uint64_t)nap_ms[i];
        now = until > now ? until : now;
    }
    return longest;
}

/* Judged by the clock after the work, an iteration a millisecond shorter than
 * the last was "early", was left out, and slept a whole period more: ten of
 * these forty, 100 ms apart at 20 fps. */
static void
test_a_shorter_frame_is_not_early(void)
{
    int work[40];
    int const nap[40] = { 0 };
    int pictures;
    for( int i = 0; i < 40; i++ )
        work[i] = i % 4 == 1 ? 20 : 18 - i % 2;
    TEST_ASSERT(longest_gap(20, work, nap, 40, &pictures) <= 53, "3 ms of difference is 3 ms");
    TEST_ASSERT(pictures == 40, "every iteration draws");
    /* One that does not fit is followed by a shorter wait: the schedule holds. */
    for( int i = 0; i < 40; i++ )
        work[i] = i == 10 ? 70 : 18;
    TEST_ASSERT(longest_gap(20, work, nap, 40, &pictures) == 102, "one of 70 ms");
    TEST_ASSERT(pictures == 40, "and none left out after it");
}

/* Waits ended early by answers: the picture still comes when it was due. */
static void
test_an_answer_moves_no_picture(void)
{
    int work[300];
    int nap[300];
    int pictures;
    for( int i = 0; i < 300; i++ )
    {
        work[i] = 3;
        nap[i] = 1 + i * 7 % 30;
    }
    TEST_ASSERT(longest_gap(20, work, nap, 300, &pictures) <= 50 + 3, "never more than an iteration late");
    TEST_ASSERT(pictures > 60, "about 20 a second");
}

/* A picture that was due and had nothing new in it is drawn when there is. */
static void
test_a_picture_with_nothing_new_stays_due(void)
{
    struct ToriRS_Pacer pacer;
    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_DEADLINE, 20, 0);
    TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, 1000), "the first is due");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 1000, 1002) == 1020, "a period later");
    TEST_ASSERT(!ToriRS_Pacer_DrawDue(&pacer, 1017), "a refresh before that is early");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 1017, 1018) == 1020, "and changes nothing");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 1033, 1034) == 1040, "one that draws nothing");
    TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, 1037), "leaves its picture to the next");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 1037, 1038) == 1040, "on the same schedule");
    TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, 1050), "which goes on");
}

/* Under a cap the socket is looked at every game cycle, from the iteration's begin. */
static void
test_packets_are_read_every_cycle(void)
{
    struct ToriRS_Pacer pacer;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    ToriRS_Pacer_SetCapFps(&pacer, 20);
    TEST_ASSERT(ToriRS_Pacer_NextRead(&pacer, 1000, 1008) == 1020, "8 ms of work: the first cycle's end");
    TEST_ASSERT(ToriRS_Pacer_NextRead(&pacer, 1000, 1020) == 1040, "looked at then: the next cycle's");
    TEST_ASSERT(ToriRS_Pacer_NextRead(&pacer, 1000, 1033) == 1040, "33 ms of work: the cycle it ended in");
    ToriRS_Pacer_SetCapFps(&pacer, 50);
    TEST_ASSERT(ToriRS_Pacer_NextRead(&pacer, 1000, 1008) == UINT64_MAX, "a picture a cycle: read once, at its begin");
}

/*
 * Half of a server's update has come when a picture is due, so it is left out; the
 * rest, 3 ms later, starts an iteration a cycle after that one. The picture is then
 * 20 ms late, not a whole 50, the next is on time, and the game's clock has paid every
 * iteration the time it took.
 */
static void
test_a_packet_between_two_pictures(void)
{
    struct ToriRS_Pacer pacer;
    uint64_t clock;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_GAMESHELL, 20, 1);
    ToriRS_Pacer_SetCapFps(&pacer, 20);
    for( uint64_t at = 1000; at < 2000; at += 50 )
    {
        clock = ToriRS_Pacer_BeginFrame(&pacer, at);
        TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, at), "every 50 ms a picture");
        TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, at, at + 10) == at + 50, "and the wait to the next");
    }
    /* Not drawn. */
    TEST_ASSERT(ToriRS_Pacer_BeginFrame(&pacer, 2000) - clock == 50, "50 ms of game");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 2000, 2005) == 2050, "the wait is the same");
    TEST_ASSERT(ToriRS_Pacer_NextRead(&pacer, 2000, 2005) == 2020, "but looks at 20");
    TEST_ASSERT(ToriRS_Pacer_BeginFrame(&pacer, 2020) - clock == 70, "20 ms of game");
    TEST_ASSERT(ToriRS_Pacer_LastLogicTicks(&pacer) == 1, "one cycle");
    TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, 2020), "the picture it owes");
    TEST_ASSERT(ToriRS_Pacer_WaitDeadline(&pacer, 2020, 2030) == 2050, "the next one's time stands");
    TEST_ASSERT(ToriRS_Pacer_BeginFrame(&pacer, 2050) - clock == 100, "30 ms of game");
    TEST_ASSERT(ToriRS_Pacer_DrawDue(&pacer, 2050), "on time");
}

/* An iteration a packet started has only the rest of a picture's time to wait. That is
 * not a machine that cannot keep up. */
static void
test_a_packet_is_no_slow_machine(void)
{
    struct ToriRS_Pacer pacer;

    ToriRS_Pacer_Init(&pacer, TORIRS_PACER_DEADLINE, 20, 0);
    pacer.adapt = 1;
    ToriRS_Pacer_WaitDeadline(&pacer, 1000, 1005);
    for( int i = 0; i < 2 * TORIRS_PACER_ADAPT_FRAMES; i++ )
    {
        ToriRS_Pacer_WaitDeadline(&pacer, 1010, 1020);
        ToriRS_Pacer_NoteFrame(&pacer, 1020000u + (uint64_t)i, 0u);
    }
    TEST_ASSERT(ToriRS_Pacer_DrawPeriodMs(&pacer) == 20, "the picture's rate stands");
}

int
main(void)
{
    test_names();
    test_loop_wait();
    test_display_period();
    test_deadline_pacer();
    test_locked_deadline();
    test_gameshell_on_budget();
    test_gameshell_catches_up();
    test_gameshell_holds_logic_rate();
    test_gameshell_mindel_floor();
    test_adapt_recovers_after_burst();
    test_adapt_heavy_scene_does_not_flap();
    test_a_shorter_frame_is_not_early();
    test_an_answer_moves_no_picture();
    test_a_picture_with_nothing_new_stays_due();
    test_packets_are_read_every_cycle();
    test_a_packet_between_two_pictures();
    test_a_packet_is_no_slow_machine();

    if( failures )
    {
        fprintf(stderr, "pacer_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pacer_test: ok\n");
    return 0;
}
