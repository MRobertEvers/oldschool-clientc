/*
 * v3's Direct3D 9 renderer with a depth buffer, as renderer_gl3.c is its OpenGL 3 one: the frame is
 * made of v3's own calls, for its own walk finds the world in v3's scene. Core Direct3D 9 with
 * fixed functions, so it is the same on Windows XP and on Windows 11 (WINDOWS-D3D9-CORE-001).
 *
 * What differs from OpenGL (V4-WINDOWS-002):
 *   - A window that was resized, and a GPU that another program had for itself, end in a Reset, and
 *     that takes the zones' buffers away. v3 makes their vertices again from the models. Here they
 *     are made once, and so Scene sends everything again (take_needs_resend).
 *   - Between two pictures nothing can be drawn, and v3 uploads a sprite by drawing it.
 *   - What was shown cannot be read any more: a picture that will be read is copied before.
 */
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "perf/client_monitor.h"
#include "platform/platform_win32_renderer_d3d9_core.h"
#include "platform/renderer_gpu.h"
#include "platform/vertex_makers.h"
#include "render/torirs_renderer_kind.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <string.h>

typedef void (*BakeZoneRecord)(
    void* driver,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vertices,
    struct TRSPK_Triangles* triangles,
    uint32_t base);

struct RendererD3D9
{
    struct RendererGpu gpu;
    struct ToriPlatformWin32_Renderer_D3D9* d3d9;
    /* It does not start without one. Empty; Scene's takes its place. */
    struct ToriDraw_Scene* empty;
    BakeZoneRecord bake_v3_record; /* v3's own: for the check of ours */

    bool has_zone_buffers;  /* when it was last looked at */
    bool lost_zones;        /* a Reset has taken them: no picture until SCENE_RESET */
    bool asked_for_resend;  /* and that was said */
    bool is_sending_sprite; /* between two pictures: the Direct3D scene is this file's */

    bool keeps_next;
    int* kept_pixels; /* the last picture that was to be read. NULL: none */
    int kept_width;
    int kept_height;
};

/* v3 hands its own renderer alone to who makes a zone's vertices. */
static struct RendererD3D9* g_running;

/* ---- vertices that came with a zone ---- */

static void
make_v3_vertices(
    void* driver,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vertices,
    struct TRSPK_Triangles* triangles)
{
    g_running->bake_v3_record(driver, part, record, vertices, triangles, 0);
}

static float
clamp_into_texture(float at)
{
    return at < 0.008f ? 0.008f : at > 0.992f ? 0.992f : at;
}

/* As v3's d3d9_ensure_static_texture and d3d9_ensure_animated_texture: a texture that has arrived
 * in the scene and not yet here. */
static void
load_missing_texture(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int name)
{
    struct ToriRS_RenderCommand load = { .kind = TORIRSRC_TEX_LOAD };

    load.u.tex_load.texture_id = name;
    load.u.tex_load.texture =
        ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(d3d9->scene)->texture_map, name);
    if( load.u.tex_load.texture )
        ToriPlatformWin32_Renderer_D3D9_Execute(d3d9, &load);
}

/* A texture that moves is one of its own: it wraps, which a tile of the atlas cannot. */
static bool
is_separate_texture(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int name)
{
    struct ToriDraw_Texture const* const texture =
        ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(d3d9->scene)->texture_map, name);

    if( !texture || texture->animation_direction == TORIDRAW_TEXANIM_DIRECTION_NONE )
        return false;
    if( !d3d9->animated_textures[name] )
        load_missing_texture(d3d9, name);
    return d3d9->animated_textures[name] != NULL;
}

/* Its place on the atlas, which is kept for it if it has not come yet. -1: the atlas is full. */
static int
reserve_atlas_slot(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int name)
{
    int* const slot = &d3d9->tex_slot_of_id[name];

    if( *slot < 0 && d3d9->tex_slot_next < D3D9_ATLAS_SLOTS )
        *slot = (int)d3d9->tex_slot_next++;
    if( *slot >= 0 && !d3d9->tex_resident[*slot] )
        load_missing_texture(d3d9, name);
    return *slot;
}

