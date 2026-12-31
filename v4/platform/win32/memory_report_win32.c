/* platform/memory_report.h on Windows: private bytes, the memory that is this process's alone,
 * whether it is in RAM or not. It is the "VM Size" of XP's Task Manager and the "Commit size" of
 * later ones. The 64 MB of the 2004 client (manifests/manifest_rs289lc_64mb.ini) are these. The
 * kernel keeps the peak, so nothing is missed between two looks. */
#include "log/torirs_log.h"
#include "platform/memory_report.h"

/* XP has it in psapi.dll and not in kernel32.dll; and psapi.h needs windows.h before it. */
#define PSAPI_VERSION 1
/* clang-format off */
#include <windows.h>
#include <psapi.h>
/* clang-format on */

#include <string.h>

/* What malloc has from the system. Of the part that is free, a hole between two blocks still
 * counts as the process's. */
struct HeapUsage
{
    double used_mb;
    double free_mb;
    int heaps;
};

/* Walks through every block: some milliseconds, so once and at the end. */
static struct HeapUsage
measure_heaps(void)
{
    HANDLE heaps[64];
    DWORD const count = GetProcessHeaps(sizeof(heaps) / sizeof(heaps[0]), heaps);
    struct HeapUsage usage = { 0 };

    for( DWORD i = 0; i < count && i < sizeof(heaps) / sizeof(heaps[0]); i++ )
    {
        PROCESS_HEAP_ENTRY entry;

        memset(&entry, 0, sizeof(entry));
        if( !HeapLock(heaps[i]) )
            continue;
        while( HeapWalk(heaps[i], &entry) )
            if( entry.wFlags & PROCESS_HEAP_ENTRY_BUSY )
                usage.used_mb += (double)(entry.cbData + entry.cbOverhead) / (1024.0 * 1024.0);
            else if( !(entry.wFlags & (PROCESS_HEAP_REGION | PROCESS_HEAP_UNCOMMITTED_RANGE)) )
                usage.free_mb += (double)(entry.cbData + entry.cbOverhead) / (1024.0 * 1024.0);
        HeapUnlock(heaps[i]);
        usage.heaps++;
    }
    return usage;
}

void
MemoryReport_PrintUsage(void)
{
    PROCESS_MEMORY_COUNTERS now = { .cb = sizeof(now) };
    double const mb = 1024.0 * 1024.0;
    struct HeapUsage heap;

    if( !GetProcessMemoryInfo(GetCurrentProcess(), &now, sizeof(now)) )
        return;
    heap = measure_heaps();
    TORIRS_REPORT(
        "memory: private bytes %.2f MB at the most, %.2f MB at the end; working set %.2f MB at the "
        "most\n",
        (double)now.PeakPagefileUsage / mb,
        (double)now.PagefileUsage / mb,
        (double)now.PeakWorkingSetSize / mb);
    TORIRS_REPORT(
        "memory: of them %.2f MB in blocks of %d heaps, and %.2f MB free between blocks\n",
        heap.used_mb,
        heap.heaps,
        heap.free_mb);
}
