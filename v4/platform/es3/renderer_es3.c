/*
 * v3's OpenGL ES 3 renderer with a depth buffer, as renderer_gl3.c is its OpenGL 3 one: its frame
 * is made of its own calls, for its own walk finds the world in v3's scene. Android's and the
 * browser's (WebGL 2) are the same but for their context (es3_context.h).
 */
#include "es3/es3_core.h"
#include "es3/trspk_es3.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "perf/client_monitor.h"
#include "platform/es3/es3_context.h"
#include "platform/renderer_gpu.h"
#include "platform/vertex_makers.h"
#include "render/torirs_renderer_kind.h"
#include "render/trspk_toridraw.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

#if defined(TORIRS_PLATFORM_WEB)
#define RENDERER_ES3_NAME "webgl2"
#define RENDERER_ES3_KIND TORIRS_RENDERER_KIND_WEBGL2_DEPTH
#else
#define RENDERER_ES3_NAME "gles3"
#define RENDERER_ES3_KIND TORIRS_RENDERER_KIND_GLES3_DEPTH
#endif

struct RendererES3
{
    struct RendererGpu gpu;
    struct PlatformWindow* window;
    struct TRSPK_Renderer_ES3* es3;
    struct Es3Context* context;
    /* It does not start without one. Empty; Scene's takes its place. */
    struct ToriDraw_Scene* empty;
    /* What is uploaded by a draw is drawn here, on one pixel (renderer_es3_upload). */
    GLuint upload_target;
    GLuint upload_pixel;
    bool lost;
};

/* ---- vertices that came with a zone ---- */

/* v3 names its own renderer alone when it asks for them. */
static struct RendererES3* g_running;

static void
make_v3_vertices(
    void* driver,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vertices,
    struct TRSPK_Triangles* triangles)
{
    es3_zone_record_bake_os1(driver, part, record, vertices, triangles, 0);
}

/* But for where its texture is on the atlas, which only this renderer knows: v3's
 * es3_bake_face_atlas keeps a place for one that is still on its way. */
static void
write_vertices(
    struct TRSPK_Renderer_ES3* es3,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    Es3Vertex const* from,
    uint32_t count)
{
    Es3Vertex* const to = trspk_vbo_span(vbo, base, count);

    memcpy(to, from, (size_t)count * sizeof(*to));
    for( uint32_t v = 0; v < count; v += 3 )
    {
        int config = ES3_TRIANGLE_UNTEXTURED;

        if( to[v].tile )
        {
            struct TRSPK_ToriDrawBakeFaceVerts face = { .tex_id = to[v].tile - 1,
                                                        .argb_a = 0xff000000u };
            struct ES3FaceAtlas atlas;

            es3_bake_face_atlas(es3, &face, &atlas);
            config = atlas.config;
            to[v].tile = to[v + 1].tile = to[v + 2].tile =
                (int16_t)(atlas.tile_row * ES3_ATLAS_COLS + atlas.tile_col);
            /* The atlas is full. */
            for( int i = 0; face.argb_a == 0 && i < 3; i++ )
                to[v + (uint32_t)i].rgba &= 0x00ffffffu;
        }
        trspk_triangles_set(triangles, trspk_triangles_index_from_vertex(base + v), config);
    }
    trspk_vbo_mark_dirty_range(vbo, base, count);
}

static void
write_zone_record(
    struct TRSPK_Renderer_ES3* es3,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base)
{
    struct RendererGpu* const gpu = &g_running->gpu;
    struct TRSPK_ZoneRecord const* const at = trspk_zone_record(es3->bake.zones, record);
    uint32_t const count = at->vertex_count;

    write_vertices(es3, vbo, triangles, base, RendererGpu_FindVertices(gpu, at->element_id), count);
    es3_zbuffer_zone_pose_baked(es3, record, at->model);
    if( gpu->vertex_check )
        RendererGpu_CheckVertices(
            gpu,
            TRSPK_VERTEX_FORMAT_GLES2_V16,
            make_v3_vertices,
            part,
            record,
            trspk_vbo_span(vbo, base, count),
            count);
}