/* From a place in the texture to one on the atlas, as v3's d3d9_atlas_tile_uv_map. */
static void
move_onto_atlas(
    D3d9Vertex* vertex,
    int slot)
{
    float const cell = (float)TRSPK_ATLAS_TILE / (float)D3D9_ATLAS_DIM;

    vertex->texcoord[0] = (float)(slot % (int)D3D9_ATLAS_COLS) * cell +
                          clamp_into_texture(vertex->texcoord[0]) * cell;
    vertex->texcoord[1] = (float)(slot / (int)D3D9_ATLAS_COLS) * cell +
                          clamp_into_texture(vertex->texcoord[1]) * cell;
}

/* What the face is drawn with: a texture of its own, by its number, or the atlas. */
static int
place_face_texture(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    D3d9Vertex face[3])
{
    int const name = (int)face[0].texdata[0];
    bool const textured = face[0].texdata[0] >= 0.0f;
    bool const own = textured && is_separate_texture(d3d9, name);
    int const slot = textured && !own ? reserve_atlas_slot(d3d9, name) : 0;

    assert(name < TORIDRAW_TEXTURE_ID_CAPACITY);
    for( int i = 0; i < 3; i++ )
    {
        if( own )
        {
            face[i].texcoord[0] = clamp_into_texture(face[i].texcoord[0]);
            face[i].texcoord[1] = clamp_into_texture(face[i].texcoord[1]);
            continue;
        }
        /* The first tile is white: a face without a texture has its own colour. */
        if( !textured )
            face[i].texcoord[0] = face[i].texcoord[1] = 0.5f;
        move_onto_atlas(&face[i], slot < 0 ? 0 : slot);
        if( slot < 0 )
            face[i].color &= 0x00ffffffu; /* and nobody is to see white in its place */
    }
    return own ? name : TRSPK_TRIANGLES_ATLAS;
}

/* TRSPK_BakeBackend::zone_bake. */
static void
write_zone_record(
    void* driver,
    uint32_t part,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base)
{
    struct ToriPlatformWin32_Renderer_D3D9* const d3d9 = driver;
    struct RendererGpu* const gpu = &g_running->gpu;
    struct TRSPK_ZoneRecord const* const at = trspk_zone_record(d3d9->bake.zones, record);
    uint32_t const count = at->vertex_count;
    D3d9Vertex* const to = trspk_vbo_span(vbo, base, count);

    memcpy(to, RendererGpu_FindVertices(gpu, at->element_id), (size_t)count * sizeof(*to));
    for( uint32_t v = 0; v < count; v += 3 )
        trspk_triangles_set(
            triangles,
            trspk_triangles_index_from_vertex(base + v),
            place_face_texture(d3d9, &to[v]));
    d3d9_brighten_vertices(to, count);
    trspk_vbo_mark_dirty_range(vbo, base, count);
    d3d9_zbuffer_zone_pose_baked(d3d9, record, at->model);
    if( gpu->vertex_check )
        RendererGpu_CheckVertices(
            gpu, TRSPK_VERTEX_FORMAT_D3D9, make_v3_vertices, part, record, to, count);
}

/* ---- the device, which may lose what it has ---- */

/* v3 forgets the buffers of all zones at once after a Reset, and at no other time. */
static void
update_lost_zones(struct RendererD3D9* self)
{
    bool const has = self->d3d9->zone_buffers.count > 0;

    self->lost_zones |= self->has_zone_buffers && !has;
    self->has_zone_buffers = has;
}

/* False: another program has the GPU, or the window has no size. It is asked again. */
static bool
is_device_ready(struct RendererD3D9* self)
{
    bool const ready = ToriPlatformWin32_Renderer_D3D9_Ready(self->d3d9);

    update_lost_zones(self);
    return ready && !self->lost_zones;
}

static bool
d3d9_take_needs_resend(void* user)
{
    struct RendererD3D9* const self = user;
    bool const asks = self->lost_zones && !self->asked_for_resend;

    self->asked_for_resend = self->lost_zones;
    return asks;
}

/* ---- */

static void
d3d9_stop(void* user)
{
    struct RendererD3D9* const self = user;

    ToriPlatformWin32_Renderer_D3D9_Free(self->d3d9);
    ToriDraw_SceneFree(self->empty);
    RendererGpu_Free(&self->gpu);
    ToriMem_Free(ToriMem_Renderer(), self->kept_pixels);
    ToriMem_Free(ToriMem_Renderer(), self);
}

/* RendererGpu draws one pixel of each new sprite between two pictures, and Direct3D draws only
 * inside a scene. */
static void
d3d9_execute(
    void* driver,
    struct ToriRS_RenderCommand const* command)
{
    struct ToriPlatformWin32_Renderer_D3D9* const d3d9 = driver;

