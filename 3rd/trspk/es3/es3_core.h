#ifndef TRSPK_ES3_CORE_H
#define TRSPK_ES3_CORE_H

/**
 * Shared surface between the WebGL2 renderer's translation units.
 *
 *   platform_renderer_es3_core.c     the context, the programs, the
 *                                              world texture atlas, every
 *                                              retained CPU/GPU vertex buffer,
 *                                              the per-frame index stream and
 *                                              the command dispatch
 *   platform_renderer_es3_ui.c       the 2D stack: sprite atlas,
 *                                              fonts, rects, lines, polygons,
 *                                              rotated-masked chrome, widget
 *                                              models, the boot bar
 *   platform_renderer_es3_painter.c  the painter's-algorithm world
 *                                              ordering; no depth buffer
 *   platform_renderer_es3_zbuffer.c  the hardware depth ordering:
 *                                              a material pre-pass, array
 *                                              ranges for uniform poses, and
 *                                              a sorted blended pass
 *
 * The split and the contract are the D3D9 renderer's
 * (platform_win32_renderer_d3d9_core.h): TRSPK_Renderer_ES3_Init picks a world
 * implementation by creating (or not creating) the depth state, ::zbuffer is
 * that state and doubles as the selector, and the core calls es3_painter_*
 * or es3_zbuffer_* directly. The two world paths are peers; neither calls
 * the other.
 *
 * ## What this renderer uses that the WebGL1 one cannot
 *
 * The GLES2 renderer (platform_androidarmv7_renderer_opengles2_*.c) is written to OpenGL ES
 * 2.0 core with no extension, because that is exactly WebGL1 and exactly a
 * 2013 phone. This one starts from a WebGL2 context -- OpenGL ES 3.0 core,
 * shipped by every browser since 2021 and the only GL the 2024+ browsers
 * this lane targets need -- and every place the list below names is a place
 * the ES2 ceiling cost the ES2 renderer real per-frame work:
 *
 *   32-bit indices          GL_UNSIGNED_INT elements. An index reaches the
 *                           whole buffer, so geometry is no longer addressed
 *                           in 65,536-vertex pages and a draw is no longer
 *                           ended by crossing one. This is the big one: it
 *                           is what lets the painter path INDEX the retained
 *                           world instead of gathering it (see
 *                           platform_renderer_es3_painter.c) and what
 *                           collapses a settled scene to a handful of draws.
 *   vertex array objects    one VAO per (layout, buffer) pair, built once and
 *                           bound by name. The ES2 renderer re-issues four
 *                           glVertexAttribPointer calls whenever the stream
 *                           or the page changes; in a browser each of those
 *                           is a JavaScript call across the GL boundary.
 *   uniform buffer objects  the world pass's matrix and clock live in one
 *                           std140 block bound to a binding point, uploaded
 *                           once per pass and shared by all four world
 *                           programs, instead of a glUniformMatrix4fv per
 *                           program per pass.
 *   integer attributes      the vertex's tile/scroll word is read with
 *                           glVertexAttribIPointer as a uvec4, so the shader
 *                           does no de-normalising multiply.
 *   GL_UNPACK_ROW_LENGTH    a sub-rectangle of a wider CPU atlas uploads in
 *                           place. The ES2 renderer packs the rows into a
 *                           tight staging buffer first, which is a full copy
 *                           of every texture and every sprite it uploads.
 *   sized internal formats  GL_RGBA8 and GL_R8, with the format the texture
 *                           really has stated rather than inferred.
 *   glDrawRangeElements     the draw states the vertex range it touches, so
 *                           the driver can bound the vertex fetch instead of
 *                           scanning the index block for it.
 *   single-channel textures a font atlas is one byte a texel (GL_R8), where
 *                           ES2 has to spend two on GL_LUMINANCE_ALPHA. Not
 *                           via GL_TEXTURE_SWIZZLE_*, which ES 3.0 has and
 *                           WebGL2 does not: the UI fragment shader builds
 *                           (1, 1, 1, coverage) from the fetch instead.
 *   glInvalidateFramebuffer the offscreen client-scaling target is dropped
 *                           once its present has consumed it, so a
 *                           tile-based GPU never writes those tiles back.
 *   a clipped readback      TRSPK_Renderer_ES3_ReadPixels reads the letterbox
 *                           rectangle and nothing else. The ES2 renderer
 *                           reads the whole drawable, black bars included,
 *                           because without GL_PACK_ROW_LENGTH the rows of a
 *                           sub-rectangle cannot be packed in one call.
 *   GL_DEPTH_COMPONENT24    guaranteed as a renderbuffer format, so the
 *                           offscreen depth matches the window's rather
 *                           than dropping to the 16 bits ES2 guarantees.
 *
 * WebGL2 is not all of OpenGL ES 3.0, and the gap matters here: texture
 * swizzle is the piece of ES 3.0 this renderer would otherwise have used and
 * cannot. A glTexParameteri naming GL_TEXTURE_SWIZZLE_* does not fail the
 * build or the context -- it is an INVALID_ENUM at runtime and the texture
 * silently keeps the default swizzle, which is why the browser run that found
 * it is in the verification for WEB-GL2-000.
 *
 * What it deliberately does NOT use: any extension (the build turns
 * emscripten's automatic extension enablement off, as the WebGL1 lane does),
 * transform feedback, instancing, texture arrays, or 3D textures. The bake
 * pipeline is shared with the GLES2 renderer down to the 16-byte vertex
 * (TRSPK_VertexGLES2V16, 3rd/trspk/gles2/gles2_os1_vertex.h), so a fix to a bake
 * lands on both lanes; only the GL layer differs (here the position and tile
 * are read as integers, glVertexAttribIPointer).
 *
 * ## One atlas, one texture bind per pass
 *
 * Every world texture -- scrolling ones included -- lives in the single
 * 2048x2048 atlas. Which tile a face samples travels with the vertex
 * (TRSPK_VertexGLES2V16), how it scrolls with the tile (the scroll table,
 * u_tile_anim), and the fragment shader wraps and clamps the
 * local coordinate into the tile per fragment. So the world pass binds the
 * atlas once, the index stream is never split by texture, and the draw loop
 * has exactly two reasons to issue a new draw call: a page change, and the
 * plain/cutout program boundary.
 */

#include "platform/client_scale.h"
#include "es3/trspk_es3.h"
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"

#include "core/trspk_atlas.h"
#include "core/trspk_batch32.h"
#include "core/trspk_ibo.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_element_mask.h"
#include "core/trspk_pose.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "core/trspk_world_build.h"
#include "core/trspk_world_watch.h"
#include "render/torirs_frame.h"
#include "render/torirs_polygon.h"
#include "render/trspk_toridraw.h"

#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_types.h"

#include <GLES3/gl3.h>
#include "platform/platform_gl_world_hold.h"

struct TRSPK_AnimTrack;
struct TRSPK_PoseKey;

#include <stdbool.h>
#include <stdint.h>

/* The world atlas: 16x16 tiles of 128, 256 slots, slot 0 an opaque white
 * tile for untextured faces. 2048 is the floor every WebGL2 device this lane
 * runs on reports for GL_MAX_TEXTURE_SIZE; Init refuses a device below it. */
#define ES3_ATLAS_DIM 2048u
#define ES3_ATLAS_COLS 16u
#define ES3_ATLAS_SLOTS 256u
/* A textured vertex's scroll bytes: "my tile's entry in the scroll table".
 * Never a real pair: a texture scrolls along one axis, so the other byte is
 * the still 128. */
#define ES3_ANIM_FROM_TILE 255u
/*
 * The model arena's page. A slot never crosses a page boundary, which under
 * 16-bit indexing was what made every model reachable from one attribute
 * binding -- and cost a pad every time a model straddled one. A 32-bit index
 * reaches the whole buffer, so the page exists here only as an allocator
 * bound, and it is set far above any model's vertex count: no arena slot is
 * ever padded, and no draw is ever ended by a page edge.
 */
#define ES3_VBO_PAGE (1u << 28)
#define ES3_GPU_BUFFER_INIT 4096u
/*
 * Per-frame GPU streams are SETS of buffers, one per frame in flight, written
 * in rotation: a frame appends only into the buffer the GPU last read
 * ES3_FRAMES_IN_FLIGHT frames ago, so no glBufferSubData ever lands on a
 * buffer with a draw outstanding. That matters more than it sounds on the
 * driver this lane runs on: an update to a busy buffer is "ghosted" -- the
 * driver allocates a fresh store and copies -- and a ring that was appended
 * every frame measured as ~400 page faults a frame, a quarter of the CPU, all
 * of it inside the driver's memcpy. A rotated set never triggers it, and a
 * buffer's pages stay resident from one use to the next.
 */
#define ES3_FRAMES_IN_FLIGHT 4u
#define ES3_INDEX_STREAM_INIT_BYTES (512u * 1024u)
#define ES3_DYNAMIC_STREAM_INIT_BYTES (1024u * 1024u)
#define ES3_DRAW_ITEM_INIT 1024u
/* How often a rotmask slot re-hashes its source sprite for a content change:
 * every Nth frame, staggered per slot. A minimap refresh lands at most N
 * frames late, and the hash -- a full read of the sprite -- costs 1/N.
 * With TORIRS_ES3_ROTMASK_GEN (the default) the hash is only a debug
 * cross-check of the generation counter; see es3_ui_rotmask_upload_source. */
#define ES3_ROTMASK_HASH_PERIOD 8u
#define ES3_UI_ATLAS_DIM 2048u
#define ES3_UI_SPRITE_CAP 2048
#define ES3_UI_VARIANT_CAP 2048u
#define ES3_UI_FONT_CAP 32
#define ES3_UI_BATCH_MAX_VERTS 32768u
/* The 2D stream's opening size; a frame's UI is many small flushes (or, with
 * TORIRS_ES3_UI_DEFER, one upload of the whole pass). */
#define ES3_UI_STREAM_INIT_BYTES (256u * 1024u)
/* The deferred 2D pass: opening sizes of the CPU vertex and record arrays. */
#define ES3_UI_PASS_INIT_VERTICES 8192u
#define ES3_UI_PASS_INIT_RECORDS 64u
#define ES3_UI_ROTMASK_INIT_CAP 8u
#define ES3_WIDGET_MODEL_NEAR 50.0f
#define ES3_WORLD_NEAR 50.0f
#define ES3_WORLD_FAR 32768.0f

#define ES3_WIDGET_CONFIG_ATLAS (-1)
#define ES3_WIDGET_CONFIG_NONE (-2)
#define ES3_WIDGET_CONFIG_SKIP (-3)

