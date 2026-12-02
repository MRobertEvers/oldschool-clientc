/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the C half
 * (platform/platform_worker_io.h). What it may touch: the persisted cache
 * only -- the page's IndexedDB "groups" store, read-only -- never the
 * network. The read itself is JavaScript, because the database is: its
 * JavaScript half is platform_web_worker_io.js, linked into both modules.
 * Which thread runs it: a Web Worker's (the worker module) or the game
 * thread's (the page's module: the serialized test placement and an audio deadline's read-now). Its game-thread
 * counterpart is platform_web_io.js. Either way a read answers later,
 * through TaskWorker_ProgramStoreLanded.
 */
#include "platform/platform_worker_io.h"

#include <rscache.h>

#include "rscache_alloc.h"

#include <assert.h>
#include <stdint.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

/* A JavaScript library function (above), in whichever module this is. */
extern void
ToriPlatformWeb_WorkerIO_Read(
    struct TaskWorker_Program* program,
    uint32_t id,
    int table,
    int archive,
    int flags);

void
ToriPlatform_WorkerIO_Read(
    struct TaskWorker_Program* program,
    struct ToriPlatform_WorkerIO** backing,
    struct TaskWorker_StoreConfig const* config,
    uint32_t id,
    int table,
    int archive,
    int flags)
{
    assert(program);
    assert(backing);
    assert(config);
    (void)backing;
    if( config->epoch != RSCACHE_EPOCH_DAT2 )
    {
        TaskWorker_ProgramStoreLanded(program, id, NULL);
        return;
    }
    ToriPlatformWeb_WorkerIO_Read(program, id, table, archive, flags);
}

extern int
ToriPlatformWeb_WorkerIO_Batches(void);

int
ToriPlatform_WorkerIO_Batches(struct ToriPlatform_WorkerIO const* backing)
{
    /* The pool is the script's, one per module. */
    assert(!backing);
    (void)backing;
    return ToriPlatformWeb_WorkerIO_Batches();
}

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

/* What the scripts on either side call. */
#if defined(__EMSCRIPTEN__)
EMSCRIPTEN_KEEPALIVE void
TaskWorker_Threaded_WireFree(struct TaskWorker_Wire* wire)
{
    ToriMem_Free(ToriMem_Net(), wire);
}
#endif
