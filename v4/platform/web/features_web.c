/* platform/features.h: one build for every browser, so what this one is on is asked of it. */
#include "platform/features.h"
#include "platform/platform_window.h"
#include "platform/renderer.h"

struct PlatformFeatures
Features_OfThisBuild(void)
{
    bool const is_phone = PlatformWeb_MobileDevice() != 0;

    return (struct PlatformFeatures){
        .is_phone = is_phone,
        .fingers = is_phone,
        .screen_keyboard = is_phone,
        .density_percent = 100,
    };
}

struct PlatformMachine
Features_OfThisMachine(void)
{
    return (struct PlatformMachine){
        .renderer = &Renderer_ES3,
        .lane = TORIRS_RENDERER_LANE_WEB,
        .late_wake_us = 20000, /* it is called when the screen is refreshed */
    };
}
