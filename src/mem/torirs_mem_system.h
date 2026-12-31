#ifndef TORIRS_MEM_SYSTEM_H
#define TORIRS_MEM_SYSTEM_H

/*
 * Where ToriMem's blocks come from: the C library, and on 32-bit Windows a heap of our own.
 * The one the C library uses there puts a low-fragmentation front end before itself, which
 * keeps the free slots of every size it has served: 3 MB of the 64 MB client's, after a
 * world was made, and as much more or less from one run to the next. Windows leaves it out
 * of a heap that is not serialized, so this one is not, and is entered one at a time here.
 *
 * For torirs_mem.c alone.
 */

#include <stdlib.h>

#if defined(_WIN32) && !defined(_WIN64)

#include <string.h>
#include <windows.h>

static HANDLE s_system_heap;
static CRITICAL_SECTION s_system_lock;
/* 0: not made, 1: being made, 2: made. */
static LONG s_system_made;

static void
system_enter(void)
{
    while( InterlockedCompareExchange(&s_system_made, 2, 2) != 2 )
    {
        if( InterlockedCompareExchange(&s_system_made, 1, 0) != 0 )
        {
            Sleep(0);
            continue;
        }
        InitializeCriticalSection(&s_system_lock);
        s_system_heap = HeapCreate(HEAP_NO_SERIALIZE, 0, 0);
        InterlockedExchange(&s_system_made, 2);
    }
    EnterCriticalSection(&s_system_lock);
}

/* NULL when there is no memory, as malloc. */
static void*
system_alloc(size_t size)
{
    void* p;

    system_enter();
    p = s_system_heap ? HeapAlloc(s_system_heap, 0, size) : NULL;
    LeaveCriticalSection(&s_system_lock);
    return p;
}

static void*
system_calloc(
    size_t count,
    size_t size)
{
    void* const p = size == 0 || count <= (size_t)-1 / size ? system_alloc(count * size) : NULL;

    if( p )
        memset(p, 0, count * size);
    return p;
}

/* Accepts NULL. */
static void
system_free(void* p)
{
    if( !p )
        return;
    system_enter();
    HeapFree(s_system_heap, 0, p);
    LeaveCriticalSection(&s_system_lock);
}

static void*
system_realloc(
    void* p,
    size_t size)
{
    if( !p )
        return system_alloc(size);
    system_enter();
    p = HeapReAlloc(s_system_heap, 0, p, size);
    LeaveCriticalSection(&s_system_lock);
    return p;
}

#else
#define system_alloc malloc
#define system_calloc calloc
#define system_free free
#define system_realloc realloc
#endif

#endif
