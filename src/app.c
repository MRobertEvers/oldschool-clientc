/*
 * How an App is assembled: construction, teardown, and the globals the frame
 * loop shares with main.c.
 *
 * The composition root of the App layer. The layer is this file plus every
 * unit under src/app/; app/app_internal.h is its map. Nothing outside the
 * layer may include that header or name `struct App`.
 */

#include "rscache_packrevconfig.h"
#include "telemetry/telemetry.h"
#include "engine/uitree_builder/task_group_mount.h"
#include "game/task_gameproto_exec.h"
#include "engine/proctex/proctex_generator.h"
#include "net/login/login_osrs_block.h"
#include "net/proto/proto_adapt.h"
#include "app/app_internal.h"
#include "mem/torirs_mem.h"

#include "plugin/porcelain/torirs_porcelain.h"
#include "platform/launch_sessions.h"
#include "torirsmaped/torirs_maped_build.h"
#include "editor/editor_alloc.h"
#include "editor/editor_sessionrecs.h"
#include "editor/editor_server_child.h"
#include "editor/editor_view.h"
#include "editor/editor_ui.h"
#include "editor/editor_recent.h"
#include "editor/live/live_client.h"
#include "editor/live/live_panel.h"
#include "torirsmaped/torirs_maped_live.h"
#include "editor/panels/edpanels.h"
#include "engine/cs2_opcode_dialect.h"
#include "platform/platform_window.h"
#include "platform/platform_worker_thread.h"
#include "coop/bridge/coop_bridge.h"
#include "library/cache_library.h"
#include "taskworker/taskworker.h"

#if defined(TORIRS_PLATFORM_WEB)
#include "ui/torirs_chrome_exec_web.h"
#include "platform/platform_window.h"

#include <emscripten.h>

/*
 * Ask the page to open the command-panel tab (`[editor:boot] panel=tab`).
 *
 * EM_JS rather than EM_ASM, matching main.c: EM_ASM is rejected in `-std=c*`
 * modes and this file is C11. The page owns the channel -- this only asks, and
 * a page that defines no hook (or a browser that blocks the popup) leaves the
 * editor running without its chrome rather than failing the boot.
 */
// clang-format off
EM_JS(
    void,
    web_editor_open_panel_tab,
    (void),
    {
        if( typeof window.torirsOpenPanelTab === 'function' )
            window.torirsOpenPanelTab();
        else
            console.warn('[torirs] panel=tab, but the page defines no torirsOpenPanelTab()');
    });

/*
 * File > Open revconfig on the web: a page cannot start itself again on
 * another revconfig, so the page swaps -- the session service opens (or
 * joins) that revconfig's session and the tab loads its editor
 * (index.html torirsOpenRevconfig, tools/websession). 0 when the page has no
 * service to ask.
 */
EM_JS(
    int,
    web_editor_open_revconfig,
    (const char* world),
    {
        if( typeof window.torirsOpenRevconfig !== 'function' )
            return 0;
        window.torirsOpenRevconfig(UTF8ToString(world));
        return 1;
    });

// clang-format on
#endif

/* Private to this unit, declared up front so definition order is free. */
static void
app_prefs_flush(struct App* app);

/* A/B probe for the world painter: 0 = default (bucket, or world3d under
 * TORIRS_PAINTER_W3D=1), 1 = force world3d, 2 = force bucket. Set by the
 * TORIRS_PAINTER_ALT same-frame BMP pair in main.c. */
int g_torirs_painter_force = 0;
/* Ordinal of the frame being drawn, bumped once per main-loop iteration in
 * main.c. Anything whose phase must be a function of the frame rather than
 * of the clock reads it -- TORIRS_WEDGE_CAM_PATH does. Distinct from main's
 * frame_count, which only advances when TORIRS_MAX_FRAMES bounded the run;
 * a camera path has to keep moving in an unbounded session too. */
long g_torirs_frame_no = 0;
int
App_FrameLocked(struct App const* app)
{
    assert(app);
    return GameClock_FrameLocked(app->game_clock);
}

void
App_FrameLockEngage(struct App* app)
{
    assert(app);
    GameClock_Lock(app->game_clock, GAME_CLOCK_LOCK_PARTY, 1);
}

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

static void
app_cs2jit_init(struct App* app)
{
    struct CS2VM2_Dialect const* dialect = CS2_DialectForCache(CacheProvider_Profile(app->provider));
    int const enabled = !app_knob_is_zero(torirs_env_cs2_jit());
    /* Telemetry's cs2_jit_stats source (alias TORIRS_CS2_JIT_STATS). */
    char const* stats = TORI_TELEM_ON(CS2_JIT_STATS) ? "1" : NULL;
    char const* store_ms = torirs_env_cs2_jit_store_ms();

    app->cs2jit = NULL;
    app->cs2jit_store = 0;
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
            app->cs2jit_store = 1;
            /* Detached: not on the main queue, so it holds no settle gate,
             * and no script waits for it (a script that loads first is
             * built in memory). */
            App_TaskDetach(app, CreateTask_CS2JitPackLoad(app->cs2jit));
        }
    }
    CacheProvider_SetCS2Jit(app->provider, enabled, app->cs2jit);
}

/* RS_CS1Host.mount_group: the component's group, mounted now. */
static bool
app_cs1_mount_group(
    void* user,
    int component_id)
{
    struct App* app = user;
    int const group = (component_id >> 16) & 0xffff;

    assert(app);
    if( group <= 0 )
        return false;
    return GroupMount_Inline(&app->host, group, component_id);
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
    if( !app->cs2jit || !app->cs2jit_store )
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
static void
app_cs2jit_flush(struct App* app)
{
#if !defined(TORIRS_PLATFORM_WEB)
    struct ToriRS_Task* task;
    struct ToriRS_IOBatch* io;
    int guard = 0;

    if( !app->cs2jit || !app->cs2jit_store || !app->provider )
        return;
    CS2JitCache_SetStoreMs(app->cs2jit, 0);
    if( !CS2JitCache_StoreWanted(app->cs2jit, PlatformWindow_Ticks64()) ) /* wall-clock: the CS2 jit cache store's write-behind delay */
        return;
    CS2JitCache_StoreBegin(app->cs2jit);
    io = ToriRS_IOBatch_New();
    task = CreateTask_CS2JitPackStore(app->cs2jit, App_CS2JitLookup, app->provider);
    io->task = task;
    while( task_run(task, io) == PT_YIELDED && guard++ < 8 )
        Platform_IO_Process(app->frame_runner.px, io);
    task_free(task);
    ToriRS_IOBatch_Free(io);
#else
    (void)app;
#endif
}

/* TORIRS_CS2_JIT_STATS=1: the cache's line, and on the desktop the
 * executor's own count of what the derived IO cost. */
static void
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

/*
 * The worker service (taskworker/taskworker.h): the background queue is the
 * DEFERRED one -- a task on it is detached, and only a detached task may send
 * work to a worker thread -- and every runner's batch names the service, so a
 * task on any queue can open a conversation and the open decides where it
 * runs. Its store is the cache this client persisted: the dat2 directory
 * natively; the browser's database on the web (the page names it).
 */
static void
app_workers_init(
    struct App* app,
    struct AppConfig const* cfg)
{
    struct TaskWorker_StoreConfig store;
    struct RSCache_Dat2Disk* disk = CacheMounts_Dat2Disk(&app->cache_mounts);

    memset(&store, 0, sizeof(store));
    if( cfg->cache_kind == APP_CACHE_DAT1 )
        store.epoch = RSCACHE_EPOCH_DAT1;
    else
        store.epoch = RSCACHE_EPOCH_DAT2;
    if( disk && disk->directory )
        snprintf(store.dir, sizeof(store.dir), "%s", disk->directory);
    app->workers = TaskWorker_ServiceNew(&store);
    /* The platform's worker thread: the task runner is one channel on it
     * (the service), the IO executor's commands another. */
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
    TaskWorker_ServiceUseThread(app->workers, app->worker_thread);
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
    app->frame_runner.io->workers = app->workers;
    app->packet_runner.io->workers = app->workers;
    app->background_runner.io->workers = app->workers;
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

/*
 * Construction and teardown.
 *
 * Included into app.c rather than compiled on its own. App_Init names nearly
 * every field App has, in the order they have to come up in, and that order IS
 * the contract -- which is why it is one function and not a dozen. It shrinks
 * as each field family gains a struct with its own Init/Free, not by being
 * cut into pieces that hide the order.
 */


/* RevConfig [memory] chrome_widgets / chrome_prims against the build's own
 * cap: a revision may ask for less than TORIRS_CHROME_MAX_*, never more (the
 * mirror and executor tables beside the chrome are sized by the cap). 0 is the
 * build's default. */
static int
app_chrome_capacity(int stated, int build_max)
{
    if( stated > build_max )
    {
        TORIRS_ERR("revconfig: [memory] chrome capacity %d is over this build's %d; using %d\n",
            stated, build_max, build_max);
        return build_max;
    }
    return stated;
}

#if !defined(TORIRS_PLATFORM_WEB)
/* LostCity 225's map files, from the network into the jag-era cache source
 * (ToriRS_Network_SetMapDataSink). */
static void
app_map_data_sink(
    void* user,
    struct RevPacket const* packet)
{
    struct App* app = user;
    struct PktMapData const* d = &packet->_map_data;

    assert(app);
    assert(packet);
    if( packet->packet_type == PKT_NAME_DATA_LAND || packet->packet_type == PKT_NAME_DATA_LOC )
        PlatformXIO_Dat1JagMapChunk(
            app->frame_runner.px, d->kind, d->map_x, d->map_z, d->offset, d->total, d->data,
            d->data_length);
    else
        PlatformXIO_Dat1JagMapDone(app->frame_runner.px, d->kind, d->map_x, d->map_z);
}
#endif

/*
 * [memory] lowmem and the revision's [lowmem] row, as the subsystems read
 * them (struct ToriRS_LowMem): every rule the row states, or nothing at all
 * when the mode is off. RevConfigProfile_RequireLowmem has already refused a
 * row with a key missing.
 */
static void
app_lowmem_resolve(
    struct RevConfigProfile const* profile,
    struct ToriRS_LowMem* out)
{
    struct RevConfigLowmemItem const* row;

    assert(profile);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->texture_size_max = 128;
    if( !profile->memory.lowmem )
        return;
    row = &profile->lowmem;
    _Static_assert(
        REVCONFIG_LOWMEM_GROUND_TABLE_MAX == TORIRS_LOWMEM_GROUND_TABLE_MAX,
        "the ground colour table travels whole");
    _Static_assert(
        REVCONFIG_LOWMEM_FULL_BUILD_SQUARES_MAX == TORIRS_LOWMEM_FULL_BUILD_SQUARES_MAX,
        "the full-build squares travel whole");
    out->on = 1;
    out->texture_size_max = (int16_t)row->texture_size;
    out->texture_anim_off = !row->texture_anim;
    out->ground_untextured = (uint8_t)row->ground_untextured;
    out->ground_colour_from_table = row->ground_colour == REVCONFIG_LOWMEM_GROUND_COLOUR_TABLE;
    out->ground_light_divisor = (uint16_t)row->ground_light_divisor;
    out->ground_colour_table_count = (uint8_t)row->ground_colour_table_count;
    memcpy(out->ground_colour_table, row->ground_colour_table, sizeof(out->ground_colour_table));
    out->ground_decor_filter = (row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_ALL) == 0;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_ACTIVE )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_ACTIVE;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_FORCEDECOR )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_FORCEDECOR;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_BLOCKWALK )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_BLOCKWALK;
    if( row->ground_decor_keep & REVCONFIG_LOWMEM_DECOR_HIDDEN_OVERLAY )
        out->ground_decor_keep |= TORIRS_LOWMEM_DECOR_KEEP_HIDDEN_OVERLAY;
    if( row->floor_high_detail == REVCONFIG_LOWMEM_FLOOR_SKIP )
        out->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP;
    else if( row->floor_high_detail == REVCONFIG_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE )
        out->floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE;
    out->loc_high_detail_skip = (uint8_t)row->loc_high_detail_skip;
    out->loc_low_detail_models = (uint8_t)row->loc_low_detail_models;
    out->build_current_level = (uint8_t)row->build_current_level;
    out->full_build_square_count = (uint8_t)row->full_build_square_count;
    memcpy(out->full_build_squares, row->full_build_squares, sizeof(out->full_build_squares));
    out->loc_change_other_level_ignored = (uint8_t)row->loc_change_other_level_ignored;
    out->unload_models = (uint8_t)row->unload_models;
    out->unload_models_keep_use = (uint8_t)row->unload_models_keep_use;
    out->crowd_players = (uint16_t)row->crowd_players;
    out->crowd_idle_static = !row->crowd_idle_anim;
    out->no_sound = !row->sound;
    out->no_music = !row->music;
    out->mono = !row->stereo;
    out->login_flag = (uint8_t)row->login_flag;
}

/* ---- the editor server as a child process (editor/editor_server_child.h) ---
 *
 * An editor boot whose server starts as a child returns from App_Init without
 * an editor: the window draws the world while the child opens its tree, and
 * app_editor_child_poll, once a frame, finishes the boot when the child
 * answers HELLO. Nothing here waits. */

enum app_editor_child_state
{
    APP_EDITOR_CHILD_NONE = 0,
    APP_EDITOR_CHILD_STARTING,
    APP_EDITOR_CHILD_CONNECTING,
    APP_EDITOR_CHILD_SERVING,
};

static struct
{
    enum app_editor_child_state state;
    struct EditorServerChild child;
    struct EditorHost host;
    char label[600];
    int64_t started_ms;
    /** 1: the server is a daemon this window dialled (server=tcp, the web
     *  page's session service), not a child it started: `label` is said at
     *  the dial, and nothing of the child's is restored. */
    int daemon;
} g_app_editor_child;

/** A synchronous editor-server request that held the window (editor_host.h
 *  Editor_HostMapEdSetBlockReport): said in the Output console. */
static void
app_editor_block_report(
    void* ctx,
    const char* line)
{
    struct App* app = ctx;
    if( app->map_editor && app->map_editor->editor_panel.ui )
        Editor_UiLog(app->map_editor->editor_panel.ui, "%s", line);
}

/** An editor server in another process (a TCP daemon, the child, the web
 *  page's proxy) says which world it serves (FACT_WORLD); the window takes
 *  its word and reads no content tree of its own -- on the web it has none,
 *  and a daemon on another machine has its own. 0, with the editor to stay
 *  off, when this client's pack revconfig builds a different world than the
 *  server serves, or the server serves a world not made. */
static int
app_editor_world_from_server(
    struct EditorHost* host,
    const char* editor_label)
{
    struct EditorHost_World said;
    const char* mine = Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "";

    assert(host);
    if( !Editor_HostMapEdWorld(host, &said) )
    {
        /* An older torirsmaped says nothing of its world: assume none rather
         * than guess from a tree this window may not have. */
        TORIRS_ERR("app: the editor server at %s does not say which world it serves (an older torirsmaped); this "
                   "window assumes the tree's own files\n",
            editor_label);
        Editor_AllocAdoptWorld(EDITOR_ALLOC_WORLD_TREE, "");
        return 1;
    }
    if( said.kind == EDITOR_ALLOC_WORLD_UNMADE )
    {
        TORIRS_ERR("app: the editor server at %s refuses its world: %s -- the map editor is disabled this session\n",
            editor_label, said.line);
        return 0;
    }
    if( mine[0] && strcmp(mine, said.label) != 0 )
    {
        TORIRS_ERR("app: this editor's client revconfig builds world %s, but the editor server at %s serves %s -- "
                   "refusing to attach (start the server with --pack-revconfig pack_revconfig_%s.ini, or open the "
                   "editor on %s's manifest); the map editor is disabled this session\n",
            mine, editor_label, said.label[0] ? said.label : "no world (the tree's own files)", mine,
            said.label[0] ? said.label : "the tree");
        return 0;
    }
    if( !mine[0] && said.label[0] )
    {
        char pack[128];
        snprintf(pack, sizeof(pack), "pack_revconfig_%s.ini", said.label);
        Editor_AllocSetPackRevconfig(pack);
    }
    Editor_AllocAdoptWorld((enum Editor_AllocWorldKind)said.kind, said.world);
    if( said.tree_rev[0] )
        Editor_AllocAdoptTreeRev(said.tree_rev);
    Editor_AllocAdoptWorlds(said.worlds);
    /* Said always (not developer narration): which world a window edits is
     * what its user needs to know first. */
    TORIRS_REPORT("app: map editor: the server says %s (tree %s at %s)\n", said.line,
        said.tree_rev[0] ? said.tree_rev : "?", said.content_root);
    return 1;
}

