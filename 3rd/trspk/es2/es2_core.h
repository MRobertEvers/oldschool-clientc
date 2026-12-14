#ifndef TRSPK_ES2_CORE_H
#define TRSPK_ES2_CORE_H

/**
 * Shared surface between the GLES2 renderer's translation units.
 *
 *   platform_renderer_es2_core.c     the context, the programs, the
 *                                              world texture atlas, every
 *                                              retained CPU/GPU vertex buffer,
 *                                              the per-frame index stream and
 *                                              the command dispatch
 *   platform_renderer_es2_ui.c       the 2D stack: sprite atlas,
 *                                              fonts, rects, lines, polygons,
 *                                              rotated-masked chrome, widget
 *                                              models, the boot bar
 *   platform_renderer_es2_painter.c  the painter's-algorithm world
 *                                              ordering; no depth buffer
 *   platform_renderer_es2_zbuffer.c  the hardware depth ordering:
 *                                              a material pre-pass, array
 *                                              ranges for uniform poses, and
 *                                              a sorted blended pass
 *
 * The split and the contract are the D3D9 renderer's
 * (platform_win32_renderer_d3d9_core.h): TRSPK_Renderer_ES2_Init picks a world
 * implementation by creating (or not creating) the depth state, ::zbuffer is
 * that state and doubles as the selector, and the core calls es2_painter_*
 * or es2_zbuffer_* directly. The two world paths are peers; neither calls
 * the other.
 *
 * ## The GLES2 ceiling, and what each limit turned into
 *
 * This file and its .c files use OpenGL ES 2.0 core and NOTHING else -- no
 * extension is queried, let alone required. Concretely:
 *
 *   no 32-bit indices       every index is a uint16 and page-local. A vertex
 *                           buffer is addressed in 65,536-vertex PAGES; a
 *                           model never crosses one (the arena and Batch16
 *                           both guarantee it), and a draw's page is selected
 *                           by re-pointing the vertex attributes at the
 *                           page's byte offset. That is the same page model
 *                           D3D9 uses through BaseVertexIndex.
 *   no base-vertex draws    see above: the base IS the attribute pointer.
 *   no vertex array objects the attribute pointers are re-issued when the
 *                           (buffer, page) pair changes and not otherwise
 *                           (es2_bind_stream tracks the last one).
 *   no buffer mapping       streams go through glBufferData orphaning and
 *                           glBufferSubData at a ring head that never
 *                           overtakes what the GPU is still reading.
 *   no UNPACK_ROW_LENGTH    a sub-rectangle of a CPU atlas is packed into a
 *                           tight staging buffer before glTexSubImage2D.
 *   no sized formats        GL_RGBA / GL_LUMINANCE_ALPHA / GL_ALPHA with
 *                           GL_UNSIGNED_BYTE, internalformat == format.
 *   no BGRA anything        ToriDraw ARGB is swizzled to RGBA bytes at
 *                           upload, and the vertex colour is stored in RGBA
 *                           byte order at bake.
 *   no uniform blocks       a handful of plain uniforms per program.
 *   NPOT textures           allowed in core ES2 only with CLAMP_TO_EDGE and
 *                           no mipmaps, which is how every NPOT texture here
 *                           (fonts, the rotmask sources) is created.
 *
 * ## One atlas, one texture bind per pass
 *
 * Every world texture -- scrolling ones included -- lives in the single
 * 2048x2048 atlas. Which tile a face samples travels with the vertex
 * (TRSPK_VertexGLES2V16, 16 bytes), how it scrolls with the tile (the scroll
 * table), and the fragment shader wraps and clamps the
 * local coordinate into the tile per fragment. So the world pass binds the
 * atlas once, the index stream is never split by texture, and the draw loop
 * has exactly two reasons to issue a new draw call: a page change, and the
 * plain/cutout program boundary.
 */

#include "platform/client_scale.h"
#include "es2/trspk_es2.h"

#include "core/trspk_atlas.h"
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"
#include "core/trspk_batch16.h"
#include "core/trspk_ibo.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_element_mask.h"
#include "core/trspk_pose.h"
#include "core/trspk_world_watch.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "core/trspk_world_build.h"
#include "render/torirs_frame.h"
#include "render/torirs_polygon.h"
#include "render/trspk_toridraw.h"

#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_types.h"

#include <GLES2/gl2.h>


#include <stdbool.h>
#include <stdint.h>

/* The world atlas: 16x16 tiles of 128, 256 slots, slot 0 an opaque white
 * tile for untextured faces. 2048 is the floor every GLES2 device this lane
 * runs on reports for GL_MAX_TEXTURE_SIZE; Init refuses a device below it. */
#define ES2_ATLAS_DIM 2048u
#define ES2_ATLAS_COLS 16u
#define ES2_ATLAS_SLOTS 256u
/* One 16-bit index window. A slot never crosses a page boundary. */
#define ES2_VBO_PAGE 65536u
#define ES2_GPU_BUFFER_INIT 4096u
/*
 * Per-frame GPU streams are SETS of buffers, one per frame in flight, written
 * in rotation: a frame appends only into the buffer the GPU last read
 * ES2_FRAMES_IN_FLIGHT frames ago, so no glBufferSubData ever lands on a
 * buffer with a draw outstanding. That matters more than it sounds on the
 * driver this lane runs on: an update to a busy buffer is "ghosted" -- the
 * driver allocates a fresh store and copies -- and a ring that was appended
 * every frame measured as ~400 page faults a frame, a quarter of the CPU, all
 * of it inside the driver's memcpy. A rotated set never triggers it, and a
 * buffer's pages stay resident from one use to the next.
 */
#define ES2_FRAMES_IN_FLIGHT 4u
#define ES2_INDEX_STREAM_INIT_BYTES (512u * 1024u)
#define ES2_DYNAMIC_STREAM_INIT_BYTES (1024u * 1024u)
#define ES2_DRAW_ITEM_INIT 1024u
/* How often a rotmask slot re-hashes its source sprite for a content change:
 * every Nth frame, staggered per slot. A minimap refresh lands at most N
 * frames late, and the hash -- a full read of the sprite -- costs 1/N.
 * With TORIRS_GLES2_ROTMASK_GEN (the default) the hash is only a debug
 * cross-check of the generation counter; see es2_ui_rotmask_upload_source. */
#define ES2_ROTMASK_HASH_PERIOD 8u
#define ES2_UI_ATLAS_DIM 2048u
#define ES2_UI_SPRITE_CAP 2048
#define ES2_UI_VARIANT_CAP 2048u
#define ES2_UI_FONT_CAP 32
#define ES2_UI_BATCH_MAX_VERTS 32768u
/* The 2D stream's opening size; a frame's UI is many small flushes (or, with
 * TORIRS_GLES2_UI_DEFER, one upload of the whole pass). */
#define ES2_UI_STREAM_INIT_BYTES (256u * 1024u)
/* The deferred 2D pass: opening sizes of the CPU vertex and record arrays. */
#define ES2_UI_PASS_INIT_VERTICES 8192u
#define ES2_UI_PASS_INIT_RECORDS 64u
#define ES2_UI_ROTMASK_INIT_CAP 8u
#define ES2_WIDGET_MODEL_NEAR 50.0f
#define ES2_WORLD_NEAR 50.0f
#define ES2_WORLD_FAR 32768.0f

#define ES2_WIDGET_CONFIG_ATLAS (-1)
#define ES2_WIDGET_CONFIG_NONE (-2)
#define ES2_WIDGET_CONFIG_SKIP (-3)

/* Vertex stream bindings: the two arena groups, Batch16's page buffer, and
 * the painter path's per-frame ordered stream. */
#define ES2_STATIC_PAGE_BINDING TRSPK_VBO_GROUP_COUNT
#define ES2_FRAME_STREAM_BINDING (TRSPK_VBO_GROUP_COUNT + 1u)
/*
 * THE ZONED WORLD (core/trspk_zone.h): zone slot z's own buffer is binding
 * ES2_ZONE_BINDING + z. It is addressed as the world build's pages were: in
 * ES2_VBO_PAGE-vertex pages, the attributes pointed at the page's first vertex
 * (es2_bind_stream's page_base, here a vertex of the ZONE's buffer) and the
 * indices U16 and page-local. A record never crosses a page of its zone: the
 * zone's scratch places each one inside a page (trspk_vbo_place), and the
 * upload lays the scratch into the buffer vertex for vertex. The draw adds the
 * zone's origin to every vertex (ES2_ATTRIB_ZONE_ORIGIN). A zone binding is a
 * world binding (es2_binding_is_world): drawn and counted as the world.
 */
#define ES2_ZONE_BINDING (TRSPK_VBO_GROUP_COUNT + 2u)
#define ES2_BINDING_COUNT (ES2_ZONE_BINDING + TRSPK_ZONE_CAP)

static inline bool
es2_binding_is_zone(uint32_t binding)
{
    return binding >= ES2_ZONE_BINDING && binding < ES2_BINDING_COUNT;
}

