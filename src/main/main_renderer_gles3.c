#include "main/main_internal.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_GLES3)
/* The OpenGL ES 3 back end: ToriPlatformAndroid_Renderer_GLES3 on the client's frame. */
static int
capture_from_gles3(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformAndroid_Renderer_GLES3_ReadPixels((struct ToriPlatformAndroid_Renderer_GLES3*)user, pixels, width, height) ? 1 : 0;
}

static bool
gles3_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.gles3 != NULL;
}

#if defined(TORIRS_HAVE_GLES3_DUALCORE)
/*
 * Wrap or unwrap the running GLES3 PAINTER in the dual-core lane, between two
 * frames: wanted when the launch named --gles3-dualcore or the saved
 * Dual-core setting (RS_CS2_DEVICEOPTION_DUAL_CORE) is on. The depth and
 * OSRS renderers have no adapter, so under them it is never made. As for
 * GLES2 (gles2_dualcore_follow): no restart either way, and the lane draws
 * inline while the world rebuild's worker thread has the second core.
 */
static void
gles3_dualcore_follow(
    struct MainHost* host,
    bool painter)
{
    bool want;

    assert(host);
    assert(host->renderer.gles3);
    want = painter &&
           (host->renderer.gles3_dualcore ||
            RS_CS2Host_GetOption(&host->app.host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_DUAL_CORE) != 0);
    if( want && !host->renderer.gles3_dualcore_lane )
        host->renderer.gles3_dualcore_lane = ToriPlatformAndroid_Renderer_GLES3_DualCore_New(
            ToriPlatformAndroid_Renderer_GLES3_Core(host->renderer.gles3));
    else if( !want && host->renderer.gles3_dualcore_lane )
    {
        ToriPlatformAndroid_Renderer_GLES3_DualCore_Free(host->renderer.gles3_dualcore_lane);
        host->renderer.gles3_dualcore_lane = NULL;
    }
    if( host->renderer.gles3_dualcore_lane )
        ToriPlatformAndroid_Renderer_GLES3_DualCore_SetHold(
            host->renderer.gles3_dualcore_lane, WorldRebuildJob_Threaded(&host->app.world_job) != 0);
}
#endif

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
gles3_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const depth = kind == TORIRS_RENDERER_KIND_GLES3_DEPTH;
        bool const sailing = kind == TORIRS_RENDERER_KIND_GLES3_OS235SAILING;
        bool const tfa = kind == TORIRS_RENDERER_KIND_GLES3_OS241TFA;
        bool started;
        /* Each OSRS renderer bakes the world in its own vertex, so its handle
         * is made for it. Its world is the painter's (TORIRS_WORLD_PAINTER):
         * the translucent pass replays that order. */
        host->renderer.gles3 = tfa       ? ToriPlatformAndroid_Renderer_GLES3_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                : sailing ? ToriPlatformAndroid_Renderer_GLES3_NewOs235Sailing(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                          : ToriPlatformAndroid_Renderer_GLES3_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.gles3);
        started = tfa       ? ToriPlatformAndroid_Renderer_GLES3_Os241TfaInit(host->renderer.gles3, PlatformWindow_GLWindow(host->platform), host->app.scene)
                  : sailing ? ToriPlatformAndroid_Renderer_GLES3_Os235SailingInit(host->renderer.gles3, PlatformWindow_GLWindow(host->platform), host->app.scene)
                  : depth   ? ToriPlatformAndroid_Renderer_GLES3_ZBufferInit(host->renderer.gles3, PlatformWindow_GLWindow(host->platform), host->app.scene)
                            : ToriPlatformAndroid_Renderer_GLES3_PainterInit(host->renderer.gles3, PlatformWindow_GLWindow(host->platform), host->app.scene);
        if( !started )
        {
            TORIRS_ERR("GLES3 renderer init failed\n");
            ToriPlatformAndroid_Renderer_GLES3_Free(host->renderer.gles3);
            host->renderer.gles3 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
#if defined(TORIRS_HAVE_GLES3_DUALCORE)
        gles3_dualcore_follow(host, kind == TORIRS_RENDERER_KIND_GLES3);
#endif
        return true;
}

static void
gles3_stop(struct MainHost* host)
{
    assert(host);
#if defined(TORIRS_HAVE_GLES3_DUALCORE)
    /* Before the renderer it wraps: the join must come first. */
    ToriPlatformAndroid_Renderer_GLES3_DualCore_Free(host->renderer.gles3_dualcore_lane);
    host->renderer.gles3_dualcore_lane = NULL;
#endif
    ToriPlatformAndroid_Renderer_GLES3_Free(host->renderer.gles3);
    host->renderer.gles3 = NULL;
}

static void
gles3_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformAndroid_Renderer_GLES3_SetViewport(host->renderer.gles3, width, height);
}

static void
gles3_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformAndroid_Renderer_GLES3* const gles3 = host->renderer.gles3;

    assert(host);
    assert(p);
    assert(gles3);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;

#if defined(TORIRS_HAVE_GLES3_DUALCORE)
    /* Between two frames: the setting may have moved since the last one. */
    gles3_dualcore_follow(host, p->world_osrs == MAIN_OSRS_NONE && !p->world_depth);
