#include "platform/features.h"

#include "platform/renderer.h"

enum
{
    DESKTOP,
    ANDROID,
    ROWS
};

/* No row has `fetches` yet: the cache is a folder of this machine. */
static struct PlatformFeatures const k_chart[ROWS] = {
    [DESKTOP] = { .density_percent = 100 },
    [ANDROID] = { .is_phone = true,
                 .fingers = true,
                 .screen_keyboard = true,
                 .density_percent = 100 },
};

struct PlatformFeatures
Features_OfThisBuild(void)
{
#if defined(TORIRS_PLATFORM_ANDROID)
    return k_chart[ANDROID];
#else
    return k_chart[DESKTOP];
#endif
}

struct PlatformMachine
Features_OfThisMachine(void)
{
    return (struct PlatformMachine){
#if defined(TORIRS_PLATFORM_ANDROID)
        .renderer = &Renderer_ES3,
        .lane = TORIRS_RENDERER_LANE_ANDROID,
#else
        .renderer = &Renderer_GL3,
        .lane = TORIRS_RENDERER_LANE_DESKTOP,
#endif
        .late_wake_us = 5000,
        .all_pixels = true,
    };
}
