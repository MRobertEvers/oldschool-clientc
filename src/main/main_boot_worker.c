/*
 * THE BACKGROUND THREAD: whether this run has one, decided here and nowhere else.
 *
 * How many threads a client runs is one number for the whole process, so no subsystem
 * asks for a thread or starts one. Startup reads what the platform's thread can do
 * (platform/platform_features.h), whether this machine can spare it, and whether this
 * run wants it; starts it or does not; and tells those it concerns. All of them share
 * it: the sealed tasks were given the thread's holder when the App was made and finds it
 * running or not (task/workers/task_workers.c), and the software renderer is told here
 * whether it takes a signal.
 */
#include "main/main_internal.h"

#include "platform/platform_features.h"
#include "platform/platform_renderer_soft3d.h"
#include "platform/platform_worker_share.h"
#include "platform/platform_worker_thread.h"
#include "toridraw_frame_kernel.h"

static int
main_worker_wanted(struct MainHost* host)
{
    /* The revision gives it no heap ([memory] worker_heap_mb=0). */
    if( host->app.revconfig_profile.memory.worker_heap_mb == 0 )
        return 0;
    /* Every frame of a locked run does the same work, so none of it may wait for a
     * thread (App_FrameLocked). */
    if( App_FrameLocked(&host->app) )
        return 0;
    return !MainRenderer_SavedDeviceOption(RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, 0);
}

/* The other thread's part of a frame: worker 1 of ToriDraw's two. */
struct MainWorkerPart
{
    void (*work)(void* argument, int worker);
    void* argument;
};

static void
main_worker_part(void* argument)
{
    struct MainWorkerPart const* const part = argument;

    part->work(part->argument, 1);
}

/* ToriDraw_FrameWorkers.run: worker 0 is this thread. */
static void
main_worker_draw(
    void* pool,
    void (*work)(void* argument, int worker),
    void* argument)
{
    struct MainWorkerPart part = { work, argument };

    ToriPlatform_WorkerThread_Signal(pool, main_worker_part, &part);
    work(argument, 0);
    ToriPlatform_WorkerThread_Join(pool);
}

static void
main_worker_yield(void* pool)
{
    (void)pool;
    Platform_WorkerShare_Yield();
}

void
MainBoot_Worker(struct MainHost* host)
{
    struct ToriDraw_FrameWorkers together = { 2, main_worker_draw, main_worker_yield, NULL };
    struct ToriPlatform_WorkerThread* thread;

    assert(host);
    thread = host->app.worker_thread;
    assert(thread);
    if( !main_worker_wanted(host) || !ToriPlatform_WorkerThread_Start(thread) )
        return;
    if( ToriPlatform_Features_Here()->worker_abilities & TORIPLATFORM_WORKER_SIGNAL )
    {
        together.pool = thread;
        ToriPlatform_Renderer_Soft3D_SetWorkers(host->app.soft, &together);
    }
}
