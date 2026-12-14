#ifndef SRC_PLATFORM_PLATFORM_WIN32_RENDERER_D3D9_CORE_H
#define SRC_PLATFORM_PLATFORM_WIN32_RENDERER_D3D9_CORE_H

/**
 * Shared surface between the D3D9 renderer core and its two world
 * implementations.
 *
 * platform_win32_renderer_d3d9_core.c owns the device, the 2D/UI stack,
 * textures and every retained CPU/GPU buffer.  None of that depends on how the
 * world's triangles get ordered, so none of it is duplicated.  The ordering
 * itself is not shared at all -- there are two implementations, and they are
 * peers:
 *
 *   platform_win32_renderer_d3d9_painter.c   painter's algorithm; the legacy RS
 *                                            ordering, no depth buffer
 *   platform_win32_renderer_d3d9_zbuffer.c   hardware depth test, with a
 *                                            material pre-pass and a sorted
 *                                            blended pass
 *
 * ToriPlatformWin32_Renderer_D3D9_Init picks one from its z_buffer_enabled argument by creating (or
 * not creating) the depth implementation's state; ::zbuffer is that state and
 * doubles as the selector.  The core calls d3d9_painter_* or d3d9_zbuffer_*
 * directly.
 */

#include "platform/platform_win32_renderer_d3d9.h"
#include "platform/client_scale.h"

#include "core/trspk_atlas.h"
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"
#include "core/trspk_batch16.h"
#include "core/trspk_drawrangelist.h"
#include "core/trspk_ibo.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_element_mask.h"
#include "core/trspk_pose.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "core/trspk_world_build.h"
#include "render/torirs_frame.h"
#include "render/torirs_polygon.h"
#include "render/trspk_pose_pool.h"
#include "render/trspk_toridraw.h"

#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/* D3D9Ex is a Vista API.  Defining this before d3d9.h keeps even its types out
 * of every translation unit that includes this header and makes accidental use
 * a compile-time error. */
#ifndef D3D_DISABLE_9EX
#define D3D_DISABLE_9EX 1
#endif
#ifndef COBJMACROS
#define COBJMACROS 1
#endif
#include <windows.h>
#include <d3d9.h>

#define D3D9_ATLAS_DIM 2048u
#define D3D9_ATLAS_COLS 16u
#define D3D9_ATLAS_SLOTS 256u
#define D3D9_VBO_PAGE 65536u
#define D3D9_DRAWRANGE_CAP 4096u
#define D3D9_GPU_BUFFER_INIT 4096u
#define D3D9_UI_ATLAS_DIM 2048u
#define D3D9_UI_SPRITE_CAP 2048
#define D3D9_UI_VARIANT_CAP 2048u
#define D3D9_UI_FONT_CAP 32
#define D3D9_UI_BATCH_MAX_VERTS 32768u
#define D3D9_UI_ROTMASK_INIT_CAP 8u
#define D3D9_WIDGET_MODEL_NEAR 50.0f
#define D3D9_WORLD_FAR 65536.0f

#define D3D9_WIDGET_CONFIG_ATLAS (-1)
#define D3D9_WIDGET_CONFIG_NONE (-2)
#define D3D9_WIDGET_CONFIG_SKIP (-3)

#define D3D9_STATIC_PAGE_BINDING_BASE TRSPK_VBO_GROUP_COUNT
/*
 * THE ZONED WORLD (core/trspk_zone.h): zone slot z's buffer is binding
 * D3D9_ZONE_BINDING_BASE + z. A placement in it names the 64K page of the
 * zone's buffer its record sits in (page_base, the DrawIndexedPrimitive base
 * vertex) and its record's base in that page (a record never crosses a page
 * of the zone's scratch), and the draw adds the zone's origin to every vertex
 * (d3d9_draw_range: the world transform, and on a vertex-shader lane its
 * view-projection constant). A binding is a full uint32_t everywhere on this
 * lane: nothing packs it into fewer bits.
 */
