#include "main/main_internal.h"

/*
 * Where a presented frame comes from, per lane.
 *
 * One supplier each, handed to App_DrawComplete after the present, and called
 * by it ONLY when a capture is actually waiting -- see App_DrawComplete for
 * why that ordering is the point rather than an optimisation.
 *
 * The GPU ones read the device back; the software one already has the pixels
 * it just wrote and only has to copy them. D3D9 has no readback and passes
 * NULL, which is the documented way to say "use the software re-render".
 */
#if defined(TORIRS_HAVE_GL3)
static int
capture_from_gl3(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformSDL2_Renderer_GL3_ReadPixels((struct ToriPlatformSDL2_Renderer_GL3*)user, pixels, width, height) ? 1 : 0;
}
#endif

/* The canvas IS this lane's framebuffer, so the "readback" is a copy. The size
 * check is not defensive noise: a resize lands between App_Render and here, and
 * copying the wrong number of rows out of the smaller of the two is how a
 * screenshot would become a heap overrun. */
#if defined(TORIRS_HAVE_D3D9)
static int
capture_from_d3d9(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWin32_Renderer_D3D9_ReadPixels((struct ToriPlatformWin32_Renderer_D3D9*)user, pixels, width, height) ? 1 : 0;
}
#endif

#if defined(TORIRS_HAVE_GLES2)
static int
capture_from_gles2(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformAndroid_Renderer_GLES2_ReadPixels((struct ToriPlatformAndroid_Renderer_GLES2*)user, pixels, width, height) ? 1 : 0;
}
#endif

#if defined(TORIRS_HAVE_WEBGL2)
static int
capture_from_webgl2(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWeb_Renderer_WebGL2_ReadPixels((struct ToriPlatformWeb_Renderer_WebGL2*)user, pixels, width, height) ? 1 : 0;
}
#endif

#if defined(TORIRS_HAVE_WEBGL1)
static int
capture_from_webgl1(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformWeb_Renderer_WebGL1_ReadPixels((struct ToriPlatformWeb_Renderer_WebGL1*)user, pixels, width, height) ? 1 : 0;
}
#endif

#if defined(TORIRS_HAVE_GLES3)
static int
capture_from_gles3(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformAndroid_Renderer_GLES3_ReadPixels((struct ToriPlatformAndroid_Renderer_GLES3*)user, pixels, width, height) ? 1 : 0;
}
#endif

static int
capture_from_software(
    void* user,
    int* pixels,
    int width,
    int height)
{
    struct PlatformWindow* platform = (struct PlatformWindow*)user;
    int const* src = PlatformWindow_Pixels(platform);

    int const src_w = PlatformWindow_Width(platform);
    int const src_h = PlatformWindow_Height(platform);

    if( !src || src_w <= 0 || src_h <= 0 )
        return 0;
    if( width != UITREE_LAYOUT_ROOT_W || height != UITREE_LAYOUT_ROOT_H )
        return 0;
    if( src_w == width && src_h == height )
    {
        memcpy(pixels, src, (size_t)width * (size_t)height * sizeof(int));
        return 1;
    }
    /* A scaled buffer, sampled down to the layout the caller asked for --
     * what the GPU lanes' ReadPixels do with their own targets. */
    for( int y = 0; y < height; y++ )
    {
        int const* row = src + (size_t)((long long)y * src_h / height) * (size_t)src_w;
        for( int x = 0; x < width; x++ )
            pixels[(size_t)y * (size_t)width + (size_t)x] = row[(long long)x * src_w / width];
    }
    return 1;
}

void
MainPresent_Frame(
    struct MainHost* host,
    struct App* app,
    struct PlatformWindow* platform,
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriPlatformAndroid_Renderer_GLES2* gles2,
    struct ToriPlatformWeb_Renderer_WebGL2* webgl2,
    struct ToriPlatformWeb_Renderer_WebGL1* webgl1,
    struct ToriPlatformAndroid_Renderer_GLES3* gles3,
    bool world_depth,
    enum MainOsrsRenderer world_osrs)
{
    assert(host);
    int const interface_scale_mode = RS_CS2Host_UiScaleMode(&app->host);
    struct ClientScaleSettings client_scale;