/** The rest of an editor boot, once its host answers: the session, its panel
 *  and the view. */
static void
app_editor_boot_finish(
    struct App* app,
    struct EditorHost* editor_host,
    const char* editor_label)
{
    Editor_HostMapEdSetBlockReport(app_editor_block_report, app);
    app_map_editor_app_open(app);
    Editor_OpenHost(
        app->map_editor->session, editor_host, editor_label, CacheProvider_Profile(app->provider));
    /* A loc / npc / obj the revconfig made is not in this cache: the loaders
     * ask the session for it (editor/editor_sessionrecs.h), from the first
     * world load on. */
    Editor_SessionRecords_Attach(app->map_editor->session, app->provider);
    /* The Client id is printed because it is the handle another PROCESS
     * needs to join this session: `torirsmapedctl --client <id>`. */
    TORIRS_LOG(
        "app: map editor over %s (%s, client %u)\n",
        editor_label,
        app->map_editor->session->writable ? "writable" : "read-only, another server holds it",
        Editor_HostMapEdClientId(&app->map_editor->session->host));
    /* Open on boot: this manifest asked for an editor, so the panel is the
     * point of the session rather than a debug aid to go find. */
    Editor_PanelInit(&app->map_editor->editor_panel, &app->dev_overlay->ui, app);
    /* The selection relay, both halves: the panel publishes its latch
     * through the session, and the Client's state facts land back on the
     * panel — which is how a controller connection follows this viewer's
     * clicks, and how this panel will follow a detached viewer's. */
    app->map_editor->editor_panel.editor = app->map_editor->session;
    Editor_SetStateCallback(app->map_editor->session, app_editor_on_state, app);
    Editor_PanelSetVisible(
        &app->map_editor->editor_panel,
        &app->dev_overlay->ui,
        app->cfg.map_editor.panel == BOOTMANIFEST_EDITOR_PANEL_INPROCESS);
    /* A viewer boot builds its view here (app/app_editor_view.c). */
    EditorView_AppBoot(app);

    /*
     * panel=tab: the panel lives in a second browser tab instead of in
     * this window, so the in-process rows stay hidden and the page is
     * asked to open it. The world view keeps the whole canvas.
     *
     * Only the *open* happens here. Whether that tab ever attaches is the
     * channel's business (torirs_channel.js), and the renderer never waits
     * on it -- a blocked popup or a closed tab leaves an editor that still
     * edits, just without its chrome, which is why nothing below this is
     * conditional on the tab appearing.
     */
    if( app->cfg.map_editor.panel == BOOTMANIFEST_EDITOR_PANEL_TAB )
    {
#if defined(TORIRS_PLATFORM_WEB)
        web_editor_open_panel_tab();
#else
        /* Unreachable: bootmanifest refuses panel=tab on a native build.
         * Kept as a loud stop rather than a silent skip, so a future
         * platform that reaches here has to decide what it means. */
        assert(0 && "panel=tab reached a build with no tabs to open");
#endif
    }
}

/** A session that opened after the first world load (its server started as
 *  a child) seeds its squares from a load it sees: load the map again, as the
 *  reload hotkey does. */
static void
app_editor_child_reload_world(struct App* app)
{
    if( app->map_editor && App_WorldNodeIndex(app) >= 0 && !EditorView_AppHoldsNoWorld(app) )
        app_world_load_begin(app, NULL, 0);
}

/** The child did not come up: the editor stays off and says why. Never an
 *  embedded server in its place -- that is not a session (no game server, no
 *  debugger, no session folder), and a revconfig another editor holds must
 *  not be opened a second time this way. */
static void
app_editor_child_fall_back(struct App* app)
{
    char refusal[1400];

    (void)app;
    if( EditorServerChild_Refusal(&g_app_editor_child.child, refusal, sizeof(refusal)) )
        TORIRS_ERR("app: the editor did not open: %s\n", refusal);
    else
        TORIRS_ERR("app: the editor server did not start (its log is in build/maped_server/); the map editor is "
                   "disabled this session (TORIRS_MAPED_SERVER=embed runs one inside the editor, without a "
                   "session)\n");
    EditorServerChild_Stop(&g_app_editor_child.child);
    g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
}

/* ---- File > Open revconfig: the swap ---------------------------------------
 *
 * The editor starts again as a new process on the other revconfig (its
 * client revconfig names its cache, profile and interface, read at boot),
 * and the new window opens what this one had open: the camera and the open
 * squares and documents, where the new revconfig has them
 * (app_editor_restore_*, through TORIRS_EDITOR_SWAP_RESTORE). The layout,
 * hotkeys and preferences come back from the settings files.
 *
 * Not in place, even between revconfigs of one revision (torirs and
 * torirs_extras), which boot the same cache: the editor's panels live in the
 * window's dev-overlay chrome, which can add panels and widgets but not
 * remove them, so a second set registered in one process overruns it
 * (Editor_SquarePicker_Register, found by trying). */

#define APP_EDITOR_RESTORE_DOCS 64
/** Play clients a swap carries (a session runs one today). */
#define APP_EDITOR_RESTORE_PLAYS 4
/** How long a carried camera waits for its square to be in the scene. */
#define APP_EDITOR_RESTORE_CAMERA_MS 60000

static struct
{
    /** 1 from the swap until the new session has been given everything. */
    int pending;
    /** The revconfig the window had open ("" unknown). */
    char from[64];
    int have_camera;
    struct EditorViewCamera camera;
    int square_count;
    struct EditorUiSquareRef squares[EDITOR_UI_OPEN_SET_MAX];
    int doc_count;
    struct
    {
        int kind;
        char key[EDITOR_DOC_KEY_MAX];
    } docs[APP_EDITOR_RESTORE_DOCS];
    /** The play clients the session before ran, by account: started again
     *  on the same accounts once this session's game server is up. */
    int play_count;
    char plays[APP_EDITOR_RESTORE_PLAYS][32];
    /* Applying: the squares and documents asked once, the camera until it
     * lands or the wait is over. */
    int asked;
    int64_t camera_until_ms;
    /** 1 until the play clients are asked for (they wait for the game
     *  server, which may wait for the session's first pair build). */
    int plays_pending;
} g_app_editor_restore;

/** What the window has open now, for the session after the swap. */
static void
app_editor_restore_capture(struct App* app)
{
    struct Editor_Doc const* doc;
    int level = 0;

    assert(app);
    memset(&g_app_editor_restore, 0, sizeof(g_app_editor_restore));
    if( !app->map_editor )
        return;
    if( app->map_editor->editor_panel.ui && app->map_editor->editor_panel.ui->tools.edit_level >= 0 )
        level = app->map_editor->editor_panel.ui->tools.edit_level;
    g_app_editor_restore.have_camera = EditorView_AppWorldCamera(app, level, &g_app_editor_restore.camera);
    snprintf(g_app_editor_restore.from, sizeof(g_app_editor_restore.from), "%s", g_app_editor_child.child.world);
    doc = &app->map_editor->session->doc;
    for( int i = 0; i < doc->square_count && g_app_editor_restore.square_count < EDITOR_UI_OPEN_SET_MAX; i++ )
    {
        struct EditorUiSquareRef* ref = &g_app_editor_restore.squares[g_app_editor_restore.square_count];
        if( !doc->squares[i].loaded )
            continue;
        /* By its coordinates: a world's own folder ("maps/torirs") is not the
         * other revconfig's, which finds its own square there. */
        ref->map_x = doc->squares[i].map_x;
        ref->map_z = doc->squares[i].map_z;
        ref->storage[0] = '\0';
        g_app_editor_restore.square_count++;
    }
    for( int i = 0; i < doc->text_count && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS; i++ )
    {
        struct Editor_TextDoc const* text = doc->texts[i];
        /* The areas, palettes and scenes open with every session. */
        if( !text->loaded || text->kind == EDITOR_DOC_AREAS || text->kind == EDITOR_DOC_PALETTES
            || text->kind == EDITOR_DOC_SCENES )
            continue;
        g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = (int)text->kind;
        snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s", text->key);
        g_app_editor_restore.doc_count++;
    }
    for( int i = 0; i < doc->spawn_count && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS; i++ )
    {
        if( !doc->spawns[i]->loaded )
            continue;
        g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = (int)EDITOR_DOC_SPAWN;
        snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s",
            doc->spawns[i]->key);
        g_app_editor_restore.doc_count++;
    }
    /* The session's play client, when one runs (a browser tab is the
     * page's, not this session's to start). */
    if( app->map_editor->editor_panel.ui )
    {
        const struct Editor_LiveModel* live = Editor_LivePanelModel(app->map_editor->editor_panel.ui);
        if( live && !live->play_browser && live->play_account[0]
            && (live->play_state == TORIRSMAPED_PLAY_ONLINE || live->play_state == TORIRSMAPED_PLAY_STARTING) )
            snprintf(g_app_editor_restore.plays[g_app_editor_restore.play_count++], sizeof(g_app_editor_restore.plays[0]),
                "%s", live->play_account);
    }
    g_app_editor_restore.pending = 1;
}

/** The capture as a file the editor started again reads
 *  (TORIRS_EDITOR_SWAP_RESTORE): one line per thing. 1 written. */
static int
app_editor_restore_write(const char* path)
{
    FILE* file = fopen(path, "wb");
    int ok;

    assert(path);
    if( !file )
        return 0;
    if( g_app_editor_restore.from[0] )
        fprintf(file, "from %s\n", g_app_editor_restore.from);
    if( g_app_editor_restore.have_camera )
        fprintf(file, "camera %d %d %d %d %d %d\n", (int)g_app_editor_restore.camera.x,
            (int)g_app_editor_restore.camera.z, (int)g_app_editor_restore.camera.level,
            (int)g_app_editor_restore.camera.yaw, (int)g_app_editor_restore.camera.pitch,
            (int)g_app_editor_restore.camera.zoom);
    for( int i = 0; i < g_app_editor_restore.square_count; i++ )
        fprintf(file, "square %d %d\n", g_app_editor_restore.squares[i].map_x, g_app_editor_restore.squares[i].map_z);
    for( int i = 0; i < g_app_editor_restore.doc_count; i++ )
        fprintf(file, "doc %d %s\n", g_app_editor_restore.docs[i].kind, g_app_editor_restore.docs[i].key);
    for( int i = 0; i < g_app_editor_restore.play_count; i++ )
        fprintf(file, "play %s\n", g_app_editor_restore.plays[i]);
    ok = ferror(file) == 0;
    ok = fclose(file) == 0 && ok;
    return ok;
}

/** An editor started again by a swap: what the window before it had open.
 *  Read once, before the editor server starts (a play client's account is
 *  that server's to log in with), and the file removed. */
