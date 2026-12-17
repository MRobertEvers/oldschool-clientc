#include "main/main_internal.h"
#include "render/renderer_launch.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_WEBGL1)
#include <emscripten/html5.h>
#endif
#if defined(TORIRS_HAVE_WEBGL1)
/* The WebGL 1 back end: ToriPlatformWeb_Renderer_WebGL1 on the client's frame. */
static int
capture_from_webgl1(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWeb_Renderer_WebGL1_ReadPixels((struct ToriPlatformWeb_Renderer_WebGL1*)user, pixels, width, height) ? 1 : 0;
}

static bool
webgl1_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.webgl1 != NULL;
}

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
webgl1_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const depth = kind == TORIRS_RENDERER_KIND_WEBGL1_DEPTH;
        host->renderer.webgl1 = ToriPlatformWeb_Renderer_WebGL1_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.webgl1);
        if( !(depth
                  ? ToriPlatformWeb_Renderer_WebGL1_ZBufferInit(host->renderer.webgl1, PlatformWindow_GLWindow(host->platform), host->app.scene)
                  : ToriPlatformWeb_Renderer_WebGL1_PainterInit(
                        host->renderer.webgl1, PlatformWindow_GLWindow(host->platform), host->app.scene)) )
        {
            TORIRS_ERR("WebGL1 renderer init failed\n");
            ToriPlatformWeb_Renderer_WebGL1_Free(host->renderer.webgl1);
            host->renderer.webgl1 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
        /* The depth kind draws the editor's collision layers as world
         * geometry, depth-tested (es2z_draw_world_overlay). */
        App_SetRendererWorldOverlay(&host->app, ToriRS_RendererKindDrawsWorldOverlay(kind));
        return true;
}

static void
webgl1_stop(struct MainHost* host)
{
    assert(host);
    ToriPlatformWeb_Renderer_WebGL1_Free(host->renderer.webgl1);
    host->renderer.webgl1 = NULL;
}

static void
webgl1_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformWeb_Renderer_WebGL1_SetViewport(host->renderer.webgl1, width, height);
}

static void
webgl1_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformWeb_Renderer_WebGL1* const webgl1 = host->renderer.webgl1;

    assert(host);
    assert(p);
    assert(webgl1);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;

    App_NoteFrameDrawn(p->app);
    ToriPlatformWeb_Renderer_WebGL1_SetInterfaceScaleMode(webgl1, p->interface_scale_mode);
    ToriPlatformWeb_Renderer_WebGL1_SetClientScaling(webgl1, &p->client_scale);

    if( App_IsBooting(p->app, &progress) )
    {
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        if( p->world_depth )
            ToriPlatformWeb_Renderer_WebGL1_ZBufferDrawBootBar(
                webgl1, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else
            ToriPlatformWeb_Renderer_WebGL1_PainterDrawBootBar(
                webgl1, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformWeb_Renderer_WebGL1_SetPick(
                webgl1, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
        }
        ToriPlatformWeb_Renderer_WebGL1_SetFrameElapsed(
            webgl1, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
        if( p->world_depth )
            ToriPlatformWeb_Renderer_WebGL1_ZBufferRenderFrame(webgl1, &frame);
        else
            ToriPlatformWeb_Renderer_WebGL1_PainterRenderFrame(webgl1, &frame);
        if( torirs_env_frame_debug() )
            TORIRS_LOG(
                "frame: draws element=%d terrain=%d dropped not_live=%d no_model=%d\n",
                frame.dbg_emit_element,
                frame.dbg_emit_terrain,
                frame.dbg_drop_not_live,
                frame.dbg_drop_no_model);
        if( pick_armed )
        {
            App_PickFinish(p->app, ToriPlatformWeb_Renderer_WebGL1_PickHits(webgl1));
        }
    }
    /* BEFORE the swap: the drawable's contents are undefined once it has
     * been presented, so this is the last instant the finished frame
     * exists to be read. */
    App_DrawComplete(p->app, capture_from_webgl1, webgl1);
    PlatformWindow_PresentGL(p->platform);
}

/*
 * A held frame (a replay seek's, or a hidden tab's) on a renderer that learns
 * its scene from its draws: what the draw would have handed it, without the
 * draw, as WebGL2 does (main_renderer_webgl2.c). Without it the held frame's
 * ToriDraw_SceneFrameEnd spent the scene's load events unread: the seek's
 * keyframe world never reached this lane, and the scene's next ZONE_DROP
 * named a zone the renderer was never sent (core/trspk_zone.h). Only
 * resource commands come out of the queue; both renderers over the handle
 * take those through their own dispatch, the one the frame would have used.
 */
static void
webgl1_learn_held_frame(struct MainHost* host)
{
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    assert(host);
    assert(host->renderer.webgl1);
    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
    {
        if( MainRenderer_ActiveIsDepth(host) )
            ToriPlatformWeb_Renderer_WebGL1_ZBufferExecute(host->renderer.webgl1, &command);
        else
            ToriPlatformWeb_Renderer_WebGL1_PainterExecute(host->renderer.webgl1, &command);
    }
}

#if TORIRS_CLIENT_MONITOR
/* The unmasked GPU name, read once (MainMonitor_WebGLUnmasked). */
static char g_webgl1_unmasked[64];

static void
webgl1_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{

    assert(host);
    assert(host->renderer.webgl1);
    assert(out);
    ToriPlatformWeb_Renderer_WebGL1_MonitorInfo(host->renderer.webgl1, &out->gpu, &out->gpu_version, &out->gpu_bytes);
    out->context = emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context())
                       ? TORIRS_MONITOR_CONTEXT_LOST
                       : TORIRS_MONITOR_CONTEXT_LIVE;
    /* A browser's GL_RENDERER is "WebKit WebGL"; the GPU's own name comes
     * only through WEBGL_debug_renderer_info, where the browser exposes it. */
    if( out->gpu && main_monitor_webgl_unmasked(g_webgl1_unmasked, sizeof(g_webgl1_unmasked)) )
        out->gpu = g_webgl1_unmasked;
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_WebGL1 = {
    .name = "webgl1",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL1) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL1_DEPTH),
    .sizes_own_target = false,
    .live = webgl1_live,
    .start = webgl1_start,
    .stop = webgl1_stop,
    .set_viewport = webgl1_set_viewport,
    .present_frame = webgl1_present_frame,
    .present_retained = NULL,
    .learn_held_frame = webgl1_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(webgl1_monitor),
};

#endif /* TORIRS_HAVE_WEBGL1 */
