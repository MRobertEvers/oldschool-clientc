/*
 * The worker contract's common part: the pairs' type rows, the statics their
 * halves read, the clock. See taskworker.h for the rules and
 * taskworker_internal.h for the files of the machinery.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

/* ---- the pairs ------------------------------------------------------------ */

#define TASKWORKER_KIND(upper, camel) extern struct TaskWorker_Type const TaskWorker_Threaded_##camel##_Type;
TASKWORKER_KINDS
#undef TASKWORKER_KIND

static struct TaskWorker_Type const* const k_taskworker_types[TASKWORKER_KIND_COUNT] = {
    NULL,
#define TASKWORKER_KIND(upper, camel) &TaskWorker_Threaded_##camel##_Type,
    TASKWORKER_KINDS
#undef TASKWORKER_KIND
};

struct TaskWorker_Type const*
TaskWorker_TypeOf(int kind)
{
    assert(kind > TASKWORKER_KIND_NONE);
    assert(kind < TASKWORKER_KIND_COUNT);
    assert(k_taskworker_types[kind]);
    /* A pair says what a restart replays; there is no default. */
    assert(k_taskworker_types[kind]->conversation == TASKWORKER_STATELESS ||
           k_taskworker_types[kind]->conversation == TASKWORKER_STATEFUL);
    return k_taskworker_types[kind];
}

void
TaskWorker_PrepareStatics(void)
{
    for( int kind = TASKWORKER_KIND_NONE + 1; kind < TASKWORKER_KIND_COUNT; kind++ )
        if( k_taskworker_types[kind]->prepare )
            k_taskworker_types[kind]->prepare();
}

/* ---- the clock ---------------------------------------------------------------- */

uint64_t
TaskWorker_NowUs(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#elif defined(_WIN32)
    /* QueryPerformanceCounter: on XP too, where mingw's clock_gettime would
     * come from winpthreads. */
    LARGE_INTEGER now;
    LARGE_INTEGER freq;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart / freq.QuadPart) * 1000000 +
                      (now.QuadPart % freq.QuadPart) * 1000000 / freq.QuadPart);
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}