/* The static world's: the world build's page buffer or a zone's buffer. */
static inline bool
es2_binding_is_world(uint32_t binding)
{
    return binding == ES2_STATIC_PAGE_BINDING || es2_binding_is_zone(binding);
}
/* The painter path's frame stream: a ~40k-vertex world at 16 bytes. */
#define ES2_FRAME_STREAM_INIT_BYTES (49152u * 16u)
/* A batch pose locates its Batch16 ENTRY: the batch slot and the entry's
 * index in it, from which the chunk, the vertex base and the GPU page all
 * follow. */
#define ES2_BATCH_POSE_FLAG 0x80000000u
#define ES2_BATCH_POSE_SLOT_SHIFT 24u
#define ES2_BATCH_POSE_SLOT_MASK 0x7fu
#define ES2_BATCH_POSE_ENTRY_MASK 0xffffffu
#define ES2_BATCH_PAGE_LIMIT 32768u

/* Attribute locations, the same in every program. */
#define ES2_ATTRIB_POSITION 0u
#define ES2_ATTRIB_TEXCOORD 1u
#define ES2_ATTRIB_COLOR 2u
#define ES2_ATTRIB_TEXINFO 3u
#define ES2_ATTRIB_MASK_TEXCOORD 3u
/* The ZONED WORLD's placement (core/trspk_zone.h): a zone's origin less the
 * presented window's base, added to every vertex of the world programs
 * (es2_shaders.h, a_zone_origin). Never enabled as an array: a constant
 * attribute (context state, glVertexAttrib4f) that es2_bind_stream sets for
 * the binding it points the world attributes at -- the zone's origin for a
 * zone's buffer, zero for every other one. ES 2.0 guarantees 8 attributes. */
#define ES2_ATTRIB_ZONE_ORIGIN 4u

/*
 * The frame's draw sequence.
 *
 * One ordered list of draws, built by whichever world path is active and
 * issued once at the end of the pass. Two kinds of item share it:
 *
 *   indexed   a run of U16 page-local indices into one (binding, page); the
 *             indices are appended to one staging array and go to the GPU in
 *             a single ring upload;
 *   array     a contiguous run of vertices in a binding, drawn with
 *             glDrawArrays -- no indices at all. A dynamic model baked in its
 *             sorted face order is one of these; on the depth path so is every
 *             uniform opaque pose.
 *
 * Consecutive compatible items merge as they are pushed: two indexed items on
 * the same page and program become one draw, two array items that abut become
 * one draw. So the number of glDrawElements/glDrawArrays a frame issues is the
 * number of times the stream, the page or the program genuinely changed.
 */
struct ES2DrawItem
{
    uint32_t binding;
    /** Indexed: the page's first vertex. Array: unused (0). */
    uint32_t page_base;
    /** Indexed: offset into the staged indices. Array: the first vertex. */
    uint32_t first;
    uint32_t count;
    uint8_t indexed;
    uint8_t cutout;
    /** Depth path only: drawn with blending on and depth writes off. */
    uint8_t blended;
};

/* The per-triangle config word (TRSPK_Triangles): the texture id the face was
 * baked against, or -1 for an untextured face. Kept so a texture that arrives
 * AFTER its faces were baked and turns out to scroll can find them again and
 * patch their anim bytes (es2_refresh_texture_animation). */
#define ES2_TRIANGLE_UNTEXTURED (-1)

/** A framebuffer-space rectangle: GL origin, y up. */
struct ES2Rect
{
    int x;
    int y;
    int width;
    int height;
};

/* A clip in LOGICAL pixels, half-open. Axis-aligned UI quads are clipped
 * against it on the CPU (es2_ui_append_quad_clipped), so no glScissor call
 * -- and no batch break -- stands between two quads with different clips. */
struct ES2Clip
{
    int x0;
    int y0;
    int x1;
    int y1;
};

/** One per-frame GPU stream: ES2_FRAMES_IN_FLIGHT buffers used in rotation,
 *  each appended from offset zero during its frame. */
struct ES2StreamSet
{
    GLuint buffers[ES2_FRAMES_IN_FLIGHT];
    uint32_t capacities[ES2_FRAMES_IN_FLIGHT];
    /** Bytes appended into this frame's buffer so far. */
    uint32_t head;
};

/** The 2D stream vertex. 24 bytes: (x, y, w), (u, v), RGBA bytes. */
/*
 * The UI vertex. `sel` picks what the fragment multiplies the colour by --
 * 0 the sprite atlas on unit 0, 1 the batch's own texture on unit 1 (a font,
 * a widget's texture), 2 nothing (a flat fill) -- so sprites, text and fills
 * share one draw instead of breaking the batch at every texture change.
 */
struct ES2VertexUI
{
    float x;
    float y;
    float w;
    float u;
    float v;
    uint32_t rgba;
    float sel;
};

/** The rotmask vertex: the UI vertex plus the axis-aligned mask coordinate. */
struct ES2VertexRotmask
{
    float x;
    float y;
    float w;
    float u;
    float v;
    uint32_t rgba;
    float mask_u;
    float mask_v;
};

struct ES2Program
{
    GLuint id;
    GLint u_matrix;
    GLint u_clock;
    /* The world programs' scroll table (es2_shaders.h, u_tile_anim), and
     * the table's serial this program last received: uniform values are
     * program state, so it is sent again only when the table changed. */
    GLint u_tile_anim;
    uint32_t tile_anim_pushed;
    GLint u_texture;
    GLint u_mask;
    GLint u_mask_invert;
};

/*
 * One scene sprite id's place in the UI atlas. `tiles` is kept across an
 * invalidate so a sprite REPLACED over a live id (the title flames, every
 * 35 ms) overwrites its own tile instead of consuming a fresh one until the
 * append-only packer is exhausted.
 */
struct ES2UISpriteTile
{
    uint32_t x;
    uint32_t y;
    uint32_t w; /* padded, as inserted */
    uint32_t h;
    uint8_t valid;
};

struct ES2UISpriteSlot
{
    int scene_id;
    int count;
    float* uvs;
    uint8_t* loaded;
    struct ES2UISpriteTile* tiles;
};

struct ES2UISpriteVariant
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

struct ES2UIFontSlot
{
    int font_id;
    struct ToriDraw_Font* font;
    GLuint texture;
    int texture_width;
    int texture_height;
    float glyph_uv[TORIDRAW_FONT_GLYPH_COUNT * 4];
    bool baked;
};

struct ES2UIRotmaskSlot
{
    int scene_id;
    int atlas_index;
    int mask_scene_id;
    int mask_atlas_index;
    int width;
    int height;
    int source_width;
    int source_height;
    GLuint source_texture;
    GLuint mask_texture;
    /* Content hash of the sprite the texture was last uploaded from; a frame
     * whose sprite pixels are byte-identical skips the upload entirely. */
    uint32_t source_hash;
    uint32_t mask_hash;
    bool source_hash_valid;
    bool mask_hash_valid;
    /* TORIRS_GLES2_ROTMASK_GEN: the rotmask source generation
     * (es2_rotmask_source_generation) each texture was uploaded at; 0 =
     * never. A slot re-uploads when the producer has bumped it since. */
    uint32_t source_generation;
    uint32_t mask_generation;
    bool used;
};

/* The vertex layouts a 2D draw record can name (ES2UIDrawRecord.layout). */
#define ES2_UI_RECORD_LAYOUT_UI 0u
#define ES2_UI_RECORD_LAYOUT_ROTMASK 1u
/* A widget model's triangles: the UI vertex layout over the WORLD atlas. */
#define ES2_UI_RECORD_LAYOUT_WIDGET 2u

/*
 * One deferred 2D draw (TORIRS_GLES2_UI_DEFER). The pass appends every
 * vertex into one CPU array and records each batch as a RANGE of it plus the
 * state the draw needs; es2_ui_submit uploads the array once, binds the
 * attributes once, and issues glDrawArrays(first, count) per record. The
 * state that GL applies at draw-issue time -- scissor, the two texture units,
 * the program -- is captured here because with deferral the record time and
 * the issue time are no longer the same moment.
 */
struct ES2UIDrawRecord
{
    /** UI layout: first vertex in the pass array. Rotmask layout: first
     *  vertex in the pass's rotmask side array. */
    uint32_t first;
    uint32_t count;
    /** Unit 0 (the sprite atlas, the world atlas for a widget model, or the
     *  rotmask source) and unit 1 (a font, or the rotmask stencil). 0 means
     *  the white texture. */
    GLuint texture0;
    GLuint texture1;
    uint8_t layout;
    uint8_t scissor_enabled;
    /** The record samples the UI sprite atlas: it must be uploaded before
     *  the first deferred draw. */
    uint8_t uses_sprite_atlas;
    /** Rotmask only: the u_mask_invert uniform. */
    float mask_invert;
    struct ES2Rect scissor;
};

