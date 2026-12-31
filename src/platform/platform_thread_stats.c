#include "platform/platform_thread_stats.h"

#include <assert.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)

bool
ToriPlatform_ThreadSelf(struct ToriPlatform_Thread* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    return false;
}

bool
ToriPlatform_ThreadCpuUs(
    struct ToriPlatform_Thread const* thread,
    uint64_t* out_us)
{
    assert(thread);
    assert(out_us);
    /* ThreadSelf never answers true here, so no thread can be asked about. */
    assert(!"a browser has no thread clock");
    *out_us = 0;
    return false;
}

#elif defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

bool
ToriPlatform_ThreadSelf(struct ToriPlatform_Thread* out)
{
    HANDLE real = NULL;

    assert(out);
    memset(out, 0, sizeof(*out));
    /* GetCurrentThread is a pseudo handle that means "the caller" wherever it
     * is used; a reader on another thread needs a real one. */
    if( !DuplicateHandle(
            GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &real,
            THREAD_QUERY_INFORMATION, FALSE, 0) )
        return false;
    out->handle = (uintptr_t)real;
    out->valid = true;
    return true;
}

bool
ToriPlatform_ThreadCpuUs(
    struct ToriPlatform_Thread const* thread,
    uint64_t* out_us)
{
    FILETIME created;
    FILETIME exited;
    FILETIME kernel;
    FILETIME user;

    assert(thread);
    assert(thread->valid);
    assert(out_us);
    if( !GetThreadTimes((HANDLE)thread->handle, &created, &exited, &kernel, &user) )
        return false;
    /* 100 ns units. */
    *out_us = ((((uint64_t)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) +
               (((uint64_t)user.dwHighDateTime << 32) | user.dwLowDateTime)) /
              10u;
    return true;
}

#elif defined(__APPLE__)

#include <mach/mach.h>
#include <pthread.h>

bool
ToriPlatform_ThreadSelf(struct ToriPlatform_Thread* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
    /* The port pthread keeps for the thread: no reference to release. */
    out->handle = (uintptr_t)pthread_mach_thread_np(pthread_self());
    out->valid = true;
    return true;
}

bool
ToriPlatform_ThreadCpuUs(
    struct ToriPlatform_Thread const* thread,
    uint64_t* out_us)
{
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;

    assert(thread);
    assert(thread->valid);
    assert(out_us);
    if( thread_info((thread_act_t)thread->handle, THREAD_BASIC_INFO, (thread_info_t)&info, &count) !=
        KERN_SUCCESS )
        return false;
    *out_us = (uint64_t)info.user_time.seconds * 1000000u + (uint64_t)info.user_time.microseconds +
              (uint64_t)info.system_time.seconds * 1000000u + (uint64_t)info.system_time.microseconds;
    return true;
}

#else

#include <pthread.h>
#include <time.h>

bool
ToriPlatform_ThreadSelf(struct ToriPlatform_Thread* out)
{
    clockid_t clock;

    assert(out);
    memset(out, 0, sizeof(*out));
    if( pthread_getcpuclockid(pthread_self(), &clock) != 0 )
        return false;
    out->handle = (uintptr_t)clock;
    out->valid = true;
    return true;
}

bool
ToriPlatform_ThreadCpuUs(
    struct ToriPlatform_Thread const* thread,
    uint64_t* out_us)
{
    struct timespec ts;

    assert(thread);
    assert(thread->valid);
    assert(out_us);
    if( clock_gettime((clockid_t)thread->handle, &ts) != 0 )
        return false;
    *out_us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
    return true;
}

#endif