/* Vertex stream bindings: the two arena groups, the world build's buffer, and
 * the per-frame ordered stream the actors are baked into.
 *
 * There is no resident-window binding here. The GLES2 renderer has one
 * because its painter path cannot index the retained world -- a U16 index
 * reaches 65,536 vertices from wherever the attributes are bound, and
 * painter order hops chunks tile by tile -- so it copies each drawn model
 * into a ring it CAN index. With 32-bit indices the retained buffers are
 * directly indexable and the ring has nothing to do. */
/*
 * Round 2b: the retained static group and the world build live in buffers of
 * the bake module's GPU pool (core/trspk_bake.h), one binding each, so a
 * draw breaks where its buffer changes as it always did between bindings:
 *
 *   [0, TRSPK_VBO_GROUP_COUNT)   the groups (the static one is no longer
 *                                drawn through its own binding)
 *   ES3_STATIC_PAGE_BINDING + p  page p of the static group (TRSPK_PAGE_VERTICES
 *                                vertices; a slot never crosses a page)
 *   ES3_WORLD_BINDING + k        arena k of the drawn world build
 *                                (ES3_ARENA_PAGES pages; a record never
 *                                crosses one)
 *   ES3_WORLD_PROJECTOR_BINDING + k  the same arena's buffer read as
 *                                Post-TFA PROJECTOR vertices (32 bytes,
 *                                from offset 0): the faces whose texture
 *                                is off their own plane, appended there
 *                                (es3/es3_os241tfa_vertex.h); index i is
 *                                the arena's slots 2i and 2i + 1
 *   ES3_FRAME_STREAM_BINDING     the painter's actors
 *
 * An index is relative to its binding's buffer. Every `binding <
 * ES3_WORLD_BINDING` test still means "a model arena pose", and `>=` "the
 * world build or the frame stream".
 */
/* The pool's arena on this lane (caps.arena_pages): 4 pages -- 4 MiB at the
 * 16-byte world vertex (Post-TFA common, and the painter's and depth
 * renderer's), 8 MiB at os235's 32 B (7 MiB at the old 28 B, 13 MiB at
 * 52 B: 3.6 ms to make on an Iris Xe, ANGLE Vulkan; 8 pages measured 6.3 ms). Kept at 4 pages: the pool's step budget
 * is in bytes (TRSPK_BAKE_POOL_STEP_BYTES), so smaller arenas cost no more
 * frames; the part-filled last arena of a build wastes at most 4 MiB, not 8;
 * and the floor and its shrink move in finer steps. */
#define ES3_ARENA_PAGES 4u
#define ES3_WORLD_ARENA_MAX (TRSPK_BAKE_BUILD_PAGE_MAX / ES3_ARENA_PAGES)
#define ES3_STATIC_PAGE_BINDING TRSPK_VBO_GROUP_COUNT
#define ES3_WORLD_BINDING (ES3_STATIC_PAGE_BINDING + TRSPK_BAKE_POSE_PAGE_MAX)
#define ES3_WORLD_PROJECTOR_BINDING (ES3_WORLD_BINDING + ES3_WORLD_ARENA_MAX)
#define ES3_FRAME_STREAM_BINDING (ES3_WORLD_PROJECTOR_BINDING + ES3_WORLD_ARENA_MAX)
/*
 * THE ZONED WORLD (core/trspk_zone.h; the WebGL2 lane): zone slot z's buffer
 * is binding ES3_ZONE_BINDING + z, read in the world vertex, and -- Post-TFA
 * OSRS -- ES3_ZONE_PROJECTOR_BINDING + z, the same buffer read as projector
 * vertices. An index is relative to the zone's buffer, and the draw adds the
 * zone's origin to every vertex (ES3_ATTRIB_ZONE_ORIGIN). They count as
 * world bindings (es3_binding_is_world / _world_projector): everything
 * downstream of the placement treats a zone as it treated an arena.
 */
#define ES3_ZONE_BINDING (ES3_FRAME_STREAM_BINDING + 1u)
#define ES3_ZONE_PROJECTOR_BINDING (ES3_ZONE_BINDING + TRSPK_ZONE_CAP)
#define ES3_BINDING_COUNT (ES3_ZONE_PROJECTOR_BINDING + TRSPK_ZONE_CAP)

static inline bool
es3_binding_is_zone(uint32_t binding)
{
    return binding >= ES3_ZONE_BINDING && binding < ES3_ZONE_PROJECTOR_BINDING;
}

static inline bool
es3_binding_is_zone_projector(uint32_t binding)
{
    return binding >= ES3_ZONE_PROJECTOR_BINDING && binding < ES3_BINDING_COUNT;
}

static inline bool
es3_binding_is_world(uint32_t binding)
{
    return (binding >= ES3_WORLD_BINDING && binding < ES3_WORLD_PROJECTOR_BINDING) || es3_binding_is_zone(binding);
}

static inline bool
es3_binding_is_world_projector(uint32_t binding)
{
    return (binding >= ES3_WORLD_PROJECTOR_BINDING && binding < ES3_FRAME_STREAM_BINDING) ||
           es3_binding_is_zone_projector(binding);
}

static inline bool
es3_binding_is_static_page(uint32_t binding)
{
    return binding >= ES3_STATIC_PAGE_BINDING && binding < ES3_WORLD_BINDING;
}
/* The painter path's frame stream: a ~40k-vertex world at 16 bytes (the
 * Sailing lane's 32 B vertex grows it on first use). */
#define ES3_FRAME_STREAM_INIT_BYTES (49152u * 16u)

/* Attribute locations, the same in every program. */
#define ES3_ATTRIB_POSITION 0u
#define ES3_ATTRIB_TEXCOORD 1u
#define ES3_ATTRIB_COLOR 2u
#define ES3_ATTRIB_TEXINFO 3u
#define ES3_ATTRIB_MASK_TEXCOORD 3u
/* The face's depth bias: the Sailing OSRS vertex only
 * (TRSPK_VERTEX_FORMAT_ES3_OS235SAILING), read by its world vertex shader
 * alone. The Post-TFA vertices carry it beside the position. */
#define ES3_ATTRIB_BIAS 4u
/* The Post-TFA PROJECTOR vertex's P (relative to the corner), U, V: ten int16
 * read as short4 (P, U.x), short4 (U.yz, V.xy) and short2 (V.z, pad), no
 * short3, which D3D11 cannot bind and ANGLE converts on the CPU. Disabled on
 * the common vertex, where they read the constant zero (es3_world_attrib_constants)
 * and the shader takes the baked texcoord. */
#define ES3_ATTRIB_PROJECTOR_A 5u
#define ES3_ATTRIB_PROJECTOR_B 6u
#define ES3_ATTRIB_PROJECTOR_C 7u
/* The ZONED WORLD's placement (core/trspk_zone.h): a zone's origin less the
 * presented window's base, added to every vertex of the world programs. Never
 * enabled: a constant attribute (context state, not a VAO's), set when a
 * zone's binding is bound (es3_bind_stream_*) and zero for every other
 * binding -- and on a lane that never sets it (GLES3), the GL default's
 * x, y, z are zero too. */
#define ES3_ATTRIB_ZONE_ORIGIN 8u

/*
 * The frame's draw sequence.
 *
 * One ordered list of draws, built by whichever world path is active and
 * issued once at the end of the pass. Two kinds of item share it:
 *
 *   indexed   a run of U32 indices into one binding's whole buffer; the
 *             indices are appended to one staging array and go to the GPU in
 *             a single ring upload. There is no page: an index addresses the
 *             buffer, so the only thing that ends an indexed run is the
 *             binding or the program changing;
 *   array     a contiguous run of vertices in a binding, drawn with
 *             glDrawArrays -- no indices at all. A dynamic model baked in its
 *             sorted face order is one of these; on the depth path so is every
 *             uniform opaque pose.
 *
 * Consecutive compatible items merge as they are pushed: two indexed items on
 * the same binding and program become one draw, two array items that abut
 * become one draw. So the number of glDrawElements/glDrawArrays a frame issues
 * is the number of times the stream or the program genuinely changed -- which,
 * for a settled static world drawn in painter order, is once.
 */
struct ES3DrawItem
{
    uint32_t binding;
    /** Indexed: the lowest and highest vertex any of these indices names,
     *  which is what glDrawRangeElements wants -- the driver can bound the
     *  vertex fetch instead of scanning the index block for it. Both zero on
     *  an array item. */
    uint32_t index_min;
    uint32_t index_max;
    /** Indexed: offset into the staged indices. Array: the first vertex. */
    uint32_t first;
    uint32_t count;
    uint8_t indexed;
    uint8_t cutout;
    /** Depth path only: drawn with blending on and depth writes off. */
    uint8_t blended;
    /** Which buffers the draw writes (ES3_WRITES_*). Every push but
     *  es3_sequence_push_indexed_writes says ES3_WRITES_COLOR_DEPTH, and only
     *  the OSRS renderer's issue loop reads it: its two-pass models draw
     *  colour only, then depth only. Items merge only when it matches. */
    uint8_t writes;
};

#define ES3_WRITES_COLOR_DEPTH 0u
#define ES3_WRITES_COLOR 1u
#define ES3_WRITES_DEPTH 2u

/* The per-triangle config word (TRSPK_Triangles): the texture id the face was
 * baked against, or -1 for an untextured face. Kept so a texture that arrives
 * AFTER its faces were baked and turns out to scroll can find them again and
 * patch their anim bytes (es3_refresh_texture_animation). */
#define ES3_TRIANGLE_UNTEXTURED (-1)

/** A framebuffer-space rectangle: GL origin, y up. */
struct ES3Rect
{
    int x;
    int y;
    int width;
    int height;
};

/* A clip in LOGICAL pixels, half-open. Axis-aligned UI quads are clipped
 * against it on the CPU (es3_ui_append_quad_clipped), so no glScissor call
 * -- and no batch break -- stands between two quads with different clips. */
struct ES3Clip
{
    int x0;
    int y0;
    int x1;
    int y1;
};

/** One per-frame GPU stream: ES3_FRAMES_IN_FLIGHT buffers used in rotation,
 *  each appended from offset zero during its frame. */
