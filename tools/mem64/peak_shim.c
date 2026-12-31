/*
 * The most a process ever has from malloc at once, for tools/mem64/walk.sh: every
 * allocation of the process, the libraries' included, at the size it takes. Preloaded
 * (DYLD_INSERT_LIBRARIES, LD_PRELOAD); writes "<bytes>\n" to MEM64_PEAK_OUT at exit.
 */

#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#define SIZE_OF(p) malloc_size(p)
#else
#include <dlfcn.h>
#include <malloc.h>
#define SIZE_OF(p) malloc_usable_size(p)
#endif

static _Atomic long long s_live;
static _Atomic long long s_peak;

static void*
came(void* p)
{
    long long now;
    long long most;

    if( !p )
        return p;
    now = atomic_fetch_add(&s_live, (long long)SIZE_OF(p)) + (long long)SIZE_OF(p);
    most = atomic_load(&s_peak);
    while( now > most && !atomic_compare_exchange_weak(&s_peak, &most, now) )
        ;
    return p;
}

static void
goes(void* p)
{
    if( p )
        atomic_fetch_sub(&s_live, (long long)SIZE_OF(p));
}

__attribute__((destructor)) static void
report(void)
{
    char const* const path = getenv("MEM64_PEAK_OUT");
    FILE* const out = path ? fopen(path, "w") : NULL;

    if( !out )
        return;
    fprintf(out, "%lld\n", atomic_load(&s_peak));
    fclose(out);
}

#if defined(__APPLE__)
#define REAL(name) name
#define SHIM(name) shim_##name
#define INTERPOSE(name)                                                                            \
    __attribute__((used, section("__DATA,__interpose"))) static struct                             \
    {                                                                                              \
        void const* with;                                                                          \
        void const* what;                                                                          \
    } const s_interpose_##name = { (void const*)shim_##name, (void const*)name };
#else
void* __libc_malloc(size_t);
void* __libc_calloc(size_t, size_t);
void* __libc_realloc(void*, size_t);
void __libc_free(void*);
#define REAL(name) __libc_##name
#define SHIM(name) name
#define INTERPOSE(name)
#endif

void*
SHIM(malloc)(size_t size)
{
    return came(REAL(malloc)(size));
}

void*
SHIM(calloc)(
    size_t count,
    size_t size)
{
    return came(REAL(calloc)(count, size));
}

void*
SHIM(realloc)(
    void* p,
    size_t size)
{
    size_t const before = p ? SIZE_OF(p) : 0u;
    void* const now = REAL(realloc)(p, size);

    if( now || size == 0u )
        atomic_fetch_sub(&s_live, (long long)before);
    return came(now);
}

void
SHIM(free)(void* p)
{
    goes(p);
    REAL(free)(p);
}

INTERPOSE(malloc)
INTERPOSE(calloc)
INTERPOSE(realloc)
INTERPOSE(free)