#define D3D9_ZONE_BINDING_BASE (D3D9_STATIC_PAGE_BINDING_BASE + 1u)
#define D3D9_BINDING_COUNT (D3D9_ZONE_BINDING_BASE + TRSPK_ZONE_CAP)

static inline bool
d3d9_binding_is_zone(uint32_t binding)
{
    return binding >= D3D9_ZONE_BINDING_BASE && binding < D3D9_BINDING_COUNT;
}

#define D3D9_BATCH_POSE_FLAG 0x80000000u
#define D3D9_BATCH_POSE_PAGE_MASK 0x7fffu
#define D3D9_BATCH_POSE_BASE_MASK 0xffffu
#define D3D9_BATCH_PAGE_LIMIT 32768u

#define D3D9_WORLD_FVF (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define D3D9_OVERLAY_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define D3D9_ROTMASK_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX2)

struct D3D9OverlayVertex
{
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
    float u;
    float v;
};

struct D3D9RotmaskVertex
{
    float x;
    float y;
    float z;
    float rhw;
    D3DCOLOR color;
    float source_u;
    float source_v;
    float mask_u;
    float mask_v;
};

/*
 * One scene sprite id's place in the UI atlas.
 *
 * `tiles` is kept across an invalidate, and that is the point of it. The
 * atlas is an append-only bin-packer with no reclamation, so a sprite that
 * is REPLACED over a live id -- the title screen's fire redraws its column
 * every 35 ms -- would consume a fresh tile on every upload and exhaust the
 * sheet within seconds, after which inserts fail and the sprite stops
 * drawing altogether. Holding the tile lets a replacement of the same size
 * overwrite the pixels where they already are.
 */
struct D3D9UISpriteTile
{
    uint32_t x;
    uint32_t y;
    uint32_t w; /* padded, as inserted */
    uint32_t h;
    uint8_t valid;
};

struct D3D9UISpriteSlot
{
    int scene_id;
    int count;
    float* uvs;
    uint8_t* loaded;
    struct D3D9UISpriteTile* tiles;
};

struct D3D9UISpriteVariant
{
    int scene_id;
    int atlas_index;
    int outline;
    int graphic_shadow;
    int angle;
    uint8_t flip_h;
    uint8_t flip_v;
    uint8_t if3_transform;
    float u0;
    float v0;
    float u1;
    float v1;
    int ox;
    int oy;
    int width;
    int height;
    bool valid;
};

struct D3D9UIFontSlot
{
    int font_id;
    struct ToriDraw_Font* font;
    IDirect3DTexture9* texture;
    UINT texture_width;
    UINT texture_height;
    int atlas_width;
    int atlas_height;
    float glyph_uv[TORIDRAW_FONT_GLYPH_COUNT * 4];
    bool baked;
};

struct D3D9UIRotmaskSlot
{
    int scene_id;
    int atlas_index;
    int mask_scene_id;
    int mask_atlas_index;
    int width;
    int height;
    int source_width;
    int source_height;
    IDirect3DTexture9* source_texture;
    UINT source_texture_width;
    UINT source_texture_height;
    IDirect3DTexture9* mask_texture;
    UINT mask_texture_width;
    UINT mask_texture_height;
    /* Content hash of the sprite the texture was last uploaded from; lets a
     * frame whose sprite pixels are byte-identical skip the MANAGED
     * lock/convert/upload entirely. */
    uint32_t source_hash;
    uint32_t mask_hash;
    bool source_hash_valid;
    bool mask_hash_valid;
    bool used;
};

struct D3D9UIBatch
{
    struct D3D9OverlayVertex* vertices;
    uint32_t vertex_count;
    IDirect3DTexture9* texture;
    bool uses_sprite_atlas;
    bool scissor_enabled;
    RECT scissor;
};

struct D3D9WidgetVertex
{
    float cx;
    float cy;
    float cz;
    float color[4];
    float u;
    float v;
};

