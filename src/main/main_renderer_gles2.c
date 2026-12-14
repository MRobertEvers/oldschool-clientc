#include "main/main_internal.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_GLES2)
/* The OpenGL ES 2 back end: ToriPlatformAndroid_Renderer_GLES2 on the client's frame. */
static int
capture_from_gles2(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformAndroid_Renderer_GLES2_ReadPixels((struct ToriPlatformAndroid_Renderer_GLES2*)user, pixels, width, height) ? 1 : 0;
}

static bool
gles2_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.gles2 != NULL;
}

#if defined(TORIRS_HAVE_GLES2_DUALCORE)
/*
 * Wrap or unwrap the running GLES2 renderer in the dual-core lane, between
 * two frames. Wanted when the launch named --gles2-dualcore(-zbuffer) --
 * either GLES2 kind, as that flag always has -- or else when the saved
 * Dual-core setting (RS_CS2_DEVICEOPTION_DUAL_CORE) is on and the painter
 * (kind 3) is drawing. The lane wraps the renderer without owning it, so
 * neither change restarts anything. Every frame the lane is also told whether
 * the world rebuild's worker thread has the second core
 * (WorldRebuildJob_Threaded): then it draws inline and its worker sleeps.
 */
static void
gles2_dualcore_follow(
    struct MainHost* host,
    bool depth)
{
    bool want;

    assert(host);
    assert(host->renderer.gles2);
    want = host->renderer.gles2_dualcore ||
           (!depth && RS_CS2Host_GetOption(&host->app.host, RS_CS2_OPTION_DEVICE,
                                           RS_CS2_DEVICEOPTION_DUAL_CORE) != 0);
    if( want && !host->renderer.gles2_dualcore_lane )
        host->renderer.gles2_dualcore_lane = ToriPlatformAndroid_Renderer_GLES2_DualCore_New(
            ToriPlatformAndroid_Renderer_GLES2_Core(host->renderer.gles2), depth);
    else if( !want && host->renderer.gles2_dualcore_lane )
    {
        ToriPlatformAndroid_Renderer_GLES2_DualCore_Free(host->renderer.gles2_dualcore_lane);
        host->renderer.gles2_dualcore_lane = NULL;
    }
    if( host->renderer.gles2_dualcore_lane )
        ToriPlatformAndroid_Renderer_GLES2_DualCore_SetHold(
            host->renderer.gles2_dualcore_lane, WorldRebuildJob_Threaded(&host->app.world_job) != 0);
}
#endif

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
gles2_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const depth = kind == TORIRS_RENDERER_KIND_GLES2_DEPTH;
        host->renderer.gles2 = ToriPlatformAndroid_Renderer_GLES2_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.gles2);
        if( !(depth ? ToriPlatformAndroid_Renderer_GLES2_ZBufferInit(host->renderer.gles2, PlatformWindow_GLWindow(host->platform), host->app.scene)
                    : ToriPlatformAndroid_Renderer_GLES2_PainterInit(
                          host->renderer.gles2, PlatformWindow_GLWindow(host->platform), host->app.scene)) )
        {
            TORIRS_ERR("GLES2 renderer init failed\n");
            ToriPlatformAndroid_Renderer_GLES2_Free(host->renderer.gles2);
            host->renderer.gles2 = NULL;
            return false;
        }
        /* Same contract as D3D9 and GL3: the depth pass needs the app to
         * stop collecting the visible set through the tile wavefront and
         * the opaque face-distance sort. */
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
        /* The lane wraps the renderer made here and keeps driving through
         * `gles2` for everything but the frame itself. */
        gles2_dualcore_follow(host, depth);
#endif
        return true;
}

static void
gles2_stop(struct MainHost* host)
{
    assert(host);
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
    /* Before the renderer it wraps: the join must come first. */
    ToriPlatformAndroid_Renderer_GLES2_DualCore_Free(host->renderer.gles2_dualcore_lane);
    host->renderer.gles2_dualcore_lane = NULL;
#endif
    ToriPlatformAndroid_Renderer_GLES2_Free(host->renderer.gles2);
    host->renderer.gles2 = NULL;
}

static void
gles2_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformAndroid_Renderer_GLES2_SetViewport(host->renderer.gles2, width, height);
}

static void
gles2_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformAndroid_Renderer_GLES2* const gles2 = host->renderer.gles2;

    assert(host);
    assert(p);
    assert(gles2);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;

#if defined(TORIRS_HAVE_GLES2_DUALCORE)
    /* Between two frames: the setting may have moved since the last one. */
    gles2_dualcore_follow(host, p->world_depth);
