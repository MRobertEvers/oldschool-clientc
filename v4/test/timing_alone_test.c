/*
 * The time of a frame by itself: no GameCore, no scheduler, no clock. This test says what time it
 * is, frame by frame, as GameCore does. It is linked with timing/ alone and what that needs.
 */
#include "timing/frame_timing.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

/* What the parts of a frame take on this test's machine. */
struct Machine
{
    uint32_t before_us; /* until GameCore_Step */
    uint32_t game_us;
    uint32_t slice_us; /* Tasks before the picture, */
    uint32_t draw_us;
    uint32_t tasks_us; /* and after it; at least so long, for it runs until it is told to stop */
    uint32_t visits_us;
    bool busy; /* a Task has something to do */
};

static struct FrameTiming g_t;
static uint64_t g_at; /* when the next frame begins */
static int g_most_fps;
static struct FrameTimeBreakdown g_parts;
static uint64_t g_tasks_until; /* of the last frame, after its picture */

static void
begin(void)
{
    FrameTiming_Init(&g_t, false, false);
    g_at = 7000000;
    g_most_fps = 0;
}

/* A frame up to its end, without the steps that come due before the next picture. Returns how many
 * steps it had. */
static int
frame(
    struct Machine const* m,
    bool* late)
{
    uint32_t const length = FrameTiming_FrameDurationUs(&g_t, g_most_fps);
    uint64_t const next = g_at + length;
    uint64_t now = g_at + m->before_us;
    bool was_late;
    int steps;

    FrameTiming_BeginFrame(&g_t, g_at, next, now);
    steps = FrameTiming_TakeDueSteps(&g_t, g_at);
    now += m->game_us;
    CHECK(FrameTiming_BeginShortSlice(&g_t, now, length) == now + length / 8);
    now += m->slice_us;
    FrameTiming_EndShortSlice(&g_t, now);
    FrameTiming_BeginDrawing(&g_t, now);
    now += m->draw_us;
    FrameTiming_EndDrawing(&g_t, now);
    g_tasks_until = FrameTiming_NextStepUs(&g_t) < next ? FrameTiming_NextStepUs(&g_t) : next;
    now += m->tasks_us;
    was_late = FrameTiming_EndFrame(&g_t, now, next, &g_parts);
    if( late )
        *late = was_late;
    g_at = now > next ? now : next;
    return steps;
}

static struct Machine const k_quick = { 0, 4000, 1000, 3000, 2000, 500, false };

static void
test_ordinary_frames(void)
{
    bool late;

    begin();
    CHECK(frame(&k_quick, &late) == 0);
    OK("the first frame has no time behind it");
    for( int i = 0; i < 1000; i++ )
    {
        CHECK(frame(&k_quick, &late) == 1);
        CHECK(!late);
        CHECK(FrameTiming_NextStepUs(&g_t) == UINT64_MAX);
        CHECK(g_tasks_until == g_at);
        CHECK(FrameTiming_ChooseTier(&g_t, 500, true) == 0);
    }
    CHECK(g_t.work_us == 7000);
    CHECK(g_t.frames == 1001);
    CHECK(g_t.late_frames == 0);
    CHECK(g_t.longest_frame_us == 10000);
    CHECK(FrameTiming_GetTierFps(&g_t) == 50);
    OK("1000 frames of 20 ms: a step in each, none late, Tasks until the next");
}

