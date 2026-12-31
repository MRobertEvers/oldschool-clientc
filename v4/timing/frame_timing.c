#include "timing/frame_timing.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* v3's: of a frame, what Tasks may have before the picture. */
#define SHORT_SLICE_PART 8

void
FrameTiming_Init(
    struct FrameTiming* t,
    bool frame_locked,
    bool steps_by_clock)
{
    struct FrameTierSettings const settings = FrameTier_GetDefaultSettings();

    assert(t);
    memset(t, 0, sizeof(*t));
    t->frame_locked = frame_locked;
    t->steps_by_clock = steps_by_clock;
    FrameTiming_SetTiers(t, &settings);
}

void
FrameTiming_SetTiers(
    struct FrameTiming* t,
    struct FrameTierSettings const* settings)
{
    assert(t);
    assert(settings);
    t->tier_settings = *settings;
    FrameTier_Init(&t->tier, &t->tier_settings);
}

uint32_t
FrameTiming_FrameDurationUs(
    struct FrameTiming const* t,
    int max_fps)
{
    uint32_t by_tier;

    assert(t);
    by_tier = FrameTier_FrameDurationUs(&t->tier, &t->tier_settings);
    return max_fps > 0 && 1000000u / (uint32_t)max_fps > by_tier ? 1000000u / (uint32_t)max_fps
                                                                 : by_tier;
}

int
FrameTiming_GetTierFps(struct FrameTiming const* t)
{
    assert(t);
    return t->tier_settings.fps[t->tier.tier];
}

uint64_t
FrameTiming_LongStepEndUs(
    uint64_t now_us,
    uint32_t frame_duration_us)
{
    return now_us + frame_duration_us / 2;
}

void
FrameTiming_BeginFrame(
    struct FrameTiming* t,
    uint64_t began_us,
    uint64_t next_frame_us,
    uint64_t now_us)
{
    assert(t);
    assert(next_frame_us > began_us);
    t->began_us = began_us;
    t->duration_us = next_frame_us - began_us;
    t->step_began_us = now_us;
}

int
FrameTiming_TakeDueSteps(
    struct FrameTiming* t,
    uint64_t at_us)
{
    int due;

    assert(t);
    due = t->frame_locked && !t->steps_by_clock
              ? FrameClockStep_PayLocked(&t->clock, 1, TIMING_STEP_MS)
              : FrameClockStep_Pay(
                    &t->clock, at_us / 1000u, TIMING_STEP_MS, TIMING_MAX_STEPS_PER_FRAME);
    assert(due <= TIMING_MAX_STEPS_PER_FRAME);
    return due;
}

uint64_t
FrameTiming_BeginShortSlice(
    struct FrameTiming* t,
    uint64_t now_us,
    uint32_t frame_duration_us)
{
    assert(t);
    t->slice_began_us = now_us;
    return now_us + frame_duration_us / SHORT_SLICE_PART;
}

void
FrameTiming_EndShortSlice(
    struct FrameTiming* t,
    uint64_t now_us)
{
    assert(t);
    t->slice_us = now_us - t->slice_began_us;
}

void
FrameTiming_BeginDrawing(
    struct FrameTiming* t,
    uint64_t now_us)
{
    assert(t);
    t->draw_began_us = now_us;
}

void
FrameTiming_EndDrawing(
    struct FrameTiming* t,
    uint64_t now_us)
{
    assert(t);
    t->draw_ended_us = now_us;
    t->work_us = now_us - t->step_began_us - t->slice_us + t->steps_between_frames_us;
    t->steps_between_frames_us = 0;
}

static void
record_longest_frame(
    struct FrameTiming* t,
    uint64_t end_us)
{
    if( end_us - t->began_us > t->longest_frame_us )
        t->longest_frame_us = end_us - t->began_us;
}

bool
FrameTiming_EndFrame(
    struct FrameTiming* t,
    uint64_t now_us,
    uint64_t next_frame_us,
    struct FrameTimeBreakdown* parts)
{
    assert(t);
    assert(parts);
    t->frames++;
    if( t->frame_locked )
        return false;
    record_longest_frame(t, now_us);
    if( now_us <= next_frame_us )
        return false;
    t->late_frames++;
    *parts = (struct FrameTimeBreakdown){
        .all_us = now_us - t->began_us,
        .before_us = t->step_began_us - t->began_us,
        .step_us = t->draw_began_us - t->step_began_us,
        .slice_us = t->slice_us,
        .draw_us = t->draw_ended_us - t->draw_began_us,
        .tasks_us = now_us - t->draw_ended_us,
    };
    return true;
}

int
FrameTiming_ChooseTier(
    struct FrameTiming* t,
    uint32_t visits_us,
    bool tasks_busy)
{
    int was;

    assert(t);
    if( t->frame_locked )
        return 0;
    was = t->tier.tier;
    if( FrameTier_AddFrame(
            &t->tier, &t->tier_settings, (uint32_t)t->work_us, visits_us, tasks_busy) == was )
        return 0;
    t->tier_changes++;
    return t->tier_settings.fps[was];
}

uint64_t
FrameTiming_NextStepUs(struct FrameTiming const* t)
{
    double left_ms;

    assert(t);
    if( t->frame_locked || t->clock.last_ms == 0 || t->duration_us <= TIMING_STEP_MS * 1000 )
        return UINT64_MAX;
    left_ms = TIMING_STEP_MS - t->clock.accum_ms;
    /* The steps count whole milliseconds. */
    return (t->clock.last_ms + (uint64_t)ceil(left_ms)) * 1000u;
}

bool
FrameTiming_CountLateStep(
    struct FrameTiming* t,
    uint64_t from_us,
    uint64_t end_us)
{
    uint64_t due_us;

    assert(t);
    due_us = t->began_us + t->duration_us;
    if( from_us > due_us || end_us <= due_us )
        return false;
    t->late_frames++;
    record_longest_frame(t, end_us);
    return true;
}

void
FrameTiming_AddStepBetweenFrames(
    struct FrameTiming* t,
    uint64_t took_us)
{
    assert(t);
    t->steps_between_frames_us += took_us;
    t->steps_between_frames++;
}
