/*
 * v3's OpenGL 3 renderer with a depth buffer. v3's own frame walk is not used, for it finds the
 * world in v3's scene; its frame is made of the same calls as v3's other OpenGL renderers make it
 * (platform_sdl2_renderer_gl3_os235sailing.c).
 */
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "perf/client_monitor.h"
#include "platform/platform_sdl2_renderer_gl3.h"
#include "platform/platform_sdl2_renderer_gl3_internal.h"
#include "platform/platform_sdl2_renderer_gl3zb.h"
#include "platform/renderer_gpu.h"
#include "platform/vertex_makers.h"
#include "render/torirs_renderer_kind.h"
#include "render/trspk_toridraw.h"
#include "telemetry/telemetry.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

struct RendererGL3
{
    struct RendererGpu gpu;
    struct PlatformWindow* window;
    struct ToriPlatformSDL2_Renderer_GL3* gl3;
    /* It does not start without one. Empty; Scene's takes its place. */
    struct ToriDraw_Scene* empty;
};

/* ---- vertices that came with a zone ---- */

/* v3 names its own renderer alone when it asks for them. */
static struct RendererGL3* g_running;

static void
make_v3_vertices(
    void* driver,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vertices,
    struct TRSPK_Triangles* triangles)
{
    gl3_zone_record_bake_os1(driver, part, record, vertices, triangles, 0);
}

/* What v3's gl3_bake_face reads from the texture: where it is on the atlas, whether it has holes,
 * how it moves. */
static void
write_texture_fields(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    Gl3Vertex face[3])
{
    int const name = (int)face[0].tex_id;
    struct ToriDraw_Texture const* const texture =
        ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(gl3->scene)->texture_map, name);
    float const slot = trspk_encode_vertex_tex_id(
        (int)gl3_texture_cell(gl3, name) - 1, texture && !texture->opaque, (int)gl3->tex_cap);
    float const mode =
        texture ? trspk_pack_gpu_uv_mode(texture->animation_direction, texture->animation_speed)
                : 0.0f;

    for( int i = 0; i < 3; i++ )
    {
        face[i].tex_id = slot;
        face[i].uv_mode = mode;
    }
}

/* ToriPlatformSDL2_Renderer_GL3::zone_record_bake. */
static void
write_zone_record(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base)
{
    struct RendererGpu* const gpu = &g_running->gpu;
    struct TRSPK_ZoneRecord const* const at = trspk_zone_record(gl3->bake.zones, record);
    uint32_t const count = at->vertex_count;
    Gl3Vertex* const to = trspk_vbo_span(vbo, base, count);

    memcpy(to, RendererGpu_FindVertices(gpu, at->element_id), (size_t)count * sizeof(*to));
    for( uint32_t v = 0; v < count; v += 3 )
    {
        if( to[v].tex_id >= 0 )
            write_texture_fields(gl3, &to[v]);
        trspk_triangles_set(
            triangles, trspk_triangles_index_from_vertex(base + v), TRSPK_TRIANGLES_ATLAS);
    }
    trspk_vbo_mark_dirty_range(vbo, base, count);
    gl3_world_record_count(gl3, at->model);
    if( gpu->vertex_check )
        RendererGpu_CheckVertices(
            gpu, TRSPK_VERTEX_FORMAT_OPENGL3_OS1, make_v3_vertices, part, record, to, count);
}

/* ---- */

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
gl3_forget_instance(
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
    self->gpu.forget_instance = gl3_forget_instance;
    self->gpu.scale_interface = gl3_scale_interface;
    if( !ToriPlatformSDL2_Renderer_GL3_Init(
            self->gl3, PlatformWindow_GLWindow(window), self->empty, true) )
    {
        gl3_stop(self);
        return NULL;
    }
    g_running = self;
    self->gl3->zone_record_bake = write_zone_record;
    RendererGpu_StartVertexCheck(&self->gpu);
    RendererGpu_LoadLoadingFont(&self->gpu);
    /* The zones are this one's. */
    ToriPlatformSDL2_Renderer_GL3_Ready(self->gl3);
    return self;
}

static void
gl3_handle_command(
    void* user,
    struct SceneCommand const* command)
{
    struct RendererGL3* const self = user;

    if( command->kind == SCENE_RESET )
        self->gl3->scene = command->u.reset.toridraw_scene;
    RendererGpu_HandleCommand(&self->gpu, command);
}

static void
draw_picture(
    struct RendererGL3* self,
    struct Picture const* picture)
{
    struct ToriRS_Frame frame = picture->v3_frame; /* a walk moves its cursors */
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
    int bar_width;
    int bar_height;
    unsigned bar_serial;
    uint32_t const* const bar =
        PlatformWindow_TitleBarPixels(self->window, &bar_width, &bar_height, &bar_serial);

    RendererGpu_FreeUnusedZones();
    ToriPlatformSDL2_Renderer_GL3_SetViewport(self->gl3, picture->width, picture->height);
    ToriPlatformSDL2_Renderer_GL3_SetClientScaling(self->gl3, &picture->scaling);
    ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(self->gl3, picture->interface_filter);
    /* What of the window is not the game's: the plugins' part, and the bar at the top. */
    ToriPlatformSDL2_Renderer_GL3_SetHostTopInset(self->gl3, bar_height);
    ToriPlatformSDL2_Renderer_GL3_SetHostRightInset(
        self->gl3, PlatformWindow_ChromeWidth(self->window));
    if( picture->loading_percent >= 0 || picture->loading_text )
        ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
            self->gl3, picture->loading_percent, RENDERER_BAR_FONT, picture->loading_text);
    else
    {
        if( picture->world_order )
            RendererGpu_SetVisibleZones(&self->gpu, picture);
        draw_picture(self, picture);
    }
    if( bar )
        ToriPlatformSDL2_Renderer_GL3_DrawTitleBar(
            self->gl3, bar, bar_width, bar_height, bar_serial);
    PlatformWindow_PresentGL(self->window);
}

static void
gl3_skip_frame(void* user)
{
    (void)user;
    RendererGpu_FreeUnusedZones();
}

static bool
gl3_read_pixels(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return ToriPlatformSDL2_Renderer_GL3_ReadPixels(
        ((struct RendererGL3*)user)->gl3, pixels, width, height);
}

/* v3 has it only in a build that measures. */
#if TORIRS_CLIENT_MONITOR
static void
gl3_describe_gpu(
    void* user,
    struct GpuDescription* out)
{
    char const* name;
    char const* driver;

    ToriPlatformSDL2_Renderer_GL3_MonitorInfo(
        ((struct RendererGL3*)user)->gl3, &name, &driver, &out->bytes);
    RendererGpu_CopyDescription(out, name, driver);
}
#define DESCRIBE_GPU gl3_describe_gpu
#else
#define DESCRIBE_GPU NULL
#endif

struct Renderer const Renderer_GL3 = {
    .name = "gl3",
    .kind = TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
    .present = PLATFORM_PRESENT_GL,
    .features = { .has_depth_test = true,
                 .keeps_static_vertices = true,
                 .scrolls_textures = true,
                 .needs_uploads = true,
                 .vertex_maker = VERTICES_GL3 },
    .start = gl3_start,
    .stop = gl3_stop,
    .handle_command = gl3_handle_command,
    .upload = RendererGpu_UploadData,
    .draw = gl3_draw,
    .skip_frame = gl3_skip_frame,
    .read_pixels = gl3_read_pixels,
    .describe_gpu = DESCRIBE_GPU,
};
