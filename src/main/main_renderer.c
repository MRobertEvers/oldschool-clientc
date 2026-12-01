#include "main/main_internal.h"

#if defined(TORIRS_HAVE_GLES2_DUALCORE)
struct ToriPlatformAndroid_Renderer_GLES2_DualCore* gles2_dualcore_lane;
#endif

/* The software lane's buffer for this frame: the render size the present will
 * place the layout at. @see ClientScale_Present. */
void
main_software_buffer_size(
    struct App* app,
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h)
{
    struct ClientScaleSettings settings;
    struct ClientScalePresent present;
    int area_w = 0;
    int area_h = 0;

    assert(app);
    assert(platform);
    assert(out_w);
    assert(out_h);
    *out_w = UITREE_LAYOUT_ROOT_W;
    *out_h = UITREE_LAYOUT_ROOT_H;
    PlatformWindow_GameAreaPixels(platform, &area_w, &area_h);
    if( area_w <= 0 || area_h <= 0 )
        return;
    App_ClientScaleSettings(app, &settings);
    ClientScale_Present(
        &settings, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H, area_w, area_h, &present);
    *out_w = present.render_w;
    *out_h = present.render_h;
}

/* A layout-pixel damage rect in the render buffer's pixels, rounded outward
 * so a scaled edge is never left stale. */
void
main_damage_to_buffer(
    struct PlatformWindow* platform,
    int* x,
    int* y,
    int* w,
    int* h)
{
    int const bw = PlatformWindow_Width(platform);
    int const bh = PlatformWindow_Height(platform);
    int const lw = UITREE_LAYOUT_ROOT_W;
    int const lh = UITREE_LAYOUT_ROOT_H;
    long long x0;
    long long y0;
    long long x1;
    long long y1;

    assert(platform);
    if( bw == lw && bh == lh )
        return;
    /* Two layout pixels wider each way: a Linear or Bicubic interface filter
     * reads that far past a changed texel (soft3d_segment_end). */
    x0 = ((long long)*x - 2) * bw / lw;
    y0 = ((long long)*y - 2) * bh / lh;
    x1 = ((long long)(*x + *w + 2) * bw + lw - 1) / lw;
    y1 = ((long long)(*y + *h + 2) * bh + lh - 1) / lh;
    if( x0 < 0 )
        x0 = 0;
    if( y0 < 0 )
        y0 = 0;
    if( x1 > bw )
        x1 = bw;
    if( y1 > bh )
        y1 = bh;
    *x = (int)x0;
    *y = (int)y0;
    *w = (int)(x1 - x0);
    *h = (int)(y1 - y0);
}

/* --- the renderer, and switching it live ---------------------------------
 *
 * Exactly one of the handles above is live, or none for Soft3D, and which one
 * is `renderer_active`. The launch's flags choose the first; after that
 * Client Settings may choose another (device option RS_CS2_DEVICEOPTION_RENDERER),
 * and renderer_follow_request() swaps it between two frames: the old
 * renderer is freed, the window is moved to the new way of presenting, and
 * the new renderer is started and handed the scene's resources again. None of
 * that touches the App, the network or the plugins -- the loop simply draws
 * the next frame with a different renderer.
 */
enum ToriRS_RendererKind renderer_active;

/*
 * Whether the live renderer is a family's DEPTH one.
 *
 * The GPU families whose painter and depth passes are separate renderers --
 * two sets of entry points over one handle, no flag and no mode field --
 * are selected by this. It is deliberately the only such test in the
 * program: below it nothing asks again. @see 3rd/trspk/es3/trspk_es3.h.
 */
bool
renderer_active_is_depth(void)
{
    return renderer_active == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_OPENGL3_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_GLES2_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_GLES3_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_D3D9_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_WEBGL1_DEPTH ||
           renderer_active == TORIRS_RENDERER_KIND_WEBGL2_DEPTH;
}
/*
 * Which OSRS z-buffer renderer is live, if any: Sailing or Post-TFA, on either
 * family. Each is its own set of entry points on every lane's handle. Asked
 * where renderer_active_is_depth is, and nowhere else.
 */
