/* platform/features.h: one build for every browser, so what this one is on is asked of it. */
#include "platform/features.h"
#include "platform/platform_window.h"
#include "platform/renderer.h"

struct PlatformFeatures
Features_GetBuildDefaults(void)
{
    bool const is_phone = PlatformWeb_MobileDevice() != 0;

    return (struct PlatformFeatures){
        .is_phone = is_phone,
        .has_touch = is_phone,
        .has_screen_keyboard = is_phone,
        .keeps_function_keys = true,
        .density_percent = 100,
        .downloads_files = true,
    };
}

struct PlatformMachine
Features_GetMachineDefaults(void)
{
    return (struct PlatformMachine){
        .renderer = &Renderer_ES3,
        .lane = TORIRS_RENDERER_LANE_WEB,
        .max_wake_delay_us = 20000, /* it is called when the screen is refreshed */
    };
}
