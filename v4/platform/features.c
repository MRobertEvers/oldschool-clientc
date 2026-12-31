#include "platform/features.h"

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