static void
app_editor_restore_read_once(void)
{
    static int read;
    const char* path = getenv("TORIRS_EDITOR_SWAP_RESTORE");
    char line[EDITOR_DOC_KEY_MAX + 32];
    FILE* file;

    if( read )
        return;
    read = 1;
    if( !path || !path[0] )
        return;
    file = fopen(path, "rb");
    if( !file )
        return;
    memset(&g_app_editor_restore, 0, sizeof(g_app_editor_restore));
    while( fgets(line, sizeof(line), file) )
    {
        int v[6];
        int kind;
        int used = 0;
        line[strcspn(line, "\r\n")] = '\0';
        if( strncmp(line, "from ", 5) == 0 )
            snprintf(g_app_editor_restore.from, sizeof(g_app_editor_restore.from), "%s", line + 5);
        else if( sscanf(line, "camera %d %d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6 && v[2] >= 0
            && v[2] <= 3 )
        {
            g_app_editor_restore.have_camera = 1;
            g_app_editor_restore.camera.x = v[0];
            g_app_editor_restore.camera.z = v[1];
            g_app_editor_restore.camera.level = v[2];
            g_app_editor_restore.camera.yaw = v[3];
            g_app_editor_restore.camera.pitch = v[4];
            g_app_editor_restore.camera.zoom = v[5];
        }
        else if( sscanf(line, "square %d %d", &v[0], &v[1]) == 2
                 && g_app_editor_restore.square_count < EDITOR_UI_OPEN_SET_MAX )
        {
            g_app_editor_restore.squares[g_app_editor_restore.square_count].map_x = v[0];
            g_app_editor_restore.squares[g_app_editor_restore.square_count].map_z = v[1];
            g_app_editor_restore.square_count++;
        }
        else if( sscanf(line, "doc %d %n", &kind, &used) == 1 && used > 0 && kind >= 0
                 && kind < EDITOR_DOC_KIND_COUNT && g_app_editor_restore.doc_count < APP_EDITOR_RESTORE_DOCS )
        {
            g_app_editor_restore.docs[g_app_editor_restore.doc_count].kind = kind;
            snprintf(g_app_editor_restore.docs[g_app_editor_restore.doc_count].key, EDITOR_DOC_KEY_MAX, "%s",
                line + used);
            g_app_editor_restore.doc_count++;
        }
        else if( strncmp(line, "play ", 5) == 0 && line[5] && strlen(line + 5) < sizeof(g_app_editor_restore.plays[0])
                 && g_app_editor_restore.play_count < APP_EDITOR_RESTORE_PLAYS )
            snprintf(g_app_editor_restore.plays[g_app_editor_restore.play_count++], sizeof(g_app_editor_restore.plays[0]),
                "%s", line + 5);
    }
    fclose(file);
    remove(path);
    /* The session's play account is its editor server's (session play_user):
     * the server this process is about to start logs the play client in as
     * the one the session before had, not as a name made from its new game
     * port. One play client per session today: the first account. */
    if( g_app_editor_restore.play_count > 0 )
    {
#if defined(_WIN32)
        _putenv_s("TORIRSMAPED_LIVE_PLAY_USER", g_app_editor_restore.plays[0]);
#else
        setenv("TORIRSMAPED_LIVE_PLAY_USER", g_app_editor_restore.plays[0], 1);
#endif
        g_app_editor_restore.plays_pending = 1;
    }
    /* Read: not for whatever this process starts. */
#if defined(_WIN32)
    _putenv("TORIRS_EDITOR_SWAP_RESTORE=");
#else
    unsetenv("TORIRS_EDITOR_SWAP_RESTORE");
#endif
    g_app_editor_restore.pending = 1;
}

/** The camera put at `want` exactly: a pose put and read back differs by a
 *  few units of zoom (the eye is placed from the distance, then the distance
 *  is measured from where it landed), so the difference is put back until it
 *  reads what it read before the swap. 0 while the tile is not in the scene. */
static int
app_editor_restore_camera(
    struct App* app,
    const struct EditorViewCamera* want)
{
    struct EditorViewCamera put = *want;
    struct EditorViewCamera got;

    assert(app);
    assert(want);
    for( int round = 0; round < 4; round++ )
    {
        if( !EditorView_AppWorldCameraSet(app, &put) )
            return 0;
        if( !EditorView_AppWorldCamera(app, want->level, &got) )
            return 1;
        if( got.zoom == want->zoom && got.pitch == want->pitch )
            return 1;
        put.zoom += want->zoom - got.zoom;
        put.pitch += want->pitch - got.pitch;
    }
    return 1;
}

/** The play clients the session before ran start again, on their accounts,
 *  once this session's game server answers -- which, on a revconfig with no
 *  pair built yet, is after its first pair build. A client already running
 *  (a joined session's) is left alone. */
static void
app_editor_restore_plays(struct App* app)
{
    struct Editor_Panel* panel;
    const struct Editor_LiveModel* live;

    assert(app);
    if( !g_app_editor_restore.plays_pending || !app->map_editor )
        return;
    panel = &app->map_editor->editor_panel;
    if( !panel->built || !panel->ui )
        return;
    live = Editor_LivePanelModel(panel->ui);
    if( !live )
    {
        g_app_editor_restore.plays_pending = 0;
        return;
    }
    if( live->state != TORIRSMAPED_LIVE_ATTACHED )
        return;
    g_app_editor_restore.plays_pending = 0;
    if( live->play_state == TORIRSMAPED_PLAY_ONLINE || live->play_state == TORIRSMAPED_PLAY_STARTING )
        return;
    Editor_UiLog(panel->ui, "editor: the play client the revconfig before had (%.31s) starts again here",
        g_app_editor_restore.plays[0]);
    TORIRS_REPORT("app: the play client the revconfig before had (%s) starts again here\n",
        g_app_editor_restore.plays[0]);
    (void)Editor_Live_Play(panel->ui);
}

/** Once a frame while a swap's capture waits for the new session: the
 *  squares and documents are asked for once (a document the new revconfig
 *  does not have is refused by its server and stays closed), and the camera
 *  is put back as soon as its square is in the scene -- or given up after a
 *  minute, where the new revconfig has no such square. */
static void
app_editor_restore_poll(struct App* app)
{
    struct Editor_Panel* panel;
    int64_t const now = LaunchSessions_MonotonicMs(NULL);

    assert(app);
    app_editor_restore_plays(app);
    if( !g_app_editor_restore.pending || !app->map_editor )
        return;
    panel = &app->map_editor->editor_panel;
    if( !panel->built || !panel->ui )
        return;
    if( !g_app_editor_restore.asked )
    {
        int opened = 0;
        g_app_editor_restore.asked = 1;
        g_app_editor_restore.camera_until_ms = now + APP_EDITOR_RESTORE_CAMERA_MS;
        if( g_app_editor_restore.square_count > 0 && panel->ui->hooks.open_square_set )
            panel->ui->hooks.open_square_set(panel->ui->hooks_user, g_app_editor_restore.squares,
                g_app_editor_restore.square_count);
        for( int i = 0; i < g_app_editor_restore.doc_count; i++ )
            opened += Editor_OpenDocAsync(app->map_editor->session,
                          (enum Editor_DocKind)g_app_editor_restore.docs[i].kind, g_app_editor_restore.docs[i].key)
                      >= 0;
        TORIRS_REPORT("app: the revconfig before this one had %d square(s) and %d document(s) open: opening them "
                      "again where this one has them (%d asked)\n",
            g_app_editor_restore.square_count, g_app_editor_restore.doc_count, opened);
        return;
    }
    /* After the squares' own load has put its camera on the first one. */
    if( panel->sq_set_count > 0 || panel->sq_goto_pending || WorldLoadState_Inflight(&app->world_load) )
        return;
    if( g_app_editor_restore.have_camera && !app_editor_restore_camera(app, &g_app_editor_restore.camera) )
    {
        if( now < g_app_editor_restore.camera_until_ms )
            return;
        TORIRS_REPORT("app: the camera stays where this revconfig opened: tile %d,%d is not in its scene\n",
            (int)g_app_editor_restore.camera.x / 128, (int)g_app_editor_restore.camera.z / 128);
    }
    /* Said where a person looks, last (after the documents' own lines): the
     * window changed under them. */
    if( g_app_editor_restore.from[0] )
    {
        Editor_UiStatus(panel->ui, "Switched to %.48s from %.48s",
            Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "this revconfig",
            g_app_editor_restore.from);
        Editor_UiLog(panel->ui, "editor: switched to %.48s from %.48s",
            Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "this revconfig",
            g_app_editor_restore.from);
    }
    g_app_editor_restore.pending = 0;
}

/* ---- Reopen the last revconfig ---------------------------------------------
 *
 * editor_recent.ini's [revconfig] says which revconfig the editor last opened
 * and whether a start opens it again (reopen, default 1). A start opens it
 * instead of its manifest's when the two client revconfigs differ only in
 * their pack revconfig (the same revision: the boot already read is that
 * one's); another revision is said and left to File > Open revconfig. With
 * none recorded (the first run) or one no longer in the tree, the Open
 * revconfig picker opens once the editor does -- not in a window an agent
 * drives, whose fresh settings would show it every time. */

static struct
{
    /** Open the picker once the editor opens. */
    int picker;
    /** The window is driven through an agent port (decided at boot). */
    int agent;
} g_app_editor_reopen;

/** 1 when the client revconfigs of `from` and `to` differ in nothing but
 *  their [pack] revconfig line (comments and blank lines aside). */
static int
app_editor_same_client_revconfig(
    const char* repo_root,
    const char* from,
    const char* to)
{
    char path[2][1400];
    FILE* file[2];
    char line[2][1024];
    int same = 1;

    assert(repo_root);
    assert(from);
    assert(to);
    snprintf(path[0], sizeof(path[0]), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, from, from);
    snprintf(path[1], sizeof(path[1]), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, to, to);
    file[0] = fopen(path[0], "rb");
    file[1] = fopen(path[1], "rb");
    if( !file[0] || !file[1] )
        same = 0;
    while( same )
    {
        int got[2];
        for( int f = 0; f < 2; f++ )
        {
            got[f] = 0;
            while( fgets(line[f], sizeof(line[f]), file[f]) )
            {
                char* at = line[f] + strspn(line[f], " \t");
                at[strcspn(at, "\r\n")] = '\0';
                for( size_t n = strlen(at); n > 0 && (at[n - 1] == ' ' || at[n - 1] == '\t'); n-- )
                    at[n - 1] = '\0';
                if( !at[0] || at[0] == ';' || at[0] == '#' )
                    continue;
                if( strncmp(at, "revconfig", 9) == 0 && strstr(at, "pack_revconfig_") )
                    continue;
                memmove(line[f], at, strlen(at) + 1);
                got[f] = 1;
                break;
            }
        }
        if( !got[0] && !got[1] )
            break;
        if( got[0] != got[1] || strcmp(line[0], line[1]) != 0 )
            same = 0;
    }
    if( file[0] )
        fclose(file[0]);
    if( file[1] )
        fclose(file[1]);
    return same;
}

/** At boot, before the editor server starts: the revconfig the editor last
 *  opened, in place of the manifest's when the boot already read is its. */
static void
app_editor_reopen_last(struct App* app)
{
    const char* path = Editor_RecentPath();
    const char* repo_root = app->cfg.map_editor.repo_root ? app->cfg.map_editor.repo_root : ".";
    const char* pack = app->revconfig_profile.pack_revconfig;
    char current[64] = "";
    char client[1400];
    struct Editor_Recent recent;
    FILE* file;
    char* data;
    long size = 0;

    assert(app);
    g_app_editor_reopen.agent = EditorServerChild_AgentDriven();
    /* A swap's relaunch opens what it was asked to. */
    if( getenv("TORIRS_EDITOR_SWAP_RESTORE") )
        return;
    if( strncmp(pack, "pack_revconfig_", 15) == 0 && strlen(pack) > 19 && strlen(pack) - 19 < sizeof(current) )
        snprintf(current, sizeof(current), "%.*s", (int)(strlen(pack) - 19), pack + 15);
    Editor_RecentInit(&recent);
    file = path ? fopen(path, "rb") : NULL;
    if( file )
    {
        if( fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > 0 && size < 1024 * 1024
            && fseek(file, 0, SEEK_SET) == 0 )
        {
            data = ToriMem_Alloc(ToriMem_Process(), (size_t)size);
            assert(data);
            if( fread(data, 1, (size_t)size, file) == (size_t)size )
                (void)Editor_RecentDecode(&recent, data, (int)size);
            ToriMem_Free(ToriMem_Process(), data);
        }
        fclose(file);
    }
    if( !recent.revconfig[0] )
    {
        g_app_editor_reopen.picker = 1;
        return;
    }
    snprintf(client, sizeof(client), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, recent.revconfig,
        recent.revconfig);
    file = fopen(client, "rb");
    if( !file )
    {
        TORIRS_REPORT("app: the revconfig this editor last opened, %s, is not in this repository any more\n",
            recent.revconfig);
        g_app_editor_reopen.picker = 1;
        return;
    }
    fclose(file);
    if( recent.reopen_off || !current[0] || strcmp(current, recent.revconfig) == 0 )
        return;
    if( !app_editor_same_client_revconfig(repo_root, current, recent.revconfig) )
    {
        TORIRS_REPORT("app: this editor last had revconfig %s open, another revision than this manifest's %s: "
                      "File > Open revconfig opens it\n",
            recent.revconfig, current);
        return;
    }
    snprintf(app->revconfig_profile.pack_revconfig, sizeof(app->revconfig_profile.pack_revconfig),
        "pack_revconfig_%s.ini", recent.revconfig);
    Editor_AllocSetPackRevconfig(app->revconfig_profile.pack_revconfig);
    TORIRS_REPORT("app: opening revconfig %s, the one this editor last had open (its manifest says %s; "
                  "[revconfig] reopen = 0 in %s keeps the manifest's)\n",
        recent.revconfig, current, path ? path : "editor_recent.ini");
}

/** Once the editor opens: remember its revconfig for the next start, and
 *  offer the picker when there was none to reopen. */
static void
app_editor_reopen_opened(struct App* app)
{
    struct EditorUi* ui;

    assert(app);
    if( !app->map_editor || !app->map_editor->editor_panel.ui )
        return;
    ui = app->map_editor->editor_panel.ui;
    if( Editor_AllocPackRevconfig()[0] && Editor_AllocPackRevconfigLabel()[0] )
        Editor_RecentSetRevconfig(&ui->recent, Editor_AllocPackRevconfigLabel());
    if( g_app_editor_reopen.picker && !g_app_editor_reopen.agent )
        (void)Editor_Revconfig_Open(ui);
    g_app_editor_reopen.picker = 0;
}

/** File > Open revconfig (EditorServerChild_RequestSwap), after the save
 *  guard: this session ends -- the window closes through its normal
 *  teardown, which leaves the editor server (it stops, and with it the game
 *  server and the play clients it started, unless another window is in its
 *  session) -- and the editor starts again on the chosen revconfig's client
 *  revconfig, opening what this window had open. Once a frame. */
void
app_editor_swap_poll(struct App* app)
{
    char world[64];
    char client_revconfig[1400];
    char restore[1400];
    const char* repo_root;
    FILE* probe;

    assert(app);
    app_editor_restore_poll(app);
    if( !EditorServerChild_TakeSwap(world, sizeof(world)) )
        return;
#if defined(__EMSCRIPTEN__)
    /* No client revconfig to probe here (the page's files are fetched at
     * boot) and no process to relaunch: the page opens the revconfig. */
    (void)client_revconfig;
    (void)restore;
    (void)repo_root;
    (void)probe;
    if( web_editor_open_revconfig(world) )
        TORIRS_REPORT("app: opening revconfig %s through the session service; this tab loads its editor\n", world);
    else
        TORIRS_ERR("app: cannot open revconfig %s: this page has no session service to open it "
                   "(tools/websession/websession.py)\n", world);
    return;
#endif
    repo_root = app->cfg.map_editor.repo_root ? app->cfg.map_editor.repo_root : ".";
    snprintf(client_revconfig, sizeof(client_revconfig), "%s/revconfig/%s/client_revconfig_%s.ini", repo_root, world,
        world);
    probe = fopen(client_revconfig, "rb");
    if( !probe )
    {
        TORIRS_ERR("app: cannot open revconfig %s: no client revconfig at %s (New and New from make one)\n", world,
            client_revconfig);
        return;
    }
    fclose(probe);
    app_editor_restore_capture(app);
    if( !EditorServerChild_RelaunchAtExit(client_revconfig) )
    {
        g_app_editor_restore.pending = 0;
        TORIRS_ERR("app: cannot open revconfig %s: this editor cannot start itself again\n", world);
        return;
    }
    /* The new process opens what this one had open (app_editor_restore_read_once). */
    snprintf(restore, sizeof(restore), "%s/build/maped_server/swap_restore_%s_%lld.txt", repo_root, world,
        (long long)LaunchSessions_MonotonicMs(NULL));
    if( app_editor_restore_write(restore) )
    {
#if defined(_WIN32)
        _putenv_s("TORIRS_EDITOR_SWAP_RESTORE", restore);
#else
        setenv("TORIRS_EDITOR_SWAP_RESTORE", restore, 1);
#endif
    }
    g_app_editor_restore.pending = 0;
    TORIRS_REPORT("app: closing this revconfig's session; the editor starts again on revconfig %s (%s) and opens "
                  "what this window has open\n",
        world, client_revconfig);
    EditorView_RequestExit();
}

void
app_editor_child_poll(struct App* app)
{
    assert(app);
#if !defined(__EMSCRIPTEN__)
    /* The web build starts no child (EditorServerChild_Wanted answers 0
     * there) and has no TcpBegin: its link is the page's io_server proxy. */
    if( g_app_editor_child.state == APP_EDITOR_CHILD_STARTING )
    {
        int const port = EditorServerChild_Port(&g_app_editor_child.child);
        if( port < 0 )
        {
            app_editor_child_fall_back(app);
            return;
        }
        if( port == 0 )
            return;
        if( !Editor_HostOpenMapEdTcpBegin(&g_app_editor_child.host, port, TORIRSMAPED_ROLE_GENERIC, 0) )
        {
            TORIRS_ERR("app: the editor server said port %d but does not accept\n", port);
            app_editor_child_fall_back(app);
            return;
        }
        g_app_editor_child.state = APP_EDITOR_CHILD_CONNECTING;
        TORIRS_REPORT("app: starting editor server: listening on 127.0.0.1:%d, opening its tree\n", port);
    }
#endif
    if( g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING )
    {
        int const ready = Editor_HostMapEdConnectPoll(&g_app_editor_child.host);
        if( ready == 0 )
            return;
        if( ready < 0 )
        {
            Editor_HostClose(&g_app_editor_child.host);
            if( g_app_editor_child.daemon )
            {
                TORIRS_ERR("app: ToriRSMapEd at %s refused or did not answer — the map editor is disabled this "
                           "session\n",
                    g_app_editor_child.label);
                g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
                return;
            }
            app_editor_child_fall_back(app);
            return;
        }
        g_app_editor_child.state = APP_EDITOR_CHILD_SERVING;
        if( !g_app_editor_child.daemon )
            snprintf(g_app_editor_child.label, sizeof(g_app_editor_child.label),
            "%s (ToriRSMapEd %s %d, 127.0.0.1:%d%s%s)", app->cfg.map_editor.content_dir,
            g_app_editor_child.child.joined ? "joined, port" : "pid",
            g_app_editor_child.child.joined ? g_app_editor_child.child.port : g_app_editor_child.child.pid,
            g_app_editor_child.child.port,
            g_app_editor_child.child.world[0] ? ", revconfig " : "", g_app_editor_child.child.world);
        if( !app_editor_world_from_server(&g_app_editor_child.host, g_app_editor_child.label) )
        {
            /* Not a failure to start: serving it embedded would serve the
             * same refusal. The editor stays off. */
            Editor_HostClose(&g_app_editor_child.host);
            EditorServerChild_Stop(&g_app_editor_child.child);
            g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
            return;
        }
        TORIRS_REPORT("app: editor server ready after %d ms\n",
            (int)(LaunchSessions_MonotonicMs(NULL) - g_app_editor_child.started_ms));
        app_editor_boot_finish(app, &g_app_editor_child.host, g_app_editor_child.label);
        memset(&g_app_editor_child.host, 0, sizeof(g_app_editor_child.host));
        app_editor_child_reload_world(app);
        if( g_app_editor_child.daemon )
            return;
        /* Started again by a swap to another revision: what was open. */
        app_editor_restore_read_once();
        app_editor_reopen_opened(app);
    }
}

int
app_editor_child_starting(void)
{
    return g_app_editor_child.state == APP_EDITOR_CHILD_STARTING
           || g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING;
}

/** After the session closed (App_Shutdown): end the child. */
static void
app_editor_child_stop(void)
{
    if( g_app_editor_child.state == APP_EDITOR_CHILD_CONNECTING )
        Editor_HostClose(&g_app_editor_child.host);
    /* A served session may have other windows in it (they joined): leave it
     * to them rather than stopping it under them. */
    if( g_app_editor_child.state == APP_EDITOR_CHILD_SERVING )
        EditorServerChild_Leave(&g_app_editor_child.child);
    else
        EditorServerChild_Stop(&g_app_editor_child.child);
    g_app_editor_child.state = APP_EDITOR_CHILD_NONE;
}

void
App_Init(
    struct App* app,
    struct AppConfig const* cfg)
{
    assert(app);
    assert(cfg);
    assert(cfg->game_clock);
    memset(app, 0, sizeof(*app));
    App_WorldViewsInit(app);
    app->cfg = *cfg;
    /* The host's game clock (clock/game_clock.h): the app reads it, and writes
     * only the cycles it ran (GameClock_NoteCyclesRun) and a party host's lock
     * (App_FrameLockEngage). */
    app->game_clock = cfg->game_clock;
    /* 0 is a legal component uid, so "nothing has mounted a modal yet" needs a
     * value of its own. */
    RS_UISlots_SetModalHost(&app->slots, -1);

    /*
     * Subsystems that own their own zero state, said out loud.
     *
     * The memset above already leaves every one of these correct, and they are
     * here anyway: a subsystem whose reset is a memset today may not be one
     * tomorrow, and a constructor that never named it would not notice. This
     * is what replaces the dozens of individual field initialisations these
     * structs took with them. @see tools/appc_map.py fields.
     */
    NetLinkWatch_Reset(&app->net_link);
    RS_ClientScriptQueue_Init(&app->pending_clientscripts);

    /* Before any subsystem: RS_CS2Host_Init wants its script ids, and the
     * boot font loads want theirs. Local-file parse only — no cache IO, so it
     * does not need the task runtime that phase 1 builds below. */
    RevConfigRefs_Init(&app->revconfig_refs);
    RevConfigRefs_LoadSources(
        &app->revconfig_refs,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);
    /* Same three sources, same load order, read for the other two things a
     * revision profile states about behaviour rather than about ids: the
     * feature table (consumed a few hundred lines below, where the era is
     * resolved) and the camera policy. */
    /* Same three sources again, for the sentences a login failure needs. Here
     * rather than in the builder because the builder's items are torn down
     * after the bake and a rejection can arrive at any time. */
    RS_LoginReplies_Init(&app->login_replies);
    RS_LoginReplies_LoadSources(
        &app->login_replies,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);
    /* And the loading screen's own work list, from the same three sources.
     * What this revision fetches before it can show a title, in its order,
     * with the percentage and the sentence each step carries. */
    RS_Preload_Init(&app->preload);
    RS_Preload_LoadSources(
        &app->preload,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);
    RevConfigProfile_Init(&app->revconfig_profile);
    RevConfigProfile_LoadSources(
        &app->revconfig_profile,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);
    /* The pack revconfig the client revconfig names (`[pack] revconfig`,
     * docs/PACK_REVCONFIG.md phase 8): stated here, and held in
     * revconfig_profile.pack_revconfig for the stamp agreement. Nothing else
     * reads it yet.
     *
     * In EVERY build, once, at boot: it is how a person sees which pair a
     * client is on, and the release client is the one that question is asked
     * of. Not TORIRS_LOG (narration, compiled out under NDEBUG) and not
     * TORIRS_REPORT (output someone switched on): a plain line, on purpose. */
    if( app->cfg.revconfig_cache_ini && app->cfg.revconfig_cache_ini[0] )
        fprintf(stderr,
            "revconfig: client revconfig %s, pack revconfig %s\n",
            app->cfg.revconfig_cache_ini,
            app->revconfig_profile.pack_revconfig[0] ? app->revconfig_profile.pack_revconfig
                                                     : "(none named)");
    /* A key a revconfig section does not read is a configuration fault: each
     * was said with its file and line as it was read (revconfig_load.c). Not
     * a default quietly kept in place of what the file meant. Every build. */
    if( RevConfigLoad_UnknownKeys() > 0 )
    {
        TORIRS_ERR("revconfig: %d key(s) above are in a section that does not read them; "
                   "fix the spelling or the section (revconfig/README.md)\n",
            RevConfigLoad_UnknownKeys());
        /* stderr may be fully buffered here; abort() would drop the lines. */
        fflush(stderr);
        abort();
    }
    /* [memory] is required: the worker's heap and the executor's caches
     * below are sized from it. */
    RevConfigProfile_RequireMemory(
        &app->revconfig_profile, app->cfg.revconfig_ui_ini, app->cfg.revconfig_cache_ini);
    /* [features] inv_component_mirror is required too (no default: it is a
     * fact about the revision's interfaces). */
    RevConfigProfile_RequireFeatures(
        &app->revconfig_profile, app->cfg.revconfig_ui_ini, app->cfg.revconfig_cache_ini);
    /* ...and with lowmem=1, every rule of its [lowmem] row. */
    RevConfigProfile_RequireLowmem(
        &app->revconfig_profile, app->cfg.revconfig_ui_ini, app->cfg.revconfig_cache_ini);
    app_lowmem_resolve(&app->revconfig_profile, &app->lowmem);
    /* `plugins=none` (or TORIRS_PLUGINS=none), decided before anything of the
     * plugin layer is made: then the plugin window, its executor bridge and the
     * chrome compositor are never made at all (app->plugin_win and
     * app->chrome_compositor stay NULL), and the host runs empty. */
    {
        char const* plugins_env = getenv("TORIRS_PLUGINS");
        app->plugins_none = cfg->plugins == APP_PLUGINS_NONE;
        if( plugins_env )
            app->plugins_none = strcmp(plugins_env, "none") == 0;
    }
    /* The developer chrome, only on a revision that states one ([memory]
     * debug=1), its tables sized by debug_widgets/debug_prims and made when it
     * first declares a widget or builds a prim. debug=0 makes none of it:
     * app->dev_overlay stays NULL, and every path that serves it -- its tick,
     * its input, its panels, the debug side-apps -- is not taken. */
    if( app->revconfig_profile.memory.debug )
    {
        app->dev_overlay = DevOverlay_Create();
        ToriRSChrome_SetCapacity(
            &app->dev_overlay->ui,
            app_chrome_capacity(app->revconfig_profile.memory.debug_widgets, TORIRS_CHROME_MAX_WIDGETS),
            app_chrome_capacity(app->revconfig_profile.memory.debug_prims, TORIRS_CHROME_MAX_PRIMS));
    }
    /* And the third: the semantic roles. After the refs and not beside them,
     * because a matcher spelled `iface(<name>)` is resolved through the table
     * loaded just above. */
    memset(&app->ui_roles, 0, sizeof(app->ui_roles));
    UITreeRoleLoad_LoadSources(
        &app->ui_roles,
        &app->revconfig_refs,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);

    ToriDraw_Init();
    /* Compatibility mode (TORIRS_COMPAT): before any renderer takes its table
     * (ToriDraw_KernelGetStock), so the software renderer is the flat one. */
    if( torirs_env_compat() && atoi(torirs_env_compat()) != 0 )
        ToriDraw_RasterSetCompat(true);

    /* Phase 1: task runtime + disk. The runner owns the frame queue every
     * other phase loads through. */
    app->frame_runner.io = ToriRS_IOBatch_New();
    /* One runner: the three queues share one trigger state (app.h). */
    ToriRS_TriggerState_Init(&app->trigger_state);
    app->frame_runner.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->frame_runner.queue, &app->trigger_state);
    app->frame_runner.px = Platform_IO_New();
    assert(app->frame_runner.px != NULL);
#if defined(TORIRS_PLATFORM_WEB)
    /* The executor's archive caches are on this heap: the revision says how
     * big (RevConfig [memory]). The native executor's LRU is a slot count
     * (TORIRS_DAT2_ARCHIVE_SLOTS), not bytes, and takes neither. */
    PlatformWeb_IO_SetArchiveBudget(
        app->frame_runner.px,
        (uint32_t)app->revconfig_profile.memory.archive_lru_mb << 20,
        (uint32_t)app->revconfig_profile.memory.archive_resident_mb << 20);
#endif
    /* TORIRS_IO_DEFER_FRAMES counts this client's frames. */
    Platform_IO_SetFrameSource(app->frame_runner.px, &app->frame_clock.serial.run_once);
    /* The frame budget never holds a sequence's reads (app_io_may_hold). */
    Platform_IO_SetHoldFilter(app->frame_runner.px, app_io_may_hold, app);
    /*
     * The asset pipeline runs its tasks in parallel.
     *
     * Nothing downstream of a cache read cares which of a region's models,
     * textures or sprites lands first -- they are independent reads with a
     * common consumer -- and making each wait for the last is what put a
     * network round trip between every group of the couple of thousand a
     * login streams. The game-action queue below stays strictly ordered,
     * because the server chose the order of the packets that fill it.
     *
     * TORIRS_SERIAL_ASSETS puts this queue back in single file. It is the A/B
     * the change was measured with, and the first thing to try if a load ever
     * looks order-dependent when it should not be.
     */
    app->frame_runner.parallel = getenv("TORIRS_SERIAL_ASSETS") == NULL;

    /* Render skip (app_render.c): TORIRS_RENDER_SKIP=1 starts with it on. */
    app_render_skip_init(app);

    /* Serial game-action pipeline: own queue + io slots, SHARED platform
     * pump (there is exactly one IO backend). */
    app->packet_runner.io = ToriRS_IOBatch_New();
    app->packet_runner.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->packet_runner.queue, &app->trigger_state);
    app->packet_runner.px = app->frame_runner.px;
    /* Only the main queue's head runs, so what a task on it awaits runs
     * beside it on the parallel queue (Task_Spawn). The parallel and the
     * background queue keep their children. */
    ToriRS_TaskQueue_SetChildren(app->packet_runner.queue, app->frame_runner.queue);

    /* The background queue (app_world_job.c): given time, never drained. */
    app_background_runner_init(app);
    ToriRS_TaskQueue_SetTriggers(app->background_runner.queue, &app->trigger_state);