#endif
    App_NoteFrameDrawn(p->app);
    ToriPlatformAndroid_Renderer_GLES2_SetInterfaceScaleMode(gles2, p->interface_scale_mode);
    ToriPlatformAndroid_Renderer_GLES2_SetClientScaling(gles2, &p->client_scale);

    if( App_IsBooting(p->app, &progress) )
    {
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        if( p->world_depth )
            ToriPlatformAndroid_Renderer_GLES2_ZBufferDrawBootBar(
                gles2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else
            ToriPlatformAndroid_Renderer_GLES2_PainterDrawBootBar(
                gles2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformAndroid_Renderer_GLES2_SetPick(
                gles2, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
        }
        /* The dual-core lane renders this same renderer: told once. */
        ToriPlatformAndroid_Renderer_GLES2_SetFrameElapsed(
            gles2, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
        if( host->renderer.gles2_dualcore_lane )
            ToriPlatformAndroid_Renderer_GLES2_DualCore_RenderFrame(host->renderer.gles2_dualcore_lane, &frame);
        else
#endif
            if( p->world_depth )
                ToriPlatformAndroid_Renderer_GLES2_ZBufferRenderFrame(gles2, &frame);
            else
                ToriPlatformAndroid_Renderer_GLES2_PainterRenderFrame(gles2, &frame);
        if( torirs_env_frame_debug() )
            TORIRS_LOG(
                "frame: draws element=%d terrain=%d dropped not_live=%d no_model=%d\n",
                frame.dbg_emit_element,
                frame.dbg_emit_terrain,
                frame.dbg_drop_not_live,
                frame.dbg_drop_no_model);
        if( pick_armed )
        {
            App_PickFinish(p->app, ToriPlatformAndroid_Renderer_GLES2_PickHits(gles2));
        }
    }
    /*
     * BEFORE the swap, like D3D9 and unlike the desktop GL lane: an EGL
     * window surface's back buffer is undefined after eglSwapBuffers
     * (EGL_BUFFER_DESTROYED is the default swap behaviour), so this is
     * the last instant the finished frame exists to be read.
     */
    App_DrawComplete(p->app, capture_from_gles2, gles2);
    PlatformWindow_PresentGL(p->platform);
}

/*
 * A held frame (a replay seek's) on a renderer that learns its scene from its
 * draws: what the draw would have handed it, without the draw, as WebGL2
 * does (main_renderer_webgl2.c). Without it the held frame's
 * ToriDraw_SceneFrameEnd spent the scene's load events unread: the seek's
 * keyframe world never reached this lane, and the scene's next ZONE_DROP
 * named a zone the renderer was never sent (core/trspk_zone.h). Only
 * resource commands come out of the queue.
 *
 * Straight to the core, with or without the dual-core lane: the lane's own
 * execute op is this same core Execute (es2dc_painter_execute,
 * es2dc_zbuffer_execute), and its worker never runs outside the lane's
 * RenderFrame. The worker is woken only by the BEGIN_3D hook inside that
 * frame's command loop (ToriPlatformAndroid_Renderer_DualCore_Begin3D), and
 * RenderFrame joins it (dualcore_join_worker) and removes its stage source
 * before it returns; it reads the scene's scratch view, never the core. This
 * hook runs from main_frame.c on the same thread, on a frame step that drew
 * nothing (the branch beside MainRenderer_PresentFrame, not after it), so the
 * worker is parked on its wake condition throughout.
 */
static void
gles2_learn_held_frame(struct MainHost* host)
{
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    assert(host);
    assert(host->renderer.gles2);
    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
    {
        if( MainRenderer_ActiveIsDepth(host) )
            ToriPlatformAndroid_Renderer_GLES2_ZBufferExecute(host->renderer.gles2, &command);
        else
            ToriPlatformAndroid_Renderer_GLES2_PainterExecute(host->renderer.gles2, &command);
    }
}

#if TORIRS_CLIENT_MONITOR
static void
gles2_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{

    assert(host);
    assert(host->renderer.gles2);
    assert(out);
    /* The dual-core lane wraps this core and does not own it: the core's
     * pools are the GPU storage either way. */
    ToriPlatformAndroid_Renderer_GLES2_MonitorInfo(host->renderer.gles2, &out->gpu, &out->gpu_version, &out->gpu_bytes);
    out->context = TORIRS_MONITOR_CONTEXT_LIVE;
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_GLES2 = {
    .name = "gles2",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES2) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES2_DEPTH),
    .sizes_own_target = true,
    .live = gles2_live,
    .start = gles2_start,
    .stop = gles2_stop,
    .set_viewport = gles2_set_viewport,
    .present_frame = gles2_present_frame,
    .present_retained = NULL,
    .learn_held_frame = gles2_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(gles2_monitor),
};

#endif /* TORIRS_HAVE_GLES2 */
