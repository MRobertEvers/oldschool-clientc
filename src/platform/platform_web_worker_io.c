/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the C half
 * (platform/platform_worker_io.h). What it may touch: the persisted cache
 * only -- the page's IndexedDB "groups" store, read-only -- never the
 * network. The read itself is JavaScript, because the database is: its
 * JavaScript half is platform_web_worker_io.js, linked into both modules.
 * Which thread runs it: a Web Worker's (the worker module), or a test's page.
 * Its game-thread counterpart is platform_web_io.js. A read answers later.
 */
#include "platform/platform_worker_io.h"

#include <rscache.h>

#include "rscache_alloc.h"

#include <assert.h>
#include <stdint.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

void
ToriPlatform_WorkerIO_Free(struct ToriPlatform_WorkerIO* backing)
{
    /* Nothing is held on this side: the connection is the script's. */
    assert(!backing);
    (void)backing;
}

/* ---- the load executor's transport (platform_worker_io_exec.c) --------- */

/* A JavaScript library function (platform_web_worker_io.js): queue the read
 * on the pool; it lands through ToriPlatformWeb_WorkerIOExec_Land. */
extern void
ToriPlatformWeb_WorkerIOExec_Read(
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    int table,
    int archive);

void
ToriPlatform_WorkerIO_ReadRaw(
    struct ToriPlatform_WorkerIO** backing,
    char const* dir,
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    int table,
    int archive)
{
    assert(backing);
    assert(dir);
    assert(exec);
    /* The connection and the pool are the script's: nothing held here. */
    assert(!*backing);
    (void)backing;
    (void)dir;
    ToriPlatformWeb_WorkerIOExec_Read(exec, token, table, archive);
}

#if defined(__EMSCRIPTEN__)
/* Room for a landed container, in the allocator the executor frees it with. */
EMSCRIPTEN_KEEPALIVE char*
ToriPlatformWeb_WorkerIOExec_RawNew(int size)
{
    char* bytes;

    assert(size > 0);
    bytes = RSCACHE_MALLOC((size_t)size);
    assert(bytes);
    return bytes;
}

/* A pooled read for the executor landed: `bytes` (from RawNew) or NULL. */
EMSCRIPTEN_KEEPALIVE void
ToriPlatformWeb_WorkerIOExec_Land(
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    char* bytes,
    int size)
{
    ToriPlatform_WorkerIOExec_Landed(exec, token, bytes, size);
}
#endif
