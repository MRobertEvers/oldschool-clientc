#include "main/main_internal.h"
#include "render/renderer_launch.h"
#include "plugin/torirs_plugin_api.h"
#if defined(TORIRS_HAVE_D3D9)
/* The Direct3D 9 back end: ToriPlatformWin32_Renderer_D3D9 on the client's frame. */
static int
capture_from_d3d9(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWin32_Renderer_D3D9_ReadPixels((struct ToriPlatformWin32_Renderer_D3D9*)user, pixels, width, height) ? 1 : 0;
}

static bool
d3d9_live(struct MainHost const* host)
{
    assert(host);
    return host->renderer.d3d9 != NULL;
}

/* Make it for `kind`, on a window already presenting GL/native; false leaves
 * nothing behind. Also puts the App in the world mode it draws with. */
static bool
d3d9_start(
    struct MainHost* host,
    enum ToriRS_RendererKind kind)
{
    assert(host);
        bool const depth = kind == TORIRS_RENDERER_KIND_D3D9_DEPTH;
        bool const sailing = kind == TORIRS_RENDERER_KIND_D3D9_OS235SAILING;
        bool const tfa = kind == TORIRS_RENDERER_KIND_D3D9_OS241TFA;
        void* const window = PlatformWindow_NativeWindowHandle(host->platform);
        bool started;
        host->renderer.d3d9 = ToriPlatformWin32_Renderer_D3D9_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(host->renderer.d3d9);
        /* The OSRS renderers' world is the painter's (TORIRS_WORLD_PAINTER):
         * the translucent pass replays that order. */
        started = tfa       ? ToriPlatformWin32_Renderer_D3D9_Os241TfaInit(host->renderer.d3d9, window, host->app.scene)
                  : sailing ? ToriPlatformWin32_Renderer_D3D9_Os235SailingInit(host->renderer.d3d9, window, host->app.scene)
                            : ToriPlatformWin32_Renderer_D3D9_Init(host->renderer.d3d9, window, host->app.scene, depth);
        if( !started )
        {
            TORIRS_ERR("D3D9 fixed-function renderer init failed\n");
            ToriPlatformWin32_Renderer_D3D9_Free(host->renderer.d3d9);
            host->renderer.d3d9 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&host->app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&host->app, true);
        /* The depth kind draws the editor's collision layers as world
         * geometry, depth-tested (d3d9_draw_world_overlay). */
        App_SetRendererWorldOverlay(&host->app, ToriRS_RendererKindDrawsWorldOverlay(kind));
        return true;
}

static void
d3d9_stop(struct MainHost* host)
{
    assert(host);
    ToriPlatformWin32_Renderer_D3D9_Free(host->renderer.d3d9);
    host->renderer.d3d9 = NULL;
}

static void
d3d9_set_viewport(
    struct MainHost* host,
    int width,
    int height)
{
    assert(host);
    ToriPlatformWin32_Renderer_D3D9_SetViewport(host->renderer.d3d9, width, height);
}

static void
d3d9_present_frame(
    struct MainHost* host,
    struct MainPresent* p)
{
    struct ToriPlatformWin32_Renderer_D3D9* const d3d9 = host->renderer.d3d9;

    assert(host);
    assert(p);
    assert(d3d9);
    struct ToriRS_Frame frame;
    int progress = 0;
    int pick_armed = 0;
    /* The frame stats' phases, as App_Render marks them for the software
     * lane (perf/frame_stats.h): this lane's frame is built and drawn
     * here, so without these a slow D3D9 frame had no phase to name. */
    uint64_t const t_frame0 = FrameStats_Now();

    App_NoteFrameDrawn(p->app);
    ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(d3d9, p->interface_scale_mode);
    ToriPlatformWin32_Renderer_D3D9_SetClientScaling(d3d9, &p->client_scale);

