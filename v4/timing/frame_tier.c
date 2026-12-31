#include "timing/frame_tier.h"

#include <assert.h>
#include <string.h>

struct FrameTierSettings
FrameTier_Defaults(void)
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
usual_us(
    struct FrameTier const* t,
    int percentile)
{
    uint32_t sorted[FRAME_TIER_WINDOW_MAX];
    int at = (t->last_count * percentile + 99) / 100 - 1;

    for( int i = 0; i < t->last_count; i++ )
    {
        int to = i;

        for( ; to > 0 && sorted[to - 1] > t->last_us[i]; to-- )
            sorted[to] = sorted[to - 1];
        sorted[to] = t->last_us[i];
    }
    return sorted[at > 0 ? at : 0];
}

struct Need
{
    uint64_t own_us;
    uint64_t all_us; /* and the visits */
};

static bool
fits(
    struct FrameTierSettings const* settings,
    int tier,
    struct Need const* need,
    int spare_percent)
{
    /* Of 100 x 100 parts of the frame. */
    uint64_t const frame = (uint64_t)10000 * 1000000u / (uint64_t)settings->fps[tier];
    uint64_t const all = need->all_us * (uint64_t)(100 + spare_percent) * 100u;
    uint64_t const own = need->own_us * (uint64_t)(100 + spare_percent) * 100u;

    return all <= frame && own <= frame / 100u * (uint64_t)(100 - settings->free_percent);
}

/* The frames of the fastest tier that a frame of this one lasts. */
static int
measure_graphic_duration(
    struct FrameTierSettings const* settings,
    int tier)
{
    return (settings->fps[0] + settings->fps[tier] / 2) / settings->fps[tier];
}

static int
change(
    struct FrameTier* t,
    int tier)
{
    t->tier = tier;
    t->too_slow = 0;
    t->room = 0;
    t->since = 0;
    return tier;
}

int
FrameTier_Next(
    struct FrameTier* t,
    struct FrameTierSettings const* settings,
    uint32_t own_us,
    uint32_t visits_us,
    bool tasks_busy)
{
    int const slowest = settings->fps_count - 1;
    struct Need need;
    int length;

    assert(t);
    assert(settings);
    length = measure_graphic_duration(settings, t->tier);
    t->last_us[t->last_at] = own_us;
    t->last_at = (t->last_at + 1) % settings->window;
    t->last_count += t->last_count < settings->window;
    t->idle = tasks_busy ? 0 : t->idle + 1;
    if( !tasks_busy && t->idle < settings->idle_after )
    {
        t->too_slow = 0;
        return t->tier;
    }
    if( !tasks_busy )
    {
        /* No climb, so a drop that follows does not say that a climb did not last. */
        t->climbed = false;
        return change(t, 0);
    }

    need.own_us = usual_us(t, settings->percentile);
    need.all_us = need.own_us + visits_us;
    t->too_slow = fits(settings, t->tier, &need, 0) ? 0 : t->too_slow + 1;
    t->room = t->tier > 0 && fits(settings, t->tier - 1, &need, settings->climb_spare_percent)
                  ? t->room + length
                  : 0;
    t->since += length;
    if( t->too_slow >= settings->drop_after && t->tier < slowest )
    {
        int tier = t->tier + 1;

        while( tier < slowest && !fits(settings, tier, &need, 0) )
            tier++;
        if( t->climbed && t->since < t->climb_wait * 4 )
            t->climb_wait *= 2;
        return change(t, tier);
    }
    if( t->room >= t->climb_wait )
    {
        t->climbed = true;
        return change(t, t->tier - 1);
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
