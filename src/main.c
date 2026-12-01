#include "main/main_internal.h"

struct MainHost main_host = {
    .cfg = {
        .cache_dir = NULL, /* resolved from cache_kind below */
        .config_dir = CONFIG_DIR,
        .script_dir = SCRIPT_DIR,
        .viewer = { .interface_id = INTERFACE_ID_UNSET },
        .cache_kind = APP_CACHE_DAT1,
        /* -1 = no manifest spawn; app_world_load_begin falls back to the client default. */
        .spawn_x = -1,
        .spawn_z = -1,
    },
    .pacing = {
        .uncapped = 0,
#if defined(TORIRS_PLATFORM_WEB)
        .paced_mode = -1,
        .paced_value = -1,
        .prev_paced_mode = -1,
#endif
    },
    .harness = {
        .sim_pixels = NULL,
        .sim_pixel_count = 0,
        .sim_sound_id = -1,
        .sim_song_id = -1,
        .sim_jingle_id = -1,
        .sim_sound_loops = 1,
        .sim_openmain = -1,
        .sim_openside = -1,
        .sim_openchat = -1,
    },
};

/**
 * The touch layer's "is this point a window rather than the world?".
 *
 * The plugin panel and the developer chrome are drawn INSIDE the world's
 * rectangle, so the viewport test alone calls a finger landing on one a camera
 * drag -- which the camera then refuses, because its own gate asks this same
 * question. A drag on the panel's scrollbar drove nothing at all.
 */
static int
touch_overlay_owns_point(
    void* user,
    int x,
    int y)
{
    return App_PointerOwnedByUi((struct App*)user, x, y);
}





/* ---- memory growth, named ------------------------------------------------
 *
 * The two ways memory grows that a crash report has to name. ToriMem's big
 * blocks (the first from a site, and a site's second: churn) and trspk's
 * paged buffers passing another TRSPK_VBO_REPORT_PAGES. On the web each goes
 * into the page's black box, which adds the wasm stack of the call
 * (src/web/torirs_telemetry.js: big_block, cpu_storage); natively ToriMem
 * prints its own lines and a storage step prints under TORIRS_MEM_STATS.
 * Both are called inside an allocation: nothing here allocates.
 */
static void
main_json_text(
    char* out,
    size_t cap,
    char const* text)
{
    size_t n = 0;
    assert(out);
    assert(cap > 0);
    for( ; text && *text && n + 1 < cap; text++ )
        out[n++] = (*text == '"' || *text == '\\' || (unsigned char)*text < 0x20) ? '_' : *text;
    out[n] = '\0';
}

static void
main_big_block_seen(
    char const* group,
    size_t bytes,
    char const* site,
    int churn)
{
    char g[160];
    char where[200];
    main_json_text(g, sizeof(g), group);
    main_json_text(where, sizeof(where), site);
    ToriPlatformWeb_Telemetry(
        "big_block",
        "{\"group\":\"%s\",\"bytes\":%llu,\"site\":\"%s\",\"churn\":%d}",
        g,
        (unsigned long long)bytes,
        where,
        churn);
}

static void
main_storage_grew(
    char const* label,
    enum TRSPK_VertexFormat format,
    uint32_t pages,
    size_t bytes)
{
    static int print = -1;
    if( print < 0 )
        print = getenv("TORIRS_MEM_STATS") != NULL;
    if( print )
        fprintf(
            stderr,
            "trspk: %s holds %u pages, %.1f MB\n",
            label,
            pages,
            (double)bytes / (1024.0 * 1024.0));
    ToriPlatformWeb_Telemetry(
        "cpu_storage",
        "{\"label\":\"%s\",\"format\":%d,\"pages\":%u,\"bytes\":%llu}",
        label,
        (int)format,
        pages,
        (unsigned long long)bytes);
}

#if defined(_WIN32)
/* TORIRS_STDERR_UNBUFFERED on Windows (see the setvbuf in main): the buffered
 * diagnostics leave before the default action of an abort or a crash runs. */
static void
main_stderr_flush_on_signal(int sig)
{
    fflush(stderr);
    /* Back to the default and return: abort() goes on to end the process, and
     * a faulting instruction faults again with no handler, as it would have. */
    signal(sig, SIG_DFL);
}
#endif

