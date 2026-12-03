#ifndef PERF_MEMCPY_PROFILE_H
#define PERF_MEMCPY_PROFILE_H

/*
 * Who calls memcpy, by call site and bytes -- a profiling-only build.
 *
 * simpleperf on the Moto X (Android 5.1) gives no call graphs, and
 * __memcpy_base was ~6% of the kind-12 Varrock frame with no caller to show.
 * Built with TORIRS_MEMCPY_PROFILE defined AND the link wrapping memcpy
 * (-Wl,--wrap=memcpy), every out-of-line memcpy the client's own objects
 * make goes through __wrap_memcpy, which histograms calls and bytes by
 * __builtin_return_address(0); MemcpyProfile_Frame prints the heaviest sites
 * every 600 frames as library offsets (`memcpy_profile:` lines), for
 * addr2line against the unstripped library. A copy made inside the GL driver
 * or bionic is not ours and never reaches the wrapper: a wrapper total far
 * below the profile's share says the copies are the driver's.
 *
 * Off (the default) this is one empty inline: nothing is compiled in.
 *
 *   make PLATFORM=android ... PLATFORM_CC="<clang> -DTORIRS_MEMCPY_PROFILE=1 -Wl,--wrap=memcpy"
 *
 * (32-bit ARM: the __aeabi_memcpy* helpers are defined by the profile itself.)
 */
#if defined(TORIRS_MEMCPY_PROFILE)
void
MemcpyProfile_Frame(void);
#else
static inline void
MemcpyProfile_Frame(void)
{
}
#endif

#endif