struct ES2UIBatch
{
    struct ES2VertexUI* vertices;
    uint32_t vertex_count;
    /** Deferred pass: the index in renderer->ui_pass_vertices where this
     *  batch's vertices start (its vertices are appended straight into the
     *  pass array, so `vertices` is unused there). */
    uint32_t first;
    /* Unit 1's texture for the whole batch (0 until a quad names one); unit
     * 0 is always the sprite atlas. A quad naming a different unit-1 texture
     * is the one texture change that still ends a batch. */
    GLuint texture1;
    bool uses_sprite_atlas;
    bool scissor_enabled;
    struct ES2Rect scissor;
};

/*
 * One SIDE of the world build: the drawn build's or the stage's
 * (core/trspk_world_build.h). There are exactly two, and they change roles at
 * a swap (TRSPK_Renderer_ES2::world_side) rather than contents, so a batch
 * pose that names a side stays true across it.
 *
 *   cpu        the side's Batch16 pages: the core slot's (TRSPK_WorldSlot::
 *              pages), re-pointed whenever the core makes or swaps one
 *              (es2_world_sides_sync)
 *   page_ids   by chunk: the side's page (struct ES2StaticPageRef). A side
 *              keeps its pages across builds, so a build's GPU home is fixed
 *              before it bakes and a swap moves no bytes.
 *   pages_claimed  chunks with a page
 *   active     the drawn side, while its build is drawable
 *
 * The GPU side is the bake module's pool (core/trspk_bake.h, THE GPU POOL):
 * each build's arenas, ES2_ARENA_PAGES chunks a buffer, chunk c at vertex
 * c << TRSPK_PAGE_SHIFT of its build. Never a buffer shared by both builds:
 * an upload into a buffer a draw in flight reads makes the driver copy or
 * wait on the WHOLE buffer (measured on ANGLE: 40-70 ms staging frames), and
 * the stage's arenas are never drawn from while it is the stage.
 */
struct ES2StaticBatch
{
    struct TRSPK_Batch16* cpu;
    uint32_t* page_ids;
    uint32_t page_id_capacity;
    uint32_t pages_claimed;
    bool active;
};

/*
 * One Batch16 chunk's place in the static page buffer.
 *
 * A page is ES2_VBO_PAGE vertices at `gpu_offset` = chunk * ES2_VBO_PAGE in
 * its build's vertex space (the pool's arenas: ES2StaticBatch), the D3D9 renderer's layout. Pages used to be packed densely by a bump
 * allocator, so that the painter could index a small world inside one 64K
 * window; both paths re-point the attributes per chunk now (the painter
 * indexes it in sorted order, the depth path in buckets), and neither keeps
 * a chunk's CPU copy once it is up. Fixed pages are what let a
 * build be uploaded a slice at a time while it is baked -- a chunk's home is
 * known before its size is -- and let two builds live in the buffer at once.
 */
struct ES2StaticPageRef
{
    uint32_t batch_slot;
    uint32_t chunk_index;
    uint32_t gpu_offset;
    bool valid;
};

/* The static page buffer starts at four pages and doubles. */
/* Chunks of a world build in one GPU buffer (TRSPK_BakeCaps::arena_pages):
 * 8 is 14.7 MB at 28 B a vertex. A stage takes its arenas one a frame step,
 * so this is also how fast a staged scene can go up (Civitas, 149 chunks: 19
 * steps, about the frames its bake takes); a scene's one buffer used to be
 * made in one call (275 MB for Civitas, the frame it was made in 50-70 ms). */
#define ES2_ARENA_PAGES 8u

struct ES2ModelGroup
{
    struct TRSPK_VBO* vbo_cpu;
    GLuint vbo_gpu;
    uint32_t gpu_capacity;
    /* A per-frame group lives in the dynamic stream set: vbo_gpu is this
     * frame's buffer and its vertices start at gpu_base_vertex, so every draw
     * into the group is offset by it. Zero for a retained group, whose buffer
     * holds exactly its arena. */
    uint32_t gpu_base_vertex;
    struct TRSPK_ModelArena* arena;
    struct TRSPK_Triangles triangles;
    bool reset_each_frame;
};

struct ES2ZBufferWorld;

/*
 * One model's CPU stage -- what es2_draw_model computes between receiving
 * a DRAW_MODEL command and emitting its faces: the animation pose, the cull
 * verdict, the projection, the pick test against the armed mouse point, and
 * the face sort. Everything in it is a pure function of the command, the
 * scene and the pass camera, and none of it touches GL, which is why it can
 * be computed somewhere other than the draw -- on the second core, one
 * command ahead (platform_androidarmv7_renderer_opengles2_dualcore.c).
 */
struct ES2ModelStage
{
    /** TORIDRAW_CULL_VISIBLE, or the reason the model was rejected. */
    int cull;
    /** The pick test's answer, for the mouse point armed by TRSPK_Renderer_ES2_SetPick.
     *  Meaningful only when the pick was enabled and the command pickable. */
    bool pick_hit;
    /** Whether face_order / sorted_face_count hold a sort. The painter path
     *  requires one for every visible model; the depth path sorts only a
     *  model with blended faces. */
    bool sorted;
    int sorted_face_count;
    /** The sorted faces, valid until the source is asked again. */
    const int* face_order;
    /** scene->projected_vertex.z after the projection. */
    int projected_depth;
};

/**
 * Where es2_draw_model gets a model's stage from when it does not compute
 * it itself. NULL on the renderer means "compute it here", which is the
 * ordinary --gles2 lane; the dual-core lane installs one for the duration
 * of its frame.
 *
 * `take` is called for EVERY DRAW_MODEL command the renderer dispatches, in
 * dispatch order, before the draw does anything else with the command -- so
 * a source that computes ahead can pair its results with the asks by count
 * alone. It returns false when it has nothing for this command, and the draw
 * computes the stage itself; a source may do that for the tail of a frame
 * (its storage ran out) and the draw must be indifferent.
 *
 * `begin_3d` is called from es2_begin_3d once the pass camera is set,
 * after every scene event of the frame has been dispatched: the first point
 * at which a producer may safely start reading models for this frame.
 */
struct ES2ModelStageSource
{
    void* user;
    bool (*take)(
        void* user,
        const struct ToriRS_RenderCommand_Model* command,
        struct ES2ModelStage* out);
    void (*begin_3d)(void* user, const struct ToriRS_RenderCommand_Begin3D* command);
};

/*
 * What one frame drew, by kind -- every live draw site counts here once per
 * draw call. The evidence the black-world watch prints when it trips
 * (es2_frame_census_end, core/trspk_world_watch.h), and with
 * TORIRS_REBUILD_TIMING the sum of each ES2_CENSUS_FRAMES frames on one line.
 */
struct ES2FrameCensus
{
    uint32_t world;       /* draws of the drawn world build (its arenas' pages) */
    uint32_t actor;       /* the frame stream: actors, arena poses gathered */
    uint32_t arena;       /* the retained groups' buffers */
    uint32_t bind_fail;   /* draw items dropped: their buffer was not there */
    uint32_t ui;          /* interface records */
    uint32_t ui_skipped;  /* interface records dropped: the sprite sheet did not upload */
    uint32_t rotmask;     /* minimap / compass */
    uint32_t composite;   /* the interface layer onto the frame */
    uint32_t present;     /* the offscreen target onto the drawable */
    uint32_t hold;        /* the held world picture drawn (or the viewport cleared for it) */
    uint32_t passes_3d;
    uint32_t passes_2d;
    uint32_t refused_2d;  /* BEGIN_2D with no interface stack to draw it */
    uint32_t atlas_fail;  /* world passes ended early: the texture atlas did not upload */
    uint32_t upload_fail; /* world passes ended early: the world's upload failed */
};
#define ES2_CENSUS_FRAMES 600u
#define ES2_CENSUS_FMT                                                                          \
    "world=%u actor=%u arena=%u bind_fail=%u ui=%u ui_skipped=%u rotmask=%u composite=%u "    \
    "present=%u hold=%u passes_3d=%u passes_2d=%u refused_2d=%u atlas_fail=%u upload_fail=%u"
#define ES2_CENSUS_ARGS(c)                                                                      \
    (c)->world, (c)->actor, (c)->arena, (c)->bind_fail, (c)->ui, (c)->ui_skipped, (c)->rotmask, \
        (c)->composite, (c)->present, (c)->hold, (c)->passes_3d, (c)->passes_2d,              \
        (c)->refused_2d, (c)->atlas_fail, (c)->upload_fail

struct TRSPK_Renderer_ES2
{
    /* What the lane that built this calls it, for every log line the core
     * writes. @see TRSPK_Renderer_ES2_New. */
    char const* name;
    struct ToriDraw_Scene* scene;
    /* Projection + face sort; the GPU table has no software raster stage. */
    const struct ToriDraw_Kernel* kernel;
    /** Supplies each model's stage instead of es2_draw_model computing it;
     *  NULL (the default) computes here. See ES2ModelStageSource. */
    const struct ES2ModelStageSource* model_stage_source;
    /** Depth-path models a stage source left unsorted that the material
     *  table then said were blended: projected again on this thread and
     *  sorted. A count for the dual-core lane's debug line; should stay ~0. */
    uint32_t stage_reprojected_models;
    ToriPlatform_GLWindow* window;
    ToriPlatform_GLContext gl_context;

