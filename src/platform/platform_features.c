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

#define MAILBOX TORIPLATFORM_WORKER_MAILBOX
#define SIGNAL TORIPLATFORM_WORKER_SIGNAL

static struct ToriPlatform_Features const chart[PLATFORM_COUNT] = {
    [PLATFORM_POSIX] = { "macOS and Linux", MAILBOX | SIGNAL },
    [PLATFORM_ANDROID] = { "Android", MAILBOX | SIGNAL },
    [PLATFORM_WINDOWS] = { "Windows", MAILBOX | SIGNAL },
    /* A Web Worker has a memory of its own: it cannot see the page's. */
    [PLATFORM_WEB] = { "web", MAILBOX },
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
