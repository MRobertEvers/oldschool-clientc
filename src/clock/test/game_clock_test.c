/*
 * The game clock (docs/archive/2026-12/GAME_CLOCK.md): each source, speed moving WALL only,
 * a switch of source or speed that is continuous, the hold, k, and the
 * world's rules.
 *
 * Run: make -C src test-game-clock
 */

#include "clock/game_clock.h"

#include <stdio.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* One WALL frame: the pacer's estimate is the wall itself. */
static struct GameClockFrame
wall_frame(
    struct GameClock* c,
    uint64_t wall)
{
    GameClock_SetPacedNow(c, wall);
    return GameClock_BeginFrame(c, wall);
}

static void
test_wall_is_real_time(void)
{
    struct GameClock c;
    struct GameClockFrame f;

    GameClock_Init(&c);
    f = wall_frame(&c, 5000);
    TEST_ASSERT(f.game_ms == 5000, "WALL starts at the wall");
    TEST_ASSERT(f.frame_ms == 5000, "the frame clock starts at the wall");
    TEST_ASSERT(f.cycles_due == 0, "an unlocked frame is paid by the accumulator");
    f = wall_frame(&c, 5017);
    TEST_ASSERT(f.game_ms == 5017, "WALL follows the wall");
    TEST_ASSERT(GameClock_Source(&c) == GAME_CLOCK_WALL, "the source is WALL");
    /* A reading that goes back is no time. */
    f = wall_frame(&c, 5010);
    TEST_ASSERT(f.game_ms == 5017, "game time never goes back");
    f = wall_frame(&c, 5030);
    TEST_ASSERT(f.game_ms == 5037, "and carries on by the steps");
}

static void
test_speed_moves_wall_continuously(void)
{
    struct GameClock c;
    struct GameClockFrame f;

    GameClock_Init(&c);
    wall_frame(&c, 1000);
    GameClock_SetSpeed(&c, 4000);
    f = wall_frame(&c, 1010);
    TEST_ASSERT(f.game_ms == 1040, "4x: 10 ms of wall is 40 ms of game");
    GameClock_SetSpeed(&c, 1500);
    f = wall_frame(&c, 1011);
    f = wall_frame(&c, 1012);
    TEST_ASSERT(f.game_ms == 1043, "1.5x carries the half millisecond");
    GameClock_SetSpeed(&c, 1000);
    f = wall_frame(&c, 1112);
    TEST_ASSERT(f.game_ms == 1143, "back to real time without a jump");
}

static void
test_speed_never_reaches_cycles(void)
{
    struct GameClock c;
    struct GameClockFrame f;
    uint64_t before;

    GameClock_Init(&c);
    GameClock_SetSpeed(&c, 4000);
    wall_frame(&c, 1000);
    f = wall_frame(&c, 1100);
    TEST_ASSERT(f.game_ms == 1400, "4x on WALL");
    /* 4x -> Unlocked (20261207-215900.bin): the cycles decide alone. */
    GameClock_Lock(&c, GAME_CLOCK_LOCK_UNLOCKED, 1);
    TEST_ASSERT(GameClock_Source(&c) == GAME_CLOCK_CYCLES, "unlocked is CYCLES");
    before = wall_frame(&c, 1200).game_ms;
    TEST_ASSERT(before == 1400, "the frame of the switch adds nothing");
    for( int i = 0; i < 30; i++ )
    {
        GameClock_NoteCyclesRun(&c, 1);
        f = wall_frame(&c, 1200 + (uint64_t)i * 1000);
    }
    TEST_ASSERT(f.game_ms == before + 30 * GAME_CLOCK_CYCLE_MS, "30 cycles are 600 ms at any speed and any wall");
    TEST_ASSERT(f.cycles_due == 1, "a locked frame pays k");
    /* Relock: WALL x 4 again, from where the cycles left it. */
    GameClock_Lock(&c, GAME_CLOCK_LOCK_UNLOCKED, 0);
    before = wall_frame(&c, 50000).game_ms;
    f = wall_frame(&c, 50010);
    TEST_ASSERT(f.game_ms == before + 40, "relocked: 4x again, continuous");
}