#endif
    App_NoteFrameDrawn(p->app);
    ToriPlatformAndroid_Renderer_GLES3_SetInterfaceScaleMode(gles3, p->interface_scale_mode);
    ToriPlatformAndroid_Renderer_GLES3_SetClientScaling(gles3, &p->client_scale);

    if( App_IsBooting(p->app, &progress) )
    {
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        if( p->world_osrs == MAIN_OS241TFA )
            ToriPlatformAndroid_Renderer_GLES3_Os241TfaDrawBootBar(
                gles3, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else if( p->world_osrs == MAIN_OS235SAILING )
            ToriPlatformAndroid_Renderer_GLES3_Os235SailingDrawBootBar(
                gles3, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else if( p->world_depth )
            ToriPlatformAndroid_Renderer_GLES3_ZBufferDrawBootBar(
                gles3, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else
            ToriPlatformAndroid_Renderer_GLES3_PainterDrawBootBar(
                gles3, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformAndroid_Renderer_GLES3_SetPick(
                gles3, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
        }
        ToriPlatformAndroid_Renderer_GLES3_SetFrameElapsed(
            gles3, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
        if( p->world_osrs == MAIN_OS241TFA )
            ToriPlatformAndroid_Renderer_GLES3_Os241TfaRenderFrame(gles3, &frame);
        else if( p->world_osrs == MAIN_OS235SAILING )
            ToriPlatformAndroid_Renderer_GLES3_Os235SailingRenderFrame(gles3, &frame);
        else if( p->world_depth )
            ToriPlatformAndroid_Renderer_GLES3_ZBufferRenderFrame(gles3, &frame);
#if defined(TORIRS_HAVE_GLES3_DUALCORE)
        else if( host->renderer.gles3_dualcore_lane )
            ToriPlatformAndroid_Renderer_GLES3_DualCore_RenderFrame(host->renderer.gles3_dualcore_lane, &frame);
#endif
        else
            ToriPlatformAndroid_Renderer_GLES3_PainterRenderFrame(gles3, &frame);
        if( torirs_env_frame_debug() )
            TORIRS_LOG(
                "frame: draws element=%d terrain=%d dropped not_live=%d no_model=%d\n",
                frame.dbg_emit_element,
                frame.dbg_emit_terrain,
                frame.dbg_drop_not_live,
                frame.dbg_drop_no_model);
        if( pick_armed )
        {
            App_PickFinish(p->app, ToriPlatformAndroid_Renderer_GLES3_PickHits(gles3));
        }
    }
    /* BEFORE the swap: the drawable's contents are undefined once it has
     * been presented, so this is the last instant the finished frame
     * exists to be read. */
    App_DrawComplete(p->app, capture_from_gles3, gles3);
    PlatformWindow_PresentGL(p->platform);
}

/*
 * A held frame (a replay seek's) on a renderer that learns its scene from its
 * draws: what the draw would have handed it, without the draw -- WebGL2's
 * webgl2_learn_held_frame, the twin. Without it the held frame's
 * ToriDraw_SceneFrameEnd spent the scene's load events unread: the seek's
 * keyframe world never reached this lane, and the scene's next ZONE_DROP
 * named a zone the renderer was never sent (core/trspk_zone.h). Only
 * resource commands come out of the queue; each GLES3 renderer takes them
 * through its own Execute.
 *
 * The dual-core lane needs no route of its own. Its worker computes model
 * stages only between ToriPlatformAndroid_Renderer_DualCore_RenderFrame's
 * arm and its join, and that call joins it (dualcore_join_worker) and
 * removes the stage source before it returns. This hook runs on the same
 * thread, from main_frame.c's held-frame branch, on a frame that called no
 * present_frame -- so never while the worker has a frame -- and the
 * painter's Execute is the one the lane's own ops->execute calls.
 */
static void
gles3_learn_held_frame(struct MainHost* host)
{
    struct ToriPlatformAndroid_Renderer_GLES3* gles3;
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    assert(host);
    gles3 = host->renderer.gles3;
    assert(gles3);
    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
    {
        if( MainRenderer_ActiveOsrs(host) == MAIN_OS241TFA )
            ToriPlatformAndroid_Renderer_GLES3_Os241TfaExecute(gles3, &command);
        else if( MainRenderer_ActiveOsrs(host) == MAIN_OS235SAILING )
            ToriPlatformAndroid_Renderer_GLES3_Os235SailingExecute(gles3, &command);
        else if( MainRenderer_ActiveIsDepth(host) )
            ToriPlatformAndroid_Renderer_GLES3_ZBufferExecute(gles3, &command);
        else
            ToriPlatformAndroid_Renderer_GLES3_PainterExecute(gles3, &command);
    }
}

#if TORIRS_CLIENT_MONITOR
static void
gles3_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{
    assert(host);
    assert(host->renderer.gles3);
    assert(out);
    ToriPlatformAndroid_Renderer_GLES3_MonitorInfo(host->renderer.gles3, &out->gpu, &out->gpu_version, &out->gpu_bytes);
    /* The renderer keeps no lost state of its own: EGL's loss surfaces as a
     * failed swap the platform recreates the surface for. */
    out->context = TORIRS_MONITOR_CONTEXT_LIVE;
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_GLES3 = {
    .name = "gles3",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES3) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES3_DEPTH) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES3_OS235SAILING) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_GLES3_OS241TFA),
    .sizes_own_target = false,
    .live = gles3_live,
    .start = gles3_start,
    .stop = gles3_stop,
    .set_viewport = gles3_set_viewport,
    .present_frame = gles3_present_frame,
    .present_retained = NULL,
    .learn_held_frame = gles3_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(gles3_monitor),
};

#endif /* TORIRS_HAVE_GLES3 */
