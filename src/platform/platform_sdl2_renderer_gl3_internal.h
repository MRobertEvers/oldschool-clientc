#ifndef SRC_PLATFORM_PLATFORM_SDL2_RENDERER_GL3_INTERNAL_H
#define SRC_PLATFORM_PLATFORM_SDL2_RENDERER_GL3_INTERNAL_H

/*
 * Shared innards of the desktop GL 3.2 backend.
 *
 * Private to platform_sdl2_renderer_gl3.c (painter order) and
 * platform_sdl2_renderer_gl3zb.c (depth buffered). The public interface is
 * platform_sdl2_renderer_gl3.h, which both GPU backends implement — the build
 * links exactly one (see platform/platform.mk).
 *
 * This file and its two .c files may use anything GL 3.2 core offers: VAOs,
 * 32-bit element indices, sized internal formats, BGRA readback. The browser
 * does not build this renderer at all -- it links the GLES2 one
 * (platform_androidarmv7_renderer_opengles2_*.c) against WebGL1 -- so there is no ES2 switch
 * here and no fallback to keep in step.
 */

#include "render/torirs_polygon.h"
#include "platform/platform_sdl2_renderer_gl3.h"

#include "core/trspk_atlas.h"
#include "platform/platform_gl_world_hold.h"
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"
#include "core/trspk_batch32.h"
#include "core/trspk_element_mask.h"
#include "core/trspk_drawrangeex.h"
#include "core/trspk_drawrangelist.h"
#include "core/trspk_ibo.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_pose.h"
#include "core/trspk_world_build.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "opengl3/opengl3_2d_shaders.h"
#include "opengl3/opengl3_sdlgl.h"
#include "opengl3/trspk_opengl3.h"
#include "render/torirs_frame.h"
#include "render/torirs_pick.h"
#include "render/trspk_pose_pool.h"
#include "render/trspk_sprite.h"
#include "render/trspk_toridraw.h"

#include "toridraw.h"
#include "toridraw_font.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "toridraw_model_sprite.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "toridraw_types.h"

#include "platform/platform_gl_context.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define TORIRS_GL3_BG 0xFF202428

/*
 * Two GPU backends, one renderer.
 *
 * This is desktop GL 3.2 core. The browser no longer builds a variant of it:
 * the web lane links the GLES2 renderer (platform_androidarmv7_renderer_opengles2_*.c) against
 * WebGL1, so the definitions below have exactly one value each and are kept as
 * names only because the code reads better through them.
 */
#define TORIRS_GL_TEX_RGBA GL_RGBA8
#define TORIRS_GL_TEX_R GL_R8
#define TORIRS_GL_TEX_R_FORMAT GL_RED
#define TORIRS_GL_READ_FORMAT GL_BGRA
#define TORIRS_GL_BACKEND_NAME "OpenGL3"
#define TORIRS_GL_INDEX_SIZE sizeof(uint32_t)

/*
 * The two vertex layouts are the same 48 bytes in the same order (see
 * webgl1_vertex.h and opengl3_os1_vertex.h). The CPU-side arena is built on the
 * OpenGL3 one on both paths because trspk_modelarena's compaction moves
 * vertices through that member; declaring a second identical format would only
 * give the two a chance to drift apart.
 */
_Static_assert(
    sizeof(struct TRSPK_VertexWebGL1) == sizeof(struct TRSPK_VertexOpenGl3Os1),
    "WebGL1 and OpenGL3 vertices must stay layout-compatible");

typedef struct TRSPK_UboWorld
{
    float modelViewMatrix[16];
    float projectionMatrix[16];
    float uClock;
    float uAtlasDim;
    float uAtlasSlots;
    /* 1 on the depth lane: the vertex shader applies each corner's face
     * depth bias (position.w) to its depth. 0 leaves clip z alone. */
    float uDepthBias;
    /* The camera position in world space: the Post-TFA program's texture rays
     * start here (shaders/vertex_os241tfa.glsl; the other programs' block
     * stops before it). std140 puts this vec4 at 144. */
    float uEye[4];
    /* Not in this struct but in its buffer, at 160: the Post-TFA program's
     * slot table (tex_slot_info, 2 KB), sent only when it changes. */
} TRSPK_UboWorld;

/* Preferred atlas: 4096^2 / 128 = 32x32 = 1024 slots. Falls back to 2048/16/256
 * when GL_MAX_TEXTURE_SIZE cannot take 4096 (see gl3_init_texture_atlas). */
#define TRSPK_GL3_ATLAS_DIM_PREF 4096u
#define TRSPK_GL3_ATLAS_COLS_PREF 32u
#define TRSPK_GL3_TEX_CAP_PREF 1024u
#define TRSPK_GL3_ATLAS_DIM_FALLBACK 2048u
#define TRSPK_GL3_ATLAS_COLS_FALLBACK 16u
#define TRSPK_GL3_TEX_CAP_FALLBACK 256u
#define TRSPK_GL3_TEX_CAP_MAX TRSPK_GL3_TEX_CAP_PREF
#define TRSPK_GL3_DRAWRANGE_CAP 4096u
/*
 * Vertex page the model arena allocates within — a slot never crosses one.
 *
 * Desktop GL indexes the arena directly with 32-bit indices, so a page boundary
 * would only waste the tail of each page and buy nothing: one page covers
 * everything.
 *
 * WebGL1 draws with 16-bit indices and has no glDrawElementsBaseVertex, so a
 * draw's vertices must lie inside one 65536-vertex window and the base is
 * folded into the attribute pointers. Paging the arena at exactly that window
 * makes the window a property of where a model was placed rather than something
 * the index splitter has to search for — which is what D3D9 has always done
 * (D3D9_VBO_PAGE = 65536, same limit, same reason).
 *
 * Measured on a settled osrs239 scene: searching produced 2878 draw calls and
 * 2878 attribute rebinds per frame from a single draw range, because painter
 * order walks the arena in a different order than it was filled. Paging is what
 * collapses that.
 */
