/*
 * v3's OpenGL 3 renderer with a depth buffer. v3's own frame walk is not used, for it finds the
 * world in v3's scene; its frame is made of the same calls as v3's other OpenGL renderers make it
 * (platform_sdl2_renderer_gl3_os235sailing.c).
 */
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "platform/platform_sdl2_renderer_gl3.h"
#include "platform/platform_sdl2_renderer_gl3_internal.h"
#include "platform/platform_sdl2_renderer_gl3zb.h"
#include "platform/renderer_gpu.h"
#include "render/torirs_renderer_kind.h"
#include "toridraw_scene.h"

#include <assert.h>

struct RendererGL3
{
    struct RendererGpu gpu;
    struct PlatformWindow* window;
    struct ToriPlatformSDL2_Renderer_GL3* gl3;
    /* It does not start without one. Empty; Scene's takes its place. */
    struct ToriDraw_Scene* empty;
};

static void
gl3_stop(void* user)
{
    struct RendererGL3* const self = user;

    ToriPlatformSDL2_Renderer_GL3_Free(self->gl3);
    ToriDraw_SceneFree(self->empty);
    RendererGpu_Free(&self->gpu);
    ToriMem_Free(ToriMem_Renderer(), self);
}

static void
gl3_execute(
    void* driver,
    struct ToriRS_RenderCommand const* command)
{
    ToriPlatformSDL2_Renderer_GL3_Execute(driver, command);
}

static void
gl3_forget(
    void* driver,
    SceneId thing)
{
    GL3ZB_ForgetElement(driver, thing);
}

static void
gl3_scale_interface(
    void* driver,
    bool scale)
{
    ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(
        driver, scale ? 2 : 0); /* 2: v3's default */
}

static void*
gl3_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    struct RendererGL3* const self = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*self));

    assert(self);
    self->window = window;
    self->empty = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->gl3 = ToriPlatformSDL2_Renderer_GL3_New(width, height);
    self->gpu.driver = self->gl3;
    self->gpu.execute = gl3_execute;
    self->gpu.forget = gl3_forget;
    self->gpu.scale_interface = gl3_scale_interface;
    if( !ToriPlatformSDL2_Renderer_GL3_Init(
            self->gl3, PlatformWindow_GLWindow(window), self->empty, true) )
    {
        gl3_stop(self);
        return NULL;
    }
    RendererGpu_LoadBarFont(&self->gpu);
    /* The zones are this one's. */
    ToriPlatformSDL2_Renderer_GL3_Ready(self->gl3);
    return self;
}

static void
gl3_use(
    void* user,
    struct ToriDraw_Scene* scene)
{
    struct RendererGL3* const self = user;

    assert(scene);
    self->gl3->scene = scene;
    RendererGpu_UseScene(&self->gpu, scene);
}

static void
draw_list(
    struct RendererGL3* self,
    struct Picture const* picture)
{
    struct ToriRS_Frame frame = picture->frame; /* a walk moves its cursors */
    struct GL3FrameState state;

    ToriRS_FrameSetScene(&frame, self->gl3->scene);
    gl3_frame_begin(self->gl3, &frame, &state);
    RendererGpu_DrawPicture(&self->gpu, picture, &frame);
    gl3_frame_present(self->gl3, &frame, &state);
    gl3_bake_frame(self->gl3, &state);
    gl3_frame_finish(self->gl3, &state);
}

static void
gl3_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererGL3* const self = user;

    RendererGpu_FreeUnusedZones();
    ToriPlatformSDL2_Renderer_GL3_SetViewport(self->gl3, picture->width, picture->height);
    if( picture->loading_percent >= 0 || picture->loading_words )
        ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
            self->gl3, picture->loading_percent, RENDERER_BAR_FONT, picture->loading_words);
    else
    {
        if( picture->world )
            RendererGpu_SetMap(&self->gpu, picture);
        draw_list(self, picture);
    }
    PlatformWindow_PresentGL(self->window);
}

static bool
gl3_read(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformSDL2_Renderer_GL3_ReadPixels(
        ((struct RendererGL3*)user)->gl3, pixels, width, height);
}

struct Renderer const Renderer_GL3 = {
    .name = "gl3",
    .kind = TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
    .gl = true,
    .features = { .tests_depth = true, .keeps_zones = true, .scrolls_textures = true },
    .start = gl3_start,
    .stop = gl3_stop,
    .use = gl3_use,
    .draw = gl3_draw,
    .read = gl3_read,
    .told = RENDERER_GPU_TOLD,
};
