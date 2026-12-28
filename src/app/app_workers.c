/*
 * The platform's worker thread: whether this session may use it, and who
 * sends to it (App_Init's app_workers_init).
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "engine/cache_provider.h"
#include "library/cache_library.h"
#include "platform/platform_worker_thread.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int
App_WorkerThreadAllowed(struct App const* app)
{
    assert(app);
    if( App_FrameLocked(app) )
        return 0;
    /* RevConfig [memory] worker_heap_mb=0: this revision gives the worker no
     * heap, so there is no worker thread, whatever the setting says. */
    if( app->revconfig_profile.memory.worker_heap_mb == 0 )
        return 0;
    return !RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF);
}

int
App_WorkerThreadOffered(struct App* app)
{
    assert(app);
    if( !app->worker_thread )
        return 0;
    /* Not offered on a revision that gives it no heap (worker_heap_mb=0): the
     * Client Settings toggle says so instead of switching nothing. */
    if( app->revconfig_profile.memory.worker_heap_mb == 0 )
        return 0;
    return ToriPlatform_WorkerThread_Budget(app->worker_thread)->workers > 0;
}

/*
 * The platform's worker thread, and who sends to it: the IO executor
 * (compressed archives) and the coop bridge (sealed tasks).
 */
void
app_workers_init(
    struct App* app,
    struct AppConfig const* cfg)
{
    app->worker_thread = ToriPlatform_WorkerThread_New();
    /* The revision's limit (RevConfig [memory] worker_heap_mb=), before any
     * sender can start it. */
    if( ((size_t)app->revconfig_profile.memory.worker_heap_mb << 20) > PLATFORM_WORKER_HEAP_MAX )
    {
        TORIRS_ERR("revconfig: [memory] worker_heap_mb=%d is over the most a worker may "
            "hold (%u MB, PLATFORM_WORKER_HEAP_MAX)\n",
            app->revconfig_profile.memory.worker_heap_mb,
            (unsigned)(PLATFORM_WORKER_HEAP_MAX >> 20));
        abort();
    }
    /* 0: no worker on this revision (App_WorkerThreadAllowed); nothing to cap. */
    if( app->revconfig_profile.memory.worker_heap_mb > 0 )
        ToriPlatform_WorkerThread_SetHeapLimit(
            app->worker_thread, (size_t)app->revconfig_profile.memory.worker_heap_mb << 20);
    /* A frame-locked run never uses it, from its first read on (the boot's),
     * nor a client whose Worker thread setting is off; App_PumpAsync keeps
     * this current every frame after (the setting loads with preferences,
     * after this). */
    ToriPlatform_WorkerThread_SetAllowed(app->worker_thread, App_WorkerThreadAllowed(app));
    Platform_IO_SetWorkerThread(app->frame_runner.px, app->worker_thread);
    /* The reads the executor may decompress on that thread are the parallel
     * and deferred queues' that the main queue is not draining on; the main
     * queue's own batch has no needed_now, so its reads never go. */
    app->frame_runner.io->needed_now = App_IOItemNeededNow;
    app->frame_runner.io->needed_now_ud = app;
    app->background_runner.io->needed_now = App_IOItemNeededNow;
    app->background_runner.io->needed_now_ud = app;
    ToriRS_TaskQueue_SetDeferred(app->background_runner.queue);
    app->coop = CoopBridge_New(app->background_runner.queue, app->frame_runner.queue, app->worker_thread);
    CacheProvider_SetCoop(app->provider, app->coop);
    app->library = CacheLibrary_NewClient(
        app->provider, app->frame_runner.px, &app->scene, app->background_runner.queue);
    CoopBridge_SetLibrary(app->coop, app->library);
    /* A worker's library reads a dat2 store. */
    if( cfg->cache_kind == APP_CACHE_DAT1 )
    {
        CoopBridge_KeepHere(app->coop, COOP_KIND_WORLD_REGION);
        CoopBridge_KeepHere(app->coop, COOP_KIND_WORLD_ZONE);
    }
}