#define TRSPK_GL3_VBO_PAGE (1u << 28)
/* Depth range for the z-buffered world pass, in world units. The near plane
 * follows the camera when it states one; this is the floor for it and the far
 * wall, matching D3D9's D3D9_WIDGET_MODEL_NEAR / D3D9_WORLD_FAR pair. */
#define TRSPK_GL3_WORLD_NEAR 50.0f
#define TRSPK_GL3_WORLD_FAR 32768.0f
#define TRSPK_GL3_GPU_IBO_INIT 4096u
#define TRSPK_GL3_GPU_VBO_INIT 4096u
#define TRSPK_GL3_SPRITE_CAP 2048
#define TRSPK_GL3_FONT_CAP 32
#define TRSPK_GL3_2D_ATLAS_DIM 2048u
#define GL3_2D_BATCH_MAX_VERTS 32768u
/*
 * Vertices in the streaming 2D ring, which must hold at least one maximal
 * batch and wants to hold a whole frame's worth of them.
 *
 * The UI breaks its batch on every texture, scissor and uv-bounds change, so a
 * frame is on the order of 150 flushes; at 32 bytes a vertex this is 8 MiB and
 * spans many frames, which is the point — the buffer is only orphaned when the
 * head wraps, and by then the draws that read the far end are long retired.
 */
#define GL3_2D_RING_VERTS (GL3_2D_BATCH_MAX_VERTS * 8u)

/*
 * How a world face is drawn under the depth-buffered pass.
 *
 * The same four-way split D3D9 makes (WINDOWS-D3D9-ZBUFFER-001). The boundary
 * that matters is OPAQUE/CUTOUT versus BLENDED: the first two are
 * depth-order independent and can be drawn in natural face order with depth
 * writes on, while the third has to keep a back-to-front order and must not
 * write depth, or a translucent face would occlude whatever is behind it.
 *
 * CUTOUT is separate from OPAQUE because its texture has binary holes: it still
 * writes depth, but only for the texels the fragment shader keeps.
 */
enum GL3WorldFacePass
{
    GL3_WORLD_FACE_SKIP = 0,
    GL3_WORLD_FACE_OPAQUE = 1,
    GL3_WORLD_FACE_CUTOUT = 2,
    GL3_WORLD_FACE_BLENDED = 3,
};

/*
 * One model's translucent faces, held until the opaque pass is done.
 *
 * `depth` is the model's projected depth, which is what the pass sorts on —
 * per model, not per face. Faces within a model keep the priority/depth order
 * ToriDraw_RenderModel2SortFaces produced.
 */
/*
 * Cached face classification, keyed the way the geometry is: element -> track
 * -> pose.
 *
 * The classification depends on the pose's FINAL face alpha, which animation
 * writes when the pose is baked — so it is stable for as long as that baked
 * pose is, and recomputing it every frame is pure waste. D3D9 has cached it
 * beside the retained pose since it was written
 * (WINDOWS-D3D9-ZBUFFER-001, "It does not rescan model or texture pixels each
 * frame"); this is the same table.
 *
 * A pose whose entry is absent is classified on first use and stored. Unloading
 * an element or a track drops its entries, so a replaced animation cannot serve
 * a stale classification for a pose that no longer means the same thing.
 */
struct GL3MaterialPose
{
    uint8_t* face_passes;
    uint32_t face_count;
    uint32_t opaque_count;
    uint32_t cutout_count;
    uint32_t blended_count;
};

struct GL3MaterialTrack
{
    struct GL3MaterialPose* poses;
    uint32_t pose_count;
    uint32_t pose_capacity;
};

struct GL3MaterialElement
{
    struct GL3MaterialTrack tracks[TRSPK_POSE_TRACK_COUNT];
};

struct GL3MaterialTable
{
    struct GL3MaterialElement* elements;
    uint32_t element_count;
    uint32_t element_capacity;
};

struct GL3AlphaSubmission
{
    uint32_t group;
    /* Into alpha_indices, where SubmitModel queued the run. */
    uint32_t index_start;
    uint32_t index_count;
    /* Into the frame's index upload, where GL3ZB_StageAlphaPass placed it. */
    uint32_t staged_start;
    int depth;
    /* The run's kind under the OSRS passes (GL3_OSRS_RUN_*); always
     * GL3_OSRS_RUN_TRANSLUCENT under the plain depth pass. */
    uint8_t osrs_kind;
};

/* The OSRS passes' queued runs (GL3ZB_SubmitModelRuns):
 *   TRANSLUCENT           a model's blended faces in the client's sorted
 *                         order, drawn once, blending and writing depth;
 *   TRANSLUCENT_TWO_PASS  a two-pass model's blended faces in priority order,
 *                         colour only, then depth only;
 *   OPAQUE_TWO_PASS       a two-pass model's opaque and cutout faces in
 *                         priority order, the same two draws, before any
 *                         translucent run. */
