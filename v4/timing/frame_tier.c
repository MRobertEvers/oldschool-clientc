#include "timing/frame_tier.h"

#include <assert.h>
#include <string.h>

struct FrameTierSettings
FrameTier_GetDefaultSettings(void)
{
    return (struct FrameTierSettings){
        .fps = { 50, 30, 12 },
        .fps_count = 3,
        .window = 11,
        .percentile = 50,
        .drop_after = 4,
        .idle_after = 10,
        .climb_after = 40,
        .climb_spare_percent = 20,
        .free_percent = 25,
    };
}

void
FrameTier_Init(
    struct FrameTier* t,
    struct FrameTierSettings const* settings)
{
    assert(t);
    assert(settings);
    assert(settings->fps_count >= 1);
    assert(settings->fps_count <= FRAME_TIER_MAX);
    assert(settings->window >= 1);
    assert(settings->window <= FRAME_TIER_WINDOW_MAX);
    memset(t, 0, sizeof(*t));
    t->climb_wait = settings->climb_after;
}

static uint32_t
measure_percentile_us(
    struct FrameTier const* t,
    int percentile)
{
    uint32_t sorted[FRAME_TIER_WINDOW_MAX];
    int at = (t->recent_count * percentile + 99) / 100 - 1;

    for( int i = 0; i < t->recent_count; i++ )
    {
        int to = i;

        for( ; to > 0 && sorted[to - 1] > t->recent_us[i]; to-- )
            sorted[to] = sorted[to - 1];
        sorted[to] = t->recent_us[i];
    }
    return sorted[at > 0 ? at : 0];
}

struct FrameCost
{
    uint64_t work_us;
    uint64_t all_us; /* and the visits */
};

static bool
fits_in_tier(
    struct FrameTierSettings const* settings,
    int tier,
    struct FrameCost const* need,
    int spare_percent)
{
    /* Of 100 x 100 parts of the frame. */
    uint64_t const frame = (uint64_t)10000 * 1000000u / (uint64_t)settings->fps[tier];
    uint64_t const all = need->all_us * (uint64_t)(100 + spare_percent) * 100u;
    uint64_t const own = need->work_us * (uint64_t)(100 + spare_percent) * 100u;

    return all <= frame && own <= frame / 100u * (uint64_t)(100 - settings->free_percent);
}

/* The frames of the fastest tier that a frame of this one lasts. */
static int
count_fastest_tier_frames(
    struct FrameTierSettings const* settings,
    int tier)
{
    return (settings->fps[0] + settings->fps[tier] / 2) / settings->fps[tier];
}

static int
switch_tier(
    struct FrameTier* t,
    int tier)
{
    t->tier = tier;
    t->slow_frames = 0;
    t->spare_frames = 0;
    t->frames_in_tier = 0;
    return tier;
}

int
FrameTier_AddFrame(
    struct FrameTier* t,
    struct FrameTierSettings const* settings,
    uint32_t own_us,
    uint32_t visits_us,
    bool tasks_busy)
{
    int const slowest = settings->fps_count - 1;
    struct FrameCost need;
    int length;

    assert(t);
    assert(settings);
    length = count_fastest_tier_frames(settings, t->tier);
    t->recent_us[t->recent_next] = own_us;
    t->recent_next = (t->recent_next + 1) % settings->window;
    t->recent_count += t->recent_count < settings->window;
    t->idle_frames = tasks_busy ? 0 : t->idle_frames + 1;
    if( !tasks_busy && t->idle_frames < settings->idle_after )
    {
        t->slow_frames = 0;
        return t->tier;
    }
    if( !tasks_busy )
    {
        /* No climb, so a drop that follows does not say that a climb did not last. */
        t->climbed = false;
        return switch_tier(t, 0);
    }

    need.work_us = measure_percentile_us(t, settings->percentile);
    need.all_us = need.work_us + visits_us;
    t->slow_frames = fits_in_tier(settings, t->tier, &need, 0) ? 0 : t->slow_frames + 1;
    t->spare_frames =
        t->tier > 0 && fits_in_tier(settings, t->tier - 1, &need, settings->climb_spare_percent)
            ? t->spare_frames + length
            : 0;
    t->frames_in_tier += length;
    if( t->slow_frames >= settings->drop_after && t->tier < slowest )
    {
        int tier = t->tier + 1;

        while( tier < slowest && !fits_in_tier(settings, tier, &need, 0) )
            tier++;
        if( t->climbed && t->frames_in_tier < t->climb_wait * 4 )
            t->climb_wait *= 2;
        return switch_tier(t, tier);
    }
    if( t->spare_frames >= t->climb_wait )
    {
        t->climbed = true;
        return switch_tier(t, t->tier - 1);
    }
    return t->tier;
}

uint32_t
FrameTier_FrameDurationUs(
    struct FrameTier const* t,
    struct FrameTierSettings const* settings)
{
    assert(t);
    assert(settings);
    return 1000000u / (uint32_t)settings->fps[t->tier];
}
