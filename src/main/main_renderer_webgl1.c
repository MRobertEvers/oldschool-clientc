#include "main/main_internal.h"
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
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
        {
            if( p->world_depth )
                ToriPlatformWeb_Renderer_WebGL1_ZBufferRenderFrame(webgl1, &frame);
            else
                ToriPlatformWeb_Renderer_WebGL1_PainterRenderFrame(webgl1, &frame);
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
                App_PickFinish(p->app, ToriPlatformWeb_Renderer_WebGL1_PickHits(webgl1));
            }
        }
    }
    /* BEFORE the swap: the drawable's contents are undefined once it has
     * been presented, so this is the last instant the finished frame
     * exists to be read. */
    App_DrawComplete(p->app, capture_from_webgl1, webgl1);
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
    .learn_held_frame = NULL,
};

#endif /* TORIRS_HAVE_WEBGL1 */