enum MainOsrsRenderer
renderer_active_osrs(void)
{
    if( renderer_active == TORIRS_RENDERER_KIND_WEBGL2_OS241TFA ||
        renderer_active == TORIRS_RENDERER_KIND_OPENGL3_OS241TFA ||
        renderer_active == TORIRS_RENDERER_KIND_GLES3_OS241TFA ||
        renderer_active == TORIRS_RENDERER_KIND_D3D9_OS241TFA )
        return MAIN_OS241TFA;
    if( renderer_active == TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING ||
        renderer_active == TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING ||
        renderer_active == TORIRS_RENDERER_KIND_GLES3_OS235SAILING ||
        renderer_active == TORIRS_RENDERER_KIND_D3D9_OS235SAILING )
        return MAIN_OS235SAILING;
    return MAIN_OSRS_NONE;
}
/* Soft3D, painter or depth-buffered: the kinds with no GPU handle, that read
 * the scene directly and present a software frame. */
bool
renderer_is_software(enum ToriRS_RendererKind kind)
{
    return kind == TORIRS_RENDERER_KIND_SOFTWARE || kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF;
}
/*
 * A frame a replay seek holds (App_RenderSkipHold) on a retained renderer.
 *
 * A retained renderer learns the scene from the load events a drawn frame
 * hands it ahead of its passes (models, poses and textures baked, batches,
 * sprites dropped), and a frame that drains them without drawing loses them
 * for good: the next one draws a scene the renderer never saw. So a held
 * frame used to be drawn -- and presented -- on a GPU lane, and the browser
 * showed every seek: the session restarting, the chase, the pre-roll. Here the
 * events go to the renderer one command at a time instead, outside any frame:
 * nothing is cleared, drawn or presented, the last frame drawn before the seek
 * stays up, and the frame the seek lands on draws a scene the renderer is
 * level with. The caller spends the queue (ToriDraw_SceneFrameEnd) after.
 *
 * WebGL2 only, the replay page's renderer, which is where this was proved
 * (painter and depth run one ES3 core); false on any other lane, which keeps
 * drawing its held frames as before.
 */
bool
renderer_can_learn_held_frame(void)
{
#if defined(TORIRS_HAVE_WEBGL2)
    if( webgl2 )
        return true;
#endif
    return false;
}

void
renderer_learn_held_frame(void)
{
    assert(renderer_can_learn_held_frame());
#if defined(TORIRS_HAVE_WEBGL2)
    {
        struct ToriRS_RenderCommand command;
        int cursor = 0;

        while( ToriRS_SceneNextResourceCommand(app.scene, &cursor, &command) )
        {
            if( renderer_active_osrs() == MAIN_OS241TFA )
                ToriPlatformWeb_Renderer_WebGL2_Os241TfaExecute(webgl2, &command);
            else if( renderer_active_osrs() == MAIN_OS235SAILING )
                ToriPlatformWeb_Renderer_WebGL2_Os235SailingExecute(webgl2, &command);
            else if( renderer_active_is_depth() )
                ToriPlatformWeb_Renderer_WebGL2_ZBufferExecute(webgl2, &command);
            else
                ToriPlatformWeb_Renderer_WebGL2_PainterExecute(webgl2, &command);
        }
    }
#endif
}

/* What the launch's flags chose -- the meaning of RS_CS2_RENDERER_LAUNCH_DEFAULT.
 * Moved to the renderer actually running if the launch's could not start. */
enum ToriRS_RendererKind renderer_launch;
/* The option value whose start failed, or 0. Not retried until the pick
 * moves, or every frame would tear the renderer down and fail again. */
static int renderer_refused;
/* --gles2-dualcore: the dual-core lane wraps GLES2 whenever it starts. */
bool renderer_gles2_dualcore;

