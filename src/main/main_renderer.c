#include "main/main_internal.h"

/*
 * The back ends this lane built, each compiled whole or not at all
 * (main/main_renderer_<api>.c). The one #if ladder for renderers is here.
 */
static struct MainRendererBackend const* const main_renderer_backends[] = {
#if defined(TORIRS_HAVE_GL3)
    &MainRenderer_GL3,
#endif
#if defined(TORIRS_HAVE_D3D9)
    &MainRenderer_D3D9,
#endif
#if defined(TORIRS_HAVE_GLES2)
    &MainRenderer_GLES2,
#endif
#if defined(TORIRS_HAVE_GLES3)
    &MainRenderer_GLES3,
#endif
#if defined(TORIRS_HAVE_WEBGL1)
    &MainRenderer_WebGL1,
#endif
#if defined(TORIRS_HAVE_WEBGL2)
    &MainRenderer_WebGL2,
#endif
    &MainRenderer_Software,
};
#define MAIN_RENDERER_BACKEND_COUNT (sizeof(main_renderer_backends) / sizeof(main_renderer_backends[0]))

/* The back end that draws `kind`, or NULL when this lane did not build it. */
static struct MainRendererBackend const*
main_renderer_backend_of(enum ToriRS_RendererKind kind)
{
    for( size_t i = 0; i < MAIN_RENDERER_BACKEND_COUNT; i++ )
        if( main_renderer_backends[i]->kinds & TORIRS_RENDERER_KIND_BIT(kind) )
            return main_renderer_backends[i];
    return NULL;
}

/* The back end drawing now: the GPU one that is live, or software. */
struct MainRendererBackend const*
MainRenderer_Live(struct MainHost const* host)
{
    assert(host);
    for( size_t i = 0; i < MAIN_RENDERER_BACKEND_COUNT; i++ )
        if( main_renderer_backends[i]->live && main_renderer_backends[i]->live(host) )
            return main_renderer_backends[i];
    return &MainRenderer_Software;
}

/*
 * Draw and present one frame with the live back end.
 *
 * Device options 15 and 30..33 are presentation state, just like option 27's
 * canvas size. Apply them immediately after the click that changed them and
 * to every renderer lane; each setter is cheap while the value is unchanged.
 * The interface filter (15) samples interface art a GPU lane draws larger than
 * it is; the output filter samples the finished frame onto the window.
 */
void
MainRenderer_PresentFrame(struct MainHost* host)
{
    struct MainPresent p;

    assert(host);
    p.app = &host->app;
    p.platform = host->platform;
    p.interface_scale_mode = RS_CS2Host_UiScaleMode(&host->app.host);
    p.world_depth = MainRenderer_ActiveIsDepth(host);
    p.world_osrs = MainRenderer_ActiveOsrs(host);
    App_ClientScaleSettings(&host->app, &p.client_scale);
    PlatformWindow_SetClientScaling(host->platform, &p.client_scale);
    {
        /* The readout the settings page shows. The renderers place the frame
         * with the same function and the same inputs, so this is what they
         * drew, not an estimate of it. */
        struct ClientScalePresent present;
        int area_w = 0;
        int area_h = 0;
        PlatformWindow_GameAreaPixels(host->platform, &area_w, &area_h);
        ClientScale_Present(
            &p.client_scale,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            area_w,
            area_h,
            &present);
        App_SetClientScalePresent(&host->app, &present);
    }
    MainRenderer_Live(host)->present_frame(host, &p);
}

/* App_RunOnce returned no frame commit. The software surface can safely
 * re-upload its retained pixels (useful after a window expose), but swapping an
 * undrawn GL backbuffer can alternate to older contents and a D3D9 DISCARD
 * swapchain explicitly does not preserve its backbuffer. GPU back ends leave
 * their front buffers alone; the window/compositor retains the last committed
 * frame. */
void
MainRenderer_PresentRetained(struct MainHost* host)
{
    struct MainRendererBackend const* backend;

    assert(host);
    backend = MainRenderer_Live(host);
    if( backend->present_retained )
        backend->present_retained(host);
}