static void
test_cycles_frame_clock(void)
{
    struct GameClock c;
    struct GameClockFrame f;

    GameClock_Init(&c);
    GameClock_Lock(&c, GAME_CLOCK_LOCK_BOUNDED, 1);
    f = wall_frame(&c, 777);
    TEST_ASSERT(f.game_ms == GAME_CLOCK_LOCKED_ORIGIN_MS, "locked from boot starts at 1000");
    TEST_ASSERT(f.frame_ms == GAME_CLOCK_LOCKED_ORIGIN_MS, "and so does the frame clock");
    f = wall_frame(&c, 99999);
    TEST_ASSERT(f.game_ms == 1000, "a frame that ran no cycle moves nothing");
    GameClock_NoteCyclesRun(&c, 1);
    f = wall_frame(&c, 99999);
    TEST_ASSERT(f.game_ms == 1020, "a frame that ran cycles is 20 ms");
}

static void
test_k_stretch_and_seek(void)
{
    struct GameClock c;
    struct GameClockFrame f;

    GameClock_Init(&c);
    GameClock_SetCyclesPerFrame(&c, 3);
    GameClock_Lock(&c, GAME_CLOCK_LOCK_BOUNDED, 1);
    wall_frame(&c, 0);
    GameClock_NoteCyclesRun(&c, 3);
    f = wall_frame(&c, 0);
    TEST_ASSERT(f.game_ms == 1060, "k = 3: a frame is 60 ms");
    TEST_ASSERT(f.cycles_due == 3, "and pays 3");
    TEST_ASSERT(GameClock_WorldMs(&c) - 0 == 60, "the world steps the cycles x 20");
    GameClock_SetSeekCyclesPerFrame(&c, 30);
    TEST_ASSERT(GameClock_CyclesPerFrame(&c) == 30, "a seek pays 30 a frame");
    GameClock_NoteCyclesRun(&c, 30);
    f = wall_frame(&c, 0);
    TEST_ASSERT(f.game_ms == 1120, "the seek keeps k's stretch on game time");
    TEST_ASSERT(GameClock_WorldMs(&c) == 60 + 600, "and the world steps the 30 cycles");
    GameClock_SetSeekCyclesPerFrame(&c, 0);
    TEST_ASSERT(GameClock_CyclesPerFrame(&c) == 3, "k is back");
    /* Not locked: the seek's cycles do not apply. */
    GameClock_Init(&c);
    GameClock_SetSeekCyclesPerFrame(&c, 30);
    TEST_ASSERT(GameClock_CyclesPerFrame(&c) == 1, "unlocked frames ignore the seek's k");
}

static void
test_virtual_and_hold(void)
{
    struct GameClock c;
    struct GameClockFrame f;
    struct GameClockWorld const* w;

    GameClock_Init(&c);
    GameClock_SetSource(&c, GAME_CLOCK_VIRTUAL);
    GameClock_SetCyclesPerFrame(&c, 3);
    GameClock_Lock(&c, GAME_CLOCK_LOCK_BOUNDED, 1);
    GameClock_SetVirtualNow(&c, 1000);
    f = GameClock_BeginFrame(&c, 123);
    w = GameClock_World(&c);
    TEST_ASSERT(f.game_ms == 1000 && f.frame_ms == 1000, "VIRTUAL reads the test's clock");
    TEST_ASSERT(!w->stepped, "the first frame does not step the world");
    GameClock_SetVirtualNow(&c, 1020);
    f = GameClock_BeginFrame(&c, 456);
    TEST_ASSERT(f.game_ms == 1060, "stretched by k");
    TEST_ASSERT(f.frame_ms == 1020, "the frame's stamp is the test's own");
    TEST_ASSERT(w->stepped && w->source == GAME_CLOCK_VIRTUAL, "the world steps with it");
    GameClock_Hold(&c, 1);
    f = GameClock_BeginFrame(&c, 789);
    TEST_ASSERT(f.cycles_due == 0, "a held frame pays nothing");
    TEST_ASSERT(!w->stepped, "and the world stands still");
    /* A lock engaged while held is fine: VIRTUAL stays VIRTUAL. */
    GameClock_Lock(&c, GAME_CLOCK_LOCK_PARTY, 1);
    TEST_ASSERT(GameClock_Source(&c) == GAME_CLOCK_VIRTUAL, "a lock does not move VIRTUAL");
    GameClock_Hold(&c, 0);
}

static void
test_recorded(void)
{
    struct GameClock c;
    struct GameClockFrame f;

    GameClock_Init(&c);
    GameClock_SetSource(&c, GAME_CLOCK_RECORDED);
    GameClock_SetRecordedNow(&c, 42);
    f = GameClock_BeginFrame(&c, 9000);
    TEST_ASSERT(f.game_ms == 42 && f.frame_ms == 42, "RECORDED reads the recording");
    GameClock_SetRecordedNow(&c, 59);
    f = GameClock_BeginFrame(&c, 1);
    TEST_ASSERT(f.game_ms == 59, "whatever the wall says");
    TEST_ASSERT(f.wall_ms == 1, "the wall is reported, for pacing only");
}