    /* The depth renderer's private state, and the mode selector: non-NULL
     * means the es2_zbuffer_* implementation owns the world path. */
    struct ES2ZBufferWorld* zbuffer;

    /* TORIRS_GLES2_DEBUG=1: the 300-frame counters printed from es2_end_3d
     * and the debug-only glGetError checks. Read once at creation; the
     * getenv used to sit in the per-frame path. */
    bool debug;
    /*
     * The performance levers, each read once from the environment at
     * creation (TRSPK_Renderer_ES2_New): NAME=0 selects the previous behaviour,
     * anything else (or unset) the new one. They exist so the two arms can
     * be A/B'd on the device with one binary; the control arms are not
     * deprecated code, they are the reference the new arms are judged
     * against.
     */

    int width;
    int height;
    int drawable_width;
    int drawable_height;
    /* Where frame pixels go inside the current target, GL origin: the
     * output rect when drawing direct, the whole buffer when offscreen. */
    int letterbox_x;
    int letterbox_y;
    /* letterbox_y with a top-left origin, for the maths that maps canvas rows
     * down the target and flips once at the end (scissors, world viewport). */
    int letterbox_top;
    int letterbox_width;
    int letterbox_height;
    /* --- client scaling (platform/client_scale.h) ----------------------- */
    struct ClientScaleSettings client_scale;
    /* The frame's rect on the drawable, GL origin (bottom-left). */
    int output_x;
    int output_y;
    int output_width;
    int output_height;
    /* The buffer this frame draws into: the drawable, or scale_fbo. */
    int target_width;
    int target_height;
    /* The render size differs from the output size: the frame is drawn into
     * scale_fbo and sampled onto the output rect at frame end. */
    bool target_offscreen;
    GLuint scale_fbo;
    GLuint scale_texture;
    GLuint scale_depth; /* 0 on the painter lane */
    int scale_fbo_width;
    int scale_fbo_height;
    GLint scale_texture_filter;
    /* Six UI-layout vertices covering clip space, and the program that
     * samples scale_texture through them. */
    GLuint present_vbo;
    struct ES2Program program_present;
    /* The held world picture (TORIRSRC_WORLD_HOLD): the world viewport's
     * pixels copied after a world pass (glCopyTexSubImage2D; ES 2.0 has no
     * blit), drawn back through program_present. An RGB texture: a copy may
     * not add components the framebuffer lacks. */
    struct
    {
        GLuint texture;
        int w;
        int h;
        bool valid;
    } world_hold;
    /* All Settings' interface scaling mode: 0 nearest, 1 linear, 2 bicubic.
     * @see es2_ui_layer_wanted. */
    int interface_scale_mode;
    /*
     * The interface layer. With a Linear or Bicubic interface filter and an
     * interface drawn at a size other than its layout size, each 2D segment
     * draws 1:1 into this layout-sized, premultiplied-alpha target and END_2D
     * filters the finished picture onto the output rect once
     * (es2_ui_layer_composite). Filtering every sprite and glyph on its own
     * instead bled neighbouring atlas cells into each other, showed every tile
     * boundary as a seam, and was never bicubic at all. Interface art itself
     * is always sampled nearest.
     *
     * While the layer is open the letterbox and target fields below describe
     * the layer (origin 0, layout size), so every scissor and viewport the 2D
     * stack computes lands 1:1 in it; the saved_* fields hold the frame's own
     * values until the composite restores them.
     */
    GLuint ui_layer_fbo;
    GLuint ui_layer_texture;
    int ui_layer_width;
    int ui_layer_height;
    bool ui_layer_open;
    GLuint ui_layer_saved_fbo;
    int ui_layer_saved_letterbox_x;
    int ui_layer_saved_letterbox_y;
    int ui_layer_saved_letterbox_top;
    int ui_layer_saved_letterbox_width;
    int ui_layer_saved_letterbox_height;
    int ui_layer_saved_target_width;
    int ui_layer_saved_target_height;
    struct ES2Program program_ui_composite;
    GLint ui_composite_u_size;
    GLint ui_composite_u_filter;

    /* --- programs and cached GL state ----------------------------------- */
    struct ES2Program program_world_plain;
    struct ES2Program program_world_cutout;
    struct ES2Program program_world_fast_plain;
    struct ES2Program program_world_fast_cutout;
    struct ES2Program program_ui;
    struct ES2Program program_rotmask;
    const struct ES2Program* current_program;
    GLuint bound_texture0;
    GLuint bound_texture1;
    GLuint bound_array_buffer;
    /* The vertex stream the attributes currently point into: which buffer,
     * which page, and whether it is the world layout or the UI one. */
    GLuint stream_buffer;
    uint32_t stream_byte_offset;
    int stream_layout;
    bool blend_on;
    bool depth_test_on;
    bool depth_write_on;
    bool cull_on;
    bool scissor_on;
    struct ES2Rect scissor_rect;

    /* --- world textures ------------------------------------------------- */
    struct TRSPK_Atlas atlas;
    GLuint atlas_texture;
    bool atlas_texture_allocated;
    int tex_slot_of_id[TORIDRAW_TEXTURE_ID_CAPACITY];
    uint8_t tex_resident[ES2_ATLAS_SLOTS];
    /* THE SCROLL TABLE: each atlas tile's scroll bytes, as anim_u + 256 *
     * anim_v, which a float holds exactly. A world vertex carries only its
     * tile, and the world vertex shader reads the tile's entry
     * (es2_shaders.h; tile 0, the white one, is never set: still), so a texture that lands after its faces were baked
     * changes this table, never a baked vertex: nothing walks the bakes to
     * patch them, and nothing needs them on the CPU to do it. `serial`
     * counts changes (es2_use_world_program sends the table on one). */
    float tile_anim[ES2_ATLAS_SLOTS];
    uint32_t tile_anim_serial;
    uint32_t tex_slot_next;
    /* Tightly packed rows for a sub-rectangle upload (no UNPACK_ROW_LENGTH). */
    uint8_t* upload_stage;
    size_t upload_stage_capacity;

    /* --- retained geometry ---------------------------------------------- */
    struct ES2ModelGroup groups[TRSPK_VBO_GROUP_COUNT];
    /* Which buffer of every stream set this frame writes. */
    uint32_t frame_slot;
    struct ES2StreamSet index_stream;
    struct ES2StreamSet dynamic_stream;
    struct ES2StreamSet frame_stream;
    struct ES2StreamSet ui_stream;
    /* This frame's index buffer and the frame's staged indices. */
    GLuint ibo;
    uint16_t* ibo_staging;
    uint32_t ibo_staging_count;
    uint32_t ibo_staging_capacity;
    /* The draw sequence. */
    struct ES2DrawItem* draw_items;
    uint32_t draw_item_count;
    uint32_t draw_item_capacity;
    /*
     * The painter path's frame stream.
     *
     * Painter order interleaves terrain, locs and actors tile by tile, which
     * under 16-bit page-local indexing is a page switch -- an attribute
     * re-point and a new draw call -- several hundred times a frame, and on
     * this class of GPU driver a draw call costs more than the geometry it
     * draws. So the painter path does not index at all: each model's SORTED
     * faces are copied out of its retained CPU bake (or, for an actor, baked
     * straight in) into one ordered vertex stream, the stream goes up once
     * through a ring, and the world is a single glDrawArrays. A frame's
     * world is ~40k vertices, about a megabyte -- a memcpy, not a cost.
     */
    GLuint frame_stream_vbo;
    uint32_t frame_stream_gpu_base;
    struct TRSPK_VBO* frame_stream_cpu;
    struct TRSPK_Triangles frame_stream_triangles;
    uint32_t frame_stream_count;
    /* TORIRS_GLES2_DEBUG=1: what the painter did, summed over 300 frames and
     * printed from es2_end_3d -- the numbers a CPU profile cannot give. */
    uint32_t painter_stat_frames;
    uint32_t painter_stat_faces_indexed;
    uint32_t painter_stat_faces_gathered;
    uint32_t painter_stat_faces_actor;
    uint32_t painter_stat_draws;
    /* The face sort's workload: models by bake size (2 faces = a terrain
     * tile, then <=16, <=64, <=256, larger), faces handed to the sort, and
     * faces that came out of it. The numbers that say where the sort's time
     * goes -- fixed per-model cost or per-face work. */
    uint32_t painter_stat_sort_models[5];
    uint32_t painter_stat_sort_faces_in;
    uint32_t painter_stat_sort_faces_out;
    /* The UI's draw calls and why each batch ended: a state change the
     * batch could not absorb (texture, atlas, scissor), the vertex cap, or a
     * flush a draw path asked for outright (the difference between draws
     * and the reasons counted). The driver's per-draw cost is the number
     * these decide. */
    uint32_t ui_stat_draws_batch;
    uint32_t ui_stat_draws_rotmask;
    uint32_t ui_stat_draws_widget;
    uint32_t ui_stat_break_texture;
    uint32_t ui_stat_break_atlas;
    uint32_t ui_stat_break_scissor;
    uint32_t ui_stat_break_overflow;
    uint32_t ui_stat_upload_bytes;
    struct TRSPK_PoseTable poses;
    /* The drawn build's poses (ES2_BATCH_POSE_FLAG | side | entry), and the
     * stage's, filled as each pose is baked; they change places at a swap. */
    struct TRSPK_PoseTable batch_poses;
    struct TRSPK_PoseTable stage_batch_poses;