/*
 * Whether the live renderer is a family's DEPTH one.
 *
 * The GPU families whose painter and depth passes are separate renderers --
 * two sets of entry points over one handle, no flag and no mode field --
 * are selected by this. It is deliberately the only such test in the
 * program: below it nothing asks again. @see 3rd/trspk/es3/trspk_es3.h.
 */
bool
MainRenderer_ActiveIsDepth(struct MainHost* host)
{
    assert(host);
    return host->renderer.active == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_OPENGL3_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_GLES2_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_GLES3_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_D3D9_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_WEBGL1_DEPTH ||
           host->renderer.active == TORIRS_RENDERER_KIND_WEBGL2_DEPTH;
}
/*
 * Which OSRS z-buffer renderer is live, if any: Sailing or Post-TFA, on either
 * family. Each is its own set of entry points on every lane's handle. Asked
 * where MainRenderer_ActiveIsDepth is, and nowhere else.
 */
enum MainOsrsRenderer
MainRenderer_ActiveOsrs(struct MainHost* host)
{
    assert(host);
    if( host->renderer.active == TORIRS_RENDERER_KIND_WEBGL2_OS241TFA ||
        host->renderer.active == TORIRS_RENDERER_KIND_OPENGL3_OS241TFA ||
        host->renderer.active == TORIRS_RENDERER_KIND_GLES3_OS241TFA ||
        host->renderer.active == TORIRS_RENDERER_KIND_D3D9_OS241TFA )
        return MAIN_OS241TFA;
    if( host->renderer.active == TORIRS_RENDERER_KIND_WEBGL2_OS235SAILING ||
        host->renderer.active == TORIRS_RENDERER_KIND_OPENGL3_OS235SAILING ||
        host->renderer.active == TORIRS_RENDERER_KIND_GLES3_OS235SAILING ||
        host->renderer.active == TORIRS_RENDERER_KIND_D3D9_OS235SAILING )
        return MAIN_OS235SAILING;
    return MAIN_OSRS_NONE;
}
/* Soft3D, painter or depth-buffered: the kinds with no GPU handle, that read
 * the scene directly and present a software frame. */
bool
MainRenderer_IsSoftware(enum ToriRS_RendererKind kind)
{
    return kind == TORIRS_RENDERER_KIND_SOFTWARE || kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH ||
           kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF;
}
/*
 * A frame a replay seek holds (App_RenderSkipHold) on a retained renderer.
 *
 * A retained renderer learns the scene from the load events a drawn frame
 * hands it ahead of its passes (models, poses and textures baked, zones,
 * sprites dropped), and a frame that drains them without drawing loses them
 * for good: the next one draws a scene the renderer never saw. So a held
 * frame used to be drawn -- and presented -- on a GPU lane, and the browser
 * showed every seek: the session restarting, the chase, the pre-roll. Here the
 * events go to the renderer one command at a time instead, outside any frame:
 * nothing is cleared, drawn or presented, the last frame drawn before the seek
 * stays up, and the frame the seek lands on draws a scene the renderer is
 * level with. The caller spends the queue (ToriDraw_SceneFrameEnd) after.
 *
 * Every GPU lane learns a held frame (main_renderer_webgl2.c was the first,
 * the replay page's renderer); Soft3D, which reads the scene itself, has no
 * hook and keeps drawing its held frames. A retained lane without it would
 * be told to drop zones it never had once a seek spent their begin unread.
 */
bool
MainRenderer_CanLearnHeldFrame(struct MainHost* host)
{
    assert(host);
    return MainRenderer_Live(host)->learn_held_frame != NULL;
}

void
MainRenderer_LearnHeldFrame(struct MainHost* host)
{
    assert(host);
    assert(MainRenderer_CanLearnHeldFrame(host));
    MainRenderer_Live(host)->learn_held_frame(host);
}


enum PlatformPresent
MainRenderer_WindowPresent(enum ToriRS_RendererKind kind)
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
MainRenderer_Built(enum ToriRS_RendererKind kind)
{
    return main_renderer_backend_of(kind) != NULL;
}

