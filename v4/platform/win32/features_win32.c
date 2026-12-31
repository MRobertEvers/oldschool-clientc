/* platform/features.h: Windows XP, 32-bit, and Windows 10 and 11, 64-bit. */
#include "platform/features.h"
#include "platform/renderer.h"

struct PlatformFeatures
Features_GetBuildDefaults(void)
{
    return (struct PlatformFeatures){ .density_percent = 100 };
}

struct PlatformMachine
Features_GetMachineDefaults(void)
{
    return (struct PlatformMachine){
        .renderer = &Renderer_D3D9,
#if defined(_WIN64)
        .lane = TORIRS_RENDERER_LANE_WINDOWS,
#else
        .lane = TORIRS_RENDERER_LANE_WINDOWS_XP,
#endif
        .max_wake_delay_us = 5000,
        .has_full_pixel_density = true,
    };
}