/*
 * One SIDE of the world build: the drawn build's or the stage's
 * (core/trspk_world_build.h). There are exactly two, and they change roles at
 * a swap (::world_side) rather than contents.
 *
 *   cpu        the side's Batch16 pages: the core slot's (TRSPK_WorldSlot::
 *              pages), re-pointed whenever the core makes or swaps one
 *              (d3d9_world_sides_sync)
 *   page_ids   by chunk: the side's page (struct D3D9StaticPageRef). A side
 *              keeps its pages across builds, so a build's GPU home is fixed
 *              before it bakes and a swap moves no bytes.
 *   gpu_vbo    the side's own page buffer (DEFAULT pool), chunk c at
 *              c * D3D9_VBO_PAGE. One per side, not one shared: a Lock of a
 *              buffer a draw in flight reads waits for the GPU, and the
 *              stage's buffer is never drawn from while it is the stage.
 *   pages_claimed  chunks with a page: what gpu_vbo has to hold
 *   active     the drawn side, while its build is drawable
 */
struct D3D9StaticBatch
{
    struct TRSPK_Batch16* cpu;
    uint32_t* page_ids;
    uint32_t page_id_capacity;
    uint32_t pages_claimed;
    IDirect3DVertexBuffer9* gpu_vbo;
    uint32_t gpu_page_capacity;
    bool active;
};

struct D3D9StaticPageRef
{
    uint32_t batch_slot;
    uint32_t chunk_index;
    bool valid;
};

struct D3D9ModelGroup
{
    struct TRSPK_VBO* vbo_cpu;
    IDirect3DVertexBuffer9* vbo_gpu;
    uint32_t gpu_capacity;
    struct TRSPK_ModelArena* arena;
    struct TRSPK_Triangles triangles;
    bool reset_each_frame;
};

struct D3D9ZBufferWorld;
struct D3D9Rev241World;

/* How the depth pass classifies a face (d3d9_zbuffer_face_passes). */
enum D3D9WorldFacePass
{
    D3D9_WORLD_FACE_SKIP = 0,
    D3D9_WORLD_FACE_OPAQUE = 1,
    D3D9_WORLD_FACE_CUTOUT = 2,
    D3D9_WORLD_FACE_BLENDED = 3,
};

/* The vertex shader register d3d9_bind_world_config writes the bound
 * texture's scroll to (xy), for the win64 OSRS renderers' vertex shader. */
#define D3D9_VS_TEXTURE_SCROLL_REGISTER 5u
/* The win64 OSRS renderers' view-projection (c0..c3) and Post-TFA projector
 * rows (c6..c9), which d3d9_draw_range sends again translated by a zone's
 * origin (::vs_view_proj, ::vs_projector). */
#define D3D9_VS_VIEW_PROJ_REGISTER 0u
#define D3D9_VS_PROJECTOR_REGISTER 6u

/*
 * One GPU buffer of the ZONED WORLD (core/trspk_zone.h), named to the bake
 * module by its index + 1 (backend.buffer_create). DEFAULT pool, as every
 * world buffer here: released before a Reset (d3d9_release_default_pool),
 * and the module, told TRSPK_BAKE_EV_GPU_RESET once the Reset succeeds,
 * forgets every name and bakes every zone again from its records.
 *
 *   triangles  each uploaded triangle's draw config (atlas or an animated
 *              texture), copied from the zone's scratch at its upload: the
 *              draw ranges pick a texture per triangle from the CPU side
 *              (d3d9_build_draw_ranges16), and a zone keeps no vertices.
 *   used       the vertices of the last upload
 */
struct D3D9ZoneBuffer
{
    IDirect3DVertexBuffer9* vbo;
    uint32_t vertices;
    uint32_t used;
    struct TRSPK_Triangles triangles;
    bool live;
};

