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
#include "platform/platform_window.h"
#include "platform/platform_worker_thread.h"
#include "coop/bridge/coop_bridge.h"
#include "library/cache_library.h"

#if defined(TORIRS_PLATFORM_WEB)
#include "ui/torirs_chrome_exec_web.h"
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
    RS_LoginReplies_Init(&app->title_profile.login_replies);
    RS_LoginReplies_LoadSources(
        &app->title_profile.login_replies,
        app->cfg.revconfig_ui_ini,
        app->cfg.revconfig_cache_ini,
        app->cfg.revconfig_inline_ini);
    /* And the loading screen's own work list, from the same three sources.
     * What this revision fetches before it can show a title, in its order,
     * with the percentage and the sentence each step carries. */
    RS_Preload_Init(&app->title_profile.preload);
    RS_Preload_LoadSources(
        &app->title_profile.preload,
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
        app->plugin_boot.none = cfg->plugins == APP_PLUGINS_NONE;
        if( plugins_env )
            app->plugin_boot.none = strcmp(plugins_env, "none") == 0;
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
    Platform_IO_InitCacheRevision(app->frame_runner.px, app->revisions.cache);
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
    /* The world stream says what is shown (app/app_world_stream.c). */
    ToriDraw_SceneSetZonesTold(app->scene, true);
    /* Once each, not once a frame: the outline/shadow LRU inside a renderer is
     * only worth having if it survives the frame that filled it. */
    app->soft = ToriPlatform_Renderer_Soft3D_New();
    /* Only the plugin window's prims are ever merged or drawn to a surface:
     * with plugins none there is nothing for it to do (app_chrome.c). */
    if( !app->plugin_boot.none )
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
    WevConfigTable_Init(&app->hulls.configs);
    WevFlat_Init(&app->hulls.flat, WevFlat_OpsByName(torirs_env_wev_flat()));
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
    RS_TileHighlightWatch_Reset(&app->script_watch.tile_highlight);
    RS_MouseoverReport_Reset(&app->script_watch.mouseover);
    app->ground_items.dirty.count = 0;
    app->ground_items.dirty.refresh_all = 0;
    RS_GroundItemsSettings_Reset(&app->ground_items.settings);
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
        if( plugins_env && !app->plugin_boot.none )
            want_plugins = atoi(plugins_env) != 0;
        if( compat || app->plugin_boot.none )
            want_plugins = 0;
        PluginBootConfig_SetUserPlugins(&app->plugin_boot, want_plugins);
        if( !app->plugin_boot.none )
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
        else if( app->plugin_boot.none )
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
    ToriRS_AudioQueue_Reset(&app->sound.out);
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
    app->chat_ui.source.line_at = app_chat_line_at;
    app->chat_ui.source.user = app;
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
        &app->sound.out);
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

    /* The client-behaviour era, its overrides and the model lighting
     * (app/app_features.c). Unconditional: an offline boot clicks locs too. */
    app_features_init(app, cfg);

    /*
     * Phase 5b: the world map editor (opt-in, and mutually exclusive with a
     * GAME server in practice).
     *
     * Constructed before the networking phase below on purpose: an editor boot
     * states no `[net:boot]`, so that phase does not run at all and this is the
     * last thing built. The editor is the second writer of world state — the
     * first being the packet layer that is absent here — and it reaches the
     * world through the same seams that layer would.
     */
    app_editor_session_boot(app, cfg);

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
        char const* rev_name = app->revisions.net_name;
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
    if( !RS_SaveDebounce_Take(&app->prefs.save, RS_Prefs_CaptureFromHost(&app->prefs, &app->host)) )
        return; /* everything the player chose is already on disk */

    /* Run by hand, outside any queue: the io context names the task so its
     * "slot 0" is its own item, as the queue would have done. */
    io = ToriRS_IOBatch_New();
    task = CreateTask_PrefsSave(&app->prefs, RS_Prefs_File(&app->prefs));
    io->task = task;
    while( task_step(task, io) != TORIRS_STEP_DONE && guard++ < 8 )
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
    App_WorldStreamLeave(app);
    App_WorldHeldDrop(app);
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
    CS2VM2_Release(app->curves.vm);
    app->curves.vm = NULL;
    RS_CS2Host_Free(&app->host);
    painter_buffer_free(app->painter_buffer);
    app->painter_buffer = NULL;
    RS_Audio_Shutdown(&app->audio);
    /* The bed holds borrowed pointers into this table, so it has to outlive the
     * audio layer's teardown. */
    RS_Soundscapes_Free(&app->sound.soundscapes);
    RS_Healthbars_Free(&app->overheads.healthbars);
    /* Loaded at boot (Task_Dat2HitsplatLoad) and never freed until the exit
     * walk named its tables. */
    RS_Hitsplats_Free(&app->overheads.hitsplats);
    RS_EntitySync_Free(&app->esync);
    /* While the scene is alive: an outline strategy holds scene elements. */
    WevFlat_Free(&app->hulls.flat, app->scene);
    /* Frees any owned (non-root) views, builders first; the root slot only
     * borrows the pair freed just below. */
    WorldBuilder_FreeViews(&app->worldviews);
    WevConfigTable_Free(&app->hulls.configs);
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
    /* The scene freed the last of the worlds' models. */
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
    /* Telemetry's worker source: said when the worker was used (a frame-locked
     * run never uses it, so its log is unchanged); at a level (alias
     * TORIRS_WORKER_COUNTS) always. */
    if( TORI_TELEM_ON(WORKER) )
    {
        struct CoopBridgeStats const st = CoopBridge_Stats(app->coop);

        if( st.worker > 0 || ToriTelemetry_Level(TORI_TELEM_SRC_WORKER) > 0 )
            fprintf(stderr,
                "coop: %d sealed task(s) here, %d on the worker, %d run again; %d urgent message(s); %d ask(s) for "
                "%d key(s), %d archive(s) read\n",
                st.here, st.worker, st.run_again, st.urgent_sent, st.asks, st.keys, st.reads);
    }
    CoopBridge_Free(app->coop);
    app->coop = NULL;
    CacheLibrary_Free(app->library);
    app->library = NULL;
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
    World_CurveTablesFree(&app->curves.tables);
    ToriMem_Free(ToriMem_Scene(), app->hulls.footprints);
    /* After the queues. A parked entity-info task borrows the scratch and
     * hands it back from its _Free, so releasing it any earlier would leave that
     * _Free freeing a pointer this call already returned to the allocator. */
    Task_EntityInfoScratchFree(app);
    /* After the queues too: a parked preload task reads both tables. They
     * were never freed, which the exit walk named (rs_login_replies.c,
     * rs_preload.c). */
    RS_Preload_Free(&app->title_profile.preload);
    RS_LoginReplies_Free(&app->title_profile.login_replies);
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