#if defined(TORIRS_PLATFORM_WEB)
    /*
     * A browser opens no cache here, and that is the architecture rather than a
     * gap.
     *
     * The platform IO executor answers cache reads on this lane
     * (platform/platform_web_io.js): it reads the record database the cache
     * producers fill and decodes through the format's own C API. Nothing above
     * the queue needs a disk handle, so leaving both NULL is what keeps that
     * honest -- anything that tried to read locally would fault rather than
     * quietly answer out of an empty cache.
     */
#else
    if( cfg->cache_kind == APP_CACHE_DAT1 && cfg->cache_on_demand )
    {
        /* The cache is the server's. Nothing local is opened, so a missing or
         * stale main_file_cache.* on this machine cannot affect this boot --
         * which is the whole reason to run this way against LostCity. The IO
         * owns the client, the same way it owns the JS5 one. */
        char const* host =
            cfg->net.connect_target && cfg->net.connect_target[0] ? cfg->net.connect_target : "localhost";
        /* `dir=` under an ondemand source is where the stream is written
         * down, not where it is read from -- the same shape dat2 has had all
         * along with its sparse cache. Absent means stream everything, every
         * boot, which is what this world did before. */
        /* A build from before on-demand (225) has no file pipe to open:
         * its jag archives come off the web port and its maps over the game
         * connection, once logged in. */
        int enabled = cfg->cache_jag
                          ? PlatformXIO_Dat1JagEnable(app->frame_runner.px, host, cfg->web_port)
                          : PlatformXIO_Dat1OnDemandEnable(
                                app->frame_runner.px, host, cfg->net.connect_port, cfg->web_port,
                                cfg->cache_dir);
        if( enabled != 0 )
        {
            /* Once more before giving up: the first attempt rides a cold
             * Wi-Fi association or a server mid-repack often enough on the
             * phone that a single 10s HTTP miss is not yet "the server is
             * down". A failed enable leaves the IO with no on-demand source,
             * so the second call starts clean. */
            struct timespec pause = { 1, 0 };
            nanosleep(&pause, NULL);
            enabled = cfg->cache_jag
                          ? PlatformXIO_Dat1JagEnable(app->frame_runner.px, host, cfg->web_port)
                          : PlatformXIO_Dat1OnDemandEnable(
                                app->frame_runner.px, host, cfg->net.connect_port, cfg->web_port,
                                cfg->cache_dir);
        }
        if( enabled != 0 )
        {
            /* An unreachable cache server is a RUNTIME state -- the server is
             * down, the host moved with a DHCP lease, the phone is on the
             * wrong network -- not a caller bug, so it must fail loudly on
             * every build flavor. This used to be a TORIRS_LOG plus an
             * assert: the release client printed nothing, limped on with no
             * cache provider at all, and SIGSEGV'd in the first buildcache
             * hmap lookup -- which, on a device whose profile armed --webgl1,
             * read as a GLES2 renderer crash. */
            char message[512];
            int used;

            /* Composed rather than printed in pieces: on Android this same
             * string is what the boot menu shows, and a diagnosis split across
             * two calls arrives there as half of one. */
            used = snprintf(
                message,
                sizeof(message),
                "[cache:boot] source=ondemand, but %s is not serving a cache "
                "(game port %d, web port %d); this profile streams its cache from "
                "there and cannot boot without it.",
                host,
                cfg->net.connect_port > 0 ? cfg->net.connect_port : 43594,
                cfg->web_port > 0 ? cfg->web_port : 80);
            if( used < 0 || used >= (int)sizeof(message) )
                used = (int)sizeof(message) - 1;
#if defined(TORIRS_PLATFORM_ANDROID)
            /* The trap this message exists for: a manifest authored on the
             * desktop says host=localhost, and on the phone localhost IS the
             * phone. The gear in the boot menu edits the profile's host; the
             * server machine's bare hostname resolves through the router's
             * DNS (`.local` does not on old Android). */
            if( strcmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 )
                snprintf(
                    message + used,
                    sizeof(message) - (size_t)used,
                    "\n\nOn this device 'localhost' is the phone itself. Tap the gear and set "
                    "this profile's host to the server machine's LAN name.");
#endif
            app_boot_refuse(message);
        }
        CacheMounts_SetOnDemand(&app->cache_mounts);
    }
    else if( cfg->cache_kind == APP_CACHE_DAT1 )
    {
        if( !CacheMounts_OpenDat1Disk(&app->cache_mounts, cfg->cache_dir) )
        {
            /* Same rule as the ondemand refusal above: a missing cache is a
             * deployment state, and the message is the whole diagnosis. */
            char message[512];

            snprintf(
                message,
                sizeof(message),
                "no dat1 cache at %s (expected main_file_cache.dat; pass --dat2 for a js5 cache)",
                cfg->cache_dir);
            app_boot_refuse(message);
        }
        Platform_IO_InitDat1Disk(app->frame_runner.px, CacheMounts_Dat1Disk(&app->cache_mounts));
        /* No xtea step: dat1 archives are not encrypted. */
    }
    else
    {
        if( !CacheMounts_OpenDat2Disk(&app->cache_mounts, cfg->cache_dir) )
        {
            char message[512];

            snprintf(
                message,
                sizeof(message),
                "no dat2 cache at %s (expected main_file_cache.dat2; pass --dat1 for a "
                "317-era cache)",
                cfg->cache_dir);
            app_boot_refuse(message);
        }
        Platform_IO_InitDat2Disk(app->frame_runner.px, CacheMounts_Dat2Disk(&app->cache_mounts));
    }