struct ToriPlatformWin32_Renderer_D3D9
{
    struct ToriDraw_Scene* scene;
    /* Projection + face sort; a NULL raster slot is how the table says it
     * has no software raster stage (ToriDraw_KernelGetGpu). */
    const struct ToriDraw_Kernel* kernel;
    HWND hwnd;
    IDirect3D9* d3d;
    IDirect3DDevice9* device;
    D3DPRESENT_PARAMETERS present;
    D3DCAPS9 caps;
    bool reset_pending;
    bool scene_active;
    /* A world build's or the static group's DEFAULT-pool buffer was released
     * for a Reset that has not succeeded yet: the bake module is told
     * (TRSPK_BAKE_EV_GPU_RESET) when it does, and only then -- a Reset that
     * released no baked data loses nothing it must re-send. */
    bool baked_lost;
    /* A resize drag is in progress (the window's modal move/size loop) and the
     * back buffer was kept at client_w x client_h: Present stretches it to
     * this size; 0 when not deferring (d3d9_device_ready). */
    int deferred_w;
    int deferred_h;

    /* The depth renderer's private state, and the mode selector: non-NULL means
     * ToriPlatformWin32_Renderer_D3D9_Init was asked for hardware depth and the d3d9_zbuffer_*
     * implementation owns the world path.  NULL means the painter one does, and
     * it needs no state of its own.  The type is opaque outside
     * platform_win32_renderer_d3d9_zbuffer.c. */
    struct D3D9ZBufferWorld* zbuffer;
    /* The OSRS renderers' world (platform_win32_renderer_d3d9_rev241.h), or
     * NULL. They make the depth state too, for its material tables. */
    struct D3D9Rev241World* rev241;

    int width;
    int height;
    int client_w;
    int client_h;
    /* The frame's box in the surface being drawn into: the output rectangle in
     * the back buffer, or all of the offscreen target. */
    int lb_x;
    int lb_y;
    int lb_w;
    int lb_h;
    /* Size of the surface being drawn into; clamps viewports and scissors. */
    int target_w;
    int target_h;
    struct ClientScaleSettings client_scale;
    /* Where the frame lands in the back buffer (the game area). */
    struct ClientScaleRect output;
    /* The render size differs from the output size, so the frame is drawn
     * into `offscreen` and StretchRect'd onto `output` after EndScene. */
    bool offscreen_wanted;
    bool offscreen_bound;
    /* The last finished frame lives in `offscreen`, not the back buffer. */
    bool frame_in_offscreen;
    /* D3DPOOL_DEFAULT: released before every Reset, recreated lazily. */
    IDirect3DSurface9* offscreen;
    int offscreen_w;
    int offscreen_h;
    /* The held world picture (TORIRSRC_WORLD_HOLD): the world viewport
     * StretchRect'd out of the render target after a world pass, and back in
     * while there is no world to draw. D3DPOOL_DEFAULT: released before every
     * Reset (and its pixels with it), remade at the next keep. */
    IDirect3DSurface9* world_hold;
    /* The last BEGIN_3D's viewport: the world pass's rectangle (END_3D sets
     * the whole target again before the hold runs). */
    D3DVIEWPORT9 world_viewport;
    int world_hold_w;
    int world_hold_h;
    bool world_hold_valid;
    /* All Settings' interface scaling mode: 0 nearest, 1 linear, 2 bicubic.
     * D3D9 composites bicubic as linear: it has no pixel shaders.
     * @see d3d9_ui_layer_wanted. */
    int interface_scale_mode;
    /*
     * The interface layer. With a Linear or Bicubic interface filter and an
     * interface drawn at a size other than its layout size, each 2D segment
     * draws 1:1 into this layout-sized, premultiplied-alpha render target and
     * END_2D filters the finished picture onto the output rect once. Filtering
     * every sprite and glyph on its own instead bled neighbouring atlas cells
     * into each other, showed every tile boundary as a seam, and was never
     * bicubic at all. Interface art itself is always point sampled.
     *
     * ::ui_layer_supported is the device's answer, probed once at Init:
     * separate alpha blending, a non-power-of-two A8R8G8B8 render-target
     * texture. Without it the interface draws directly, point sampled.
     */
    bool ui_layer_supported;
    /* D3DPOOL_DEFAULT: released before every Reset, recreated lazily. */
    IDirect3DTexture9* ui_layer_texture;
    IDirect3DSurface9* ui_layer_surface;
    int ui_layer_w;
    int ui_layer_h;
    bool ui_layer_open;
    /* What the segment redirected away from, referenced while it is open. */
    IDirect3DSurface9* ui_layer_saved_target;
    IDirect3DSurface9* ui_layer_saved_depth;
    int ui_layer_saved_lb_x;
    int ui_layer_saved_lb_y;
    int ui_layer_saved_lb_w;
    int ui_layer_saved_lb_h;
    int ui_layer_saved_target_w;
    int ui_layer_saved_target_h;

