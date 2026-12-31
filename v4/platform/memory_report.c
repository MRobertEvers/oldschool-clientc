/* platform/memory_report.h on a Mac, Linux and Android: the pages in memory. */
#include "platform/memory_report.h"

#include "platform/platform_memory.h"
#include "telemetry/telemetry.h"
#include <sys/resource.h>

#include <stdint.h>

/* The kernel's own mark: in bytes on a Mac, in KB elsewhere. */
static double
measure_peak_mb(void)
{
    struct rusage usage = { 0 };

    (void)getrusage(RUSAGE_SELF, &usage);
#if defined(__APPLE__)
    return (double)usage.ru_maxrss / (1024.0 * 1024.0);
#else
    return (double)usage.ru_maxrss / 1024.0;
#endif
}

void
MemoryReport_PrintUsage(void)
{
    uint64_t now = 0;

    (void)PlatformMemory_FootprintBytes(&now);
    TORI_TELEM_LINE(
        MEM,
        "memory: %.1f MB resident at the end, %.1f MB at the most\n",
        (double)now / (1024.0 * 1024.0),
        measure_peak_mb());
}