#endif
    /* Wide ids: the revconfig's flag against the cache's pack.stamp, before
     * any profile is built from the identity below. */
    app_wide_ids_settle(app, cfg);
    /* What the boot manifest said about the cache. A local backend ignores it
     * (it has the disk); a remote one needs it to know what to open. */
    Platform_IO_InitCacheId(
        app->frame_runner.px,
        cfg->cache_epoch,
        cfg->cache_game,
        cfg->cache_revision,
        cfg->cache_quirks,
        cfg->cache_dir);
    Platform_IO_InitCacheRevision(app->frame_runner.px, app->cache_rev);
    Platform_IO_InitConfigPath(app->frame_runner.px, cfg->config_dir);
    char const* plugin_script_root = getenv("TORIRS_SCRIPT_DIR");
    Platform_IO_InitScriptPath(
        app->frame_runner.px,
        plugin_script_root && *plugin_script_root ? plugin_script_root : cfg->script_dir);
    /* After the script path, because it is the fallback FOR it: a stored file
     * is looked for under script_dir first and asked of this server second. */
    Platform_IO_InitIoServer(app->frame_runner.px, cfg->io_host, cfg->io_port);

    /* Phase 2: asset pipeline (provider is a view over the build cache). */
    if( cfg->cache_kind == APP_CACHE_DAT1 )
        app->provider = CacheMounts_OpenDat1BuildCache(&app->cache_mounts);
    else
        app->provider = CacheMounts_OpenDat2BuildCache(&app->cache_mounts);
    /* The assets table's loads go on the parallel queue (asset_queue, read
     * only through CacheProvider_AssetLoadQueue); what a loader then has to
     * compute is a sealed task (`coop`). A loader's own siblings go where the
     * loader is (Task_Spawn). */
    /* What the provider keeps between builds is the revision's (RevConfig
     * [memory] cache_*); the insert ceilings stay off on the game thread. */
    {
        struct CacheProviderBudgets budgets = CacheProvider_BudgetsDefault();
        budgets.model_keep = (size_t)app->revconfig_profile.memory.cache_models;
        budgets.sprite_keep = (size_t)app->revconfig_profile.memory.cache_sprites;
        budgets.map_square_keep = (size_t)app->revconfig_profile.memory.cache_map_squares;
        /* Loc types: the drawn scene's are held, the rest past cache_locs go
         * (a caller re-looks a loc up by id, and loads it on a miss). */
        budgets.location_keep = (size_t)app->revconfig_profile.memory.cache_locs;
        budgets.location_hold_last = 1;
        CacheProvider_SetBudgets(app->provider, &budgets);
        /* The low-memory mode's texture size (the 2004 clients halve a 128
         * texture to 64; rev 239 keeps 128) and its sound archive. */
        app->provider->texture_size_max = app->lowmem.texture_size_max;
        app->provider->lowmem = app->lowmem.on;
        app->provider->no_sound = app->lowmem.no_sound;
        app->provider->texture_anim_off = app->lowmem.texture_anim_off;
    }
    CacheProvider_SetAssetQueue(app->provider, app->frame_runner.queue);
    app_workers_init(app, cfg);
    App_AssetsInit(app);
    App_PendingInit(app);
    app_provider_set_cache_profile(app, cfg);
    app_cs2jit_init(app);
    /* The prepared client scripts kept (CacheProvider_SetClientScriptBound). */
    CacheProvider_SetClientScriptBound(app->provider, App_CS2ScriptLruBound());
    if( !TorirsModelInstCache_Init(&app->model_inst_cache) )
        assert(0 && "model_inst_cache init");

    /* Phase 3: renderer scene + id bridge (bridge needs scene + provider). */
    /* The scene carries a depth buffer for the models that ask for one
     * (TORIDRAW_MODEL_FLAG_ZBUFFER — see app_npc_wants_zbuffer). It is
     * allocated lazily on the first such model, so a session that never draws
     * one never pays for it. The painter's sort remains what everything else
     * uses: it is what OSRS content was authored against and is right for it.
     * Imported content — models built for a z-buffered client, whose parts
     * genuinely interpenetrate — has no correct face order to find, and this is
     * how those get the answer their geometry assumes. */
    /* SMALL selects the CSR face sorter, not a capacity: the tier still sets
     * vertex/face limits. The dense sorter's bucket table costs
     * depth_levels * depth_stride * 2 bytes (16MB at DEPTH_16K) and ran at
     * under 1%% occupancy; the CSR form scales with max_faces (~1MB) and its
     * per-model passes are windowed to the model's depth span, so the draw
     * cost stays proportional to the model like the dense path. */
    /* The per-model scratch tier is the revision's ([memory] model_scratch):
     * the most vertices one model may have and still be drawn. */
    {
        int const ms = app->revconfig_profile.memory.model_scratch;
        enum ToriDraw_ScratchBufferSize const tier =
            ms <= 2048 ? TORIDRAW_SCRATCH_BUFFER_LOW_2K
            : ms <= 4096 ? TORIDRAW_SCRATCH_BUFFER_MED_4K
            : ms <= 8192 ? TORIDRAW_SCRATCH_BUFFER_HIGH_8K
                         : TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K;
        app->scene = ToriDraw_SceneNew(
            TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER, tier);
    }
    assert(app->scene);
    /* TORIRS_ZONE_REUSE=0: every rebuild sends its window whole (a picture or
     * a cost to compare with the build before zones were kept).
     * TORIRS_ZONE_REUSE_CHECK=1: every zone the reuse rules keep is compared
     * against what would have been sent, and a difference aborts
     * (toridraw_zone_check.h; slow, large, off by default). */
    {
        char const* reuse = getenv("TORIRS_ZONE_REUSE");
        char const* check = getenv("TORIRS_ZONE_REUSE_CHECK");
        ToriDraw_SceneSetZoneReuse(app->scene, !(reuse && reuse[0] == '0'));
        ToriDraw_SceneSetZoneReuseCheck(app->scene, check && check[0] == '1');
    }
    /* Once each, not once a frame: the outline/shadow LRU inside a renderer is
     * only worth having if it survives the frame that filled it. */
    app->soft = ToriPlatform_Renderer_Soft3D_New();
    /* Only the plugin window's prims are ever merged or drawn to a surface:
     * with plugins none there is nothing for it to do (app_chrome.c). */
    if( !app->plugins_none )
        app->chrome_compositor = ChromeCompositor_Create(ToriPlatform_Renderer_Soft3D_New());
    UITreeSceneBridge_Init(&app->bridge, app->scene, app->provider);
    App_IfAssetsBindBridge(app);
    /* The seq the design/local-player previews are posed at. Stated here, once,
     * for both the boot bake and the runtime interface mount — they share the
     * bridge and nothing else. -1 when the profile does not name one, which
     * leaves the preview in its bind pose instead of another cache's animation. */
    app->bridge.player_idle_seq = RevConfigRefs_Get(&app->revconfig_refs, "seq", "human_readyanim");

    /* Phase 4: game state (host needs tree + provider + invs + varps, then
     * the bridge for icon rasterization). */
    app->tree = UITree_New(256);
    assert(app->tree);
    /* on_interface: the plugin host hears of every interface mount from the
     * mount itself (app_plugin_mount_changed queues only for a subscriber). */
    UITree_SetMountListener(app->tree, app_plugin_mount_changed, app);
    /* Which side of a minimap/compass mask is the window is a property of the
     * era's art, not of the widget — see UITree.mask_keep_opaque. RS2 (634)
     * ships a stencil, OldSchool a corner cover. */
    app->tree->mask_keep_opaque = RSCache_IsRs2Dat2(CacheProvider_Profile(app->provider)) ? 1 : 0;
    /* So is whether a layer's clip compounds with its ancestors' -- see
     * UITree.layer_clip_compounds. */
    app->tree->layer_clip_compounds = RSCache_IsOsrs(CacheProvider_Profile(app->provider)) ? 1 : 0;
    InvManager_Init(&app->invs);
    VarPManager_Init(&app->varps);
    VarCManager_Init(&app->varcs);
    LootStore_Init(&app->loot);

    /* Phase 4b: world sim + builder. The World is a pure simulation that
     * references scene elements/assets by integer id; the builder keeps it in
     * sync with the shared scene from cache data. */
    app->world = World_New();
    assert(app->world);
    app->world_builder = WorldBuilder_New(app->world, app->provider, app->scene, &app->varps);
    assert(app->world_builder);
    /* The reference's low-memory build rules (WorldBuilder::lowmem). */
    app->world_builder->lowmem = app->lowmem;
    /* [world:boot] layout: the map editor's EDIT builder or the game's STATIC. */
    WorldBuilder_SetLayout(app->world_builder, (enum WorldBuilderLayout)app->cfg.world_layout);
    /* Multi-world substrate (SAILING_PLAN C0): the root view borrows the pair
     * above; boat views register owned pairs later. The cursor starts — and
     * after every SERVER_TICK_END returns — on the root. */
    WorldviewRegistry_Init(&app->worldviews);
    WorldviewRegistry_RegisterRoot(&app->worldviews, app->world, app->world_builder);
    /* World entities (sailing, SAILING_PLAN C1): no boats until
     * WORLDENTITY_INFO spawns one; the config table fills at boot. */
    Wevs_Init(&app->wevs);
    RS_SailingHud_Reset(&app->sailing_hud, &app->revconfig_refs);
    WevConfigTable_Init(&app->wev_configs);
    WevFlat_Init(&app->wev_flat, WevFlat_OpsByName(torirs_env_wev_flat()));
    /* The dynamic-registration pass puts every entity floating in this world
     * into its painter as a transient pseudo-loc (SAILING_PLAN C3). Boat worlds
     * get the same hook at spawn, so nesting registers itself. */
    app->world_builder->paint->world_entity_register_fn = app_wev_register_pseudo_locs;
    app->world_builder->paint->world_entity_register_userdata = app;
    /* The root's rebuild sweep must not free the hulls' flatten-bake elements
     * (root-dynamic, claimed by no root entity pool) — see the ROOT branch of
     * app_wev_claim_deck_actors. */
    WorldBuilder_SetForeignDynamicClaimFn(app->world_builder, app_wev_claim_deck_actors, app);
    /* Facing across the gunwale computes in the root frame, read off the
     * set (WorldSet_ActorRootFrame). */
    app->world_set.root = app->world;
    app->world_set.views = &app->worldviews;
    app->world_set.wevs = &app->wevs;
    World_SetWorldSet(app->world, &app->world_set);
    app->world_builder->paint->local_plane_fn = app_world_local_plane;
    app->world_builder->paint->local_plane_userdata = app;
    app->painter_buffer = painter_buffer_new();
    assert(app->painter_buffer);
    /* v1 GameRunescape camera defaults; repositioned on world load complete. */
    /* Both knobs are populated; projection_mode picks. See graphics/projection.h. */
    app->world_views.frame->world_camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    app->world_views.frame->world_camera.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    app->world_views.frame->world_camera.fov_rpi2048 = TORIDRAW_PROJECTION_FOV_DEFAULT;
    /* 50 also load-bearing for the raster, not just for what gets drawn: the
     * near plane is what keeps projected coordinates inside the kernels' 16.16
     * edge representation (+/-32,768 px). Lowering it moves the largest models
     * into overflow range -- see the note at the near clip in
     * graphics/projection.u.c before changing it or TORIRS_NEAR_PLANE. */
    app->world_views.frame->world_camera.near_plane_z =
        (getenv("TORIRS_NEAR_PLANE") ? atoi(getenv("TORIRS_NEAR_PLANE")) : 50);
    app->world_views.frame->world_camera.pitch = 148;
    app->world_views.frame->world_camera_pos.z = -800;
    /* The flattest the profile allows: the reference's orbitCameraPitch
     * default IS its own lower bound, so a lane that states a different range
     * boots at the bottom of the range it stated rather than at a 128 that no
     * longer means anything there. */
    app->world_views.frame->orbit.pitch = app->revconfig_profile.camera.pitch_flattest;
    app->world_views.frame->orbit.yaw = 0;
    /* Where the profile says this camera sits before anyone touches it.
     * `[camera] rest=`, and the band is around it, not the other way up. */
    app->world_views.frame->world_cam_zoom = app->revconfig_profile.camera.rest;
    app->world_views.frame->world_hover_tile_x = -1;
    app->world_views.frame->world_hover_tile_z = -1;
    app->world_views.frame->world_hover_tile_level = 0;
    app->world_views.frame->world_hover_view = 0;
    /* -2, not -1: -1 is "no tile", a state the refreshers must still be run
     * for once, and seeding them equal to it would skip that first run. */
    RS_TileHighlightWatch_Reset(&app->tile_highlight_watch);
    RS_MouseoverReport_Reset(&app->mouseover_report);
    app->ground_items_dirty.count = 0;
    app->ground_items_dirty.refresh_all = 0;
    RS_GroundItemsSettings_Reset(&app->ground_items_settings);
    /* The map's region bakes and their slots (~3 MB) are made when the map
     * first draws (app_worldmap_build_tiles) and freed when it has been closed
     * a while: most sessions never open it. */
    RS_WorldMapSurface_Init(&app->worldmap, NULL);
    MinimapView_Reset(&app->minimap);
    /*
     * The plugin host.
     *
     * Built here so a plugin's config is readable the moment anything asks,
     * but NOT started: PluginHost_Start runs after the saved settings have
     * been applied, or every plugin would spend its first frames on defaults
     * and then jump when the ini arrived. `[ui:boot] plugins=0` in the manifest
     * switches the USER plugins off, and TORIRS_PLUGINS outranks the manifest
     * in both directions -- which is what the headless parity harnesses use to
     * prove a change is theirs and not a plugin's.
     *
     * The nxt-* builtins are not behind that switch. They are the client's own
     * features -- the cache's All Settings > Activities switches them, and CS2
     * and server state drive them (the tap's interact highlight is nxt-highlight
     * drawing what the cache's onclick scripts ask for) -- so a host carrying
     * only them is built either way.
     */
    {
        char const* plugins_env = getenv("TORIRS_PLUGINS");
        int want_plugins = cfg->plugins >= 0;
        /* Compatibility mode registers NO plugin, the builtins included: the
         * host is built (callers hold it) and runs empty. */
        bool const compat = torirs_env_compat() && atoi(torirs_env_compat()) != 0;
        struct ToriRS_PluginEngine engine = app_plugin_engine(app);

        /* `none` (decided above): the same empty host, and no plugin window,
         * bridge or compositor at all. */
        if( plugins_env && !app->plugins_none )
            want_plugins = atoi(plugins_env) != 0;
        if( compat || app->plugins_none )
            want_plugins = 0;
        PluginBootConfig_SetUserPlugins(&app->plugin_boot, want_plugins);
        if( !app->plugins_none )
        {
            /* The plugin layer's own state, made only when there is one: the
             * panel wells and in-scene tile marks a plugin draws into, the
             * highlights it walks, the objects and meshes it owns, and the
             * drive ring its driver and loc-anim rows read. Zeroed is their
             * empty state. Under plugins=none every one stays NULL. */
            app->panel_wells = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app->panel_wells));
            assert(app->panel_wells);
            app->tile_marks = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app->tile_marks));
            assert(app->tile_marks);
            app->resolved_highlights = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app->resolved_highlights));
            assert(app->resolved_highlights);
            app->plugin_geometry = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app->plugin_geometry));
            assert(app->plugin_geometry);
            app->drive_events = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*app->drive_events));
            assert(app->drive_events);
            app->plugin_win = PluginPanel_Create();
            ToriRSChrome_SetCapacity(
                &app->plugin_win->ui,
                app_chrome_capacity(app->revconfig_profile.memory.chrome_widgets, TORIRS_CHROME_MAX_WIDGETS),
                app_chrome_capacity(app->revconfig_profile.memory.chrome_prims, TORIRS_CHROME_MAX_PRIMS));
        }
        /* The client is what LINKS Porcelain; the host only carries the
         * pointer, so the host's own test binaries stay free of it. */
        PluginHost_SetPorcelain(ToriRS_PorcelainApiTable());
        app->plugins = PluginHost_New(&engine);
        PluginBootConfig_SetPrefsPath(&app->plugin_boot, PluginPrefs_Path());
        if( compat )
            TORIRS_REPORT("plugins: none (compatibility mode)\n");
        else if( app->plugins_none )
            TORIRS_REPORT("plugins: none (plugins=none)\n");
        else if( !want_plugins )
            PluginRegistry_RegisterBuiltins(app->plugins);
        else
        {
            PluginRegistry_RegisterAll(app->plugins);
            /* The test-only quest driver installs `api.drive` here, before any
             * script compiles and only when ContentTest_Enabled() or
             * TORIRS_DRIVE_ON_DEMAND=1 (the watched client of the Scripts tab,
             * profiles/osrs239-scripts.ini). A client a person is playing
             * never reaches past the gate inside it. */
            PluginDrive_Init(app);
        }
    }
    RS_RebuildRegion_ForgetCentre(&app->rebuild_region);
    app_tools_register(app);
    /* Element id 0 is valid, so free entity-spotanim slots must be -1. */
    EntitySpotanims_Init(&app->entity_spotanims);

    RS_EntitySync_Init(&app->esync);
    RS_Audio_Init(&app->audio);
    /* The low-memory mode's sound: none at all (2004), or mono (Old School). */
    RS_Audio_SetLowMem(&app->audio, &app->lowmem);
    ToriRS_AudioQueue_Reset(&app->audio_out);
    UIInvDrag_Reset(&app->inv_drag);
    RS_SessionInfo_Reset(&app->session_info);
    App_InteractionModesReset(app);
    RenderMode_ForgetServerZbuf(&app->render_mode);
    CamScript_SetUnlock(&app->cam_script, 0);
    RS_Social_Init(&app->social);
    /* Reference reset path: idkDesignGender = male, then validateIdkDesign().
     * The kit scan itself waits for the idk configs, so the clientCode tick
     * resolves the parts the first time the preview asks for a rebuild. */
    RS_IdkDesign_Init(&app->idk_design);
    RS_Chat_Init(&app->chat, "Player");
    RS_Title_Init(&app->title);
    /* No hardcoded welcome line: the server sends the real "Welcome to
     * RuneScape." MESSAGE_GAME packet on login (reference has no client-side
     * welcome message; its only "Welcome to RuneScape" is the login title). */
    app->chat_source.line_at = app_chat_line_at;
    app->chat_source.user = app;
    RS_CS2Host_Init(
        &app->host,
        app->tree,
        app->provider,
        &app->invs,
        &app->varps,
        &app->varcs,
        &app->revconfig_refs);
    /* The highlight groups, clientops, script overlays, friends chat and
     * objunlock bitset only a CS2 revision's scripts and packets fill: a CS1
     * revision runs its interfaces through the CS1 VM and never holds them.
     * Freed by RS_CS2Host_Free. */
    if( App_UiLogic(app) == APP_UI_LOGIC_CS2 )
        RS_CS2Host_MakeTables(&app->host);
    app_plugin_script_hook_install(app);
    /* Every client script is posted on the main queue (rs_cs2_dispatch.c). */
    app->host.main_queue = &app->packet_runner;
    app->host.loot = &app->loot;
    app->host.events_override_for_component = app_cs2_events_override_for_component;
    app->host.events_user = app;
    app->host.if_written = app_cs2_if_written;
    app->host.if_written_user = app;
    app->host.script_callback = app_script_callback;
    app->host.script_callback_user = app;
    app->host.item_search = app_item_search;
    app->host.item_search_user = app;
    app->host.loc_at_coord = app_cs2_loc_at_coord;
    app->host.coord_in_scene = app_cs2_coord_in_scene;
    app->host.player_route = app_cs2_player_route;
    app->host.npc_by_uid = app_cs2_npc_by_uid;
    app->host.widget_model_continuation = app_cs2_widget_model_continuation;
    app->host.widget_npc_head_continuation = app_cs2_widget_npc_head_continuation;
    app->host.widget_model_direct = app_cs2_widget_model_direct;
    app->host.widget_obj_icon_continuation = app_cs2_widget_obj_icon_continuation;
    app_tasks_scripts_bind_host(app);
    app->host.player_slot_by_name = app_cs2_player_slot_by_name;
    app->host.worldentity_config_name = app_cs2_worldentity_config_name;
    app->host.objs_on_coord = app_cs2_objs_on_coord;
    app->host.world_user = app;
    /*
     * State the starting gain once, so a backend is never left guessing at a
     * volume the game already has an opinion about -- the mixer's own buses
     * come up wide open, which is not what the client wants said on its behalf.
     *
     * Read from the option store rather than restating a default here: that is
     * what interface 116 shows, what the preferences file is diffed against,
     * and (RS_CS2Host_OptionDefault) what makes a fresh client boot muted. A
     * second opinion in this file is a client that is audibly one thing while
     * its settings panel says another.
     *
     * Setting the master pushes all three buses, each scaled by it, so this is
     * the whole boot state in one call. A saved volume lands a tick later, when
     * the boot task's preferences restore reaches the tick's snapshot.
     */
    RS_Audio_SetMasterVolume(
        &app->audio,
        (RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) *
             TORIRS_AUDIO_VOLUME_MAX +
         50) /
            100,
        &app->audio_out);
    /* Publish the boot canvas through the one setter so the host's viewport
     * copy starts out agreeing with the layout root. main.c may already have
     * moved the root (TORIRS_ROOT_SIZE, which must be applied before App_Init
     * because the open path lays out immediately); without this the host kept
     * its own 765x503 and VIEWPORT_GETEFFECTIVESIZE lied for the whole run. */
    App_SetCanvasSize(app, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    /* The skills tab reads levels and xp through STAT / STAT_BASE / STAT_XP,
     * which need somewhere to read them from. */
    RS_CS2Host_SetStats(&app->host, &app->stats);
    /* The friends and ignore panels read every row they draw through the
     * FRIEND_* / IGNORE_* opcodes, and clientscript 681 writes the chat filter
     * modes through CHAT_SETFILTER — the same three ints the IF1 privacy bar
     * cycles, handed over by pointer so there is only ever one copy. */
    RS_CS2Host_SetSocial(
        &app->host, &app->social, app->slots.chat_filter_mode, app->social.node_id);
    /* The chatbox at a cache revision is 500 text components the cache's own
     * scripts fill, and they read every line back through the CHAT_GETHISTORY*
     * opcodes. This is what those read. */
    RS_CS2Host_SetChat(&app->host, &app->chat);
    /* Every RS_Chat_AddMessage call -- clan chat and the logout line included,
     * neither of which reaches App_NotifyChatMessage -- stamps chat_message
     * onto the drive event ring through this (none under plugins=none). See
     * RS_Chat_SetEventSink. */
    if( app->drive_events )
        RS_Chat_SetEventSink(&app->chat, App_DriveEventSink(app));
    RS_CS2Host_SetBridge(&app->host, &app->bridge);
    /* Close the reactive loop: a varp update from the *server* flags a
     * var-transmit re-dispatch on the host, so interfaces react to value changes
     * and not only to unhide. See app_varp_server_update for why script-side
     * writes and varcs stay out of the transmit ring. ChangeFn remorphs
     * multilocs for both optimistic and server value changes. */
    VarPManager_SetChangeCallback(&app->varps, app_varp_change, app);
    VarPManager_SetServerUpdateCallback(&app->varps, app_varp_server_update, app);
    RS_PlayerStats_Init(&app->stats);
    RS_CS1Host_Init(&app->cs1_host, app->tree, app->provider, &app->invs, &app->varps, &app->stats);
    /* An IF1 inventory opcode on a group that is not mounted mounts it now
     * (dat2: the group is id >> 16, from resident interface data). dat1 keys
     * its packs by subtree root, and the opcode counts the component's own
     * container, open or not. */
    if( cfg->cache_kind != APP_CACHE_DAT1 )
    {
        app->cs1_host.mount_group = app_cs1_mount_group;
        app->cs1_host.mount_user = app;
    }

    /* Phase 5: frame state. */
    UITree_EmitBufferInit(&app->emit);
    UITree_HostInit(&app->ui_host);
    app->ui_host.user = app;
    app->ui_host.request = app_host_request;
    InvManager_SetChangeCallback(&app->invs, app_inv_ui_host_change, app);
    UIInteraction_Init(&app->interact);
    UIHoverText_Reset(&app->hover_text);
    app_debug_overlay_init(app);
    RedrawRequest_Raise(&app->redraw_request);

    /*
     * Client-behaviour era. Resolved unconditionally — an offline boot still
     * clicks locs, so it still needs an approach model.
     *
     * Precedence: manifest > env > revconfig `[features]` > derived from the
     * cache. The revconfig sits under the manifest and not over it because the
     * two answer different questions. `[features]` is a statement about the
     * REVISION, shared by every world that boots that profile; a manifest's
     * `[features:boot]` is a statement about one WORLD, and some of what it has
     * to say is not derivable from the cache at all — era=server_routed is a
     * property of the server, which a manifest can state over a cache whose
     * own profile would say osrs.
     */
    {
        struct RevConfigFeaturesItem const* rc_features = &app->revconfig_profile.features;
        char const* era_name = cfg->features_era;

        /*
         * What the scripts are told this client is. Precedence, most specific
         * first: TORIRS_CLIENTTYPE / TORIRS_ON_MOBILE, the manifest's
         * `[ui:boot]` (which a profile's `[override:ui:boot]` writes), the
         * revconfig `[features]`, then the platform: a phone is the mobile
         * client (7, on_mobile -- the pair the cache's own script 1972 reads
         * as the mobile layout), everything else the desktop enhanced one.
         * In a browser the page says which (PlatformWeb_MobileDevice), and an iOS
         * browser is Jagex's iOS client, 8.
         */
        {
#if defined(TORIRS_PLATFORM_ANDROID)
            int clienttype = 7;
            int on_mobile = 1;
#elif defined(TORIRS_PLATFORM_WEB)
            int const device = PlatformWeb_MobileDevice();
            int clienttype = device == 2 ? 8 : device == 1 ? 7 : 10;
            int on_mobile = device != 0;
#else
            int clienttype = 10;
            int on_mobile = 0;
#endif
            char const* env_clienttype = getenv("TORIRS_CLIENTTYPE");
            char const* env_on_mobile = getenv("TORIRS_ON_MOBILE");
            if( rc_features->clienttype >= 0 )
                clienttype = rc_features->clienttype;
            if( rc_features->on_mobile >= 0 )
                on_mobile = rc_features->on_mobile;
            if( cfg->clienttype > 0 )
                clienttype = cfg->clienttype;
            if( cfg->on_mobile )
                on_mobile = cfg->on_mobile > 0;
            if( env_clienttype && env_clienttype[0] )
                clienttype = atoi(env_clienttype);
            if( env_on_mobile && env_on_mobile[0] )
                on_mobile = atoi(env_on_mobile) != 0;
            app->host.vms->client_type = clienttype;
            app->host.vms->on_mobile = on_mobile;
            TORIRS_REPORT(
                "app: clientscript identity: clienttype %d, on_mobile %d\n", clienttype, on_mobile);
            /*
             * The touch UI/input policy, resolved HERE and not in the frame
             * loop.
             *
             * It is what core.capability("touch") answers, and the frame loop
             * runs after PluginHost_Start: a plugin asking at on_start -- the
             * only place a key declaration can be made -- was told false on
             * every lane, measured, and then told true at frame 60 where
             * nothing was listening. A statement about the BOOT belongs at
             * boot.
             *
             * It follows the client IDENTITY, not just the platform: a run
             * that has told the cache's scripts it is the mobile client
             * (clienttype 7, or on_mobile) is running the phone's interface,
             * and a `touch` capability that answered false there made every
             * rule written against that lane measure nothing.
             *
             * TORIRS_TOUCH_UI is read as a NUMBER and outranks all of it, so
             * `=0` can take a mobile-identity run back to the desktop popup;
             * as a presence test it could only ever turn the policy on, which
             * left no way to say no.
             */
            {
#if defined(TORIRS_PLATFORM_ANDROID)
                int const touch_platform = 1;
#else
                int const touch_platform = 0;
#endif
                DeviceCaps_SetTouchUi(&app->device_caps, DeviceCaps_TouchUiRule(
                    clienttype, on_mobile, touch_platform, torirs_env_touch_ui()));
                app->interact.touch_scroll = DeviceCaps_TouchUi(&app->device_caps);
            }
        }
        /* Who draws the mouseover line: on a cache whose own clientscripts
         * draw it for this identity, the native node stands down or both lines
         * paint. Unstated is the client. */
        if( !ToriRS_FeatureFacts_SetMouseoverText(&app->feature_facts, rc_features->mouseover_text) )
            TORIRS_ERR(
                "app: [features] mouseover_text must be client|cache, got '%s'\n",
                rc_features->mouseover_text);
        if( !era_name || !era_name[0] )
            era_name = getenv("TORIRS_FEATURES_ERA");
        if( !era_name || !era_name[0] )
        {
            era_name = rc_features->era;
            if( era_name[0] && !ToriRS_Features_ByName(era_name) )
                TORIRS_LOG(
                    "app: [features] era must be lostcity|osrs|server_routed|osrs1, got '%s'\n",
                    era_name);
        }
        struct ToriRS_FeatureTable const* era =
            era_name && era_name[0] ? ToriRS_Features_ByName(era_name) : NULL;
        if( era_name && era_name[0] && !era )
            TORIRS_ERR("app: unknown features era '%s', deriving from cache\n", era_name);
        /* Audio behaviour is era-dependent too: monophonic effects are a 2004
         * client property, not a general one. */
        if( !era )
            era = ToriRS_Features_ForCache(cfg->cache_game, cfg->cache_epoch, cfg->cache_revision);
        assert(era);

        /*
         * Per-item overrides on top of the era.
         *
         * The era getters hand back shared static singletons, so an override
         * has to be written into the app's own copy — otherwise one manifest
         * key would move the table every other boot in the process reads. This
         * is the copy app->features holds from here on; the singleton stays
         * the pristine statement of what the era is.
         */
        app->features = *era;
        /* The era is now known, so the two Attack options can take their boot
         * value; see app_attack_options_reset. */
        app_attack_options_reset(app);
        {
            char const* env = getenv("TORIRS_GROUND_CLICK_NEAREST");
            int model = -1;
            if( rc_features->ground_click_nearest[0] )
            {
                model = ToriRS_Features_NearestModelByName(rc_features->ground_click_nearest);
                if( model < 0 )
                    TORIRS_LOG(
                        "app: [features] ground_click_nearest must be "
                        "ring3|box10_rect|none, got '%s'\n",
                        rc_features->ground_click_nearest);
            }
            if( cfg->features_ground_click_nearest_set )
                model = cfg->features_ground_click_nearest;
            if( env && env[0] )
            {
                int from_env = ToriRS_Features_NearestModelByName(env);
                if( from_env < 0 )
                    TORIRS_LOG(
                        "app: TORIRS_GROUND_CLICK_NEAREST must be "
                        "ring3|box10_rect|none, got '%s'\n",
                        env);
                else
                    model = from_env;
            }
            if( model >= 0 )
                app->features.ground_click_nearest_model = model;
        }
        /*
         * The two permissive ground-click extensions. Every era table leaves
         * them off — the client is deob-exact unless a boot asks otherwise —
         * so this is the only place either can be turned on.
         */
        if( rc_features->ground_click_unbounded >= 0 )
            app->features.ground_click_nearest_unbounded =
                rc_features->ground_click_unbounded;
        if( rc_features->ground_click_offmap >= 0 )
            app->features.ground_click_offmap_nearest = rc_features->ground_click_offmap;
        if( cfg->features_ground_click_unbounded )
            app->features.ground_click_nearest_unbounded = 1;
        if( cfg->features_ground_click_offmap )
            app->features.ground_click_offmap_nearest = 1;
        {
            char const* env = getenv("TORIRS_GROUND_CLICK_UNBOUNDED");
            if( env && env[0] )
                app->features.ground_click_nearest_unbounded = env[0] != '0';
            env = getenv("TORIRS_GROUND_CLICK_OFFMAP");
            if( env && env[0] )
                app->features.ground_click_offmap_nearest = env[0] != '0';
        }
        if( rc_features->painter_draw_distance > 0 )
        {
            if( rc_features->painter_draw_distance < TORIRS_PAINTER_DRAW_DISTANCE_MIN ||
                rc_features->painter_draw_distance > TORIRS_PAINTER_DRAW_DISTANCE_MAX )
                TORIRS_LOG(
                    "app: [features] painter_draw_distance must be %d..%d, got %d\n",
                    TORIRS_PAINTER_DRAW_DISTANCE_MIN,
                    TORIRS_PAINTER_DRAW_DISTANCE_MAX,
                    rc_features->painter_draw_distance);
            else
                app->features.painter_draw_distance = rc_features->painter_draw_distance;
        }
        if( cfg->features_painter_draw_distance_set )
            app->features.painter_draw_distance = cfg->features_painter_draw_distance;
        if( rc_features->idle_logout_cycles > 0 )
        {
            if( rc_features->idle_logout_cycles > TORIRS_IDLE_LOGOUT_CYCLES_MAX )
                TORIRS_LOG(
                    "app: [features] idle_logout_cycles must be 1..%d, got %d\n",
                    TORIRS_IDLE_LOGOUT_CYCLES_MAX,
                    rc_features->idle_logout_cycles);
            else
                app->features.idle_logout_cycles = rc_features->idle_logout_cycles;
        }

        /*
         * The mover model, on top of the era.
         *
         * It needs an override where the other era fields do not, because
         * ToriRS_Features_ForCache decides the era from cache *lineage* and has
         * exactly one table for everything that is not dat2+oldschool -- so a
         * rev-377 or rev-634 boot lands on the lostcity table and inherits its
         * 2004 per-cycle mover. Those lanes are not reproducing the 2004
         * client, and `[features:boot] mover=frame` in their manifests is how
         * they say so. TORIRS_MOVER_MODEL is the same switch for an A/B without
         * editing a manifest.
         */
        {
            int model = -1;

            if( rc_features->mover[0] )
            {
                model = ToriRS_Features_MoverModelByName(rc_features->mover);
                if( model < 0 )
                    TORIRS_LOG(
                        "app: [features] mover must be cycle|frame, got '%s'\n",
                        rc_features->mover);
            }
            if( cfg->features_mover_model_set )
                model = cfg->features_mover_model;
            {
                char const* env = getenv("TORIRS_MOVER_MODEL");
                if( env && env[0] )
                {
                    int from_env = ToriRS_Features_MoverModelByName(env);
                    if( from_env < 0 )
                        TORIRS_ERR(
                            "app: unknown TORIRS_MOVER_MODEL '%s' "
                            "(cycle|frame)\n",
                            env);
                    else
                        model = from_env;
                }
            }
            if( model >= 0 )
                app->features.mover_model = model;
        }

        /* How a server REBUILD replaces the scene, on top of the era: the
         * manifest's `[features:boot] world_rebuild`, then the launch's
         * TORIRS_WORLD_REBUILD and the runs that must block whatever is said,
         * both inside App_WorldRebuildModeInit. */
        if( cfg->features_world_rebuild_model_set )
            app->features.world_rebuild_model = cfg->features_world_rebuild_model;
        App_WorldRebuildModeInit(app);

        if( torirs_env_net_debug() )
            TORIRS_LOG(
                "app: features era=%s ground_click_nearest=%s "
                "unbounded=%d offmap=%d painter_draw_distance=%d\n",
                app->features.name,
                ToriRS_Features_NearestModelName(app->features.ground_click_nearest_model),
                app->features.ground_click_nearest_unbounded,
                app->features.ground_click_offmap_nearest,
                ToriRS_Features_PainterDrawDistance(&app->features));
        RS_Audio_SetFeatures(&app->audio, &app->features);
        /* And the world sim: the actor mover is era-dependent too (rev-239
         * integrates movement per rendered frame, the 2004 client per 20ms
         * cycle -- enum ToriRS_MoverModel). Pointed at app->features
         * rather than the singleton so a manifest override reaches it, and set
         * after the overrides above for the same reason. */
        World_SetFeatures(app->world, &app->features);
        if( torirs_env_net_debug() )
            TORIRS_LOG(
                "app: world mover=%s\n",
                ToriRS_Features_MoverModelName(World_MoverModel(app->world)));

        /* Model lighting: era defaults for the two xrsps-vs-Client-TS
         * divergences, then [render:light] overrides, then push the regimes
         * into toridraw (compiled-in actor/scene profiles unless overridden). */
        ToriRS_FeatureFacts_ResolveLight(
            &app->feature_facts, &app->features,
            cfg->light_npc_type_ambient_contrast_set, cfg->light_npc_type_ambient_contrast,
            cfg->light_player_head_ambient_set, cfg->light_player_head_ambient);

        {
            struct ToriDraw_LightProfile actor = *ToriDraw_LightActorProfile();
            struct ToriDraw_LightProfile scene = *ToriDraw_LightSceneProfile();
            int actor_override = 0;
            int scene_override = 0;

            if( cfg->light_actor_ambient_set )
            {
                actor.ambient = cfg->light_actor_ambient;
                actor_override = 1;
            }
            if( cfg->light_actor_attenuation_set )
            {
                actor.attenuation = cfg->light_actor_attenuation;
                actor_override = 1;
            }
            if( cfg->light_actor_set )
            {
                actor.src_x = cfg->light_actor_x;
                actor.src_y = cfg->light_actor_y;
                actor.src_z = cfg->light_actor_z;
                actor_override = 1;
            }
            if( cfg->light_scene_ambient_set )
            {
                scene.ambient = cfg->light_scene_ambient;
                scene_override = 1;
            }
            if( cfg->light_scene_attenuation_set )
            {
                scene.attenuation = cfg->light_scene_attenuation;
                scene_override = 1;
            }
            if( cfg->light_scene_set )
            {
                scene.src_x = cfg->light_scene_x;
                scene.src_y = cfg->light_scene_y;
                scene.src_z = cfg->light_scene_z;
                scene_override = 1;
            }
            if( actor_override || scene_override )
                ToriDraw_LightSetProfiles(
                    actor_override ? &actor : NULL, scene_override ? &scene : NULL);
        }
        app->bridge.npc_light_uses_type_ambient_contrast =
            ToriRS_FeatureFacts_NpcTypeAmbientContrast(&app->feature_facts);
        app->bridge.player_head_light_ambient =
            ToriRS_FeatureFacts_PlayerHeadAmbient(&app->feature_facts);
    }

    /*
     * Phase 5b: the world map editor (opt-in, and mutually exclusive with a
     * GAME server in practice).
     *
     * Constructed before the networking phase below on purpose: an editor boot
     * states no `[net:boot]`, so that phase does not run at all and this is the
     * last thing built. The editor is the second writer of world state — the
     * first being the packet layer that is absent here — and it reaches the
     * world through the same seams that layer would.
     *
     * The session is a client of ToriRSMapEd, and the manifest picks the
     * deployment the same way [net:boot] picks the game server:
     * `server=embed` (default) hosts the server inside this process over
     * content_dir, `server=tcp` dials the torirsmaped daemon — which is what
     * enables the editor even without a content_dir of its own, since the
     * daemon owns the tree in that deployment.
     */
    if( MapEditorConfig_IsEditorBoot(&cfg->map_editor) )
    {
        struct EditorHost editor_host = { NULL, NULL };

        /* The world the editor makes content for (editor_alloc.h): the pack
         * revconfig this client revconfig names, by its own name. A labelled
         * revision's (osrs243, osrs1) client half is its cache; a world's
         * (torirs, torirs_extras) records go to its own folder. */
        Editor_AllocSetPackRevconfig(app->revconfig_profile.pack_revconfig);
        char editor_label[600];
        char editor_child_binary[1024];
        int editor_ok;

        /* Which world is served is the SERVER's to say (FACT_WORLD,
         * app_editor_world_from_server) whenever it is another process: a
         * TCP daemon, the child below, the web page's proxy. Only an
         * embedded server shares this process's tree, and only then is the
         * world found in it here. */
        if( cfg->map_editor.server == BOOTMANIFEST_EDITOR_SERVER_TCP )
        {
            char const* maped_host = cfg->map_editor.server_host && cfg->map_editor.server_host[0]
                                         ? cfg->map_editor.server_host
                                         : "localhost";
            snprintf(
                editor_label,
                sizeof(editor_label),
                "maped://%s:%d",
                maped_host,
                cfg->map_editor.server_port > 0 ? cfg->map_editor.server_port : TORIRSMAPED_DEFAULT_PORT);
            /* A client with a world is a VIEWER; `client=` joins a Client
             * another connection already started, so several processes can
             * share one selection. Dialled without waiting for HELLO (on the
             * web a page cannot wait inside C at all): the editor opens on
             * the frame the server answers (app_editor_child_poll), its
             * world taken from the server there. */
            Editor_HostMapEdSetWindow(1);
            if( !Editor_HostOpenMapEdDialBegin(&g_app_editor_child.host, maped_host, cfg->map_editor.server_port,
                    TORIRSMAPED_ROLE_VIEWER, (uint32_t)cfg->map_editor.client_id) )
            {
                TORIRS_ERR("app: cannot reach ToriRSMapEd at %s — the map editor is disabled this session\n",
                    editor_label);
                goto editor_skipped;
            }
            g_app_editor_child.daemon = 1;
            snprintf(g_app_editor_child.label, sizeof(g_app_editor_child.label), "%s", editor_label);
            g_app_editor_child.state = APP_EDITOR_CHILD_CONNECTING;
            g_app_editor_child.started_ms = LaunchSessions_MonotonicMs(NULL);
            goto editor_skipped;
        }
        else if( EditorServerChild_Wanted(editor_child_binary, sizeof(editor_child_binary)) )
        {
            /* The server as its own process (editor/editor_server_child.h):
             * started here, finished by app_editor_child_poll on the frame
             * it answers. The window does not wait for it. */
            if( !editor_child_binary[0] )
            {
                TORIRS_ERR("app: no torirsmaped beside this binary or in its object folder (build it: make -C src "
                           "torirsmaped with this build's PLATFORM_OBJ_BASE, or set TORIRS_MAPED_BINARY); the map "
                           "editor is disabled this session (TORIRS_MAPED_SERVER=embed runs one inside the editor, "
                           "without a session)\n");
                goto editor_skipped;
            }
            app_editor_reopen_last(app);
            Editor_HostMapEdSetWindow(1);
            /* Before the server starts: a swap's play account is its. */
            app_editor_restore_read_once();
            if( !EditorServerChild_Start(&g_app_editor_child.child, editor_child_binary,
                    cfg->map_editor.content_dir, cfg->map_editor.repo_root, app->revconfig_profile.pack_revconfig,
                    cfg->map_editor.read_only) )
            {
                app_editor_child_fall_back(app);
                goto editor_skipped;
            }
            g_app_editor_child.state = APP_EDITOR_CHILD_STARTING;
            g_app_editor_child.started_ms = LaunchSessions_MonotonicMs(NULL);
            TORIRS_REPORT("app: starting editor server (pid %d); the editor opens when it answers\n",
                g_app_editor_child.child.pid);
            goto editor_skipped;
        }
        else
        {
            char world_line[1400];

            /* Embedded: the tree is this process's. A world not made yet is
             * refused here, not edited into the tree or another world's
             * folders. */
            if( Editor_AllocWorldDescribe(cfg->map_editor.content_dir, world_line, sizeof(world_line))
                == EDITOR_ALLOC_WORLD_UNMADE )
            {
                TORIRS_ERR("app: %s -- the map editor is disabled this session\n", world_line);
                goto editor_skipped;
            }
            TORIRS_LOG("app: map editor %s\n", world_line);
            Editor_AllocSetActiveWorld(cfg->map_editor.content_dir);
            snprintf(editor_label, sizeof(editor_label), "%s (embedded ToriRSMapEd, no session)",
                cfg->map_editor.content_dir);
            /* TORIRS_MAPED_SERVER=embed (the unit tests' mode, and the web's):
             * the server in this process over the tree itself -- no session
             * folder, no game server at open. Its builds start through this
             * platform's spawner. */
            ToriRSMapEd_SetSpawner(LaunchSessions_SystemSpawner());
            editor_ok = Editor_HostOpenMapEdEmbed(&editor_host, cfg->map_editor.content_dir, cfg->map_editor.repo_root);
        }

        /* An unreachable daemon is a deployment state, not a build defect:
         * boot the client without the editor and say why, rather than booting
         * an editor whose every operation would fail one at a time. */
        if( !editor_ok )
        {
            TORIRS_ERR(
                "app: cannot reach ToriRSMapEd at %s — the map editor is disabled "
                "this session\n",
                editor_label);
            goto editor_skipped;
        }

        app_editor_boot_finish(app, &editor_host, editor_label);
    editor_skipped:;
    }

    /* Phase 6: networking (opt-in). The default RSA key is the rs245_2lc Lost
     * City pair (v0 tori_rs_init); TORIRS_RSA_EXP/MOD override it. */
    if( cfg->net.connect_target && cfg->net.connect_target[0] )
    {
        /* RSA key precedence: env > manifest (cfg) > built-in default pair. */
        char const* rsa_e = getenv("TORIRS_RSA_EXP");
        char const* rsa_n = getenv("TORIRS_RSA_MOD");
        if( !rsa_e )
            rsa_e = cfg->net.rsa_exp;
        if( !rsa_n )
            rsa_n = cfg->net.rsa_mod;
        if( !rsa_e )
            rsa_e = "81f390b2cf8ca7039ee507975951d5a0b15a87bf8b3f99c966834118c50fd94d";
        if( !rsa_n )
            rsa_n = "88c38748a58228f7261cdc340b5691d7d0975dee0ecdb717609e6bf971eb3fe723ef9d130e468"
                    "6813739768ad9472eb46d8bfcc042c1a5fcb05e931f632eea5d";

        /* The protocol revision app_wide_ids_settle picked (osrs243_<set> for
         * a wide-id cache). */
        char const* rev_name = app->net_rev_name;
        if( !rev_name || !rev_name[0] )
            rev_name = getenv("TORIRS_REV");
        struct GameProtoRevTable const* rev =
            rev_name && rev_name[0] ? GameProtoRev_ByName(rev_name) : GameProtoRev_RS254();
        if( !rev )
        {
            TORIRS_ERR("app: unknown protocol rev '%s', using rs254\n", rev_name);
            rev = GameProtoRev_RS254();
        }

        /* Manifest login params override the table defaults, but env still wins
         * (the lazy TORIRS_JAG_CRC parse in the rev getter already ran). */
        if( cfg->net.jag_crc_set && !getenv("TORIRS_JAG_CRC") )
            GameProtoRev_SetJagChecksums(rev, cfg->net.jag_crc);
#if !defined(TORIRS_PLATFORM_WEB)
        /* An on-demand boot can do better than any stated value: the cache and
         * the checksums come from the same server, in the same second, so they
         * cannot disagree. A manifest `jag_crc=` (or the env) is a deliberate
         * override and still wins -- that is the seam for pointing a client at
         * one server while claiming another's cache. */
        if( CacheMounts_ArmJagCrcFromOnDemand(
                &app->cache_mounts, cfg->net.jag_crc_set || getenv("TORIRS_JAG_CRC") != NULL) )
        {
            int32_t crc[9];
            /* The dial path refreshes these before every login attempt --
             * this read only primes the table for a client that never dials
             * (and keeps the failure loud when the endpoint is down). */
            if( PlatformXIO_Dat1OnDemandJagChecksums(app->frame_runner.px, crc) == 0 )
                GameProtoRev_SetJagChecksums(rev, crc);
            else
                TORIRS_ERR(
                    "app: could not read /crc from the cache server; login will be "
                    "refused as out of date\n");
        }
#endif
        if( cfg->net.client_version > 0 )
            GameProtoRev_SetClientVersion(rev, cfg->net.client_version);

        app->net = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(struct ToriRS_Network));
        assert(app->net);
        ToriRS_Network_Init(app->net, rev, rsa_e, rsa_n);
        /* The pack revconfig the login states with the revision's name: the
         * stem of [pack] revconfig, which app_wide_ids_settle checked, or the
         * none name for a cache no pack built. Stated either way: the server
         * compares it with its stamp's (login_osrs_block.h). */
        if( app->revconfig_profile.pack_revconfig[0] )
        {
            char pack_name[RSCACHE_PACKSTAMP_NAME_MAX];
            int stem = RSCache_PackStampNameOf(
                app->revconfig_profile.pack_revconfig, pack_name, sizeof(pack_name));

            /* app_wide_ids_settle refused a name with no stem. */
            assert(stem);
            (void)stem;
            ToriRS_Network_SetPackRevconfig(app->net, pack_name);
        }
        else
            ToriRS_Network_SetPackRevconfig(app->net, OSRS_LOGIN_PACK_NONE);
        ToriRS_Network_Enable(app->net);
#if !defined(TORIRS_PLATFORM_WEB)
        /* A jag-era world's maps arrive on this connection (LostCity 225):
         * the network hands them to the cache source as they come. */
        if( PlatformXIO_Dat1JagActive(app->frame_runner.px) )
            ToriRS_Network_SetMapDataSink(app->net, app_map_data_sink, app);
#endif
        /* IF1 button clicks now notify the server (reference IF_BUTTON /
         * RESUME_PAUSEBUTTON). */
        app->button_sink.user = app;
        app->button_sink.if_button = app_send_if_button;
        app->button_sink.resume_pausebutton = app_send_resume_pausebutton;
        app->button_sink.close_modal = app_send_close_modal;
        /*
         * Dialling is NOT done here.
         *
         * Dialling in App_Init would open the socket before a single frame had been
         * drawn, leaving no room for a login screen: by the time anything could be
         * shown, the handshake would already have happened.
         *
         * The connect happens on submit (app_title_submit), which is the
         * one path a clicked Login, a pressed Enter and an autologin all take.
         * A profile with no title screen still connects without one: see
         * app_title_tick's autologin branch.
         *
         * Credentials are kept for that submit rather than passed here, with no
         * "guest" default: absent credentials mean an interactive login form, which
         * is the point.
         */
        RS_TitleSession_SetCredentials(
            &app->title_session, cfg->net.connect_user, cfg->net.connect_pass);
        if( cfg->net.connect_resume && cfg->net.connect_resume[0] )
        {
            int32_t seed[4];
            int local_index = -1;

            /* The title screen is told only once the LINK has taken the token.
             * A revision with no seed reconnect turns it down, and a title
             * that went on to hold a "reconnecting" bar over what is really a
             * passwordless GAMELOGIN would sit there until the player gave up
             * on it. */
            if( !app_session_resume_parse(cfg->net.connect_resume, seed, &local_index) )
                TORIRS_ERR("net: --resume '%s' is not a resume token; logging in afresh\n",
                           cfg->net.connect_resume);
            else if( ToriRS_Network_ArmResume(app->net, seed, local_index) )
                RS_TitleSession_ArmResume(&app->title_session);
        }
        RS_TitleSession_SetConnectTarget(&app->title_session, cfg->net.connect_target);
        RS_TitleAccounts_Init(&app->accounts, cfg->net.connect_oauth, RS_Accounts_Path());
    }
}