    struct TRSPK_Atlas atlas;
    IDirect3DTexture9* atlas_texture;
    int tex_slot_of_id[TORIDRAW_TEXTURE_ID_CAPACITY];
    uint8_t tex_resident[D3D9_ATLAS_SLOTS];
    uint32_t tex_slot_next;
    IDirect3DTexture9* animated_textures[TORIDRAW_TEXTURE_ID_CAPACITY];

    struct D3D9ModelGroup groups[TRSPK_VBO_GROUP_COUNT];
    IDirect3DIndexBuffer9* ibo;
    uint32_t gpu_ibo_capacity;
    struct TRSPK_PoseTable poses;
    /* The drawn build's poses (D3D9_BATCH_POSE_FLAG | page | base), and the
     * stage's, filled as each pose is baked; they change places at a swap. */
    struct TRSPK_PoseTable batch_poses;
    struct TRSPK_PoseTable stage_batch_poses;
    /*
     * The world build (core/trspk_world_build.h, paged): a BATCH3D add is a
     * record, baked after a frame by the bake scheduler (core/trspk_bake.h),
     * never inside a draw; a background rebuild stages the next
     * build beside the drawn one and swaps the two. `world_side` says which
     * of the two static_batches is the drawn build's.
     */
    struct TRSPK_WorldBuild build;
    uint32_t world_side;
    /* When the builds are baked and sent, and when a pose of the drawn one
     * may be drawn: the policy every retained renderer shares
     * (core/trspk_bake.h); this lane supplies the mechanism (d3d9_bake_*). */
    struct TRSPK_Bake bake;
    /* ANIM_LOAD's announced tracks: each pose is baked when a draw first
     * asks for it (d3d9_bake_track_pose). */
    struct TRSPK_AnimTracks anim_tracks;
    /* TORIRS_REBUILD_TIMING: the build's begin / end / stage / swap lines. */
    bool rebuild_log;
    bool stage_prepared_said;
    uint32_t stage_prefill_frames;
    struct TRSPK_IBOChain* ibo_chain;
    struct TRSPK_DrawRangeList* draw_ranges;

    /* Batch16 is retained build-time storage. Its logical pages (at most
     * 65,535 live vertices in a 65,536-vertex stride) live in one managed D3D9
     * VBO; a pose encodes a stable page id plus its page-local vertex base.
     * Per-frame U16 indices select a page through
     * DrawIndexedPrimitive(BaseVertexIndex), so page changes never rebind the
     * vertex stream. */
    struct D3D9StaticBatch* static_batches;
    uint32_t static_batch_count;
    struct D3D9StaticPageRef* static_pages;
    uint32_t static_page_count;
    uint32_t static_page_capacity;
    /* The drawn build has bakes its buffer does not have yet. */
    bool static_batch_upload_pending;

    /* Reused scratch makes each sorted model one U16-chain append. */
    uint16_t* model_indices;
    uint32_t model_index_capacity;

    float view[16];
    float proj[16];
    struct ToriRS_RenderCommand_Begin3D cur_3d;
    bool has_3d;
    bool in3d;
    double frame_clock;
    /* The bound world texture's scroll, as D3DTS_TEXTURE0 offsets it. */
    float texture_scroll[2];

    bool in2d;

    /* The open filled-polygon run, POLYGON_BEGIN .. END: its colour and
     * scissor, and the points so far (render/torirs_polygon.h). */
    struct ToriRS_RenderCommand_PolygonBegin polygon;
    int polygon_x[TORIRS_POLYGON_MAX_POINTS];
    int polygon_y[TORIRS_POLYGON_MAX_POINTS];
    int polygon_count;
    int polygon_open;

