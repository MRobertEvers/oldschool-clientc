#include "main/main_internal.h"

/* App_Init on the settled cfg, the cache's invalidate hooks, the JS5 attach,
 * the boot window mode, and the first root (the title screen or the boot
 * interface). MAIN_CONTINUE, or the exit code. */
int
MainBoot_App(
    struct MainHost* host,
    int preview_width,
    int preview_height)
{
    assert(host);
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
    return MAIN_CONTINUE;
}