    if( command->kind == TORIRSRC_BEGIN_2D && !d3d9->scene_active )
        g_running->is_sending_sprite = d3d9->scene_active =
            SUCCEEDED(IDirect3DDevice9_BeginScene(d3d9->device));
    ToriPlatformWin32_Renderer_D3D9_Execute(d3d9, command);
    if( command->kind == TORIRSRC_END_2D && g_running->is_sending_sprite )
    {
        (void)IDirect3DDevice9_EndScene(d3d9->device);
        g_running->is_sending_sprite = d3d9->scene_active = false;
    }
}

static void
d3d9_forget_instance(
    void* driver,
    SceneId thing)
{
    d3d9_zbuffer_element_dropped(driver, thing);
}

static void
d3d9_scale_interface(
    void* driver,
    bool scale)
{
    ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(
        driver, scale ? 2 : 0); /* 2: v3's default */
}

/* v3 takes 16 bits for the depth. At 2,000 units their smallest step is 1.2 units, and a banner
 * hangs 1 before its wall (ANDROID-GPU-005). */
static bool
init_device(
    struct RendererD3D9* self,
    void* native_window)
{
    static D3DFORMAT const k_wanted[] = { D3DFMT_D24X8, D3DFMT_D24S8, D3DFMT_D16 };
    struct ToriPlatformWin32_Renderer_D3D9* const d3d9 = self->d3d9;

    return d3d9_zbuffer_create(d3d9) &&
           d3d9_init_device(
               d3d9,
               native_window,
               self->empty,
               d3d9_pick_depth_format(
                   d3d9, k_wanted, (uint32_t)(sizeof(k_wanted) / sizeof(k_wanted[0]))));
}

static void*
d3d9_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    struct RendererD3D9* const self = ToriMem_Calloc(ToriMem_Renderer(), 1, sizeof(*self));

    assert(self);
    self->empty = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->d3d9 = ToriPlatformWin32_Renderer_D3D9_New(width, height);
    self->gpu.driver = self->d3d9;
    self->gpu.execute = d3d9_execute;
    self->gpu.forget_instance = d3d9_forget_instance;
    self->gpu.scale_interface = d3d9_scale_interface;
    g_running = self;
    if( !init_device(self, PlatformWindow_NativeWindowHandle(window)) )
    {
        d3d9_stop(self);
        return NULL;
    }
    self->bake_v3_record = self->d3d9->bake.backend.zone_bake;
    self->d3d9->bake.backend.zone_bake = write_zone_record;
    RendererGpu_StartVertexCheck(&self->gpu);
    RendererGpu_LoadLoadingFont(&self->gpu);
    /* The zones are this one's. */
    (void)is_device_ready(self);
    return self;
}

static void
d3d9_handle_command(
    void* user,
    struct SceneCommand const* command)
{
    struct RendererD3D9* const self = user;

    if( command->kind == SCENE_RESET )
        self->d3d9->scene = command->u.reset.toridraw_scene;
    RendererGpu_HandleCommand(&self->gpu, command);
    if( command->kind == SCENE_RESET )
        self->lost_zones = self->asked_for_resend = false;
    self->has_zone_buffers = self->d3d9->zone_buffers.count > 0;
}

static bool
d3d9_upload(
    void* user,
    struct SceneUploadRequest const* part)
{
    struct RendererD3D9* const self = user;
    bool sent;

    if( !is_device_ready(self) )
        return false;
    sent = RendererGpu_UploadData(user, part);
    self->has_zone_buffers = self->d3d9->zone_buffers.count > 0;
    return sent;
}

/* ---- draws ---- */

static void
draw_picture(
    struct RendererD3D9* self,
    struct Picture const* picture)
{
    struct ToriRS_Frame frame = picture->v3_frame; /* a walk moves its cursors */
    uint64_t began_us;

    ToriRS_FrameSetScene(&frame, self->d3d9->scene);
    if( !d3d9_frame_begin(self->d3d9, &frame, &began_us) )
        return;
    RendererGpu_DrawPicture(&self->gpu, picture, &frame);
    ToriRS_FrameEnd(&frame);
    d3d9_frame_finish(self->d3d9, began_us);
}

