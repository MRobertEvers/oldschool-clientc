#ifndef PERF_MEMCPY_PROFILE_H
#define PERF_MEMCPY_PROFILE_H

/*
 * Two profiling-only builds of the client's telemetry (docs/TELEMETRY.md):
 * who calls memcpy, and who calls the ARMv7 divide helpers and strcmp, by
 * call site. Their mechanisms interpose a function every object in the client
 * calls -- memcpy, __aeabi_uidiv -- which no runtime switch can do, so each is
 * a build of its own; inside it the source's bit, the self-meter and the one
 * output path are the module's (sources memcpy_profile and helper_profile, on
 * by default in their build, TORIRS_TELEMETRY_OFF=<name> to silence one). With
 * the module compiled out (make TELEMETRY=0) neither exists, whatever the
 * switch says. Off -- the default -- each is one empty inline here.
 *
 * MEMCPY. simpleperf on the Moto X (Android 5.1) gives no call graphs, and
 * __memcpy_base was ~6% of the kind-12 Varrock frame with no caller to show.
 * Built with TORIRS_MEMCPY_PROFILE AND the link wrapping memcpy
 * (-Wl,--wrap=memcpy), every out-of-line memcpy the client's own objects
 * make goes through __wrap_memcpy, which histograms calls and bytes by
 * __builtin_return_address(0); MemcpyProfile_Frame prints the heaviest sites
 * every 600 frames as library offsets (`memcpy_profile:` lines), for
 * addr2line against the unstripped library. A copy made inside the GL driver
 * or bionic is not ours and never reaches the wrapper: a wrapper total far
 * below the profile's share says the copies are the driver's. (32-bit ARM:
 * the __aeabi_memcpy* helpers are defined by the profile itself.)
 *
 *   make -C src PLATFORM=android ANDROID_ABI=armeabi-v7a OPT=1 MEMCPY_PROFILE=1 ...
 *
 * HELPERS. On the ARMv7 phone a `/` or `%` the compiler cannot reduce to a
 * shift or a multiply is a call into the run-time library (__aeabi_uidiv,
 * __aeabi_idivmod, the 64-bit __aeabi_uldivmod/__aeabi_ldivmod...) and a flat
 * profile shows the helper, never the caller. perf/helper_profile_arm.S
 * defines those helpers (and strcmp/strncmp for the library's own calls), each
 * recording its caller through HelperProfile_Note; HelperProfile_Frame prints
 * calls per frame by helper and the heaviest sites every 600 frames
 * (`helper_profile:` lines), as library offsets for addr2line.
 *
 *   make -C src PLATFORM=android ANDROID_ABI=armeabi-v7a OPT=1 HELPER_PROFILE=1 ...
 *
 * (The makefile assembles the .S into the build's object directory and links
 * it; HELPER_PROFILE is armeabi-v7a only. Both add -g, for addr2line, and an
 * object-directory suffix of their own.)
 */

#include "telemetry/telemetry.h"

#include <stddef.h>
#include <stdint.h>

#if defined(TORIRS_MEMCPY_PROFILE) && TORIRS_TELEMETRY
#define TORIRS_MEMCPY_PROFILE_IN 1
#else
#define TORIRS_MEMCPY_PROFILE_IN 0
#endif
#if defined(TORIRS_HELPER_PROFILE) && TORIRS_TELEMETRY
#define TORIRS_HELPER_PROFILE_IN 1
#else
#define TORIRS_HELPER_PROFILE_IN 0
#endif

#if TORIRS_MEMCPY_PROFILE_IN
void
MemcpyProfile_Frame(void);
#else
static inline void
MemcpyProfile_Frame(void)
{
}
#endif

#if TORIRS_HELPER_PROFILE_IN
void
HelperProfile_Frame(void);

/** The .S stubs' note: (caller, helper kind). Divides nothing, compares no
 *  strings. */
void
HelperProfile_Note(
    uintptr_t site,
    uint32_t kind);
#else
static inline void
HelperProfile_Frame(void)
{
}
#endif

#endif
