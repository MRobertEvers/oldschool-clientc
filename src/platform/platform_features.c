#include "platform/platform_features.h"

#include <assert.h>

enum
{
    PLATFORM_POSIX,
    PLATFORM_ANDROID,
    PLATFORM_WINDOWS,
    PLATFORM_WEB,
    PLATFORM_COUNT
};

#define ENGINE TORIPLATFORM_WORKER_USE_ENGINE
#define RENDERER TORIPLATFORM_WORKER_USE_RENDERER

static struct ToriPlatform_Features const chart[PLATFORM_COUNT] = {
    [PLATFORM_POSIX] = { "macOS and Linux", ENGINE | RENDERER },
    [PLATFORM_ANDROID] = { "Android", ENGINE | RENDERER },
    [PLATFORM_WINDOWS] = { "Windows", ENGINE | RENDERER },
    /* A Web Worker has a memory of its own: it cannot see the page's scene or picture. */
    [PLATFORM_WEB] = { "web", ENGINE },
};

struct ToriPlatform_Features const*
ToriPlatform_Features_Here(void)
{
#if defined(__EMSCRIPTEN__)
    return &chart[PLATFORM_WEB];
#elif defined(_WIN32)
    return &chart[PLATFORM_WINDOWS];
#elif defined(__ANDROID__)
    return &chart[PLATFORM_ANDROID];
#else
    return &chart[PLATFORM_POSIX];
#endif
}

struct ToriPlatform_Features const*
ToriPlatform_Features_Chart(int* count)
{
    assert(count);
    *count = PLATFORM_COUNT;
    return chart;
}
