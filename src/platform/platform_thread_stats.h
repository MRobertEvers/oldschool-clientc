#ifndef TORIRS_PLATFORM_THREAD_STATS_H
#define TORIRS_PLATFORM_THREAD_STATS_H

/*
 * A thread's own CPU time, read from the OS when asked.
 *
 * What the Client Settings Status page divides by the wall time between two
 * samples to say how much of a core a thread used. A read, never a counter:
 * nothing here runs unless that page is open.
 *
 *   macOS    thread_info(THREAD_BASIC_INFO) on the thread's mach port
 *   Linux,   clock_gettime on pthread_getcpuclockid's clock
 *   Android
 *   Windows  GetThreadTimes on a real handle (DuplicateHandle of the pseudo
 *            handle). XP's tick is 15.6 ms, so a figure taken twice a second
 *            there is good to about three percent.
 *   Web      none: a browser has no thread clock. ToriPlatform_ThreadSelf
 *            answers false and the page says "n/a on this platform".
 */

#include <stdbool.h>
#include <stdint.h>

struct ToriPlatform_Thread
{
    /* The mach port, the CPU clock id, or the duplicated HANDLE. */
    uintptr_t handle;
    bool valid;
};

/** The calling thread, for reading later from any thread. False (and `out`
 *  invalid) where the platform has no thread clock. */
bool
ToriPlatform_ThreadSelf(struct ToriPlatform_Thread* out);

/** CPU time `thread` has used, user and system, in microseconds. False when
 *  the OS refused the read. `thread` must be one ThreadSelf answered true. */
bool
ToriPlatform_ThreadCpuUs(
    struct ToriPlatform_Thread const* thread,
    uint64_t* out_us);

#endif /* TORIRS_PLATFORM_THREAD_STATS_H */
