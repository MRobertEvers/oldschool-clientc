/*
 * WHAT RUNS AFTER THE PICTURE, in its order: App_RunSliced. The little of it that has its turn before
 * the picture, while there is room, is app_slice_early.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "app/app_world_stream.h"
#include "coop/bridge/coop_bridge.h"

#include <assert.h>

/* The landings, the queue, and the landings again: what the queue finished may
 * be what one waited for. */
static void
app_slice_queues(
    struct App* app,
    int before_picture)
{
    App_ContinuationsLand(app);
    app_slice_background(app, before_picture);
    App_ContinuationsLand(app);
}

void
app_slice_all(struct App* app)
{
    bool any;

    assert(app);
    assert(!App_SlicesWork(app));
    do
    {
        any = app_slice_world(app);
        app_slice_queues(app, 1);
    } while( any || TaskRunner_HasReady(&app->background_runner) );
}

void
app_slice_early(struct App* app)
{
    assert(app);
    app_rebuild_rig_walk(app);
    app_world_stream_frame(app);
    /* A frame-locked run leaves nothing: which frame a zone comes in, and which
     * pool slot a later allocation reuses, must not be the wall clock's choice. */
    if( !App_SlicesWork(app) )
        app_slice_all(app);
    else
        app_slice_queues(app, 1);
}

void
App_RunSliced(struct App* app)
{
    assert(app);
    if( !App_SlicesWork(app) )
        return;
    /* Reads the executor holds: the ledger's again, now the picture is out. */
    if( Platform_IO_BudgetHeld(app->frame_runner.px) > 0 )
    {
        int steps = 0;
        int moved = 0;
        (void)app_pump_parallel(app, RS_ClientPhase_Booting(&app->phase), &steps, &moved);
    }
    /* What has been made elsewhere since the frame began. */
    if( App_WorldStreaming(app) || app->world_job.pending || App_WorkerBusy(app) )
        CoopBridge_Pump(app->coop, App_WorkerThreadAllowed(app));
    /* The world first, what is made of it on this thread, and the world again:
     * that may be what it waits for. */
    (void)app_slice_world(app);
    app_slice_queues(app, 0);
    (void)app_slice_world(app);
}

bool
App_SlicedWaits(struct App const* app)
{
    assert(app);
    return !ToriRS_TaskQueue_Empty(app->background_runner.queue) || RS_Pending_Working(app->pending) ||
           Platform_IO_BudgetHeld(app->frame_runner.px) > 0 || App_WorldStreaming(app);
}