    /*
     * The world build (core/trspk_world_build.h, paged): a BATCH3D add is a
     * record, baked after a frame by the bake scheduler (es2_world_prefill,
     * core/trspk_bake.h), never inside a draw; a background rebuild stages the next
     * build beside the drawn one and swaps the two. `world_side` says which
     * of the two static_batches is the drawn build's.
     */
    struct TRSPK_WorldBuild build;
    uint32_t world_side;
    /* When the builds are baked and sent, and when a pose of the drawn one
     * may be drawn: the policy every retained renderer shares
     * (core/trspk_bake.h); this lane supplies the mechanism (es2_bake_*). */
    struct TRSPK_Bake bake;
    /* The path drawing this frame (es2_world_prefill says): its record bake. */
    void (*world_record_bake)(struct TRSPK_Renderer_ES2* renderer, struct TRSPK_WorldSlot* slot, int record);
    /* THE ZONED WORLD (core/trspk_zone.h): the world path's record bake into
     * a zone's scratch, and its forgetting of what it keyed by a zone's
     * records (the depth path's materials; NULL for none), set by the
     * composing renderer at its Init (es2_zone_set_bake). zone_origin_*:
     * what the constant ES2_ATTRIB_ZONE_ORIGIN holds now (zone_origin_set:
     * known; es2_state_reset forgets it). */
    void (*zone_record_bake)(struct TRSPK_Renderer_ES2* renderer, uint32_t zone, int record,
        struct TRSPK_VBO* vbo, struct TRSPK_Triangles* triangles, uint32_t vertex_base);
    void (*zone_dropped)(struct TRSPK_Renderer_ES2* renderer, uint32_t zone);
    int zone_origin_x;
    int zone_origin_z;
    bool zone_origin_set;
    /* ANIM_LOAD's announced tracks: each pose is baked when a draw first
     * asks for it (es2_bake_track_pose). */
    struct TRSPK_AnimTracks anim_tracks;
    /* The static-primary table was built while the drawn build was still
     * baking; rebuilt once it is whole. */
    bool static_primary_partial;
    /* TORIRS_REBUILD_TIMING: the build's begin / end / stage / swap lines. */
    bool rebuild_log;
    /* TORIRS_LOW_MEMORY: one build's storage resident, never two -- no stage
     * prebake, and the retired build's GPU buffer is deleted at the swap. */
    bool low_memory;
    bool stage_prepared_said;
    uint32_t stage_prefill_frames;
    /* Poses of announced tracks baked on a draw's demand, since boot: the
     * swap line's word that animated locs are being drawn (and animate --
     * each new frame of a track is one more). */
    uint64_t track_poses_baked;

    /* Batch16 is retained build-time storage. Its logical pages live in its
     * side's GL buffer, sized in whole pages; a pose encodes a side and an
     * entry, and the entry's chunk names the page. */
    struct ES2StaticBatch* static_batches;
    uint32_t static_batch_count;
    struct ES2StaticPageRef* static_pages;
    uint32_t static_page_count;
    uint32_t static_page_capacity;
    /* The drawn build has bakes its buffer does not have yet. */
    bool static_batch_upload_pending;
    /* The GPU refused the pool's last buffer (es2_bake_buffer_create): an
     * upload that could not have its arena failed, rather than waited. */
    bool pool_create_failed;

    /* Reused scratch makes each model one U16-chain append. */
    uint16_t* model_indices;
    uint32_t model_index_capacity;

    float view[16];
    float projection[16];
    float model_view_projection[16];
    struct ToriRS_RenderCommand_Begin3D current_3d;
    struct ES2Rect world_viewport;
    bool has_3d;
    bool in3d;
    /* This frame's draws (es2_frame_census_end), the window's, and the two
     * watches: a whole world drawing nothing, and a frame drawing nothing. */
    struct ES2FrameCensus census;
    struct ES2FrameCensus census_sum;
    uint32_t census_frames;
    struct TRSPK_WorldWatch world_watch;
    struct TRSPK_WorldWatch frame_watch;
    double frame_clock;

    /* --- the 2D stack --------------------------------------------------- */
    bool in2d;
    float projection_2d[16];
    struct TRSPK_Atlas ui_sprite_atlas;
    GLuint ui_sprite_atlas_texture;
    /* The client monitor's GPU strings, read once with the context current
     * (TRSPK_Renderer_ES2_MonitorInfo); "" until then. */
    char monitor_gpu[64];
    char monitor_version[64];
    bool ui_sprite_atlas_allocated;
    struct ES2UISpriteSlot ui_sprite_slots[ES2_UI_SPRITE_CAP];
    struct ES2UISpriteVariant ui_variants[ES2_UI_VARIANT_CAP];
    /* The sheet above ran out on the sprite being drawn: no tile left in
     * the atlas, no free slot or no free variant (es2_ui_sprite_sheet_restart). */
    bool ui_sprite_sheet_full;
    /* Started over in this 2D pass already: a second time would only evict
     * what the pass has drawn so far. */
    bool ui_sprite_sheet_restarted;
    uint32_t ui_sprite_sheet_restarts;
    struct ES2UIFontSlot ui_fonts[ES2_UI_FONT_CAP];
    struct ES2UIRotmaskSlot* ui_rotmasks;
    uint32_t ui_rotmask_count;
    uint32_t ui_rotmask_capacity;
    struct ES2UIBatch ui_batch;
    /*
     * The deferred 2D pass (TORIRS_GLES2_UI_DEFER): every UI-layout vertex
     * of the pass in one array, the few rotmask-layout vertices in a side
     * array, and the draw records over them. Sent and drawn by
     * es2_ui_submit; see struct ES2UIDrawRecord.
     */
    struct ES2VertexUI* ui_pass_vertices;
    uint32_t ui_pass_vertex_count;
    uint32_t ui_pass_vertex_capacity;
    struct ES2VertexRotmask* ui_pass_rotmask_vertices;
    uint32_t ui_pass_rotmask_count;
    uint32_t ui_pass_rotmask_capacity;
    struct ES2UIDrawRecord* ui_pass_records;
    uint32_t ui_pass_record_count;
    uint32_t ui_pass_record_capacity;
    /* Whether program_ui / program_rotmask already hold projection_2d.
     * Uniform values are PROGRAM object state (ES 2.0 §2.10.4): they survive
     * glUseProgram switches, so the matrix only needs re-sending when
     * projection_2d itself changes (es2_update_letterbox) or the program
     * is re-created. Cleared there; the control arm ignores them and pushes
     * per flush as before. */
    bool ui_projection_pushed;
    bool rotmask_projection_pushed;
    GLuint white_texture;
    /** This frame's 2D stream buffer (ui_stream's current one). */
    GLuint ui_vbo;
    /* Polygon run state; a run spans several commands by design. */
    struct ToriRS_RenderCommand_PolygonBegin polygon;
    int polygon_open;
    int polygon_x[TORIRS_POLYGON_MAX_POINTS];
    int polygon_y[TORIRS_POLYGON_MAX_POINTS];
    int polygon_count;
    /* Transient triangles for one widget model. */
    struct ES2VertexUI* widget_vertices;
    uint32_t widget_vertex_capacity;

    /* --- picking ---------------------------------------------------------- */
    bool pick_enabled;
    int pick_mouse_x;
    int pick_mouse_y;
    struct ToriRS_PickHits pick_hits;

    /* Resolved primary static poses, rebuilt with batch_poses. Draw-owned. */
    struct ES2StaticPrimary* static_primary;
    uint32_t static_primary_capacity;
    uint32_t* static_primary_bits;
    uint32_t static_resource_epoch;
    bool poses_prepared;
    bool actor_world_cache_enabled;
    bool world_fast_shader;
    float* actor_world_xyz;
    uint32_t actor_world_capacity;
};

/**
 * Where the shared es2_draw_model preamble placed one model's baked
 * vertices before handing it to a world path for emission.
 *
 * ::binding selects the vertex stream and ::page_base where the model's
 * chunk (or 64K arena page) begins in it, so ::local_base is chunk-local and
 * safe to widen into a U16 index against ::page_base. ::absolute_base is
 * page_base + local_base: what an array draw wants. ::page_id names the
 * static page (ES2_STATIC_PAGE_BINDING only; UINT32_MAX otherwise) for
 * whoever needs the chunk's CPU copy.
 */