struct ES3StreamSet
{
    GLuint buffers[ES3_FRAMES_IN_FLIGHT];
    uint32_t capacities[ES3_FRAMES_IN_FLIGHT];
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
struct ES3VertexUI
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
struct ES3VertexRotmask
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

struct ES3Program
{
    GLuint id;
    GLint u_matrix;
    GLint u_texture;
    GLint u_mask;
    GLint u_mask_invert;
    /** The index of the shared WorldBlock in this program, or
     *  GL_INVALID_INDEX for the 2D programs, which have none. */
    GLuint world_block;
};

/*
 * One scene sprite id's place in the UI atlas. `tiles` is kept across an
 * invalidate so a sprite REPLACED over a live id (the title flames, every
 * 35 ms) overwrites its own tile instead of consuming a fresh one until the
 * append-only packer is exhausted.
 */
struct ES3UISpriteTile
{
    uint32_t x;
    uint32_t y;
    uint32_t w; /* padded, as inserted */
    uint32_t h;
    uint8_t valid;
};

struct ES3UISpriteSlot
{
    int scene_id;
    int count;
    float* uvs;
    uint8_t* loaded;
    struct ES3UISpriteTile* tiles;
};

struct ES3UISpriteVariant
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

struct ES3UIFontSlot
{
    int font_id;
    struct ToriDraw_Font* font;
    GLuint texture;
    int texture_width;
    int texture_height;
    float glyph_uv[TORIDRAW_FONT_GLYPH_COUNT * 4];
    bool baked;
};

struct ES3UIRotmaskSlot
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
    /* TORIRS_ES3_ROTMASK_GEN: the rotmask source generation
     * (es3_rotmask_source_generation) each texture was uploaded at; 0 =
     * never. A slot re-uploads when the producer has bumped it since. */
    uint32_t source_generation;
    uint32_t mask_generation;
    bool used;
};

/* The vertex layouts a 2D draw record can name (ES3UIDrawRecord.layout). */
#define ES3_UI_RECORD_LAYOUT_UI 0u
#define ES3_UI_RECORD_LAYOUT_ROTMASK 1u
/* A widget model's triangles: the UI vertex layout over the WORLD atlas. */
#define ES3_UI_RECORD_LAYOUT_WIDGET 2u

/*
 * One deferred 2D draw (TORIRS_ES3_UI_DEFER). The pass appends every
 * vertex into one CPU array and records each batch as a RANGE of it plus the
 * state the draw needs; es3_ui_submit uploads the array once, binds the
 * attributes once, and issues glDrawArrays(first, count) per record. The
 * state that GL applies at draw-issue time -- scissor, the two texture units,
 * the program -- is captured here because with deferral the record time and
 * the issue time are no longer the same moment.
 */
struct ES3UIDrawRecord
{
    /** UI layout: first vertex in the pass array. Rotmask layout: first
     *  vertex in the pass's rotmask side array. */
    uint32_t first;
    uint32_t count;
    /** Unit 0 (the sprite atlas, the world atlas for a widget model, or the
     *  rotmask source) and unit 1 (a font, or the rotmask stencil). 0 means
     *  the white texture. A UI-layout record's unit 1 is always a font: see
     *  es3_ui_append_quad_vertices. */
    GLuint texture0;
    GLuint texture1;
    uint8_t layout;
    uint8_t scissor_enabled;
    /** The record samples the UI sprite atlas: it must be uploaded before
     *  the first deferred draw. */
    uint8_t uses_sprite_atlas;
    /** Rotmask only: the u_mask_invert uniform. */
    float mask_invert;
    struct ES3Rect scissor;
};

struct ES3UIBatch
{
    struct ES3VertexUI* vertices;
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
    struct ES3Rect scissor;
};


/* One world build's GPU side: the drawn build's or the stage's. Its buffers
 * are the bake module's arenas (trspk_bake_arena_*), exchanged with the
 * slots at the swap. upload_pending: the CPU copy must be sent whole (the
 * context came back on a lane that keeps one). */
struct ES3WorldGpu
{
    bool upload_pending;
};

struct ES3ModelGroup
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
    /* Frame resets since its CPU pages were last trimmed (es3_reset_group). */
    uint32_t resets_since_trim;
};

struct ES3ZBufferWorld;

/*
 * One model's CPU stage -- what es3_draw_model computes between receiving
 * a DRAW_MODEL command and emitting its faces: the animation pose, the cull
 * verdict, the projection, the pick test against the armed mouse point, and
 * the face sort. Everything in it is a pure function of the command, the
 * scene and the pass camera, and none of it touches GL, which is why it can
 * be computed somewhere other than the draw -- on the second core, one
 * command ahead (platform_renderer_es3_dualcore.c).
 */
struct ES3ModelStage
{
    /** TORIDRAW_CULL_VISIBLE, or the reason the model was rejected. */
    int cull;
    /** The pick test's answer, for the mouse point armed by TRSPK_Renderer_ES3_SetPick.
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
 * Where es3_draw_model gets a model's stage from when it does not compute
 * it itself. NULL on the renderer means "compute it here", which is the
 * ordinary --webgl2 lane; the dual-core lane installs one for the duration
 * of its frame.
 *
 * `take` is called for EVERY DRAW_MODEL command the renderer dispatches, in
 * dispatch order, before the draw does anything else with the command -- so
 * a source that computes ahead can pair its results with the asks by count
 * alone. It returns false when it has nothing for this command, and the draw
 * computes the stage itself; a source may do that for the tail of a frame
 * (its storage ran out) and the draw must be indifferent.
 *
 * `begin_3d` is called from es3_begin_3d once the pass camera is set,
 * after every scene event of the frame has been dispatched: the first point
 * at which a producer may safely start reading models for this frame.
 */
struct ES3ModelStageSource
{
    void* user;
    bool (*take)(
        void* user,
        const struct ToriRS_RenderCommand_Model* command,
        struct ES3ModelStage* out);
    void (*begin_3d)(void* user, const struct ToriRS_RenderCommand_Begin3D* command);
};

/*
 * What one frame drew, by kind -- every live draw site counts here once per
 * draw call: the ES2 family's census (es2_core.h ES2FrameCensus), field for
 * field. The evidence the black-world watch prints when it trips
 * (es3_frame_census_end, core/trspk_world_watch.h), and with
 * TORIRS_REBUILD_TIMING the sum of each ES3_CENSUS_FRAMES frames on one line.
 * A world pass counts it only where its renderer ends the frame with
 * es3_frame_census_end (the painter); the shared sites count for every lane
 * and the frame's start clears them.
 */
struct ES3FrameCensus
{
    uint32_t world;       /* draws of the drawn world build (its arenas) */
    uint32_t actor;       /* the frame stream: actors */
    uint32_t arena;       /* the retained groups' buffers (static pages, the arenas) */
    uint32_t bind_fail;   /* draw items dropped: their buffer was not there */
    uint32_t ui;          /* interface records and batches */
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
#define ES3_CENSUS_FRAMES 600u
#define ES3_CENSUS_FMT                                                                          \
    "world=%u actor=%u arena=%u bind_fail=%u ui=%u ui_skipped=%u rotmask=%u composite=%u "    \
    "present=%u hold=%u passes_3d=%u passes_2d=%u refused_2d=%u atlas_fail=%u upload_fail=%u"
#define ES3_CENSUS_ARGS(c)                                                                      \
    (c)->world, (c)->actor, (c)->arena, (c)->bind_fail, (c)->ui, (c)->ui_skipped, (c)->rotmask, \
        (c)->composite, (c)->present, (c)->hold, (c)->passes_3d, (c)->passes_2d,              \
        (c)->refused_2d, (c)->atlas_fail, (c)->upload_fail

struct TRSPK_Renderer_ES3
{
    /* What the lane that built this calls it, for every log line the core
     * writes. @see TRSPK_Renderer_ES3_New. */
    char const* name;
    struct ToriDraw_Scene* scene;
    /* Projection + face sort; the GPU table has no software raster stage. */
    const struct ToriDraw_Kernel* kernel;
    /** Supplies each model's stage instead of es3_draw_model computing it;
     *  NULL (the default) computes here. See ES3ModelStageSource. */
    const struct ES3ModelStageSource* model_stage_source;
    /** Depth-path models a stage source left unsorted that the material
     *  table then said were blended: projected again on this thread and
     *  sorted. A count for the dual-core lane's debug line; should stay ~0. */
    uint32_t stage_reprojected_models;
    ToriPlatform_GLWindow* window;
    ToriPlatform_GLContext gl_context;

    /* The depth renderer's private state, and the mode selector: non-NULL
     * means the es3_zbuffer_* implementation owns the world path. The OSRS
     * renderer is built on the same depth world and makes one too. */
    struct ES3ZBufferWorld* zbuffer;
    /* The OSRS renderers' own per-pass queues (two-pass models, the
     * translucent pass in arrival order), one per renderer file; NULL under
     * any other renderer. */
    struct ES3Os235SailingWorld* os235sailing;
    struct ES3Os241TfaWorld* os241tfa;

    /* The retained world vertex, fixed when the handle is made
     * (TRSPK_Renderer_ES3_New: TRSPK_VERTEX_FORMAT_GLES2_V16; _NewOs235Sailing:
     * ES3_OS235SAILING; _NewOs241Tfa: ES3_OS241TFA). Every arena,
     * build and stream of the handle is in it, and `vertex_size` is its
     * stride. */
    enum TRSPK_VertexFormat vertex_format;
    uint32_t vertex_size;
    /* The model groups' vertex (and the static group's page buffers): the
     * world one, except on Post-TFA OSRS, whose groups take its PROJECTOR
     * vertex for every face (es3/es3_os241tfa_vertex.h). */
    enum TRSPK_VertexFormat group_vertex_format;
    uint32_t group_vertex_size;
    /* Post-TFA OSRS: world-record faces baked into the common and the
     * projector stream, for the report (es3_os241tfa_vertex.h). */
    uint64_t os241_common_faces;
    uint64_t os241_projector_faces;
    uint64_t os241_reported_common;
    uint64_t os241_reported_projector;
    /* The world block's y (es3_world_block_upload): 1 while the pass keys
     * depth the OSRS way, 0 otherwise. Only the OSRS world vertex shader
     * reads it, and only the OSRS renderer sets it. */
    float world_block_osrs_depth;
    /* The world programs es3_init_gl links (es3_set_world_shaders). */
    const struct ES3WorldShaders* world_shaders;
    /* The world block's eye (es3_world_block_upload): the camera position the
     * pass's matrices were built from. Set and read by Post-TFA OSRS only. */
    float world_block_eye[3];