#define GL3_OSRS_RUN_TRANSLUCENT 0u
#define GL3_OSRS_RUN_TRANSLUCENT_TWO_PASS 1u
#define GL3_OSRS_RUN_OPAQUE_TWO_PASS 2u

/*
 * The atlas tile a scene sprite already occupies.
 *
 * Kept across an unload, and that is the point of it. The sprite atlas is
 * an append-only bin-packer with no reclamation, so a sprite REPLACED over
 * a live id would take a fresh tile on every upload and exhaust the sheet;
 * once inserts fail the sprite stops drawing at all. Holding the tile lets
 * a replacement of the same size overwrite the pixels where they are.
 */
struct GL3SpriteTile
{
    struct TRSPK_AtlasTile tile;
    uint8_t valid;
};

struct GL3SpriteSlot
{
    int scene_id;
    int count;
    float* uvs;
    uint8_t* loaded;
    struct GL3SpriteTile* tiles;
};

struct GL3SpriteVariant
{
    int scene_id;
    int atlas_index;
    int outline;
    int graphic_shadow;
    int angle;
    uint8_t flip_h;
    uint8_t flip_v;
    /* The if3 box path clamps to the nominal box before rotating; the tiled
     * and plain paths do not, so the same sprite bakes differently. */
    uint8_t if3_transform;
    float u0;
    float v0;
    float u1;
    float v1;
    int ox;
    int oy;
    int sw;
    int sh;
    bool valid;
};

#define GL3_SPRITE_VARIANT_CAP 2048u
#define GL3_WIDGET_MODEL_NEAR 50
/* Mid-relative widget Z spans hundreds–thousands; the 2D ortho used for UI
 * models must cover that or faces clip to nothing (chatheads look transparent). */
#define GL3_WIDGET_MODEL_Z_NEAR (-8192.0f)
#define GL3_WIDGET_MODEL_Z_FAR 8192.0f
/* Ephemeral arena key for UI MODEL widgets. The DYNAMIC group is reset before
 * each widget bake, so this never collides with world element ids. */
#define GL3_WIDGET_ARENA_ELEMENT_ID 0
/* Stable slots so compass and minimap never share a GL texture. Keyed by
 * (scene_id, mask_scene_id, dst size); content is rewritten every draw. */
#define GL3_ROTMASK_DEDICATED_CAP 8

struct GL3RotmaskDedicated
{
    int scene_id;
    int mask_scene_id;
    int dst_w;
    int dst_h;
    GLuint texture;
    int tex_w;
    int tex_h;
    bool used;
};

struct GL3FontSlot
{
    int font_id;
    struct ToriDraw_Font* font;
    GLuint texture;
    int atlas_w;
    int atlas_h;
    float glyph_uv[TORIDRAW_FONT_GLYPH_COUNT * 4];
    bool baked;
};

struct GL3Vertex2D
{
    float position[2];
    float texcoord[2];
    float color[4];
};

struct GL3Batch2DState
{
    struct GL3Vertex2D* verts;
    uint32_t vert_count;
    GLuint texture;
    int text_mode;
    bool uv_clamp;
    float uv_bounds[4];
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
    bool scissor_set;
};

/* Where a Post-TFA world record's PROJECTOR faces are (opengl3_os241tfa_vertex.h):
 * `faces` of them from vertex `first` of the build's projector stream (the
 * build's buffer read at the projector stride), and per face its rank among
 * them (face f with rank r is vertices first + 3r) or
 * GL3_PROJECTOR_RANK_NONE for a face in the common stream. faces 0: none,
 * rank NULL. */
struct GL3WorldProjector
{
    uint32_t first;
    uint32_t faces;
    uint16_t* rank;
};
#define GL3_PROJECTOR_RANK_NONE 0xFFFFu

struct GL3ModelGroup
{
    struct TRSPK_VBO* vbo_cpu;
    GLuint vbo_gpu;
    uint32_t gpu_capacity;
    struct TRSPK_ModelArena* arena;
    struct TRSPK_Triangles triangles;
    GLuint vao;
    bool reset_each_frame;
    /* A Post-TFA world build's group (the drawn one and the stage) only: the
     * same buffer read as PROJECTOR vertices (TRSPK_VBO_GROUP_WORLD_PROJECTOR
     * draws with it), and per pose entry of the build (its Batch32 entry
     * index) where its projector faces are. They go with the group when the
     * stage is swapped in. */
    GLuint projector_vao;
    struct GL3WorldProjector* projectors;
    uint32_t projector_cap;
};

/* The groups the renderer owns a buffer for: the arenas and the world build.
 * TRSPK_VBO_GROUP_WORLD_PROJECTOR is a second view of the world build's. */
#define GL3_GROUP_COUNT (TRSPK_VBO_GROUP_WORLD + 1u)

/*
 * THE ZONED WORLD (core/trspk_zone.h; every GL3 renderer): the static world
 * is zones, each in a GL buffer of its own. A draw names where its vertices
 * are by a BINDING: the groups above (TRSPK_VBO_GROUP_*, below
 * TRSPK_DRAW_GROUP_COUNT), or zone slot z's buffer, GL3_ZONE_BINDING + z, or
 * -- Post-TFA OSRS -- the same buffer read as projector vertices,
 * GL3_ZONE_PROJECTOR_BINDING + z. An index is relative to the zone's buffer,
 * and the world program adds the zone's origin to every vertex
 * (u_zone_origin, gl3_bind_draw_binding). The IBO chain and its draw ranges
 * know only the four groups (core/trspk_drawrangeex.c asserts it): a zone's
 * indices ride as group WORLD (or WORLD_PROJECTOR) with the chain node's
 * offset the zone slot + 1 (gl3_ibo_push, gl3_range_binding). Nothing in this
 * lane reads a node's offset as a vertex base: every index is absolute.
 */