struct ES2ModelPlacement
{
    uint32_t binding;
    uint32_t page_base;
    uint32_t page_id;
    /** The Batch16 entry behind a static-page placement (UINT32_MAX when the
     *  model is not a batch entry): what the painter keys residency on. */
    uint32_t batch_slot;
    uint32_t entry_index;
    /** The entry's own baked vertex count -- the model's whole bake, which
     *  is NOT ::face_count * 3 on the painter path (there face_count is the
     *  post-cull sorted count). Zero when the model is not a batch entry. */
    uint32_t entry_vertex_count;
    uint32_t local_base;
    uint32_t absolute_base;
    int face_count;
    /* Faces left ordered in ToriDraw_FaceOrder by es2_painter_sort_faces.
     * Zero on the depth path, which does not sort here. */
    int sorted_face_count;
    int anim_index;
    int pose_id;
    bool dynamic;
    /**
     * The faces to draw, back to front, `sorted_face_count` of them. Where
     * the stage ran on this thread it is ToriDraw_FaceOrder of the scene;
     * where a stage source supplied it (the dual-core lane) it points into
     * that source's own storage. NULL on the depth path when the model was
     * not sorted -- the emit sorts it there if the material says it must.
     */
    const int* face_order;
    /** Whether the scene's own bench holds THIS model's projection right now.
     *  False when a stage source projected it elsewhere: a depth-path emit
     *  that needs to sort must project again first. Also false on the depth
     *  path when nothing needed the projection (no pick under the cursor):
     *  the emit projects there only for a model with blended faces. */
    bool projected_in_scene;
    /** A stage source supplied this model's stage (the dual-core lane). */
    bool staged;
    /** The model's projected depth (scene->projected_vertex.z after its
     *  projection), the blended-submission sort key. */
    int projected_depth;
};

/* ---- the two world renderers ------------------------------------------- */

/*
 * Neither of the two composing renderers appears here beyond this block.
 * They do not call each other, the toolkit below does not call either of
 * them, and nothing in the toolkit tests which one is running -- selection
 * is by which entry point the lane calls, and that is all.
 *
 * TRSPK_Renderer_ES2{Painter,ZBuffer}_RenderFrame in three steps, for a lane that
 * needs to do something between them (the dual-core lane arms its worker
 * after the frame is begun and joins it before the frame is ended):
 *
 *   if( es2p_render_frame_begin(renderer) )
 *   {
 *       ToriRS_FrameBegin(frame);
 *       es2p_render_frame_commands(renderer, frame);
 *       ToriRS_FrameEnd(frame);
 *       es2p_render_frame_end(renderer);
 *       es2p_render_frame_prefill(renderer, render_start_us);
 *   }
 *
 * is exactly TRSPK_Renderer_ES2_PainterRenderFrame, and the es2z_ spelling is
 * exactly TRSPK_Renderer_ES2_ZBufferRenderFrame. The last step is the world
 * build's prefill (es2_world_prefill): after the frame, never inside it.
 */
bool
es2p_render_frame_begin(struct TRSPK_Renderer_ES2* renderer);
void
es2p_render_frame_commands(struct TRSPK_Renderer_ES2* renderer, struct ToriRS_Frame* frame);
void
es2p_render_frame_end(struct TRSPK_Renderer_ES2* renderer);
void
es2p_render_frame_prefill(struct TRSPK_Renderer_ES2* renderer, uint64_t render_start_us);
bool
es2z_render_frame_begin(struct TRSPK_Renderer_ES2* renderer);
void
es2z_render_frame_commands(struct TRSPK_Renderer_ES2* renderer, struct ToriRS_Frame* frame);
void
es2z_render_frame_end(struct TRSPK_Renderer_ES2* renderer);
void
es2z_render_frame_prefill(struct TRSPK_Renderer_ES2* renderer, uint64_t render_start_us);

/* The depth renderer's own pieces, called only from its own file except
 * for the two teardown ones, which TRSPK_Renderer_ES2_Free reaches because the
 * handle is shared and a deallocator takes NULL. */
void
es2_zbuffer_setup_projection(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);
void
es2_zbuffer_apply_world_states(struct TRSPK_Renderer_ES2* renderer);
void
es2_zbuffer_emit_model(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct ES2ModelPlacement* placement);

/*
 * The dispatch loop's per-command prefetch, for a lane that runs its own
 * loop: the element ids of the next three DRAW_MODEL commands (or -1),
 * nearest first. es2_render_frame_commands feeds it the frame's own
 * lookahead; the dual-core lane feeds it the commands sitting in its ring.
 * One line class per distance: the pose table's element row at +3, its
 * track's vertex-base array at +2, the static batch's entry at +1.
 */
void
es2_prefetch_ahead_ids(
    struct TRSPK_Renderer_ES2* renderer,
    int id_plus1,
    int id_plus2,
    int id_plus3);

/* The depth state itself. es2_zbuffer_create is called by
 * TRSPK_Renderer_ES2_ZBufferInit alone; es2_zbuffer_destroy is a deallocator and
 * takes a renderer that never had one. */
bool
es2_zbuffer_create(struct TRSPK_Renderer_ES2* renderer);
void
es2_zbuffer_destroy(struct TRSPK_Renderer_ES2* renderer);

/** Clear the depth buffer, scissored to the world viewport. */
void
es2_zbuffer_begin_pass(struct TRSPK_Renderer_ES2* renderer);

/** Depth/blend state for the opaque or the blended half of the sequence. */
void
es2_zbuffer_apply_pass_states(struct TRSPK_Renderer_ES2* renderer, bool blended_pass);

/** Push the frame's opaque work onto the draw sequence: the coalesced array
 *  ranges first (the bulk of the static world), then the per-page index
 *  buckets. */
void
es2_zbuffer_flush_opaque(struct TRSPK_Renderer_ES2* renderer);

/** Push the deferred blended submissions, back to front, after the opaque
 *  ones. */
void
es2_zbuffer_end_pass(struct TRSPK_Renderer_ES2* renderer);

void
es2_zbuffer_report_memory(struct TRSPK_Renderer_ES2* renderer);

/** Drop pass-scoped queues. Runs on every end-of-3D, including early exits. */
void
es2_zbuffer_reset_pass(struct TRSPK_Renderer_ES2* renderer);

/* Retained-geometry notifications. The depth path caches a per-pose material
 * classification beside TRSPK's pose tables and uses these to stay in step.
 * Only the depth renderer's own file calls them, so each one asserts its
 * state rather than testing for it. */