    /* TORIRS_ES3_DEBUG=1: the 300-frame counters printed from es3_end_3d
     * and the debug-only glGetError checks. Read once at creation; the
     * getenv used to sit in the per-frame path. */
    bool debug;
    /*
     * The performance levers, each read once from the environment at
     * creation (TRSPK_Renderer_ES3_New): NAME=0 selects the previous behaviour,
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
    /* The held world picture (TORIRSRC_WORLD_HOLD, platform_gl_world_hold.u.h). */
    struct PlatformGLWorldHold world_hold;
    GLuint scale_texture;
    GLuint scale_depth; /* 0 on the painter lane */
    int scale_fbo_width;
    int scale_fbo_height;
    GLint scale_texture_filter;
    /* Six UI-layout vertices covering clip space, and the program that
     * samples scale_texture through them. */
    GLuint present_vbo;
    struct ES3Program program_present;
    /* All Settings' interface scaling mode: 0 nearest, 1 linear, 2 bicubic.
     * @see es3_ui_layer_wanted. */
    int interface_scale_mode;
    /*
     * The interface layer. With a Linear or Bicubic interface filter and an
     * interface drawn at a size other than its layout size, each 2D segment
     * draws 1:1 into this layout-sized, premultiplied-alpha target and END_2D
     * filters the finished picture onto the output rect once
     * (es3_ui_layer_composite). Filtering every sprite and glyph on its own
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
    struct ES3Program program_ui_composite;
    GLint ui_composite_u_size;
    GLint ui_composite_u_filter;

    /* --- programs and cached GL state ----------------------------------- */
    struct ES3Program program_world_plain;
    struct ES3Program program_world_cutout;
    struct ES3Program program_world_fast_plain;
    struct ES3Program program_world_fast_cutout;
    struct ES3Program program_ui;
    struct ES3Program program_rotmask;
    const struct ES3Program* current_program;
    GLuint bound_texture0;
    GLuint bound_texture1;
    GLuint bound_array_buffer;
    /*
     * Vertex array objects. One per world binding (its buffer never changes
     * once made, and the attribute offsets are fixed at zero now that an
     * index reaches the whole buffer) and one per 2D layout over this
     * frame's UI stream buffer. `vao_bound` is the state cache: a draw that
     * changes stream is one glBindVertexArray, not four
     * glVertexAttribPointer calls -- four JavaScript round trips in a
     * browser -- and the ES2 renderer issues those hundreds of times a
     * frame.
     *
     * The UI ones are keyed by the buffer they were built against because
     * the 2D stream rotates through ES3_FRAMES_IN_FLIGHT buffers; a VAO
     * whose buffer is not this frame's is re-specified, which happens once
     * per layout per frame at worst.
     */
    GLuint vao_world[ES3_BINDING_COUNT];
    /* What each world VAO was last specified against: the buffer object and
     * the byte offset of the binding's base vertex. A per-frame stream
     * landing somewhere new is the only thing that moves the second. */
    GLuint vao_world_buffer[ES3_BINDING_COUNT];
    uint32_t vao_world_base[ES3_BINDING_COUNT];
    /**
     * The element buffer each world VAO already has attached.
     *
     * Per VAO and not one `bound_element_buffer`, because the attachment IS
     * VAO state: binding a VAO restores whatever element buffer that VAO
     * carries, so a single context-wide cache has to be invalidated on every
     * VAO switch -- and then re-attached on the next draw. In painter order
     * the bindings alternate constantly (a depth-sorted frame interleaves
     * world chunks with the actor stream), so that cost is paid per draw
     * item. Remembering it per VAO makes the attachment happen once per
     * binding per frame, which is the thing a VAO is for. @see
     * es3_sequence_issue.
     */
    GLuint vao_element_buffer[ES3_BINDING_COUNT];
    /** TORIRS_ES3_TRIPLET_NEON: vst3q_u32 index triplets, four faces a step.
     *  On unless the knob says 0, so the scalar loop stays A/B-able.
     *  @see es3_painter_write_indices_ex. */
    /** TORIRS_ES3_DRAW_AUDIT: report any frame whose draw sequence lost an
     *  item or raised a GL error. Off by default; one line per bad frame. */
    bool draw_audit;
    /** Which route each static model took this frame, for the painter
     *  readout: the batch page (baked once, one VBO), the pose table (baked
     *  once into the arena), or a fresh arena bake. A non-trivial third
     *  number means static geometry is being re-baked per frame. */
    double stat_static_page;
    double stat_static_pose_table;
    double stat_static_rebake;
    GLuint vao_ui;
    GLuint vao_ui_buffer;
    uint32_t vao_ui_offset;
    GLuint vao_rotmask;
    GLuint vao_rotmask_buffer;
    uint32_t vao_rotmask_offset;
    GLuint vao_present;
    GLuint vao_bound;
    /*
     * The world pass's std140 uniform block: the matrix and the texture
     * clock, uploaded once per pass and read by all four world programs.
     * The ES2 renderer sends the matrix again for every program it switches
     * to, because a uniform belongs to a program object there.
     */
    GLuint world_ubo;
    /* The 2D stream buffer the VAOs above were specified against, and
     * whether the layout in use is the world's, the UI's or the rotmask's.
     * Kept for the debug counter and for the one place the 2D stack has to
     * know it re-pointed (a ring wrap mid-pass). */
    GLuint stream_buffer;
    uint32_t stream_byte_offset;
    int stream_layout;
    bool blend_on;
    bool depth_test_on;
    bool depth_write_on;
    bool cull_on;
    bool scissor_on;
    struct ES3Rect scissor_rect;

    /* --- world textures ------------------------------------------------- */
    struct TRSPK_Atlas atlas;
    GLuint atlas_texture;
    bool atlas_texture_allocated;
    int tex_slot_of_id[TORIDRAW_TEXTURE_ID_CAPACITY];
    uint8_t tex_resident[ES3_ATLAS_SLOTS];
    uint32_t tex_slot_next;
    /* THE SCROLL TABLE: each atlas tile's texture scroll, the two biased
     * bytes (u | v << 8) a vertex used to carry, sent every frame in the world
     * block (u_tile_anim). A textured vertex stores ES3_ANIM_FROM_TILE and the
     * shader looks its tile up, so a texture that lands after its faces were
     * baked changes one entry and no vertex: nothing reads baked vertices
     * back, and a build keeps no CPU copy (core/trspk_bake.h). */
    uint16_t tile_anim[ES3_ATLAS_SLOTS];
    /* Scratch for an upload whose SOURCE is not a straight sub-rectangle of
     * one buffer (an ARGB->RGBA swizzle, a glyph expansion). A plain
     * sub-rectangle needs none: GL_UNPACK_ROW_LENGTH hands the wider buffer
     * to glTexSubImage2D in place. */
    uint8_t* upload_stage;
    size_t upload_stage_capacity;

    /* --- retained geometry ---------------------------------------------- */
    struct ES3ModelGroup groups[TRSPK_VBO_GROUP_COUNT];
    /* Which buffer of every stream set this frame writes. */
    uint32_t frame_slot;
    struct ES3StreamSet index_stream;
    struct ES3StreamSet dynamic_stream;
    struct ES3StreamSet frame_stream;
    struct ES3StreamSet ui_stream;
    /* This frame's index buffer and the frame's staged indices. U32: an
     * index addresses its binding's whole buffer (see the header note). */
    GLuint ibo;
    uint32_t* ibo_staging;
    uint32_t ibo_staging_count;
    uint32_t ibo_staging_capacity;
    /* es3_sequence_reset calls since the staging was last freed (es3_sequence_reset). */
    uint32_t ibo_staging_resets;
    /* The draw sequence. */
    struct ES3DrawItem* draw_items;
    uint32_t draw_item_count;
    uint32_t draw_item_capacity;
    /*
     * The per-frame ordered vertex stream.
     *
     * Only the geometry that has no retained home goes here: an actor, whose
     * pose is this frame's and is baked straight in, in sorted face order.
     * Everything retained -- terrain, locs, every static pose -- is INDEXED
     * out of the buffer it was baked into, which is what 32-bit indices buy
     * (the GLES2 renderer copies all of it into this stream every frame
     * because its indices cannot reach past a 65,536-vertex page).
     */
    GLuint frame_stream_vbo;
    uint32_t frame_stream_gpu_base;
    struct TRSPK_VBO* frame_stream_cpu;
    struct TRSPK_Triangles frame_stream_triangles;
    uint32_t frame_stream_count;
    /* TORIRS_ES3_DEBUG=1: what the painter did, summed over 300 frames and
     * printed from es3_end_3d -- the numbers a CPU profile cannot give. */
    uint32_t painter_stat_frames;
    /* Retained faces drawn as indices into the buffer they were baked in,
     * and actor faces baked into this frame's stream. There is no third
     * number: nothing is gathered, which is the difference this renderer
     * exists for. */
    uint32_t painter_stat_faces_indexed;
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

    /*
     * The world build (TORIRSRC_BATCH3D_*), the GL3 design
     * (platform_sdl2_renderer_gl3.c) on the shared core
     * (core/trspk_world_build.h): an ADD is a record, baked by the first
     * after-frame bake, the records the frame's draws asked for first; a
     * draw of a pose not baked and uploaded yet draws nothing; while the
     * drawn build has records left it is not drawn at all (the replace path)
     * -- all of it the bake scheduler's (core/trspk_bake.h, renderer->bake). Left alone until
     * the next build or clear -- never unloaded from, never compacted. A
     * pose is located by its vertex base alone: its arena and its offset in
     * it follow from the base (trspk_bake_arena_of / _offset), a record never
     * crosses a page, and there is no bump allocator. A script's
     * loc is not in it (world_builder spawns runtime locs off the batch
     * path); it is a retained model in groups[TRSPK_VBO_GROUP_STATIC].
     *
     * build.world is drawn from world_gpu. build.stage, the next scene's
     * build during a background rebuild (TORIRSRC_BATCH3D_STAGE_BEGIN ..
     * _SWAP), is baked and uploaded into stage_gpu by the prefill, and the
     * swap exchanges the two. build.world.detached: elements the drawn
     * build no longer describes (see trspk_element_mask.h).
     */
    struct TRSPK_WorldBuild build;
    struct ES3WorldGpu world_gpu;
    struct ES3WorldGpu stage_gpu;
    /* When the builds are baked and sent, and when a pose of the drawn one
     * may be drawn: the policy every retained renderer shares
     * (core/trspk_bake.h); this lane supplies the mechanism (es3_bake_*). */
    struct TRSPK_Bake bake;
#if TORIRS_BAKE_PROFILING
    /* BAKE_PROFILING only: es3_bake_gpu_lag's fences, this context's; deleted
     * with its GL objects (es3_bake_prof_fences_delete). Static, they outlived
     * a renderer switch and the next context's error check read the stale
     * fences' GL_INVALID_OPERATION (review 2, finding 3). */
    GLsync bake_prof_fences[8];
    uint32_t bake_prof_fence_head;
#endif
    /* The record bake of the renderer drawing this frame (es3_world_prefill
     * says which), for the scheduler's backend.bake. */
    void (*world_record_bake)(struct TRSPK_Renderer_ES3* renderer, struct TRSPK_WorldSlot* slot, int record);
    /* The GPU refused the pool's last buffer (es3_bake_buffer_create). */
    bool pool_create_failed;
    /* THE ZONED WORLD (core/trspk_zone.h; the WebGL2 lane alone): the world
     * pass's record bake into a zone's scratch, and its forgetting of what it
     * keyed by a zone's records (the depth path's materials; NULL for none),
     * set by the composing renderer (es3_zone_set_bake). zone_origin_*: the
     * constant ES3_ATTRIB_ZONE_ORIGIN holds now (zone_origin_set: known). */
    void (*zone_record_bake)(struct TRSPK_Renderer_ES3* renderer, uint32_t zone, int record,
        struct TRSPK_VBO* vbo, struct TRSPK_Triangles* triangles, uint32_t vertex_base);
    void (*zone_dropped)(struct TRSPK_Renderer_ES3* renderer, uint32_t zone);
    int zone_origin_x;
    int zone_origin_z;
    bool zone_origin_set;
    /* ANIM_LOAD's tracks: each pose is baked into the static arena by the
     * first draw that asks for it (es3_bake_track_pose), not every frame of
     * every track at the announce. */
    struct TRSPK_AnimTracks anim_tracks;
    /* TORIRS_REBUILD_TIMING: one es3_world line per build event (END,
     * STAGE_BEGIN, the stage prepared, SWAP). stage_prepared_said: the
     * prepared line was printed for the open stage. */
    bool rebuild_log;
    /* TORIRS_LOW_MEMORY: one build's storage resident, never two -- no stage
     * prebake, and the retired build's GPU buffer is deleted at the swap. */
    bool low_memory;
    bool stage_prepared_said;
    uint32_t stage_prefill_frames;
    /* The static-primary table was built while the drawn build still had
     * poses to bake: built again once it has none (es3_world_prefill). */
    bool static_primary_partial;