int
App_UiLogic(struct App const* app)
{
    assert(app);
    if( app->cfg.ui_logic == APP_UI_LOGIC_CS1 || app->cfg.ui_logic == APP_UI_LOGIC_CS2 )
        return app->cfg.ui_logic;
    /* DEFAULT: derive from cache format (bit-identical to the legacy keying). */
    return app->cfg.cache_kind == APP_CACHE_DAT1 ? APP_UI_LOGIC_CS1 : APP_UI_LOGIC_CS2;
}

/*
 * Write out a settings change that has not reached its settle window yet.
 *
 * Quitting is exactly when that happens: the player turns the music down and
 * closes the client, and the tick that would have queued the save never comes.
 *
 * Stepped here against a private IO rather than handed to the App's runner:
 * that queue may hold tasks parked on state a shutting-down client will never
 * produce, so draining it could return with the save still queued. One task
 * against one IO list terminates on both backends — the platform answers a
 * client-file item inline in Process.
 */
static void
app_prefs_flush(struct App* app)
{
    struct ToriRS_Task* task;
    struct ToriRS_IOBatch* io;
    int guard = 0;

    if( !RS_Prefs_File(&app->prefs) )
        return;
    if( !RS_SaveDebounce_Take(&app->prefs_save, RS_Prefs_CaptureFromHost(&app->prefs, &app->host)) )
        return; /* everything the player chose is already on disk */

    /* Run by hand, outside any queue: the io context names the task so its
     * "slot 0" is its own item, as the queue would have done. */
    io = ToriRS_IOBatch_New();
    task = CreateTask_PrefsSave(&app->prefs, RS_Prefs_File(&app->prefs));
    io->task = task;
    while( task_run(task, io) == PT_YIELDED && guard++ < 8 )
        Platform_IO_Process(app->frame_runner.px, io);
    task_free(task);
    ToriRS_IOBatch_Free(io);
}

