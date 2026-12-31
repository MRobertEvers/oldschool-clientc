/*
 * v3's OpenGL ES 3 renderer with a depth buffer, as renderer_gl3.c is its OpenGL 3 one: its frame
 * is made of its own calls, for its own walk finds the world in v3's scene.
 */
#include "es3/es3_core.h"
#include "es3/trspk_es3.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "platform/renderer_gpu.h"
#include "platform/vertices.h"
#include "render/torirs_renderer_kind.h"
#include "render/trspk_toridraw.h"
#include "telemetry/telemetry.h"
#include "toridraw_scene.h"
#include <EGL/egl.h>

#include <assert.h>
#include <string.h>

struct RendererGLES3
{
    struct RendererGpu gpu;
    struct PlatformWindow* window;
    struct TRSPK_Renderer_ES3* es3;
    EGLDisplay display;
    EGLContext context;
    EGLSurface pixel; /* of no window; EGL_NO_SURFACE: the driver has none */
    /* It does not start without one. Empty; Scene's takes its place. */
    struct ToriDraw_Scene* empty;
    bool lost;
};

/* ---- vertices that came with a zone ---- */

/* v3's bake of a record is told v3's renderer alone. */
static struct RendererGLES3* g_running;
/* TORIRS_BAKE_CHECK=1: each is baked here too, and compared. */
static struct
{
    bool on;
    struct TRSPK_VBO* vertices;
    struct TRSPK_Triangles triangles;
    uint32_t records;
    uint32_t different;
} g_check;

/* But for where its texture is on the atlas, which only this renderer knows: v3's
 * es3_bake_face_atlas keeps a place for one that is still on its way. */
static void
put_baked(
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
check_baked(
    struct TRSPK_Renderer_ES3* es3,
    uint32_t part,
    int record,
    Es3Vertex const* baked,
    uint32_t count)
{
    if( !g_check.vertices )
        g_check.vertices = trspk_vbo_create(0, TRSPK_VERTEX_FORMAT_GLES2_V16);
    trspk_vbo_reset(g_check.vertices);
    (void)trspk_vbo_place(g_check.vertices, 0, count);
    trspk_triangles_ensure(&g_check.triangles, count / 3u + 1u);
    es3_zone_record_bake_os1(es3, part, record, g_check.vertices, &g_check.triangles, 0);
    g_check.records++;
    g_check.different +=
        memcmp(trspk_vbo_span(g_check.vertices, 0, count), baked, count * sizeof(*baked)) != 0;
    if( g_check.records % 5000 == 0 )
        TORI_TELEM_LINE(
            PACER,
            "bake check: %u records, %u of them different\n",
            g_check.records,
            g_check.different);
}

static void
bake_record(
    struct TRSPK_Renderer_ES3* es3,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base)
{
    struct TRSPK_ZoneRecord const* const at = trspk_zone_record(es3->bake.zones, record);
    Es3Vertex const* const baked = RendererGpu_FindVertices(&g_running->gpu, at->element_id);

    if( !baked )
    {
        es3_zbuffer_zone_record_bake(es3, part, record, vbo, triangles, base);
        return;
    }
    put_baked(es3, vbo, triangles, base, baked, at->vertex_count);
    es3_zbuffer_zone_pose_baked(es3, record, at->model);
    if( g_check.on )
        check_baked(
            es3, part, record, trspk_vbo_span(vbo, base, at->vertex_count), at->vertex_count);
}

static void
gles3_stop(void* user)
{
    struct RendererGLES3* const self = user;

    trspk_vbo_free(g_check.vertices);
    trspk_triangles_free(&g_check.triangles);
    memset(&g_check, 0, sizeof(g_check));
    if( self->pixel != EGL_NO_SURFACE )
        eglDestroySurface(self->display, self->pixel);
    TRSPK_Renderer_ES3_Free(self->es3);
    ToriDraw_SceneFree(self->empty);
    RendererGpu_Free(&self->gpu);
    ToriMem_Free(ToriMem_Renderer(), self);
}

static void
gles3_execute(
    void* driver,
    struct ToriRS_RenderCommand const* command)
{
    TRSPK_Renderer_ES3_ZBufferExecute(driver, command);
}

static void
gles3_forget(
    void* driver,
    SceneId thing)
{
    es3_zbuffer_element_dropped(driver, thing);
}

static void
gles3_scale_interface(
    void* driver,
    bool scale)
{
    TRSPK_Renderer_ES3_SetInterfaceScaleMode(driver, scale ? 2 : 0); /* 2: v3's default */
}

/* As v3's TRSPK_Renderer_ES3_ZBufferInit, but for the depth's bits: with v3's 16 the smallest step
 * at 2,000 units, a phone's usual distance, is 1.2 units, and a banner hangs 1 unit before its
 * wall. */
static bool
init(
    struct RendererGLES3* self,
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

/* What the context is bound to while there is no window. */
static EGLSurface
one_pixel(
    EGLDisplay display,
    EGLContext context)
{
    EGLint const size[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLint wanted[] = { EGL_CONFIG_ID, 0, EGL_NONE };
    EGLConfig config;
    EGLint count = 0;

    eglQueryContext(display, context, EGL_CONFIG_ID, &wanted[1]);
    if( !eglChooseConfig(display, wanted, &config, 1, &count) || count == 0 )
        return EGL_NO_SURFACE;
    return eglCreatePbufferSurface(display, config, size);
}

static void*
gles3_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    struct RendererGLES3* const self = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*self));

    assert(self);
    self->window = window;
    self->empty = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->es3 = TRSPK_Renderer_ES3_New(width, height, "GLES3");
    self->gpu.driver = self->es3;
    self->gpu.execute = gles3_execute;
    self->gpu.forget = gles3_forget;
    self->gpu.scale_interface = gles3_scale_interface;
    if( !init(self, 24) && !init(self, 16) )
    {
        gles3_stop(self);
        return NULL;
    }
    g_running = self;
    g_check.on = ToriTelemetry_DebugEnv("TORIRS_BAKE_CHECK") != NULL;
    es3_zone_set_bake(self->es3, bake_record, es3_zbuffer_zone_dropped);
    RendererGpu_LoadBarFont(&self->gpu);
    /* The zones are this one's. */
    TRSPK_Renderer_ES3_Ready(self->es3);
    self->display = eglGetCurrentDisplay();
    self->context = eglGetCurrentContext();
    self->pixel = one_pixel(self->display, self->context);
    return self;
}