    /* Reused scratch makes each model one U16-chain append. */
    uint32_t* model_indices;
    uint32_t model_index_capacity;

    float view[16];
    float projection[16];
    float model_view_projection[16];
    struct ToriRS_RenderCommand_Begin3D current_3d;
    struct ES3Rect world_viewport;
    bool has_3d;
    bool in3d;
    /* This frame's draws (es3_frame_census_end), the window's, and the two
     * watches: a whole world drawing nothing, and a frame drawing nothing. */
    struct ES3FrameCensus census;
    struct ES3FrameCensus census_sum;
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
     * (TRSPK_Renderer_ES3_MonitorInfo); "" until then. */
    char monitor_gpu[64];
    char monitor_version[64];
    bool ui_sprite_atlas_allocated;
    struct ES3UISpriteSlot ui_sprite_slots[ES3_UI_SPRITE_CAP];
    struct ES3UISpriteVariant ui_variants[ES3_UI_VARIANT_CAP];
    /* The sheet above ran out on the sprite being drawn: no tile left in
     * the atlas, no free slot or no free variant (es3_ui_sprite_sheet_restart). */
    bool ui_sprite_sheet_full;
    /* Started over in this 2D pass already: a second time would only evict
     * what the pass has drawn so far. */
    bool ui_sprite_sheet_restarted;
    uint32_t ui_sprite_sheet_restarts;
    struct ES3UIFontSlot ui_fonts[ES3_UI_FONT_CAP];
    struct ES3UIRotmaskSlot* ui_rotmasks;
    uint32_t ui_rotmask_count;
    uint32_t ui_rotmask_capacity;
    struct ES3UIBatch ui_batch;
    /*
     * The deferred 2D pass (TORIRS_ES3_UI_DEFER): every UI-layout vertex
     * of the pass in one array, the few rotmask-layout vertices in a side
     * array, and the draw records over them. Sent and drawn by
     * es3_ui_submit; see struct ES3UIDrawRecord.
     */
    struct ES3VertexUI* ui_pass_vertices;
    uint32_t ui_pass_vertex_count;
    uint32_t ui_pass_vertex_capacity;
    struct ES3VertexRotmask* ui_pass_rotmask_vertices;
    uint32_t ui_pass_rotmask_count;
    uint32_t ui_pass_rotmask_capacity;
    struct ES3UIDrawRecord* ui_pass_records;
    uint32_t ui_pass_record_count;
    uint32_t ui_pass_record_capacity;
    /* Whether program_ui / program_rotmask already hold projection_2d.
     * Uniform values are PROGRAM object state (ES 2.0 §2.10.4): they survive
     * glUseProgram switches, so the matrix only needs re-sending when
     * projection_2d itself changes (es3_update_letterbox) or the program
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
    struct ES3VertexUI* widget_vertices;
    uint32_t widget_vertex_capacity;

    /* --- picking ---------------------------------------------------------- */
    bool pick_enabled;
    int pick_mouse_x;
    int pick_mouse_y;
    struct ToriRS_PickHits pick_hits;

