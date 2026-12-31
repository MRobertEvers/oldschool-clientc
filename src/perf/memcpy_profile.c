/*
 * The memcpy and helper profiles' state, histograms and 600-frame dumps:
 * profiling builds only (make MEMCPY_PROFILE=1, HELPER_PROFILE=1), and only
 * with the telemetry module: their sources are memcpy_profile and
 * helper_profile, so the bit, the meter and the one output path are the
 * module's. In any other build this unit is empty. @see perf/memcpy_profile.h.
 */
#include "perf/memcpy_profile.h"

#include <stdint.h>
#include <string.h>

#if TORIRS_MEMCPY_PROFILE_IN
#include <dlfcn.h>

#define MEMCPY_PROFILE_SLOTS 4096u
static struct
{
    uintptr_t site;
    uint64_t calls;
    uint64_t bytes;
} g_memcpy_sites[MEMCPY_PROFILE_SLOTS];
static uint64_t g_memcpy_dropped;

static void
memcpy_profile_note(uintptr_t site, size_t n)
{
    /* Off (TORIRS_TELEMETRY_OFF=memcpy_profile, or the master): the copy is
     * not recorded. */
    if( !ToriTelemetry_On(TORI_TELEM_SRC_MEMCPY_PROFILE) )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_MEMCPY_PROFILE);
    uint32_t h = (uint32_t)((site >> 1) * 2654435761u) & (MEMCPY_PROFILE_SLOTS - 1u);
    for( uint32_t probe = 0; probe < 32u; probe++, h = (h + 1u) & (MEMCPY_PROFILE_SLOTS - 1u) )
    {
        uintptr_t expected = 0;
        uintptr_t const at = __atomic_load_n(&g_memcpy_sites[h].site, __ATOMIC_RELAXED);
        if( at == site ||
            (at == 0 && (__atomic_compare_exchange_n(&g_memcpy_sites[h].site, &expected, site, 0,
                             __ATOMIC_RELAXED, __ATOMIC_RELAXED) ||
                         expected == site)) )
        {
            __atomic_fetch_add(&g_memcpy_sites[h].calls, 1u, __ATOMIC_RELAXED);
            __atomic_fetch_add(&g_memcpy_sites[h].bytes, (uint64_t)n, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_memcpy_dropped, 1u, __ATOMIC_RELAXED);
}

/* The compiler calls memcpy itself and, on 32-bit ARM, the EABI helpers
 * (__aeabi_memcpy8 for 8-aligned copies, 4, and the unaligned one), which the
 * toolchain's builtins library supplies as a bare tail branch to memcpy -- a
 * local symbol --wrap cannot reach. Defining them here keeps that library's
 * copies out of the link, and records the caller as the helper's own return
 * address. Every one then copies through the real memcpy (-Wl,--wrap=memcpy
 * makes __real_memcpy name it), never through a call the compiler could turn
 * back into a helper. */
void* __real_memcpy(void* dst, void const* src, size_t n);

void*
__wrap_memcpy(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    return __real_memcpy(dst, src, n);
}
#if defined(__arm__)
void
__aeabi_memcpy(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
void
__aeabi_memcpy4(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
void
__aeabi_memcpy8(void* dst, void const* src, size_t n)
{
    memcpy_profile_note((uintptr_t)__builtin_return_address(0), n);
    __real_memcpy(dst, src, n);
}
#endif

void
MemcpyProfile_Frame(void)
{
    static unsigned frames;
    if( !TORI_TELEM_ON(MEMCPY_PROFILE) )
        return;
    if( ++frames < 600u )
        return;
    frames = 0;
    uint64_t total_calls = 0;
    uint64_t total_bytes = 0;
    int top[24];
    int top_count = 0;
    for( uint32_t i = 0; i < MEMCPY_PROFILE_SLOTS; i++ )
    {
        if( !g_memcpy_sites[i].site )
            continue;
        total_calls += g_memcpy_sites[i].calls;
        total_bytes += g_memcpy_sites[i].bytes;
        /* Insertion into the top list, heaviest bytes first. */
        int at = top_count < 24 ? top_count++ : 24;
        while( at > 0 && g_memcpy_sites[top[at - 1]].bytes < g_memcpy_sites[i].bytes )
        {
            if( at < 24 )
                top[at] = top[at - 1];
            at--;
        }
        if( at < 24 )
            top[at] = (int)i;
    }
    TORI_TELEM_LINE(MEMCPY_PROFILE, "memcpy_profile: frames=600 calls=%llu bytes=%llu dropped=%llu\n",
        (unsigned long long)total_calls, (unsigned long long)total_bytes,
        (unsigned long long)g_memcpy_dropped);
    for( int k = 0; k < top_count; k++ )
    {
        Dl_info info;
        uintptr_t const site = g_memcpy_sites[top[k]].site;
        uintptr_t base = 0;
        char const* lib = "?";
        if( dladdr((void*)site, &info) && info.dli_fbase )
        {
            base = (uintptr_t)info.dli_fbase;
            lib = info.dli_fname ? info.dli_fname : "?";
            char const* slash = strrchr(lib, '/');
            if( slash )
                lib = slash + 1;
        }
        TORI_TELEM_LINE(MEMCPY_PROFILE, "memcpy_profile: site %s+0x%lx calls=%llu bytes=%llu\n", lib,
            (unsigned long)(site - base), (unsigned long long)g_memcpy_sites[top[k]].calls,
            (unsigned long long)g_memcpy_sites[top[k]].bytes);
    }
    memset(g_memcpy_sites, 0, sizeof(g_memcpy_sites));
    g_memcpy_dropped = 0;
}
#endif

#if TORIRS_HELPER_PROFILE_IN
/* Nothing here may divide or call strcmp: the helpers this counts call
 * HelperProfile_Note (the module's On, Hook and line path do neither). */
#include <dlfcn.h>

enum
{
    HELPER_PROFILE_KINDS = 8,
    HELPER_PROFILE_SLOTS = 4096,
    HELPER_PROFILE_TOP = 40,
};
static char const* const g_helper_names[HELPER_PROFILE_KINDS] = {
    "uidiv", "idiv", "uidivmod", "idivmod", "uldivmod", "ldivmod", "strcmp", "strncmp",
};
static struct
{
    uintptr_t site;
    uint32_t kind;
    uint64_t calls;
} g_helper_sites[HELPER_PROFILE_SLOTS];
static uint64_t g_helper_dropped;

void
HelperProfile_Note(uintptr_t site, uint32_t kind)
{
    if( !ToriTelemetry_On(TORI_TELEM_SRC_HELPER_PROFILE) )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_HELPER_PROFILE);
    /* The site and the kind together: one call site can reach two helpers. */
    uintptr_t const key = site ^ ((uintptr_t)kind << 28);
    uint32_t h = (uint32_t)((key >> 1) * 2654435761u) & (HELPER_PROFILE_SLOTS - 1u);
    for( uint32_t probe = 0; probe < 32u; probe++, h = (h + 1u) & (HELPER_PROFILE_SLOTS - 1u) )
    {
        uintptr_t expected = 0;
        uintptr_t const at = __atomic_load_n(&g_helper_sites[h].site, __ATOMIC_RELAXED);
        if( (at == site && g_helper_sites[h].kind == kind) ||
            (at == 0 && __atomic_compare_exchange_n(&g_helper_sites[h].site, &expected, site, 0,
                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) )
        {
            g_helper_sites[h].kind = kind;
            __atomic_fetch_add(&g_helper_sites[h].calls, 1u, __ATOMIC_RELAXED);
            return;
        }
    }
    __atomic_fetch_add(&g_helper_dropped, 1u, __ATOMIC_RELAXED);
}

void
HelperProfile_Frame(void)
{
    static unsigned frames;
    uint64_t per_kind[HELPER_PROFILE_KINDS] = { 0 };
    int top[HELPER_PROFILE_TOP];
    int top_count = 0;

    if( !TORI_TELEM_ON(HELPER_PROFILE) )
        return;
    if( ++frames < 600u )
        return;
    frames = 0;
    for( uint32_t i = 0; i < HELPER_PROFILE_SLOTS; i++ )
    {
        int at;
        if( !g_helper_sites[i].site || g_helper_sites[i].kind >= HELPER_PROFILE_KINDS )
            continue;
        per_kind[g_helper_sites[i].kind] += g_helper_sites[i].calls;
        at = top_count < HELPER_PROFILE_TOP ? top_count++ : HELPER_PROFILE_TOP;
        while( at > 0 && g_helper_sites[top[at - 1]].calls < g_helper_sites[i].calls )
        {
            if( at < HELPER_PROFILE_TOP )
                top[at] = top[at - 1];
            at--;
        }
        if( at < HELPER_PROFILE_TOP )
            top[at] = (int)i;
    }
    /* Totals for the 600 frames; the reader divides. */
    TORI_TELEM_LINE(HELPER_PROFILE, "helper_profile: frames=600 dropped=%llu\n", (unsigned long long)g_helper_dropped);
    for( int k = 0; k < HELPER_PROFILE_KINDS; k++ )
        TORI_TELEM_LINE(HELPER_PROFILE, "helper_profile: kind %s calls=%llu\n", g_helper_names[k],
            (unsigned long long)per_kind[k]);
    for( int k = 0; k < top_count; k++ )
    {
        Dl_info info;
        uintptr_t const site = g_helper_sites[top[k]].site;
        uintptr_t base = 0;
        if( dladdr((void*)site, &info) && info.dli_fbase )
            base = (uintptr_t)info.dli_fbase;
        TORI_TELEM_LINE(HELPER_PROFILE, "helper_profile: site +0x%lx %s calls=%llu\n", (unsigned long)(site - base),
            g_helper_names[g_helper_sites[top[k]].kind],
            (unsigned long long)g_helper_sites[top[k]].calls);
    }
    memset(g_helper_sites, 0, sizeof(g_helper_sites));
    g_helper_dropped = 0;
}
#endif
