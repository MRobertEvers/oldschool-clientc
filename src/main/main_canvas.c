#include "main/main_internal.h"

/*
 * The `chrome_scale=dynamic` ladder: the display's device pixel ratio, as the
 * chrome scale in quarter units (ui/torirs_chrome_scale_q.h: 4 = 1x, 6 = 1.5x).
 *
 * Workbench step 6.0b (design section 2, "R1 in full"): the scale follows the
 * DPR exactly -- 1, 1.25, 1.5, 1.75, 2, 2.5, 3 -- rather than an integer ladder
 * a 1.5x laptop had to be rounded onto, and a touch device never goes under 2x.
 * The ratio is `density_percent`, PlatformWindow_ChromeDensityPercent: the
 * drawable-to-window ratio (devicePixelRatio on the web, which SDL reports
 * the same way), or where the backend has one coordinate space, the display's
 * own DPI when the platform states one worth trusting.
 *
 * What it is NOT any more is a function of the canvas. The ladder this
 * replaces stepped the chrome up by 500 points of window height, so a tall
 * window on a 1x display drew 2x chrome; that was room, and room is the
 * user's to spend: View > Chrome scale (editor_ui.h) asks for 200 % on such
 * a window, and Auto is the display. Counting density from the raw canvas is
 * still the failure to avoid -- the ratio is read from the platform, never
 * divided out of a canvas size.
 *
 * Clamped to what the chrome can draw (TORIRS_CHROME_SCALEQ_MIN..MAX) by the
 * snap itself.
 */
static int
main_dynamic_chrome_scale(
    int density_percent,
    int touch)
{
    assert(density_percent > 0);
    return ToriRSChromeScaleQ_FromDisplay(density_percent, touch);
}

/*
 * The chrome scale this frame asks for, in quarter units. Precedence: the env
 * pin (a dev working on scaled chrome from a 1x display; integer or decimal,
 * "1.5"), then the map editor's View > Chrome scale when it is not Auto (a
 * device-local preference, editor_prefs.ini), then the manifest's pin
 * (`[ui:boot] chrome_scale=`, quarter units since the boot manifest parsed
 * it), then `dynamic` (the display's ratio, above), then -- a manifest that
 * never asked -- the display's whole density as before, so a game lane's
 * chrome stays on the integer scales it has always drawn at.
 */
int
MainCanvas_ChromeScaleQ(
    struct App* app,
    struct PlatformWindow* platform,
    int cfg_chrome_scale)
{
    char const* forced = torirs_env_chrome_scale();
    int const touch = DeviceCaps_TouchUi(&app->device_caps) || DeviceCaps_TouchCamera(&app->device_caps);
    int q;

    if( forced && forced[0] )
    {
        static int said;
        q = ToriRSChromeScaleQ_Parse(forced);
        if( q > 0 )
            return q;
        if( !said )
            TORIRS_LOG("chrome: TORIRS_CHROME_SCALE must be 1..3 or a decimal such as 1.5, got '%s'\n", forced);
        said = 1;
    }
    if( cfg_chrome_scale > 0 )
    {
        q = cfg_chrome_scale;
        /* A manifest's pin is a size for the editor's desk, and "a touch
         * device never goes under 2x" holds for it as it does for Auto. */
        if( touch && q < TORIRS_CHROME_SCALEQ_TOUCH_MIN )
            q = TORIRS_CHROME_SCALEQ_TOUCH_MIN;
    }
    else
    {
        int canvas_percent;

        if( cfg_chrome_scale < 0 )
            q = main_dynamic_chrome_scale(PlatformWindow_ChromeDensityPercent(platform), touch);
        else
            q = PlatformWindow_PixelDensity(platform) * TORIRS_CHROME_SCALEQ_ONE;
        /*
         * The display's density is device pixels per chrome pixel. Chrome
         * drawn INTO the canvas is laid out in canvas pixels, and a game
         * lane's canvas is already presented at its layout percent (200% on a
         * 2x display): at the display's q it came out twice the size the
         * game's own interfaces are -- the plugin window "at 2x on the GL
         * lanes", which were the ones run in a real 2x window. So divide the
         * canvas's percent back out while the plugin page is drawn in it.
         * A page on a surface (the SDL strip, a DOM) keeps the display's q:
         * its pixels are the device's. A touch device is left as it was: its
         * canvas is fitted to the frame's rows and its chrome sized for a
         * finger (the 2x floor above), not for the display's density.
         */
        canvas_percent = App_ChromeCanvasPercent(app);
        if( !touch && canvas_percent > 100 )
        {
            q = (q * 100 + canvas_percent / 2) / canvas_percent;
            if( q < TORIRS_CHROME_SCALEQ_ONE )
                q = TORIRS_CHROME_SCALEQ_ONE;
        }
    }
    if( q > TORIRS_CHROME_SCALEQ_MAX )
        q = TORIRS_CHROME_SCALEQ_MAX;
    /* The editor's View > Chrome scale; Auto hands `q` back (and the View
     * menu's Auto row names it). A View row under 2x on a touch device is
     * held at 2x there too. */
    return App_MapEditorChromeScaleFor(app, q, touch);
}

