/*
 * The browser's store, the C half (taskworker_store.h): the read itself is
 * JavaScript, because the database is. The game thread's module links
 * platform/platform_worker_web.js, whose taskworker_web_store_begin reads
 * through the page's own reader; the worker module links
 * taskworker/taskworker_worker_web.js, whose taskworker_web_store_begin
 * opens a read-only connection of the worker's own. Either answers later,
 * through TaskWorker_ProgramStoreLanded.
 */
#include "taskworker/taskworker_store.h"

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

/* A JavaScript library function (above), in whichever module this is. */
extern void
taskworker_web_store_begin(
    struct TaskWorker_Program* program,
    uint32_t id,
    int table,
    int archive,
    int flags);

void
TaskWorkerStore_Begin(
    struct TaskWorker_Program* program,
    struct TaskWorker_StoreBacking** backing,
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
    taskworker_web_store_begin(program, id, table, archive, flags);
}

void
TaskWorkerStore_Free(struct TaskWorker_StoreBacking* backing)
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
