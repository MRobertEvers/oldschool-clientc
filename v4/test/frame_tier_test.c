/* The tier rule, with made-up machines: `make -C v4 test-frame_tier`. A turn of Tasks takes 3
 * ms. */
#include "timing/frame_tier.h"

#include <stdio.h>

#define TURN_US 3000

static int g_failures;
#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct FrameTierSettings g_set;
static struct FrameTier g_tier;

static void
begin(void)
{
    g_set = FrameTier_GetDefaultSettings();
    g_set.free_percent = 0; /* test_free_part has it */
    FrameTier_Init(&g_tier, &g_set);
}

/* `frames` of them; the first whose tier is another than before, from 1; 0: none. */
static int
run(
    int frames,
    uint32_t own_us,
    bool wants)
{
    int changed = 0;

    for( int i = 1; i <= frames; i++ )
    {
        int const was = g_tier.tier;

        if( FrameTier_AddFrame(&g_tier, &g_set, own_us, TURN_US, wants) != was && !changed )
            changed = i;
    }
    return changed;
}

static void
test_defaults(void)
{
    begin();
    CHECK(FrameTier_FrameDurationUs(&g_tier, &g_set) == 20000);
    g_tier.tier = 1;
    CHECK(FrameTier_FrameDurationUs(&g_tier, &g_set) == 33333);
    g_tier.tier = 2;
    CHECK(FrameTier_FrameDurationUs(&g_tier, &g_set) == 83333);
}

static void
test_one_late_frame(void)
{
    begin();
    CHECK(run(60, 11000, true) == 0);
    CHECK(run(1, 48000, true) == 0);
    CHECK(run(200, 11000, true) == 0);
    CHECK(g_tier.tier == 0);
    /* A late one in every nine. */
    for( int i = 0; i < 300; i++ )
        run(1, i % 9 == 4 ? 27000 : 13000, true);
    CHECK(g_tier.tier == 0);
    CHECK(g_tier.slow_frames == 0);
}

static void
test_slow_machine(void)
{
    /* 20 + 3 ms is more than 20, less than 33. */
    begin();
    CHECK(run(100, 20000, true) == g_set.drop_after);
    CHECK(g_tier.tier == 1);
    /* 17 + 3 fits exactly. */
    begin();
    CHECK(run(100, 17000, true) == 0);
    CHECK(
        run(100, 17001, true) ==
        6 + g_set.drop_after - 1); /* the middle of 11 is a new one at the 6th */
    /* Past a tier that would not do. */
    begin();
    CHECK(run(4, 40000, true) == 4);
    CHECK(g_tier.tier == 2);
    /* And no lower than the last. */
    CHECK(run(100, 400000, true) == 0);
    CHECK(g_tier.tier == 2);
}

static void
test_hot_phone(void)
{
    int down[3] = { 0 };

    begin();
    for( int i = 1; i <= 1000; i++ )
    {
        int const was = g_tier.tier;

        run(1, 13000 + (uint32_t)i * 85, true);
        CHECK(g_tier.tier >= was);
        if( g_tier.tier != was )
            down[g_tier.tier] = i;
    }
    /* 17 ms is passed in frame 48, 30.33 ms in 204: 5 more until the middle one is, 3 more of
     * them. */
    CHECK(down[1] == 48 + 5 + 3);
    CHECK(down[2] == 204 + 5 + 3);
}

static void
test_climb_and_back_off(void)
{
    begin();
    CHECK(run(50, 21000, true) == 4);
    /* (13.6 + 3) * 1.2 = 19.9. The middle of 11 is a new one at the 6th. */
    CHECK(run(200, 13600, true) == 6 + g_set.climb_after / 2 - 1); /* a frame is as long as two */
    CHECK(g_tier.tier == 0);
    /* No spare room, no climb. */
    begin();
    run(50, 21000, true);
    CHECK(run(500, 13700, true) == 0);
    CHECK(g_tier.tier == 1);

    /* A climb that does not last: twice as long each time. */
    begin();
    run(20, 21000, true);
    for( int wait = 40; wait <= 320; wait *= 2 )
    {
        CHECK(g_tier.climb_wait == wait);
        CHECK(run(6 + wait / 2 - 1, 13000, true) == 6 + wait / 2 - 1);
        CHECK(g_tier.tier == 0);
        CHECK(run(20, 21000, true) == 9);
        CHECK(g_tier.tier == 1);
    }
    /* One that does last costs nothing more. */
    begin();
    run(20, 21000, true);
    run(6 + 40 / 2 - 1, 13000, true);
    run(40 * 4, 13000, true);
    run(20, 21000, true);
    CHECK(g_tier.tier == 1);
    CHECK(g_tier.climb_wait == 40);
}

/* A frame that fits, but leaves the Tasks less than a quarter: longer ones, for a map would come in
 * a few ms at a time. */
static void
test_free_part(void)
{
    begin();
    g_set.free_percent = 25;
    CHECK(run(100, 15000 - 100, true) == 0);
    CHECK(run(100, 15000 + 100, true) == 6 + g_set.drop_after - 1);
    CHECK(g_tier.tier == 1);
    begin();
    CHECK(run(100, 15000 + 100, true) == 0);
}

static void
test_no_task(void)
{
    begin();
    CHECK(run(500, 21000, false) == 0);
    CHECK(g_tier.tier == 0);
    /* The frames before are known: four too slow in a row, and no more. */
    CHECK(run(100, 21000, true) == 4);
    CHECK(g_tier.tier == 1);
    /* Up after ten idle frames, not after nine: a Task that waits for a read is idle too. */
    run(9, 21000, false);
    CHECK(g_tier.tier == 1);
    run(1, 21000, true);
    CHECK(g_tier.tier == 1);
    CHECK(run(10, 21000, false) == 10);
    CHECK(g_tier.tier == 0);
    /* That was no climb, so it is no reason to wait longer for the next. */
    CHECK(run(100, 21000, true) == 4);
    CHECK(g_tier.climb_wait == 40);
}

int
main(void)
{
    test_defaults();
    test_one_late_frame();
    test_slow_machine();
    test_hot_phone();
    test_climb_and_back_off();
    test_free_part();
    test_no_task();
    printf("frame_tier: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