/* The renderers this build has AND this window can present, as
 * TORIRS_RENDERER_KIND_BIT flags. */
unsigned
MainRenderer_Available(struct MainHost* host)
{
    assert(host);
    unsigned mask = 0;
    for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
        if( MainRenderer_Built((enum ToriRS_RendererKind)kind) &&
            (PlatformWindow_PresentAvailable(
                 host->platform, MainRenderer_WindowPresent((enum ToriRS_RendererKind)kind)) ||
             PlatformWindow_PresentOnRestart(
                 host->platform, MainRenderer_WindowPresent((enum ToriRS_RendererKind)kind))) )
            mask |= TORIRS_RENDERER_KIND_BIT(kind);
    /* A lane may be drawing with a renderer its window would not offer again
     * (Android, the browser): that one is still on the list. */
    return mask | TORIRS_RENDERER_KIND_BIT(host->renderer.active);
}


/*
 * The renderer pick in preferences.ini, read before the window exists: on a
 * lane that reaches the other present only by a new window (Android), the
 * window must be MADE for the pick, because it cannot be moved to it after
 * (MainRenderer_FollowRequest asks for that restart). 0 when there is none.
 */
int
MainRenderer_SavedPick(void)
{
    enum
    {
        DATA_MAX = 64 * 1024
    };
    /* Once, at boot: made here, not statics every process carries. */
    struct RS_Prefs* prefs;
    char* data;
    char const* path = RS_Prefs_Path();
    FILE* file;
    size_t size;
    int pick;

    if( !path )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    file = fopen(path, "rb");
    if( !file )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    data = ToriMem_Alloc(ToriMem_Process(), DATA_MAX);
    assert(data);
    prefs = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*prefs));
    assert(prefs);
    size = fread(data, 1, DATA_MAX, file);
    fclose(file);
    RS_Prefs_Defaults(prefs);
    RS_Prefs_Decode(prefs, data, (int)size);
    pick = prefs->options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_RENDERER];
    ToriMem_Free(ToriMem_Process(), prefs);
    ToriMem_Free(ToriMem_Process(), data);
    return pick;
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
MainRenderer_Publish(struct MainHost* host)
{
    assert(host);
    RS_CS2Host_SetRendererStatus(
        &host->app.host,
        (int)host->renderer.active,
        MainRenderer_Available(host),
        host->renderer.refused,
        (int)host->renderer.launch,
        host->renderer.launch_flagged);
#if defined(__EMSCRIPTEN__)
    {
        /* On a change only: this runs every frame (MainRenderer_FollowRequest). */
        static int told_kind = -1;
        static int told_picked = -1;
        int const picked = host->app.host.renderer_picked ? 1 : 0;
        if( told_kind != (int)host->renderer.active || told_picked != picked )
        {
            told_kind = (int)host->renderer.active;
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
renderer_start_kind(struct MainHost* host, enum ToriRS_RendererKind kind)
{
    struct MainRendererBackend const* const backend = main_renderer_backend_of(kind);

    assert(host);
    assert(backend);
    for( size_t i = 0; i < MAIN_RENDERER_BACKEND_COUNT; i++ )
        assert(!main_renderer_backends[i]->live || !main_renderer_backends[i]->live(host));
    /* Every start says it, so leaving the OSRS z-buffer for any other kind
     * turns it off. */
    App_SetSoftwareRsZBuffer(&host->app, kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF);
    return backend->start(host, kind);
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
MainRenderer_Start(struct MainHost* host, enum ToriRS_RendererKind kind)
{
    assert(host);
    ToriMem_RendererBegin();
    ToriMem_PointTRSPK(ToriMem_Renderer());
    if( renderer_start_kind(host, kind) )
        return true;
    renderer_memory_end();
    return false;
}

/* Free whichever GPU renderer is live, then check it freed everything. Soft3D
 * has nothing to free. */
void
MainRenderer_Stop(struct MainHost* host)
{
    assert(host);
    for( size_t i = 0; i < MAIN_RENDERER_BACKEND_COUNT; i++ )
        if( main_renderer_backends[i]->stop )
            main_renderer_backends[i]->stop(host);
    renderer_memory_end();
}

/* Move the window to `kind`'s present and start it; false leaves nothing live. */
static bool
renderer_bring_up(struct MainHost* host, enum ToriRS_RendererKind kind)
{
    assert(host);
    if( !PlatformWindow_SetPresent(host->platform, MainRenderer_WindowPresent(kind)) )
    {
        TORIRS_ERR("renderer: this window cannot present for renderer %d\n", (int)kind);
        return false;
    }
    return MainRenderer_Start(host, kind);
}

/*
 * Replace the running renderer with `kind`. On failure the previous renderer
 * is brought back, and Soft3D if even that will not start -- the loop always
 * has something to draw with.
 */
static bool
renderer_switch(struct MainHost* host, enum ToriRS_RendererKind kind)
{
    assert(host);
    enum ToriRS_RendererKind const previous = host->renderer.active;
    bool started;
    uint64_t const begin_ms = PlatformWindow_Ticks64(); /* wall-clock: a renderer timing report */

    assert(kind != host->renderer.active);
    MainRenderer_Stop(host);
    /* A stage the old renderer was preparing went with it, and so did its
     * zones; the new one says it prepares a stage
     * (ToriDraw_SceneSetStageSupported) only if it can. */
    ToriDraw_SceneStageForget(host->app.scene);
    started = renderer_bring_up(host, kind);
    if( started )
        host->renderer.active = kind;
    else if( renderer_bring_up(host, previous) )
        host->renderer.active = previous;
    else
    {
        bool const software = renderer_bring_up(host, TORIRS_RENDERER_KIND_SOFTWARE);
        assert(software);
        (void)software;
        host->renderer.active = TORIRS_RENDERER_KIND_SOFTWARE;
    }

    /*
     * A retained renderer learns the scene only from its load events, and the
     * ones for everything already loaded were drained by the renderer that
     * was just freed. Whatever is still queued is from before the switch and
     * describes a scene the replay covers whole, so it goes first -- a load
     * left in the queue would be baked twice. Soft3D reads the scene directly
     * and needs no replay.
     */
    ToriDraw_SceneFrameEnd(host->app.scene);
    /* Before the replay: a scene told no retained renderer runs queues no
     * loads, the replay's included. */
    ToriDraw_SceneSetRendererResources(host->app.scene, !MainRenderer_IsSoftware(host->renderer.active));
    if( !MainRenderer_IsSoftware(host->renderer.active) )
        ToriDraw_SceneReemitRendererLoads(host->app.scene);

    TORIRS_REPORT(
        "renderer: %d -> %d %s in %llu ms\n",
        (int)previous,
        (int)kind,
        started ? "started" : "refused",
        (unsigned long long)(PlatformWindow_Ticks64() - begin_ms)); /* wall-clock: a renderer timing report */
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
MainRenderer_Rebake(struct MainHost* host, int frames_without)
{
    assert(host);
    enum ToriRS_RendererKind const kind = host->renderer.active;
    uint64_t const begin_ms = PlatformWindow_Ticks64(); /* wall-clock: a renderer timing report */

    assert(!MainRenderer_IsSoftware(kind));
    MainRenderer_Stop(host);
    ToriDraw_SceneStageForget(host->app.scene);
    if( !renderer_bring_up(host, kind) )
    {
        bool const software = renderer_bring_up(host, TORIRS_RENDERER_KIND_SOFTWARE);
        assert(software);
        (void)software;
        host->renderer.active = TORIRS_RENDERER_KIND_SOFTWARE;
    }
    ToriDraw_SceneFrameEnd(host->app.scene);
    /* Before the replay: a scene told no retained renderer runs queues no
     * loads, the replay's included. */
    ToriDraw_SceneSetRendererResources(host->app.scene, !MainRenderer_IsSoftware(host->renderer.active));
    if( !MainRenderer_IsSoftware(host->renderer.active) )
        ToriDraw_SceneReemitRendererLoads(host->app.scene);
    TORIRS_REPORT(
        "renderer: %d re-baked as %d after %d frame(s) with no surface, in %llu ms\n",
        (int)kind,
        (int)host->renderer.active,
        frames_without,
        (unsigned long long)(PlatformWindow_Ticks64() - begin_ms)); /* wall-clock: a renderer timing report */
}


/* `request` could not be honoured: a pick is marked refused (not retried
 * until it moves); Default, which `refused` cannot name, comes to mean the
 * renderer running. */
static void
renderer_refuse(struct MainHost* host, int request)
{
    assert(host);
    if( request == RS_CS2_RENDERER_LAUNCH_DEFAULT )
        host->renderer.launch = host->renderer.active;
    else
        host->renderer.refused = request;
}

/*
 * Between two frames: start the renderer Client Settings asks for, if it is
 * not the one running.
 */
void
MainRenderer_FollowRequest(struct MainHost* host)
{
    assert(host);
    int const request = RS_CS2Host_RendererRequest(&host->app.host);
    /* A launch that started the saved pick (Android) reads Default from the
     * store until preferences have loaded into it, a few frames in: that is
     * not the player asking for the lane default, and following it restarted
     * the client into the same saved pick forever. Default means the lane's
     * default once the player has picked this session. */
    bool const default_is_running = host->renderer.started_saved_pick && !host->app.host.renderer_picked;
    enum ToriRS_RendererKind const wanted = request != RS_CS2_RENDERER_LAUNCH_DEFAULT
                                                ? (enum ToriRS_RendererKind)(request - 1)
                                            : default_is_running ? host->renderer.active
                                                                 : host->renderer.launch;

    if( host->renderer.refused && request != host->renderer.refused )
        host->renderer.refused = 0;
    /* `refused` 0 is "nothing refused", so Default (request 0) is never held
     * off by it: a Default that cannot be honoured moves Default to what is
     * running instead (renderer_refuse), the launch fallback's own rule. A
     * fresh Android install's Default is a GL painter, so "Default" picked
     * under a saved Software must still restart into it. */
    if( wanted != host->renderer.active &&
        (request == RS_CS2_RENDERER_LAUNCH_DEFAULT || request != host->renderer.refused) )
    {
        if( !(MainRenderer_Available(host) & TORIRS_RENDERER_KIND_BIT(wanted)) )
        {
            /* A pick saved on a machine or build with a renderer this one
             * lacks. Left in the store: it is the player's, and the machine
             * that can honour it still reads the same file. */
            TORIRS_REPORT("renderer: %d is not available here\n", (int)wanted);
            renderer_refuse(host, request);
        }
        /* A world build in place has members still to be sent with their
         * zones; the replay would send them twice. Next frame. */
        /* Only a new window presents that way (Android): the pick is in the
         * store, so the restart boots into it (MainRenderer_SavedPick). */
        else if( !PlatformWindow_PresentAvailable(host->platform, MainRenderer_WindowPresent(wanted)) )
        {
            if( !host->renderer.restart_asked )
            {
                /* A reconnect, not a logout: the next run asks for this very
                 * session back (--user/--resume, GAMERECONNECT), as a
                 * reloaded page does. Nothing is sent to end it; the socket
                 * closing with the client is all the server sees. */
                char user[64];
                char token[80];
                char const* args[4] = { "--user", user, "--resume", token };
                int const resume = App_SessionResume(&host->app, user, (int)sizeof(user), token,
                                                     (int)sizeof(token));

                host->renderer.restart_asked = true;
                TORIRS_REPORT(
                    "renderer: %d needs a new window; restarting the client%s\n", (int)wanted,
                    resume ? " (reconnecting)" : "");
                if( !PlatformWindow_RequestRestart(host->platform, args, resume ? 4 : 0) )
                    renderer_refuse(host, request);
            }
        }
        else if( !ToriDraw_SceneWorldBuilding(host->app.scene) )
        {
            if( !renderer_switch(host, wanted) )
                renderer_refuse(host, request);
        }
    }
    MainRenderer_Publish(host);
}