    /* Resolved primary world poses, rebuilt with each build. Draw-owned. */
    struct ES3StaticPrimary* static_primary;
    uint32_t static_primary_capacity;
    uint32_t* static_primary_bits;
    uint32_t static_resource_epoch;
    bool poses_prepared;
    bool actor_world_cache_enabled;
    float* actor_world_xyz;
    uint32_t actor_world_capacity;
};

/**
 * Where the shared es3_draw_model preamble placed one model's baked
 * vertices before handing it to a world path for emission.
 *
 * ::binding selects the vertex stream. ::absolute_base is the model's first
 * vertex IN THAT BINDING'S BUFFER -- what an array draw wants, and, because
 * every index here is 32-bit, also what an index is written against.
 * ::chunk_base is where the model's CPU source begins. Every CPU copy here --
 * an arena's, the world build's, the frame stream's -- is the whole buffer,
 * so it equals ::absolute_base except for a per-frame group whose GPU copy
 * starts at its stream set's base.
 */
struct ES3ModelPlacement
{
    uint32_t binding;
    /** The world-build entry behind a world placement (UINT32_MAX when the
     *  model is not a batch entry): what the painter keys residency on. */
    uint32_t entry_index;
    /** The entry's own baked vertex count -- the model's whole bake, which
     *  is NOT ::face_count * 3 on the painter path (there face_count is the
     *  post-cull sorted count). Zero when the model is not a batch entry. */
    uint32_t entry_vertex_count;
    uint32_t chunk_base;
    uint32_t absolute_base;
    int face_count;
    /* Faces left ordered in ToriDraw_FaceOrder by es3_painter_sort_faces.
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

/*
 * Which pass a world face belongs to, and one pose's faces classified so. The
 * depth renderer's material table holds one ES3MaterialPose per baked pose;
 * the OSRS renderer, built on the same depth world, reads them through
 * es3_zbuffer_material.
 */
enum ES3WorldFacePass
{
    ES3_WORLD_FACE_SKIP = 0,
    ES3_WORLD_FACE_OPAQUE = 1,
    ES3_WORLD_FACE_CUTOUT = 2,
    ES3_WORLD_FACE_BLENDED = 3,
};

struct ES3MaterialPose
{
    uint8_t* face_passes;
    uint32_t face_count;
    uint32_t opaque_count;
    uint32_t cutout_count;
    uint32_t blended_count;
    /** Every face is opaque or cutout: the pose is one array range. */
    bool uniform;
    /** Post-TFA OSRS world records only: how many faces went to an arena's
     *  PROJECTOR stream (es3/es3_os241tfa_vertex.h), its binding and the
     *  index there of the first one's first vertex, and per face its rank
     *  among them (face rank r is vertices projector_first + 3r), or
     *  ES3_PROJECTOR_RANK_NONE for a face in the common stream (whose
     *  triplet there is degenerate for a projector face). NULL rank: none
     *  (every other pose of every renderer). */
    uint32_t projector_faces;
    uint32_t projector_binding;
    uint32_t projector_first;
    uint16_t* projector_rank;
};
#define ES3_PROJECTOR_RANK_NONE 0xFFFFu

/* Where face `face` of a placed pose is drawn from: its binding, and the
 * index there of its first vertex. */
static inline uint32_t
es3_face_first_vertex(
    const struct ES3ModelPlacement* placement,
    const struct ES3MaterialPose* material,
    uint32_t face,
    uint32_t* out_binding)
{
    if( material->projector_rank && material->projector_rank[face] != ES3_PROJECTOR_RANK_NONE )
    {
        *out_binding = material->projector_binding;
        return material->projector_first + 3u * (uint32_t)material->projector_rank[face];
    }
    *out_binding = placement->binding;
    return placement->absolute_base + face * 3u;
}

/* ---- the two world renderers ------------------------------------------- */

/*
 * Neither of the two composing renderers appears here beyond this block.
 * They do not call each other, the toolkit below does not call either of
 * them, and nothing in the toolkit tests which one is running -- selection
 * is by which entry point main.c calls, and that is all.
 *
 * TRSPK_Renderer_ES3{Painter,ZBuffer}_RenderFrame in three steps, for a lane that
 * needs to do something between them (the dual-core lane arms its worker
 * after the frame is begun and joins it before the frame is ended):
 *
 *   if( es3p_render_frame_begin(renderer) )
 *   {
 *       ToriRS_FrameBegin(frame);
 *       es3p_render_frame_commands(renderer, frame);
 *       ToriRS_FrameEnd(frame);
 *       es3p_render_frame_end(renderer);
 *       es3p_render_frame_prefill(renderer, render_start_us);
 *   }
 *
 * is exactly TRSPK_Renderer_ES3_PainterRenderFrame, and the es3z_ spelling is
 * exactly TRSPK_Renderer_ES3_ZBufferRenderFrame. (es3p_render_frame_prefill is
 * the Android painter's: the dual-core lane is its only other caller.)
 */
bool
es3p_render_frame_begin(struct TRSPK_Renderer_ES3* renderer);
void
es3p_render_frame_commands(struct TRSPK_Renderer_ES3* renderer, struct ToriRS_Frame* frame);
void
es3p_render_frame_end(struct TRSPK_Renderer_ES3* renderer);
void
es3p_render_frame_prefill(struct TRSPK_Renderer_ES3* renderer, uint64_t render_start_us);
bool
es3z_render_frame_begin(struct TRSPK_Renderer_ES3* renderer);
void
es3z_render_frame_commands(struct TRSPK_Renderer_ES3* renderer, struct ToriRS_Frame* frame);
void
es3z_render_frame_end(struct TRSPK_Renderer_ES3* renderer);

/* The depth renderer's own pieces, called only from its own file except
 * for the two teardown ones, which TRSPK_Renderer_ES3_Free reaches because the
 * handle is shared and a deallocator takes NULL. */
void
es3_zbuffer_setup_projection(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command);
void
es3_zbuffer_apply_world_states(struct TRSPK_Renderer_ES3* renderer);
void
es3_zbuffer_emit_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct ES3ModelPlacement* placement);

/*
 * The depth world's pieces the OSRS renderers compose from. The depth
 * renderer's own draw is the place steps below with the os1 bakes, then
 * es3_zbuffer_emit_model, which is es3_zbuffer_material, then
 * es3_zbuffer_queue_opaque, then its blended sort; the OSRS renderers bake
 * their own vertex and replace the last step (and, for two-pass models, the
 * one before it).
 */

/*
 * A DRAW_MODEL placed, in three steps around the renderer's own bakes:
 *   es3_zbuffer_place_begin         stage, pick, cull, face count, track and
 *                                   pose; false when nothing is drawn
 *   (the renderer's bakes)          trspk_bake_hold (a pose not baked and
 *                                   uploaded yet draws nothing); its dynamic bake
 *                                   (es3_zbuffer_dynamic_reuse/_keep around
 *                                   its arena bake); es3_zbuffer_place_static_world;
 *                                   the pose table, its track-pose and arena
 *                                   bakes, es3_zbuffer_pose_baked
 *   es3_zbuffer_place_end           the binding and bases; false when the bake
 *                                   failed
 */
bool
es3_zbuffer_place_begin(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    struct ES3ModelPlacement* out);
/** 1 placed in the drawn world build, 0 not in it, -1 skip the draw. */
int
es3_zbuffer_place_static_world(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    struct ES3ModelPlacement* placement,
    uint32_t* out_vertex_base);
bool
es3_zbuffer_place_end(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelPlacement* placement,
    uint32_t binding,
    uint32_t vertex_base);
/** A dynamic model's pose from the pose pool (UINT32_MAX when not there), and
 *  the key to keep the renderer's own bake under. */
uint32_t
es3_zbuffer_dynamic_reuse(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    struct TRSPK_PoseKey* key,
    bool* keyed);
void
es3_zbuffer_dynamic_keep(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    const struct TRSPK_PoseKey* key,
    bool keyed,
    uint32_t vertex_base);
/** A static element drawn with a track its ANIM_LOAD never announced:
 *  announce it now, as that load would have. */
void
es3_zbuffer_announce_from_draw(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index);
/** MODEL_LOAD's first half: the element's old poses and their materials
 *  dropped. The renderer then bakes the model into its arena. */
void
es3_zbuffer_model_drop(struct TRSPK_Renderer_ES3* renderer, int element_id);

/** The placed pose's faces, classified (cached per retained pose,
 *  reclassified every draw for a dynamic one). NULL when the model cannot be
 *  classified or the classification is for another face count. */
const struct ES3MaterialPose*
es3_zbuffer_material(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct ES3ModelPlacement* placement);

/** Queue the placed pose's opaque and cutout faces for the depth-order
 *  independent half of the pass: one array range when the pose is uniform,
 *  index buckets per binding otherwise. */
void
es3_zbuffer_queue_opaque(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3ModelPlacement* placement,
    const struct ES3MaterialPose* material);

/** Every command that is not BEGIN_3D, END_3D, DRAW_MODEL or MODEL_LOAD, as
 *  the depth renderer handles it: the retained store (and its material
 *  tables), the world builds, and the 2D commands. Asserts on those four. */
void
es3_zbuffer_dispatch_retained(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand* command);

/** The depth world's world-build record bake: bake, then classify into the
 *  build's material table. What es3_world_prefill takes on the depth path. */
void
es3_zbuffer_world_record_bake(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

/* The OSRS renderers' state (platform_web_renderer_webgl2_os235sailing.c,
 * _os241tfa.c). Deallocators, reached from TRSPK_Renderer_ES3_Free for the
 * same reason es3_zbuffer_destroy is. */
void
es3_os235sailing_destroy(struct TRSPK_Renderer_ES3* renderer);
void
es3_os241tfa_destroy(struct TRSPK_Renderer_ES3* renderer);

/*
 * The dispatch loop's per-command prefetch, for a lane that runs its own
 * loop: the element ids of the next three DRAW_MODEL commands (or -1),
 * nearest first. es3_render_frame_commands feeds it the frame's own
 * lookahead; the dual-core lane feeds it the commands sitting in its ring.
 * One line class per distance: the pose table's element row at +3, its
 * track's vertex-base array at +2, the static batch's entry at +1.
 */
void
es3_prefetch_ahead_ids(
    struct TRSPK_Renderer_ES3* renderer,
    int id_plus1,
    int id_plus2,
    int id_plus3);

/* The depth state itself. es3_zbuffer_create is called by
 * TRSPK_Renderer_ES3_ZBufferInit alone; es3_zbuffer_destroy is a deallocator and
 * takes a renderer that never had one. */
bool
es3_zbuffer_create(struct TRSPK_Renderer_ES3* renderer);
void
es3_zbuffer_destroy(struct TRSPK_Renderer_ES3* renderer);

/** Clear the depth buffer, scissored to the world viewport. */
void
es3_zbuffer_begin_pass(struct TRSPK_Renderer_ES3* renderer);

/** Depth/blend state for the opaque or the blended half of the sequence. */
void
es3_zbuffer_apply_pass_states(struct TRSPK_Renderer_ES3* renderer, bool blended_pass);

/** Push the frame's opaque work onto the draw sequence: the coalesced array
 *  ranges first (the bulk of the static world), then the per-page index
 *  buckets. */
void
es3_zbuffer_flush_opaque(struct TRSPK_Renderer_ES3* renderer);

/** Push the deferred blended submissions, back to front, after the opaque
 *  ones. */
void
es3_zbuffer_end_pass(struct TRSPK_Renderer_ES3* renderer);

void
es3_zbuffer_report_memory(struct TRSPK_Renderer_ES3* renderer);

/** Drop pass-scoped queues. Runs on every end-of-3D, including early exits. */
void
es3_zbuffer_reset_pass(struct TRSPK_Renderer_ES3* renderer);

/* Retained-geometry notifications. The depth path caches a per-pose material
 * classification beside TRSPK's pose tables and uses these to stay in step.
 * Only the depth renderer's own file calls them, so each one asserts its
 * state rather than testing for it. */
void
es3_zbuffer_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
es3_zbuffer_element_dropped(struct TRSPK_Renderer_ES3* renderer, int element_id);
void
es3_zbuffer_track_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index);
/* The projector run a pose of `slot`'s build has now (its first slot in the
 * build and its face count), or UINT32_MAX and 0: what a bake into the same
 * reservation may take again. */
void
es3_zbuffer_batch_pose_projector_run(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_slot,
    uint32_t* out_faces);
/* A Post-TFA world record's projector faces (es3_os241tfa_vertex.h), noted
 * on the pose es3_zbuffer_batch_pose_baked just classified: `count` faces from
 * vertex `first` of `binding`, `rank` (face_count entries) taken over. With
 * count 0 the pose has none and `rank` is NULL. */
void
es3_zbuffer_batch_pose_projector(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t count,
    uint32_t binding,
    uint32_t first,
    uint16_t* rank);
void
es3_zbuffer_batch_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
/* The zoned world's (core/trspk_zone.h; the WebGL2 depth world): a zone's
 * record classified as it is baked into the build table, its Post-TFA
 * projector faces noted (`binding` a zone projector binding, `first` the run's
 * index there), the classes of a zone's records forgotten when it goes, and
 * the depth path's whole zone bake (os1, then classified). */
void
es3_zbuffer_zone_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle);
void
es3_zbuffer_zone_pose_projector(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t count,
    uint32_t binding,
    uint32_t first,
    uint16_t* rank);
void
es3_zbuffer_zone_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone);
void
es3_zbuffer_zone_record_bake(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);
/** A world build (the drawn one or the stage) is about to be dropped or
 *  rewritten: forget the depth materials of every pose it holds. */
void
es3_zbuffer_batch_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot);
/** The stage and the drawn build changed places: so do their materials. */
void
es3_zbuffer_batch_swapped(struct TRSPK_Renderer_ES3* renderer);


/* ---- the toolkit the two renderers compose from ------------------------- */

/*
 * One line of the TORIRS_ES3_DEBUG census. TORIRS_REPORT rather than
 * TORIRS_LOG: the reader asked for it by setting the variable, so it must
 * survive an optimized build. The lane decides where stderr goes -- the
 * console on the desktop and in the browser, logcat on Android.
 */
#define es3_report_line(fmt, ...) TORIRS_REPORT(fmt "\n", __VA_ARGS__)

#if defined(TORIRS_PLACEMENT_CAPTURE)
int
es3_static_resolve_recorded(
    const struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ES3StaticPrimary* out);
void
es3_placement_capture_end(void);
#else
#define es3_static_resolve_recorded es3_static_resolve
#endif

#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
extern uint32_t g_chain_pass;
void
es3_chain_capture(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command);
#endif

/*
 * What a world pass does with a build's baked vertices once they are on the
 * GPU (es3_init_gl): RELEASED, nothing reads them back, so a build's pages are
 * given back as they go up and a GPU loss re-bakes from the records
 * (TRSPK_BakeCaps::free_after_upload); KEPT, the pass reads its CPU copy, so
 * the copy stays and a loss re-sends it. Every ES3 pass releases: the painter
 * too, which indexes a build where it was baked and reads only its vertex
 * count (logs/taskq/world_cpu_copy/NOTES.md).
 */
enum ES3WorldCopy
{
    ES3_WORLD_COPY_RELEASED,
    ES3_WORLD_COPY_KEPT,
};

/*
 * The GL context, the programs, the atlas, the UI unit and the attribute
 * state. `depth_bits`, `world_pass` and `world_copy` are data, not a test:
 * the painter asks for 0 and "painter", the depth renderer for 16 and
 * "depth-buffered"; both release their copy.
 */
bool
es3_init_gl(
    struct TRSPK_Renderer_ES3* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    int depth_bits,
    char const* world_pass,
    enum ES3WorldCopy world_copy);

/*
 * A renderer's world programs: one vertex stage over four fragment stages
 * (plain, cutout, and their fast twins). Each renderer names its own set with
 * es3_set_world_shaders before es3_init_gl, which links what it is given; the
 * WebGL2 core defines the three sets. The vertex the stage reads is the
 * renderer's own (os1, os235sailing, os241tfa).
 */
struct ES3WorldShaders
{
    const char* vertex;
    const char* plain;
    const char* cutout;
    const char* fast_plain;
    const char* fast_cutout;
};

extern const struct ES3WorldShaders es3_world_shaders_os1;
extern const struct ES3WorldShaders es3_world_shaders_os235sailing;
extern const struct ES3WorldShaders es3_world_shaders_os241tfa;

void
es3_set_world_shaders(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3WorldShaders* shaders);

/* The frame's surface, in two halves with the composing renderer's choice of
 * framebuffer between them. @see es3p_begin_frame. */
bool
es3_frame_surface_begin(struct TRSPK_Renderer_ES3* renderer, bool allow_offscreen);
void
es3_frame_surface_clear(struct TRSPK_Renderer_ES3* renderer, bool clear_to_black_only);