static void
test_world_rules(void)
{
    struct GameClock c;
    struct GameClockWorld const* w;

    /* The wall, capped for a replay. */
    GameClock_Init(&c);
    GameClock_SetWorldStallCap(&c, 1000);
    w = GameClock_World(&c);
    wall_frame(&c, 0);
    wall_frame(&c, 50);
    TEST_ASSERT(w->ms == 50 && w->source == GAME_CLOCK_WALL, "the world follows the wall");
    wall_frame(&c, 5050);
    TEST_ASSERT(w->ms == 1050, "a stall is capped");
    /* A speed takes the world off the wall onto the cycles. */
    GameClock_SetSpeed(&c, 2000);
    GameClock_NoteCyclesRun(&c, 4);
    wall_frame(&c, 5060);
    TEST_ASSERT(w->ms == 1050 + 80 && w->source == GAME_CLOCK_CYCLES, "a speed's world is the cycles");

    /* TORIRS_EMBED_CLOCK_MS on an unlocked client. */
    GameClock_Init(&c);
    GameClock_SetWorldStep(&c, 20);
    w = GameClock_World(&c);
    wall_frame(&c, 0);
    wall_frame(&c, 1);
    TEST_ASSERT(w->ms == 40 && w->source == GAME_CLOCK_STEP && w->stepped, "the step a frame");

    /* Locked: the cycles win over the step. */
    GameClock_Lock(&c, GAME_CLOCK_LOCK_BOUNDED, 1);
    wall_frame(&c, 2);
    TEST_ASSERT(w->ms == 40 && !w->stepped && w->source == GAME_CLOCK_CYCLES, "no cycle, no step");

    /* A watched client party-locked: 20 ms every frame, cycles or not. */
    GameClock_Init(&c);
    GameClock_SetWorldWatched(&c, 1);
    w = GameClock_World(&c);
    wall_frame(&c, 100);
    wall_frame(&c, 130);
    TEST_ASSERT(w->ms == 130 && w->source == GAME_CLOCK_WALL, "a watched world on the wall");
    GameClock_Lock(&c, GAME_CLOCK_LOCK_PARTY, 1);
    wall_frame(&c, 130);
    TEST_ASSERT(w->ms == 150 && w->stepped, "a watched party steps 20 a frame");
    /* Watched and unlocked: only frames that ran a cycle. */
    GameClock_Init(&c);
    GameClock_SetWorldWatched(&c, 1);
    GameClock_Lock(&c, GAME_CLOCK_LOCK_UNLOCKED, 1);
    w = GameClock_World(&c);
    wall_frame(&c, 0);
    wall_frame(&c, 0);
    TEST_ASSERT(w->ms == 0 && !w->stepped, "unlocked and watched: no cycle, no step");
    GameClock_NoteCyclesRun(&c, 1);
    wall_frame(&c, 0);
    TEST_ASSERT(w->ms == 20 && w->stepped, "a frame that ran a cycle");
}

/* Time away is a running total that only climbs, and makes no game time. */
static void
test_asleep_total(void)
{
    struct GameClock c;
    uint64_t game_before;

    GameClock_Init(&c);
    TEST_ASSERT(GameClock_AsleepTotalMs(&c) == 0, "nothing away before the first reading");
    GameClock_SetAsleepTotal(&c, 5000);
    TEST_ASSERT(GameClock_AsleepTotalMs(&c) == 5000, "a reading is kept");
    /* Two clocks read a moment apart can read a hair lower; it is not kept. */
    GameClock_SetAsleepTotal(&c, 4999);
    TEST_ASSERT(GameClock_AsleepTotalMs(&c) == 5000, "a lower reading moved the total back");

    wall_frame(&c, 1000);
    game_before = GameClock_GameMs(&c);
    GameClock_SetAsleepTotal(&c, 605000);
    wall_frame(&c, 1020);
    TEST_ASSERT(GameClock_GameMs(&c) - game_before == 20, "time away moved game time");
}

int
main(void)
{
    test_wall_is_real_time();
    test_speed_moves_wall_continuously();
    test_speed_never_reaches_cycles();
    test_cycles_frame_clock();
    test_k_stretch_and_seek();
    test_virtual_and_hold();
    test_recorded();
    test_world_rules();
    test_asleep_total();
    if( g_failures )
    {
        printf("test-game-clock: %d FAILED\n", g_failures);
        return 1;
    }
    printf("test-game-clock: PASS\n");
    return 0;
}