/*
 * Set the chrome to quarter scale `q`, the scale asked for.
 *
 * The NATIVE draw path takes q exactly: App_SetChromeScaleQ sets both chrome
 * models' layout and the bridge, which registers the bake's faces and skin
 * at q (ToriRSChromeBake_Face / _Skin: the tiers at 100, 200 and 300 %, the
 * vector face's hinted atlases and the area-averaged images between), so
 * 125, 150 and 175 % draw at 125, 150 and 175 %.
 *
 * A DOM presentation of the plugin window zooms by CSS and draws q too: it
 * is told q over the window's own density (ToriRSChrome_SetPageScale),
 * because its CSS pixel is already that many device pixels -- at Auto it
 * draws unzoomed, at the physical size the canvas chrome has.
 *
 * The text-rendering mode rides along (App_SetChromeTextSmooth): at a
 * fractional q the native path draws the vector face either way; at 1x, 2x
 * and 3x the bitmap tiers unless "smooth always" is on. @return 1 if
 * anything moved.
 */
int
MainCanvas_ChromeScaleApply(
    struct App* app,
    struct PlatformWindow* platform,
    int q)
{
    /* View > Text rendering, the device-local setting beside the scale: the
     * native path draws the vector face at every scale under "smooth always"
     * (App_SetChromeTextSmooth: the bridge's faces and the font ids), a DOM
     * hears it with SCALE and draws the vector web fonts. No metric moves. */
    int const smooth = App_MapEditorTextSmooth(app);
    int changed;

    changed = App_SetChromeScaleQ(app, q);
    changed |= App_SetChromeTextSmooth(app, smooth);
    ToriRSChrome_SetPageScale(&app->plugin_win->ui, q, PlatformWindow_ChromeDensityPercent(platform));
    return changed;
}

/*
 * Close the frame's whole-tree scan meter (@see UITREE_SCAN_METER).
 *
 * A steady frame that walked the tree more than the budget is the failure
 * that cost the Stone Drawer 55 ms a frame on the phone and 1 ms on the
 * desktop, where nobody saw it. It is reported the first time each site
 * does it, in every build; a debug build asserts, and
 * TORIRS_SCAN_METER_STRICT=1 aborts an optimised one (the gate's lever).
 * TORIRS_SCAN_METER_TRACE=1 prints every frame's reading; =2 adds every
 * site that scanned in it.
 */
/* ------------------------------------------------------------ runner split
 *
 * The host's half of the runner camera split (struct App_ViewSplit,
 * app_render.c). Which client presents, which lane may carry the second view,
 * the offscreen runner frame before the presented one, and two proof knobs.
 */

/* Which lanes carry a second view. The software lane is the offscreen frame's
 * own and is proved headless; OpenGL 3 is built here and shares the presented
 * half only (the offscreen frame is always software, its scene queue set
 * aside) -- built, not run here (no GL context under SDL's dummy driver). The
 * others are not built or tested by this seam: refused with a message. */
static char const*
main_view_split_lane_refusal(enum ToriRS_RendererKind kind)
{
    if( MainRenderer_IsSoftware(kind) || kind == TORIRS_RENDERER_KIND_OPENGL3 ||
        kind == TORIRS_RENDERER_KIND_OPENGL3_DEPTH || kind == TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING ||
        kind == TORIRS_RENDERER_KIND_OPENGL3_OS241TFA )
        return NULL;
    return "the active renderer (D3D9, GLES or WebGL) is not built or tested with a second view: "
           "one view, the script moves the presented camera (runner_view_split)";
}

