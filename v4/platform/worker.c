#include "platform/worker.h"

#include "bootmanifest/bootmanifest.h"
#include "game/rs_cs2_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/config.h"
#include "platform/platform_features.h"
#include "platform/platform_worker_share.h"
#include "platform/platform_worker_thread.h"
#include "platform/renderer.h"
#include "platform/vertices.h"
#include "revconfig/revconfig_profile.h"
#include "telemetry/telemetry.h"
#include "toridraw_frame_kernel.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/* RevConfig's word: the most it may hold. 0: none for this revision. */
static int
heap_mb(struct BootManifest const* manifest)
{
    struct RevConfigProfile* const profile = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*profile));
    int mb;

    assert(profile);
    RevConfigProfile_Init(profile);
    RevConfigProfile_LoadSources(
        profile, manifest->revconfig_ui, manifest->revconfig_cache, manifest->revconfig_inline);
    RevConfigProfile_RequireMemory(profile, manifest->revconfig_ui, manifest->revconfig_cache);
    mb = profile->memory.worker_heap_mb;
    ToriMem_Free(ToriMem_Process(), profile);
    if( mb < 0 || (size_t)mb << 20 > PLATFORM_WORKER_HEAP_MAX )
    {
        TORIRS_ERR("torirs4: [memory] worker_heap_mb=%d: 0 to 128\n", mb);
        abort();
    }
    return mb;
}

/* A group of ToriMem is made by its first user: so by this thread, for there are two in a
 * moment. */
static void
make_groups(void)
{
    (void)ToriMem_Assets();
    (void)ToriMem_Scene();
    (void)ToriMem_Worlds();
    (void)ToriMem_Audio();
}

/* NULL: it may have one. */
static char const*
why_not(struct PlatformConfig const* config)
{
    if( config->game.frame_locked )
        return "every frame of this run is to be the same";
    if( !config->worker )
        return "--worker 0";
    if( ToriPlatform_Features_Here()->worker_abilities == 0 )
        return "this platform has none";
    if( PlatformConfig_SavedOption(RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF) != 0 )
        return "the player has switched it off";
    return heap_mb(config->manifest) == 0 ? "this revision gives it no memory" : NULL;
}

struct ToriPlatform_WorkerThread*
Worker_Start(
    struct PlatformConfig const* config,
    struct WorkerFeatures* out)
{
    unsigned const abilities = ToriPlatform_Features_Here()->worker_abilities;
    struct ToriPlatform_WorkerThread* worker;
    char const* why;

    assert(config);
    assert(out);
    *out = (struct WorkerFeatures){ 0 };
    Vertices_SetMakers();
    why = why_not(config);
    if( why )
    {
        TORI_TELEM_LINE(PACER, "background thread: none, for %s\n", why);
        return NULL;
    }
    make_groups();
    worker = ToriPlatform_WorkerThread_New();
    ToriPlatform_WorkerThread_SetHeapLimit(worker, (size_t)heap_mb(config->manifest) << 20);
    if( !ToriPlatform_WorkerThread_Start(worker) )
    {
        ToriPlatform_WorkerThread_Free(worker);
        TORI_TELEM_LINE(PACER, "background thread: none, for this machine has none to spare\n");
        return NULL;
    }
    out->mailbox = abilities & TORIPLATFORM_WORKER_MAILBOX;
    out->signal = abilities & TORIPLATFORM_WORKER_SIGNAL;
    out->heap_mb = (int)(ToriPlatform_WorkerThread_Budget(worker)->heap_bytes >> 20);
    TORI_TELEM_LINE(PACER, "background thread: yes, with at most %d MB\n", out->heap_mb);
    return worker;
}

void
Worker_Stop(struct ToriPlatform_WorkerThread* worker)
{
    if( worker )
        TORI_TELEM_LINE(
            PACER,
            "background thread: held %.1f MB at the most\n",
            (double)ToriMem_CapPeak(ToriMem_WorkerCap()) / (1024.0 * 1024.0));
    ToriPlatform_WorkerThread_Free(worker);
}

bool
Worker_TakeDied(
    struct ToriPlatform_WorkerThread* worker,
    struct WorkerFeatures* out)
{
    if( !out->mailbox || ToriPlatform_WorkerThread_State(worker) != PLATFORM_WORKER_DEAD )
        return false;
    *out = (struct WorkerFeatures){ 0 };
    return true;
}

/* ---- the one thing that is shared ---- */

/* Worker 1 of ToriDraw's two. */
struct OtherPart
{
    void (*work)(
        void* argument,
        int worker);
    void* argument;
};

static void
do_other_part(void* argument)
{
    struct OtherPart const* const part = argument;

    part->work(part->argument, 1);
}

static void
draw_together(
    void* worker,
    void (*work)(
        void* argument,
        int worker),
    void* argument)
{
    struct OtherPart part = { work, argument };

    ToriPlatform_WorkerThread_Signal(worker, do_other_part, &part);
    work(argument, 0);
    ToriPlatform_WorkerThread_Join(worker);
}

static void
yield(void* worker)
{
    Platform_WorkerShare_Yield();
}

void
Worker_AttachRenderer(
    struct ToriPlatform_WorkerThread* worker,
    struct Renderer const* renderer,
    void* renderer_self)
{
    struct ToriDraw_FrameWorkers const together = { 2, draw_together, yield, worker };

    if( renderer->draw_together )
        renderer->draw_together(renderer_self, &together);
}
