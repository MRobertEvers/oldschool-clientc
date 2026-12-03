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

/*
 * Who calls the integer-divide helpers and strcmp/strncmp, by call site --
 * the same kind of profiling-only build, for the ARMv7 phone, where a `/` or
 * `%` the compiler cannot reduce to a shift or a multiply is a call into the
 * run-time library (__aeabi_uidiv, __aeabi_idivmod, the 64-bit
 * __aeabi_uldivmod/__aeabi_ldivmod...) and a flat profile shows the helper,
 * never the caller.
 *
 * perf/helper_profile_arm.S defines those helpers (and strcmp/strncmp for
 * the library's own calls), each recording its caller through
 * HelperProfile_Note; HelperProfile_Frame prints calls per frame by helper
 * and the heaviest sites every 600 frames (`helper_profile:` lines), as
 * library offsets for addr2line. Off -- the default -- it is one empty
 * inline and nothing is compiled in.
 *
 *   NDK=~/Library/Android/sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/darwin-x86_64
 *   $NDK/bin/armv7a-linux-androideabi21-clang -c -o helper_profile_arm.o src/perf/helper_profile_arm.S
 *   make PLATFORM=android ANDROID_ABI=armeabi-v7a ... \
 *       PLATFORM_CC="$NDK/bin/armv7a-linux-androideabi21-clang -g -DTORIRS_HELPER_PROFILE=1 $PWD/helper_profile_arm.o"
 *
 * (The object rides on the compiler driver because that is what links the
 * library; the compiles ignore it. -g is for addr2line.)
 */
#if defined(TORIRS_HELPER_PROFILE)
void
HelperProfile_Frame(void);
#else
static inline void
HelperProfile_Frame(void)
{
}
#endif

#endif