    /* Retained native 2D resources. Static pixels enter these caches once and
     * normal frames only resubmit a compact vertex stream. */
    struct TRSPK_Atlas ui_sprite_atlas;
    IDirect3DTexture9* ui_sprite_atlas_texture;
    /* The client monitor's adapter strings, read once
     * (ToriPlatformWin32_Renderer_D3D9_MonitorInfo); "" until then. */
    char monitor_gpu[64];
    char monitor_version[64];
    struct D3D9UISpriteSlot ui_sprite_slots[D3D9_UI_SPRITE_CAP];
    struct D3D9UISpriteVariant ui_variants[D3D9_UI_VARIANT_CAP];
    /* The sheet above ran out on the sprite being drawn: no tile left in
     * the atlas, no free slot or no free variant (d3d9_ui_sprite_sheet_restart). */
    bool ui_sprite_sheet_full;
    /* Started over in this 2D pass already: a second time would only evict
     * what the pass has drawn so far. */
    bool ui_sprite_sheet_restarted;
    uint32_t ui_sprite_sheet_restarts;
    struct D3D9UIFontSlot ui_fonts[D3D9_UI_FONT_CAP];
    struct D3D9UIRotmaskSlot* ui_rotmasks;
    uint32_t ui_rotmask_count;
    uint32_t ui_rotmask_capacity;
    struct D3D9UIBatch ui_batch;
    uint64_t ui_texture_upload_bytes;
    uint64_t ui_texture_upload_count;

    bool pick_enabled;
    int pick_mouse_x;
    int pick_mouse_y;
    struct ToriRS_PickHits pick_hits;

    /* Dynamic bakes kept by pose (render/trspk_pose_pool.h). Both world
     * paths bake a dynamic model in its own face order, so both use it. */
    struct TRSPK_PosePool pose_pool;

    /* THE ZONED WORLD's buffers (struct D3D9ZoneBuffer), by name - 1. */
    struct D3D9ZoneBuffer* zone_buffers;
    uint32_t zone_buffer_count;
    uint32_t zone_buffer_capacity;
    /* The zone origin the world transform (and the vertex-shader constants)
     * hold now: 0, 0 outside a zone's ranges (d3d9_draw_range). */
    int zone_origin_x;
    int zone_origin_z;
    /* A vertex-shader lane's constants as its pass set them for the origin
     * (the win64 OSRS renderers): the view-projection for the whole pass, the
     * projector rows while a projected run draws. d3d9_draw_range sends them
     * translated for a zone's binding and back. Cleared by every BEGIN_3D. */
    bool vs_zone_constants;
    D3DMATRIX vs_view_proj;
    bool vs_projector_bound;
    D3DMATRIX vs_projector;
};

/**
 * Where the shared d3d9_draw_model preamble placed one model's baked vertices
 * before handing it to a world path for index emission.
 *
 * ::binding selects the vertex stream (a TRSPK_VBO group, or
 * D3D9_STATIC_PAGE_BINDING_BASE for Batch16's managed VBO) and ::page_base the
 * 64K page inside it, so ::local_base is already page-local and safe to widen
 * into a U16 index.
 */
struct D3D9ModelPlacement
{
    uint32_t binding;
    uint32_t page_base;
    uint32_t local_base;
    int face_count;
    /* Faces left ordered in ToriDraw_FaceOrder by d3d9_painter_sort_faces.
     * Zero on the depth path, which does not sort here. */
    int sorted_face_count;
    int anim_index;
    int pose_id;
    bool dynamic;
    /** Whether the scene's bench holds THIS model's projection. Always on
     *  the painter path; on the depth path only when the pick needed it, so
     *  the blended-face sort projects first when it is false. */
    bool projected_in_scene;
};

