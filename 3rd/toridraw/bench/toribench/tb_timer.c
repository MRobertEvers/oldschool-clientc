#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "tb_timer.h"

#include <assert.h>
#include <stddef.h>

#if defined(__APPLE__)
#include <pthread/qos.h>

#include <pthread.h>
#elif defined(__linux__)
#include <sched.h>
#endif

void
tb_timer_calibrate(struct TbTimer* out)
{
    uint64_t const wall_start = tb_clock_ns();
    uint64_t const tick_start = tb_tick_start();
    uint64_t wall_end, tick_end, step = UINT64_MAX;

    assert(out);
    do
        wall_end = tb_clock_ns();
    while( wall_end - wall_start < 20000000u );
    tick_end = tb_tick_stop();
    assert(tick_end > tick_start);
    out->ns_per_tick = (double)(wall_end - wall_start) / (double)(tick_end - tick_start);

    for( int i = 0; i < 2000; i++ )
    {
        uint64_t const a = tb_tick_start();
        uint64_t b;
        do
            b = tb_tick_start();
        while( b == a );
        if( b - a < step )
            step = b - a;
    }
    out->resolution_ns = (double)step * out->ns_per_tick;
}

uint64_t
tb_yardstick(void)
{
    uint64_t const start = tb_tick_start();
    uint32_t x = 3;
    for( int i = 0; i < 4000; i++ )
    {
        x *= 0x9E3779B1u;
        /* Hides x from the optimiser, so each multiply waits for the last. */
        __asm__ volatile("" : "+r"(x));
    }
    return tb_tick_stop() - start;
}

const char*
tb_pin_to_one_core(void)
{
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    return "one thread, highest priority class (macOS cannot pin)";
#elif defined(__linux__)
    /* The core we are on, not core 0, which takes most interrupts. */
    int const core = sched_getcpu();
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core < 0 ? 0 : core, &set);
    return sched_setaffinity(0, sizeof(set), &set) == 0 ? "one thread, pinned to one core"
                                                        : "one thread, pinning refused";
#elif defined(_WIN32)
    DWORD_PTR process, system, core = 1;
    if( GetProcessAffinityMask(GetCurrentProcess(), &process, &system) )
        while( core && !(core & process) )
            core <<= 1;
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    return SetThreadAffinityMask(GetCurrentThread(), core) ? "one thread, pinned to one core"
                                                           : "one thread, pinning refused";
#else
    return "one thread";
#endif
}