static void
test_frame_of_50_ms(void)
{
    struct Machine const slow = { 1000, 10000, 4000, 15000, 20000, 500, false };
    bool late;

    begin();
    (void)frame(&k_quick, NULL);
    CHECK(frame(&slow, &late) == 1);
    CHECK(late);
    CHECK(g_t.late_frames == 1);
    CHECK(g_t.longest_frame_us == 50000);
    CHECK(g_parts.all_us == 50000);
    CHECK(g_parts.before_us == 1000);
    CHECK(g_parts.step_us == 14000);
    CHECK(g_parts.slice_us == 4000);
    CHECK(g_parts.draw_us == 15000);
    CHECK(g_parts.tasks_us == 20000);
    CHECK(g_t.work_us == 10000 + 15000);
    OK("a frame of 50 ms is late, and what it was made of is known");
    CHECK(frame(&k_quick, &late) == 2);
    CHECK(!late);
    /* 10 ms were left over. */
    CHECK(frame(&k_quick, NULL) == 1);
    g_at += 10000;
    CHECK(frame(&k_quick, NULL) == 2);
    CHECK(g_t.late_frames == 1);
    OK("the steps that it missed are done in the next, and what is left of a step is kept");
}

static void
test_stop(void)
{
    bool late;

    begin();
    (void)frame(&k_quick, NULL);
    (void)frame(&k_quick, NULL);
    g_at += 3000000;
    CHECK(frame(&k_quick, &late) == TIMING_MAX_STEPS_PER_FRAME);
    CHECK(!late);
    CHECK(frame(&k_quick, NULL) == 1);
    CHECK(frame(&k_quick, NULL) == 1);
    OK("after a stop of 3 s: %d steps, and then one a frame", TIMING_MAX_STEPS_PER_FRAME);
}

/* One second of 30 pictures: each step is done when it is due. */
static void
test_step_between_pictures(void)
{
    int steps = 0;
    int between = 0;
    uint64_t last_us = 0;

    begin();
    g_most_fps = 30;
    CHECK(FrameTiming_FrameDurationUs(&g_t, 30) == 33333);
    CHECK(FrameTiming_FrameDurationUs(&g_t, 60) == 20000);
    for( int i = 0; i <= 30; i++ )
    {
        uint64_t const began = g_at;
        uint64_t next;

        steps += frame(&k_quick, NULL);
        next = g_at;
        while( FrameTiming_NextStepUs(&g_t) < next )
        {
            uint64_t const at = FrameTiming_NextStepUs(&g_t);

            CHECK(at > began);
            CHECK(g_tasks_until == at || last_us > began);
            CHECK(at % 1000 == 0);
            CHECK(FrameTiming_TakeDueSteps(&g_t, at) == 1);
            CHECK(!FrameTiming_CountLateStep(&g_t, at, at + 2000 < next ? at + 2000 : next));
            FrameTiming_AddStepBetweenFrames(&g_t, 2000);
            last_us = at;
            steps++;
            between++;
        }
    }
    CHECK(steps >= 50);
    CHECK(steps <= 51);
    CHECK(between >= 20);
    CHECK(g_t.steps_between_frames == (uint32_t)between);
    CHECK(g_t.late_frames == 0);
    OK("31 frames of 33 ms: %d steps, %d of them between two pictures", steps, between);

    /* Its work is the frame's, once. */
    begin();
    g_most_fps = 30;
    (void)frame(&k_quick, NULL);
    CHECK(FrameTiming_NextStepUs(&g_t) == 7020000);
    CHECK(FrameTiming_TakeDueSteps(&g_t, 7020000) == 1);
    CHECK(FrameTiming_CountLateStep(&g_t, 7020000, 7034000));
    FrameTiming_AddStepBetweenFrames(&g_t, 14000);
    CHECK(g_t.late_frames == 1);
    CHECK(g_t.longest_frame_us == 34000);
    (void)frame(&k_quick, NULL);
    CHECK(g_t.work_us == 7000 + 14000);
    (void)frame(&k_quick, NULL);
    CHECK(g_t.work_us == 7000);
    /* It began too late: that is the frame's fault, and the frame was counted. */
    CHECK(!FrameTiming_CountLateStep(&g_t, g_at + 1, g_at + 5000));
    CHECK(g_t.late_frames == 1);
    OK("one that is over after the next picture was due is late; what it took is the game's work");
}