/* Once per loop iteration, before the presented draw. The lane is re-judged
 * only when it changes; everything else is one branch while detached. */
void
MainCanvas_ViewSplitStep(struct MainHost* host, int committed)
{
    assert(host);
    static enum ToriRS_RendererKind judged = (enum ToriRS_RendererKind)-1;

    if( judged != host->renderer.active )
    {
        judged = host->renderer.active;
        host->app.world_views.split.lane_refusal = main_view_split_lane_refusal(host->renderer.active);
        if( host->app.world_views.split.attached && host->app.world_views.split.lane_refusal )
        {
            TORIRS_REPORT("view-split: %s; detaching\n", host->app.world_views.split.lane_refusal);
            App_ViewDetachPlayerClient(&host->app);
        }
    }
    if( !host->app.world_views.split.attached )
        return;
    App_ViewSplitBeforePresent(&host->app, committed);
}

/*
 * TORIRS_VIEW_TRACE=<path>: one line per loop iteration while a script's view
 * is attached -- both views' poses and pointers, the switch and the counters
 * -- the per-frame STATE the split's proofs diff. Nothing while detached.
 */
void
MainCanvas_ViewSplitTrace(struct MainHost* host)
{
    assert(host);
    static int resolved = 0;
    static FILE* trace = NULL;
    struct App_WorldView const* runner;
    struct App_WorldView const* watcher;

    if( !host->app.world_views.split.attached )
        return;
    if( !resolved )
    {
        char const* path = getenv("TORIRS_VIEW_TRACE");
        resolved = 1;
        if( path && path[0] )
        {
            trace = fopen(path, "w");
            if( !trace )
                TORIRS_ERR("TORIRS_VIEW_TRACE: cannot open %s\n", path);
        }
    }
    if( !trace )
        return;
    runner = &host->app.world_views.views[APP_VIEW_RUNNER];
    watcher = &host->app.world_views.views[APP_VIEW_PLAYER_CLIENT];
    fprintf(
        trace,
        "frame=%ld tick=%d interact=%d runner=%d,%d,%d,%d,%d,%d,%d ptr=%d,%d watcher=%d,%d,%d,%d,%d,%d,%d "
        "ptr=%d,%d offscreen=%llu presented=%llu delivered=%llu dropped=%llu held=%llu menus=%d,%d\n",
        host->harness.frame_count,
        host->app.world ? (int)(host->app.world->cycle / APP_SERVER_TICK_LOGIC_CYCLES) : 0,
        host->app.world_views.split.interact,
        runner->orbit.yaw,
        runner->orbit.pitch,
        runner->world_cam_zoom,
        runner->world_camera.yaw,
        runner->world_camera_pos.x,
        runner->world_camera_pos.y,
        runner->world_camera_pos.z,
        runner->world_mouse_x,
        runner->world_mouse_y,
        watcher->orbit.yaw,
        watcher->orbit.pitch,
        watcher->world_cam_zoom,
        watcher->world_camera.yaw,
        watcher->world_camera_pos.x,
        watcher->world_camera_pos.y,
        watcher->world_camera_pos.z,
        watcher->world_mouse_x,
        watcher->world_mouse_y,
        (unsigned long long)host->app.world_views.split.offscreen_frames,
        (unsigned long long)host->app.world_views.split.presented_frames,
        (unsigned long long)host->app.world_views.split.physical_delivered,
        (unsigned long long)host->app.world_views.split.physical_dropped,
        (unsigned long long)host->app.world_views.split.physical_held,
        runner->minimenu->visible ? 1 : 0,
        watcher->minimenu->visible ? 1 : 0);
    fflush(trace);
}

/*
 * PROOF KNOBS for the split (headless, on the virtual clock). Both push onto
 * the PHYSICAL bus -- where the window's own events land after the platform
 * layer translates them -- so they take the same drain, filter and input path
 * a person's mouse and keys do.
 *
 * Frames count from the moment a script's view attaches (nothing is pushed
 * while detached).
 *
 * TORIRS_VIEW_SIM_ORBIT="start,end": from loop iteration `start` to `end`, a
 * watcher who never stops moving the camera: an arrow key held 60 frames left
 * then 60 right, a wheel notch every 37 frames (in, then out), and the pointer
 * circling the viewport every frame.
 *
 * TORIRS_VIEW_SIM_EVENTS="frame:op:a:b:c;...": one physical event per entry.
 * ops: move:x:y, click:button:x:y (press now, release next frame),
 * key:code (press now, release next frame), wheel:notches,
 * interact:0|1 (the switch, as its button would set it).
 */