#define GL3_ZONE_BINDING TRSPK_DRAW_GROUP_COUNT
#define GL3_ZONE_PROJECTOR_BINDING (GL3_ZONE_BINDING + TRSPK_ZONE_CAP)
#define GL3_BINDING_COUNT (GL3_ZONE_PROJECTOR_BINDING + TRSPK_ZONE_CAP)

static inline bool
gl3_binding_is_zone(uint32_t binding)
{
    return binding >= GL3_ZONE_BINDING && binding < GL3_ZONE_PROJECTOR_BINDING;
}

static inline bool
gl3_binding_is_zone_projector(uint32_t binding)
{
    return binding >= GL3_ZONE_PROJECTOR_BINDING && binding < GL3_BINDING_COUNT;
}

/* A zone's GL buffer (the bake's buffer name is its index here + 1): the
 * buffer, its vertex array in the world vertex and -- Post-TFA OSRS -- in the
 * projector vertex. vbo 0: the entry is free. */
struct GL3ZoneBuffer
{
    GLuint vbo;
    GLuint vao;
    GLuint projector_vao;
    uint32_t vertices;
};

struct ToriPlatformSDL2_Renderer_GL3
{
    /* Polygon run state: points accumulate between POLYGON_BEGIN and
     * POLYGON_END and the fill happens on END. Held on the renderer because a
     * run spans several commands by design -- see TORIRSRC_POLYGON_* in
     * torirs_render.h. */
    struct ToriRS_RenderCommand_PolygonBegin polygon;
    int polygon_open;
    int polygon_x[TORIRS_POLYGON_MAX_POINTS];
    int polygon_y[TORIRS_POLYGON_MAX_POINTS];
    int polygon_count;

    struct ToriDraw_Scene* scene;
    /* Projection + face sort; a NULL raster slot is how the table says it
     * has no software raster stage (ToriDraw_KernelGetGpu). */
    const struct ToriDraw_Kernel* kernel;
    ToriPlatform_GLWindow* window;
    ToriPlatform_GLContext gl_context;
    int width;
    int height;
    /* Where the canvas is drawn in the bound framebuffer, GL bottom-left y:
     * the output rect on the default framebuffer, or all of the scale FBO. */
    int lb_x;
    int lb_y;
    int lb_w;
    int lb_h;
    struct ClientScaleSettings client_scale;
    /* Render target used when the pixel limit makes the render buffer smaller
     * than the output rect; blitted onto it at the end of the frame. */
    GLuint scale_fbo;
    /* The held world picture (TORIRSRC_WORLD_HOLD, platform_gl_world_hold.u.h). */
    struct PlatformGLWorldHold world_hold;
    GLuint scale_color_texture;
    GLuint scale_depth_stencil;
    int scale_fbo_w;
    int scale_fbo_h;
    /** The last RenderFrame drew through scale_fbo (ReadPixels reads it). */
    bool frame_used_scale_fbo;
    /** Drawable pixels reserved at the right for the attached plugin shell. */
    int host_right_inset;
    /* All Settings' interface scaling mode: 0 nearest, 1 linear, 2 bicubic.
     * @see gl3_ui_layer_wanted. */
    int interface_scale_mode;
    /*
     * The interface layer. With a Linear or Bicubic interface filter and an
     * interface drawn larger than it is, each 2D segment draws 1:1 into this
     * layout-sized, premultiplied-alpha target and END_2D filters the finished
     * picture onto the output rect once. Filtering every sprite and glyph on
     * its own instead bled neighbouring atlas cells into each other, showed
     * every tile boundary as a seam, and was never bicubic at all.
     */
    GLuint ui_layer_fbo;
    GLuint ui_layer_texture;
    int ui_layer_w;
    int ui_layer_h;
    bool ui_layer_open;
    GLint ui_layer_saved_fbo;
    int ui_layer_saved_lb_x;
    int ui_layer_saved_lb_y;
    int ui_layer_saved_lb_w;
    int ui_layer_saved_lb_h;
    GLuint ui_composite_program;
    GLuint ui_composite_vao;
    GLuint ui_composite_vbo;
    GLint ui_composite_u_layer;
    GLint ui_composite_u_size;
    GLint ui_composite_u_filter;

    struct TRSPK_Atlas atlas;
    /*
     * Depth-buffered world pass instead of the painter one. The peer of D3D9's
     * --d3d9-zbuffer (WINDOWS-D3D9-ZBUFFER-001), decided at Init because it
     * changes the context's pixel format.
     */
    bool z_buffer_enabled;
    /* The retained vertex, fixed at New (OPENGL3_OS1, or OPENGL3_OS241TFA
     * from ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa), and its stride. */
    enum TRSPK_VertexFormat vertex_format;
    uint32_t vertex_size;
    /* Per-model blended submissions, drawn after the opaque pass, sorted
     * back-to-front. Only models that actually have translucent faces land
     * here, so a scene without translucency leaves them empty. */
    /* Face classification cache for the depth pass; see the table above. */
    struct GL3MaterialTable materials;
    /* A dynamic model's classification, redone every draw: an entity's model
     * is rebuilt per frame (a spotanim merged onto it, a fade) under an
     * unchanged element/track/pose key, so the table would serve the first
     * frame's alphas forever. The ES3 depth pass does the same. */
    struct GL3MaterialPose dynamic_material;
    struct GL3AlphaSubmission* alpha_submissions;
    uint32_t alpha_submission_count;
    uint32_t alpha_submission_capacity;
    uint32_t* alpha_indices;
    uint32_t alpha_index_count;
    uint32_t alpha_index_capacity;
    uint32_t* alpha_order;
    uint32_t alpha_order_capacity;
    /* Scratch for one model's index list while it is being classified. */
    uint32_t* model_indices;
    uint32_t model_index_capacity;
    /* The OSRS passes' per-model sort scratch (struct GL3OsrsFaceKey,
     * private to platform_sdl2_renderer_gl3zb.c). */
    void* osrs_face_keys;
    uint32_t osrs_face_key_capacity;

