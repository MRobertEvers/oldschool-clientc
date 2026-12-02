/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the C half
 * (platform/platform_worker_io.h). What it may touch: the persisted cache
 * only -- the page's IndexedDB "groups" store, read-only -- never the
 * network. The read itself is JavaScript, because the database is: its
 * JavaScript half is platform_web_worker_io.js, linked into both modules.
 * Which thread runs it: a Web Worker's (the worker module) or the game
 * thread's (the page's module, the inline placement). Its game-thread
 * counterpart is platform_web_io.js. Either way a read answers later,
 * through TaskWorker_ProgramStoreLanded.
 */
#include "platform/platform_worker_io.h"

#include <rscache.h>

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

/* What the scripts on either side call. */
#if defined(__EMSCRIPTEN__)
EMSCRIPTEN_KEEPALIVE void
TaskWorker_Threaded_WireFree(struct TaskWorker_Wire* wire)
{
    ToriMem_Free(ToriMem_Net(), wire);
}
#endif