/**
 * The two world implementations.
 *
 * They are peers, not a base and an override: each owns its whole world path
 * and neither knows the other exists.  The core calls one or the other
 * directly -- see the ::zbuffer selector above -- so there is no dispatch layer
 * to keep in step, and a mode that has nothing to do at some point simply is
 * not called there.
 *
 * platform_win32_renderer_d3d9_painter.c is the legacy RS ordering: no depth
 * buffer, faces sorted back-to-front on the CPU, correctness carried entirely
 * by submission order.  It is stateless.
 *
 * platform_win32_renderer_d3d9_zbuffer.c is the hardware depth-test ordering:
 * a material pre-pass classifies faces, opaque and cutout draw in natural order
 * with depth writes on, and only genuinely blended faces pay for a sort and a
 * deferred back-to-front pass.  Its state hangs off ::zbuffer.
 */

/* Fix up the projection trspk_compute_pass_matrices just produced.  The two
 * modes agree on X/Y scale and disagree only about clip Z. */
void
d3d9_painter_setup_projection(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);
void
d3d9_zbuffer_setup_projection(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);

/* The depth-related render states, applied at the point in
 * d3d9_set_world_states where they used to be spelled inline. */
void
d3d9_painter_apply_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer);
void
d3d9_zbuffer_apply_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/* Order one model's faces up front.  *out_sorted_face_count reports how many
 * entries the call left in ToriDraw_FaceOrder.  Return <= 0 to skip the model.
 * The depth path has no counterpart: it takes the raw face count and classifies
 * per face inside d3d9_zbuffer_emit_model instead. */
int
d3d9_painter_sort_faces(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int* out_sorted_face_count);

/* Append one model's indices to the frame's chains. */
void
d3d9_painter_emit_model(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct D3D9ModelPlacement* placement);
void
d3d9_zbuffer_emit_model(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct D3D9ModelPlacement* placement);

/*
 * Depth-only entry points.  The painter has no counterpart for any of these --
 * it clears nothing, queues nothing and caches nothing -- so the core calls
 * them under a ::zbuffer test rather than pairing each with an empty function.
 */

/** Allocate ::zbuffer, or release it and reset it to NULL. */
bool
d3d9_zbuffer_create(struct ToriPlatformWin32_Renderer_D3D9* renderer);
void
d3d9_zbuffer_destroy(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** Clear the depth buffer, once the pass viewport is set so the clear is
 *  scissored to it. */
void
d3d9_zbuffer_begin_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** Per-chain depth/blend state for a single d3d9_draw_retained call. */
void
d3d9_zbuffer_apply_pass_states(struct ToriPlatformWin32_Renderer_D3D9* renderer, bool blended_pass);

/** Push the frame's gathered per-page opaque indices onto the core's IBO
 *  chain, one node per (binding, page) instead of one per model.  Must run
 *  before the core draws that chain. */
void
d3d9_zbuffer_flush_opaque(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** Draw the deferred blended pass, after the core has drawn the opaque chain. */
void
d3d9_zbuffer_end_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** Print the depth path's retained CPU allocations to stdout, one
 *  "d3d9_mem:" line per pool.  No-op in painter mode.  Part of the shutdown
 *  memory report the core assembles in ToriPlatformWin32_Renderer_D3D9_Free. */
void
d3d9_zbuffer_report_memory(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** Drop pass-scoped queues.  Runs on every end-of-3D, including early exits. */
void
d3d9_zbuffer_reset_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/*
 * Retained-geometry notifications.  The depth path caches a per-pose material
 * classification alongside TRSPK's pose tables and uses these to stay in step
 * with them.
 */
void
d3d9_zbuffer_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
d3d9_zbuffer_element_dropped(struct ToriPlatformWin32_Renderer_D3D9* renderer, int element_id);
void
d3d9_zbuffer_track_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index);
/* The world build's materials: one table per build (`slot` the drawn one or
 * the stage), changing places with the builds at a swap. */
void
d3d9_zbuffer_batch_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
d3d9_zbuffer_batch_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot);
void
d3d9_zbuffer_batch_swapped(struct ToriPlatformWin32_Renderer_D3D9* renderer);
/* The zoned world's materials (core/trspk_zone.h): a zone's record classified
 * as it is baked, into the drawn build's table (a zoned lane's world build is
 * empty; a zone binding reads it, d3d9_zbuffer_model_material), and the
 * classes of a zone's records forgotten when it goes. No-ops for the painter. */
void
d3d9_zbuffer_zone_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
d3d9_zbuffer_zone_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t zone);

