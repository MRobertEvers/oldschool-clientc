#include "main/main_internal.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_WEBGL2)
#include <emscripten/html5.h>
#endif
#if defined(TORIRS_HAVE_WEBGL2)
/* The WebGL 2 back end: ToriPlatformWeb_Renderer_WebGL2 on the client's frame. */
static int
capture_from_webgl2(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWeb_Renderer_WebGL2_ReadPixels((struct ToriPlatformWeb_Renderer_WebGL2*)user, pixels, width, height) ? 1 : 0;
}

static bool
webgl2_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.webgl2 != NULL;
}

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
webgl2_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const depth = kind == TORIRS_RENDERER_KIND_WEBGL2_DEPTH;
        bool const tfa = kind == TORIRS_RENDERER_KIND_WEBGL2_OS241TFA;
        bool const osrs = tfa || kind == TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING;
        /* Each OSRS renderer's world is baked in its own vertex, so its
         * handle is made for it. Its world is the painter's
         * (TORIRS_WORLD_PAINTER): the translucent pass replays that order. */
        host->renderer.webgl2 = tfa ? ToriPlatformWeb_Renderer_WebGL2_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                 : osrs
                     ? ToriPlatformWeb_Renderer_WebGL2_NewOs235Sailing(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                     : ToriPlatformWeb_Renderer_WebGL2_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.webgl2);
        if( !(tfa ? ToriPlatformWeb_Renderer_WebGL2_Os241TfaInit(host->renderer.webgl2, PlatformWindow_GLWindow(host->platform), host->app.scene)
              : osrs ? ToriPlatformWeb_Renderer_WebGL2_Os235SailingInit(host->renderer.webgl2, PlatformWindow_GLWindow(host->platform), host->app.scene)
              : depth
                  ? ToriPlatformWeb_Renderer_WebGL2_ZBufferInit(host->renderer.webgl2, PlatformWindow_GLWindow(host->platform), host->app.scene)
                  : ToriPlatformWeb_Renderer_WebGL2_PainterInit(
                        host->renderer.webgl2, PlatformWindow_GLWindow(host->platform), host->app.scene)) )
        {
            TORIRS_ERR("WebGL2 renderer init failed\n");
            ToriPlatformWeb_Renderer_WebGL2_Free(host->renderer.webgl2);
            host->renderer.webgl2 = NULL;
            return false;
        }
        /* Same contract as every other GPU renderer: the depth pass needs the
         * app to stop collecting the visible set through the tile wavefront
         * and the opaque face-distance sort. */
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
        return true;
}

static void
webgl2_stop(struct MainHost* host)
{
    assert(host);
    ToriPlatformWeb_Renderer_WebGL2_Free(host->renderer.webgl2);
    host->renderer.webgl2 = NULL;
}

static void
webgl2_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformWeb_Renderer_WebGL2_SetViewport(host->renderer.webgl2, width, height);
}