void
MainCanvas_ViewSplitSim(struct MainHost* host)
{
    assert(host);
    static int resolved = 0;
    static long orbit_start = -1;
    static long orbit_end = -1;
    static char const* events = NULL;
    static int release_button = 0;
    static int release_x = 0;
    static int release_y = 0;
    static int release_key = -1;

    if( !resolved )
    {
        char const* orbit = getenv("TORIRS_VIEW_SIM_ORBIT");
        resolved = 1;
        if( orbit )
            (void)sscanf(orbit, "%ld,%ld", &orbit_start, &orbit_end);
        events = getenv("TORIRS_VIEW_SIM_EVENTS");
    }
    static long attached_at = -1;
    long frame;

    if( orbit_start < 0 && !events && !release_button && release_key < 0 )
        return;
    /* Frames count from the attach: a script's view exists only from there,
     * and a run's login takes however long it takes. */
    if( !host->app.world_views.split.attached )
    {
        attached_at = -1;
        return;
    }
    if( attached_at < 0 )
        attached_at = host->harness.frame_count;
    frame = host->harness.frame_count - attached_at;
    if( release_button )
    {
        CmdBus_PushMouseButton(&host->bus, TORIRS_CMD_INPUT_MOUSE_UP, (uint8_t)release_button, (int16_t)release_x,
            (int16_t)release_y);
        release_button = 0;
    }
    if( release_key >= 0 )
    {
        CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)release_key);
        release_key = -1;
    }
    if( orbit_start >= 0 && frame >= orbit_start && frame <= orbit_end )
    {
        long const phase = (frame - orbit_start) % 120;
        double const angle = (double)(frame - orbit_start) * 0.05;
        if( phase == 0 )
        {
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, TORIRSK_RIGHT);
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_LEFT);
        }
        else if( phase == 60 )
        {
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, TORIRSK_LEFT);
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_RIGHT);
        }
        if( (frame - orbit_start) % 37 == 0 )
            CmdBus_PushMouseWheel(&host->bus, ((frame - orbit_start) / 37) % 2 ? -1 : 1);
        CmdBus_PushMouseMove(
            &host->bus, (int16_t)(256 + (int)(120.0 * cos(angle))), (int16_t)(170 + (int)(80.0 * sin(angle))));
        if( frame == orbit_end )
        {
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, TORIRSK_LEFT);
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_UP, TORIRSK_RIGHT);
        }
    }
    while( events && *events )
    {
        long at = -1;
        char op[16] = { 0 };
        int a = 0;
        int b = 0;
        int c = 0;
        int fields = sscanf(events, "%ld:%15[a-z]:%d:%d:%d", &at, op, &a, &b, &c);
        char const* next;

        if( fields < 2 )
        {
            TORIRS_ERR("TORIRS_VIEW_SIM_EVENTS: cannot parse at '%s'; the rest is ignored\n", events);
            events = NULL;
            break;
        }
        if( at > frame )
            break;
        if( strcmp(op, "move") == 0 )
            CmdBus_PushMouseMove(&host->bus, (int16_t)a, (int16_t)b);
        else if( strcmp(op, "click") == 0 )
        {
            CmdBus_PushMouseMove(&host->bus, (int16_t)b, (int16_t)c);
            CmdBus_PushMouseButton(&host->bus, TORIRS_CMD_INPUT_MOUSE_DOWN, (uint8_t)a, (int16_t)b, (int16_t)c);
            release_button = a;
            release_x = b;
            release_y = c;
        }
        else if( strcmp(op, "key") == 0 )
        {
            CmdBus_PushKey(&host->bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)a);
            release_key = a;
        }
        else if( strcmp(op, "wheel") == 0 )
            CmdBus_PushMouseWheel(&host->bus, (int16_t)a);
        else if( strcmp(op, "interact") == 0 )
            App_ViewSetInteract(&host->app, a);
        TORIRS_REPORT("view-sim: frame=%ld (since attach) %s %d %d %d\n", frame, op, a, b, c);
        next = strchr(events, ';');
        events = next ? next + 1 : NULL;
    }
}

