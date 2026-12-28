/*
 * The worker module's entry (torirs_worker_module.js / .wasm): the
 * platform's worker loop (platform/platform_worker_host.h) in the platform's
 * Web Worker, driven by torirs_worker.js -- the task subsystem
 * (taskworker.h's worker program), the IO subsystem (platform_worker_decode.h)
 * and the coop runtime's (coop/coop_carrier_platform.h) registered on it. This module links the
 * worker program, the pairs, the cache format, the world builder and the loading path, and nothing
 * of the App, the network or a renderer: a worker half that named one would not link here.
 *
 * The loop is this module's one root: one module instance is one worker thread.
 * Its library (library/cache_library.h) is the game thread's loading path --
 * Assets, loaders, load tasks, the dat2 provider -- linked from the page's
 * objects (makefile WEB_WORKER_ARCHIVE).
 */
#include "mem/torimem_rscache.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_worker_host.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"
#include "toridraw.h"

#include <assert.h>
#include <emscripten.h>
#include <stdint.h>

static struct ToriPlatform_WorkerHost* s_host;

EMSCRIPTEN_KEEPALIVE void
tw_start(uint32_t cap_bytes)
{
    assert(!s_host);
    /* The program's allocations are counted against the worker cap: its
     * peak is what the page reads (tw_cap_peak). The module's memory is
     * linked at most PLATFORM_WORKER_HEAP_MAX (128 MB): there the heap ends
     * and an allocation dies, the Web Worker errors, and the page loses it.
     * `cap_bytes` (TORIRS_WORKER_CAP_MB, a forced smaller limit) stops it
     * there instead; 0: the module's own limit. */
    ToriMem_CapSetLimit(ToriMem_WorkerCap(), cap_bytes);
    ToriMem_CapEnterThread(ToriMem_WorkerCap());
    /* rscache allocates through ToriMem here as in the client (main.c): a
     * failed allocation dies instead of handing a decoder a NULL, which wasm
     * would write through silently (address 0 is memory there). The module
     * aborts, the Web Worker reports an error, the page marks it DEAD and its
     * clients restart inline: out of memory is "worker lost". */
    ToriMem_InstallRSCache();
    /* The scene the world rebuild builds is toridraw's, its decompression
     * bzip's: counted by the cap too (the client installs every library;
     * these are the ones this module links). */
    ToriMem_InstallToriDraw();
    ToriMem_InstallBZip();
    /* The library's provider and Assets table keep their tables in hmaps: the
     * cap counts them as it counts the client's (main.c installs it too). */
    ToriMem_InstallHMap();
    /* toridraw's tables (math, hsl16 -> rgb, atan), as the client's App_Init
     * makes them: this module is a separate instance with its own memory,
     * and nothing else here fills them. Without it every table read on this
     * thread was 0: the world builder's minimap colours
     * (world_terrain.u.c, ToriDraw_Hsl16ToRgb) came back black for every
     * underlay and every overlay without a fixed rgb -- the threaded swap's
     * black minimap on every web renderer (logs/taskq/painter_nocopy/
     * WEB_MINIMAP_BLACK.md). A native worker is a thread of the client's
     * process and reads the tables the client made. */
    ToriDraw_Init();
    TaskWorker_PrepareStatics();
    s_host = ToriPlatform_WorkerHost_New();
}

/* A wire block that arrived (TaskWorker_Threaded_WireNew'd by the script). Taken. */
EMSCRIPTEN_KEEPALIVE void
tw_message(struct TaskWorker_Wire* wire)
{
    assert(s_host);
    ToriPlatform_WorkerHost_Message(s_host, wire);
}

/* One turn: 1 when a half can still run. */
EMSCRIPTEN_KEEPALIVE int
tw_turn(void)
{
    assert(s_host);
    return ToriPlatform_WorkerHost_Turn(s_host);
}

/* A reply to post, or 0; the script copies it out and frees it. */
EMSCRIPTEN_KEEPALIVE struct TaskWorker_Wire*
tw_take_reply(void)
{
    assert(s_host);
    return ToriPlatform_WorkerHost_TakeReply(s_host);
}

/* A wire block's bytes in all, header included. */
EMSCRIPTEN_KEEPALIVE int
tw_wire_total(struct TaskWorker_Wire const* wire)
{
    assert(wire);
    return (int)sizeof(*wire) + wire->size;
}

/* The page's cache generation changed (torirs_worker.js 'store'). */
EMSCRIPTEN_KEEPALIVE void
tw_store_replaced(void)
{
    assert(s_host);
    TaskWorker_ProgramStoreReplaced(ToriPlatform_WorkerHost_State(s_host, TORIPLATFORM_WORKER_CHANNEL_TASKS));
}

/* The most the program has held, and what it holds now (ToriMem_WorkerCap). */
EMSCRIPTEN_KEEPALIVE uint32_t
tw_cap_peak(void)
{
    return (uint32_t)ToriMem_CapPeak(ToriMem_WorkerCap());
}

EMSCRIPTEN_KEEPALIVE uint32_t
tw_cap_live(void)
{
    return (uint32_t)ToriMem_CapLive(ToriMem_WorkerCap());
}

EMSCRIPTEN_KEEPALIVE int
tw_hosted(void)
{
    assert(s_host);
    return TaskWorker_ProgramHosted(ToriPlatform_WorkerHost_State(s_host, TORIPLATFORM_WORKER_CHANNEL_TASKS));
}

int
main(void)
{
    return 0;
}