    /* Read only inside the D3D9, GLES2 and WebGL2 blocks below; a build
     * with none of those families (the macOS GL3 client) never looks at it.
     * `world_osrs` names the OSRS renderer on the lanes that have them. */
    (void)world_depth;
    (void)world_osrs;

    /* Device options 15 and 30..33 are presentation state, just like option
     * 27's canvas size. Apply them immediately after the click that changed
     * them and to every renderer lane; each setter is cheap while the value is
     * unchanged. The interface filter (15) samples interface art a GPU lane
     * draws larger than it is; the output filter samples the finished frame
     * onto the window. */
    App_ClientScaleSettings(app, &client_scale);
    PlatformWindow_SetClientScaling(platform, &client_scale);
    {
        /* The readout the settings page shows. The renderers place the frame
         * with the same function and the same inputs, so this is what they
         * drew, not an estimate of it. */
        struct ClientScalePresent present;
        int area_w = 0;
        int area_h = 0;
        PlatformWindow_GameAreaPixels(platform, &area_w, &area_h);
        ClientScale_Present(
            &client_scale,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            area_w,
            area_h,
            &present);
        App_SetClientScalePresent(app, &present);
    }
#if defined(TORIRS_HAVE_D3D9)
    if( d3d9 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;
        /* The frame stats' phases, as App_Render marks them for the software
         * lane (perf/frame_stats.h): this lane's frame is built and drawn
         * here, so without these a slow D3D9 frame had no phase to name. */
        uint64_t const t_frame0 = FrameStats_Now();

        App_NoteFrameDrawn(app);
        ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(d3d9, interface_scale_mode);
        ToriPlatformWin32_Renderer_D3D9_SetClientScaling(d3d9, &client_scale);

        if( App_IsBooting(app, &progress) )
        {
            /* Post-login loading is a black screen with only the sentence
             * (-1 = clear only, no bar). The caption is the app's on every
             * lane -- App_BootBarCaption both picks the words and registers
             * the face in the scene the renderer resolves font ids against. */
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            ToriPlatformWin32_Renderer_D3D9_DrawBootBar(
                d3d9, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformWin32_Renderer_D3D9_SetPick(
                    d3d9, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
                FrameStats_Count(FRAME_STATS_CTR_PICK_FRAMES, 1);
            }
            ToriPlatformWin32_Renderer_D3D9_SetFrameElapsed(
                d3d9, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            {
                uint64_t const t_rf = FrameStats_Now();
                TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
                {
                    if( world_osrs == MAIN_OS241TFA )
                        ToriPlatformWin32_Renderer_D3D9_Os241TfaRenderFrame(d3d9, &frame);
                    else if( world_osrs == MAIN_OS235SAILING )
                        ToriPlatformWin32_Renderer_D3D9_Os235SailingRenderFrame(d3d9, &frame);
                    else
                        ToriPlatformWin32_Renderer_D3D9_RenderFrame(d3d9, &frame);
                }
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
                TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PICK_FINISH)
                {
                    App_PickFinish(app, ToriPlatformWin32_Renderer_D3D9_PickHits(d3d9));
                }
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
        App_DrawComplete(app, capture_from_d3d9, d3d9);
        FrameStats_Span(FRAME_STATS_FRAME, t_frame0);
        {
            uint64_t const t_present = FrameStats_Now();
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
            {
                ToriPlatformWin32_Renderer_D3D9_Present(d3d9);
            }
            FrameStats_Span(FRAME_STATS_PRESENT, t_present);
        }
        return;
    }
#else
    (void)d3d9;
#endif

#if defined(TORIRS_HAVE_GLES2)
    if( gles2 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;

        App_NoteFrameDrawn(app);
        ToriPlatformAndroid_Renderer_GLES2_SetInterfaceScaleMode(gles2, interface_scale_mode);
        ToriPlatformAndroid_Renderer_GLES2_SetClientScaling(gles2, &client_scale);

        if( App_IsBooting(app, &progress) )
        {
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            if( world_depth )
                ToriPlatformAndroid_Renderer_GLES2_ZBufferDrawBootBar(
                    gles2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else
                ToriPlatformAndroid_Renderer_GLES2_PainterDrawBootBar(
                    gles2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformAndroid_Renderer_GLES2_SetPick(
                    gles2, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
            }
            /* The dual-core lane renders this same renderer: told once. */
            ToriPlatformAndroid_Renderer_GLES2_SetFrameElapsed(
                gles2, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
            {
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
                if( host->renderer.gles2_dualcore_lane )
                    ToriPlatformAndroid_Renderer_GLES2_DualCore_RenderFrame(host->renderer.gles2_dualcore_lane, &frame);
                else
#endif
                    if( world_depth )
                        ToriPlatformAndroid_Renderer_GLES2_ZBufferRenderFrame(gles2, &frame);
                    else
                        ToriPlatformAndroid_Renderer_GLES2_PainterRenderFrame(gles2, &frame);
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
                    App_PickFinish(app, ToriPlatformAndroid_Renderer_GLES2_PickHits(gles2));
                }
            }
        }
        /*
         * BEFORE the swap, like D3D9 and unlike the desktop GL lane: an EGL
         * window surface's back buffer is undefined after eglSwapBuffers
         * (EGL_BUFFER_DESTROYED is the default swap behaviour), so this is
         * the last instant the finished frame exists to be read.
         */
        App_DrawComplete(app, capture_from_gles2, gles2);
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
#if defined(TORIRS_FRAME_TIMES)
            uint64_t before_us = PlatformWindow_TicksUs();
#endif
            PlatformWindow_PresentGL(platform);
#if defined(TORIRS_FRAME_TIMES)
            ToriRS_FrameTimes_Present(before_us, PlatformWindow_TicksUs());
#endif
        }
        return;
    }
#else
    (void)gles2;
#endif

#if defined(TORIRS_HAVE_WEBGL2)
    if( webgl2 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;

        App_NoteFrameDrawn(app);
        ToriPlatformWeb_Renderer_WebGL2_SetInterfaceScaleMode(webgl2, interface_scale_mode);
        ToriPlatformWeb_Renderer_WebGL2_SetClientScaling(webgl2, &client_scale);

        if( App_IsBooting(app, &progress) )
        {
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            if( world_osrs == MAIN_OS241TFA )
                ToriPlatformWeb_Renderer_WebGL2_Os241TfaDrawBootBar(
                    webgl2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else if( world_osrs == MAIN_OS235SAILING )
                ToriPlatformWeb_Renderer_WebGL2_Os235SailingDrawBootBar(
                    webgl2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else if( world_depth )
                ToriPlatformWeb_Renderer_WebGL2_ZBufferDrawBootBar(
                    webgl2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else
                ToriPlatformWeb_Renderer_WebGL2_PainterDrawBootBar(
                    webgl2, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformWeb_Renderer_WebGL2_SetPick(
                    webgl2, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
            }
            ToriPlatformWeb_Renderer_WebGL2_SetFrameElapsed(
                webgl2, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
            {
                if( world_osrs == MAIN_OS241TFA )
                    ToriPlatformWeb_Renderer_WebGL2_Os241TfaRenderFrame(webgl2, &frame);
                else if( world_osrs == MAIN_OS235SAILING )
                    ToriPlatformWeb_Renderer_WebGL2_Os235SailingRenderFrame(webgl2, &frame);
                else if( world_depth )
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
                    App_PickFinish(app, ToriPlatformWeb_Renderer_WebGL2_PickHits(webgl2));
                }
            }
        }
        /* BEFORE the swap, for the same reason the WebGL1 lane reads there:
         * the drawable's contents are undefined once it has been presented. */
        App_DrawComplete(app, capture_from_webgl2, webgl2);
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
#if defined(TORIRS_FRAME_TIMES)
            uint64_t before_us = PlatformWindow_TicksUs();
#endif
            PlatformWindow_PresentGL(platform);
#if defined(TORIRS_FRAME_TIMES)
            ToriRS_FrameTimes_Present(before_us, PlatformWindow_TicksUs());
#endif
        }
        return;
    }
#else
    (void)webgl2;
#endif

#if defined(TORIRS_HAVE_WEBGL1)
    if( webgl1 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;

        App_NoteFrameDrawn(app);
        ToriPlatformWeb_Renderer_WebGL1_SetInterfaceScaleMode(webgl1, interface_scale_mode);
        ToriPlatformWeb_Renderer_WebGL1_SetClientScaling(webgl1, &client_scale);

        if( App_IsBooting(app, &progress) )
        {
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            if( world_depth )
                ToriPlatformWeb_Renderer_WebGL1_ZBufferDrawBootBar(
                    webgl1, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else
                ToriPlatformWeb_Renderer_WebGL1_PainterDrawBootBar(
                    webgl1, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformWeb_Renderer_WebGL1_SetPick(
                    webgl1, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
            }
            ToriPlatformWeb_Renderer_WebGL1_SetFrameElapsed(
                webgl1, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
            {
                if( world_depth )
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
                    App_PickFinish(app, ToriPlatformWeb_Renderer_WebGL1_PickHits(webgl1));
                }
            }
        }
        /* BEFORE the swap: the drawable's contents are undefined once it has
         * been presented, so this is the last instant the finished frame
         * exists to be read. */
        App_DrawComplete(app, capture_from_webgl1, webgl1);
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
#if defined(TORIRS_FRAME_TIMES)
            uint64_t before_us = PlatformWindow_TicksUs();
#endif
            PlatformWindow_PresentGL(platform);
#if defined(TORIRS_FRAME_TIMES)
            ToriRS_FrameTimes_Present(before_us, PlatformWindow_TicksUs());
#endif
        }
        return;
    }
#else
    (void)webgl1;
#endif

#if defined(TORIRS_HAVE_GLES3)
    if( gles3 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;

        App_NoteFrameDrawn(app);
        ToriPlatformAndroid_Renderer_GLES3_SetInterfaceScaleMode(gles3, interface_scale_mode);
        ToriPlatformAndroid_Renderer_GLES3_SetClientScaling(gles3, &client_scale);

        if( App_IsBooting(app, &progress) )
        {
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            if( world_osrs == MAIN_OS241TFA )
                ToriPlatformAndroid_Renderer_GLES3_Os241TfaDrawBootBar(
                    gles3, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else if( world_osrs == MAIN_OS235SAILING )
                ToriPlatformAndroid_Renderer_GLES3_Os235SailingDrawBootBar(
                    gles3, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else if( world_depth )
                ToriPlatformAndroid_Renderer_GLES3_ZBufferDrawBootBar(
                    gles3, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
            else
                ToriPlatformAndroid_Renderer_GLES3_PainterDrawBootBar(
                    gles3, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformAndroid_Renderer_GLES3_SetPick(
                    gles3, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
            }
            ToriPlatformAndroid_Renderer_GLES3_SetFrameElapsed(
                gles3, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
            {
                if( world_osrs == MAIN_OS241TFA )
                    ToriPlatformAndroid_Renderer_GLES3_Os241TfaRenderFrame(gles3, &frame);
                else if( world_osrs == MAIN_OS235SAILING )
                    ToriPlatformAndroid_Renderer_GLES3_Os235SailingRenderFrame(gles3, &frame);
                else if( world_depth )
                    ToriPlatformAndroid_Renderer_GLES3_ZBufferRenderFrame(gles3, &frame);
                else
                    ToriPlatformAndroid_Renderer_GLES3_PainterRenderFrame(gles3, &frame);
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
                    App_PickFinish(app, ToriPlatformAndroid_Renderer_GLES3_PickHits(gles3));
                }
            }
        }
        /* BEFORE the swap: the drawable's contents are undefined once it has
         * been presented, so this is the last instant the finished frame
         * exists to be read. */
        App_DrawComplete(app, capture_from_gles3, gles3);
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
#if defined(TORIRS_FRAME_TIMES)
            uint64_t before_us = PlatformWindow_TicksUs();
#endif
            PlatformWindow_PresentGL(platform);
#if defined(TORIRS_FRAME_TIMES)
            ToriRS_FrameTimes_Present(before_us, PlatformWindow_TicksUs());
#endif
        }
        return;
    }
#else
    (void)gles3;
#endif

#if defined(TORIRS_HAVE_GL3)
    if( gl3 )
    {
        struct ToriRS_Frame frame;
        int progress = 0;
        int pick_armed = 0;
        int const chrome_w = PlatformWindow_ChromeWidth(platform);
        int const chrome_h = PlatformWindow_ChromeHeight(platform);
        /* TORIRS_REBUILD_TIMING's host half (ToriPlatformSDL2_Renderer_GL3_TimingReport). */
        uint64_t const gl3_before_us = PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us;
        uint64_t gl3_build_us = 0u;
        uint64_t gl3_present_us;

        App_NoteFrameDrawn(app);
        ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(gl3, interface_scale_mode);
        ToriPlatformSDL2_Renderer_GL3_SetClientScaling(gl3, &client_scale);
        ToriPlatformSDL2_Renderer_GL3_SetHostRightInset(gl3, chrome_w);

        if( App_IsBooting(app, &progress) )
        {
            /* Post-login loading is a black screen with only the sentence
             * (-1 = clear only, no bar). The caption is the app's on every
             * lane -- App_BootBarCaption both picks the words and registers
             * the face in the scene the renderer resolves font ids against. */
            int caption_font_id = -1;
            char const* caption = App_BootBarCaption(app, &caption_font_id);

            ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
                gl3, App_BootTextOnly(app) ? -1 : progress, caption_font_id, caption);
        }
        else if( (gl3_build_us = PlatformWindow_TicksUs()),
                 App_BuildFrame(app, &frame, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) )
        {
            gl3_build_us = PlatformWindow_TicksUs() - gl3_build_us;
            if( app->world_views.frame->world_mouse_in_viewport )
            {
                ToriPlatformSDL2_Renderer_GL3_SetPick(
                    gl3, app->world_views.frame->world_mouse_x, app->world_views.frame->world_mouse_y);
                pick_armed = 1;
            }
            ToriPlatformSDL2_Renderer_GL3_SetFrameElapsed(
                gl3, PlatformWindow_TicksUs() - host->pacing.s_timing_frame_start_us);
            TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_RENDER)
            {
                enum MainOsrsRenderer const world_osrs = MainRenderer_ActiveOsrs(host);
                if( world_osrs == MAIN_OS241TFA )
                    ToriPlatformSDL2_Renderer_GL3_Os241TfaRenderFrame(gl3, &frame);
                else if( world_osrs == MAIN_OS235SAILING )
                    ToriPlatformSDL2_Renderer_GL3_Os235SailingRenderFrame(gl3, &frame);
                else
                    ToriPlatformSDL2_Renderer_GL3_RenderFrame(gl3, &frame);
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
                    App_PickFinish(app, ToriPlatformSDL2_Renderer_GL3_PickHits(gl3));
                }
            }
        }
#if !defined(__APPLE__)
        if( chrome_w > 0 && chrome_h > 0 )
        {
            int const* pixels = PlatformWindow_ChromeTakeDirty(platform)
                                    ? PlatformWindow_ChromePixels(platform)
                                    : NULL;
            ToriPlatformSDL2_Renderer_GL3_DrawChromePixels(gl3, pixels, chrome_w, chrome_h);
        }
#else
        /* The Cocoa child WKWebView owns the reserved right inset directly;
         * there is no retained SDL chrome texture underneath it to composite. */
        (void)chrome_h;
#endif
        gl3_present_us = PlatformWindow_TicksUs();
        TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
        {
            PlatformWindow_PresentGL(platform);
        }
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
        App_DrawComplete(app, capture_from_gl3, gl3);
        return;
    }
#else
    (void)gl3;
#endif

    /* The buffer, which interface scaling makes larger than the layout. */
    App_Render(
        app, PlatformWindow_Pixels(platform), PlatformWindow_Width(platform), PlatformWindow_Height(platform));
    {
        /* Present only what the render actually wrote. Off unless damage
         * drawing is armed, in which case App_Render already left the rest of
         * the buffer holding last frame's pixels -- so this is not an
         * optimisation layered on top of a full render, it is the other half
         * of one decision. */
        int dx;
        int dy;
        int dw;
        int dh;

        if( App_PresentDamage(app, &dx, &dy, &dw, &dh) )
        {
            struct ToriRS_DamageRect const* dr;
            int n;

            /* Damage is measured in layout pixels; the buffer it presents is
             * the render's. */
            MainRenderer_DamageToBuffer(platform, &dx, &dy, &dw, &dh);
            PlatformWindow_SetPresentDamage(platform, dx, dy, dw, dh);
            n = App_DamageRects(app, &dr);
            if( n > 0 )
            {
                int rects[PLATFORM_PRESENT_DAMAGE_RECT_MAX][4];

                if( n > PLATFORM_PRESENT_DAMAGE_RECT_MAX )
                    n = PLATFORM_PRESENT_DAMAGE_RECT_MAX;
                for( int i = 0; i < n; i++ )
                {
                    rects[i][0] = dr[i].x;
                    rects[i][1] = dr[i].y;
                    rects[i][2] = dr[i].w;
                    rects[i][3] = dr[i].h;
                    MainRenderer_DamageToBuffer(
                        platform, &rects[i][0], &rects[i][1], &rects[i][2], &rects[i][3]);
                }
                PlatformWindow_SetPresentDamageRects(platform, (int const(*)[4])rects, n);
            }
        }
    }
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_PRESENT)
    {
        PlatformWindow_Present(platform);
    }
    /* After the present, matching the GL lanes. This one's buffer is
     * client-side and valid either side of it, so the ordering is chosen to
     * keep one rule rather than because this lane needs it. */
    App_DrawComplete(app, capture_from_software, platform);
}

/* App_RunOnce returned no frame commit.  The software surface can safely
 * re-upload its retained pixels (useful after a window expose), but swapping an
 * undrawn GL backbuffer can alternate to older contents and a D3D9 DISCARD
 * swapchain explicitly does not preserve its backbuffer.  Leave GPU front
 * buffers alone; the window/compositor retains the last committed frame. */
void
MainPresent_Retained(
    struct PlatformWindow* platform,
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriPlatformAndroid_Renderer_GLES2* gles2,
    struct ToriPlatformWeb_Renderer_WebGL2* webgl2,
    struct ToriPlatformWeb_Renderer_WebGL1* webgl1,
    struct ToriPlatformAndroid_Renderer_GLES3* gles3)
{
#if defined(TORIRS_HAVE_D3D9)
    if( d3d9 )
        return;
#else
    (void)d3d9;
#endif
#if defined(TORIRS_HAVE_GLES2)
    if( gles2 )
        return;
#else
    (void)gles2;
#endif
#if defined(TORIRS_HAVE_WEBGL2)
    if( webgl2 )
        return;
#else
    (void)webgl2;
#endif
#if defined(TORIRS_HAVE_WEBGL1)
    if( webgl1 )
        return;
#else
    (void)webgl1;
#endif
#if defined(TORIRS_HAVE_GLES3)
    if( gles3 )
        return;
#else
    (void)gles3;
#endif
#if defined(TORIRS_HAVE_GL3)
    if( gl3 )
        return;
#else
    (void)gl3;
#endif
    PlatformWindow_Present(platform);
}