    if( App_IsBooting(p->app, &progress) )
    {
        /* Post-login loading is a black screen with only the sentence
         * (-1 = clear only, no bar). The caption is the app's on every
         * lane -- App_BootBarCaption both picks the words and registers
         * the face in the scene the renderer resolves font ids against. */
        int caption_font_id = -1;
        char const* caption = App_BootBarCaption(p->app, &caption_font_id);

        ToriPlatformWin32_Renderer_D3D9_DrawBootBar(
            d3d9, App_BootTextOnly(p->app) ? -1 : progress, caption_font_id, caption);
    }
    else if( App_BuildFrame(p->app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
    {
        if( p->app->world_views.frame->world_mouse_in_viewport )
        {
            ToriPlatformWin32_Renderer_D3D9_SetPick(
                d3d9, p->app->world_views.frame->world_mouse_x, p->app->world_views.frame->world_mouse_y);
            pick_armed = 1;
            FrameStats_Count(FRAME_STATS_CTR_PICK_FRAMES, 1);
        }
        ToriPlatformWin32_Renderer_D3D9_SetFrameElapsed(
            d3d9, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
        {
            uint64_t const t_rf = FrameStats_Now();
            if( p->world_osrs == MAIN_OS241TFA )
                ToriPlatformWin32_Renderer_D3D9_Os241TfaRenderFrame(d3d9, &frame);
            else if( p->world_osrs == MAIN_OS235SAILING )
                ToriPlatformWin32_Renderer_D3D9_Os235SailingRenderFrame(d3d9, &frame);
            else
                ToriPlatformWin32_Renderer_D3D9_RenderFrame(d3d9, &frame);
            FrameStats_Span(FRAME_STATS_RENDER, t_rf);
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
            uint64_t const t_pick = FrameStats_Now();
            App_PickFinish(p->app, ToriPlatformWin32_Renderer_D3D9_PickHits(d3d9));
            FrameStats_Span(FRAME_STATS_HOVER_GHOSTS, t_pick);
        }
    }
    /*
     * BEFORE the present, unlike every other lane.
     *
     * The swap chain is D3DSWAPEFFECT_DISCARD, which leaves the back
     * buffer undefined the moment it is presented -- so this is the last
     * instant the finished frame still exists to be read. RuneLite's GPU
     * plugin reads after its swapBuffers because GL's back buffer survives
     * one; D3D9's does not, and the ordering has to follow the API rather
     * than the other lanes.
     */
    App_DrawComplete(p->app, capture_from_d3d9, d3d9);
    FrameStats_Span(FRAME_STATS_FRAME, t_frame0);
    {
        uint64_t const t_present = FrameStats_Now();
        ToriPlatformWin32_Renderer_D3D9_Present(d3d9);
        FrameStats_Span(FRAME_STATS_PRESENT, t_present);
    }
}

/*
 * A held frame (a replay seek's) on a renderer that learns its scene from its
 * draws: what the draw would have handed it, without the draw. Without this
 * the held frame's ToriDraw_SceneFrameEnd spent the scene's load events
 * unread: the seek's keyframe world never reached this lane (no world until
 * the next rebuild), and once the static world went out as zones the scene's
 * next ZONE_DROP named a zone the renderer was never sent
 * (core/trspk_zone.h). Only resource commands come out of the queue, and
 * every D3D9 renderer takes those through the core's dispatch.
 */
static void
d3d9_learn_held_frame(struct MainHost* host)
{
    struct ToriRS_RenderCommand command;
    int cursor = 0;

    assert(host);
    assert(host->renderer.d3d9);
    while( ToriRS_SceneNextResourceCommand(host->app.scene, &cursor, &command) )
        ToriPlatformWin32_Renderer_D3D9_Execute(host->renderer.d3d9, &command);
}

#if TORIRS_CLIENT_MONITOR
static void
d3d9_monitor(
    struct MainHost* host,
    struct ClientMonitorHostSample* out)
{
    bool lost = false;

    assert(host);
    assert(host->renderer.d3d9);
    assert(out);
    ToriPlatformWin32_Renderer_D3D9_MonitorInfo(host->renderer.d3d9, &out->gpu, &out->gpu_version, &out->gpu_bytes, &lost);
    out->context = lost ? TORIRS_MONITOR_CONTEXT_LOST : TORIRS_MONITOR_CONTEXT_LIVE;
    out->gpu_state = out->gpu ? TORIRS_MONITOR_KNOWN : TORIRS_MONITOR_NOT_YET;
    out->gpu_bytes_state = TORIRS_MONITOR_KNOWN;
}
#endif

struct MainRendererBackend const MainRenderer_D3D9 = {
    .name = "d3d9",
    .kinds = TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_D3D9) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_D3D9_DEPTH) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_D3D9_OS235SAILING) |
             TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_D3D9_OS241TFA),
    .sizes_own_target = true,
    .live = d3d9_live,
    .start = d3d9_start,
    .stop = d3d9_stop,
    .set_viewport = d3d9_set_viewport,
    .present_frame = d3d9_present_frame,
    .present_retained = NULL,
    .learn_held_frame = d3d9_learn_held_frame,
    .monitor = MAIN_RENDERER_MONITOR(d3d9_monitor),
};

#endif /* TORIRS_HAVE_D3D9 */