void
es2_zbuffer_pose_baked(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
es2_zbuffer_element_dropped(struct TRSPK_Renderer_ES2* renderer, int element_id);
void
es2_zbuffer_track_dropped(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index);
/* The world build's materials: one table per build (`slot` the drawn one or
 * the stage), changing places with the builds at a swap. */
void
es2_zbuffer_batch_pose_baked(
    struct TRSPK_Renderer_ES2* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
es2_zbuffer_batch_dropped(
    struct TRSPK_Renderer_ES2* renderer,
    const struct TRSPK_WorldSlot* slot);
void
es2_zbuffer_batch_swapped(struct TRSPK_Renderer_ES2* renderer);


/* ---- the toolkit the two renderers compose from ------------------------- */

/*
 * One line of the TORIRS_GLES2_DEBUG census. TORIRS_REPORT rather than
 * TORIRS_LOG: the reader asked for it by setting the variable, so it must
 * survive an optimized build.
 */
#define es2_report_line(fmt, ...) TORIRS_REPORT(fmt "\n", __VA_ARGS__)

#if defined(TORIRS_PLACEMENT_CAPTURE)
int
es2_static_resolve_recorded(
    const struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ES2StaticPrimary* out);
void
es2_placement_capture_end(void);
#else
#define es2_static_resolve_recorded es2_static_resolve
#endif

#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
extern uint32_t g_chain_pass;
void
es2_chain_capture(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command);
#endif

#if defined(TORIRS_SHADER_PROBE)
void
es2_shader_probe(struct TRSPK_Renderer_ES2* renderer, uint32_t index_base_bytes);
#endif

/*
 * The GL context, the programs, the atlas, the UI unit and the attribute
 * state. `depth_bits` and `world_pass` are data, not a test: the painter
 * asks for 0 and "painter", the depth renderer for 16 and "depth-buffered".
 */
bool
es2_init_gl(
    struct TRSPK_Renderer_ES2* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    int depth_bits,
    char const* world_pass);

/* The frame's surface, in two halves with the composing renderer's choice of
 * framebuffer between them. @see es2p_begin_frame. */
bool
es2_frame_surface_begin(struct TRSPK_Renderer_ES2* renderer, bool allow_offscreen);
void
es2_frame_surface_clear(struct TRSPK_Renderer_ES2* renderer, bool clear_to_black_only);

/* Client scaling's offscreen target. The colour half is unconditional; a
 * renderer that reads depth follows it with the depth half, which is
 * idempotent because rebuilding the colour target is what drops it. */
void
es2_scale_target_ensure(struct TRSPK_Renderer_ES2* renderer);
void
es2_scale_target_ensure_depth(struct TRSPK_Renderer_ES2* renderer);
void
es2_scale_target_destroy_buffers(struct TRSPK_Renderer_ES2* renderer);
void
es2_scale_target_present(struct TRSPK_Renderer_ES2* renderer);
/** TORIRSRC_WORLD_HOLD on the rectangle the pass's BEGIN_3D opened
 *  (world_viewport): keep its pixels, or draw the kept ones there. */
void
es2_world_hold(
    struct TRSPK_Renderer_ES2* renderer,
    enum ToriRS_WorldHoldOp op);

/** TORIRS_GLES2_READBACK=path: one finished frame to a .bmp. No-op unset. */
void
es2_frame_readback(struct TRSPK_Renderer_ES2* renderer);
/* The frame's end, for both composing renderers: its census summed, and the
 * black-world watch's verdict (core/trspk_world_watch.h). */
void
es2_frame_census_end(struct TRSPK_Renderer_ES2* renderer);

/** The world viewport back to the letterbox, after a 3D pass. */
void
es2_set_letterbox_viewport(struct TRSPK_Renderer_ES2* renderer);

/** The boot bar's caption, through the same font path a frame uses. */
void
es2_draw_boot_caption(struct TRSPK_Renderer_ES2* renderer, int caption_font_id, char const* caption);

/* The per-command lookahead es2{p,z}_render_frame_commands feeds. */
void
es2_prefetch_ahead(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_Frame* frame);

/** Column-major 4x4 multiply: out = a * b. */
void
es2_mat4_multiply(const float* a, const float* b, float* out);

/* Per-frame GL bookkeeping. */
void
es2_update_letterbox(struct TRSPK_Renderer_ES2* renderer, bool allow_offscreen);
void
es2_state_reset(struct TRSPK_Renderer_ES2* renderer);
void
es2_stream_sets_begin_frame(struct TRSPK_Renderer_ES2* renderer);
void
es2_reset_group(struct ES2ModelGroup* group);
/* A scene reset: the group emptied AND its storage given back -- the arena's
 * pages to the pool, its GPU buffer to ES2_GPU_BUFFER_INIT -- so the next
 * region is made of them. es2_reset_group keeps the storage, for the
 * per-frame group. */
void
es2_release_group(
    struct TRSPK_Renderer_ES2* renderer,
    struct ES2ModelGroup* group);

/* Textures. */
void
es2_unload_texture(struct TRSPK_Renderer_ES2* renderer, int texture_id);

/* ---- the retained model store ------------------------------------------ */

/*
 * Write one posed model into `vbo` at `vertex_base`.
 *
 * `ordered_painter` says the caller is writing an ACTOR into the frame
 * stream in `face_order`'s order -- the painter renderer's one case, and
 * the caller's knowledge, not something the bake may go looking for.
 */
bool
es2_bake_pose_vertices(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    const int* face_order,
    int order_count,
    bool ordered_painter);

/** Bake one pose into `group`'s arena. UINT32_MAX when it could not be. */
uint32_t
es2_bake_into_arena(
    struct TRSPK_Renderer_ES2* renderer,
    struct ES2ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    bool update_pose_table);

/** Drop every retained pose of an element, or of one of its tracks. True
 *  when something was actually dropped -- which is when a renderer that
 *  keeps its own per-pose table has to drop from that too. */
bool
es2_model_unload(struct TRSPK_Renderer_ES2* renderer, int element_id);
bool
es2_animation_track_unload(struct TRSPK_Renderer_ES2* renderer, int element_id, int anim_index);

/** Whether ANIM_LOAD's command can be baked, and which track it names. */
bool
es2_animation_load_check(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int* out_anim_index);

/** One frame of that animation, posed at render scale. Never NULL; free it
 *  with ToriDraw_ModelFree. */
struct ToriDraw_Model*
es2_animation_pose_frame(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int frame);

void
es2_apply_animation(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command);


/** Append `bytes` to a per-frame stream's slot, growing it if needed; the
 *  byte offset the data landed at. */
uint32_t
es2_stream_set_append(
    struct ES2StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn);

/** Upload one scene texture into the world atlas. */
bool
es2_load_texture_object(
    struct TRSPK_Renderer_ES2* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture);

/* ---- the world build (core/trspk_world_build.h) -------------------------- */

/*
 * The world build's commands and its prefill, shared by both world paths.
 * What differs between them is passed in as data: the bake each one wants
 * for a record (ES2WorldRecordBake: the depth path classifies the pose's
 * materials as it bakes it), and whether a staged build has to reach the
 * GPU before it is prepared (only the depth path draws from the static
 * page buffer; the painter copies out of the CPU pages).
 */
typedef void (*ES2WorldRecordBake)(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

/** The static_batches side holding `slot`'s build. */
struct ES2StaticBatch*
es2_world_side(struct TRSPK_Renderer_ES2* renderer, const struct TRSPK_WorldSlot* slot);

void
es2_world_begin(struct TRSPK_Renderer_ES2* renderer, int batch_id);
/** A BATCH3D_*_ADD: a record of the build it names, baked later. */
void
es2_world_add(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated);
void
es2_batch_end(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_RenderCommand_Batch* command);
/** BATCH3D_CLEAR: the builds it hits (trspk_world_build_clear_hits_*). The
 *  depth path drops their materials first. */
void
es2_world_clear(
    struct TRSPK_Renderer_ES2* renderer,
    int batch_id,
    bool clear_all,
    bool scene_reset);
void
es2_world_stage_begin(struct TRSPK_Renderer_ES2* renderer, int batch_id);
void
es2_world_swap(struct TRSPK_Renderer_ES2* renderer, int batch_id);

/** Bake record `record` of `slot` into its pages and name it in its side's
 *  pose table: the core of both paths' ES2WorldRecordBake. False when the
 *  bake failed (the pose is named regardless, as a build's always was). */
bool
es2_world_record_bake(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

/** After a frame is drawn: the bake scheduler's step (core/trspk_bake.h)
 *  with this path's record bake. Both paths draw a build from its side's
 *  page buffer. */
void
es2_world_prefill(
    struct TRSPK_Renderer_ES2* renderer,
    uint64_t render_start_us,
    ES2WorldRecordBake bake);

/*
 * THE ZONED WORLD (core/trspk_zone.h): both world paths' static world. The
 * composing renderer names its record bake -- the 16-byte vertex, at the
 * record's zone-local position, into the scratch it is handed -- and what it
 * forgets when a zone goes, once, at its Init; dispatches ZONE_BEGIN / _END /
 * _DROP / WORLD_PRESENT to es2_zone_command and a zoned add to es2_zone_add;
 * and places a static draw with es2_zone_place before its other paths. The
 * bake, the upload into the zone's buffer, the hold and the present are the
 * shared module's. The world build of this lane stays empty.
 */
typedef void (*ES2ZoneRecordBake)(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);
typedef void (*ES2ZoneDropped)(struct TRSPK_Renderer_ES2* renderer, uint32_t zone);

void
es2_zone_set_bake(
    struct TRSPK_Renderer_ES2* renderer,
    ES2ZoneRecordBake bake,
    ES2ZoneDropped dropped);
void
es2_zone_command(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand* command);
void
es2_zone_add(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated);
/** A static draw of (element, track, pose) from a presented zone: true with
 *  the zone's binding, the record's PAGE in the zone's buffer (its first
 *  vertex, a multiple of ES2_VBO_PAGE), the record's first vertex in that
 *  page, and its vertex count; false when no zone holds it (the other paths).
 *  Asked after trspk_bake_hold, which held it if its zone is not up. */
bool
es2_zone_place(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_page_base,
    uint32_t* out_local_base,
    uint32_t* out_vertex_count);
/** The record bake into a zone (the painter's; the depth path wraps it).
 *  False when the model gave no faces. */
bool
es2_zone_record_bake_v16(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);

/** ANIM_LOAD: the track is announced, not baked (trspk_anim_track_announce). */
void
es2_animation_announce(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int anim_index);

/** The draw's pose of an announced track, baked into the static arena under
 *  the announced id. False when no track matches. On success *out_baked is
 *  the posed model, for the caller to classify and ToriDraw_ModelFree. */
bool
es2_bake_track_pose(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base,
    struct ToriDraw_Model** out_baked);

/** Push the per-frame stream's vertices to the GPU. */
void
es2_frame_stream_upload(struct TRSPK_Renderer_ES2* renderer);

/** The world atlas, uploaded if anything in it changed. */
bool
es2_upload_atlas(struct TRSPK_Renderer_ES2* renderer);

/** Drop every retained pose the static arena holds for a gone element. */
void
es2_compact_static_group(struct TRSPK_Renderer_ES2* renderer);

/* ---- core services both world paths draw on ------------------------------ */

/** Grow renderer->model_indices to hold at least `needed` U16 indices. */
bool
es2_reserve_model_indices(struct TRSPK_Renderer_ES2* renderer, uint32_t needed);

/* The draw sequence (see struct ES2DrawItem). */
void
es2_sequence_reset(struct TRSPK_Renderer_ES2* renderer);
void
es2_sequence_push_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t page_base,
    bool cutout,
    bool blended,
    const uint16_t* indices,
    uint32_t index_count);
/* The two halves of es2_sequence_push_indexed for a caller that writes its
 * indices in place: reserve returns room for `index_count` indices at the
 * staging tail (the pointer is valid until the next reserve); commit records
 * the draw over exactly that many, merging with the open item as the push
 * does. Saves the copy: the painter writes ~1,000 index runs a frame. */
uint16_t*
es2_sequence_reserve_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t index_count);
void
es2_sequence_commit_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t page_base,
    bool cutout,
    bool blended,
    uint32_t index_count);
void
es2_sequence_push_array(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t first,
    uint32_t count,
    bool cutout,
    bool blended);
/** Upload the staged indices once and issue every item in order. */
void
es2_sequence_draw(struct TRSPK_Renderer_ES2* renderer);

/** Reserve `vertex_count` vertices at the end of the frame stream; returns
 *  the first one's index. The CPU copy is renderer->frame_stream_cpu. */
uint32_t
es2_frame_stream_reserve(struct TRSPK_Renderer_ES2* renderer, uint32_t vertex_count);

/** Push every dirty vertex buffer (groups and batch pages) to the GPU.
 *  False means the frame cannot draw the world. */
bool
es2_upload_geometry(struct TRSPK_Renderer_ES2* renderer);

/** Point the world attributes at `binding`'s buffer, page_base vertices in.
 *  No-op when already there. False if the binding has no GPU buffer yet. */
bool
es2_bind_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t binding, uint32_t page_base);

