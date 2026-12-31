#include "platform/platform_memory.h"

#include <assert.h>
#include <stddef.h>

#if defined(__EMSCRIPTEN__)

#include <emscripten/heap.h>

bool
PlatformMemory_FootprintBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    /* A browser does not expose a process RSS. The live WebAssembly heap is
     * the client-owned memory visible from this lane. */
    *out_bytes = (uint64_t)emscripten_get_heap_size();
    return true;
}

bool
PlatformMemory_HeapBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    /* The heap IS the wasm memory: it grows in place and never shrinks. */
    *out_bytes = (uint64_t)emscripten_get_heap_size();
    return true;
}

#elif defined(_WIN32)

/* Version 1 keeps the XP lane on psapi.dll's GetProcessMemoryInfo instead of
 * the Vista-era K32 alias in kernel32.dll. */
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

bool
PlatformMemory_FootprintBytes(uint64_t* out_bytes)
{
    PROCESS_MEMORY_COUNTERS info;

    assert(out_bytes);
    if( !GetProcessMemoryInfo(GetCurrentProcess(), &info, sizeof(info)) )
    {
        *out_bytes = 0;
        return false;
    }
    *out_bytes = (uint64_t)info.WorkingSetSize;
    return true;
}

bool
PlatformMemory_HeapBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    /* The CRT heap's size is only learnt by walking every block of it
     * (HeapWalk, _heapwalk): not a read to take twice a second. */
    *out_bytes = 0;
    return false;
}

#elif defined(__APPLE__)

#include <mach/mach.h>

bool
PlatformMemory_FootprintBytes(uint64_t* out_bytes)
{
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;

    assert(out_bytes);
    if( task_info(
            mach_task_self(),
            MACH_TASK_BASIC_INFO,
            (task_info_t)&info,
            &count) != KERN_SUCCESS )
    {
        *out_bytes = 0;
        return false;
    }
    *out_bytes = (uint64_t)info.resident_size;
    return true;
}

bool
PlatformMemory_HeapBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    /*
     * No honest figure. malloc_zone_statistics is the read that would be it,
     * and on this macOS's allocator (xzone malloc) it does not move: 560 MB
     * of 1 MB, 500 B and 8 MB blocks malloc'd and touched left the default
     * zone at 0 MB in use and 12 MB reserved (Darwin 25.5, 2026-12-02). In
     * the client it read 781 MB while ToriMem alone held 818. Walking the
     * zones' regions would answer, and is not a read to take twice a second.
     */
    *out_bytes = 0;
    return false;
}

#elif defined(__linux__)

#include <malloc.h>
#include <stdio.h>
#include <unistd.h>

bool
PlatformMemory_FootprintBytes(uint64_t* out_bytes)
{
    FILE* statm;
    unsigned long total_pages;
    unsigned long resident_pages;
    long page_size;

    assert(out_bytes);
    statm = fopen("/proc/self/statm", "r");
    if( !statm )
    {
        *out_bytes = 0;
        return false;
    }
    if( fscanf(statm, "%lu %lu", &total_pages, &resident_pages) != 2 )
    {
        fclose(statm);
        *out_bytes = 0;
        return false;
    }
    fclose(statm);
    (void)total_pages;

    page_size = sysconf(_SC_PAGESIZE);
    if( page_size <= 0 )
    {
        *out_bytes = 0;
        return false;
    }
    *out_bytes = (uint64_t)resident_pages * (uint64_t)page_size;
    return true;
}

bool
PlatformMemory_HeapBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
#if defined(__ANDROID__)
    {
        /* Bionic's (scudo or jemalloc) mallinfo has no arena figure of its
         * own; what it holds is allocated plus free. */
        struct mallinfo const info = mallinfo();
        *out_bytes = (uint64_t)info.uordblks + (uint64_t)info.fordblks;
    }
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    {
        /* The main arena and the blocks mmapped for themselves. */
        struct mallinfo2 const info = mallinfo2();
        *out_bytes = (uint64_t)info.arena + (uint64_t)info.hblkhd;
    }
#else
    {
        struct mallinfo const info = mallinfo();
        *out_bytes = (uint64_t)(unsigned)info.arena + (uint64_t)(unsigned)info.hblkhd;
    }
#endif
    return true;
}

#else

bool
PlatformMemory_FootprintBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    *out_bytes = 0;
    return false;
}

bool
PlatformMemory_HeapBytes(uint64_t* out_bytes)
{
    assert(out_bytes);
    *out_bytes = 0;
    return false;
}

#endif