    GLuint atlas_texture;
    /* Texture storage is allocated once; every later write is a dirty-rect
     * glTexSubImage2D. See gl3_upload_atlas_texture. */
    bool atlas_storage_ready;
    /* Tightly packed rows for that sub-upload — WebGL1 has no
     * GL_UNPACK_ROW_LENGTH, so a sub-rectangle cannot be read out of the wider
     * CPU atlas in place. Grown to the worst rectangle, never shrunk. */
    uint8_t* atlas_stage;
    size_t atlas_stage_capacity;
    uint32_t atlas_dim;
    uint32_t atlas_cols;
    uint32_t tex_cap;
    /* Cache texture id -> atlas slot. Texture ids run past 255 in RS2 materials;
     * the atlas is dense and indexed by allocated slot, not by id. */
    int tex_slot_of_id[TORIDRAW_TEXTURE_ID_CAPACITY];
    uint32_t tex_slot_next;
    /* Track which atlas slots actually have decoded texels. */
    uint8_t tex_resident[TRSPK_GL3_TEX_CAP_MAX];
    /* Post-TFA OSRS: per atlas slot, what its vertex used to carry -- the
     * texture's scroll code (bits 0..9), cutout (bit 14), landed (bit 15) --
     * read by the vertex stage from the world block's buffer, after
     * TRSPK_UboWorld (`ubo_bytes` covers it), sent when it changed
     * (gl3_slot_table_upload). */
    uint16_t tex_slot_info[TRSPK_GL3_TEX_CAP_MAX];
    bool tex_slot_info_dirty;

    /* One buffer per draw binding, indexed by it:
     *   STATIC   retained models (MODEL_LOAD, ANIM_LOAD's prebaked poses),
     *            unloaded per element and compacted between frames
     *   DYNAMIC  the per-frame buffer, reset at BEGIN_3D
     *   WORLD    the world build; vbo_cpu is `world`'s VBO (not owned, no
     *            arena), uploaded once per build */
    struct GL3ModelGroup groups[GL3_GROUP_COUNT];
    uint32_t gpu_ibo_capacity;
    /* The model groups' vertex (STATIC and DYNAMIC): the world's, except on
     * Post-TFA OSRS, whose groups take its PROJECTOR vertex for every face. */
    enum TRSPK_VertexFormat group_vertex_format;
    uint32_t group_vertex_size;
    /* Post-TFA OSRS: the widget models' own buffer, in its widget vertex (a
     * model group's vertex has no texcoord). Every other handle bakes its
     * widget models into the DYNAMIC group. */
    struct GL3ModelGroup widget_group;
    /* Post-TFA OSRS: world-record faces baked into the common and the
     * projector stream, for TORIRS_REBUILD_TIMING's whole-world line. */
    uint64_t os241_common_faces;
    uint64_t os241_projector_faces;
    uint64_t os241_reported_common;
    uint64_t os241_reported_projector;

    struct TRSPK_PoseTable poses;

    /* The world build: written by TORIRSRC_BATCH3D_* and left alone until the
     * next build or clear -- never unloaded from, never compacted. A script's
     * loc is not in it (world_builder spawns runtime locs off the batch path).
     * GL3 used to keep the world build and every retained model in one arena,
     * and each loc a script added leaked its poses there and re-uploaded the
     * whole world (Ocellus phase 2, 2026-10-22). See TRSPK_WorldSlot.
     *
     * `build.world` is the one drawn, its GPU side
     * groups[TRSPK_VBO_GROUP_WORLD]. `build.stage` is the next one, prepared
     * beside it during a background rebuild (TORIRSRC_BATCH3D_STAGE_BEGIN ..
     * _SWAP), its GPU side stage_group; it and stage_group are allocated by
     * the first STAGE_BEGIN, so a client that only ever rebuilds blocking
     * never holds a second build. The swap exchanges the two slots and the
     * two groups. The records, the slots, the prefill's order and budget are
     * the shared core's (core/trspk_world_build.h); the bake, the buffers and
     * the upload are this file's. */
    struct TRSPK_WorldBuild build;
    struct GL3ModelGroup stage_group;
    /* When the builds are baked and sent, and when a pose of the drawn one
     * may be drawn: the policy every retained renderer shares
     * (core/trspk_bake.h); this lane supplies the mechanism (gl3_bake_*). */
    struct TRSPK_Bake bake;
    /* The record bake of the renderer drawing this frame (gl3_world_prefill
     * says which), for the scheduler's backend.bake. */
    void (*world_record_bake)(struct ToriPlatformSDL2_Renderer_GL3* renderer, struct TRSPK_WorldSlot* w, int r);
    /* THE ZONED WORLD (core/trspk_zone.h). The renderer's record bake into a
     * zone's scratch, at the record's zone-local position (os1 unless the
     * handle names its own: gl3_renderer_new, _NewOs241Tfa). The zones' GL
     * buffers, by the bake's buffer name less one (zone_buffer_free: the free
     * entries, a stack). Post-TFA OSRS: per zone RECORD, where its projector
     * run is in its zone's buffer (projector vertices from the buffer's
     * start). u_zone_origin: the world program's placement uniform, and the
     * value it holds now (zone_origin_set: known). */
    void (*zone_record_bake)(struct ToriPlatformSDL2_Renderer_GL3* renderer, uint32_t zone, int record,
        struct TRSPK_VBO* vbo, struct TRSPK_Triangles* triangles, uint32_t vertex_base);
    /* MODEL_LOAD in the handle's own vertex (gl3_model_load_os1, or Post-TFA
     * OSRS's): gl3_dispatch takes it through this, so a command that reaches
     * the handle outside its frame (ToriPlatformSDL2_Renderer_GL3_Execute, a
     * replay seek's held frame) bakes what its frame would have. */
    void (*model_load)(struct ToriPlatformSDL2_Renderer_GL3* renderer, struct ToriRS_RenderCommand* command);
    struct GL3ZoneBuffer* zone_buffers;
    uint32_t zone_buffer_count;
    uint32_t zone_buffer_cap;
    uint32_t* zone_buffer_free;
    uint32_t zone_buffer_free_count;
    struct GL3WorldProjector* zone_projectors;
    uint32_t zone_projector_cap;
    GLint u_zone_origin;
    int zone_origin_x;
    int zone_origin_z;
    bool zone_origin_set;

