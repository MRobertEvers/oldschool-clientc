/* A library with nothing in it, for a program whose tasks need no records. */
#include "library/cache_library.h"

#include <assert.h>
#include <stddef.h>

struct CacheLibrary*
CacheLibrary_NewWorker(void)
{
    return NULL;
}

void
CacheLibrary_Free(struct CacheLibrary* library)
{
    (void)library;
}

void
CacheLibrary_Take(
    struct CacheLibrary* library,
    struct CoopMsg msg,
    int* join)
{
    (void)library;
    (void)msg;
    (void)join;
    assert(0 && "this program links no library");
}

int
CacheLibrary_NextHave(
    struct CacheLibrary* library,
    struct CoopMsg* have,
    void** records)
{
    (void)library;
    (void)have;
    (void)records;
    return 0;
}

int
CacheLibrary_NextNeed(
    struct CacheLibrary* library,
    struct CoopMsg* need)
{
    (void)library;
    (void)need;
    return 0;
}

int
CacheLibrary_Step(
    struct CacheLibrary* library,
    uint64_t deadline_us)
{
    (void)library;
    (void)deadline_us;
    return 0;
}

void
CacheLibrary_Forget(struct CacheLibrary* library)
{
    (void)library;
}

void
CacheLibrary_LookAtStore(struct CacheLibrary* library)
{
    (void)library;
}

int
CacheLibrary_Owns(
    struct CacheLibrary const* library,
    struct ToriRS_Task const* task)
{
    (void)library;
    (void)task;
    return 0;
}

void
CacheLibrary_StoreCounts(
    struct CacheLibrary const* library,
    int* reads,
    int* not_resident)
{
    (void)library;
    *reads = 0;
    *not_resident = 0;
}