enum PlatformPresent
renderer_present(enum ToriRS_RendererKind kind)
{
    switch( kind )
    {
    case TORIRS_RENDERER_KIND_SOFTWARE:
    case TORIRS_RENDERER_KIND_SOFTWARE_DEPTH:
    case TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF:
        return PLATFORM_PRESENT_SOFTWARE;
    case TORIRS_RENDERER_KIND_OPENGL3:
    case TORIRS_RENDERER_KIND_OPENGL3_DEPTH:
    case TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING:
    case TORIRS_RENDERER_KIND_OPENGL3_OS241TFA:
    case TORIRS_RENDERER_KIND_GLES2:
    case TORIRS_RENDERER_KIND_GLES2_DEPTH:
    case TORIRS_RENDERER_KIND_WEBGL2:
    case TORIRS_RENDERER_KIND_WEBGL2_DEPTH:
    case TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING:
    case TORIRS_RENDERER_KIND_WEBGL2_OS241TFA:
    case TORIRS_RENDERER_KIND_WEBGL1:
    case TORIRS_RENDERER_KIND_WEBGL1_DEPTH:
    case TORIRS_RENDERER_KIND_GLES3:
    case TORIRS_RENDERER_KIND_GLES3_DEPTH:
    case TORIRS_RENDERER_KIND_GLES3_OS235SAILING:
    case TORIRS_RENDERER_KIND_GLES3_OS241TFA:
        return PLATFORM_PRESENT_GL;
    case TORIRS_RENDERER_KIND_D3D9:
    case TORIRS_RENDERER_KIND_D3D9_DEPTH:
    case TORIRS_RENDERER_KIND_D3D9_OS235SAILING:
    case TORIRS_RENDERER_KIND_D3D9_OS241TFA:
        return PLATFORM_PRESENT_NATIVE;
    case TORIRS_RENDERER_KIND_COUNT:
        break;
    }
    assert(0 && "not a renderer kind");
    return PLATFORM_PRESENT_SOFTWARE;
}

/* Is the renderer compiled into this binary? */
bool
renderer_built(enum ToriRS_RendererKind kind)
{
    switch( kind )
    {
    case TORIRS_RENDERER_KIND_SOFTWARE:
    case TORIRS_RENDERER_KIND_SOFTWARE_DEPTH:
        return true;
    case TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF:
        /* The client's colour key and blend masks are XRGB8888's. */
        return TORIPIXEL_IS_XRGB8888 != 0;
    case TORIRS_RENDERER_KIND_OPENGL3:
    case TORIRS_RENDERER_KIND_OPENGL3_DEPTH:
    case TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING:
    case TORIRS_RENDERER_KIND_OPENGL3_OS241TFA:
#if defined(TORIRS_HAVE_GL3)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_GLES2:
    case TORIRS_RENDERER_KIND_GLES2_DEPTH:
#if defined(TORIRS_HAVE_GLES2)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_D3D9:
    case TORIRS_RENDERER_KIND_D3D9_DEPTH:
    case TORIRS_RENDERER_KIND_D3D9_OS235SAILING:
    case TORIRS_RENDERER_KIND_D3D9_OS241TFA:
#if defined(TORIRS_HAVE_D3D9)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_WEBGL2:
    case TORIRS_RENDERER_KIND_WEBGL2_DEPTH:
    case TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING:
    case TORIRS_RENDERER_KIND_WEBGL2_OS241TFA:
#if defined(TORIRS_HAVE_WEBGL2)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_WEBGL1:
    case TORIRS_RENDERER_KIND_WEBGL1_DEPTH:
#if defined(TORIRS_HAVE_WEBGL1)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_GLES3:
    case TORIRS_RENDERER_KIND_GLES3_DEPTH:
    case TORIRS_RENDERER_KIND_GLES3_OS235SAILING:
    case TORIRS_RENDERER_KIND_GLES3_OS241TFA:
#if defined(TORIRS_HAVE_GLES3)
        return true;
#else
        return false;
#endif
    case TORIRS_RENDERER_KIND_COUNT:
        break;
    }
    assert(0 && "not a renderer kind");
    return false;
}

/* The renderers this build has AND this window can present, as
 * TORIRS_RENDERER_KIND_BIT flags. */
unsigned
renderer_available(void)
{
    unsigned mask = 0;
    for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
        if( renderer_built((enum ToriRS_RendererKind)kind) &&
            (PlatformWindow_PresentAvailable(
                 platform, renderer_present((enum ToriRS_RendererKind)kind)) ||
             PlatformWindow_PresentOnRestart(
                 platform, renderer_present((enum ToriRS_RendererKind)kind))) )
            mask |= TORIRS_RENDERER_KIND_BIT(kind);
    /* A lane may be drawing with a renderer its window would not offer again
     * (Android, the browser): that one is still on the list. */
    return mask | TORIRS_RENDERER_KIND_BIT(renderer_active);
}

/* A renderer flag was given: the saved pick does not decide this launch. */
bool renderer_launch_flagged;
/* The window was asked to start the client over for a renderer it cannot
 * present live (PlatformWindow_PresentOnRestart); asked once. */
static bool renderer_restart_asked;

/*
 * The renderer pick in preferences.ini, read before the window exists: on a
 * lane that reaches the other present only by a new window (Android), the
 * window must be MADE for the pick, because it cannot be moved to it after
 * (renderer_follow_request asks for that restart). 0 when there is none.
 */
