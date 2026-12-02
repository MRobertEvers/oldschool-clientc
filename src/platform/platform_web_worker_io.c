/*
 * THE WORKER THREAD'S IO HARNESS, BROWSER, the C half
 * (platform/platform_worker_io.h); its JavaScript half, the Web Worker's
 * IndexedDB side, is platform_web_worker_io.js. The persisted cache only,
 * never the network. Compiled into the worker module (a Web Worker's thread)
 * and into the page's module (the inline placement, on the game thread). Its
 * game-thread counterpart is platform_web_io.js. The read itself is
 * JavaScript, because the database is. The game thread's module links
 * platform/platform_worker_web.js, whose ToriPlatformWeb_WorkerIO_Read reads
 * through the page's own reader; the worker module links
 * platform/platform_web_worker_io.js, whose ToriPlatformWeb_WorkerIO_Read
 * opens a read-only connection of the worker's own. Either answers later,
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
TaskWorker_WireFree(struct TaskWorker_Wire* wire)
{
    ToriMem_Free(ToriMem_Net(), wire);
}
#endif