static void
renderer_es3_stop(void* user)
{
    struct RendererES3* const self = user;

    if( self->upload_target )
    {
        glDeleteFramebuffers(1, &self->upload_target);
        glDeleteRenderbuffers(1, &self->upload_pixel);
    }
    Es3Context_Free(self->context);
    TRSPK_Renderer_ES3_Free(self->es3);
    ToriDraw_SceneFree(self->empty);
    RendererGpu_Free(&self->gpu);
    ToriMem_Free(ToriMem_Renderer(), self);
}

static void
renderer_es3_execute(
    void* driver,
    struct ToriRS_RenderCommand const* command)
{
    TRSPK_Renderer_ES3_ZBufferExecute(driver, command);
}

static void
renderer_es3_forget_instance(
    void* driver,
    SceneId thing)
{
    es3_zbuffer_element_dropped(driver, thing);
}

static void
renderer_es3_scale_interface(
    void* driver,
    bool scale)
{
    TRSPK_Renderer_ES3_SetInterfaceScaleMode(driver, scale ? 2 : 0); /* 2: v3's default */
}

/* As v3's TRSPK_Renderer_ES3_ZBufferInit, but for the depth's bits: with v3's 16 the smallest step
 * at 2,000 units, a phone's usual distance, is 1.2 units, and a banner hangs 1 unit before its
 * wall. */
static bool
init_gl(
    struct RendererES3* self,
    int depth_bits)
{
    es3_zbuffer_destroy(self->es3);
    if( !es3_zbuffer_create(self->es3) )
        return false;
    es3_set_world_shaders(self->es3, &es3_world_shaders_os1);
    return es3_init_gl(
        self->es3,
        PlatformWindow_GLWindow(self->window),
        self->empty,
        depth_bits,
        "depth-buffered");
}

static void
make_upload_target(struct RendererES3* self)
{
    glGenRenderbuffers(1, &self->upload_pixel);
    glBindRenderbuffer(GL_RENDERBUFFER, self->upload_pixel);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glGenFramebuffers(1, &self->upload_target);
    glBindFramebuffer(GL_FRAMEBUFFER, self->upload_target);
    glFramebufferRenderbuffer(
        GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, self->upload_pixel);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void*
renderer_es3_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    struct RendererES3* const self = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*self));

    assert(self);
    self->window = window;
    self->empty = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->es3 = TRSPK_Renderer_ES3_New(width, height, RENDERER_ES3_NAME);
    self->gpu.driver = self->es3;
    self->gpu.execute = renderer_es3_execute;
    self->gpu.forget_instance = renderer_es3_forget_instance;
    self->gpu.scale_interface = renderer_es3_scale_interface;
    if( !init_gl(self, 24) && !init_gl(self, 16) )
    {
        renderer_es3_stop(self);
        return NULL;
    }
    g_running = self;
    make_upload_target(self);
    RendererGpu_StartVertexCheck(&self->gpu);
    es3_zone_set_bake(self->es3, write_zone_record, es3_zbuffer_zone_dropped);
    /* v3 makes the buffers for what is drawn in a frame when it draws the first one. But sprites
     * are uploaded by a draw, and after a lost GPU they come before that. */
    es3_stream_sets_begin_frame(self->es3);
    RendererGpu_LoadLoadingFont(&self->gpu);
    /* The zones are this one's. */
    TRSPK_Renderer_ES3_Ready(self->es3);
    self->context = Es3Context_New(self->es3);
    return self;
}

static void
renderer_es3_handle_command(
    void* user,
    struct SceneCommand const* command)
{
    struct RendererES3* const self = user;

    if( command->kind == SCENE_RESET )
        self->es3->scene = command->u.reset.toridraw_scene;
    RendererGpu_HandleCommand(&self->gpu, command);
}

/* RendererGpu uploads a sprite by drawing it, between two pictures, and that must not reach the
 * window: a browser empties the canvas once it has shown it, and shows it again after any draw.
 * With the next picture late, that was a black one. */
static bool
renderer_es3_upload(
    void* user,
    struct SceneUploadRequest const* part)
{
    struct RendererES3* const self = user;
    bool sent;

    glBindFramebuffer(GL_FRAMEBUFFER, self->upload_target);
    sent = RendererGpu_UploadData(&self->gpu, part);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return sent;
}