int
main_saved_renderer_pick(void)
{
    static struct RS_Prefs prefs;
    static char data[64 * 1024];
    char const* path = RS_Prefs_Path();
    FILE* file;
    size_t size;

    if( !path )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    file = fopen(path, "rb");
    if( !file )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    size = fread(data, 1, sizeof(data), file);
    fclose(file);
    RS_Prefs_Defaults(&prefs);
    RS_Prefs_Decode(&prefs, data, (int)size);
    return prefs.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_RENDERER];
}

#if defined(__EMSCRIPTEN__)
/* Which renderer is drawing, told to the page each time it is settled (the
 * launch, every switch or refusal). The page keeps it: the next boot sizes
 * the heap for it before the client exists, and a renderer that fails is
 * remembered against (src/web/torirs_host.js rendererMemory). `picked`: the
 * player chose a renderer this session, as opposed to the launch's. */
// clang-format off
EM_JS(void, web_renderer_active, (int kind, int picked), {
    if( typeof window === 'undefined' || typeof window.torirsRendererActive !== 'function' )
        return;
    try
    {
        window.torirsRendererActive(kind, picked);
    }
    catch( e )
    {
    }
});
// clang-format on
#endif

void
renderer_publish(void)
{
    RS_CS2Host_SetRendererStatus(
        &app.host,
        (int)renderer_active,
        renderer_available(),
        renderer_refused,
        renderer_launch_flagged);
#if defined(__EMSCRIPTEN__)
    {
        /* On a change only: this runs every frame (renderer_follow_request). */
        static int told_kind = -1;
        static int told_picked = -1;
        int const picked = app.host.renderer_picked ? 1 : 0;
        if( told_kind != (int)renderer_active || told_picked != picked )
        {
            told_kind = (int)renderer_active;
            told_picked = picked;
            web_renderer_active(told_kind, picked);
        }
    }
#endif
}

/*
 * Start `kind` on a window already presenting its way, with no other renderer
 * live. Also puts the App in the mode that renderer draws with. On failure
 * nothing is left behind. Runs inside the renderer memory group.
 */
