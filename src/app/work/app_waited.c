/*
 * WHAT THE MAIN QUEUE WAITS FOR (task_trigger.h, WAITED FOR), in the App: who lowers a
 * count, and what is done for one that waits for a read or for another thread.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "engine/asset_load_task.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"

#include <assert.h>
#include <stdio.h>

static void
waited_counted(
    void* user,
    int const* count)
{
    struct App* const app = user;

    AssetLoadTask_MarkCounted(app->assets, count, app->frame_runner.queue, app->background_runner.queue);
}

/* A read that the frame's budget holds is answered now, and a sealed task is urgent. */
static void
waited_parked(
    void* user,
    struct ToriRS_Task* task)
{
    struct App* const app = user;

    if( task->park.kind == TORIRS_TASK_WAIT_READ )
        (void)Platform_IO_Expedite(app->frame_runner.px, &ToriRS_IO_AskOfTrigger(task->park.trigger)->item);
    else
        CoopBridge_WaitedFor(app->coop, task);
}

void
app_waited_init(struct App* app)
{
    assert(app);
    app->trigger_state.hooks = (struct ToriRS_WaitedHooks){
        .counted = waited_counted, .parked = waited_parked, .user = app };
    ToriRS_TaskQueue_SetWaitedFor(app->packet_runner.queue);
}

void
app_waited_check(struct App const* app)
{
    struct ToriRS_Task const* const task = TaskRunner_WaitedReady(&app->background_runner);
    char line[256];

    if( !task )
        return;
    snprintf(line, sizeof(line), "the main head %s waits for the background task %s, which is ready and was not run",
        app->packet_runner.queue->head->name, task->name);
    TaskRunner_ContractBreach(line);
    assert(!"the main queue waits for background work that can go on");
}