/* Client scaling's offscreen target. The colour half is unconditional; a
 * renderer that reads depth follows it with the depth half, which is
 * idempotent because rebuilding the colour target is what drops it. */
void
es3_scale_target_ensure(struct TRSPK_Renderer_ES3* renderer);
void
es3_scale_target_ensure_depth(struct TRSPK_Renderer_ES3* renderer);
void
es3_scale_target_destroy_buffers(struct TRSPK_Renderer_ES3* renderer);
void
es3_scale_target_present(struct TRSPK_Renderer_ES3* renderer);

/** TORIRSRC_WORLD_HOLD on the rectangle the pass's BEGIN_3D opened
 *  (world_viewport): keep its pixels, or draw the kept ones there. */
void
es3_world_hold(
    struct TRSPK_Renderer_ES3* renderer,
    enum ToriRS_WorldHoldOp op);

/** TORIRS_ES3_READBACK=path: one finished frame to a .bmp. No-op unset. */
void
es3_frame_readback(struct TRSPK_Renderer_ES3* renderer);
/* The frame's end, for a renderer that keeps the census (the painter): its
 * census summed, and the black-world and black-frame watches' verdicts
 * (core/trspk_world_watch.h). */
void
es3_frame_census_end(struct TRSPK_Renderer_ES3* renderer);
/* One draw of a sequence item into this frame's census, by what it drew
 * from: the drawn world build's arenas, the frame stream (actors), or a
 * retained group's buffer. */
static inline void
es3_census_draw(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding)
{
    if( es3_binding_is_world(binding) )
        renderer->census.world++;
    else if( binding == ES3_FRAME_STREAM_BINDING )
        renderer->census.actor++;
    else
        renderer->census.arena++;
}

/** The world viewport back to the letterbox, after a 3D pass. */
void
es3_set_letterbox_viewport(struct TRSPK_Renderer_ES3* renderer);

/** The boot bar's caption, through the same font path a frame uses. */
void
es3_draw_boot_caption(
    struct TRSPK_Renderer_ES3* renderer,
    int caption_font_id,
    char const* caption);

/* The per-command lookahead es3{p,z}_render_frame_commands feeds. */
void
es3_prefetch_ahead(struct TRSPK_Renderer_ES3* renderer, const struct ToriRS_Frame* frame);

/** Column-major 4x4 multiply: out = a * b. The world pass's only matrix
 *  arithmetic, and the same in both renderers. */
void
es3_mat4_multiply(const float* a, const float* b, float* out);

/** Bind a vertex array object through the state cache. */
void
es3_bind_vao(struct TRSPK_Renderer_ES3* renderer, GLuint vao);

/* Per-frame GL bookkeeping. */
void
es3_update_letterbox(struct TRSPK_Renderer_ES3* renderer, bool allow_offscreen);
void
es3_state_reset(struct TRSPK_Renderer_ES3* renderer);
void
es3_stream_sets_begin_frame(struct TRSPK_Renderer_ES3* renderer);
void
es3_reset_group(struct ES3ModelGroup* group);
/* A scene reset: the group emptied AND its storage given back -- the arena's
 * pages to the pool, its GPU buffer to ES3_GPU_BUFFER_INIT -- so the next
 * region is made of them. es3_reset_group keeps the storage, for the
 * per-frame group. */
void
es3_release_group(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group);
uint32_t
es3_stream_set_append(
    struct ES3StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const void* data,
    uint32_t bytes,
    bool index_stream);

/* Textures. */
bool
es3_load_texture_object(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture);
void
es3_unload_texture(struct TRSPK_Renderer_ES3* renderer, int texture_id);

/* ---- the retained model store ------------------------------------------ */

/*
 * The atlas side of one baked face (es3_bake_face_atlas): its tile, scroll
 * bytes, triangle config and three local uvs. Shared by every renderer's
 * bake; only the vertex each writes it into differs.
 */
struct ES3FaceAtlas
{
    uint8_t tile_col;
    uint8_t tile_row;
    uint8_t anim_u;
    uint8_t anim_v;
    int config;
    float u[3];
    float v[3];
};

void
es3_bake_face_atlas(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_ToriDrawBakeFaceVerts* face,
    struct ES3FaceAtlas* out);

/*
 * Write one posed model into `vbo` at `vertex_base`, in the os1 lane's
 * vertex (the 16-byte TRSPK_VertexGLES2V16): the painter's and the depth
 * renderer's bake.
 *
 * `ordered_painter` says the caller is writing an ACTOR into the frame
 * stream in `face_order`'s order -- the painter renderer's one case, and
 * the caller's knowledge, not something the bake may go looking for. It
 * selects the specialised untextured encoder; false takes the generic
 * writer, which is what every retained bake wants.
 */
bool
es3_bake_pose_vertices_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    const int* face_order,
    int order_count,
    bool ordered_painter);

/*
 * An arena bake, in three steps every renderer shares around its own bake:
 * es3_arena_reserve (a slot for the pose; UINT32_MAX when there is none),
 * the renderer's bake at that base, es3_arena_commit (the pose table names
 * it). es3_bake_into_arena_os1 is the three with the os1 bake.
 */
uint32_t
es3_arena_reserve(
    struct ES3ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    bool update_pose_table);
void
es3_arena_commit(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t vertex_base,
    bool update_pose_table);

/** Bake one pose into `group`'s arena, os1. UINT32_MAX when it could not be. */
uint32_t
es3_bake_into_arena_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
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
es3_model_unload(struct TRSPK_Renderer_ES3* renderer, int element_id);
bool
es3_animation_track_unload(struct TRSPK_Renderer_ES3* renderer, int element_id, int anim_index);

/** Whether ANIM_LOAD's command can be baked, and which track it names. */
bool
es3_animation_load_check(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int* out_anim_index);

/** One frame of that animation, posed at render scale. Never NULL; free it
 *  with ToriDraw_ModelFree. */
struct ToriDraw_Model*
es3_animation_pose_frame(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int frame);

void
es3_apply_animation(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command);

/*
 * The world build. es3_world_begin drops whatever was there and starts a new
 * one; es3_world_add records one pose of it (or of the stage, by batch id);
 * es3_batch_end makes it drawable and sizes its buffers; es3_world_clear
 * drops the builds the scene says to. es3_world_stage_begin and
 * es3_world_swap are the background rebuild's (see TRSPK_WorldBuild). The
 * depth path wraps them with its material hooks.
 *
 * A record is baked by es3_world_record_bake_os1. The paths bake through a
 * function of this type -- the painter passes es3_world_record_bake_os1 itself,
 * the depth path its own that also classifies the pose -- so nothing here
 * asks which path is running.
 */
typedef void (*ES3WorldRecordBake)(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

void
es3_world_begin(struct TRSPK_Renderer_ES3* renderer, int batch_id);
void
es3_world_add(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated);
void
es3_world_clear(
    struct TRSPK_Renderer_ES3* renderer,
    int batch_id,
    bool clear_all,
    bool scene_reset);
void
es3_batch_end(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command);
void
es3_world_stage_begin(struct TRSPK_Renderer_ES3* renderer, int batch_id);
void
es3_world_swap(struct TRSPK_Renderer_ES3* renderer, int batch_id);

/** Bake record `record` of `slot` into its build, os1: what BATCH3D_*_ADD
 *  baked on arrival before the bake was deferred. Another vertex's renderer
 *  takes the record with trspk_world_record_take and bakes it itself. */
void
es3_world_record_bake_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

/** After the frame is drawn: what is left of the builds' bake takes the
 *  frame's budget (trspk_world_build_slice_us), the drawn build's first --
 *  the records this frame's draws asked for, then the rest in arrival order
 *  -- then the stage's, whose baked span goes to stage_gpu in the same
 *  slice; a stage baked and uploaded whole is reported prepared.
 *  `render_start_us`: PlatformWindow_TicksUs at the render's start. */
void
es3_world_prefill(
    struct TRSPK_Renderer_ES3* renderer,
    uint64_t render_start_us,
    ES3WorldRecordBake bake);

/*
 * THE ZONED WORLD (core/trspk_zone.h), the WebGL2 core's (the GLES3 lane
 * still takes the world build above). The composing renderer names its
 * record bake -- its vertex, at the record's zone-local position, into the
 * scratch it is handed -- and what it forgets when a zone goes, once, at its
 * Init; dispatches ZONE_BEGIN / _END / _DROP / WORLD_PRESENT to
 * es3_zone_command and a zoned add to es3_zone_add; and places a static draw
 * with es3_zone_place before its other paths. The bake, the upload into the
 * zone's buffer, the hold and the present are the shared module's.
 */
typedef void (*ES3ZoneRecordBake)(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);
typedef void (*ES3ZoneDropped)(struct TRSPK_Renderer_ES3* renderer, uint32_t zone);

void
es3_zone_set_bake(
    struct TRSPK_Renderer_ES3* renderer,
    ES3ZoneRecordBake bake,
    ES3ZoneDropped dropped);
void
es3_zone_command(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand* command);
void
es3_zone_add(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated);
/** A static draw of (element, track, pose) from a presented zone: true with
 *  the zone's binding, the record's first vertex in the zone's buffer and its
 *  vertex count; false when no zone holds it (the other paths). Asked after
 *  trspk_bake_hold, which held it if its zone is not up. */
bool
es3_zone_place(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_vertex_base,
    uint32_t* out_vertex_count);
/** The os1 record bake into a zone (the painter's; the depth path wraps it). */
void
es3_zone_record_bake_os1(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base);

/** ANIM_LOAD accepted by es3_animation_load_check: the track is announced,
 *  not baked (each pose is baked by a track-pose bake on first draw). */
void
es3_animation_announce(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int anim_index);

/** The posed model an announced track wants for this draw (NULL when none
 *  matches), and the track (its announced id and placement) to bake it
 *  under. The caller bakes it into the static arena and frees it. */
struct ToriDraw_Model*
es3_track_pose_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    const struct TRSPK_AnimTrack** out_track);

/** A draw's pose from its element's announced track, baked (os1) into the
 *  static arena now -- the first draw that asks for it -- and recorded in the
 *  pose table. False when no announced track matches the draw. On true,
 *  *out_baked is the posed model the bake read (the depth path classifies
 *  it); the caller frees it with ToriDraw_ModelFree. */
bool
es3_bake_track_pose_os1(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base,
    struct ToriDraw_Model** out_baked);
/** Reclaim the retained arena's unloaded ranges. Between frames only: the
 *  frame's draw sequence holds vertex bases into it. */
void
es3_compact_static_group(struct TRSPK_Renderer_ES3* renderer);

/** Push the per-frame stream's vertices to the GPU. */
void
es3_frame_stream_upload(struct TRSPK_Renderer_ES3* renderer);

/** The world atlas, uploaded if anything in it changed. */
bool
es3_upload_atlas(struct TRSPK_Renderer_ES3* renderer);

