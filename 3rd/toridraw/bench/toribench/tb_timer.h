#ifndef TORIBENCH_TIMER_H
#define TORIBENCH_TIMER_H

/*
 * The finest clock each CPU has, fenced so that the timed work can neither
 * start before the first reading nor finish after the second.
 *
 * Ticks are wall time, not core cycles: rdtsc and cntvct run at a fixed rate
 * whatever the core does. tb_yardstick is how a change of core speed is seen.
 */

#include <stdint.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <x86intrin.h>
#define TB_TIMER_NAME "rdtsc/rdtscp"

static inline uint64_t
tb_tick_start(void)
{
    _mm_lfence();
    return __rdtsc();
}

static inline uint64_t
tb_tick_stop(void)
{
#if defined(__SSE4_1__) || defined(__x86_64__)
    unsigned int core;
    uint64_t const t = __rdtscp(&core);
#else
    /* A Pentium 4 has no rdtscp. */
    uint64_t t;
    _mm_lfence();
    t = __rdtsc();
#endif
    _mm_lfence();
    return t;
}

/** Whether the counter keeps one rate through every speed and sleep state. */
static inline int
tb_timer_invariant(void)
{
    unsigned int a, b, c, d;
    if( !__get_cpuid(0x80000007u, &a, &b, &c, &d) )
        return 0;
    return (d >> 8) & 1;
}

#elif defined(__aarch64__)
#define TB_TIMER_NAME "cntvct_el0"

static inline uint64_t
tb_tick_start(void)
{
    uint64_t t;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(t) : : "memory");
    return t;
}

static inline uint64_t
tb_tick_stop(void)
{
    uint64_t t;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0\n\tisb" : "=r"(t) : : "memory");
    return t;
}

static inline int
tb_timer_invariant(void)
{
    return 1;
}

#elif defined(__XTENSA__)
#define TB_TIMER_NAME "ccount"

static inline uint64_t
tb_tick_start(void)
{
    uint32_t t;
    __asm__ volatile("rsync\n\trsr.ccount %0" : "=a"(t) : : "memory");
    return t;
}

static inline uint64_t
tb_tick_stop(void)
{
    return tb_tick_start();
}

static inline int
tb_timer_invariant(void)
{
    return 1;
}

#else
/* armv7 and the web: user code is not let near a cycle counter. */
#define TB_TIMER_GENERIC 1
#if defined(__EMSCRIPTEN__)
#define TB_TIMER_NAME "performance.now"
#else
#define TB_TIMER_NAME "monotonic clock"
#endif

static inline int
tb_timer_invariant(void)
{
    return 1;
}
#endif

/** The system's monotonic clock, in nanoseconds. Coarser; used to calibrate. */
static inline uint64_t
tb_clock_ns(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1e6);
#elif defined(_WIN32)
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
#else
    struct timespec t;
#if defined(CLOCK_MONOTONIC_RAW)
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
#else
    clock_gettime(CLOCK_MONOTONIC, &t);
#endif
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
#endif
}

#if defined(TB_TIMER_GENERIC)
static inline uint64_t
tb_tick_start(void)
{
    return tb_clock_ns();
}

static inline uint64_t
tb_tick_stop(void)
{
    return tb_clock_ns();
}
#endif

struct TbTimer
{
    double ns_per_tick;
    /** Smallest step two readings can show. */
    double resolution_ns;
};

void
tb_timer_calibrate(struct TbTimer* out);

/** Ticks for a fixed chain of dependent multiplies: slower core, larger. */
uint64_t
tb_yardstick(void);

/** Keep this process on one core, as far as the system allows. Returns a
 *  description of what was done. */
const char*
tb_pin_to_one_core(void);

#endif
