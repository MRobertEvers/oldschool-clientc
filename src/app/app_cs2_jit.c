/*
 * The CS2 load-time jit's place in the client: made at boot, its pack stored
 * behind the frame and at exit (docs/archive/2026-11/CS2_JIT.md 4.1, 4.11).
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "asyncio.h"
#include "engine/cache_provider.h"
#include "engine/cs2_jit_cache.h"
#include "engine/cs2_opcode_dialect.h"
#include "engine/task_cs2_jit_pack.h"
#include "platform/platform_window.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * The CS2 load-time jit and its platform cache (docs/archive/2026-11/CS2_JIT.md 4.1, 4.11).
 * After the cache profile, because the scripts' dialect is the profile's.
 * Knobs, read once here: TORIRS_CS2_JIT=0 (no overlays: today's VM),
 * TORIRS_CS2_JIT_CACHE=0 (overlays built in memory, no pack read or written),
 * TORIRS_CS2_JIT_STATS=1 (timers and the `cs2jit:` line),
 * TORIRS_CS2_JIT_STORE_MS (the write-behind delay).
 */
static int
app_knob_is_zero(char const* value)
{
    return value && strcmp(value, "0") == 0;
}

void
app_cs2jit_init(struct App* app)
{
    struct CS2VM2_Dialect const* dialect = CS2_DialectForCache(CacheProvider_Profile(app->provider));
    int const enabled = !app_knob_is_zero(torirs_env_cs2_jit());
    /* Telemetry's cs2_jit_stats source (alias TORIRS_CS2_JIT_STATS). */
    char const* stats = TORI_TELEM_ON(CS2_JIT_STATS) ? "1" : NULL;
    char const* store_ms = torirs_env_cs2_jit_store_ms();

    app->cs2jit = NULL;
    /* Every dialect's scripts are canonical instructions once loaded
     * (CS2VM2_ScriptResolveDialect), so every cache gets overlays and a pack. */
    if( enabled )
    {
        app->cs2jit = CS2JitCache_New(dialect);
        CS2JitCache_SetTiming(app->cs2jit, stats && stats[0] && !app_knob_is_zero(stats));
        if( store_ms && store_ms[0] )
            CS2JitCache_SetStoreMs(app->cs2jit, (uint64_t)strtoull(store_ms, NULL, 10));
        CS2JitCache_SetActive(app->cs2jit);
        if( app_knob_is_zero(torirs_env_cs2_jit_cache()) )
            CS2JitCache_SetMemoryOnly(app->cs2jit);
        else
        {
            /* Detached: not on the main queue, so it holds no settle gate,
             * and no script waits for it (a script that loads first is
             * built in memory). */
            App_TaskDetach(app, CreateTask_CS2JitPackLoad(app->cs2jit));
        }
    }
    CacheProvider_SetCS2Jit(app->provider, enabled, app->cs2jit);
}

/*
 * How many prepared client scripts the provider's LRU keeps.
 *
 * APP_CS2_SCRIPT_LRU_BOUND, chosen from measurements (the stats build's
 * `cs2-scripts:` line): see its definition. A TORIRS_CS2_SCRIPT_STATS build
 * also takes TORIRS_CS2_SCRIPT_LRU=<n> (0 keeps every one), which is how the
 * bound was measured; no other build reads it.
 */
uint32_t
App_CS2ScriptLruBound(void)
{
#if defined(TORIRS_CS2_SCRIPT_STATS) && TORIRS_CS2_SCRIPT_STATS
    char const* env = getenv("TORIRS_CS2_SCRIPT_LRU");
    if( env && env[0] )
        return (uint32_t)strtoul(env, NULL, 10);
#endif
    return APP_CS2_SCRIPT_LRU_BOUND;
}

struct CS2VM2_Script*
App_CS2JitLookup(
    void* user,
    int script_id)
{
    assert(user);
    return CacheProvider_ClientScriptGet((struct CacheProvider*)user, script_id);
}

void
app_cs2jit_frame(struct App* app)
{
    assert(app);
    if( !app->cs2jit || CS2JitCache_MemoryOnly(app->cs2jit) )
        return;
    (void)CS2JitCache_MaybeStore(
        app->cs2jit, PlatformWindow_Ticks64(), app->background_runner.queue, App_CS2JitLookup, app->provider); /* wall-clock: the CS2 jit cache store's write-behind delay */
}

/*
 * At exit, on the desktop: whatever was built since the last store is
 * written now, rather than lost to the STORE_MS delay, so the next session
 * starts from everything this one ran. Run by hand against a private IO, as
 * app_prefs_flush is (the App's queues may hold tasks that will never
 * finish); the desktop answers a derived write inside Process. Not on the
 * web: its answers come after an await, and App_Shutdown is not where a tab
 * ends (docs/archive/2026-11/CS2_JIT.md 2.7 item 7). A store already in flight is left be.
 */
void
app_cs2jit_flush(struct App* app)
{
#if !defined(TORIRS_PLATFORM_WEB)
    struct ToriRS_Task* task;
    struct ToriRS_IOBatch* io;
    int guard = 0;

    if( !app->cs2jit || CS2JitCache_MemoryOnly(app->cs2jit) || !app->provider )
        return;
    CS2JitCache_SetStoreMs(app->cs2jit, 0);
    if( !CS2JitCache_StoreWanted(app->cs2jit, PlatformWindow_Ticks64()) ) /* wall-clock: the CS2 jit cache store's write-behind delay */
        return;
    CS2JitCache_StoreBegin(app->cs2jit);
    io = ToriRS_IOBatch_New();
    task = CreateTask_CS2JitPackStore(app->cs2jit, App_CS2JitLookup, app->provider);
    io->task = task;
    while( task_step(task, io) != TORIRS_STEP_DONE && guard++ < 8 )
        Platform_IO_Process(app->frame_runner.px, io);
    task_free(task);
    ToriRS_IOBatch_Free(io);
#else
    (void)app;
#endif
}

/* TORIRS_CS2_JIT_STATS=1: the cache's line, and on the desktop the
 * executor's own count of what the derived IO cost. */
void
app_cs2jit_report(struct App* app)
{
    if( !app->cs2jit || !CS2JitCache_Timing(app->cs2jit) )
        return;
    CS2JitCache_Report(app->cs2jit, "shutdown");
#if !defined(TORIRS_PLATFORM_WEB)
    {
        struct PlatformX_IO_DerivedStats io;
        char const* dir = PlatformX_IO_DerivedDir(app->frame_runner.px);

        PlatformX_IO_DerivedStats(app->frame_runner.px, &io);
        TORIRS_REPORT(
            "cs2jit_io: dir=%s reads=%d misses=%d read_bytes=%lld read=%.3fms writes=%d failures=%d "
            "write_bytes=%lld write=%.3fms\n",
            dir ? dir : "(none)",
            io.reads,
            io.read_misses,
            (long long)io.read_bytes,
            (double)io.read_ns / 1e6,
            io.writes,
            io.write_failures,
            (long long)io.write_bytes,
            (double)io.write_ns / 1e6);
    }
#endif
}