void
App_Shutdown(struct App* app)
{
    assert(app);
    /* A background rebuild still out ends FIRST, while the World, the scene
     * and the provider it holds are all alive: its end writes the World's
     * window and frees its staging scene's elements from the scene
     * (td_scene_clear_pool read a freed scene when it ran later;
     * tools/exit_mid_rebuild.sh exits inside every phase of a job). */
    App_WorldJobCancel(app, "shutdown");
    App_PendingTrace(app, "at exit");
    app_tick_trace();
    app_prefs_flush(app);
    /* Before the editor and the plugins go: a save they detached reads them. */
    App_TaskDetachedFinish(app);
    app_render_skip_shutdown(app);
    app_loading_box_free(app);
    app_title_flames_stop(app); /* an exit from the title screen leaves them running */
    /* The quest driver's Lua thread (host state; buffers in PLUGINS, NET) goes before the host. */
    PluginDrive_Shutdown();
    /* Plugins first: on_stop callbacks may still read world state and the
     * config store, and both are torn down below. */
    PluginHost_Free(app->plugins);
    app->plugins = NULL;
    if( app->map_editor )
    {
        struct Editor* const session = app->map_editor->session;
        /* Releases the content-tree lock. Unsaved edits are NOT written here:
         * a save is something the user asks for, and silently flushing on exit
         * would put edits on disk that were abandoned on purpose. */
        if( Editor_DocHasUnsaved(&session->doc) )
            TORIRS_LOG("app: map editor closing with unsaved edits\n");
        Editor_HostMapEdSetBlockReport(NULL, NULL);
        app_map_editor_shutdown(app);
        Editor_Close(session);
        app_map_editor_app_close(app);
    }
    /* The editor server's process, when the editor started one: after the
     * session said BYE. */
    app_editor_child_stop();
    if( app->net )
    {
        ToriRS_Network_Free(app->net);
        ToriMem_Free(ToriMem_Process(), app->net);
        app->net = NULL;
    }
    UITree_EmitBufferFree(&app->emit);
    RS_WorldMapRender_Free(RS_WorldMapSurface_TakeRender(&app->worldmap));
    /* Before the host, which points at it. */
    RS_Chat_Free(&app->chat);
    /* The scripted-projectile curves' VM runs on the host's runtime. */
    CS2VM2_Release(app->curve_vm);
    app->curve_vm = NULL;
    RS_CS2Host_Free(&app->host);
    painter_buffer_free(app->painter_buffer);
    app->painter_buffer = NULL;
    RS_Audio_Shutdown(&app->audio);
    /* The bed holds borrowed pointers into this table, so it has to outlive the
     * audio layer's teardown. */
    RS_Soundscapes_Free(&app->soundscapes);
    RS_Healthbars_Free(&app->healthbars);
    /* Loaded at boot (Task_Dat2HitsplatLoad) and never freed until the exit
     * walk named its tables. */
    RS_Hitsplats_Free(&app->hitsplats);
    RS_EntitySync_Free(&app->esync);
    /* While the scene is alive: an outline strategy holds scene elements. */
    WevFlat_Free(&app->wev_flat, app->scene);
    /* Frees any owned (non-root) views, builders first; the root slot only
     * borrows the pair freed just below. */
    WorldBuilder_FreeViews(&app->worldviews);
    WevConfigTable_Free(&app->wev_configs);
    WorldBuilder_Free(app->world_builder);
    World_Free(app->world);
    VarPManager_Free(&app->varps);
    VarCManager_Free(&app->varcs);
    LootStore_Free(&app->loot);
    InvManager_Free(&app->invs);
    UITree_Free(app->tree);
    if( UITreeBuilder_Active(&app->builder) )
        UITreeBuilder_Free(&app->builder);
    UITreeSceneBridge_Free(&app->bridge);
    TorirsModelInstCache_Free(&app->model_inst_cache);
    if( app->chrome_compositor )
        ToriPlatform_Renderer_Soft3D_Free(ChromeCompositor_Soft(app->chrome_compositor));
    ChromeCompositor_Free(app->chrome_compositor);
    app->chrome_compositor = NULL;
    if( app->plugin_win )
        App_ReportChromeUsage("plugin_window", &app->plugin_win->ui);
    /* The window's sync shadow, if it was ever shown (ToriRSChromeSync_Init). */
    if( app->plugin_win )
        ToriRSChromeSync_Free(&app->plugin_win->sync);
    PluginPanel_Free(app->plugin_win);
    app->plugin_win = NULL;
    ToriPlatform_Renderer_Soft3D_Free(app->soft);
    ToriDraw_SceneFree(app->scene);
    /* The scene freed the last of the worlds' models (and its graveyard). */
    /* While the provider still holds the scripts the store serializes. */
    app_cs2jit_flush(app);
    app_cs2jit_report(app);
    /* The provider borrows the cache; it is freed after the queues below. */
    if( app->provider )
        CacheProvider_ClientScriptStatsReport(app->provider, "exit");
    CacheMounts_CloseBuildCaches(&app->cache_mounts);
    Platform_IO_Free(app->frame_runner.px);
    CacheMounts_CloseDisks(&app->cache_mounts);
    /* Before the queues: a queue frees its tasks without ending their joins,
     * and a loader freed with it must not end the table's either. */
    Assets_Close(app->assets);
    /* While the queue of a task one waits for is still there. */
    RS_Pending_FreeAll(app->pending);
    app_background_runner_free(app);
    ToriRS_TaskQueue_Free(app->packet_runner.queue);
    ToriRS_IOBatch_Free(app->packet_runner.io);
    ToriRS_TaskQueue_Free(app->frame_runner.queue);
    ToriRS_IOBatch_Free(app->frame_runner.io);
    /* After the queues: every client closed its conversation in its free.
     * A session that used a worker thread, or asked for one and was given
     * none, says what it did (a frame-locked run never asks, so its log is
     * unchanged); TORIRS_TASKWORKER_COUNTS asks for the line always. */
    {
        struct TaskWorker_Stats const* st = TaskWorker_ServiceStats(app->workers);

        /* Telemetry's taskworker source: on by default, said when the
         * worker was used; at a level (alias TORIRS_TASKWORKER_COUNTS)
         * always. */
        if( TORI_TELEM_ON(TASKWORKER) &&
            (st->opens_thread > 0 || st->lost > 0 || st->no_worker ||
             ToriTelemetry_Level(TORI_TELEM_SRC_TASKWORKER) > 0) )
            TaskWorker_ServicePrintStats(app->workers);
    }
    if( TORI_TELEM_ON(TASKWORKER) )
    {
        struct CoopBridgeStats const st = CoopBridge_Stats(app->coop);

        if( st.worker > 0 || ToriTelemetry_Level(TORI_TELEM_SRC_TASKWORKER) > 0 )
            fprintf(stderr,
                "coop: %d sealed task(s) here, %d on the worker, %d run again; %d urgent message(s); %d ask(s) for "
                "%d key(s), %d archive(s) read\n",
                st.here, st.worker, st.run_again, st.urgent_sent, st.asks, st.keys, st.reads);
    }
    CoopBridge_Free(app->coop);
    app->coop = NULL;
    CacheLibrary_Free(app->library);
    app->library = NULL;
    TaskWorker_ServiceFree(app->workers);
    app->workers = NULL;
    ToriPlatform_WorkerThread_Free(app->worker_thread);
    app->worker_thread = NULL;
    /* The queues are gone, so no packet task is left to finish. */
    GameProtoExec_TaskPoolFree();
    /* No packet is decoded after this: the codecs' pools made on first use. */
    ProtoAdapt_FreePools();
    /* No texture is loaded after this: the generators' shared tables. */
    ProcTexGenerator_Shutdown();
    /* Scratch kept by the frame and by the varp remorph, made on first use. */
    app_world_frame_free();
    app_loc_varp_index_free();
    app_plugin_bridge_free();
    /* After the queues and the host: a queued CS2 task counted itself in
     * drive_events->cs2_pending, and a plugin's on_stop could still touch
     * its geometry, highlights or wells. */
    ToriMem_Free(ToriMem_Plugins(), app->drive_events);
    app->drive_events = NULL;
    ToriMem_Free(ToriMem_Plugins(), app->plugin_geometry);
    app->plugin_geometry = NULL;
    ToriMem_Free(ToriMem_Plugins(), app->resolved_highlights);
    app->resolved_highlights = NULL;
    ToriMem_Free(ToriMem_Plugins(), app->tile_marks);
    app->tile_marks = NULL;
    ToriMem_Free(ToriMem_Plugins(), app->panel_wells);
    app->panel_wells = NULL;
    App_PendingFree(app);
    App_AssetsFree(app);
    RS_ClientScriptQueue_Free(&app->pending_clientscripts);
    World_CurveTablesFree(&app->curve_tables);
    ToriMem_Free(ToriMem_Scene(), app->wev_actor_footprints);
    /* After the queues. A parked entity-info task borrows the scratch and
     * hands it back from its _Free, so releasing it any earlier would leave that
     * _Free freeing a pointer this call already returned to the allocator. */
    Task_EntityInfoScratchFree(app);
    /* After the queues too: a parked preload task reads both tables. They
     * were never freed, which the exit walk named (rs_login_replies.c,
     * rs_preload.c). */
    RS_Preload_Free(&app->preload);
    RS_LoginReplies_Free(&app->login_replies);
    UIIfModels_Free(&app->if_models);
    app_entity_spotanims_free(app);
    app_tasks_ground_free(app);
    /* All three of these were leaked. Only the hide array was freed, and its
     * two siblings -- plus every string the text store strdup'd -- were not.
     * They have owners now. */
    UIIfIntStore_Free(&app->if_hides);
    UIIfIntStore_Free(&app->if_colours);
    UIIfTextStore_Free(&app->if_texts);
    /* The IF_SETEVENTS store was never released here; it had no owner to ask.
     * It does now, so it is freed with the rest of the if_* tables. */
    UIIfEventTable_Free(&app->if_events);
    RevConfigRefs_Free(&app->revconfig_refs);
    UITree_RoleTableFree(&app->ui_roles);
    app_debug_overlay_free(app);
    /* After every queue: a pack task still queued at exit was freed with its
     * queue, and nothing reads the cache any more. */
    CS2JitCache_Free(app->cs2jit);
    app->cs2jit = NULL;
}