    /* ANIM_LOAD's tracks (core/trspk_world_build.h): a track's pose is baked
     * when a draw first asks for it (gl3_bake_track_pose). */
    struct TRSPK_AnimTracks anim_tracks;

    /* TORIRS_REBUILD_TIMING: where one frame's renderer time went, reported
     * (ToriPlatformSDL2_Renderer_GL3_TimingReport) for a frame that carried
     * world-build commands, the few after it, and any slow frame. Times are
     * SDL performance-counter ticks. */
    struct
    {
        bool on;
        int after_batch; /* frames still to report after a batch frame */
        uint64_t frame_ticks;
        uint64_t compact_ticks;
        uint64_t kind_ticks[64];
        uint32_t kind_n[64];
        uint64_t add_bake_ticks;
        uint32_t add_faces;
        uint64_t anim_scan_ticks;
        uint64_t anim_bake_ticks;
        uint32_t anim_poses;
        uint64_t swap_ticks;
        uint64_t record_ticks;
        uint64_t lazy_bake_ticks;
        uint32_t lazy_bakes;
        uint32_t lazy_faces;
        uint32_t world_hits;
        uint64_t upload_ticks[4];
        uint64_t upload_bytes[4];
        uint32_t upload_grew[4];
        uint64_t ibo_ticks;
        uint64_t draw_ticks;
        uint32_t ibo_indices;
    } dbg_timing;

    struct TRSPK_IBOChain* ibo_chain;
    struct TRSPK_IBO* ibo_staging;
    struct TRSPK_DrawRangeList* draw_ranges;

    GLuint program3d;
    GLint a_position;
    GLint a_color;
    GLint a_texcoord;
    GLint a_tex_id;
    GLint a_uv_mode;
    /* The Post-TFA PROJECTOR vertex's ten int16 (P less the corner, U, V)
     * as short4, short4, short2; -1 when the program has no such input. */
    GLint a_proj_a;
    GLint a_proj_b;
    GLint a_proj_c;
    GLint s_atlas;

    GLuint program2d;

    GLuint ubo;
    /* The world block's buffer: TRSPK_UboWorld, and a Post-TFA handle's slot
     * table after it. */
    uint32_t ubo_bytes;
    GLuint ebo;
    /* Mirror of the world uniform block, pushed per program bind on GLES2. */
    TRSPK_UboWorld ubo_cpu;
    GLint u_model_view;
    GLint u_projection;
    GLint u_clock;
    GLint u_atlas_dim;
    GLint u_atlas_slots;

    float view[16];
    float proj[16];
    struct ToriRS_RenderCommand_Begin3D cur_3d;
    bool has_3d;
    bool in3d;
    double frame_clock;

