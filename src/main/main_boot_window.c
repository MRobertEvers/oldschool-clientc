#include "telemetry/telemetry.h"
#include "main/main_internal.h"
#include "ui/torirs_chrome_exec_native.h"
#if defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_web_chrome.h"
#endif
#include "render/renderer_launch.h"
#if defined(TORIRS_PLATFORM_ANDROID)
#include "platform/platform_android.h"
#endif

#include <string.h>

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

#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
/**
 * Is the native chrome what this client gets when nobody named a presentation?
 *
 * Everywhere but where a client keeps what it had:
 *   - low memory mode (the owner, 2026-12-28), the device's or the manifest's
 *     lowmem=1;
 *   - the map editor, whose window is its own panels' to the last point: the
 *     rail took 44 of them, and the editor saved the narrower window;
 *   - an Android app older than this library, which has no Java half to open a
 *     surface with. The launcher takes the library from the server and the app
 *     from its store.
 */
static int
main_native_chrome_default(struct App const* app, struct PlatformWindow* platform)
{
    char const* const low_memory = torirs_env_low_memory();

    if( app->lowmem.on || (low_memory && atoi(low_memory) != 0) )
        return 0;
    if( MapEditorConfig_IsEditorBoot(&app->cfg.map_editor) )
        return 0;
#if defined(TORIRS_PLATFORM_ANDROID)
    return PlatformAndroidChrome_AppHasSurfaces(platform);
#else
    (void)platform;
    return 1;
#endif
}
#endif

/* The OS window and the renderer it presents with, the touch and screen
 * keyboard facts, the chrome executor and both command buses.
 * MAIN_CONTINUE, or the exit code. */
