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