static bool
renderer_start_kind(enum ToriRS_RendererKind kind)
{
    assert(renderer_built(kind));
#if defined(TORIRS_HAVE_GL3)
    assert(!gl3);
#endif
#if defined(TORIRS_HAVE_D3D9)
    assert(!d3d9);
#endif
#if defined(TORIRS_HAVE_GLES2)
    assert(!gles2);
#endif
#if defined(TORIRS_HAVE_WEBGL2)
    assert(!webgl2);
#endif
#if defined(TORIRS_HAVE_WEBGL1)
    assert(!webgl1);
#endif
#if defined(TORIRS_HAVE_GLES3)
    assert(!gles3);
#endif
    /* Every start says it, so leaving the OSRS z-buffer for any other kind
     * turns it off. */
    App_SetSoftwareRsZBuffer(&app, kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF);
    switch( kind )
    {
    case TORIRS_RENDERER_KIND_SOFTWARE:
    case TORIRS_RENDERER_KIND_SOFTWARE_DEPTH:
    case TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF:
        /* Nothing to start. The depth kind is the world mode alone: App_Render
         * reads it and puts Soft3D on its frame-wide z-buffer -- the same
         * contract as every GPU depth renderer. The OSRS z-buffer keeps the
         * painter's world and is Soft3D's own two-pass mode. */
        App_SetWorldRenderMode(
            &app,
            kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, false);
        return true;
#if defined(TORIRS_HAVE_GL3)
    case TORIRS_RENDERER_KIND_OPENGL3:
    case TORIRS_RENDERER_KIND_OPENGL3_DEPTH:
    case TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING:
    case TORIRS_RENDERER_KIND_OPENGL3_OS241TFA:
    {
        bool const tfa = kind == TORIRS_RENDERER_KIND_OPENGL3_OS241TFA;
        bool const osrs = tfa || kind == TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING;
        /* The OSRS pass is a depth pass, but over the painter's world: its
         * translucent half replays the painter's order. */
        bool const depth = kind == TORIRS_RENDERER_KIND_OPENGL3_DEPTH;
        /* Post-TFA OSRS's texture projectors live in its own vertex, so its
         * handle is made for it; Sailing OSRS runs on the plain one. */
        gl3 = tfa ? ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                  : ToriPlatformSDL2_Renderer_GL3_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(gl3);
        bool const started =
            tfa    ? ToriPlatformSDL2_Renderer_GL3_Os241TfaInit(gl3, PlatformWindow_GLWindow(platform), app.scene)
            : osrs ? ToriPlatformSDL2_Renderer_GL3_Os235SailingInit(gl3, PlatformWindow_GLWindow(platform), app.scene)
                   : ToriPlatformSDL2_Renderer_GL3_Init(gl3, PlatformWindow_GLWindow(platform), app.scene, depth);
        if( !started )
        {
            TORIRS_ERR("GL3 renderer init failed\n");
            ToriPlatformSDL2_Renderer_GL3_Free(gl3);
            gl3 = NULL;
            return false;
        }
        /* The depth pass needs the app to stop collecting the visible set
         * through the tile wavefront and the opaque face-distance sort;
         * that is what TORIRS_WORLD_DEPTH selects. Same contract as D3D9. */
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
        return true;
    }
#endif
#if defined(TORIRS_HAVE_GLES2)
    case TORIRS_RENDERER_KIND_GLES2:
    case TORIRS_RENDERER_KIND_GLES2_DEPTH:
    {
        bool const depth = kind == TORIRS_RENDERER_KIND_GLES2_DEPTH;
        gles2 = ToriPlatformAndroid_Renderer_GLES2_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(gles2);
        if( !(depth ? ToriPlatformAndroid_Renderer_GLES2_ZBufferInit(gles2, PlatformWindow_GLWindow(platform), app.scene)
                    : ToriPlatformAndroid_Renderer_GLES2_PainterInit(
                          gles2, PlatformWindow_GLWindow(platform), app.scene)) )
        {
            TORIRS_ERR("GLES2 renderer init failed\n");
            ToriPlatformAndroid_Renderer_GLES2_Free(gles2);
            gles2 = NULL;
            return false;
        }
        /* Same contract as D3D9 and GL3: the depth pass needs the app to
         * stop collecting the visible set through the tile wavefront and
         * the opaque face-distance sort. */
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
        /* The lane wraps the renderer made here and keeps driving through
         * `gles2` for everything but the frame itself. */
        if( renderer_gles2_dualcore )
            gles2_dualcore_lane = ToriPlatformAndroid_Renderer_GLES2_DualCore_New(ToriPlatformAndroid_Renderer_GLES2_Core(gles2), depth);
#endif
        return true;
    }
#endif
#if defined(TORIRS_HAVE_WEBGL1)
    case TORIRS_RENDERER_KIND_WEBGL1:
    case TORIRS_RENDERER_KIND_WEBGL1_DEPTH:
    {
        bool const depth = kind == TORIRS_RENDERER_KIND_WEBGL1_DEPTH;
        webgl1 = ToriPlatformWeb_Renderer_WebGL1_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(webgl1);
        if( !(depth
                  ? ToriPlatformWeb_Renderer_WebGL1_ZBufferInit(webgl1, PlatformWindow_GLWindow(platform), app.scene)
                  : ToriPlatformWeb_Renderer_WebGL1_PainterInit(
                        webgl1, PlatformWindow_GLWindow(platform), app.scene)) )
        {
            TORIRS_ERR("WebGL1 renderer init failed\n");
            ToriPlatformWeb_Renderer_WebGL1_Free(webgl1);
            webgl1 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
        return true;
    }
#endif
#if defined(TORIRS_HAVE_GLES3)
    case TORIRS_RENDERER_KIND_GLES3:
    case TORIRS_RENDERER_KIND_GLES3_DEPTH:
    case TORIRS_RENDERER_KIND_GLES3_OS235SAILING:
    case TORIRS_RENDERER_KIND_GLES3_OS241TFA:
    {
        bool const depth = kind == TORIRS_RENDERER_KIND_GLES3_DEPTH;
        bool const sailing = kind == TORIRS_RENDERER_KIND_GLES3_OS235SAILING;
        bool const tfa = kind == TORIRS_RENDERER_KIND_GLES3_OS241TFA;
        bool started;
        /* Each OSRS renderer bakes the world in its own vertex, so its handle
         * is made for it. Its world is the painter's (TORIRS_WORLD_PAINTER):
         * the translucent pass replays that order. */
        gles3 = tfa       ? ToriPlatformAndroid_Renderer_GLES3_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                : sailing ? ToriPlatformAndroid_Renderer_GLES3_NewOs235Sailing(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                          : ToriPlatformAndroid_Renderer_GLES3_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(gles3);
        started = tfa       ? ToriPlatformAndroid_Renderer_GLES3_Os241TfaInit(gles3, PlatformWindow_GLWindow(platform), app.scene)
                  : sailing ? ToriPlatformAndroid_Renderer_GLES3_Os235SailingInit(gles3, PlatformWindow_GLWindow(platform), app.scene)
                  : depth   ? ToriPlatformAndroid_Renderer_GLES3_ZBufferInit(gles3, PlatformWindow_GLWindow(platform), app.scene)
                            : ToriPlatformAndroid_Renderer_GLES3_PainterInit(gles3, PlatformWindow_GLWindow(platform), app.scene);
        if( !started )
        {
            TORIRS_ERR("GLES3 renderer init failed\n");
            ToriPlatformAndroid_Renderer_GLES3_Free(gles3);
            gles3 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
        return true;
    }
#endif
#if defined(TORIRS_HAVE_WEBGL2)
    case TORIRS_RENDERER_KIND_WEBGL2:
    case TORIRS_RENDERER_KIND_WEBGL2_DEPTH:
    case TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING:
    case TORIRS_RENDERER_KIND_WEBGL2_OS241TFA:
    {
        bool const depth = kind == TORIRS_RENDERER_KIND_WEBGL2_DEPTH;
        bool const tfa = kind == TORIRS_RENDERER_KIND_WEBGL2_OS241TFA;
        bool const osrs = tfa || kind == TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING;
        /* Each OSRS renderer's world is baked in its own vertex, so its
         * handle is made for it. Its world is the painter's
         * (TORIRS_WORLD_PAINTER): the translucent pass replays that order. */
        webgl2 = tfa ? ToriPlatformWeb_Renderer_WebGL2_NewOs241Tfa(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                 : osrs
                     ? ToriPlatformWeb_Renderer_WebGL2_NewOs235Sailing(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H)
                     : ToriPlatformWeb_Renderer_WebGL2_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(webgl2);
        if( !(tfa ? ToriPlatformWeb_Renderer_WebGL2_Os241TfaInit(webgl2, PlatformWindow_GLWindow(platform), app.scene)
              : osrs ? ToriPlatformWeb_Renderer_WebGL2_Os235SailingInit(webgl2, PlatformWindow_GLWindow(platform), app.scene)
              : depth
                  ? ToriPlatformWeb_Renderer_WebGL2_ZBufferInit(webgl2, PlatformWindow_GLWindow(platform), app.scene)
                  : ToriPlatformWeb_Renderer_WebGL2_PainterInit(
                        webgl2, PlatformWindow_GLWindow(platform), app.scene)) )
        {
            TORIRS_ERR("WebGL2 renderer init failed\n");
            ToriPlatformWeb_Renderer_WebGL2_Free(webgl2);
            webgl2 = NULL;
            return false;
        }
        /* Same contract as every other GPU renderer: the depth pass needs the
         * app to stop collecting the visible set through the tile wavefront
         * and the opaque face-distance sort. */
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
        return true;
    }
#endif
#if defined(TORIRS_HAVE_D3D9)
    case TORIRS_RENDERER_KIND_D3D9:
    case TORIRS_RENDERER_KIND_D3D9_DEPTH:
    case TORIRS_RENDERER_KIND_D3D9_OS235SAILING:
    case TORIRS_RENDERER_KIND_D3D9_OS241TFA:
    {
        bool const depth = kind == TORIRS_RENDERER_KIND_D3D9_DEPTH;
        bool const sailing = kind == TORIRS_RENDERER_KIND_D3D9_OS235SAILING;
        bool const tfa = kind == TORIRS_RENDERER_KIND_D3D9_OS241TFA;
        void* const window = PlatformWindow_NativeWindowHandle(platform);
        bool started;
        d3d9 = ToriPlatformWin32_Renderer_D3D9_New(UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        assert(d3d9);
        /* The OSRS renderers' world is the painter's (TORIRS_WORLD_PAINTER):
         * the translucent pass replays that order. */
        started = tfa       ? ToriPlatformWin32_Renderer_D3D9_Os241TfaInit(d3d9, window, app.scene)
                  : sailing ? ToriPlatformWin32_Renderer_D3D9_Os235SailingInit(d3d9, window, app.scene)
                            : ToriPlatformWin32_Renderer_D3D9_Init(d3d9, window, app.scene, depth);
        if( !started )
        {
            TORIRS_ERR("D3D9 fixed-function renderer init failed\n");
            ToriPlatformWin32_Renderer_D3D9_Free(d3d9);
            d3d9 = NULL;
            return false;
        }
        App_SetWorldRenderMode(&app, depth ? TORIRS_WORLD_DEPTH : TORIRS_WORLD_PAINTER);
        App_SetRendererAnimatesTextures(&app, true);
        return true;
    }
#endif
    default:
        break;
    }
    assert(0 && "renderer_built() said yes to a renderer with no start");
    return false;
}

/*
 * Everything a renderer allocates -- its own state and, through trspk, its
 * atlases, batches and model arenas -- lives in the renderer group from its
 * start to its stop, and the group's end proves the stop freed all of it.
 * Soft3D gets the group too and leaves it empty.
 */
static void
renderer_memory_end(void)
{
    ToriMem_PointTRSPK(ToriMem_LibTRSPK());
    ToriMem_RendererEnd();
}

bool
renderer_start(enum ToriRS_RendererKind kind)
{
    ToriMem_RendererBegin();
    ToriMem_PointTRSPK(ToriMem_Renderer());
    if( renderer_start_kind(kind) )
        return true;
    renderer_memory_end();
    return false;
}

/* Free whichever GPU renderer is live, then check it freed everything. Soft3D
 * has nothing to free. */
void
renderer_stop(void)
{
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
    /* Before the renderer it wraps: the join must come first. */
    ToriPlatformAndroid_Renderer_GLES2_DualCore_Free(gles2_dualcore_lane);
    gles2_dualcore_lane = NULL;
#endif
#if defined(TORIRS_HAVE_GLES2)
    ToriPlatformAndroid_Renderer_GLES2_Free(gles2);
    gles2 = NULL;
#endif
#if defined(TORIRS_HAVE_WEBGL2)
    ToriPlatformWeb_Renderer_WebGL2_Free(webgl2);
    webgl2 = NULL;
#endif
#if defined(TORIRS_HAVE_WEBGL1)
    ToriPlatformWeb_Renderer_WebGL1_Free(webgl1);
    webgl1 = NULL;
#endif
#if defined(TORIRS_HAVE_GLES3)
    ToriPlatformAndroid_Renderer_GLES3_Free(gles3);
    gles3 = NULL;
#endif
#if defined(TORIRS_HAVE_GL3)
    ToriPlatformSDL2_Renderer_GL3_Free(gl3);
    gl3 = NULL;
#endif
#if defined(TORIRS_HAVE_D3D9)
    ToriPlatformWin32_Renderer_D3D9_Free(d3d9);
    d3d9 = NULL;
#endif
    renderer_memory_end();
}

/* Move the window to `kind`'s present and start it; false leaves nothing live. */
static bool
renderer_bring_up(enum ToriRS_RendererKind kind)
{
    if( !PlatformWindow_SetPresent(platform, renderer_present(kind)) )
    {
        TORIRS_ERR("renderer: this window cannot present for renderer %d\n", (int)kind);
        return false;
    }
    return renderer_start(kind);
}

/*
 * Replace the running renderer with `kind`. On failure the previous renderer
 * is brought back, and Soft3D if even that will not start -- the loop always
 * has something to draw with.
 */
static bool
renderer_switch(enum ToriRS_RendererKind kind)
{
    enum ToriRS_RendererKind const previous = renderer_active;
    bool started;
    uint64_t const begin_ms = PlatformWindow_Ticks64();

    assert(kind != renderer_active);
    renderer_stop();
    /* A stage the old renderer was preparing went with it, and the new one
     * opts back in to staging (ToriDraw_SceneSetBatchStaging) only if it can
     * hold one. */
    ToriDraw_SceneStageBatchForget(app.scene);
    started = renderer_bring_up(kind);
    if( started )
        renderer_active = kind;
    else if( renderer_bring_up(previous) )
        renderer_active = previous;
    else
    {
        bool const software = renderer_bring_up(TORIRS_RENDERER_KIND_SOFTWARE);
        assert(software);
        (void)software;
        renderer_active = TORIRS_RENDERER_KIND_SOFTWARE;
    }

    /*
     * A retained renderer learns the scene only from its load events, and the
     * ones for everything already loaded were drained by the renderer that
     * was just freed. Whatever is still queued is from before the switch and
     * describes a scene the replay covers whole, so it goes first -- a load
     * left in the queue would be baked twice. Soft3D reads the scene directly
     * and needs no replay.
     */
    ToriDraw_SceneFrameEnd(app.scene);
    if( !renderer_is_software(renderer_active) )
        ToriDraw_SceneReemitRendererLoads(app.scene);

    TORIRS_REPORT(
        "renderer: %d -> %d %s in %llu ms\n",
        (int)previous,
        (int)kind,
        started ? "started" : "refused",
        (unsigned long long)(PlatformWindow_Ticks64() - begin_ms));
    return started;
}

/*
 * The surface is back after frames that had none, and the running renderer is
 * retained: it missed the scene's events those frames spent
 * (ToriRS_SurfacePlan_Frame). Restart it as itself and replay every load the
 * scene holds into it, as a switch to it would -- before it draws, so the
 * first frame back draws a scene it is level with. Soft3D if it will not
 * start again.
 */
void
renderer_rebake(int frames_without)
{
    enum ToriRS_RendererKind const kind = renderer_active;
    uint64_t const begin_ms = PlatformWindow_Ticks64();

    assert(!renderer_is_software(kind));
    renderer_stop();
    ToriDraw_SceneStageBatchForget(app.scene);
    if( !renderer_bring_up(kind) )
    {
        bool const software = renderer_bring_up(TORIRS_RENDERER_KIND_SOFTWARE);
        assert(software);
        (void)software;
        renderer_active = TORIRS_RENDERER_KIND_SOFTWARE;
    }
    ToriDraw_SceneFrameEnd(app.scene);
    if( !renderer_is_software(renderer_active) )
        ToriDraw_SceneReemitRendererLoads(app.scene);
    TORIRS_REPORT(
        "renderer: %d re-baked as %d after %d frame(s) with no surface, in %llu ms\n",
        (int)kind,
        (int)renderer_active,
        frames_without,
        (unsigned long long)(PlatformWindow_Ticks64() - begin_ms));
}

/* What each frame does with no surface, and the re-bake owed when it returns
 * (platform/surface_plan.h). */
struct ToriRS_SurfacePlan main_surface_plan;

/*
 * Between two frames: start the renderer Client Settings asks for, if it is
 * not the one running.
 */
void
renderer_follow_request(void)
{
    int const request = RS_CS2Host_RendererRequest(&app.host);
    enum ToriRS_RendererKind const wanted = request == RS_CS2_RENDERER_LAUNCH_DEFAULT
                                                ? renderer_launch
                                                : (enum ToriRS_RendererKind)(request - 1);

    if( renderer_refused && request != renderer_refused )
        renderer_refused = 0;
    if( wanted != renderer_active && request != renderer_refused )
    {
        if( !(renderer_available() & TORIRS_RENDERER_KIND_BIT(wanted)) )
        {
            /* A pick saved on a machine or build with a renderer this one
             * lacks. Left in the store: it is the player's, and the machine
             * that can honour it still reads the same file. */
            TORIRS_REPORT("renderer: %d is not available here\n", (int)wanted);
            renderer_refused = request;
        }
        /* A world load mid-batch has members still to be announced; the
         * replay would bake them before the batch does. Next frame. */
        /* Only a new window presents that way (Android): the pick is in the
         * store, so the restart boots into it (main_saved_renderer_pick). */
        else if( !PlatformWindow_PresentAvailable(platform, renderer_present(wanted)) )
        {
            if( !renderer_restart_asked )
            {
                /* A reconnect, not a logout: the next run asks for this very
                 * session back (--user/--resume, GAMERECONNECT), as a
                 * reloaded page does. Nothing is sent to end it; the socket
                 * closing with the client is all the server sees. */
                char user[64];
                char token[80];
                char const* args[4] = { "--user", user, "--resume", token };
                int const resume = App_SessionResume(&app, user, (int)sizeof(user), token,
                                                     (int)sizeof(token));

                renderer_restart_asked = true;
                TORIRS_REPORT(
                    "renderer: %d needs a new window; restarting the client%s\n", (int)wanted,
                    resume ? " (reconnecting)" : "");
                if( !PlatformWindow_RequestRestart(platform, args, resume ? 4 : 0) )
                    renderer_refused = request;
            }
        }
        else if( !ToriDraw_SceneBatchBuilding(app.scene) )
        {
            if( !renderer_switch(wanted) )
                renderer_refused = request;
        }
    }
    renderer_publish();
}
