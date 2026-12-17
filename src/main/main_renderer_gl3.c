#include "main/main_internal.h"
#include "render/renderer_launch.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_GL3)
/* The OpenGL 3 back end: ToriPlatformSDL2_Renderer_GL3 on the client's frame. */
static int
capture_from_gl3(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformSDL2_Renderer_GL3_ReadPixels((struct ToriPlatformSDL2_Renderer_GL3*)user, pixels, width, height) ? 1 : 0;
}

static bool
gl3_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.gl3 != NULL;
}

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
gl3_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const tfa = kind == TORIRS_RENDERER_KIND_OPENGL3_OS241TFA;
        bool const osrs = tfa || kind == TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING;
        /* The OSRS pass is a depth pass, but over the painter's world: its
         * translucent half replays the painter's order. */
        bool const depth = kind == TORIRS_RENDERER_KIND_OPENGL3_DEPTH;
        /* Post-TFA OSRS's texture projectors live in its own vertex, so its
         * handle is made for it; Sailing OSRS runs on the plain one. */
        host->renderer.gl3 = tfa ? ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                  : ToriPlatformSDL2_Renderer_GL3_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.gl3);
        bool const started =
            tfa    ? ToriPlatformSDL2_Renderer_GL3_Os241TfaInit(host->renderer.gl3, PlatformWindow_GLWindow(host->platform), host->app.scene)
            : osrs ? ToriPlatformSDL2_Renderer_GL3_Os235SailingInit(host->renderer.gl3, PlatformWindow_GLWindow(host->platform), host->app.scene)
                   : ToriPlatformSDL2_Renderer_GL3_Init(host->renderer.gl3, PlatformWindow_GLWindow(host->platform), host->app.scene, depth);
        if( !started )
        {
            TORIRS_ERR("GL3 renderer init failed\n");
            ToriPlatformSDL2_Renderer_GL3_Free(host->renderer.gl3);
            host->renderer.gl3 = NULL;
            return false;
        }
        /* The depth pass needs the app to stop collecting the visible set
         * through the tile wavefront and the opaque face-distance sort;
         * that is what TORIRS_WORLD_DEPTH selects. Same contract as D3D9. */
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
        /* The depth kind draws the editor's collision layers as world
         * geometry, depth-tested (gl3_ev_end_3d). */
        App_SetRendererWorldOverlay(&host->app, ToriRS_RendererKindDrawsWorldOverlay(kind));
        return true;
}

static void
gl3_stop(struct MainHost* host)
{
    assert(host);
    ToriPlatformSDL2_Renderer_GL3_Free(host->renderer.gl3);
    host->renderer.gl3 = NULL;
}

static void
gl3_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformSDL2_Renderer_GL3_SetViewport(host->renderer.gl3, width, height);
}