/*
 * Core services both implementations draw on.  These stay owned by
 * platform_win32_renderer_d3d9_core.c; only the handful the world paths
 * genuinely need is exported here.
 */

/** Grow renderer->model_indices to hold at least `needed` U16 indices. */
bool
d3d9_reserve_model_indices(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t needed);

/** Upload and draw one index chain through the retained world pipeline. */
void
d3d9_draw_retained(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_IBOChain* chain,
    bool blended_pass);

/*
 * The pieces every D3D9 renderer is built from. The painter and the depth pass
 * (this core) and the OSRS renderers (platform_win32_renderer_d3d9ff_os*.c on
 * XP, platform_win64_renderer_d3d9sm3_os*.c on win64) each compose their own
 * frame and world pass from these; none of them asks which is running.
 */

/** The device and its resources; D3DFMT_UNKNOWN: no depth buffer. */
bool
d3d9_init_device(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    void* native_window,
    struct ToriDraw_Scene* scene,
    D3DFORMAT depth_format);
/** The first of `wanted` the adapter takes as a depth buffer, else D16. */
D3DFORMAT
d3d9_pick_depth_format(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const D3DFORMAT* wanted,
    uint32_t wanted_count);

/** One command as the painter and the depth pass take it. */
void
d3d9_dispatch(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand* command);

bool
d3d9_frame_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriRS_Frame* frame,
    uint64_t* out_render_start_us);
void
d3d9_frame_finish(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint64_t render_start_us);

/* BEGIN_3D: viewport, the pass's depth clear, matrices, the pass's projection
 * depth, transforms. */
bool
d3d9_begin_3d_viewport(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);
void
d3d9_begin_3d_matrices(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);
void
d3d9_begin_3d_transforms(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/* DRAW_MODEL: begin, the pass's cull, the pass's face count, place, emit. */
bool
d3d9_model_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command);
bool
d3d9_model_cull_depth(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    bool* projected);
bool
d3d9_model_place(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int face_count,
    int sorted_face_count,
    bool projected_in_scene,
    struct D3D9ModelPlacement* placement);

/* END_3D: begin (false: draw nothing), the pass's draws, close. */
bool
d3d9_end_3d_begin(struct ToriPlatformWin32_Renderer_D3D9* renderer);
void
d3d9_end_3d_close(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/* A chain drawn: prepare (false: nothing to draw), the world states, the
 * pass's own states, then the ranges with their own textures or with the one
 * the caller bound. */
bool
d3d9_retained_prepare(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_IBOChain* chain);
void
d3d9_set_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer);
void
d3d9_draw_ranges_configured(struct ToriPlatformWin32_Renderer_D3D9* renderer);
void
d3d9_draw_ranges_bound(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/** `tex_id` as its own texture in `*destination`, made once. */
bool
d3d9_texture_standalone(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    IDirect3DTexture9** destination);

/** A placed model's per-face D3D9_WORLD_FACE_* (face_count of them) and its
 *  blended count, from the depth state's tables; NULL: none to give. */
const uint8_t*
d3d9_zbuffer_face_passes(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct D3D9ModelPlacement* placement,
    uint32_t* out_blended_count);
/** Opaque indices into the depth state's per-page buckets
 *  (d3d9_zbuffer_flush_opaque puts them on the core's chain). */
void
d3d9_zbuffer_queue_opaque(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct D3D9ModelPlacement* placement,
    const uint16_t* indices,
    uint32_t index_count);

/** `tex_id`'s scroll this frame, as D3DTS_TEXTURE0 offsets an animated one. */
void
d3d9_texture_scroll_of(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    float out_scroll[2]);

/** Release ::rev241 (platform_win32_renderer_d3d9_rev241.c); NULL-safe. */
void
d3d9_rev241_destroy(struct ToriPlatformWin32_Renderer_D3D9* renderer);

#endif