    struct TRSPK_Atlas sprite_atlas;
    GLuint sprite_atlas_texture;
    GLuint white_texture;
    /** Retained attached ToriRSChrome pane, uploaded only when its host asks. */
    GLuint chrome_texture;
    int chrome_texture_w;
    int chrome_texture_h;
    /* Dedicated GL textures for rotated+masked chrome (minimap, compass).
     * Soft3D reblits into the framebuffer every frame; we keep one texture per
     * (scene, mask, size) and rewrite it each draw so the two never alias. */
    struct GL3RotmaskDedicated rotmask_slots[GL3_ROTMASK_DEDICATED_CAP];
    GLuint rotmask_last_texture;
    /* Shared staging for the rotated-masked bake, so the minimap and compass
     * reuse one buffer instead of allocating a pixmap inside the frame. */
    struct TRSPK_RotmaskBake rotmask_bake;
    struct GL3SpriteSlot sprite_slots[TRSPK_GL3_SPRITE_CAP];
    /* Baked outline/shadow/flip/rotation variants, as UVs into THIS renderer's
     * sprite atlas. Per renderer, never process-wide: a renderer started again
     * (a live renderer switch) has a fresh atlas, and a UV cached from the old
     * one samples whatever tile now sits there -- or nothing. */
    struct GL3SpriteVariant sprite_variants[GL3_SPRITE_VARIANT_CAP];
    /* The sheet ran out on the sprite being drawn: no tile left in the
     * atlas, no free slot or no free variant (gl3_sprite_sheet_restart). */
    bool sprite_sheet_full;
    /* Started over in this 2D pass already: a second time would only evict
     * what the pass has drawn so far. */
    bool sprite_sheet_restarted;
    uint32_t sprite_sheet_restarts;
    struct GL3FontSlot font_slots[TRSPK_GL3_FONT_CAP];
    /* The client monitor's GPU strings, read once with the context current
     * (ToriPlatformSDL2_Renderer_GL3_MonitorInfo); "" until then. */
    char monitor_gpu[64];
    char monitor_version[64];
    GLuint quad_vao;
    GLuint quad_vbo;
    /** Next free vertex in `quad_vbo`, treated as a ring. Every 2D flush
     *  appends at this offset instead of rewriting offset 0, so the driver
     *  never has to synchronise a write against the draw that is still
     *  reading. Wraps by orphaning the whole buffer — see
     *  gl3_quad_ring_upload. */
    uint32_t quad_ring_head;
    GLint u2d_projection;
    GLint u2d_texture;
    GLint u2d_text_mode;
    GLint u2d_uv_clamp;
    GLint u2d_uv_bounds;
    bool in2d;
    float proj2d[16];
    struct GL3Batch2DState batch2d;
    int draw_scissor_x;
    int draw_scissor_y;
    int draw_scissor_w;
    int draw_scissor_h;
    bool sprite_atlas_texture_allocated;

    bool pick_enabled;
    int pick_mouse_x;
    int pick_mouse_y;
    struct ToriRS_PickHits pick_hits;

    /* Dynamic bakes kept by pose (render/trspk_pose_pool.h). Both world
     * paths bake a dynamic model in its own face order, so both use it. */
    struct TRSPK_PosePool pose_pool;
};

/* --- shared helpers, implemented in platform_sdl2_renderer_gl3.c ---------- */

/** Bind a group's vertex buffer and attribute pointers, based at
 *  `base_vertex`. On WebGL1 the base IS the attribute state (no VAOs, no
 *  glDrawElementsBaseVertex); on desktop GL it binds the group's VAO. */
void
gl3_bind_group_attribs(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* group,
    uint32_t base_vertex);

/** Grow the GPU element buffer to hold `index_count` indices. */
bool
gl3_ensure_gpu_ibo(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t index_count);


/* --- the pieces every GL3 renderer is built from ------------------------- *
 *
 * The painter and the depth pass (platform_sdl2_renderer_gl3.c), Sailing OSRS
 * (platform_sdl2_renderer_gl3_os235sailing.c) and Post-TFA OSRS
 * (platform_sdl2_renderer_gl3_os241tfa.c) each compose their own frame, world
 * pass and bake from these. None of them asks which renderer is running.
 */

#include <SDL_timer.h>

#define GL3_TICKS(r_) ((r_)->dbg_timing.on ? SDL_GetPerformanceCounter() : 0u)

/** A handle whose arenas and builds hold `format` vertices. */
struct ToriPlatformSDL2_Renderer_GL3*
gl3_renderer_new(
    int width,
    int height,
    enum TRSPK_VertexFormat format);

/** The context, atlas, world program (`vs_src`, `fs_src`) and buffers. */
bool
gl3_init(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    bool z_buffer,
    const char* vs_src,
    const char* fs_src);

/** One command as the painter and the depth pass take it. */
void
gl3_dispatch(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command);

/* The frame. */
struct GL3FrameState
{
    struct ClientScalePresent present;
    int output_gl_y;
    int full_drawable_w;
    int drawable_h;
    bool use_fbo;
    uint64_t t_frame;
    uint64_t t_render_start;
    uint64_t t_command;
};

void
gl3_frame_begin(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame,
    struct GL3FrameState* state);
void
gl3_frame_command_timed(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct GL3FrameState* state,
    const struct ToriRS_RenderCommand* command);
void
gl3_frame_present(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame,
    const struct GL3FrameState* state);
void
gl3_frame_finish(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    const struct GL3FrameState* state);

/* BEGIN_3D: viewport (out_rect = the world viewport, framebuffer pixels),
 * then the pass's depth clear, matrices, the pass's projection depth, then
 * finish with the program's depth mode (0 painter, 1 biased, 2 OSRS key). */
void
gl3_begin_3d_viewport(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command,
    int out_rect[4]);
void
gl3_begin_3d_matrices(struct ToriPlatformSDL2_Renderer_GL3* renderer);
void
gl3_begin_3d_finish(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    float depth_mode);

/* END_3D: upload, stage the opaque order, bind the program and the pass's
 * depth state, stage the pass's runs at staging + total_indices, draw the
 * opaque ranges, draw the runs, drawn; close in every case. */
struct GL3End3D
{
    uint32_t* staging;
    uint32_t total_indices;
    uint32_t upload_indices;
    uint64_t t_ibo;
    uint64_t t_draw;
};