/* ---- core services both world paths draw on ------------------------------ */

/** Grow renderer->model_indices to hold at least `needed` U32 indices. */
bool
es3_reserve_model_indices(struct TRSPK_Renderer_ES3* renderer, uint32_t needed);

/* Per-frame queues that grow by doubling (the index staging, the z-buffer's
 * pass queues) are freed, empty, every this many resets -- 10 s at 60 Hz --
 * and regrow within a frame to what the scene in view asks for. */
#define ES3_QUEUE_TRIM_RESETS 600u

/* The draw sequence (see struct ES3DrawItem). */
void
es3_sequence_reset(struct TRSPK_Renderer_ES3* renderer);
/* Write an RGBA rectangle into an atlas: its CPU copy while it has one, else
 * its texture (the copy is released after the first upload). */
bool
es3_atlas_write(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_Atlas* atlas,
    GLuint texture,
    uint32_t x,
    uint32_t y,
    uint32_t w,
    uint32_t h,
    const uint8_t* rgba,
    uint32_t stride_bytes);
void
es3_sequence_push_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    const uint32_t* indices,
    uint32_t index_count);
/** es3_sequence_push_indexed, writing only the buffers `writes` names
 *  (ES3_WRITES_*). The OSRS renderer's two-pass models; the WebGL2 core
 *  only. */
void
es3_sequence_push_indexed_writes(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    unsigned writes,
    const uint32_t* indices,
    uint32_t index_count);
/* The two halves of es3_sequence_push_indexed for a caller that writes its
 * indices in place: reserve returns room for `index_count` indices at the
 * staging tail (the pointer is valid until the next reserve); commit records
 * the draw over exactly that many, merging with the open item as the push
 * does. Saves the copy: the painter writes ~1,000 index runs a frame. */
uint32_t*
es3_sequence_reserve_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t index_count);
void
es3_sequence_commit_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    uint32_t index_count);
void
es3_sequence_push_array(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t first,
    uint32_t count,
    bool cutout,
    bool blended);
/** Upload the staged indices once and issue every item in order. */
void
es3_sequence_draw(struct TRSPK_Renderer_ES3* renderer);

/** Reserve `vertex_count` vertices at the end of the frame stream; returns
 *  the first one's index. The CPU copy is renderer->frame_stream_cpu. */
uint32_t
es3_frame_stream_reserve(struct TRSPK_Renderer_ES3* renderer, uint32_t vertex_count);

/** Push every dirty vertex buffer (groups and batch pages) to the GPU.
 *  False means the frame cannot draw the world. */
bool
es3_upload_geometry(struct TRSPK_Renderer_ES3* renderer);

/** Bind `binding`'s world-layout vertex array object. No-op when already
 *  bound. False if the binding has no GPU buffer yet. */
bool
es3_bind_stream(struct TRSPK_Renderer_ES3* renderer, uint32_t binding);
/** The WebGL2 core's: the same, in each vertex's layout -- os1 (painter, depth
 *  renderer), os235sailing, os241tfa. Each renderer calls its own. */
bool
es3_bind_stream_os1(struct TRSPK_Renderer_ES3* renderer, uint32_t binding);
bool
es3_bind_stream_os235sailing(struct TRSPK_Renderer_ES3* renderer, uint32_t binding);
bool
es3_bind_stream_os241tfa(struct TRSPK_Renderer_ES3* renderer, uint32_t binding);
/* The constant a disabled Post-TFA attribute reads: zero (es3_init_gl). */
void
es3_world_attrib_constants(void);

/** Bind an array buffer through the state cache (no-op when already bound;
 *  invalidates the attribute layout when it changes). */
void
es3_bind_array_buffer(struct TRSPK_Renderer_ES3* renderer, GLuint buffer);

/** Drain glGetError, logging each with `where`; false when there was one. */
bool
es3_check_error(const char* where);

/** What the lane named this renderer, for the core's own log lines. */
char const*
es3_log_name(void);

/** The CPU side of a binding: its vertices and triangle configs. */
bool
es3_binding_cpu_source(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    const struct TRSPK_VBO** out_vbo,
    const struct TRSPK_Triangles** out_triangles);

/** Upload the world pass's shared uniform block (matrix, texture clock,
 *  world_block_osrs_depth, the eye). Once per pass, before any world draw. */
void
es3_world_block_upload(struct TRSPK_Renderer_ES3* renderer);

void
es3_use_world_program(struct TRSPK_Renderer_ES3* renderer, bool cutout);

/* Cached GL state setters. */
void
es3_set_blend(struct TRSPK_Renderer_ES3* renderer, bool enabled);
void
es3_set_depth(struct TRSPK_Renderer_ES3* renderer, bool test, bool write);
void
es3_set_cull(struct TRSPK_Renderer_ES3* renderer, bool enabled);
void
es3_set_scissor(struct TRSPK_Renderer_ES3* renderer, const struct ES3Rect* rect);
void
es3_bind_texture0(struct TRSPK_Renderer_ES3* renderer, GLuint texture);
void
es3_bind_texture1(struct TRSPK_Renderer_ES3* renderer, GLuint texture);
void
es3_use_program(struct TRSPK_Renderer_ES3* renderer, const struct ES3Program* program);

/* ---- what the UI unit implements for the core --------------------------- */

void
es3_ui_init_state(struct TRSPK_Renderer_ES3* renderer);
bool
es3_ui_create_gl(struct TRSPK_Renderer_ES3* renderer);
void
es3_ui_destroy_gl(struct TRSPK_Renderer_ES3* renderer);
void
es3_ui_free(struct TRSPK_Renderer_ES3* renderer);
void
es3_ui_report_memory(struct TRSPK_Renderer_ES3* renderer);

void
es3_begin_2d(struct TRSPK_Renderer_ES3* renderer);
void
es3_end_2d(struct TRSPK_Renderer_ES3* renderer);
/** Every 2D draw recorded so far reaches the GPU: the open batch is closed
 *  and, on the deferred arm, the pass's records are uploaded and issued.
 *  Call before deleting or rewriting anything a recorded draw samples. */
void
es3_ui_flush(struct TRSPK_Renderer_ES3* renderer);
void
es3_ui_batch_reset(struct TRSPK_Renderer_ES3* renderer);

/** Immediate solid rectangle in logical coordinates, outside any 2D pass
 *  (the boot bar). */
void
es3_draw_solid_rect(
    struct TRSPK_Renderer_ES3* renderer,
    int logical_x,
    int logical_y,
    int width,
    int height,
    uint32_t argb);

void
es3_ui_draw_sprite(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Sprite* command);
void
es3_ui_draw_clear_rect(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_ClearRect* command);
void
es3_ui_draw_fill_rect(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_FillRect* command);
void
es3_ui_draw_line(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Line* command);
void
es3_ui_draw_font(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Font* command);
void
es3_ui_draw_model_widget(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_ModelWidget* command);
void
es3_ui_polygon_begin(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_PolygonBegin* command);
void
es3_ui_polygon_point(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_PolygonPoint* command);
void
es3_ui_polygon_end(struct TRSPK_Renderer_ES3* renderer);
void
es3_ui_sprite_invalidate(struct TRSPK_Renderer_ES3* renderer, int scene_id);
void
es3_ui_font_load(struct TRSPK_Renderer_ES3* renderer, int font_id, struct ToriDraw_Font* font);
void
es3_ui_font_unload(struct TRSPK_Renderer_ES3* renderer, int font_id);

/* ---- what the core exposes to the UI unit ------------------------------- */

/** Append `bytes` to this frame's 2D stream buffer; returns the byte offset
 *  they landed at, with renderer->ui_vbo left bound as the array buffer.
 *  `earlier_appends_drawn`: every byte appended to the 2D stream earlier
 *  this frame has already had its draw ISSUED (the immediate 2D path draws
 *  right after each append). Growth of the store may then orphan it; when
 *  false, growth is only allowed at offset 0 (see es3_stream_set_append). */
uint32_t
es3_ring_upload(
    struct TRSPK_Renderer_ES3* renderer,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn);

/** Point the attributes at a UI-layout stream (the ring) at `byte_offset`;
 *  the rotmask variant adds the mask coordinate attribute. Both are no-ops
 *  when the attributes already point there. */
void
es3_bind_ui_stream(struct TRSPK_Renderer_ES3* renderer, uint32_t byte_offset);
void
es3_bind_rotmask_stream(struct TRSPK_Renderer_ES3* renderer, uint32_t byte_offset);

/** Grow renderer->upload_stage (the packed-row texture staging buffer) to at
 *  least `needed` bytes. Shared by the atlas and rotmask uploads. */
void
es3_reserve_upload_stage(struct TRSPK_Renderer_ES3* renderer, size_t needed);

/** The rotmask source generation (TRSPK_Renderer_ES3_RotmaskSourceChanged): the
 *  count of times the sprites behind a rotmask slot were rewritten in place. */
uint32_t
es3_rotmask_source_generation(void);

/** Convert a logical-space rectangle to a framebuffer scissor rectangle,
 *  clamped to the letterbox. False when nothing survives. */
bool
es3_scissor_rect(
    const struct TRSPK_Renderer_ES3* renderer,
    int logical_x,
    int logical_y,
    int logical_width,
    int logical_height,
    struct ES3Rect* out);

/** Atlas services the widget path needs. */
int
es3_texture_slot(struct TRSPK_Renderer_ES3* renderer, int tex_id);
int
es3_ensure_texture(struct TRSPK_Renderer_ES3* renderer, int tex_id);
bool
es3_upload_atlas(struct TRSPK_Renderer_ES3* renderer);
void
es3_map_atlas_uv(int slot, float local_u, float local_v, float* out_u, float* out_v);

/** The 2D (and world) blend function: straight-alpha "over" for colour,
 *  alpha accumulating as a + dst*(1-a). On the frame's own target the alpha
 *  channel is never shown; in the interface layer, cleared to transparent
 *  black, the pair leaves premultiplied colour and coverage behind, which is
 *  what makes the layer filterable without dark fringes. */
void
es3_blend_func_default(void);

/** Point the attributes at the clip-space present quad (six UI-layout
 *  vertices, v = 0 at the bottom), creating it on first use. */
void
es3_bind_present_quad(struct TRSPK_Renderer_ES3* renderer);

/** RGBA bytes in memory order from a ToriDraw ARGB word. */
static inline uint32_t
es3_argb_to_rgba_bytes(uint32_t argb)
{
    return (argb & 0xff00ff00u) | ((argb >> 16) & 0xffu) | ((argb & 0xffu) << 16);
}

static inline int
es3_clampi(int value, int low, int high)
{
    if( value < low )
        return low;
    if( value > high )
        return high;
    return value;
}

#endif