int
main(
    int argc,
    char** argv)
{
    struct MainHost* host = &main_host;
    static char derived_cache_ini[512];
    static struct BootManifest boot_manifest; /* must outlive app: cfg points into it */
    char* manifest_argv[BOOTMANIFEST_CLIENT_ARG_MAX];
    struct MainArgState arg_state = {
        .write_bmp = 0,
        .use_opengl3 = TORIRS_GPU_DEFAULT,
        .use_d3d9 = TORIRS_D3D9_DEFAULT,
        .d3d9_zbuffer = 0,
        .gl3_zbuffer = 0,
        .use_gles2 = 0,
        .gles2_zbuffer = 0,
        .gles2_dualcore = 0,
        .use_webgl2 = 0,
        .webgl2_zbuffer = 0,
        .use_webgl1 = 0,
        .webgl1_zbuffer = 0,
        .use_gles3 = 0,
        .gles3_zbuffer = 0,
        .soft3d_zbuffer = 0,
        .soft3d_rszbuffer = 0,
        .renderer_flag = 0,
    };
    int argi;
    int i;
    int preview_width = 0;
    int preview_height = 0;

    /*
     * Buffer the diagnostic stream, and flush it once per frame (see
     * MainFrame_Step).
     *
     * stderr is unbuffered by definition, and on Windows one write costs about
     * 6 ms whether it goes to a console or to a redirected file — the cost is
     * per write, not per byte. That is not a logging annoyance, it is the
     * single largest source of frame stutter this client has: the embedded
     * server runs on this thread, and one first-time content complaint per
     * varp turned a swing that touches thirty of them into a 117 ms tick. Each
     * of those reports is worth printing exactly once; none is worth a dropped
     * frame.
     *
     * Buffering turns nine writes in a tick into one, and the flush is parked
     * after the frame's work timer closes, so on a capped run it is paid out of
     * the pacing slack rather than the 20 ms budget. The exposure is the same
     * one every buffered log has — a hard crash can lose up to a frame of
     * output — which is why the flush is per frame rather than per exit.
     * TORIRS_STDERR_UNBUFFERED=1 restores the old behaviour when debugging a
     * crash is worth more than the frame time.
     *
     * Except on Windows, where an unbuffered stream is one write PER BYTE:
     * MinGW's printf (the ANSI stdio this tree is compiled with) hands an
     * unbuffered stream its output a character at a time. Measured on Windows
     * 11 with the queue-contract trace on (about 240 lines a second): 144,000
     * one-byte writes a second, 31% of a core in the kernel, against 4% with
     * the buffer. There the flag keeps the buffer and the per-frame flush and
     * adds a flush on abort and on a crash, which is what it is for: the last
     * words before a failure reach the log.
     */
    {
        char const* raw = getenv("TORIRS_STDERR_UNBUFFERED");
        int const unbuffered = raw && raw[0] && raw[0] != '0';

#if defined(_WIN32)
        setvbuf(stderr, NULL, _IOFBF, 65536);
        if( unbuffered )
        {
            signal(SIGABRT, main_stderr_flush_on_signal);
            signal(SIGSEGV, main_stderr_flush_on_signal);
        }
#else
        if( !unbuffered )
            setvbuf(stderr, NULL, _IOFBF, 65536);
#endif
    }

    /* Before anything allocates: the arena mode and site tracking fix every
     * block's layout (src/mem/torirs_mem.h). */
    ToriMem_Init();
    /* Every library this client links allocates from its own lib:* group.
     * rscache and toridraw trade memory with the host and with each other:
     * host code that frees their output names their group, and decoded
     * arrays the cache keeps are adopted into ASSET where they are taken
     * (src/mem/torirs_mem_libs.h). Install all of them or none. */
    ToriMem_InstallRSCache();
    ToriMem_InstallToriDraw();
    ToriMem_InstallHMap();
    ToriMem_InstallRSProt();
    ToriMem_InstallBZip();
    ToriMem_InstallTRSPK();
    ToriMem_SetBigBlockHook(main_big_block_seen);
    TRSPK_SetStorageHook(main_storage_grew);

    ToriRS_ExecutorConfig_Init(&host->executor_cfg);

#if MAIN_LAUNCH_SERVICE
    char const* launch_manifest_path = NULL;
#endif
    /* Pre-scan for --manifest so its values seed cfg before the flag loop;
     * explicit CLI flags below then override (precedence CLI > manifest). */
    host->editor_launch.window_from_cli = 0;
    host->editor_launch.window_placed = 0;
    host->editor_launch.window_x = 0;
    host->editor_launch.window_y = 0;
    for( argi = 1; argi < argc; argi++ )
    {
        if( strcmp(argv[argi], "--manifest") == 0 && argi + 1 < argc )
        {
#if MAIN_LAUNCH_SERVICE
            launch_manifest_path = argv[argi + 1];
#endif
            if( BootManifest_LoadFile(&boot_manifest, argv[argi + 1]) != 0 )
                return 1;
            BootManifest_ApplyToConfig(&boot_manifest, &host->cfg);
            BootManifest_ApplyToExecutorConfig(&boot_manifest, &host->executor_cfg);
#if defined(TORIRS_PLATFORM_WEB)
            /* This host's sockets are WebSockets (emscripten maps connect() to
             * ws://host:port), so the manifest's tcp host:port is the wrong
             * endpoint whenever the server keeps its WebSocket somewhere else —
             * LostCity serves the game on 43594/tcp and upgrades / on its web
             * port. Still before the flag loop, so --connect/--port win. */
            BootManifest_ApplyWebEndpoint(&boot_manifest, &host->cfg);
#endif
            break;
        }
        if( MainArgs_TakesValue(argv[argi]) && argi + 1 < argc )
            argi++;
    }
#if MAIN_LAUNCH_SERVICE
    /* Raid seam37: the embedded IO server's launch service (above
     * MainFrame_Step). Created at boot, idle until a launch item comes. */
    MainLaunch_Init(argv[0], launch_manifest_path);
#endif
#if MAIN_MACOS_DIALOGS
    /* The executor's folder chooser (files/pick_folder) is AppKit's. */
    PlatformX_IO_SetFolderPicker(PlatformMacDialog_PickFolder);
#endif

    for( i = 0; i < boot_manifest.client_arg_count; i++ )
        manifest_argv[i] = boot_manifest.client_args[i];
    if( !MainArgs_ParseLayer(host, 
            boot_manifest.client_arg_count, manifest_argv, 0, 1, argv[0], &arg_state) )
        return 1;
    if( !MainArgs_ParseLayer(host, argc, argv, 1, 0, argv[0], &arg_state) )
        return 1;
    if( !MainArgs_SettleEditorView(host, &boot_manifest) )
        return 1;
    if( !host->rsprox_replay.path && getenv("TORIRS_RSPROX_REPLAY") && getenv("TORIRS_RSPROX_REPLAY")[0] )
        host->rsprox_replay.path = getenv("TORIRS_RSPROX_REPLAY");
    if( !host->rsprox_replay.at && getenv("TORIRS_REPLAY_AT") && getenv("TORIRS_REPLAY_AT")[0] )
        host->rsprox_replay.at = getenv("TORIRS_REPLAY_AT");
    if( getenv("TORIRS_REPLAY_DIGEST") && strcmp(getenv("TORIRS_REPLAY_DIGEST"), "1") == 0 )
        host->rsprox_replay.digest.on = 1;
    if( host->rsprox_replay.path && !MainReplay_Open(host) )
        return 2;
    /* The headless preview (TORIRS_PREVIEW_BMP / TORIRS_PREVIEW_STATE) is the
     * offline viewer's launch option, read from the environment once, here:
     * every later test in this file and in the boot task asks cfg.viewer. */
    host->cfg.viewer.preview_bmp = getenv("TORIRS_PREVIEW_BMP");
    host->cfg.viewer.preview_state = getenv("TORIRS_PREVIEW_STATE");

    int const write_bmp = arg_state.write_bmp;
    int const use_opengl3 = arg_state.use_opengl3;
    int const use_d3d9 = arg_state.use_d3d9;
    int const d3d9_zbuffer = arg_state.d3d9_zbuffer;
    int const gl3_zbuffer = arg_state.gl3_zbuffer;
    int const use_gles2 = arg_state.use_gles2;
    int const gles2_zbuffer = arg_state.gles2_zbuffer;
    int const gles2_dualcore = arg_state.gles2_dualcore;
    int const use_webgl2 = arg_state.use_webgl2;
    int const webgl2_zbuffer = arg_state.webgl2_zbuffer;
    int const use_webgl1 = arg_state.use_webgl1;
    int const webgl1_zbuffer = arg_state.webgl1_zbuffer;
    int const use_gles3 = arg_state.use_gles3;
    int const gles3_zbuffer = arg_state.gles3_zbuffer;
    int const soft3d_zbuffer = arg_state.soft3d_zbuffer;
    int const soft3d_rszbuffer = arg_state.soft3d_rszbuffer;
    int const renderer_flag = arg_state.renderer_flag;

    /* Cache identity is required. Prefer the manifest; otherwise resolve --rev
     * through the named-profile registry. Bare --dat1/--dat2 is not enough. */
    if( !host->cfg.cache_identity_set )
    {
        char const* rev = host->cfg.net.rev_name;
        if( !rev || !rev[0] )
            rev = getenv("TORIRS_REV");
        struct RSCache named;
        if( rev && rev[0] && RSCache_ProfileByName(rev, &named) )
        {
            host->cfg.cache_game = named.game;
            host->cfg.cache_epoch = named.epoch;
            host->cfg.cache_revision = named.revision;
            host->cfg.cache_quirks = named.quirks;
            host->cfg.cache_identity_set = 1;
            host->cfg.cache_kind = named.epoch == 1 /* DAT1 */ ? APP_CACHE_DAT1 : APP_CACHE_DAT2;
        }
        else
        {
            TORIRS_LOG(
                "torirs: cache identity unset — pass --manifest <boot.ini> (with "
                "epoch/game/revision/quirks) or --rev <name>\n");
            return 1;
        }
    }

    /* Kind-specific defaults, applied only where the command line was silent.
     * A dat1 cache has no gameframe interface to open, so it always needs a
     * RevConfig; dat2 keeps opening interface_id unless one is given. */
    if( !host->cfg.cache_dir )
        host->cfg.cache_dir = host->cfg.cache_kind == APP_CACHE_DAT1 ? DAT1_CACHE_DIR : DAT2_CACHE_DIR;

    {
        char error[192];
        if( ToriRS_ExecutorConfig_ResolveJs5(&host->executor_cfg, &host->cfg, error, sizeof(error)) != 0 )
        {
            TORIRS_ERR("torirs: %s\n", error);
            return 1;
        }
        if( host->executor_cfg.js5_enabled )
            TORIRS_LOG(
                "torirs: js5 host=%s port=%d fallback=%d revision=%d cache=%s\n",
                host->executor_cfg.js5_host,
                host->executor_cfg.js5_port,
                host->executor_cfg.js5_fallback_port,
                host->executor_cfg.js5_revision,
                host->cfg.cache_dir);
    }
#if defined(TORIRS_PLATFORM_WEB)
    if( host->executor_cfg.js5_enabled )
    {
        TORIRS_LOG("torirs: JS5 incremental cache loading is native-only\n");
        return 1;
    }
#endif
    if( !host->cfg.revconfig_ui_ini && host->cfg.cache_kind == APP_CACHE_DAT1 )
    {
        host->cfg.revconfig_ui_ini = DEFAULT_REVCONFIG_UI;
        if( !host->cfg.revconfig_cache_ini )
            host->cfg.revconfig_cache_ini = DEFAULT_REVCONFIG_CACHE;
    }
    /* An explicit --revconfig usually has a sibling sprite/font INI named by
     * the same stem. Derive it, but only adopt it if it actually exists —
     * UITreeBuilder treats an empty path as "no cache INI". */
    if( host->cfg.revconfig_ui_ini && !host->cfg.revconfig_cache_ini )
    {
        size_t len = strlen(host->cfg.revconfig_ui_ini);
        char const* suffix = "_ui.ini";
        size_t suffix_len = strlen(suffix);
        if( len > suffix_len && strcmp(host->cfg.revconfig_ui_ini + len - suffix_len, suffix) == 0 &&
            len - suffix_len + strlen("_cache.ini") < sizeof(derived_cache_ini) )
        {
            FILE* probe;
            snprintf(
                derived_cache_ini,
                sizeof(derived_cache_ini),
                "%.*s_cache.ini",
                (int)(len - suffix_len),
                host->cfg.revconfig_ui_ini);
            probe = fopen(derived_cache_ini, "rb");
            if( probe )
            {
                fclose(probe);
                host->cfg.revconfig_cache_ini = derived_cache_ini;
            }
        }
    }

    /*
     * The boot interface, when neither a positional argument nor a manifest
     * named one. It is a cache id like any other, so the resolved profile
     * answers it: `[iface:boot]` in the *_ui.ini (or the cache half, or the
     * manifest's own inline sections -- all three are read here, in load
     * order).
     *
     * Left unset if the profile does not state one. A dat1 boot then has no
     * gameframe to open and says so; a dat2 boot does not come through here at
     * all, because its manifest states `interface_id` in `[ui:boot]`.
     */
    if( host->cfg.viewer.interface_id == INTERFACE_ID_UNSET )
    {
        struct RevConfigRefs boot_refs;
        int declared;
        RevConfigRefs_Init(&boot_refs);
        RevConfigRefs_LoadSources(
            &boot_refs, host->cfg.revconfig_ui_ini, host->cfg.revconfig_cache_ini, host->cfg.revconfig_inline_ini);
        declared = RevConfigRefs_Get(&boot_refs, "iface", "boot");
        RevConfigRefs_Free(&boot_refs);
        if( declared > 0 )
            host->cfg.viewer.interface_id = declared;
    }

    {
        /* An on-demand boot opens no directory, so naming one here would be a
         * line of output pointing at a cache this run never reads -- the
         * DEFAULT_CACHE_DIR fallback at that, which is somebody else's world.
         * Say where the bytes actually come from instead. */
        char const* cache_label = host->cfg.cache_on_demand ? "(on demand)" : host->cfg.cache_dir;

        if( host->cfg.revconfig_ui_ini )
            TORIRS_LOG(
                "torirs: %s cache=%s revconfig=%s cache_ini=%s\n",
                host->cfg.cache_kind == APP_CACHE_DAT1 ? "dat1" : "dat2",
                cache_label,
                host->cfg.revconfig_ui_ini,
                host->cfg.revconfig_cache_ini ? host->cfg.revconfig_cache_ini : "(none)");
        else
            TORIRS_LOG(
                "torirs: %s cache=%s iface=%d\n",
                host->cfg.cache_kind == APP_CACHE_DAT1 ? "dat1" : "dat2",
                cache_label,
                host->cfg.viewer.interface_id);
    }

    /* TORIRS_ROOT_SIZE=WxH: host the interface at the gameframe slot the client
     * would give it instead of the full canvas. Interfaces size themselves from
     * if_getheight() on their own root, so e.g. bank 12's settings page only
     * lays out correctly at the fixed-mode modal slot (~334 tall) — at the full
     * 503 canvas its centred rows slide down onto its absolute-positioned
     * buttons. Must be set before App_Init: the open path lays out immediately. */
    if( getenv("TORIRS_ROOT_SIZE") )
    {
        char* root_size_sep = NULL;
        long root_w = strtol(getenv("TORIRS_ROOT_SIZE"), &root_size_sep, 10);
        long root_h = root_size_sep && *root_size_sep ? strtol(root_size_sep + 1, NULL, 10) : 0;
        if( host->cfg.viewer.preview_bmp &&
            (root_w <= 0 || root_h <= 0 || root_w > 4096 || root_h > 4096) )
        {
            TORIRS_LOG("native preview size must be 1..4096 on each axis\n");
            return 1;
        }
        UITree_LayoutSetRootSize((int)root_w, (int)root_h);
        /* The ordinary client canvas has a deliberate 765x503 floor. A native
         * interface preview is a host slot rather than a game window, so keep
         * the requested dimensions and restore them after App_Init publishes
         * the normal canvas through App_SetCanvasSize. This opt-in path is the
         * only place where a sub-minimum canvas is legal. */
        if( host->cfg.viewer.preview_bmp )
        {
            preview_width = (int)root_w;
            preview_height = (int)root_h;
        }
        TORIRS_LOG("root_size: %dx%d\n", UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    }
    /* `[ui:boot] window` / --window: the stated boot size. Same slot as the
     * debug knob above and deliberately after it, so TORIRS_ROOT_SIZE keeps
     * winning; the window is created from the layout root a few hundred lines
     * down, so setting it here is what makes the WINDOW that size too.
     *
     * The test is "not fixed", not "== resizable": `cfg.window_mode` is 0 when
     * nobody stated a mode, and unstated means the host's own default, which is
     * resizable. Testing for resizable here made a plain `--window 1440x900`
     * boot silently at 765x503 — the mode it would run in and the mode it was
     * checked against were not the same value. Fixed mode ignores the size
     * either way: the canvas is pinned back to the fixed frame when the mode is
     * applied to the platform. */
    else if( host->cfg.window_w > 0 && host->cfg.window_h > 0 && host->cfg.window_mode != CS2VM_WINDOW_MODE_FIXED )
    {
#if !defined(TORIRS_PLATFORM_WEB)
        /* The map editor's window comes back where it was: its layout file
         * (editor_layout.ini) keeps the box the last run ended with, over the
         * manifest's `window=`; an explicit --window still wins. */
        if( MapEditorConfig_StatesContentDir(&host->cfg.map_editor) && !host->editor_launch.window_from_cli
            && MainEditorLaunch_LayoutWindow(&host->cfg.window_w, &host->cfg.window_h, &host->editor_launch.window_x, &host->editor_launch.window_y) )
            host->editor_launch.window_placed = 1;
#endif
        UITree_LayoutSetRootSize(host->cfg.window_w, host->cfg.window_h);
    }

#if !defined(TORIRS_PLATFORM_WEB)
    if( MainExecutor_PrepareJs5Cache(host) != 0 )
        return 1;
#endif
    ToriRS_BootTelemetry_Mark("app_init");
    App_Init(&host->app, &host->cfg);
    /* The manifest's `t=` names are the side-apps' to answer, and they have
     * registered only now: a name none of them answers fails the boot here,
     * as it failed the manifest load when the loader held the names. */
    if( !App_ToolsBindingsResolved(&host->app) )
        return 1;
#if !defined(TORIRS_PLATFORM_WEB)
    /* A live reload's CACHE_INVALIDATE reaches the IO below the provider: the
     * decompressed-archive LRU and the JS5 client's reference table
     * (docs/serverpack.md "The hot-reload contract", clients). */
    if( host->app.provider )
    {
        CacheProvider_SetArchiveInvalidateHook(host->app.provider, PlatformX_IO_ArchiveInvalidateHook,
                                               host->app.frame_runner.px);
        CacheProvider_SetArchiveReprimeHook(host->app.provider, PlatformX_IO_ArchiveReprimePendingHook, host->app.frame_runner.px);
        PlatformX_IO_SetReprimeTickHook(host->app.frame_runner.px, CacheProvider_ArchiveReprimeTick, host->app.provider);
    }
#else
    /* The browser's half: platform_web_io.js drops its decoded copy, resident
     * container and reference-table memo, and the page's JS5 client re-primes
     * the index against IndexedDB (src/web/torirs_js5.js invalidateArchive). */
    if( host->app.provider )
        CacheProvider_SetArchiveInvalidateHook(host->app.provider, PlatformWeb_IO_ArchiveInvalidateHook,
                                               host->app.frame_runner.px);
#endif
    ToriRS_BootTelemetry_Mark("app_init:done");
    if( host->cfg.viewer.preview_bmp )
    {
        /* Default to the fixed-mode main/modal slot used by cs2dom. App_Init
         * has no interface nodes yet, so restoring the root and host viewport
         * here cannot skip resize hooks; App_OpenRootInterface below observes
         * these exact dimensions on its first layout and onLoad pass. */
        if( preview_width <= 0 || preview_height <= 0 )
        {
            preview_width = 512;
            preview_height = 334;
        }
        UITree_LayoutSetRootSize(preview_width, preview_height);
        host->app.host.viewport_w = preview_width;
        host->app.host.viewport_h = preview_height;
        TORIRS_LOG("preview_size: %dx%d\n", preview_width, preview_height);
    }
    /*
     * No JS5 attach on the browser lane, and nothing missing.
     *
     * A producer is attached to a PlatformX_IO here so that a cache miss can
     * park on it. In a browser the platform executor is JavaScript and attaches
     * nothing: the producer web_cache_boot.c started before main() is still
     * running, and the executor reaches it through its own entry points
     * (ToriRS_WebApi_Js5*) when the record database misses.
     */
#if !defined(TORIRS_PLATFORM_WEB)
    if( MainExecutor_AttachAndPrimeJs5(host) != 0 )
    {
        MainTeardown_Shutdown(host, &host->app);
        return 1;
    }
#endif
    TorirsPerf_Init(0);
    /* Before anything can read it: App_Init has already run RS_CS2Host_Init,
     * whose default the manifest is entitled to override, and the root
     * interface's own scripts (opened on the next line) call getwindowmode.
     *
     * An unstated windowmode is DERIVED from the interface logic rather than
     * left at the host's default, because that default (resizable) is a CS2
     * assumption: a CS2 gameframe relayouts to whatever canvas it is given, and
     * a CS1 one cannot -- it is a baked 765x503 layout, and the only thing a
     * bigger canvas does to it is leave the rest of the canvas black.
     *
     * That was visible two ways at once on a HighDPI display, where the canvas
     * follows a drawable twice the window points: the frame drew at 1x in the
     * top-left quarter, and every click landed at double its coordinate,
     * because MapMouse scales window points into the canvas by exactly the
     * ratio the frame was not drawn at. Fixed pins the canvas at 765x503 and
     * letterboxes it into the drawable, which on a 2x display is an exact
     * doubling -- and MapMouse undoes the same letterbox, so clicks land where
     * they are drawn.
     *
     * A manifest that states `[ui:boot] windowmode=` still wins: this only
     * fills in the case nobody answered. */
    if( !host->cfg.window_mode && App_UiLogic(&host->app) == APP_UI_LOGIC_CS1 )
        host->cfg.window_mode = CS2VM_WINDOW_MODE_FIXED;
    App_SetBootWindowMode(&host->app, host->cfg.window_mode);
    /*
     * No gameframe before the server asks for one.
     *
     * A networked boot is re-rooted at login: the world sends IF_OPENTOP with
     * the group the player's display mode actually wants
     * (ToriRSServer_GameframeOpentop), and App_OpenRootInterface throws the
     * whole tree away to bake it. Mounting `[ui:boot] interface_id` here
     * therefore loads and lays out an entire cache gameframe -- packs, onload
     * scripts, transmit dispatch -- purely to discard it a moment later, and
     * shows it meanwhile, so a client that has not connected to anything looks
     * exactly like one that has. The world half of the same automount is
     * already gated this way (`[ui:varc]`, `[ui:gameframe]` and the region load
     * in Task_AppBoot all test `!App_NetEnabled`); this is the root itself.
     *
     * Offline there is no such packet, so the manifest's id is the only answer
     * there will ever be and it still roots the tree -- which is what keeps the
     * offline worlds (bench, mapeditor, packed, worldmap, rs634void) and
     * `--offline` on any networked manifest booting into a frame as before.
     *
     * -1 rather than 0 for "no root": INTERFACE_ID_UNSET is 0, but 0 is a real
     * cache group to the builder, which would mount it instead of nothing.
     */
    /*
     * A networked boot goes to the title screen when the profile declares one;
     * everything else roots a frame as before.
     *
     * The gate is the profile's, not a flag: a manifest that ships no
     * [layout:title] has no title screen to show, and the offline, bench and
     * map-editor lanes are exactly that. Credentials on the command line no
     * longer skip the screen -- they prefill it and submit through the same
     * path a clicked Login takes, so the scripted lanes exercise the flow
     * rather than bypassing it.
     */
    if( App_NetEnabled(&host->app) && App_HasTitleScreen(&host->app) )
    {
        /* Loading FIRST, login after: the gameframe bake -- where the
         * interface packs, media and fonts are actually fetched -- runs under
         * the startup loading bar, and the title screen replaces it the
         * moment it settles. The post-login rebake then crosses warm caches
         * showing only "entering world", instead of replaying the loading
         * captions after the login screen. */
        App_BootGameframeThenTitle(&host->app);
    }
    else
    {
        App_OpenRootInterface(
            &host->app,
            App_NetEnabled(&host->app) || host->cfg.viewer.interface_id == INTERFACE_ID_UNSET ? -1 : host->cfg.viewer.interface_id);
    }

    /* Boot is fully async (App_RunOnce pumps it; App_Render shows a loading
     * bar). The headless harness/debug paths below inspect the freshly built
     * tree synchronously, so pump the boot to completion for them; the plain
     * interactive run skips this and renders the loading state instead. */
    if( write_bmp || host->cfg.viewer.preview_bmp || getenv("TORIRS_WORLD_NODE_DEBUG") ||
        getenv("TORIRS_SIM_CLICK") || getenv("TORIRS_SIM_KEYS") || getenv("TORIRS_SIM_WORLD_KEY") ||
        getenv("TORIRS_SIM_MOUSE_CLICK") || getenv("TORIRS_DUMP_EMIT") ||
        getenv("TORIRS_DUMP_TREE") || getenv("TORIRS_WORLD_BMP") || getenv("TORIRS_DUMP_ROLES") ||
        getenv("TORIRS_DUMP_CLIENTCODES") || getenv("TORIRS_CMD_REPLAY") )
        App_BootWait(&host->app);

    if( host->cfg.viewer.preview_bmp && ToriRSPreviewState_OutcomeFailed(&host->app.boot.preview) )
    {
        MainTeardown_Shutdown(host, &host->app);
        return 1;
    }

    /* TORIRS_WORLD_NODE_DEBUG=1: world viewport node state + root sibling
     * chain (the emit walk draws the chain in order). idx=-1 means the opened
     * interface has no viewport, so the world is intentionally not loaded;
     * client_code=1337 confirms a cache CONTENT_WORLD layer was the source. */
    if( getenv("TORIRS_WORLD_NODE_DEBUG") )
    {
        int32_t widx = App_WorldNodeIndex(&host->app);
        TORIRS_LOG("world node idx=%d\n", widx);
        if( widx >= 0 )
        {
            struct UITreeComponent const* wc = &host->app.tree->components[widx];
            TORIRS_LOG(
                "world node: com=0x%08x client_code=%d type=%d hide=%d trans=%d freed=%d "
                "parent=%d next_sib=%d\n",
                wc->component_id,
                wc->behavior.client_code,
                (int)wc->type,
                (int)wc->behavior.hide,
                (int)wc->trans,
                (int)wc->freed,
                wc->parent,
                wc->next_sibling);
        }
        TORIRS_LOG("root chain:");
        for( int32_t r = host->app.tree->root_index; r >= 0; r = host->app.tree->components[r].next_sibling )
            TORIRS_LOG(" 0x%08x", host->app.tree->components[r].component_id);
        TORIRS_LOG("\n");
    }

    /* TORIRS_SIM_CLICK=<component_id>: dispatch that component's on_click hook
     * right after open — headless repro for click-triggered scripts. */
    char const* sim_click_cursor = getenv("TORIRS_SIM_CLICK");
    while( sim_click_cursor && *sim_click_cursor && host->app.tree )
    {
        char* sim_click_end = NULL;
        int com_id = (int)strtol(sim_click_cursor, &sim_click_end, 0);
        int32_t idx;
        sim_click_cursor = (sim_click_end && *sim_click_end == ',') ? sim_click_end + 1 : NULL;
        idx = UITree_FindByComponentId(host->app.tree, com_id);
        if( idx >= 0 )
        {
            struct UITreeRuntimeScriptHook hook =
                UITree_Hooks(&host->app.tree->components[idx])->on_click;
            if( hook.script_id <= 0 )
                hook = UITree_Hooks(&host->app.tree->components[idx])->on_op;
            TORIRS_LOG("sim_click: com=0x%x script=%d\n", com_id, hook.script_id);
            RS_CS2_DispatchHook(&host->app.host, com_id, &hook);
        }
        else
            TORIRS_ERR("sim_click: component 0x%x not found\n", com_id);

        /* Post-click processing mirrors App_RunOnce: transmit pump + logic
         * ticks, where scripts queued by the click actually run. */
        {
            struct LibToriRS_Input sim_input_storage;
            struct LibToriRS_Input* sim_input = LibToriRS_Input_Init(&sim_input_storage, 0);
            uint64_t sim_ms = 1;
            int sim_ticks =
                getenv("TORIRS_SIM_TICKS") ? (int)strtol(getenv("TORIRS_SIM_TICKS"), NULL, 0) : 25;
            for( int t = 0; t < sim_ticks; t++ )
            {
                LibToriRS_Input_Begin(sim_input, sim_ms);
                if( getenv("TORIRS_SIM_MOUSE") )
                {
                    char* mouse_sep = NULL;
                    long mx = strtol(getenv("TORIRS_SIM_MOUSE"), &mouse_sep, 0);
                    long my = mouse_sep && *mouse_sep == ',' ? strtol(mouse_sep + 1, NULL, 0) : 0;
                    LibToriRS_Input_PushMouseMove(sim_input, (int)mx, (int)my);
                }
                LibToriRS_Input_End(sim_input);
                if( App_RunOnce(&host->app, sim_ms, sim_input) )
                    MainSim_RenderFrame(host, &host->app);
                sim_ms += 20;
            }
            TORIRS_LOG("sim_click: post-click ticks done\n");
        }
    }

    /* TORIRS_SIM_MOUSE_CLICK=x,y[,right]: press+release a real mouse button
     * through the input layer and run App_RunOnce ticks — headless repro for
     * pointer-driven paths (click cross, minimenu open/select). Repeatable:
     * "x,y;x2,y2,right" runs each click in order. */
    {
        char const* sim_mc = getenv("TORIRS_SIM_MOUSE_CLICK");
        struct LibToriRS_Input mc_input_storage;
        struct LibToriRS_Input* mc_input = NULL;
        uint64_t mc_ms = 1;
        while( sim_mc && *sim_mc && host->app.tree )
        {
            char* sep = NULL;
            int mcx = (int)strtol(sim_mc, &sep, 0);
            int mcy = sep && *sep == ',' ? (int)strtol(sep + 1, &sep, 0) : 0;
            enum LibToriRS_MouseButton button = TORIRSM_LEFT;
            if( sep && *sep == ',' && strncmp(sep + 1, "right", 5) == 0 )
            {
                button = TORIRSM_RIGHT;
                sep += 1 + 5;
            }
            sim_mc = (sep && *sep == ';') ? sep + 1 : NULL;

            if( !mc_input )
                mc_input = LibToriRS_Input_Init(&mc_input_storage, 0);

            TORIRS_LOG(
                "sim_mouse_click: %s at %d,%d\n",
                button == TORIRSM_RIGHT ? "right" : "left",
                mcx,
                mcy);
            LibToriRS_Input_Begin(mc_input, mc_ms);
            LibToriRS_Input_PushMouseMove(mc_input, mcx, mcy);
            LibToriRS_Input_PushMouseDown(mc_input, button, mcx, mcy);
            LibToriRS_Input_End(mc_input);
            if( App_RunOnce(&host->app, mc_ms, mc_input) )
                MainSim_RenderFrame(host, &host->app);
            mc_ms += 20;

            LibToriRS_Input_Begin(mc_input, mc_ms);
            LibToriRS_Input_PushMouseUp(mc_input, button, mcx, mcy);
            LibToriRS_Input_End(mc_input);
            if( App_RunOnce(&host->app, mc_ms, mc_input) )
                MainSim_RenderFrame(host, &host->app);
            mc_ms += 20;

            {
                int mc_ticks = getenv("TORIRS_SIM_TICKS")
                                   ? (int)strtol(getenv("TORIRS_SIM_TICKS"), NULL, 0)
                                   : 5;
                for( int t = 0; t < mc_ticks; t++ )
                {
                    LibToriRS_Input_Begin(mc_input, mc_ms);
                    LibToriRS_Input_End(mc_input);
                    if( App_RunOnce(&host->app, mc_ms, mc_input) )
                        MainSim_RenderFrame(host, &host->app);
                    mc_ms += 20;
                }
            }
        }
    }

    /*
     * TORIRS_PICK_SWEEP="x0,y0,x1,y1[,step]": the world analogue of
     * TORIRS_HOVER_PROBE below. That one measures UI hitboxes; this moves the
     * pointer over a grid and renders once per point so the raster reports what
     * world geometry actually covers each pixel (pair with TORIRS_PICK_DEBUG).
     *
     * This is the only way to ask "is this loc drawn over its own tile" without
     * eyeballing a screenshot: every other diagnostic reports what the BUILD
     * decided, and a loc placed correctly but drawn wrong is indistinguishable
     * from one placed wrong until you compare a loc's pick region against the
     * terrain picks at the same pixels.
     *
     * One render per point, so a 50x40 grid is 2000 frames — start coarse.
     */
    if( getenv("TORIRS_PICK_SWEEP") )
    {
        char* ps_sep = NULL;
        char const* ps = getenv("TORIRS_PICK_SWEEP");
        int px0 = (int)strtol(ps, &ps_sep, 0);
        int py0 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : 0;
        int px1 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : px0;
        int py1 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : py0;
        int pstep = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : 8;
        struct LibToriRS_Input ps_storage;
        struct LibToriRS_Input* ps_input = LibToriRS_Input_Init(&ps_storage, 0);
        uint64_t ps_ms = 1;

        if( pstep < 1 )
            pstep = 1;
        for( int py = py0; py <= py1; py += pstep )
        {
            for( int pxi = px0; pxi <= px1; pxi += pstep )
            {
                TORIRS_LOG("pick_sweep: %d,%d\n", pxi, py);
                LibToriRS_Input_Begin(ps_input, ps_ms);
                LibToriRS_Input_PushMouseMove(ps_input, pxi, py);
                LibToriRS_Input_End(ps_input);
                App_RunOnce(&host->app, ps_ms, ps_input);
                MainSim_RenderFrame(host, &host->app);
                ps_ms += 20;
            }
        }
    }

    /* TORIRS_HOVER_PROBE="x0,y0,x1,y1[,step]": sweep the rect and print the
     * component id the hover walk resolves at each point (the IF1 overlayer
     * redirect included). Pair with TORIRS_SIM_MOUSE_CLICK to open the tab
     * first — this is how you measure a hitbox instead of eyeballing it. */
    if( getenv("TORIRS_HOVER_PROBE") && host->app.tree )
    {
        char* hp_sep = NULL;
        char const* hp = getenv("TORIRS_HOVER_PROBE");
        int hx0 = (int)strtol(hp, &hp_sep, 0);
        int hy0 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : 0;
        int hx1 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : hx0;
        int hy1 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : hy0;
        int hstep = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : 1;
        if( hstep < 1 )
            hstep = 1;
        for( int hy = hy0; hy <= hy1; hy += hstep )
        {
            TORIRS_LOG("hover_probe y=%3d:", hy);
            for( int hx = hx0; hx <= hx1; hx += hstep )
                TORIRS_LOG(
                    " %d",
                    UITree_FindHoveredComponentIdForRegion(
                        host->app.tree,
                        &host->app.ui_host,
                        -1,
                        hx,
                        hy,
                        0,
                        0,
                        UITREE_LAYOUT_ROOT_W,
                        UITREE_LAYOUT_ROOT_H));
            TORIRS_LOG("\n");
        }
    }

    /* TORIRS_SIM_KEYS=c49,c50,k85: feed one key event per simulated tick through
     * the real InteractFrame -> onKey broadcast path. Tokens are `k<n>` for an
     * OSRS internal key code (so output lines up with script sources and
     * TORIRS_DUMP_HOOKS) and `c<n>` for a character code — see
     * struct LibToriRS_KeyEvent for why those are two distinct event shapes.
     * Headless repro for onKey handlers; pair with TORIRS_DUMP_HOOKS=1 to find
     * components carrying one. */
    if( getenv("TORIRS_SIM_KEYS") && host->app.tree )
    {
        char const* sk_cursor = getenv("TORIRS_SIM_KEYS");
        struct LibToriRS_Input sk_storage;
        struct LibToriRS_Input* sk_input = LibToriRS_Input_Init(&sk_storage, 0);
        uint64_t sk_ms = 1;
        /* onKey scripts commonly re-register hooks and queue transmits that only
         * settle on later logic ticks, so keep ticking after the last key. */
        int sk_tail_ticks =
            getenv("TORIRS_SIM_TICKS") ? (int)strtol(getenv("TORIRS_SIM_TICKS"), NULL, 0) : 10;

        /* An OSRS-coded key pressed on the previous iteration, still to be
         * released. A real keydown/keyup pair drives both the event queue and
         * the held/pressed arrays (see the SDL handler); without the release
         * the key would read as held forever. */
        int sk_held_key = -1;

        for( ;; )
        {
            LibToriRS_Input_Begin(sk_input, sk_ms);
            if( sk_held_key >= 0 )
            {
                LibToriRS_Input_SetOsrsKeyState(sk_input, sk_held_key, 0, 0);
                sk_held_key = -1;
            }
            if( sk_cursor && *sk_cursor )
            {
                char kind = *sk_cursor++;
                char* sk_end = NULL;
                long val = strtol(sk_cursor, &sk_end, 0);
                sk_cursor = (sk_end && *sk_end == ',') ? sk_end + 1 : NULL;
                if( kind == 'c' )
                    LibToriRS_Input_PushKeyEvent(sk_input, -1, (int)val, 0);
                else
                {
                    LibToriRS_Input_PushKeyEvent(sk_input, (int)val, 0, 0);
                    /* k<n> already IS an OSRS code, so it can drive KEYHELD /
                     * KEYPRESSED and the revconfig hotkey bindings too — both
                     * read the same arrays a real press fills. */
                    LibToriRS_Input_SetOsrsKeyState(sk_input, (int)val, 1, 1);
                    sk_held_key = (int)val;
                }
                TORIRS_LOG("sim_keys: %c%ld\n", kind, val);
            }
            else if( sk_tail_ticks-- <= 0 )
                break;
            LibToriRS_Input_End(sk_input);
            (void)App_RunOnce(&host->app, sk_ms, sk_input);
            sk_ms += 20;
        }
        TORIRS_LOG("sim_keys: done\n");
    }

    /* TORIRS_SIM_WORLD_KEY=x,y,<char>[;...]: move the mouse to (x,y), run a
     * couple frames so the world hover pick latches the tile, then press the
     * key (letters/digits) through the real input layer. '!' right-clicks and
     * '.' left-clicks instead of pressing a key, so one run can spawn (9/8/0)
     * and then open/use the world minimenu on the result. Headless driver for
     * the hover-gated world hotkeys. */
    {
        char const* swk = getenv("TORIRS_SIM_WORLD_KEY");
        struct LibToriRS_Input swk_storage;
        struct LibToriRS_Input* swk_input = NULL;
        uint64_t swk_ms = 1;
        while( swk && *swk && host->app.tree )
        {
            char* sep = NULL;
            int wkx = (int)strtol(swk, &sep, 0);
            int wky = sep && *sep == ',' ? (int)strtol(sep + 1, &sep, 0) : 0;
            char key_char = (sep && *sep == ',') ? sep[1] : '\0';
            enum LibToriRS_KeyCode key = TORIRSK_UNKNOWN;
            if( key_char >= 'a' && key_char <= 'z' )
                key = (enum LibToriRS_KeyCode)(TORIRSK_A + (key_char - 'a'));
            else if( key_char >= '0' && key_char <= '9' )
                key = (enum LibToriRS_KeyCode)(TORIRSK_0 + (key_char - '0'));
            sep = key_char ? sep + 2 : sep;
            swk = (sep && *sep == ';') ? sep + 1 : NULL;

            if( !swk_input )
                swk_input = LibToriRS_Input_Init(&swk_storage, 0);

            TORIRS_LOG("sim_world_key: '%c' at %d,%d\n", key_char ? key_char : '?', wkx, wky);
            for( int t = 0; t < 2; t++ )
            {
                LibToriRS_Input_Begin(swk_input, swk_ms);
                LibToriRS_Input_PushMouseMove(swk_input, wkx, wky);
                LibToriRS_Input_End(swk_input);
                if( App_RunOnce(&host->app, swk_ms, swk_input) )
                    MainSim_RenderFrame(host, &host->app);
                swk_ms += 20;
            }
            {
                enum LibToriRS_MouseButton btn = key_char == '!'   ? TORIRSM_RIGHT
                                                 : key_char == '.' ? TORIRSM_LEFT
                                                                   : TORIRSM_UNKNOWN;
                /* A real keydown fills the OSRS-coded arrays as well as the
                 * platform-neutral ones (see the SDL handler), and the digit
                 * row is bound to sidebar tabs in rev 254 — without this the
                 * simulated press could only ever reach the debug spawn keys,
                 * never the hotkey that shadows them. */
                char osrs_name[2] = { key_char, '\0' };
                int osrs_key = LibToriRS_OsrsKeyFromName(osrs_name);

                LibToriRS_Input_Begin(swk_input, swk_ms);
                if( key != TORIRSK_UNKNOWN )
                    LibToriRS_Input_PushKeyDown(swk_input, key);
                if( key != TORIRSK_UNKNOWN && osrs_key >= 0 )
                    LibToriRS_Input_SetOsrsKeyState(swk_input, osrs_key, 1, 1);
                if( btn != TORIRSM_UNKNOWN )
                    LibToriRS_Input_PushMouseDown(swk_input, btn, wkx, wky);
                LibToriRS_Input_End(swk_input);
                if( App_RunOnce(&host->app, swk_ms, swk_input) )
                    MainSim_RenderFrame(host, &host->app);
                swk_ms += 20;
                LibToriRS_Input_Begin(swk_input, swk_ms);
                if( key != TORIRSK_UNKNOWN )
                    LibToriRS_Input_PushKeyUp(swk_input, key);
                if( key != TORIRSK_UNKNOWN && osrs_key >= 0 )
                    LibToriRS_Input_SetOsrsKeyState(swk_input, osrs_key, 0, 0);
                if( btn != TORIRSM_UNKNOWN )
                    LibToriRS_Input_PushMouseUp(swk_input, btn, wkx, wky);
                LibToriRS_Input_End(swk_input);
                if( App_RunOnce(&host->app, swk_ms, swk_input) )
                    MainSim_RenderFrame(host, &host->app);
                swk_ms += 20;
            }
            {
                int wk_ticks = getenv("TORIRS_SIM_TICKS")
                                   ? (int)strtol(getenv("TORIRS_SIM_TICKS"), NULL, 0)
                                   : 5;
                for( int t = 0; t < wk_ticks; t++ )
                {
                    LibToriRS_Input_Begin(swk_input, swk_ms);
                    LibToriRS_Input_PushMouseMove(swk_input, wkx, wky);
                    LibToriRS_Input_End(swk_input);
                    if( App_RunOnce(&host->app, swk_ms, swk_input) )
                        MainSim_RenderFrame(host, &host->app);
                    swk_ms += 20;
                }
            }
        }
    }

    /* TORIRS_SIM_CAMERA_YAW=<0..2047>: park the camera at a yaw and run a frame,
     * so the compass/minimap can be screenshotted at known angles. The in-app
     * yaw keys are the arrows, which the key sim above cannot send.
     *
     * TORIRS_SIM_CAMERA_YAW_FRAME says the drive wants the park applied from a
     * MAIN-LOOP frame instead -- the only placement a lane that has to log in,
     * skip a tutorial and teleport can use -- and that block owns the variable
     * then. Running both would spend two extra frames here on a clock that
     * starts at 1 ms, which on a live lane is the session teardown the shots
     * README dates its broken hover captures by. */
    if( getenv("TORIRS_SIM_CAMERA_YAW") && !getenv("TORIRS_SIM_CAMERA_YAW_FRAME") )
    {
        struct LibToriRS_Input yaw_storage;
        struct LibToriRS_Input* yaw_input = LibToriRS_Input_Init(&yaw_storage, 0);
        uint64_t yaw_ms = 1;
        /* First frame lands the lazy world load, which resets the camera; only
         * then is it worth parking the yaw. */
        for( int frame = 0; frame < 2; frame++ )
        {
            if( frame == 1 )
            {
                /* Both, and orbit is the one that lasts: the follow step
                 * rebuilds world_camera.yaw from orbit.yaw, so a park written
                 * only to world_camera is gone by the next cycle. This path
                 * renders immediately and never saw that, which is exactly why
                 * the in-loop twin above could not reuse it. */
                host->app.world_views.frame->orbit.yaw =
                    ToriDraw_NormalizeAngle((int)strtol(getenv("TORIRS_SIM_CAMERA_YAW"), NULL, 0));
                host->app.world_views.frame->orbit.yaw_velocity = 0;
                host->app.world_views.frame->world_camera.yaw = host->app.world_views.frame->orbit.yaw;
                TORIRS_LOG("sim_camera_yaw: %d\n", host->app.world_views.frame->world_camera.yaw);
            }
            LibToriRS_Input_Begin(yaw_input, yaw_ms);
            LibToriRS_Input_End(yaw_input);
            if( App_RunOnce(&host->app, yaw_ms, yaw_input) )
                MainSim_RenderFrame(host, &host->app);
            yaw_ms += 20;
        }
    }

    /* TORIRS_DUMP_OPKEYS=1: print every op-key binding CS2 installed, so a
     * keyboard shortcut that does not fire can be traced to either a missing
     * binding or a missing match. */
    if( getenv("TORIRS_DUMP_OPKEYS") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t ki = 0; ki < host->app.tree->component_count; ki++ )
        {
            struct UITreeComponent const* c = &host->app.tree->components[ki];
            if( c->freed || !UITree_OpKeys(c)->has_bindings )
                continue;
            for( int slot = 0; slot < UITREE_OPKEY_SLOTS; slot++ )
            {
                struct UITreeOpKeyBinding const* b = &UITree_OpKeys(c)->slots[slot];
                if( !b->bound )
                    continue;
                TORIRS_LOG(
                    "OPKEYDUMP com=0x%08x op=%d pairs=%d key0=(char=%d,code=%d) "
                    "rate=%d/%d ignore_held=%d on_op=%d\n",
                    c->component_id,
                    slot + 1,
                    b->pair_count,
                    b->key_chars[0],
                    b->key_codes[0],
                    b->rate,
                    b->rate_enabled,
                    b->ignore_held,
                    UITree_Hooks(c)->on_op.script_id);
            }
        }
    }

    /* TORIRS_DUMP_OPS=1: print every node carrying menu option/op strings —
     * verifies cache-config option threading onto the tree. */
    if( getenv("TORIRS_DUMP_OPS") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t oi = 0; oi < host->app.tree->component_count; oi++ )
        {
            struct UITreeComponent const* c = &host->app.tree->components[oi];
            struct UITreeMenuOptions const* mo = UITree_MenuOptions(c);
            int has_ops = mo->option.len != 0;
            for( int s = 0; s < UITREE_MENU_OPTION_SLOTS; s++ )
                if( mo->ops[s].len != 0 )
                    has_ops = 1;
            if( c->freed || !has_ops )
                continue;
            TORIRS_LOG(
                "OPSDUMP com=0x%08x option=\"%s\" ops=[\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"]\n",
                c->component_id,
                mo->option.text,
                mo->ops[0].text,
                mo->ops[1].text,
                mo->ops[2].text,
                mo->ops[3].text,
                mo->ops[4].text);
        }
    }

    if( getenv("TORIRS_DUMP_TREE") && host->app.tree )
        MainDump_Tree(&host->app, host->cfg.viewer.interface_id);

    /*
     * TORIRS_DUMP_ROLES=1: what every declared semantic role resolves to.
     *
     * The one question a screenshot cannot answer about a role: a plugin
     * that offers no verb may be looking at a lane whose profile never named
     * the element, or at a binding that names the wrong node. "declared but
     * unresolved" and "not declared at all" print differently here, because
     * they are different bugs with the same symptom.
     *
     * Also the survey instrument. A role bound on a lane it has not been
     * measured on prints its node and its box, which is how the binding gets
     * checked against what is actually on screen rather than against memory.
     */
    if( getenv("TORIRS_DUMP_ROLES") && host->app.tree )
    {
        /*
         * Which interface groups are actually mounted, before the roles
         * themselves.
         *
         * MainDump_Tree walks from the root interface and so shows only what hangs
         * under it; a role bound to `iface(<name>)` resolves against the whole
         * component array. When a binding does not resolve, "that group is not
         * mounted on this lane" and "that group is mounted and the child is
         * wrong" are the two answers, and this is what tells them apart.
         */
        {
            int groups[64];
            int group_count = 0;
            /* tree-walk-exempt: startup option, before the frame loop */
            for( uint32_t gi = 0; gi < host->app.tree->component_count; gi++ )
            {
                int id = host->app.tree->components[gi].component_id;
                int group;
                int seen = 0;
                if( host->app.tree->components[gi].freed || id < 0 )
                    continue;
                group = (id >> 16) & 0xffff;
                for( int k = 0; k < group_count; k++ )
                    seen |= groups[k] == group;
                if( !seen && group_count < (int)(sizeof(groups) / sizeof(groups[0])) )
                    groups[group_count++] = group;
            }
            TORIRS_LOG("mounted groups (%d):", group_count);
            for( int k = 0; k < group_count; k++ )
                TORIRS_LOG(" %d", groups[k]);
            TORIRS_LOG("\n");
        }

        TORIRS_LOG("roles: %d declared\n", host->app.ui_roles.count);
        for( int ri = 0; ri < host->app.ui_roles.count; ri++ )
        {
            struct UITreeRoleEntry const* entry = &host->app.ui_roles.entries[ri];
            int32_t node = UITree_RoleNode(host->app.tree, &host->app.ui_roles, (uint16_t)(ri + 1));

            if( node < 0 )
            {
                TORIRS_LOG(
                    "  %-24s UNRESOLVED (%s%d match rungs)\n",
                    entry->name,
                    entry->authored ? "authored + " : "",
                    entry->matcher_count);
                continue;
            }
            struct UITreeComponent const* c = &host->app.tree->components[node];
            TORIRS_LOG(
                "  %-24s node=%d com=0x%08x type=%d%s%s box=%d,%d %dx%d\n",
                entry->name,
                (int)node,
                c->component_id,
                (int)c->type,
                c->dynamic ? " dynamic" : "",
                c->behavior.hide ? " hidden" : "",
                c->position.abs_x,
                c->position.abs_y,
                c->position.abs_w,
                c->position.abs_h);
        }
    }

    /*
     * TORIRS_DUMP_CLIENTCODES=1: every live node carrying a clientCode.
     *
     * The cache's own semantic tagging, which is where a `clientcode()` rung
     * gets its number from. Reading it off the tree is the point: the code
     * tables in rs_clientcode.h are the CS1 era's, and which of them a given
     * dat2 gameframe actually ships is a fact about that cache.
     */
    if( getenv("TORIRS_DUMP_CLIENTCODES") && host->app.tree )
    {
        TORIRS_LOG("clientcodes: %d live\n", host->app.tree->client_code.count);
        for( int32_t si = 0; si < host->app.tree->client_code.count; si++ )
        {
            int32_t idx = host->app.tree->client_code.slots[si];
            struct UITreeComponent const* c;
            if( idx < 0 || (uint32_t)idx >= host->app.tree->component_count )
                continue;
            c = &host->app.tree->components[idx];
            if( c->freed )
                continue;
            TORIRS_LOG(
                "  code=%-5d node=%d com=0x%08x type=%d box=%d,%d %dx%d\n",
                c->behavior.client_code,
                (int)idx,
                c->component_id,
                (int)c->type,
                c->position.abs_x,
                c->position.abs_y,
                c->position.abs_w,
                c->position.abs_h);
        }
    }

    /* TEMP DEBUG: dump runtime hook script ids (TORIRS_DUMP_HOOKS=1) */
    if( getenv("TORIRS_DUMP_HOOKS") && host->app.tree )
        MainDump_Hooks(&host->app);

    /* TORIRS_EMIT_SKIP=<component_id>: drop that component's draw commands from
     * the frame before rasterizing — diffing the two BMPs shows exactly which
     * pixels it owns (or that it is fully overdrawn). */
    if( getenv("TORIRS_EMIT_SKIP") )
    {
        int skip_com = (int)strtol(getenv("TORIRS_EMIT_SKIP"), NULL, 0);
        int kept = 0;
        for( int i = 0; i < host->app.emit.count; i++ )
        {
            if( host->app.emit.cmds[i].component_id == skip_com )
                continue;
            host->app.emit.cmds[kept++] = host->app.emit.cmds[i];
        }
        TORIRS_LOG("emit_skip: com=0x%x dropped %d cmds\n", skip_com, host->app.emit.count - kept);
        host->app.emit.count = kept;
    }

    /* TORIRS_PREVIEW_BMP=path: render one deterministic interface frame through
     * the production App/UITree/Soft3D pipeline and exit before creating a
     * platform window. Unlike TORIRS_WORLD_BMP this accepts an output path and,
     * with the size restoration above, can represent a real 512x334 host slot. */
    if( host->cfg.viewer.preview_bmp )
    {
        char const* path = host->cfg.viewer.preview_bmp;
        int* pixels;
        FILE* probe;
        if( !path[0] )
        {
            TORIRS_LOG("TORIRS_PREVIEW_BMP requires a non-empty path\n");
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
        assert(pixels);
        App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        if( getenv("TORIRS_PREVIEW_TREE") )
        {
            char const* tree_path = getenv("TORIRS_PREVIEW_TREE");
            if( !tree_path[0] || UITreeSnapshot_WriteJson(
                                     host->app.tree,
                                     &host->app.emit,
                                     tree_path,
                                     host->cfg.viewer.interface_id,
                                     UITREE_LAYOUT_ROOT_W,
                                     UITREE_LAYOUT_ROOT_H) != 0 )
            {
                TORIRS_ERR("failed to write native preview tree %s\n", tree_path);
                ToriMem_Free(ToriMem_Process(), pixels);
                MainTeardown_Shutdown(host, &host->app);
                return 1;
            }
        }
        bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        ToriMem_Free(ToriMem_Process(), pixels);
        probe = fopen(path, "rb");
        if( !probe )
        {
            TORIRS_ERR("failed to write native preview %s\n", path);
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        fclose(probe);
        TORIRS_LOG(
            "wrote %s (%dx%d, %d emit cmds)\n",
            path,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            host->app.emit.count);
        MainTeardown_Shutdown(host, &host->app);
        return 0;
    }

    if( write_bmp )
    {
        char path[256];
        /* A RevConfig run has no single interface id to name the file after. */
        if( host->cfg.revconfig_ui_ini )
            snprintf(path, sizeof(path), "build/revconfig.bmp");
        else
            snprintf(path, sizeof(path), "build/interface_%d.bmp", host->cfg.viewer.interface_id);
        if( App_WriteBmp(&host->app, path, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) == 0 )
            TORIRS_LOG("wrote %s (%d cmds)\n", path, host->app.emit.count);
        else
            TORIRS_ERR("failed to write %s\n", path);
    }

    /* TORIRS_DUMP_LAYOUT=1: raw layout inputs + resolved box per component.
     * Neither our MainDump_Tree nor the reference widgetTreeDump prints abs= for
     * layers, so this is the only way to see where a container's resolved box
     * (and therefore every mode-!=0 child under it) goes wrong. Deliberately a
     * separate format so MainDump_Tree stays byte-comparable with the reference. */
    if( getenv("TORIRS_DUMP_LAYOUT") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t li = 0; li < host->app.tree->component_count; li++ )
        {
            struct UITreeComponent const* c = &host->app.tree->components[li];
            struct UITreeElemPosition const* pos = &c->position;
            int parent_w = UITREE_LAYOUT_ROOT_W;
            int parent_h = UITREE_LAYOUT_ROOT_H;
            int parent_id = -1;
            if( c->freed )
                continue;
            if( c->parent >= 0 && (uint32_t)c->parent < host->app.tree->component_count )
            {
                struct UITreeComponent const* parent = &host->app.tree->components[c->parent];
                parent_id = parent->component_id;
                parent_w = parent->position.abs_w;
                parent_h = parent->position.abs_h;
                /* Same scroll-content substitution UITree_LayoutResolve applies. */
                if( parent->type == UIELEM_RS_LAYER )
                {
                    if( parent->u.rs_layer.scroll_width > 0 )
                        parent_w = parent->u.rs_layer.scroll_width;
                    if( parent->u.rs_layer.scroll_height > 0 )
                        parent_h = parent->u.rs_layer.scroll_height;
                }
            }
            TORIRS_LOG(
                "LAYOUT com=0x%08x type=%d if3=%d parent=0x%08x pwh=%dx%d "
                "raw=%d,%d %dx%d modes=x%d,y%d,w%d,h%d abs=%d,%d %dx%d\n",
                c->component_id,
                (int)c->type,
                (int)c->if3,
                parent_id,
                parent_w,
                parent_h,
                pos->x,
                pos->y,
                pos->width,
                pos->height,
                (int)pos->x_mode,
                (int)pos->y_mode,
                (int)pos->width_mode,
                (int)pos->height_mode,
                pos->abs_x,
                pos->abs_y,
                pos->abs_w,
                pos->abs_h);
        }
    }

    /* TORIRS_DUMP_ORDER=1: walk every parent's child list in LINK order (which is
     * what emit/draw uses) and flag where dynamic_child_index goes backwards —
     * those are the places creation order and OSRS childIndex order disagree. */
    if( getenv("TORIRS_DUMP_ORDER") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t p = 0; p < host->app.tree->component_count; p++ )
        {
            struct UITreeComponent const* parent = &host->app.tree->components[p];
            int32_t child;
            int prev_sub = -1;
            int inverted = 0;
            if( parent->freed || parent->first_child < 0 )
                continue;
            for( child = parent->first_child; child >= 0;
                 child = host->app.tree->components[child].next_sibling )
            {
                struct UITreeComponent const* cc = &host->app.tree->components[child];
                if( !cc->dynamic )
                    continue;
                if( cc->dynamic_child_index < prev_sub )
                    inverted = 1;
                prev_sub = cc->dynamic_child_index;
            }
            if( !inverted )
                continue;
            TORIRS_LOG("ORDER parent=0x%08x link order:", parent->component_id);
            for( child = parent->first_child; child >= 0;
                 child = host->app.tree->components[child].next_sibling )
            {
                struct UITreeComponent const* cc = &host->app.tree->components[child];
                TORIRS_LOG(
                    " %s(0x%08x,sub=%d)",
                    cc->dynamic ? "dyn" : "sta",
                    cc->component_id,
                    cc->dynamic ? cc->dynamic_child_index : -1);
            }
            TORIRS_LOG("\n");
        }
    }

    if( getenv("TORIRS_DUMP_EMIT") )
    {
        for( int i = 0; i < host->app.emit.count; i++ )
        {
            struct UITreeEmitDesc* d = &host->app.emit.cmds[i];
            TORIRS_LOG(
                "EMIT[%d] kind=%d com=0x%08x x=%d y=%d w=%d h=%d scene=%d color=0x%06x "
                "filled=%d trans=%d tiled=%d clip=%d,%d %dx%d\n",
                i,
                (int)d->kind,
                d->component_id,
                d->x,
                d->y,
                d->w,
                d->h,
                d->scene_id,
                d->color,
                d->filled,
                d->trans,
                d->tiled,
                d->clip.x,
                d->clip.y,
                d->clip.w,
                d->clip.h);
        }
    }

    /* TORIRS_WORLD_BMP=1: full App_Render frame (App_WriteBmp is 2D-only, so
     * the 3D world pass never reaches it) to build/world.bmp, then exit —
     * headless end-to-end check of the world load + render pipeline. */
    if( getenv("TORIRS_WORLD_BMP") )
    {
        int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
        assert(pixels);
        /* TORIRS_TEX_AUDIT=1: after the boot settles, sweep every live scene
         * element for face texture ids the scene texture map still lacks — the
         * ground truth for "this face renders untextured". */
        if( getenv("TORIRS_TEX_AUDIT") )
        {
            int ids[512];
            int n = UITreeSceneBridge_CollectMissingTextures(&host->app.bridge, ids, 512);
            TORIRS_ERR("TEX_AUDIT: %d missing scene textures:", n);
            for( int i = 0; i < n; i++ )
                TORIRS_LOG(" %d", ids[i]);
            TORIRS_LOG("\n");
            TORIRS_ERR("TEX_AUDIT: failed:");
            for( int i = 0; i < 2048; i++ )
                if( Assets_State(host->app.assets, AssetKey_Make(ASSET_KIND_TEXTURE, i, 0)) ==
                    ASSET_STATE_FAILED )
                    TORIRS_LOG(" %d", i);
            TORIRS_LOG("\n");
        }
        /* TORIRS_TEST_LOCCHANGE=1: exercise the runtime loc-change path offline
         * (debugging the door segfault) by re-applying a change to the first
         * existing scenery loc in the scene. */
        if( getenv("TORIRS_TEST_LOCCHANGE") && host->app.world_builder && host->app.world )
        {
            struct World_EntityPool* pool = &host->app.world->entities.scenery;
            int applied = 0, walls = 0;
            /* Snapshot every existing loc first (ApplyLocChange mutates the pool
             * as we go), then re-apply a change to each shape to exercise the
             * whole scenery_add path — walls (doors) included. */
            struct
            {
                int x, z, l, id, shape, angle;
            } locs[4096];
            int nlocs = 0;
            for( int it = World_EntityPoolHead(pool); it != WORLD_ENTITY_NIL && nlocs < 4096;
                 it = World_EntityPoolNext(pool, it) )
            {
                struct WorldEntity_Scenery* sc = World_EntityPoolGet(pool, it);
                if( !sc )
                    continue;
                locs[nlocs].x = sc->grid_position.x;
                locs[nlocs].z = sc->grid_position.z;
                locs[nlocs].l = sc->grid_position.level;
                locs[nlocs].id = sc->loc_id;
                locs[nlocs].shape = sc->shape;
                locs[nlocs].angle = sc->angle;
                nlocs++;
            }
            for( int k = 0; k < nlocs; k++ )
            {
                if( locs[k].shape <= 3 )
                    walls++;
                WorldBuilder_ApplyLocChange(
                    host->app.world_builder,
                    locs[k].x,
                    locs[k].z,
                    locs[k].l,
                    locs[k].id,
                    locs[k].shape,
                    locs[k].angle);
                applied++;
            }
            TORIRS_LOG("TEST_LOCCHANGE: applied %d loc changes (%d walls) ok\n", applied, walls);
        }
        App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        bmp_write_file("build/world.bmp", pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        TORIRS_LOG("wrote build/world.bmp (%d emit cmds)\n", host->app.emit.count);
        ToriMem_Free(ToriMem_Process(), pixels);
        MainTeardown_Shutdown(host, &host->app);
        return 0;
    }

    {
        /* The window is called ToriRS, and stays called ToriRS.
         *
         * It used to carry the boot interface id, and then be rewritten every
         * frame with the hovered and clicked component ids. On Windows that is
         * not a string assignment: SetWindowText crosses into the kernel,
         * posts WM_SETTEXT, and repaints the non-client title bar -- fifty
         * times a second, to show two numbers only a developer reads. It cost
         * measurable kernel time on the XP target (see
         * docs/2004Scape_Memory_Usage.md), which is a strange price for a
         * caption nobody was looking at.
         *
         * The hover/click ids belong in the developer overlay, which is where
         * a developer already looks and which costs nothing when it is off. */
        char const* title = "ToriRS";

        host->platform = PlatformWindow_New();

        if( !host->platform )
        {
            TORIRS_ERR("window platform alloc failed\n");
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        /* The runner camera split (struct App_ViewSplit): a script gets a view
         * of its own only in a client that presents to a person. SDL's dummy
         * driver is a headless run -- one view, nothing created -- unless
         * TORIRS_VIEW_SPLIT_FORCE=1 asks for the watched path anyway (the
         * split's headless proofs). */
        {
            char const* video = getenv("SDL_VIDEODRIVER");
            char const* force = getenv("TORIRS_VIEW_SPLIT_FORCE");
            host->app.world_views.split.presentable =
                (force && strcmp(force, "1") == 0) || !(video && strcmp(video, "dummy") == 0);
            /* A plugin's client.open_url goes to a person's browser: never
             * from a headless run (nobody to show it to, and a test run must
             * not open tabs on the desk it runs on) nor a replay. */
            host->app.plugin_open_url_ok =
                !(video && (strcmp(video, "dummy") == 0 || strcmp(video, "offscreen") == 0)) &&
                !host->rsprox_replay.path;
        }
        /* Only when the manifest actually said something. Unset leaves the
         * platform's own default standing, which is what makes HighDPI
         * automatic: a boot that never heard of this still gets a device-pixel
         * drawable on the displays that have one.
         *
         * Before either Init below, and it has to be: ALLOW_HIGHDPI is a
         * window-creation flag and SDL cannot add it to a live window. Getting
         * this after the window is a drawable at window points for the whole
         * session, which the compositor then magnifies -- the frame looks
         * scaled and nothing downstream can tell that it was. */
#if defined(TORIRS_PLATFORM_WEB)
        /* A phone draws at device pixels whatever the manifest says. Its canvas
         * is lowered to the 503-row floor (App_CanvasFloorHeight), so the
         * rasteriser's cost is that canvas either way; the choice is only
         * whether the browser magnifies the finished frame 3x, or the present
         * does it into a device-sized buffer. A frame of 1092 columns put into
         * a 932-point backbuffer first drops every seventh row and column of
         * every glyph. */
        if( PlatformWeb_MobileDevice() )
            PlatformWindow_SetWantHighDPI(true);
        else if( host->cfg.hidpi )
            PlatformWindow_SetWantHighDPI(host->cfg.hidpi > 0);
#else
        /*
         * Off the web, `hidpi=` no longer decides the drawable; it decides what
         * HighDPI "automatic" means. The drawable is always device pixels, so
         * the density is always detectable and every HighDPI mode is one the
         * player can switch to live. `hidpi=0` asked for a frame laid out and
         * rendered at window points, and "window points" is exactly that:
         * the same size and the same pixel cost, magnified by the present
         * instead of by the compositor.
         *
         * The web keeps the creation flag: there the density is
         * devicePixelRatio, up to 3 on a phone, and a software rasteriser that
         * has to opt in to that many pixels.
         *
         * TORIRS_HIDPI still overrides at creation (platform_sdl2.c), and =1
         * also asks for device pixels, as it always has.
         */
#if !defined(TORIRS_PLATFORM_ANDROID)
        /* Android is absent on purpose: a Surface has no points layer, so the
         * shared manifests' hidpi=0 never shrank a phone's frame, and must not
         * start to. */
        {
            char const* const env = getenv("TORIRS_HIDPI");
            bool const env_device_pixels = env && env[0] && env[0] != '0';
            if( host->cfg.hidpi < 0 && !env_device_pixels )
                App_SetHighDpiAuto(&host->app, CLIENT_SCALE_HIGH_DPI_WINDOW_POINTS);
        }
#endif
#endif
        /*
         * The launch's renderer, from the flags. Each flag was refused at parse
         * time where this build cannot honour it, so the #ifs only keep the
         * other lanes' flags from being unused variables.
         */
        host->renderer.gles2_dualcore = gles2_dualcore != 0;
        host->renderer.launch_flagged = renderer_flag != 0;
        host->renderer.launch = soft3d_rszbuffer ? TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF
                          : soft3d_zbuffer ? TORIRS_RENDERER_KIND_SOFTWARE_DEPTH
                                           : TORIRS_RENDERER_KIND_SOFTWARE;
        if( use_webgl2 )
            host->renderer.launch = webgl2_zbuffer == 3 ? TORIRS_RENDERER_KIND_WEBGL2_OS241TFA
                              : webgl2_zbuffer == 2 ? TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING
                              : webgl2_zbuffer    ? TORIRS_RENDERER_KIND_WEBGL2_DEPTH
                                                  : TORIRS_RENDERER_KIND_WEBGL2;
        else if( use_webgl1 )
            host->renderer.launch =
                webgl1_zbuffer ? TORIRS_RENDERER_KIND_WEBGL1_DEPTH : TORIRS_RENDERER_KIND_WEBGL1;
        else if( use_gles3 )
            host->renderer.launch = gles3_zbuffer == 3 ? TORIRS_RENDERER_KIND_GLES3_OS241TFA
                              : gles3_zbuffer == 2 ? TORIRS_RENDERER_KIND_GLES3_OS235SAILING
                              : gles3_zbuffer    ? TORIRS_RENDERER_KIND_GLES3_DEPTH
                                                 : TORIRS_RENDERER_KIND_GLES3;
        else if( use_gles2 )
            host->renderer.launch =
                gles2_zbuffer ? TORIRS_RENDERER_KIND_GLES2_DEPTH : TORIRS_RENDERER_KIND_GLES2;
        else if( use_opengl3 )
            host->renderer.launch = gl3_zbuffer == 3 ? TORIRS_RENDERER_KIND_OPENGL3_OS241TFA
                              : gl3_zbuffer == 2 ? TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING
                              : gl3_zbuffer    ? TORIRS_RENDERER_KIND_OPENGL3_DEPTH
                                               : TORIRS_RENDERER_KIND_OPENGL3;
        else if( use_d3d9 )
            host->renderer.launch =
                d3d9_zbuffer == 3   ? TORIRS_RENDERER_KIND_D3D9_OS241TFA
                : d3d9_zbuffer == 2 ? TORIRS_RENDERER_KIND_D3D9_OS235SAILING
                : d3d9_zbuffer      ? TORIRS_RENDERER_KIND_D3D9_DEPTH
                                    : TORIRS_RENDERER_KIND_D3D9;
        /* No flag, on a lane whose window is made for one present for good:
         * make it for the saved pick, which could not be switched to later. */
        if( !host->renderer.launch_flagged )
        {
            int const pick = MainRenderer_SavedPick();

            if( pick != RS_CS2_RENDERER_LAUNCH_DEFAULT && pick - 1 < TORIRS_RENDERER_KIND_COUNT &&
                MainRenderer_Built((enum ToriRS_RendererKind)(pick - 1)) &&
                PlatformWindow_PresentOnRestart(
                    host->platform, MainRenderer_Present((enum ToriRS_RendererKind)(pick - 1))) )
                host->renderer.launch = (enum ToriRS_RendererKind)(pick - 1);
        }
        assert(MainRenderer_Built(host->renderer.launch));

        if( MainRenderer_Present(host->renderer.launch) == PLATFORM_PRESENT_GL
                ? !PlatformWindow_InitForOpenGL3(
                      host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, title)
                : !PlatformWindow_Init(host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, title) )
        {
            TORIRS_ERR("window init failed\n");
            PlatformWindow_Free(host->platform);
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        /* The editor's saved window position (MainEditorLaunch_LayoutWindow):
         * once the window exists, before anything is drawn in it. */
        if( host->editor_launch.window_placed )
            PlatformWindow_SetWindowPosition(host->platform, host->editor_launch.window_x, host->editor_launch.window_y);
        if( !PlatformWindow_SetPresent(host->platform, MainRenderer_Present(host->renderer.launch)) ||
            !MainRenderer_Start(host, host->renderer.launch) )
        {
            /* A renderer that will not start is not a failed launch: Soft3D
             * draws the same frame on any machine, on every lane, and a live
             * switch already ends there when nothing else will start
             * (renderer_switch). A GL lane used to exit here -- "the flag
             * asked for it" -- which in a browser is a page that never
             * draws because a WebGL context was refused. */
            TORIRS_ERR(
                "renderer: %d would not start; falling back to Soft3D\n", (int)host->renderer.launch);
            host->renderer.launch = TORIRS_RENDERER_KIND_SOFTWARE;
            {
                bool const software = PlatformWindow_SetPresent(host->platform, PLATFORM_PRESENT_SOFTWARE) &&
                                      MainRenderer_Start(host, TORIRS_RENDERER_KIND_SOFTWARE);
                assert(software);
                (void)software;
            }
        }
        host->renderer.active = host->renderer.launch;
        MainRenderer_Publish(host);
        /* REPORT: which renderer a run drew with is the first question about
         * any frame it produced, and optimized builds compile TORIRS_LOG out. */
        TORIRS_REPORT(
            "renderer: %d at launch (available 0x%x)\n",
            (int)host->renderer.active,
            MainRenderer_Available(host));

        /*
         * Whether this device has keys to summon, asked once and held.
         *
         * Here because the question needs the platform handle and App_Init has
         * none -- the App is deliberately platform-free. Before the frame
         * loop, and that is the point: PluginHost_Start runs from a task the
         * loop pumps, so a capability resolved any later is false at every
         * on_start and true from frame one, with nobody left listening. That
         * is the exact defect touch_ui was moved out of this file to fix; @see
         * the note beside the touch camera above, and platform/device_caps.h.
         */
        DeviceCaps_SetScreenKeyboard(&host->app.device_caps, PlatformWindow_HasScreenKeyboard(host->platform));
        TORIRS_LOG("screen_keyboard: %d\n", DeviceCaps_ScreenKeyboard(&host->app.device_caps));

        /*
         * The other half of the touch viewport published every frame below:
         * which points inside it are covered by a window.
         *
         * Registered once -- the App outlives the platform here, and the
         * predicate reads live state, so there is nothing to keep current.
         */
        PlatformWindow_SetTouchOverlayTest(host->platform, touch_overlay_owns_point, &host->app);

        /*
         * Choose the plugin window's presentation.
         *
         * Here rather than in the App because choosing needs the platform handle,
         * and the App is deliberately platform-free -- App_Render is handed a pixel
         * buffer rather than a window for the same reason. What crosses is a
         * vtable, not a started executor: the App brings it up the first time the
         * plugin window is opened, so a session that never opens it never opens a
         * second OS window either.
         *
         * TORIRS_CHROME_EXECUTOR names one (`web` or `browser`), beside
         * TORIRS_CHROME_THEME which the developer chrome already reads. An unknown
         * name, or one this build has no executor for, lands on the in-canvas
         * chrome -- which is what every lane without a native executor uses anyway.
         */
        {
            /* The manifest says which, the env var overrides it -- the same
             * precedence TORIRS_CHROME_THEME has over the theme beside it, and
             * what lets a lane ship a default a developer can step past
             * without editing it. */
            char const* want = getenv("TORIRS_CHROME_EXECUTOR");
            int wanted = boot_manifest.chrome_executor;
            int chosen = boot_manifest.chrome_executor_set;
            int got = TORIRS_CHROME_EXEC_BUFFER;
            struct ToriRSChromeExec chrome_exec;

            if( want && want[0] )
            {
                int const from_env = ToriRSChromeExec_KindFromName(want);
                if( from_env < 0 )
                    TORIRS_LOG(
                        "chrome: '%s' is not an executor "
                        "(web|browser); using the build default\n",
                        want);
                else
                {
                    wanted = from_env;
                    chosen = 1;
                }
            }
            /* No configured choice means the supported web presenter compiled
             * for this build. A negative request is internal factory syntax,
             * not a parseable `platform` pseudo-executor. */
            if( !chosen )
                wanted = -1;
            chrome_exec = ToriRSChromeExec_ForKind(wanted, host->platform, &got);
#if defined(TORIRS_CHROME_SURFACE_SDL)
            /* No browser on this SDL desktop: the BUFFER page keeps its kind,
             * but gains the native rail in the chrome strip and a surface to
             * be drawn on beside it (or in its pop-out window). */
            if( got == TORIRS_CHROME_EXEC_BUFFER )
                chrome_exec = ToriRSChromeExec_SdlSurface(host->platform);
#endif
            if( chosen && got != wanted )
                TORIRS_LOG(
                    "chrome: no '%s' executor in this build; the plugin window stays in the "
                    "canvas\n",
                    ToriRSChromeExec_KindName(wanted));
            App_SetPluginChromeExec(&host->app, &chrome_exec, got, chosen);
        }
        CmdBus_Init(&host->bus);
        CmdBus_Init(&host->platform_bus);
        App_SetPlatformBus(&host->app, &host->platform_bus);

        /*
         * Hand the window mode to the platform ONCE, at boot.
         *
         * Without this the two halves of "resizable" disagree for the whole
         * session: RS_CS2Host_Init starts the host in resizable and every
         * clientscript is told so by getwindowmode, while the platform's follow
         * gate starts clear — so the window letterboxes and UPSCALES a 765x503
         * canvas instead of the client laying the gameframe out at the window
         * size. That is the "resizable mode scales instead of resizing" bug; it
         * is a missing boot-time read, not a missing mechanism.
         *
         * Same call the runtime mode switch makes after the frame, so the two
         * paths cannot drift.
         */
        /*
         * Chrome at the display's own pixel density.
         *
         * The framebuffer is drawable pixels now, so a 1x chrome on a 2x
         * display would be laid out in half-size pixels -- correct, sharp, and
         * unreadably small. The fix is the BAKED 2x face, not a stretch: this
         * hands the app the density and every chrome metric follows it.
         *
         * TORIRS_CHROME_SCALE overrides, for working on scaled chrome from an
         * ordinary display (and for pinning the size a screenshot test wants).
         */
        {
            /* Precedence (MainCanvas_ChromeScaleQ): the env pin, the editor's
             * View > Chrome scale (not loaded yet at boot: the frame loop
             * applies it), the manifest's stated size, the display itself.
             * The manifest slot is what lets a boot say "this editor draws
             * its chrome at 1.5x" without every launch exporting an env. */
            int const q = MainCanvas_ChromeScaleQ(&host->app, host->platform, host->cfg.chrome_scale);
            (void)MainCanvas_ChromeScaleApply(&host->app, host->platform, q);
            if( getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_LOG(
                    "chrome: scale %d%% (display %d%%)\n",
                    ToriRSChromeScaleQ_Percent(q),
                    PlatformWindow_ChromeDensityPercent(host->platform));
        }

        {
            int const boot_mode = App_WindowMode(&host->app);
            bool const resizable = boot_mode == CS2VM_WINDOW_MODE_RESIZABLE;
            /* A scale restored from preferences is already in the host here. */
            PlatformWindow_SetCanvasFollowsWindow(
                host->platform,
                &host->bus,
                resizable,
                resizable ? APP_CANVAS_MIN_W : App_FixedWindowWidth(&host->app),
                resizable ? APP_CANVAS_MIN_H : App_FixedWindowHeight(&host->app));
            if( !resizable )
                CmdBus_PushWindowResize(&host->bus, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
            if( getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_LOG("windowmode: boot %s\n", CS2VM_WindowModeName(boot_mode));
        }

        /* Audio backend. Opening a device is allowed to fail — a machine with no
         * sound card, or a headless CI box, keeps running silently rather than
         * refusing to start, which is the same courtesy the renderer gets.
         *
         * A headless run (SDL's dummy video driver) runs with audio off: it
         * never opens a device, so a harness that forgot SDL_AUDIODRIVER=dummy
         * does not play the game through the speakers, and it does not pay to
         * decode and mix into nothing. TORIRS_HEADLESS_AUDIO=1 opens the device
         * anyway (a headless audio proof: TORIRS_SIM_SOUND, TORIRS_AUDIO_WAV). */
        host->audio = PlatformAudio_New();
        bool audio_off = false;
        {
            char const* video = getenv("SDL_VIDEODRIVER");
            char const* force = getenv("TORIRS_HEADLESS_AUDIO");
            audio_off = (video && strcmp(video, "dummy") == 0) &&
                        !(force && strcmp(force, "1") == 0);
        }
        if( audio_off )
        {
            TORIRS_LOG("audio: headless run; off (TORIRS_HEADLESS_AUDIO=1 opens the device)\n");
            App_SetAudioDevicePresent(&host->app, false);
        }
        else if( !PlatformAudio_Init(host->audio, TORIRS_AUDIO_SAMPLE_RATE) )
        {
            TORIRS_LOG("audio: no device; running silent\n");
            /* Silence is free: without this the game still decodes every clip
             * and synthesises every music frame, then hands it to a backend
             * that drops it. */
            App_SetAudioDevicePresent(&host->app, false);
        }
        /*
         * The music player is a generator the mixer pulls, so on a backend with
         * a device thread the render reaches into its synth. Hand it that
         * thread's lock: without this every song change races the render.
         * Zeroed, and free, on the backends that render from the frame loop.
         */
        ToriRS_Music_SetExclusion(&host->app.audio.music, PlatformAudio_Exclusion(host->audio));
        /* And size its synth for that backend's block, so the first song does
         * not grow the accumulator on the device thread. */
        ToriRS_Music_Reserve(&host->app.audio.music, PlatformAudio_BlockFrames(host->audio));

        /* TORIRS_SIM_SONG / TORIRS_SIM_JINGLE=<id>: start a music track or a
         * jingle once the client is up. The only way to hear the synth without
         * a server, and the check that "music plays" means a speaker rather
         * than a counter. */
        if( getenv("TORIRS_SIM_SONG") )
            host->harness.sim_song_id = atoi(getenv("TORIRS_SIM_SONG"));
        if( getenv("TORIRS_SIM_JINGLE") )
            host->harness.sim_jingle_id = atoi(getenv("TORIRS_SIM_JINGLE"));

        if( getenv("TORIRS_SIM_SOUND") )
        {
            int parsed_id = -1;
            int parsed_loops = 1;
            int parsed_every = 0;
            int fields = sscanf(
                getenv("TORIRS_SIM_SOUND"), "%d,%d,%d", &parsed_id, &parsed_loops, &parsed_every);
            if( fields >= 1 && parsed_id >= 0 )
            {
                host->harness.sim_sound_id = parsed_id;
                host->harness.sim_sound_loops = fields >= 2 && parsed_loops > 0 ? parsed_loops : 1;
                host->harness.sim_sound_every = fields >= 3 && parsed_every > 0 ? parsed_every : 0;
            }
            else
            {
                TORIRS_ERR("TORIRS_SIM_SOUND: expected id[,loops[,every_frames]]\n");
            }
        }

        /* TORIRS_CMD_RECORD=file: tee every pushed command to a replayable
         * .trscmd file. TORIRS_CMD_REPLAY=file: drive the loop from a prior
         * recording instead of SDL events, timestamps included. */
        if( getenv("TORIRS_CMD_RECORD") )
        {
            if( !CmdBus_RecordOpen(&host->bus, getenv("TORIRS_CMD_RECORD")) )
                TORIRS_ERR("cmdbus: cannot record to %s\n", getenv("TORIRS_CMD_RECORD"));
        }
        if( getenv("TORIRS_CMD_REPLAY") )
        {
            host->cmd_replay = CmdReplay_Open(getenv("TORIRS_CMD_REPLAY"));
            if( !host->cmd_replay )
            {
                TORIRS_ERR("cmdbus: cannot replay %s\n", getenv("TORIRS_CMD_REPLAY"));
                PlatformWindow_Free(host->platform);
                MainTeardown_Shutdown(host, &host->app);
                return 1;
            }
        }

        host->input = LibToriRS_Input_Init(&host->input_storage, PlatformWindow_Ticks64());

        /* TORIRS_SEED_CHAT=N: inject N game chat lines (scroll-clipped) for
         * Soft3D / GL3 smoke comparison. */
        if( getenv("TORIRS_SEED_CHAT") )
        {
            long n = atol(getenv("TORIRS_SEED_CHAT"));
            if( n < 1 )
                n = 12;
            if( n > 40 )
                n = 40;
            for( long i = 0; i < n; i++ )
            {
                char line[96];
                snprintf(
                    line, sizeof(line), "Seed chat line %ld — scroll container text check", i + 1);
                RS_CS2Host_ChatAdd(&host->app.host, RS_CHAT_TYPE_GAME, NULL, NULL, line);
            }
        }

        MainPresent_Frame(host, 
                &host->app, host->platform, host->renderer.gl3, host->renderer.d3d9, host->renderer.gles2, host->renderer.webgl2, host->renderer.webgl1, host->renderer.gles3,
                MainRenderer_ActiveIsDepth(host), MainRenderer_ActiveOsrs(host));

        /* --agent-port / TORIRS_AGENT_PORT: the control server an agent drives
         * the client through (docs/AGENT_API.md). Here, with the App and the
         * window made and the loop about to start, so a client that connects
         * the moment the port is announced finds both. NULL when nobody asked,
         * or when it could not listen (it says why). */
        host->agent_server = AgentServer_Start(host->agent_port_text, host->agent_port_file);

        /* TORIRS_MAX_FRAMES=N: exit after N loop iterations (headless smoke
         * runs under SDL_VIDEODRIVER=dummy, where no quit event ever comes). */
        host->harness.max_frames = getenv("TORIRS_MAX_FRAMES") ? atol(getenv("TORIRS_MAX_FRAMES")) : 0;
        host->harness.sim_after_ready =
            getenv("TORIRS_SIM_AFTER_READY") && atoi(getenv("TORIRS_SIM_AFTER_READY"));
        host->harness.sim_ready = host->harness.sim_ready_failed = 0;
        host->harness.sim_ready_start_ms = PlatformWindow_Ticks64();
        host->harness.sim_next_frame_ms = 0;
        host->harness.frame_count = host->harness.sim_after_ready ? -1 : 0;
        {
            /* The logic pacer needs this too: a bounded run ticks once per
             * frame rather than on the wall clock, so `clientclock` lands on
             * the same cycle every run and an emit dump is reproducible. */
            extern long g_torirs_max_frames;
            /* A readiness-based native scenario uses the ordinary logic clock.
             * Only its synthetic actions and exit fence use scenario ticks. */
            g_torirs_max_frames = host->harness.sim_after_ready ? 0 : host->harness.max_frames;
        }

        /* TORIRS_PACE_SPIN=1: spin the 50 fps wait rather than sleeping it. */
        host->pacing.pace_spin = getenv("TORIRS_PACE_SPIN") && atoi(getenv("TORIRS_PACE_SPIN")) != 0;

        ToriRS_Pacer_Init(
            &host->pacing.frame_pacer, MainPacing_KindSelected(host), MainPacing_FramePeriodMs(), MainPacing_MindelMs());
        /* REPORT, not LOG: TORIRS_LOG compiles out under NDEBUG, which is
         * exactly the optimized build every measurement is taken on. An arm
         * that cannot say which pacer it ran is not a result. */
        TORIRS_REPORT(
            "pacer: %s (period %d ms, mindel %d ms)\n",
            ToriRS_Pacer_KindName(host->pacing.frame_pacer.kind),
            MainPacing_FramePeriodMs(),
            MainPacing_MindelMs());

        /* Socket transport is created only when --connect enabled networking;
         * it bridges the net subsystem's out ring to a TCP socket and pushes
         * received bytes onto the bus as NET_RECV commands. */
        /*
         * The revision decides the transport, unless the manifest overrides it.
         *
         * A rev table describes a *protocol*, so its `transport_kind` is the
         * right default and the only thing that knew about transports until
         * now — `[net:boot] transport=` was parsed into the manifest and then
         * read by nothing but its own unit test. It is honoured here.
         *
         * `embed` is the one value a revision could never supply, because it is
         * not a protocol but a deployment: the server runs in this process and
         * the two ends trade bytes through a queue pair instead of a socket.
         *
         * TORIRS_TRANSPORT=embed|tcp|ws wins over the manifest — run-live.sh
         * uses that to force the in-process server without rewriting INIs.
         */
        {
            int transport_kind = host->app.net ? host->app.net->rev->transport_kind : 0;
            const char* transport_name =
                boot_manifest.transport[0] ? boot_manifest.transport : NULL;
            const char* env_transport = getenv("TORIRS_TRANSPORT");

            if( env_transport && env_transport[0] )
                transport_name = env_transport;

            if( transport_name )
            {
                if( strcmp(transport_name, "embed") == 0 )
                    transport_kind = NET_TRANSPORT_EMBED;
                else if( strcmp(transport_name, "ws") == 0 )
                    transport_kind = NET_TRANSPORT_WS;
                else if( strcmp(transport_name, "tcp") == 0 )
                    transport_kind = NET_TRANSPORT_TCP;
                else
                    TORIRS_ERR(
                        "torirs: unknown transport=%s — using the revision's\n", transport_name);
            }

            /* One process must not quietly use two caches. The client and its
             * JS5 reader already use the manifest-resolved `cfg.cache_dir`; pass
             * that same directory through ToriRSServer's existing deployment knob
             * before the embedded world starts. An explicit TORIRSSERVER_CACHE still
             * wins, which preserves the diagnostic override. This matters for
             * isolated cache overlays: their minted npc/loc ids do not exist in
             * the pristine cache. */
            if( transport_kind == NET_TRANSPORT_EMBED && !getenv("TORIRSSERVER_CACHE") )
                setenv("TORIRSSERVER_CACHE", host->cfg.cache_dir, 0);
            if( transport_kind == NET_TRANSPORT_EMBED && host->cfg.net.server_scripts &&
                host->cfg.net.server_scripts[0] && !getenv("TORIRSSERVER_SCRIPTS") )
                setenv("TORIRSSERVER_SCRIPTS", host->cfg.net.server_scripts, 0);

            if( host->rsprox_replay.path && host->app.net )
            {
                /* Indexed with this revision's table by MainReplay_Open
                 * (cfg.net.rev_name is the recording's). */
                assert(strcmp(host->app.net->rev->name, RsproxRecording_RevName(&host->rsprox_replay.rec)) == 0);
                /* The index each RECONNECT continues under, which a world hop
                 * changes and the recording does not state. Found with the
                 * data-driven table for the recording; it shares the session's
                 * player table, which the login resets before anything plays. */
                rsprox_recording_resolve_reconnects(RsproxRecording_Rev(&host->rsprox_replay.rec),
                                                    &host->rsprox_replay.rec);
                host->sock = NetTransport_NewReplay(&host->rsprox_replay.rec, host->app.net->rev);
                /* Its world ledger reads a typed npc customisation by the
                 * npc's type, from this cache's npc configs (read once). */
                host->rsprox_replay.npc_types =
                    ReplayNpcTypes_NewFromCacheDir(host->cfg.cache_dir, CacheProvider_Profile(host->app.provider));
                if( host->rsprox_replay.npc_types )
                    NetTransport_ReplaySetNpcTypeLengths(host->sock, ReplayNpcTypes_Lengths, host->rsprox_replay.npc_types);
                /* --replay-speed (or the page's ?speed=): the locked pace. */
                if( host->rsprox_replay.speed_milli )
                    NetTransport_ReplaySetSpeed(host->sock, host->rsprox_replay.speed_milli);
                /* Its control frames are expected (net/torirs_control.h). */
                ToriRS_Network_MarkReplay(host->app.net);
            }
            else
                host->sock = host->app.net ? NetTransport_New(
                                     transport_kind,
                                     host->cfg.net.connect_port > 0 ? host->cfg.net.connect_port : 43594,
                                     host->app.net->rev->name)
                               : NULL;

            /*
             * THE UNLOCKED CLOCK: `--unlocked`, TORIRS_UNLOCKED=1, or
             * `[net:boot] clock=unlocked` (the flag wins, then the env, as
             * for the pacer and the transport).
             *
             * The client stops pacing itself and runs as fast as the machine
             * allows: every frame pays exactly one logic cycle (the frame
             * lock, App_FrameLocked) and the frame-cap wait is skipped
             * (--uncapped). The ONE invariant is the ratio -- 30 client cycles
             * to one 600 ms server tick -- so the server has to be unlocked
             * with it: the embedded server's tick is clocked off the cycles
             * the client has run (NetTransport_CycleClock, every frame below).
             * A server across a socket ticks on its own wall clock; a client
             * running faster than it would play its animations and timers
             * ahead of the world, so that is refused. No transport at all (an
             * offline client) has no tick to keep step with.
             */
            {
                char const* env_unlocked = getenv("TORIRS_UNLOCKED");
                int unlocked = boot_manifest.clock_unlocked;

                if( env_unlocked && env_unlocked[0] )
                    unlocked = atoi(env_unlocked) != 0;
                if( host->pacing.unlocked_opt )
                    unlocked = 1;
                host->rsprox_replay.uncapped = host->pacing.uncapped;
                if( unlocked && host->rsprox_replay.path )
                {
                    /* A replay's clock is its own, so the unlock is its too,
                     * in a browser as well: set on the transport and followed
                     * every frame (MainReplay_Frame), and switchable
                     * from the page at run time. */
                    assert(host->sock);
                    NetTransport_ReplaySetUnlocked(host->sock, 1);
                }
                else if( unlocked )
                {
#if defined(TORIRS_PLATFORM_WEB)
                    /* requestAnimationFrame paces every frame; there is no
                     * wait here to drop, so "unlocked" would be the display's
                     * refresh rate in cycles -- a faster clock, not a free one. */
                    fprintf(stderr, "torirs: the unlocked clock is not available in a browser "
                                    "(requestAnimationFrame paces the frame)\n");
                    exit(2);
#else
                    if( host->sock && transport_kind != NET_TRANSPORT_EMBED )
                    {
                        fprintf(stderr,
                                "torirs: the unlocked clock needs the in-process server "
                                "(transport=embed): a server across a socket ticks on its "
                                "own clock, and 30 client cycles must stay one tick\n");
                        exit(2);
                    }
                    App_SpeedUnlock();
                    host->pacing.uncapped = 1;
                    TORIRS_REPORT("clock: unlocked (one logic cycle a frame, no frame cap; "
                                  "the embedded server ticks every 30 cycles)\n");
#endif
                }
            }
        }

        /* TORIRS_SIM_OPENMAIN=<iface>: once the gameframe is up, mount an
         * interface into the main-modal slot exactly as an IF_OPENMAIN packet
         * would. Offline repro for server-driven modals (player design 3559). */
        host->harness.sim_openmain = getenv("TORIRS_SIM_OPENMAIN")
                           ? (int)strtol(getenv("TORIRS_SIM_OPENMAIN"), NULL, 0)
                           : -1;
        host->harness.sim_openmain_done = 0;

        /* TORIRS_SIM_OPENSIDE=<iface>: the same for the side-panel slot. The
         * main-modal slot refuses a side interface ("no mount region"), so the
         * sidebar panels — settings_side 116 and friends — are only reachable
         * offline through here. */
        host->harness.sim_openside = getenv("TORIRS_SIM_OPENSIDE")
                           ? (int)strtol(getenv("TORIRS_SIM_OPENSIDE"), NULL, 0)
                           : -1;
        host->harness.sim_openside_done = 0;

        /* TORIRS_SIM_OPENCHAT=<iface>: same, for the chatback dialog slot
         * (reference IF_OPENCHAT / chatComId). Offline repro for the
         * server-driven chat dialogs (option menus 2459.., npc/player chat). */
        host->harness.sim_openchat = getenv("TORIRS_SIM_OPENCHAT")
                           ? (int)strtol(getenv("TORIRS_SIM_OPENCHAT"), NULL, 0)
                           : -1;
        host->harness.sim_openchat_done = 0;

        /* TORIRS_BOOT_STATS=1: how long the gameframe took to come up, and
         * whether the frame loop or the work itself is the limit. `capped` is
         * the number of boot frames that used their whole per-frame scheduler
         * budget — those are frames that had more work ready and were stopped. */
        host->harness.boot_stats = getenv("TORIRS_BOOT_STATS") ? 1 : 0;
        host->harness.boot_start_ms = PlatformWindow_Ticks64();
        host->harness.boot_reported = 0;
        host->harness.world_reported = 0;
        ToriRS_BootTelemetry_Mark("frame_loop");

        host->harness.sim_sethide = getenv("TORIRS_SIM_SETHIDE");
        host->harness.sim_sethide_done = 0;

        /* TORIRS_SIM_SETVARP="id:value,...": drive the varps the IF1 "active"
         * scripts read (spec energy 300/301, attack style, ...) without a
         * server, so widgets whose whole behaviour is getIfActive can be seen
         * offline. Applied every frame — a re-bake would otherwise reset them. */
        host->harness.sim_setvarp = getenv("TORIRS_SIM_SETVARP");

        /* TORIRS_SIM_SETTAB="tabno:iface": replay IF_SETTAB offline, so the
         * sidebar panels the server assigns (combat tab 3796, stats, ...) can
         * be inspected without a session. */
        host->harness.sim_settab = getenv("TORIRS_SIM_SETTAB");
        host->harness.sim_settab_done = 0;

#if defined(__EMSCRIPTEN__)
        /* Hand the loop to requestAnimationFrame and never return: the browser
         * drives MainFrame_Step from here on, and the stack below this point
         * is unwound (which is why main_host is in static storage).
         * Shutdown happens in MainWeb_Tick when the step says stop. */
#if defined(TORIRS_PLATFORM_WEB)
        /* Before the unwind, not after: there is no "after". */
        web_announce_ready();
#endif
        web_pump_armed = 1;
#if defined(TORIRS_PLATFORM_WEB)
        emscripten_set_visibilitychange_callback(NULL, EM_FALSE, MainWeb_VisibilityChanged);
#endif
        emscripten_set_main_loop_arg(MainWeb_Tick, host, 0, 1);
        return 0;
#else
        while( MainFrame_Step(host) )
        {
        }
        /* Close the final CPU calibration interval before capture/destruction. */
        TorirsPerf_Shutdown();
        MainTeardown_FrameLoop(host);
#endif
    }

    MainTeardown_Shutdown(host, &host->app);
    TorirsPerf_Shutdown();
    /*
     * The last flush. stderr is fully buffered (see the setvbuf above) and the
     * per-frame flush lives inside the loop, so everything the shutdown path
     * writes -- the audio ledger, the perf summary, the leak counts -- sits in
     * the buffer when main returns. On a host that exits, the C runtime flushes
     * it. Android does not exit: the frame thread returns into JNI and the
     * process goes on living, and the whole teardown report was being dropped
     * on the one lane where it is the only way to see it.
     */
    fflush(stderr);
    /* t.finish(code) wins over the ordinary sim_ready_failed verdict: a quest
     * script that called it decided the process's exit code itself, code 0
     * included. */
    return host->quest.quest_exit_pending ? host->quest.quest_exit_code : (host->harness.sim_ready_failed ? 1 : 0);
}