static void
draw_picture(
    struct RendererES3* self,
    struct Picture const* picture)
{
    struct ToriRS_Frame frame = picture->v3_frame; /* a walk moves its cursors */
    uint64_t const began_us = PlatformWindow_TicksUs();

    ToriRS_FrameSetScene(&frame, self->es3->scene);
    if( !es3z_render_frame_begin(self->es3) )
        return;
    ToriRS_FrameBegin(&frame);
    RendererGpu_DrawPicture(&self->gpu, picture, &frame);
    ToriRS_FrameEnd(&frame);
    es3z_render_frame_end(self->es3);
    trspk_bake_drawn(&self->es3->bake, began_us);
}

static void
renderer_es3_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererES3* const self = user;

    if( self->lost )
        return; /* the next frame begins with another */
    if( !Es3Context_CheckNewBuffers(self->context) )
        return;
    RendererGpu_FreeUnusedZones();
    TRSPK_Renderer_ES3_SetViewport(self->es3, picture->width, picture->height);
    TRSPK_Renderer_ES3_SetClientScaling(self->es3, &picture->scaling); /* a phone's has none */
    if( picture->loading_percent >= 0 || picture->loading_text )
        TRSPK_Renderer_ES3_ZBufferDrawBootBar(
            self->es3, picture->loading_percent, RENDERER_BAR_FONT, picture->loading_text);
    else
    {
        if( picture->world_order )
            RendererGpu_SetVisibleZones(&self->gpu, picture);
        draw_picture(self, picture);
    }
    PlatformWindow_PresentGL(self->window);
    self->lost |= Es3Context_IsLost(self->context);
}

static void
renderer_es3_skip_frame(void* user)
{
    struct RendererES3 const* const self = user;

    if( !self->lost && !self->gpu.has_no_window )
        RendererGpu_FreeUnusedZones();
}

static bool
renderer_es3_is_lost(void* user)
{
    return ((struct RendererES3*)user)->lost;
}

static bool
renderer_es3_set_window_available(
    void* user,
    bool can)
{
    struct RendererES3* const self = user;
    bool const missed = self->gpu.has_no_window;

    self->gpu.has_no_window = !can && !Es3Context_DetachWindow(self->context);
    if( !can )
        return true;
    /* It is told of things before it draws. */
    Es3Context_AttachWindow(self->context);
    self->lost |= Es3Context_IsLost(self->context);
    return !missed;
}

static bool
renderer_es3_read_pixels(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return TRSPK_Renderer_ES3_ReadPixels(((struct RendererES3*)user)->es3, pixels, width, height);
}

/* v3 has it only in a build that measures. */
#if TORIRS_CLIENT_MONITOR
static void
renderer_es3_describe_gpu(
    void* user,
    struct GpuDescription* out)
{
    char const* name;
    char const* driver;

    TRSPK_Renderer_ES3_MonitorInfo(((struct RendererES3*)user)->es3, &name, &driver, &out->bytes);
    if( !out->name[0] ) /* before OpenGL's: a browser's says less */
        (void)Es3Context_ReadGpuName(out->name, sizeof(out->name));
    RendererGpu_CopyDescription(out, name, driver);
}
#define DESCRIBE_GPU renderer_es3_describe_gpu
#else
#define DESCRIBE_GPU NULL
#endif

struct Renderer const Renderer_ES3 = {
    .name = RENDERER_ES3_NAME,
    .kind = RENDERER_ES3_KIND,
    .present = PLATFORM_PRESENT_GL,
    .features = { .has_depth_test = true,
                 .keeps_static_vertices = true,
                 .scrolls_textures = true,
                 .needs_uploads = true,
                 .vertex_maker = VERTICES_ES3 },
    .start = renderer_es3_start,
    .stop = renderer_es3_stop,
    .handle_command = renderer_es3_handle_command,
    .upload = renderer_es3_upload,
    .draw = renderer_es3_draw,
    .set_window_available = renderer_es3_set_window_available,
    .is_lost = renderer_es3_is_lost,
    .read_pixels = renderer_es3_read_pixels,
    .describe_gpu = DESCRIBE_GPU,
    .skip_frame = renderer_es3_skip_frame,
};