static void
webgl2_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformWeb_Renderer_WebGL2* const webgl2 = host->renderer.webgl2;

    assert(host);
    assert(p);
    assert(webgl2);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;

    App_NoteFrameDrawn(p->app);
    ToriPlatformWeb_Renderer_WebGL2_SetInterfaceScaleMode(webgl2, p->interface_scale_mode);
    ToriPlatformWeb_Renderer_WebGL2_SetClientScaling(webgl2, &p->client_scale);

    if( App_IsBooting(p->app, &progress) )
    {
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        if( p->world_osrs == MAIN_OS241TFA )
            ToriPlatformWeb_Renderer_WebGL2_Os241TfaDrawBootBar(
                webgl2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else if( p->world_osrs == MAIN_OS235SAILING )
            ToriPlatformWeb_Renderer_WebGL2_Os235SailingDrawBootBar(
                webgl2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else if( p->world_depth )
            ToriPlatformWeb_Renderer_WebGL2_ZBufferDrawBootBar(
                webgl2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
        else
            ToriPlatformWeb_Renderer_WebGL2_PainterDrawBootBar(
                webgl2, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformWeb_Renderer_WebGL2_SetPick(
                webgl2, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
        }
        ToriPlatformWeb_Renderer_WebGL2_SetFrameElapsed(
            webgl2, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
        {
            if( p->world_osrs == MAIN_OS241TFA )
                ToriPlatformWeb_Renderer_WebGL2_Os241TfaRenderFrame(webgl2, &frame);
            else if( p->world_osrs == MAIN_OS235SAILING )
                ToriPlatformWeb_Renderer_WebGL2_Os235SailingRenderFrame(webgl2, &frame);
            else if( p->world_depth )
                ToriPlatformWeb_Renderer_WebGL2_ZBufferRenderFrame(webgl2, &frame);
            else
                ToriPlatformWeb_Renderer_WebGL2_PainterRenderFrame(webgl2, &frame);
        }
        if( torirs_env_frame_debug() )
            TORIRS_LOG(
                "frame: draws element=%d terrain=%d dropped not_live=%d no_model=%d\n",
                frame.dbg_emit_element,
                frame.dbg_emit_terrain,
                frame.dbg_drop_not_live,
                frame.dbg_drop_no_model);
        if( pick_armed )
        {
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PICK_FINISH)
            {
                App_PickFinish(p->app, ToriPlatformWeb_Renderer_WebGL2_PickHits(webgl2));
            }
        }
    }
    /* BEFORE the swap, for the same reason the WebGL1 lane reads there:
     * the drawable's contents are undefined once it has been presented. */
    App_DrawComplete(p->app, capture_from_webgl2, webgl2);
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
    {
#if defined(TORIRS_FRAME_TIMES)
        uint64_t before_us = PlatformWindow_TicksUs();
#endif
        PlatformWindow_PresentGL(p->platform);
#if defined(TORIRS_FRAME_TIMES)
        ToriRS_FrameTimes_Present(before_us, PlatformWindow_TicksUs());
#endif
    }
}

/* A held frame on a renderer that learns its scene from its draws: what the
 * draw would have handed it, without the draw. */
static void
webgl2_learn_held_frame(struct MainHost* host)
{
    assert(host);
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
    {
        if( MainRenderer_ActiveOsrs(host) == MAIN_OS241TFA )
            ToriPlatformWeb_Renderer_WebGL2_Os241TfaExecute(host->renderer.webgl2, &command);
        else if( MainRenderer_ActiveOsrs(host) == MAIN_OS235SAILING )
            ToriPlatformWeb_Renderer_WebGL2_Os235SailingExecute(host->renderer.webgl2, &command);
        else if( MainRenderer_ActiveIsDepth(host) )
            ToriPlatformWeb_Renderer_WebGL2_ZBufferExecute(host->renderer.webgl2, &command);
        else
            ToriPlatformWeb_Renderer_WebGL2_PainterExecute(host->renderer.webgl2, &command);
    }
}

#if TORIRS_CLIENT_MONITOR
/* The unmasked GPU name, read once (MainMonitor_WebGLUnmasked). */
static char g_webgl2_unmasked[64];

static void
webgl2_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{
    assert(host);
    assert(host->renderer.webgl2);
    assert(out);
    ToriPlatformWeb_Renderer_WebGL2_MonitorInfo(host->renderer.webgl2, &out->gpu, &out->gpu_version, &out->gpu_bytes);
    /* The browser's own answer, read when asked: a lost context is one the
     * page has been told it lost. */
    out->context = emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context())
                       ? TORIRS_MONITOR_CONTEXT_LOST
                       : TORIRS_MONITOR_CONTEXT_LIVE;
    /* A browser's GL_RENDERER is "WebKit WebGL"; the GPU's own name comes
     * only through WEBGL_debug_renderer_info, where the browser exposes it. */
    if( out->gpu && main_monitor_webgl_unmasked(g_webgl2_unmasked, sizeof(g_webgl2_unmasked)) )
        out->gpu = g_webgl2_unmasked;
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_WebGL2 = {
    .name = "webgl2",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL2) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL2_DEPTH) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_WEBGL2_OS241TFA),
    .sizes_own_target = false,
    .live = webgl2_live,
    .start = webgl2_start,
    .stop = webgl2_stop,
    .set_viewport = webgl2_set_viewport,
    .present_frame = webgl2_present_frame,
    .present_retained = NULL,
    .learn_held_frame = webgl2_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(webgl2_monitor),
};

#endif /* TORIRS_HAVE_WEBGL2 */