static void
test_tier_falls_and_comes_back(void)
{
    struct Machine const slow = { 0, 12000, 1000, 9000, 3000, 3000, true };
    int frames = 0;
    int was = 0;

    begin();
    while( !was && frames++ < 100 )
    {
        (void)frame(&slow, NULL);
        was = FrameTiming_ChooseTier(&g_t, slow.visits_us, slow.busy);
    }
    CHECK(was == 50);
    CHECK(frames == g_t.tier_settings.drop_after);
    CHECK(FrameTiming_GetTierFps(&g_t) == 30);
    CHECK(FrameTiming_FrameDurationUs(&g_t, 0) == 33333);
    CHECK(FrameTiming_FrameDurationUs(&g_t, 50) == 33333);
    CHECK(FrameTiming_FrameDurationUs(&g_t, 20) == 50000);
    for( int i = 0; i < 200; i++ )
    {
        (void)frame(&slow, NULL);
        CHECK(FrameTiming_ChooseTier(&g_t, slow.visits_us, slow.busy) == 0);
    }
    OK("21 ms of work and Tasks to run: 30 fps after %d frames, and it stays", frames);
    for( was = 0, frames = 0; !was && frames < 100; frames++ )
    {
        (void)frame(&k_quick, NULL);
        was = FrameTiming_ChooseTier(&g_t, 0, false);
    }
    CHECK(was == 30);
    CHECK(frames == g_t.tier_settings.idle_after);
    CHECK(FrameTiming_GetTierFps(&g_t) == 50);
    CHECK(g_t.tier_changes == 2);
    OK("with no Task busy: 50 again after %d", frames);
}

static void
test_other_tiers(void)
{
    struct FrameTierSettings tiers = FrameTier_GetDefaultSettings();

    begin();
    tiers.fps[0] = 25;
    tiers.fps_count = 1;
    FrameTiming_SetTiers(&g_t, &tiers);
    CHECK(FrameTiming_GetTierFps(&g_t) == 25);
    CHECK(FrameTiming_FrameDurationUs(&g_t, 0) == 40000);
    CHECK(FrameTiming_LongStepEndUs(1000, 40000) == 21000);
    OK("other tiers; a step that takes many frames has half of each");
}

static void
test_no_clock(void)
{
    struct FrameTimeBreakdown parts;

    for( int by_clock = 0; by_clock < 2; by_clock++ )
    {
        FrameTiming_Init(&g_t, true, by_clock);
        for( uint64_t i = 0; i < 50; i++ )
        {
            uint64_t const began = 5000000 + i * 40000;
            int const wanted = !by_clock ? 1 : i == 0 ? 0 : 2;

            FrameTiming_BeginFrame(&g_t, began, began + 20000, 0);
            CHECK(FrameTiming_TakeDueSteps(&g_t, began) == wanted);
            (void)FrameTiming_BeginShortSlice(&g_t, 0, 20000);
            FrameTiming_EndShortSlice(&g_t, 0);
            FrameTiming_BeginDrawing(&g_t, 0);
            FrameTiming_EndDrawing(&g_t, 0);
            CHECK(FrameTiming_NextStepUs(&g_t) == UINT64_MAX);
            CHECK(!FrameTiming_EndFrame(&g_t, 0, began + 20000, &parts));
            CHECK(FrameTiming_ChooseTier(&g_t, 90000, true) == 0);
        }
        CHECK(g_t.frames == 50);
        CHECK(g_t.late_frames == 0);
        CHECK(g_t.longest_frame_us == 0);
        CHECK(g_t.work_us == 0);
    }
    OK("frame-locked: a step a frame, or those that are due; nothing is late, no tier falls");
}

int
main(void)
{
    test_ordinary_frames();
    test_frame_of_50_ms();
    test_stop();
    test_step_between_pictures();
    test_tier_falls_and_comes_back();
    test_other_tiers();
    test_no_clock();
    printf("timing_alone: PASS\n");
    return 0;
}