/** Bind an array buffer through the state cache (no-op when already bound;
 *  invalidates the attribute layout when it changes). */
void
es2_bind_array_buffer(struct TRSPK_Renderer_ES2* renderer, GLuint buffer);

/** Drain glGetError, logging each with `where`; false when there was one. */
bool
es2_check_error(const char* where);

/** What the lane named this renderer, for the core's own log lines. Valid
 *  from TRSPK_Renderer_ES2_New; "ES2" before that. */
char const*
es2_log_name(void);

/** The CPU side of an arena or the frame stream: its vertices and triangle
 *  configs. Never the world build's pages (ES2_STATIC_PAGE_BINDING): they
 *  keep no CPU copy once uploaded. */
bool
es2_binding_cpu_source(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    const struct TRSPK_VBO** out_vbo,
    const struct TRSPK_Triangles** out_triangles);

/** Select a world program (plain or alpha-testing) and push its per-pass
 *  uniforms, then bind the atlas. */
void
es2_use_world_program(struct TRSPK_Renderer_ES2* renderer, bool cutout);

/* Cached GL state setters. */
void
es2_set_blend(struct TRSPK_Renderer_ES2* renderer, bool enabled);
void
es2_set_depth(struct TRSPK_Renderer_ES2* renderer, bool test, bool write);
void
es2_set_cull(struct TRSPK_Renderer_ES2* renderer, bool enabled);
void
es2_set_scissor(struct TRSPK_Renderer_ES2* renderer, const struct ES2Rect* rect);
void
es2_bind_texture0(struct TRSPK_Renderer_ES2* renderer, GLuint texture);
void
es2_bind_texture1(struct TRSPK_Renderer_ES2* renderer, GLuint texture);
void
es2_use_program(struct TRSPK_Renderer_ES2* renderer, const struct ES2Program* program);

/* ---- what the UI unit implements for the core --------------------------- */

void
es2_ui_init_state(struct TRSPK_Renderer_ES2* renderer);
bool
es2_ui_create_gl(struct TRSPK_Renderer_ES2* renderer);
void
es2_ui_destroy_gl(struct TRSPK_Renderer_ES2* renderer);
void
es2_ui_free(struct TRSPK_Renderer_ES2* renderer);
void
es2_ui_report_memory(struct TRSPK_Renderer_ES2* renderer);

void
es2_begin_2d(struct TRSPK_Renderer_ES2* renderer);
void
es2_end_2d(struct TRSPK_Renderer_ES2* renderer);
/** Every 2D draw recorded so far reaches the GPU: the open batch is closed
 *  and, on the deferred arm, the pass's records are uploaded and issued.
 *  Call before deleting or rewriting anything a recorded draw samples. */
void
es2_ui_flush(struct TRSPK_Renderer_ES2* renderer);
void
es2_ui_batch_reset(struct TRSPK_Renderer_ES2* renderer);

/** Immediate solid rectangle in logical coordinates, outside any 2D pass
 *  (the boot bar). */
void
es2_draw_solid_rect(
    struct TRSPK_Renderer_ES2* renderer,
    int logical_x,
    int logical_y,
    int width,
    int height,
    uint32_t argb);

void
es2_ui_draw_sprite(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Sprite* command);
void
es2_ui_draw_clear_rect(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_ClearRect* command);
void
es2_ui_draw_fill_rect(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_FillRect* command);
void
es2_ui_draw_line(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Line* command);
void
es2_ui_draw_font(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Font* command);
void
es2_ui_draw_model_widget(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_ModelWidget* command);
void
es2_ui_polygon_begin(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_PolygonBegin* command);
void
es2_ui_polygon_point(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_PolygonPoint* command);
void
es2_ui_polygon_end(struct TRSPK_Renderer_ES2* renderer);
void
es2_ui_sprite_invalidate(struct TRSPK_Renderer_ES2* renderer, int scene_id);
void
es2_ui_font_load(struct TRSPK_Renderer_ES2* renderer, int font_id, struct ToriDraw_Font* font);
void
es2_ui_font_unload(struct TRSPK_Renderer_ES2* renderer, int font_id);

/* ---- what the core exposes to the UI unit ------------------------------- */

/** Append `bytes` to this frame's 2D stream buffer; returns the byte offset
 *  they landed at, with renderer->ui_vbo left bound as the array buffer.
 *  `earlier_appends_drawn`: every byte appended to the 2D stream earlier
 *  this frame has already had its draw ISSUED (the immediate 2D path draws
 *  right after each append). Growth of the store may then orphan it; when
 *  false, growth is only allowed at offset 0 (see es2_stream_set_append). */
uint32_t
es2_ring_upload(
    struct TRSPK_Renderer_ES2* renderer,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn);

/** Point the attributes at a UI-layout stream (the ring) at `byte_offset`;
 *  the rotmask variant adds the mask coordinate attribute. Both are no-ops
 *  when the attributes already point there. */
void
es2_bind_ui_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t byte_offset);
void
es2_bind_rotmask_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t byte_offset);

/** Grow renderer->upload_stage (the packed-row texture staging buffer) to at
 *  least `needed` bytes. Shared by the atlas and rotmask uploads. */
void
es2_reserve_upload_stage(struct TRSPK_Renderer_ES2* renderer, size_t needed);

/** The rotmask source generation (TRSPK_Renderer_ES2_RotmaskSourceChanged): the
 *  count of times the sprites behind a rotmask slot were rewritten in place. */
uint32_t
es2_rotmask_source_generation(void);

/** Convert a logical-space rectangle to a framebuffer scissor rectangle,
 *  clamped to the letterbox. False when nothing survives. */
bool
es2_scissor_rect(
    const struct TRSPK_Renderer_ES2* renderer,
    int logical_x,
    int logical_y,
    int logical_width,
    int logical_height,
    struct ES2Rect* out);

/** Atlas services the widget path needs. */
int
es2_texture_slot(struct TRSPK_Renderer_ES2* renderer, int tex_id);
int
es2_ensure_texture(struct TRSPK_Renderer_ES2* renderer, int tex_id);
bool
es2_upload_atlas(struct TRSPK_Renderer_ES2* renderer);
void
es2_map_atlas_uv(int slot, float local_u, float local_v, float* out_u, float* out_v);

/** The 2D (and world) blend function: straight-alpha "over" for colour,
 *  alpha accumulating as a + dst*(1-a). On the frame's own target the alpha
 *  channel is never shown; in the interface layer, cleared to transparent
 *  black, the pair leaves premultiplied colour and coverage behind, which is
 *  what makes the layer filterable without dark fringes. */
void
es2_blend_func_default(void);

/** Point the attributes at the clip-space present quad (six UI-layout
 *  vertices, v = 0 at the bottom), creating it on first use. */
void
es2_bind_present_quad(struct TRSPK_Renderer_ES2* renderer);

/** RGBA bytes in memory order from a ToriDraw ARGB word. */
static inline uint32_t
es2_argb_to_rgba_bytes(uint32_t argb)
{
    return (argb & 0xff00ff00u) | ((argb >> 16) & 0xffu) | ((argb & 0xffu) << 16);
}

static inline int
es2_clampi(int value, int low, int high)
{
    if( value < low )
        return low;
    if( value > high )
        return high;
    return value;
}

#endif