static void
gles3_use(
    void* user,
    struct ToriDraw_Scene* scene)
{
    struct RendererGLES3* const self = user;

    assert(scene);
    self->es3->scene = scene;
    RendererGpu_UseScene(&self->gpu, scene);
}

static void
draw_list(
    struct RendererGLES3* self,
    struct Picture const* picture)
{
    struct ToriRS_Frame frame = picture->frame; /* a walk moves its cursors */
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
gles3_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererGLES3* const self = user;

    RendererGpu_FreeUnusedZones();
    TRSPK_Renderer_ES3_SetViewport(self->es3, picture->width, picture->height);
    if( picture->loading_percent >= 0 || picture->loading_words )
        TRSPK_Renderer_ES3_ZBufferDrawBootBar(
            self->es3, picture->loading_percent, RENDERER_BAR_FONT, picture->loading_words);
    else
    {
        if( picture->world )
            RendererGpu_SetMap(&self->gpu, picture);
        draw_list(self, picture);
    }
    PlatformWindow_PresentGL(self->window);
    self->lost |= eglGetError() == EGL_CONTEXT_LOST;
}

static bool
gles3_lost(void* user)
{
    return ((struct RendererGLES3*)user)->lost;
}

static bool
gles3_show(
    void* user,
    bool can)
{
    struct RendererGLES3* const self = user;

    bool const missed = self->gpu.away;

    /* v3 keeps the context when the window goes, and its buffers and textures with it. But then it
     * is bound to nothing, and what the renderer is told of meanwhile would be lost. So it is bound
     * to one pixel of its own. */
    self->gpu.away =
        !can && !eglMakeCurrent(self->display, self->pixel, self->pixel, self->context);
    if( !can )
        return true;
    /* v3 binds it to the new window only when it draws; it is told of things before that. */
    self->lost |=
        ToriPlatform_GLContext_MakeCurrent(self->es3->window, self->es3->gl_context) != 0 &&
        eglGetError() == EGL_CONTEXT_LOST;
    return !missed;
}

static bool
gles3_read(
    void* user,
    int* pixels,
    int width,
    int height)
{
    return TRSPK_Renderer_ES3_ReadPixels(((struct RendererGLES3*)user)->es3, pixels, width, height);
}

struct Renderer const Renderer_GLES3 = {
    .name = "gles3",
    .kind = TORIRS_RENDERER_KIND_GLES3_DEPTH,
    .gl = true,
    .features = { .tests_depth = true,
                 .keeps_zones = true,
                 .scrolls_textures = true,
                 .vertex_maker = VERTICES_ES3 },
    .start = gles3_start,
    .stop = gles3_stop,
    .use = gles3_use,
    .draw = gles3_draw,
    .show = gles3_show,
    .lost = gles3_lost,
    .read = gles3_read,
    .told = RENDERER_GPU_TOLD,
};