/* Before it is shown: afterwards the back buffer has anything in it. */
static void
keep_picture(struct RendererD3D9* self)
{
    int const width = self->d3d9->lb_w;
    int const height = self->d3d9->lb_h;
    size_t const count = (size_t)width * (size_t)height;

    self->keeps_next = false;
    ToriMem_Free(ToriMem_Renderer(), self->kept_pixels);
    self->kept_pixels = NULL;
    if( width <= 0 || height <= 0 )
        return;
    self->kept_pixels = ToriMem_Alloc(ToriMem_Renderer(), count * sizeof(*self->kept_pixels));
    assert(self->kept_pixels);
    self->kept_width = width;
    self->kept_height = height;
    if( ToriPlatformWin32_Renderer_D3D9_ReadPixels(self->d3d9, self->kept_pixels, width, height) )
        return;
    ToriMem_Free(ToriMem_Renderer(), self->kept_pixels);
    self->kept_pixels = NULL;
}

static void
d3d9_draw(
    void* user,
    struct Picture const* picture)
{
    struct RendererD3D9* const self = user;
    struct ToriPlatformWin32_Renderer_D3D9* const d3d9 = self->d3d9;

    RendererGpu_FreeUnusedZones();
    ToriPlatformWin32_Renderer_D3D9_SetViewport(d3d9, picture->width, picture->height);
    ToriPlatformWin32_Renderer_D3D9_SetClientScaling(d3d9, &picture->scaling);
    ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(d3d9, picture->interface_filter);
    if( !is_device_ready(self) )
        return;
    if( picture->loading_percent >= 0 || picture->loading_text )
    {
        /* v3 draws the bar with what the last pass has left, and the world's culls it away. */
        (void)IDirect3DDevice9_SetRenderState(d3d9->device, D3DRS_CULLMODE, D3DCULL_NONE);
        ToriPlatformWin32_Renderer_D3D9_DrawBootBar(
            d3d9, picture->loading_percent, RENDERER_BAR_FONT, picture->loading_text);
    }
    else
    {
        if( picture->world_order )
            RendererGpu_SetVisibleZones(&self->gpu, picture);
        draw_picture(self, picture);
    }
    if( self->keeps_next )
        keep_picture(self);
    ToriPlatformWin32_Renderer_D3D9_Present(d3d9);
    update_lost_zones(self);
}

static void
d3d9_skip_frame(void* user)
{
    (void)user;
    RendererGpu_FreeUnusedZones();
}

static void
d3d9_keep_next_picture(void* user)
{
    ((struct RendererD3D9*)user)->keeps_next = true;
}

static bool
d3d9_read_pixels(
    void* user,
    int* pixels,
    int width,
    int height)
{
    struct RendererD3D9 const* const self = user;

    if( !self->kept_pixels )
        return false;
    for( int y = 0; y < height; y++ )
        for( int x = 0; x < width; x++ )
            pixels[y * width + x] = self->kept_pixels
                                        [y * self->kept_height / height * self->kept_width +
                                         x * self->kept_width / width];
    return true;
}

/* v3 has it only in a build that measures. */
#if TORIRS_CLIENT_MONITOR
static void
d3d9_describe_gpu(
    void* user,
    struct GpuDescription* out)
{
    char const* name;
    char const* driver;
    bool is_lost; /* it comes back by itself (d3d9_take_needs_resend) */

    ToriPlatformWin32_Renderer_D3D9_MonitorInfo(
        ((struct RendererD3D9*)user)->d3d9, &name, &driver, &out->bytes, &is_lost);
    RendererGpu_CopyDescription(out, name, driver);
}
#define DESCRIBE_GPU d3d9_describe_gpu
#else
#define DESCRIBE_GPU NULL
#endif

struct Renderer const Renderer_D3D9 = {
    .name = "d3d9",
    .kind = TORIRS_RENDERER_KIND_D3D9_DEPTH,
    .present = PLATFORM_PRESENT_NATIVE,
    .features = { .has_depth_test = true,
                 .keeps_static_vertices = true,
                 .scrolls_textures = true,
                 .needs_uploads = true,
                 .vertex_maker = VERTICES_D3D9 },
    .start = d3d9_start,
    .stop = d3d9_stop,
    .handle_command = d3d9_handle_command,
    .upload = d3d9_upload,
    .draw = d3d9_draw,
    .skip_frame = d3d9_skip_frame,
    .take_needs_resend = d3d9_take_needs_resend,
    .keep_next_picture = d3d9_keep_next_picture,
    .read_pixels = d3d9_read_pixels,
    .describe_gpu = DESCRIBE_GPU,
};