int
MainBoot_Window(struct MainHost* host)
{
    assert(host);
        /* The window is called ToriRS, and stays called ToriRS.
         *
         * It used to carry the boot interface id, and then be rewritten every
         * frame with the hovered and clicked component ids. On Windows that is
         * not a string assignment: SetWindowText crosses into the kernel,
         * posts WM_SETTEXT, and repaints the non-client title bar -- fifty
         * times a second, to show two numbers only a developer reads. It cost
         * measurable kernel time on the XP target (see
         * docs/archive/2026-08/2004Scape_Memory_Usage.md), which is a strange price for a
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
            host->app.plugin_boot.open_url_ok =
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
        host->renderer.gles2_dualcore = host->args.gles2_dualcore != 0;
        host->renderer.gles3_dualcore = host->args.gles3_dualcore != 0;
        host->renderer.launch_flagged = host->args.renderer_flag != 0;
        enum ToriRS_RendererKind flag_kind;
        enum ToriRS_RendererKind start;
        unsigned built;
        int saved_pick;
        bool start_from_saved;

        flag_kind = host->args.soft3d_rszbuffer ? TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF
                          : host->args.soft3d_zbuffer ? TORIRS_RENDERER_KIND_SOFTWARE_DEPTH
                                           : TORIRS_RENDERER_KIND_SOFTWARE;
        if( host->args.use_webgl2 )
            flag_kind = host->args.webgl2_zbuffer == 3 ? TORIRS_RENDERER_KIND_WEBGL2_OS241TFA
                              : host->args.webgl2_zbuffer == 2 ? TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING
                              : host->args.webgl2_zbuffer    ? TORIRS_RENDERER_KIND_WEBGL2_DEPTH
                                                  : TORIRS_RENDERER_KIND_WEBGL2;
        else if( host->args.use_webgl1 )
            flag_kind =
                host->args.webgl1_zbuffer ? TORIRS_RENDERER_KIND_WEBGL1_DEPTH : TORIRS_RENDERER_KIND_WEBGL1;
        else if( host->args.use_gles3 )
            flag_kind = host->args.gles3_zbuffer == 3 ? TORIRS_RENDERER_KIND_GLES3_OS241TFA
                              : host->args.gles3_zbuffer == 2 ? TORIRS_RENDERER_KIND_GLES3_OS235SAILING
                              : host->args.gles3_zbuffer    ? TORIRS_RENDERER_KIND_GLES3_DEPTH
                                                 : TORIRS_RENDERER_KIND_GLES3;
        else if( host->args.use_gles2 )
            flag_kind =
                host->args.gles2_zbuffer ? TORIRS_RENDERER_KIND_GLES2_DEPTH : TORIRS_RENDERER_KIND_GLES2;
        else if( host->args.use_opengl3 )
            flag_kind = host->args.gl3_zbuffer == 3 ? TORIRS_RENDERER_KIND_OPENGL3_OS241TFA
                              : host->args.gl3_zbuffer == 2 ? TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING
                              : host->args.gl3_zbuffer    ? TORIRS_RENDERER_KIND_OPENGL3_DEPTH
                                               : TORIRS_RENDERER_KIND_OPENGL3;
        else if( host->args.use_d3d9 )
            flag_kind =
                host->args.d3d9_zbuffer == 3   ? TORIRS_RENDERER_KIND_D3D9_OS241TFA
                : host->args.d3d9_zbuffer == 2 ? TORIRS_RENDERER_KIND_D3D9_OS235SAILING
                : host->args.d3d9_zbuffer      ? TORIRS_RENDERER_KIND_D3D9_DEPTH
                                    : TORIRS_RENDERER_KIND_D3D9;
        /*
         * The renderer this launch starts, decided before the window exists
         * (render/renderer_launch.h has the rule and its test): the flag, else
         * a saved pick the first window can be made for (Android), else the
         * lane's default -- the GPU painter on Android, Soft3D elsewhere. On a
         * lane whose window is made for one present for good the first surface
         * must already be the right one, or a fresh install restarts on its
         * first launch.
         */
        {
            struct ToriRS_RendererLaunchAsk ask;
            enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_DEFAULT;
            int gles_version = 0;

            memset(&ask, 0, sizeof(ask));
#if defined(TORIRS_PLATFORM_ANDROID)
            ask.lane = TORIRS_RENDERER_LANE_ANDROID;
            gles_version = PlatformAndroid_GLESVersion();
            /* 0 is a device that did not say: try ES 3, the chain catches it. */
            ask.gles3_offered = gles_version == 0 || gles_version >= 0x30000;
#elif defined(__EMSCRIPTEN__)
            ask.lane = TORIRS_RENDERER_LANE_WEB;
#elif defined(_WIN32) && defined(_WIN32_WINNT) && _WIN32_WINNT < 0x0600
            /* PLATFORM=win32 caps the API at XP (0x0501); win64 at 10 (0x0A00). */
            ask.lane = TORIRS_RENDERER_LANE_WINDOWS_XP;
#elif defined(_WIN32)
            ask.lane = TORIRS_RENDERER_LANE_WINDOWS;
#else
            ask.lane = TORIRS_RENDERER_LANE_DESKTOP;
#endif
            {
                char const* video = getenv("SDL_VIDEODRIVER");
                char const* photo = getenv("TORIRS_PRESENT_BMP");
                ask.headless = (video && (strcmp(video, "dummy") == 0 || strcmp(video, "offscreen") == 0)) ||
                               (photo && photo[0]);
            }
            ask.low_memory = MainRenderer_LowMemory();
            ask.flag_kind = host->renderer.launch_flagged ? (int)flag_kind : -1;
            ask.saved_pick = host->renderer.launch_flagged ? RS_CS2_RENDERER_LAUNCH_DEFAULT
                : MainRenderer_SavedDeviceOption(
                      RS_CS2_DEVICEOPTION_RENDERER, RS_CS2_RENDERER_LAUNCH_DEFAULT);
            for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
            {
                if( !MainRenderer_Built((enum ToriRS_RendererKind)kind) )
                    continue;
                ask.built |= TORIRS_RENDERER_KIND_BIT(kind);
                if( PlatformWindow_PresentOnRestart(
                        host->platform, MainRenderer_WindowPresent((enum ToriRS_RendererKind)kind)) )
                    ask.launchable |= TORIRS_RENDERER_KIND_BIT(kind);
            }
            built = ask.built;
            saved_pick = ask.saved_pick;
            host->renderer.launch = ToriRS_RendererLaunchDefault(&ask);
            start = ToriRS_RendererLaunchPick(&ask, &from);
            start_from_saved = from == TORIRS_RENDERER_LAUNCH_FROM_SAVED;
            /* Kept through a fallback: the store's Default is still not a
             * request until it has loaded (MainRenderer_FollowRequest). */
            host->renderer.started_saved_pick = start_from_saved;
            TORIRS_REPORT(
                "renderer: %d (%s) first, from the %s (default %d %s%s, GLES version 0x%x)\n",
                (int)start,
                ToriRS_RendererKindFlag(start),
                from == TORIRS_RENDERER_LAUNCH_FROM_FLAG    ? "flag"
                : from == TORIRS_RENDERER_LAUNCH_FROM_SAVED ? "saved pick"
                : from == TORIRS_RENDERER_LAUNCH_FROM_LOW_MEMORY ? "low memory mode"
                                                            : "lane default",
                (int)host->renderer.launch,
                ToriRS_RendererKindFlag(host->renderer.launch),
                ask.headless && !host->renderer.launch_flagged ? ", headless" : "",
                (unsigned)gles_version);
        }
        assert(MainRenderer_Built(start));

        {
            bool window_ok;

            if( MainRenderer_WindowPresent(start) == PLATFORM_PRESENT_GL )
            {
                window_ok = PlatformWindow_InitForOpenGL3(
                    host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, title);
                /* No GL window at all (no driver, a remote desktop, SDL's
                 * dummy driver) is the same refusal as a context that will
                 * not start: the previous default draws instead. */
                if( !window_ok )
                {
                    TORIRS_ERR(
                        "renderer: %s would not start (no OpenGL window); falling back to %s\n",
                        ToriRS_RendererKindFlag(start),
                        ToriRS_RendererKindFlag(TORIRS_RENDERER_KIND_SOFTWARE));
                    if( start_from_saved )
                        host->renderer.refused = saved_pick;
                    start_from_saved = false;
                    if( start == host->renderer.launch )
                        host->renderer.launch = TORIRS_RENDERER_KIND_SOFTWARE;
                    start = TORIRS_RENDERER_KIND_SOFTWARE;
                    window_ok = PlatformWindow_Init(host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, title);
                }
            }
            else
                window_ok = PlatformWindow_Init(host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, title);
            if( !window_ok )
            {
                TORIRS_ERR("window init failed\n");
                PlatformWindow_Free(host->platform);
                MainTeardown_Shutdown(host, &host->app);
                return 1;
            }
        }
        /* The editor's saved window position (MainEditorLaunch_LayoutWindow):
         * once the window exists, before anything is drawn in it. */
        if( host->editor_launch.window_placed )
            PlatformWindow_SetWindowPosition(host->platform, host->editor_launch.window_x, host->editor_launch.window_y);
        /*
         * A renderer that will not start is not a failed launch: the next one
         * down is tried -- OpenGL ES 3 -> OpenGL ES 2 -> Soft3D
         * (ToriRS_RendererLaunchFallback) -- and Soft3D draws the same frame
         * on any machine, on every lane; a live switch already ends there when
         * nothing else will start (renderer_switch). A GL lane used to exit
         * here -- "the flag asked for it" -- which in a browser is a page that
         * never draws because a WebGL context was refused.
         */
        while( !PlatformWindow_SetPresent(host->platform, MainRenderer_WindowPresent(start)) ||
               !MainRenderer_Start(host, start) )
        {
            enum ToriRS_RendererKind const next = ToriRS_RendererLaunchFallback(start, built);

            /* One line naming both, by the flag that asks for each. */
            TORIRS_ERR(
                "renderer: %s would not start; falling back to %s\n",
                ToriRS_RendererKindFlag(start),
                ToriRS_RendererKindFlag(next));
            /* The player's pick stays in the store (the machine that can
             * honour it reads the same file) and is not retried this run. */
            if( start_from_saved )
                host->renderer.refused = saved_pick;
            start_from_saved = false;
            /* "Default" names what this launch's default actually runs. */
            if( start == host->renderer.launch )
                host->renderer.launch = next;
            start = next;
            if( ToriRS_RendererKindIsSoftware(start) )
            {
                bool const software = PlatformWindow_SetPresent(host->platform, PLATFORM_PRESENT_SOFTWARE) &&
                                      MainRenderer_Start(host, start);
                assert(software);
                (void)software;
                break;
            }
        }
        host->renderer.active = start;
        /* Soft3D reads the scene directly: no resource loads queued for it. */
        ToriDraw_SceneSetRendererResources(host->app.scene, !MainRenderer_IsSoftware(host->renderer.active));
        MainRenderer_Publish(host);
        /* REPORT: which renderer a run drew with is the first question about
         * any frame it produced, and optimized builds compile TORIRS_LOG out. */
        TORIRS_REPORT(
            "renderer: %d (%s) at launch (available 0x%x)\n",
            (int)host->renderer.active,
            ToriRS_RendererKindFlag(host->renderer.active),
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
         * TORIRS_CHROME_EXECUTOR names one (`native`, `web` or `browser`),
         * beside TORIRS_CHROME_THEME which the developer chrome already reads. An
         * unknown name, or one this build has no executor for, lands on the
         * in-canvas chrome -- which is what every lane without a native executor
         * uses anyway.
         */
        /* plugins=none: no plugin window, so no presentation for one -- the
         * executor's vtable is not even made (App_Init set the flag). */
        if( host->app.plugin_win )
        {
            /* The manifest says which, the env var overrides it -- the same
             * precedence TORIRS_CHROME_THEME has over the theme beside it, and
             * what lets a lane ship a default a developer can step past
             * without editing it. */
            char const* want = getenv("TORIRS_CHROME_EXECUTOR");
            int wanted = host->boot_manifest.chrome_executor;
            int chosen = host->boot_manifest.chrome_executor_set;
            int got = TORIRS_CHROME_EXEC_BUFFER;
            struct ToriRSChromeExec chrome_exec;

            if( want && want[0] && strcmp(want, "native") != 0 )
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
#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
            /* This platform's own surfaces over the chrome protocol
             * (docs/CHROME_PROTOCOL.md). */
            if( want && want[0] ? strcmp(want, "native") == 0
                                : !chosen && main_native_chrome_default(&host->app, host->platform) )
            {
                struct ToriRSChromeNativeWindow const window = {
                    .window = host->platform,
#if defined(TORIRS_PLATFORM_WEB)
                    .executor = PlatformWebChrome_Executor,
                    .rail_open = PlatformWebChrome_RailOpen,
                    .page_open = PlatformWebChrome_PageOpen,
                    .page_close = PlatformWebChrome_PageClose,
                    .rail_width = PlatformWebChrome_RailWidth,
                    .page_width = PlatformWebChrome_PageWidth,
#else
                    .executor = PlatformWindow_ChromeExecutor,
                    .rail_open = PlatformWindow_ChromeRailOpen,
                    .page_open = PlatformWindow_ChromeOpen,
                    .page_close = PlatformWindow_ChromeClose,
                    .rail_width = PlatformWindow_ChromeRailWidth,
                    .page_width = PlatformWindow_ChromePageWidth,
#endif
                };
                chrome_exec = ToriRSChromeExec_Native(&window);
                chosen = 0;
            }
            else
#endif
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
            if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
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
                CmdBus_PushWindowResize(
                    &host->bus, App_FrameCanvasWidth(&host->app), App_FrameCanvasHeight(&host->app));
            if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
                TORIRS_LOG("windowmode: boot %s\n", CS2VM_WindowModeName(boot_mode));
        }
    return MAIN_CONTINUE;
}

/* The audio device, or none: a headless run and a machine with no device
 * both run silently. */
void
MainBoot_Audio(struct MainHost* host)
{
    assert(host);
    /* Audio backend. Opening a device is allowed to fail — a machine with no
     * sound card, or a headless CI box, keeps running silently rather than
     * refusing to start, which is the same courtesy the renderer gets.
     *
     * A headless run (SDL's dummy video driver, or a window kept hidden by
     * TORIRS_WINDOW_HIDDEN) runs with audio off: it never opens a device, so
     * a harness that forgot SDL_AUDIODRIVER=dummy does not play the game
     * through the speakers, and it does not pay to decode and mix into
     * nothing. TORIRS_HEADLESS_AUDIO=1 opens the device anyway (a headless
     * audio proof: TORIRS_SIM_SOUND, TORIRS_AUDIO_WAV). */
    host->audio = PlatformAudio_New();
    bool audio_off = false;
    {
        char const* video = getenv("SDL_VIDEODRIVER");
        char const* force = getenv("TORIRS_HEADLESS_AUDIO");
        char const* hidden = getenv("TORIRS_WINDOW_HIDDEN");
        audio_off = ((video && strcmp(video, "dummy") == 0) ||
                     (hidden && hidden[0] && hidden[0] != '0')) &&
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
}