/* Reconcile the presentation surfaces with the canvas the drain just
 * settled on. The canvas is the authority (App_SetCanvasSize clamps it to a
 * floor the window does not respect), so the backbuffer is sized from it
 * and never from the raw window — App_Render writes exactly
 * UITREE_LAYOUT_ROOT_W x _H ints, so any disagreement here is a buffer
 * overrun rather than a cosmetic bug. Below the floor the window letterboxes
 * the clamped canvas, which is also what fixed mode does. */
void
MainCanvas_Reconcile(struct MainHost* host)
{
    assert(host);
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_SURFACE_SYNC)
    {
        /*
         * The touch marker is sized in POINTS, so it follows the DISPLAY's
         * density and not the chrome ladder below.
         *
         * Those are two different questions, and the ladder answers the other
         * one: it asks how much ROOM there is and scales panels to fill it, so
         * on a large 1x window it returns 2 or 3 with no display density
         * involved at all. A marker has nothing to do with room -- it is sized
         * against the finger that made it -- so it takes the raw density and
         * lets the chrome take the product. Idempotent, and unconditional for
         * the same reason the block below is: a window dragged onto a display
         * of a different density raises no event that says so.
         */
        ToriRSInkwell_SetDensity(PlatformWindow_PixelDensity(host->platform));

        /*
         * On this platform the pointer IS a finger, so the finger may turn the
         * camera whatever the revision's desktop `controls=` list says.
         *
         * Set here rather than compiled into app.c so a desktop run can turn it
         * on -- a touchscreen laptop, or a test that wants the gesture without
         * a phone -- and so app.c is left stating the rule instead of the
         * platform. @see platform/device_caps.h.
         */
#if defined(TORIRS_PLATFORM_ANDROID)
        DeviceCaps_SetTouchCamera(&host->app.device_caps, 1);
#elif defined(TORIRS_PLATFORM_WEB)
        DeviceCaps_SetTouchCamera(&host->app.device_caps, PlatformWeb_MobileDevice() != 0);
#endif
        /*
         * touch_ui is NOT set here any more, and neither is touch_scroll.
         *
         * Both are resolved in App_Init, beside the clientscript identity
         * they follow. This block runs from the frame loop, which is after
         * PluginHost_Start, so the capability a plugin reads at on_start --
         * the only place a key declaration can be made -- was false on every
         * lane and true from frame one onwards, with nobody listening by
         * then. Measured: CAPPROBE at=start touch=0, at=frame60 touch=1.
         */

        /* Cheap and unconditional: a window dragged from a Retina display to
         * an ordinary one changes density with no event that says so, and
         * App_SetChromeScale returns immediately when nothing moved. */
        /* Every frame, whatever pinned it: a drag onto a display of a
         * different ratio re-picks the scale (dynamic, unset), and the
         * editor's View > Chrome scale lands the frame after it was chosen.
         * A pin re-derives the same value and changes nothing. */
        {
            int const q = MainCanvas_ChromeScaleQ(&host->app, host->platform, host->app.cfg.chrome_scale);
            if( MainCanvas_ChromeScaleApply(&host->app, host->platform, q) && getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_LOG(
                    "chrome: scale %d%% (canvas %dx%d, display %d%%)\n",
                    ToriRSChromeScaleQ_Percent(q),
                    UITREE_LAYOUT_ROOT_W,
                    UITREE_LAYOUT_ROOT_H,
                    PlatformWindow_ChromeDensityPercent(host->platform));
        }
        /*
         * The layout is the pointer's space and the frame's shape; the
         * buffer is what the renderer draws. A GPU renderer sizes its own
         * target from the same arithmetic (ClientScale_Present), so only the
         * software buffer is sized here -- to the render size, which is the
         * layout only at 100% interface scaling.
         */
        PlatformWindow_SetLayoutSize(host->platform, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        {
            int buffer_w = UITREE_LAYOUT_ROOT_W;
            int buffer_h = UITREE_LAYOUT_ROOT_H;
            bool gpu = false;
#if defined(TORIRS_HAVE_D3D9)
            gpu = gpu || host->renderer.d3d9;
#endif
#if defined(TORIRS_HAVE_GL3)
            gpu = gpu || host->renderer.gl3;
#endif
#if defined(TORIRS_HAVE_GLES2)
            gpu = gpu || host->renderer.gles2;
#endif
            if( !gpu )
                MainRenderer_SoftwareBufferSize(&host->app, host->platform, &buffer_w, &buffer_h);
            PlatformWindow_Resize(host->platform, buffer_w, buffer_h);
        }
#if defined(TORIRS_HAVE_D3D9)
        if( host->renderer.d3d9 )
            ToriPlatformWin32_Renderer_D3D9_SetViewport(host->renderer.d3d9, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GL3)
        if( host->renderer.gl3 )
            ToriPlatformSDL2_Renderer_GL3_SetViewport(host->renderer.gl3, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GLES2)
        if( host->renderer.gles2 )
            ToriPlatformAndroid_Renderer_GLES2_SetViewport(host->renderer.gles2, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_WEBGL2)
        if( host->renderer.webgl2 )
            ToriPlatformWeb_Renderer_WebGL2_SetViewport(host->renderer.webgl2, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_WEBGL1)
        if( host->renderer.webgl1 )
            ToriPlatformWeb_Renderer_WebGL1_SetViewport(host->renderer.webgl1, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
#if defined(TORIRS_HAVE_GLES3)
        if( host->renderer.gles3 )
            ToriPlatformAndroid_Renderer_GLES3_SetViewport(host->renderer.gles3, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
#endif
    }
}

/* Fixed mode: script 5355 carves the popout strip from the canvas. Grow the
 * canvas by the measured strip so the classic frame stays APP_CANVAS_MIN_W
 * and the strip sits outside it. Must run after App_RunOnce so open/close
 * layout (5354) has already widened/collapsed the strip. The next frame's
 * drain/resize/present picks up the new size. */
void
MainCanvas_AfterRun(struct MainHost* host)
{
    assert(host);
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_WINDOW_SYNC)
    {
        /* "Interface scaling" (device option 27) on a RESIZABLE lane shrinks the
         * canvas the window is letterboxed from, so it is a canvas change and
         * nothing else — no window call, and no bus round trip, because the
         * click that caused it is already in the recorded stream and the canvas
         * is a pure function of it and the window size. The surface reconcile
         * at the top of the next frame picks up the new backbuffer size.
         *
         * A FIXED lane cannot shrink its canvas, so the branch below grows the
         * window instead. */
        /* The display the window is on, before the scale is synced against it:
         * a window dragged to a monitor of another density re-lays out in the
         * same frame. */
        App_SetDisplayDensity(&host->app, PlatformWindow_DisplayDensityPercent(host->platform));
        App_SyncClientScale(&host->app);

        /* The inset sync runs first and unconditionally: a `&&`/`||` that
         * short-circuited past it would stop the strip from ever measuring. */
        int const fixed_inset_changed =
            App_WindowMode(&host->app) == CS2VM_WINDOW_MODE_FIXED ? App_SyncFixedChromeInset(&host->app) : 0;
        if( App_WindowMode(&host->app) == CS2VM_WINDOW_MODE_FIXED &&
            (fixed_inset_changed || host->app.host.client_scale_dirty) )
        {
            int const window_w = App_FixedWindowWidth(&host->app);
            int const window_h = App_FixedWindowHeight(&host->app);
            host->app.host.client_scale_dirty = false;
            /*
             * Clearing the follow gate IS the snap: with follow=false the
             * platform states the floor and sizes the window to it, in that
             * order, and it is the one path that caps both at the display.
             * The frame times the interface scale is not a size any display
             * has to hold -- at 300% it is 2295x1509 points, and the window
             * that came back from a screen change was larger than the desk,
             * with a minimum size to match. @see platform_window.h.
             *
             * It also has to run BEFORE anything else resizes the window:
             * leaving resizable is where the platform records the size to
             * hand back on the way in again (`resizable_w`), and it records
             * what SDL reports at that moment. A snap first meant it read the
             * already-snapped 765x503, remembered nothing, and a later return
             * to resizable restored the fixed frame's size instead of the
             * window the user had. Visible the moment a lane pins fixed
             * before a resizable plugin frame commits: the Modern Resizable
             * layout came up in a 765x503 window on a 1200x800 desktop.
             */
            PlatformWindow_SetCanvasFollowsWindow(host->platform, &host->bus, false, window_w, window_h);
            if( getenv("TORIRS_RESIZE_DEBUG") )
                TORIRS_REPORT(
                    "fixed-chrome: canvas %dx%d window %dx%d (scale %d%%)\n",
                    UITREE_LAYOUT_ROOT_W,
                    UITREE_LAYOUT_ROOT_H,
                    window_w,
                    window_h,
                    RS_CS2Host_UiScalePercent(&host->app.host));
        }
        /*
         * Resizable mode: the SAME strip, carved from a canvas nobody grew.
         *
         * Both resizable toplevels dock interface 728's rail inside the canvas
         * and lay themselves out beside it, so a window at the 765x503 minimum
         * gave the frame 723 columns -- below the floor the whole frame is
         * authored to, and the chatbox ran under the sidebar. The floor is the
         * frame's, so the WINDOW has to carry the strip on top of it at 100%;
         * when it is too small for that, ask the window for it, exactly as the
         * fixed branch does. A window that refuses (maximised, or no room on
         * the display) lays the frame out in what it has.
         *
         * The floor is the frame at the CHOSEN interface scale, and it is the
         * window's minimum as well as a growth: at 100% only, a 200% scale on
         * a Retina display laid the login screen out in a quarter of itself.
         * The platform caps it at the display; what that leaves short, the
         * layout lowers the scale for (platform/client_scale.h rule 5).
         *
         * The window is asked in points: on a 2x display the two differ by the
         * density, and asking for pixels there would double a window that only
         * needed 42 more columns.
         */
        else
        {
            int floor_w = 0;
            int floor_h = 0;
            if( App_ResizableWindowFloor(&host->app, &floor_w, &floor_h) )
            {
                int const density = PlatformWindow_DisplayDensityPercent(host->platform);
                assert(density > 0);
                PlatformWindow_SetGameAreaFloor(
                    host->platform,
                    (int)(((long long)floor_w * 100 + density - 1) / density),
                    (int)(((long long)floor_h * 100 + density - 1) / density));
            }
        }

        /*
         * A clientscript changed the window mode (the Display panel's client-mode
         * dropdown is [clientscript,settings_client_mode], and its whole body is
         * setwindowmode + setdefaultwindowmode). The App cannot act on it — it has
         * no window — so the shell does:
         *
         *   resizable -> the canvas tracks the window from now on, starting with
         *                the size the window already is
         *   fixed     -> stop tracking and pin the canvas back to the fixed frame,
         *                which the window then letterboxes
         *
         * Both go out as TORIRS_CMD_WINDOW_RESIZE rather than a direct call, so a
         * mode flip is in the recorded stream and replays at the frame it happened.
         */
        {
            int keyboard_on = 0;
            if( App_TakeTextInputChange(&host->app, &keyboard_on) )
                PlatformWindow_SetTextInput(host->platform, keyboard_on);
        }
        {
            /* The login form for a browser's password manager: only changes
             * cross, and only the browser does anything with them. */
            struct PlatformCredentialForm credential_form;
            if( App_TakeCredentialForm(&host->app, &credential_form) )
                PlatformWindow_SetCredentialForm(host->platform, &credential_form);
        }
        {
            char url[512];
            if( App_TakeOpenUrl(&host->app, url, (int)sizeof(url)) )
            {
                /* A replay's URL_OPEN is what a server once sent the session
                 * that was recorded. Playing it back must not act on the
                 * viewer's browser: every headless replay run opened a tab. */
                if( host->rsprox_replay.path )
                    TORIRS_LOG("replay: URL_OPEN dropped '%s'\n", url);
                else
                    PlatformWindow_OpenUrl(host->platform, url);
            }
        }
        {
            /*
             * TORIRS_SHOT_TICKS=<t1,t2,...> with TORIRS_SHOT_TICK_PREFIX=<path>:
             * photograph the presented frame once the server tick counter has
             * reached each tick, to <path>_<tick>.bmp. Keyed by tick rather than
             * by frame (TORIRS_PRESENT_BMP_FRAME) so two runs that applied the
             * same packets at different frames -- a background rebuild's hold
             * moves every later packet -- are photographed at the same state.
             * Diagnostics.
             */
            static char const* ticks = NULL;
            static int ticks_read;
            if( !ticks_read )
            {
                ticks_read = 1;
                ticks = getenv("TORIRS_SHOT_TICKS");
            }
            while( ticks && *ticks )
            {
                long const tick = strtol(ticks, NULL, 10);
                char path[1024];

                if( (long)RS_ServerTick_Serial(&host->app.server_tick) < tick || !App_WorldSettled(&host->app) )
                    break;
                snprintf(
                    path,
                    sizeof(path),
                    "%s_%ld.bmp",
                    getenv("TORIRS_SHOT_TICK_PREFIX") ? getenv("TORIRS_SHOT_TICK_PREFIX") : "shot",
                    tick);
                PlatformWindow_RequestCapture(host->platform, path);
                TORIRS_LOG("shot_tick: tick %ld at server tick %u -> %s\n", tick, RS_ServerTick_Serial(&host->app.server_tick), path);
                ticks = strchr(ticks, ',');
                if( ticks )
                    ticks++;
                break;
            }
        }
        {
            /* The App's requests of the platform. */
            struct ToriRS_CmdHeader header;
            static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
            while( CmdBus_Pop(&host->platform_bus, &header, payload) )
            {
                if( header.type == TORIRS_CMD_PLATFORM_PLUGIN_CHROME )
                {
                    struct ToriRS_CmdPluginChrome request;
                    assert(header.length == sizeof(request));
                    memcpy(&request, payload, sizeof(request));
                    TORIRS_LOG("plugin chrome: platform asked for the %s\n",
                        request.style == TORIRS_PLUGIN_CHROME_EDGE_TAB ? "edge tab" : "sidebar");
                    PlatformWindow_PluginChromeShow(host->platform, request.style);
                }
                else if( header.type == TORIRS_CMD_PLATFORM_CORNER_YIELD )
                {
                    struct ToriRS_CmdCornerYield request;
                    assert(header.length == sizeof(request));
                    memcpy(&request, payload, sizeof(request));
                    TORIRS_LOG("plugin chrome: the game %s the tab's corner\n",
                        request.yield ? "takes" : "gives back");
                    PlatformWindow_PluginCornerYield(host->platform, request.yield);
                }
            }
        }
        /* The device lock's report and chat line (app/app_device_lock.h),
         * before the window mode drain so a refused switch never reaches it. */
        App_DeviceLockTick(&host->app);
        /* TORIRS_SCENE_EXPORT=<path> (app/app_scene_export.c): the scene's
         * geometry, once, ~150 frames after the load settles. */
        {
            static int scene_export_wait = -1;
            char const* export_path = torirs_env_scene_export();
            if( export_path && scene_export_wait != -2 && host->app.world && host->app.world->load_complete &&
                !App_AsyncPending(&host->app) )
            {
                if( scene_export_wait < 0 )
                    scene_export_wait = 150;
                else if( --scene_export_wait == 0 )
                {
                    App_SceneExport(&host->app, export_path);
                    scene_export_wait = -2;
                }
            }
        }
        {
            int new_mode = 0;
            if( App_TakeWindowModeChange(&host->app, &new_mode) )
            {
                bool const resizable = new_mode == CS2VM_WINDOW_MODE_RESIZABLE;
                TORIRS_LOG("windowmode: %s\n", resizable ? "resizable" : "fixed");
                /* Resizable reads these as the window's floor only; fixed
                 * snaps the window to them, so they carry the scale. */
                PlatformWindow_SetCanvasFollowsWindow(
                    host->platform,
                    &host->bus,
                    resizable,
                    resizable ? APP_CANVAS_MIN_W : App_FixedWindowWidth(&host->app),
                    resizable ? APP_CANVAS_MIN_H : App_FixedWindowHeight(&host->app));
                if( !resizable )
                    CmdBus_PushWindowResize(&host->bus, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
                /* Strip inset is applied next frame once layout has measured it. */
            }
            {
                int layout_mode = 0;
                if( App_TakeClientLayoutChange(&host->app, &layout_mode) )
                {
                    TORIRS_LOG("client_layout: mode=%d\n", layout_mode);
                    if( host->app.net && host->app.net->state == TORIRS_NET_GAME )
                    {
                        uint8_t nsbuf[32];
                        int nslen = net_out_window_status(
                            host->app.net->rev,
                            host->app.net->random_out,
                            nsbuf,
                            (int)sizeof(nsbuf),
                            layout_mode,
                            UITREE_LAYOUT_ROOT_W,
                            UITREE_LAYOUT_ROOT_H);
                        if( nslen > 0 )
                            ToriRS_Network_SendRaw(host->app.net, nsbuf, nslen);
                    }
                }
            }
        }
    }
}