bool
gl3_end_3d_upload(struct ToriPlatformSDL2_Renderer_GL3* renderer);
bool
gl3_end_3d_stage(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3End3D* pass);
void
gl3_bind_world_program(struct ToriPlatformSDL2_Renderer_GL3* renderer);
void
gl3_end_3d_draw_opaque(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3End3D* pass);
void
gl3_end_3d_drawn(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct GL3End3D* pass);
void
gl3_end_3d_close(struct ToriPlatformSDL2_Renderer_GL3* renderer);

/* DRAW_MODEL. */
bool
gl3_model_draw_begin(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command);
bool
gl3_model_cull_depth(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    bool* projected);
void
gl3_model_pose_ids(
    struct ToriRS_RenderCommand_Model const* mcmd,
    int* out_anim_index,
    int* out_pose_id);

/* The bake: a renderer's chain is its vertex writer over these steps. The os1
 * chain (painter, depth pass, Sailing OSRS) is gl3_model_vertices_os1,
 * gl3_model_load_os1 and gl3_world_prefill_os1. */
bool
gl3_bake_face(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct TRSPK_ToriDrawBakeFaceVerts* face,
    float* out_depth_bias);
uint32_t
gl3_arena_reserve(
    struct GL3ModelGroup* g,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    bool update_pose_table);
void
gl3_arena_commit(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t base,
    bool update_pose_table);
struct ToriDraw_Model*
gl3_track_pose_copy(
    struct ToriDraw_Model* source,
    struct ToriDraw_Animation* animation,
    int frame);
uint32_t
gl3_dynamic_reuse(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id,
    struct TRSPK_PoseKey* key,
    bool* keyed);
void
gl3_dynamic_keep(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriRS_RenderCommand_Model const* mcmd,
    const struct TRSPK_PoseKey* key,
    bool keyed,
    uint32_t vertex_base);
const struct TRSPK_AnimTrack*
gl3_static_track(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id);
void
gl3_lazy_bake_timed(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    uint64_t t0);
void
gl3_model_load_forget(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id);
/* The world build's pose for this draw, or NULL: the build does not describe
 * the element as it is now, or the pose is not baked and uploaded yet (the
 * bake scheduler holds it back; core/trspk_bake.h). Never bakes. */
const struct TRSPK_Batch32Entry*
gl3_world_pose_entry(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id);
void
gl3_world_record_count(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model);

/* --- Post-TFA OSRS (platform_sdl2_renderer_gl3_os241tfa.c) ---------------- */

/** A texture's atlas cell for the Post-TFA vertex word: its slot + 1, the
 *  slot reserved even while the texture is still loading (the slot table
 *  shows it once it lands), or 0 for an untextured face or a full atlas. */
uint32_t
gl3_texture_cell(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int tex_id);

/** The group whose buffer holds `w`'s build: the drawn one's or the stage's. */
struct GL3ModelGroup*
gl3_world_group_of(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct TRSPK_WorldSlot* w);

/** Where pose entry `entry_index` of the group's build keeps its projector
 *  faces (grown to hold it). */
struct GL3WorldProjector*
gl3_world_projector_slot(
    struct GL3ModelGroup* g,
    uint32_t entry_index);

/** A drawn world pose's projector faces, or NULL when it has none. */
const struct GL3WorldProjector*
gl3_world_projector_of(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct TRSPK_Batch32Entry* entry);

/** The vertex array a draw range or run of binding `group` binds:
 *  TRSPK_VBO_GROUP_WORLD_PROJECTOR is the world build's projector view, a
 *  zone binding its zone's buffer's. */
GLuint
gl3_group_vao(
    const struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t group);

/* ---- the zoned world (core/trspk_zone.h) ------------------------------------ */

/** Binding `binding`'s vertex array bound (unless it is `*bound_vao`
 *  already) and its vertices placed: u_zone_origin set to a zone's origin
 *  less the presented window's base, or zero for any other binding. The world
 *  program is current. */
void
gl3_bind_draw_binding(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t binding,
    GLuint* bound_vao);

/** `count` indices of binding `binding` onto the frame's IBO chain. */
void
gl3_ibo_push(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t binding,
    const uint32_t* indices,
    uint32_t count);

/** A static draw of (element, track, pose) from a presented zone, its model
 *  `face_count` faces: true with the zone's binding and the record's first
 *  vertex in the zone's buffer (and *out_record, the zone record); false when
 *  no zone holds it as it is drawn now (the other paths). Asked after
 *  trspk_bake_hold, which held it if its zone is not up. */
bool
gl3_zone_place(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    uint32_t* out_binding,
    uint32_t* out_vertex_base,
    int* out_record);

/** Where Post-TFA zone record `record` keeps its projector run (grown to
 *  hold it). */
struct GL3WorldProjector*
gl3_zone_projector_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record);

/** A drawn zone record's projector faces, or NULL when it has none. */
const struct GL3WorldProjector*
gl3_zone_projector_of(
    const struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record);

/* The os1 chain. */
bool
gl3_model_vertices_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id,
    uint32_t* out_group,
    uint32_t* out_vertex_base);
void
gl3_model_load_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command);
void
gl3_world_record_bake_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_WorldSlot* w,
    int r);
/* A zone's record in the os1 vertex, at its zone-local position, into the
 * zone's scratch (core/trspk_zone.h). */
void
gl3_zone_record_bake_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);
/* After the frame is drawn: the bake scheduler's step (core/trspk_bake.h)
 * with this renderer's record bake. */
void
gl3_world_prefill(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    const struct GL3FrameState* state,
    void (*bake)(struct ToriPlatformSDL2_Renderer_GL3* renderer, struct TRSPK_WorldSlot* w, int r));

#endif