static void
gl3_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformSDL2_Renderer_GL3* const gl3 = host->renderer.gl3;

    assert(host);
    assert(p);
    assert(gl3);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;
    int const chrome_w = PlatformWindow_ChromeWidth(p->platform);
    int const chrome_h = PlatformWindow_ChromeHeight(p->platform);
    /* TORIRS_REBUILD_TIMING's host half (ToriPlatformSDL2_Renderer_GL3_TimingReport). */
    uint64_t const gl3_before_us = PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us;
    uint64_t gl3_build_us = 0u;
    uint64_t gl3_present_us;

    App_NoteFrameDrawn(p->app);
    ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(gl3, p->interface_scale_mode);
    ToriPlatformSDL2_Renderer_GL3_SetClientScaling(gl3, &p->client_scale);
    ToriPlatformSDL2_Renderer_GL3_SetHostRightInset(gl3, chrome_w);

    if( App_IsBooting(p->app, &progress) )
    {
        /* Post-login loading is a black screen with only the sentence
         * (-1 = clear only, no bar). The caption is the app's on every
         * lane -- App_BootBarCaption both picks the words and registers
         * the face in the scene the renderer resolves font ids against. */
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
            gl3, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( (gl3_build_us = PlatformWindow_TicksUs()),
             App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        gl3_build_us = PlatformWindow_TicksUs() - gl3_build_us;
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformSDL2_Renderer_GL3_SetPick(
                gl3, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
        }
        ToriPlatformSDL2_Renderer_GL3_SetFrameElapsed(
            gl3, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
        if( p->world_osrs == MAIN_OS241TFA )
            ToriPlatformSDL2_Renderer_GL3_Os241TfaRenderFrame(gl3, &frame);
        else if( p->world_osrs == MAIN_OS235SAILING )
            ToriPlatformSDL2_Renderer_GL3_Os235SailingRenderFrame(gl3, &frame);
        else
            ToriPlatformSDL2_Renderer_GL3_RenderFrame(gl3, &frame);
        if( torirs_env_frame_debug() )
            TORIRS_LOG(
                "frame: draws element=%d terrain=%d dropped not_live=%d no_model=%d\n",
                frame.dbg_emit_element,
                frame.dbg_emit_terrain,
                frame.dbg_drop_not_live,
                frame.dbg_drop_no_model);
        if( pick_armed )
        {
            App_PickFinish(p->app, ToriPlatformSDL2_Renderer_GL3_PickHits(gl3));
        }
    }
#if !defined(__APPLE__)
    if( chrome_w > 0 && chrome_h > 0 )
    {
        int const* pixels = PlatformWindow_ChromeTakeDirty(p->platform)
                                ? PlatformWindow_ChromePixels(p->platform)
                                : NULL;
        ToriPlatformSDL2_Renderer_GL3_DrawChromePixels(gl3, pixels, chrome_w, chrome_h);
    }
#else
    /* The Cocoa child WKWebView owns the reserved right inset directly;
     * there is no retained SDL chrome texture underneath it to composite. */
    (void)chrome_h;
#endif
    gl3_present_us = PlatformWindow_TicksUs();
    PlatformWindow_PresentGL(p->platform);
    ToriPlatformSDL2_Renderer_GL3_TimingReport(
        gl3, gl3_before_us, gl3_build_us, PlatformWindow_TicksUs() - gl3_present_us);
    /*
     * AFTER the swap, and that is measured rather than reasoned.
     *
     * Reading before it returns the clear colour on this stack: SDL's GL
     * context on macOS is Metal-backed and the frame is not resident in a
     * readable buffer until the swap flushes it. The spec argument for
     * reading first (the back buffer is defined up to the swap and
     * undefined after) describes an implementation this is not one of.
     *
     * RuneLite reads after its swapBuffers too, though not from the same
     * buffer -- rlawt's AWTContext.getBufferMode hands it GL_FRONT, or the
     * FBO's GL_COLOR_ATTACHMENT0 when it renders through one.
     */
    App_DrawComplete(p->app, capture_from_gl3, gl3);
}

/*
 * A held frame (a replay seek's): what the draw would have handed the
 * renderer, without the draw. Without this the held frame's
 * ToriDraw_SceneFrameEnd spent the scene's load events unread: the seek's
 * keyframe world never reached this lane (no world until the next rebuild, at
 * the commit before zones too), and with the static world sent as zones the
 * scene's next ZONE_DROP named a zone the renderer was never sent
 * (core/trspk_zone.h: an assert, a segfault without one). Only resource
 * commands come out of the queue; every GL3 handle takes those through
 * ToriPlatformSDL2_Renderer_GL3_Execute in its own vertex.
 */
static void
gl3_learn_held_frame(struct MainHost* host)
{
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    assert(host);
    assert(host->renderer.gl3);
    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
        ToriPlatformSDL2_Renderer_GL3_Execute(host->renderer.gl3, &command);
}

#if TORIRS_CLIENT_MONITOR
static void
gl3_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{
    assert(host);
    assert(host->renderer.gl3);
    assert(out);
    ToriPlatformSDL2_Renderer_GL3_MonitorInfo(host->renderer.gl3, &out->gpu, &out->gpu_version, &out->gpu_bytes);
    /* A desktop GL context is not lost from under a running client; its
     * renderer keeps no such state, so it is the context that drew. */
    out->context = TORIRS_MONITOR_CONTEXT_LIVE;
    /* Until a sample lands on a frame with the context current. */
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_GL3 = {
    .name = "gl3",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_OPENGL3) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_OPENGL3_DEPTH) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_OPENGL3_OS241TFA),
    .sizes_own_target = true,
    .live = gl3_live,
    .start = gl3_start,
    .stop = gl3_stop,
    .set_viewport = gl3_set_viewport,
    .present_frame = gl3_present_frame,
    .present_retained = NULL,
    .learn_held_frame = gl3_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(gl3_monitor),
};

#endif /* TORIRS_HAVE_GL3 */
