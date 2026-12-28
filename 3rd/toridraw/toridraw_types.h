#ifndef TORIDRAW_TYPES_H
#define TORIDRAW_TYPES_H

#include "impl/projection/projection.scalar_reference.h"
#include "graphics/zdepth.h"
#include "toridraw_face_infos.h"
#include "toridraw_intrusive_list.h"
#include "toridraw_texture_mapping.h"

#include <stdbool.h>
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef int16_t faceint_t;
typedef int16_t vertexint_t;

/*
 * Every vertex array a projection kernel reads starts on this boundary. The
 * armv7 kernel loads four vertexint_t at a time with an 8-byte alignment hint
 * (projection.perspective.prepared.neon32.impl.h) and takes SIGBUS on anything
 * less; arm64, x86 and wasm do not care, which is why only the phone saw it
 * when a packed block once carved them at 4-byte offsets. A block that carves
 * vertex arrays rounds each one up to this (world_decode_tile.c,
 * td_wire_slice, ToriDraw_SharedFacesStoreClone), and the projection asserts it
 * on every platform before a kernel runs.
 */
#define TORIDRAW_VERTEX_ARRAY_ALIGN 8u
#define TORIDRAW_VERTEX_ARRAY_ALIGNED(p)                                                           \
    ((((uintptr_t)(const void*)(p)) & (uintptr_t)(TORIDRAW_VERTEX_ARRAY_ALIGN - 1u)) == 0)
typedef uint16_t hsl16_t;
typedef uint8_t alphaint_t;
typedef uint16_t boneint_t;

/*
 * The priority partition's thirteen band slices (ToriDraw_Scene::sm_prio_faces):
 * where band `prio` begins, in faces. Every reader and writer of the slices
 * goes through this, so the layout has one owner.
 *
 * The pad is a measured null. Without it the slices sit max_faces * 2 bytes
 * apart -- 16 KB at the 8192-face profile, a multiple of the L1's 4 KB way
 * (Krait 300: 16 KB, 4-way, 64 B lines, sets by VA[11:6]) -- so every band's
 * write cursor shares one L1 set, and a model with faces in five or more
 * bands would evict a cursor line on each band change. Staggering the slices
 * by three lines (pad 96) against no pad, arms alternating in one launch on
 * the phone (TORIRS_GLES2_DUALCORE_PRIO_PAD_AB=96,0, kr14, 2026-09-03):
 * draw CPU 14.35..15.09 against 14.49..14.90 ms/frame, worker 6.36..6.48
 * against 6.15..6.66, five pairs, no direction. The varied-priority models
 * (226 a frame) evidently occupy too few bands at once for the 4-way set to
 * matter. Left at 0; the allocation is sized for the full pad so the A/B
 * stays runnable.
 */
#define TORIDRAW_PRIO_SLICE_PAD 96
#define TORIDRAW_PRIO_SLICE_PAD_DEFAULT 0
#define TORIDRAW_PRIO_SLICES 13

/* The pad in effect: TORIDRAW_PRIO_SLICE_PAD_DEFAULT unless an A/B has set
 * it, at most TORIDRAW_PRIO_SLICE_PAD (what the allocation is sized for).
 * Between frames only. */
extern int g_toridraw_prio_slice_pad;

static inline int
toridraw_prio_slice_base(int max_faces, int prio)
{
    return prio * (max_faces + g_toridraw_prio_slice_pad);
}

/* Faces to allocate for all thirteen slices. */
static inline size_t
toridraw_prio_slices_len(int max_faces)
{
    return (size_t)TORIDRAW_PRIO_SLICES * (size_t)(max_faces + TORIDRAW_PRIO_SLICE_PAD);
}

/** Map dat2 raw per-face texture coord to renderer form (-1 = none, else PNM index). */
static inline faceint_t
ToriDraw_NormalizeFaceTextureCoord(int raw, int textured_face_count)
{
    int const idx = raw & 255;
    if( idx == 255 )
        return -1;
    if( textured_face_count <= 0 || idx >= textured_face_count )
        return -1;
    return (faceint_t)idx;
}

/** Sentinels for channel C in lit face colors; lightness=127 is never produced by lighting. */
#define TORIDRAWHSL16_HIDDEN ((hsl16_t)0xFFFF)
#define TORIDRAWHSL16_FLAT ((hsl16_t)0xFF7F)

/* TORIDRAW_SCREEN_X_NEAR_CLIPPED and its nudge live in graphics/projection.h,
 * with the kernels that write them; included above via that header. */

struct ToriDraw_BoundsCylinder
{
    int center_to_top_edge;
    int center_to_bottom_edge;
    int min_y;
    int max_y;
    int radius;

    // TODO: Name?
    // - Max extent from model origin.
    // - Distance to farthest vertex?
    int min_z_depth_any_rotation;
};

/** The box over the model's own projected vertices, dilated by the pick slop;
 *  see toridraw_projected_bound. (Kinds 0 and 1 were the cylinder boxes the
 *  fast cull and the eight-corner bound used to write; neither exists now.) */
#define TORIDRAW_AABB_KIND_VERTICES 2

struct ToriDraw_AABB
{
    int kind;
    int min_screen_x;
    int min_screen_y;
    int max_screen_x;
    int max_screen_y;
};

struct ToriDraw_Normal
{
    int16_t x;
    int16_t y;
    int16_t z;
    uint16_t face_count;
    uint8_t merged;
};

struct ToriDraw_Normals
{
    struct ToriDraw_Normal* vertex_normals;
    int vertex_normals_count;

    struct ToriDraw_Normal* face_normals;
    int face_normals_count;

    /** Allocated length of the two arrays, which a recycled block keeps while
     *  `*_count` drops to what the current model actually uses. Only
     *  `ToriDraw_NormalsNew` / `ToriDraw_NormalsFree` may touch these -- they
     *  are what lets a freed block be handed to a smaller model without
     *  reallocating, and reading `*_count` as the capacity would then walk off
     *  the end of a block that is genuinely larger than it claims. */
    int vertex_normals_cap;
    int face_normals_cap;
};

struct ToriDraw_Bones
{
    int bones_count;
    boneint_t** bones;
    boneint_t* bones_sizes;
};

/**
 * Draw this model's faces through the depth-tested kernels instead of relying
 * on the depth sort alone.
 *
 * Opt-in, and deliberately per model rather than per scene: the painter's sort
 * is what the content was authored against, and it is right for the
 * overwhelming majority of models. It is wrong for a model whose parts
 * genuinely interpenetrate — a wing through a body, a jaw through a skull —
 * because no single order over whole faces can express "these two triangles
 * each occlude the other". Those models set this and get the per-pixel answer.
 *
 * Setting it makes the model reset the scene's z-buffer before it draws, so the
 * depth test only ever resolves this model against itself and nothing changes
 * about how it layers against the rest of the scene. See graphics/zdepth.h.
 *
 * It ALSO drops the model's face render priorities at sort time
 * (toridraw_render.u.c). The two cannot both decide a pixel and the priority
 * would win: a priority pins a face into a draw band regardless of depth, which
 * is exactly the painter's-algorithm crutch this flag replaces. A model that
 * kept both would be depth-tested only within a band, i.e. would give the
 * priority's answer while paying for the depth test.
 *
 * Requires the scene to carry the buffer: TORIDRAW_SCENE_MODEL_ZBUFFER at
 * ToriDraw_SceneNew, or an explicit ToriDraw_SceneZBufferResize. With no buffer
 * the flag is inert and the model draws exactly as it did before.
 */
#define TORIDRAW_MODEL_FLAG_ZBUFFER ((uint8_t)(1u << 0))

/**
 * Drop this model's face render priorities at sort time, without depth-testing
 * it.
 *
 * This is the half of TORIDRAW_MODEL_FLAG_ZBUFFER that is about the model's
 * AUTHORING rather than about how it is resolved: a model imported from a
 * z-buffered client carries face priorities its own client never honoured, so
 * they are not a draw order anyone chose — they are leftover bytes, and obeying
 * them pins faces into bands for no reason. Dropping them leaves the model
 * sorted by depth like everything else in the scene.
 *
 * ZBUFFER implies this (see the sort in toridraw_render.u.c); this flag alone is
 * what an imported model gets while the depth-tested kernels are off.
 */
#define TORIDRAW_MODEL_FLAG_NO_FACE_PRIORITY ((uint8_t)(1u << 1))

/**
 * Rasterise this model's textured faces with the AFFINE texture kernels.
 *
 * The stock textured kernels are perspective-correct: every eight pixels they
 * re-derive u and v from the plane equation, which is a reciprocal and two
 * multiplies per block. The affine family derives u and v only at the two ends
 * of each span and steps linearly between them. On a face that is nearly
 * parallel to the screen -- a terrain tile seen from the game camera -- the two
 * agree to the texel, and the affine walk is the cheaper one.
 *
 * This is a per-MODEL policy, set by whoever builds the model and knows what
 * it is (world_decode_tile sets it on every textured terrain tile); the
 * raster reads it once per model, next to the camera's own texture_affine.
 * Every lane honours it: the per-face C kernels through the affine family
 * (tri.texture_affine.u.c), the presorted-run assembly kernels through the
 * affine lane of the staged row (tex_tri_asm.h, TORIDRAW_TEXBATCH_LANE_AFFINE).
 * It is not implied by, and does not imply, either flag above.
 */
#define TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES ((uint8_t)(1u << 2))

/**
 * This model is a terrain tile.
 *
 * Set by world_decode_tile, the one place that knows. Only the rev-241
 * rasterizer (the rszbuffered tables) reads it, because the client draws tiles
 * down a different path from models (class137.method5020 / method5026): a tile
 * with a corner behind the near plane is skipped whole rather than clipped,
 * its textures take the linear span (class162.method5171), and it is not drawn
 * in the translucent pass. Every other raster ignores it.
 */
#define TORIDRAW_MODEL_FLAG_TERRAIN ((uint8_t)(1u << 3))

/**
 * Draw this model in two passes under the rev-241 depth buffer: colour with
 * the depth test but no depth write, faces in render-priority order, then
 * depth alone [class167.field2293, which the client gives every player and any
 * npc whose config sets opcode 147]. The painter's ordering then decides how
 * the model's own faces layer, and the depth buffer decides how it layers
 * against everything else. Only the rszbuffered tables read it.
 */
#define TORIDRAW_MODEL_FLAG_RSZBUF_TWO_PASS ((uint8_t)(1u << 4))

/**
 * A model that owns every array reachable from it.
 *
 * That is not a description, it is the invariant. Geometry a placement does NOT
 * own lives in one of the two types below, each of which embeds one of these as
 * its first member -- so a `struct ToriDraw_Model*` you can write through is
 * always yours, and the only way to obtain one is a handle whose kind says
 * TORIDRAWMK_MODEL. The shared regimes yield a `const struct ToriDraw_Model*`
 * instead; see ToriDraw_ModelRead / ToriDraw_ModelWrite.
 *
 * The alternative -- one struct with a couple of nullable "actually this bit
 * belongs to someone else" back-pointers -- is what this replaced, and it made
 * every write site look identical whether or not it was legal. One of them was
 * not, and the wall it deleted took a day to find.
 */
struct ToriDraw_Model
{
    uint8_t flags;
    /**
     * Non-zero if this model is a terrain tile whose triangulation the face
     * sort may resolve at COMPILE time: `1 + rotation`, rotation in 0..3.
     *
     * A world tile is not an arbitrary mesh. Its vertex layout and its index
     * triples come from four static tables in world_decode_tile.c, keyed by a
     * shape id, and a census of a loaded map says 94% of tiles are one of the
     * three 4-vertex, 2-triangle shapes -- PLAIN, DIAGONAL and the unnamed
     * shape 0 -- which all carry the SAME triples, (1,2,3) and (0,1,3), turned
     * by the tile's rotation. That is the fast path's premise: with the triples
     * known at compile time the sort reads nothing out of face_indices_a/b/c,
     * the two faces provably share two of the four vertices so the duplicated
     * coordinate loads fold, and a two-face model is culled, keyed and ordered
     * without a loop or a sort network. 6.5 ns per input face against the
     * general path's 8.7 on the dev host. See
     * toridraw_face_sort_bitonic_radix_tile2_scalar.
     *
     * Spending the same constants on SIMD instead -- one vector load per axis,
     * a shuffle per lane -- is written as toridraw_face_sort_bitonic_radix_tile2_sse2 and is
     * SLOWER than both, 8.9 ns. Its comment has the numbers and the reason. The
     * field selects neither; TORIDRAW_TILE_SORT does, and the field only says
     * the model is eligible.
     *
     * Zero for everything else, INCLUDING the other ten tile shapes: the field
     * is the eligibility test, so nothing downstream re-derives it, and the
     * shapes that would need their own kernels simply take the general path.
     * Set only by world_decode_tile, which is the one place a tile's shape and
     * rotation are known.
     */
    uint8_t tile_sort_kernel;
    /* Uniform priority for models with no per-face array; consumed by ToriDraw_ModelNewMerge so
     * merged parts keep their layering. See ToriRS_Model.model_priority. */
    uint8_t model_priority;
    /* Whether bounds_cylinder was ever computed. Beside the other bytes at the
     * head of the struct rather than after the cylinder, where it padded the
     * struct out by a word. */
    bool has_bounds_cylinder;
    int vertex_count;
    int face_count;
    int textured_face_count;
    vertexint_t* vertices_x;
    vertexint_t* vertices_y;
    vertexint_t* vertices_z;
    hsl16_t* face_colors_a;
    hsl16_t* face_colors_b;
    hsl16_t* face_colors_c;
    faceint_t* face_indices_a;
    faceint_t* face_indices_b;
    faceint_t* face_indices_c;
    faceint_t* face_textures;

    alphaint_t* face_alphas;
    /* Per-face render types, two bits a face, possibly the clone template's
     * (TORIDRAW_FACEINFOS_SHARED). count == face_count whenever words is set.
     * @see toridraw_face_infos.h */
    struct ToriDraw_FaceInfos face_infos;
    /** Two 4-bit priorities per byte (low nibble = even face index). Values 0–12. */
    uint8_t* face_priorities;
    /** Per-face depth bias, or NULL: the rev-241 depth buffer takes twice it
     *  off each corner's camera depth before the key [class174.field2408].
     *  Only the rszbuffered tables read it. */
    int8_t* face_z_offsets;
    hsl16_t* face_colors;

    faceint_t* textured_p_coordinate;
    faceint_t* textured_m_coordinate;
    faceint_t* textured_n_coordinate;
    uint8_t* texture_render_types;
    faceint_t* face_texture_coords;

    /*
     * One block holding every array below the geometry line, or NULL.
     *
     * A world tile is four vertices and two faces -- about a hundred bytes of
     * real data spread over thirteen arrays. Allocating them one at a time cost
     * thirteen mallocs and thirteen frees per tile, and a scene is eleven
     * thousand tiles, so the allocator saw a hundred and forty thousand calls
     * per rebuild to move a megabyte. Carving them out of a single block makes
     * that one call, and the free path one more.
     *
     * Set ONLY by a producer that carved every one of those arrays out of it
     * (world_decode_tile is the one), and it is all-or-nothing: with this set,
     * ToriDraw_ModelFree_arrays frees the block INSTEAD of the individual
     * arrays it covers, so a model carrying it must never have one of them
     * replaced or grown. What it does not cover -- the cold block, with the
     * normals, bones, animaya and the original_* bind pose -- is freed the
     * ordinary way whether this is set or not.
     */
    void* arrays_block;

    /*
     * The bind pose, the placement record, normals, bones and the animaya
     * skin, or NULL while the model has none of them. @see ToriDraw_ModelCold.
     */
    struct ToriDraw_ModelCold* cold;
    /*
     * Embedded, not pointed to. ToriDraw_Project reads the cylinder on every
     * model it culls, and as a separate allocation that was a dependent cache
     * line behind the model struct itself -- for a four-vertex terrain tile,
     * one of about seven the projection touched. has_bounds_cylinder is the
     * "was it ever computed" test the NULL pointer used to be;
     * ToriDraw_ModelGetBoundsCylinder still answers NULL when it is false.
     */
    struct ToriDraw_BoundsCylinder bounds_cylinder;
};

/**
 * What a model carries only when it is animated, placed, lit or rigged.
 *
 * At Varrock on the 64 MB LostCity 289 client the scene holds about twenty
 * thousand models -- 12,207 terrain tiles, 7,111 cloned and 445 lent loc
 * placements, 647 shared ones, 246 owned ones and a handful of entities -- and
 * 258 of them set any field below: the 246 owned placements and the entities
 * (a bind pose and bones), and one model with normals. The rest carried these
 * fields inline as NULL and zero, 128 of the 352 bytes of every header on
 * 64-bit and 80 of 200 on 32-bit. So they live here, allocated the first time
 * any of them is set (ToriDraw_ModelColdWrite), owned by the model and freed
 * with it (ToriDraw_ModelFree_arrays).
 *
 * Readers go through ToriDraw_ModelColdRead, which answers an all-zero block
 * when the model has none, so "has a bind pose", "is rigged" and "is placed"
 * read the same as they did. Nothing on a per-frame path may make the block:
 * the writers are the builders, the bind-pose capture and the lighting.
 *
 * A model copied by value (the HD, shared and lent wrappers, which take over
 * the original) takes the block with it, as it takes the arrays.
 */
struct ToriDraw_ModelCold
{
    vertexint_t* original_vertices_x;
    vertexint_t* original_vertices_y;
    vertexint_t* original_vertices_z;
    alphaint_t* original_face_alphas;

    struct ToriDraw_Normals* normals;
    struct ToriDraw_Normals* merged_normals;
    struct ToriDraw_Bones* vertex_bones;
    struct ToriDraw_Bones* face_bones;

    /* Animaya per-vertex skin (NULL if no skeletal rigging) */
    uint8_t* animaya_group_counts; /* [animaya_vertex_count] */
    uint8_t** animaya_groups;      /* [animaya_vertex_count][count] bone indices */
    uint8_t** animaya_scales;      /* [animaya_vertex_count][count] weights 0-255 */
    int      animaya_vertex_count;

    /*
     * Placement the reference applies AFTER animating, not before.
     *
     * A model's keyframes are authored against the model at its own size, in
     * its own frame, about its own origin. Every getModel in the rev-239 deob
     * therefore animates first and places afterwards:
     *
     *   npc      Statics.method9204   animate -> resize
     *   spotanim Statics.method8758   animate -> resize -> rotate90 x n
     *   loc      class393.method8916  animate -> rotate90 x n -> resize -> translate
     *
     * original_vertices_* holds that authored bind pose, so the placement has
     * to be re-derived on every pose. Baking it into the bind instead leaves a
     * frame's translations and its type-0 ORIGIN pivots at full magnitude
     * against geometry that has been moved, turned or shrunk out from under
     * them. Xarpus (resizeh/resizev 64) came out floating several tiles above
     * his own arena; `whirlpool` is a loc resized to 1/128 of its height.
     *
     * Applied in ONE canonical order -- orient, resize, translate -- which is
     * the loc order verbatim. It is also exact for a spotanim despite the deob
     * resizing first there, because a spotanim's resize is (h, h, v): x and z
     * scale by the same factor, and a quarter turn only ever exchanges those
     * two axes.
     *
     * `post_transform` is the "any of these is not identity" fast path, and it
     * is also the contract: ToriDraw_ModelApplyPostTransforms must run exactly
     * ONCE per pose (or once at build for a model that is never posed), or the
     * placement compounds.
     */
    bool post_transform;
    bool post_resize; /* post_resize_* are meaningful (identity is 128, not 0) */
    int post_resize_x;
    int post_resize_z;
    int post_resize_height;
    int post_orient; /* quarter turns, 0..3 */
    int post_offset_x;
    int post_offset_y;
    int post_offset_z;
};

/*
 * The model's cold block for reading: its own, or an all-zero one when it has
 * none (that is model state, not a contract violation -- most models have
 * none). Never NULL, never to be written through.
 */
static inline const struct ToriDraw_ModelCold*
ToriDraw_ModelColdRead(const struct ToriDraw_Model* model)
{
    static const struct ToriDraw_ModelCold none;

    assert(model);
    return model->cold ? model->cold : &none;
}

struct ToriDraw_ModelGround
{
    int vertex_count;
    int face_count;
    vertexint_t* vertices_x;
    vertexint_t* vertices_y;
    vertexint_t* vertices_z;
    hsl16_t* face_colors_a;
    hsl16_t* face_colors_b;
    hsl16_t* face_colors_c;
    faceint_t* face_indices_a;
    faceint_t* face_indices_b;
    faceint_t* face_indices_c;
    faceint_t* face_textures;
};

/**
 * Which struct is behind a handle -- and for the three model types, that is the
 * same question as who owns the geometry, because each regime is its own type.
 *
 *   MODEL             struct ToriDraw_Model. Owns every array. Writable.
 *   MODEL_HD          struct ToriDraw_ModelHD. Owns everything too; the HD tail
 *                     is the difference.
 *   MODEL_SHARED      struct ToriDraw_SharedModel. Owned by a store, N holders,
 *                     no private half. Read only.
 *   MODEL_LENT_FACES  struct ToriDraw_ModelLentFaces. Vertices, per-corner
 *                     colours and face_infos are the placement's; the thirteen
 *                     face arrays are on loan.
 *
 * All four embed or ARE a ToriDraw_Model at offset zero, so reading is uniform
 * (ToriDraw_ModelRead). Writing is not, which is the entire point.
 */
enum ToriDraw_ModelKind
{
    TORIDRAWMK_NONE = 0,
    TORIDRAWMK_MODEL = 1,
    TORIDRAWMK_GROUND = 2,
    TORIDRAWMK_MODEL_HD = 3,
    TORIDRAWMK_MODEL_SHARED = 4,
    TORIDRAWMK_MODEL_LENT_FACES = 5,
};

/**
 * A model that carries what the HD (procedural-material) render path needs, and
 * that nothing else does.
 *
 * ## Why this is a variant and not four more fields on ToriDraw_Model
 *
 * Almost no model is HD. A cache is tens of thousands of models, of which the
 * ones with a mapped texture group are a minority even in RS727 and are absent
 * from OldSchool entirely. Fields on the base struct would cost a pointer each
 * on every model ever loaded, for nothing — and this library has already paid
 * for that shape of decision once (see docs/memory-lifetime notes: 12% of the
 * boot heap was per-field allocation overhead).
 *
 * `base` is embedded first and by value, so a `struct ToriDraw_ModelHD*` IS a
 * `struct ToriDraw_Model*` and every existing entry point keeps working through
 * ToriDraw_ModelAsFull. The HD tail is reachable only through a handle that
 * says TORIDRAWMK_MODEL_HD, which is what stops a non-HD path from reading it.
 */
struct ToriDraw_ModelHD
{
    struct ToriDraw_Model base;

    /*
     * Per-face-group mapping for render types 1-3. Length
     * `base.textured_face_count`, indexed like `base.texture_render_types`;
     * only entries whose render type is above 0 are meaningful.
     *
     * The derived form — centre, basis matrix, direction, speed, offsets —
     * rather than the raw stored scales, because the derivation needs the whole
     * face group (the centre is the midpoint of the group's bounding box, so no
     * single triangle can compute it) and because it is invariant under
     * animation: only the vertices move.
     */
    struct ToriDraw_TexMapping* texture_mappings;
};

/**
 * A model the scene shares whole: one object, N placements pointing at it.
 *
 * `base` first and by value, so the read view is a plain model and every
 * consumer keeps working -- but only through a const pointer, because this
 * model has no private half at all and a write moves every fence in the county.
 * ToriDraw_SceneElementModelForWrite is the way to geometry you may edit.
 *
 * The tail is the store's bookkeeping and nothing outside toridraw_shared_model.c
 * touches it.
 */
struct ToriDraw_SharedModel
{
    struct ToriDraw_Model base;

    struct ToriDraw_SharedModelStore* store;
    struct ToriDraw_SharedModel* next;
    int64_t key;
    /** Placements holding this model. The store is not one of them. */
    int holders;
    /** Per face, 1 when its texture lies off its own plane (the Post-TFA
     *  renderers' projector vertex), or NULL until a bake first asks
     *  (trspk_toridraw_face_needs_projector). The geometry is no holder's to
     *  write, so it is asked once for every placement. */
    uint8_t* projector_faces;
};

/**
 * A placement that owns its vertices and borrows its faces.
 *
 * The half-shared case, and the larger population: a loc contoured to the
 * ground or lit from its neighbour needs its own vertices, per-corner colours
 * and face_infos, but the faces indexing those vertices are identical at every
 * placement of it and are most of the bytes.
 *
 * `base`'s thirteen TORIDRAW_SHARED_FACE_FIELDS pointers alias `faces`; every
 * other array in it is this placement's own. That is why the read view is const
 * here too even though half of it really is writable -- C has no way to say
 * "these thirteen members are not yours", so the write goes through
 * ToriDraw_ModelLentFacesPrivate, which names what it is handing over.
 */
struct ToriDraw_ModelLentFaces
{
    struct ToriDraw_Model base;
    struct ToriDraw_SharedFaces* faces;
    /*
     * The placement's lit colours when they are a ToriDraw_LitColours block
     * (a clone's always are; ToriDraw_LitColoursIntern makes a lender's one):
     * base.face_colors_a/b/c point into it, and identical blocks are one
     * block shared by every placement that lit the same. NULL: the colour
     * arrays are base's own, freed with it.
     */
    struct ToriDraw_LitColours* colours;
    /* Between ToriDraw_LitColoursBeginWrite and ToriDraw_LitColoursIntern:
     * base's colour arrays are the lighting pass's scratch, not `colours`. */
    bool colours_in_scratch;
    /*
     * Made by ToriDraw_SharedFacesStoreClone: this struct and the placement's
     * own vertices are ONE allocation, or the vertices are the template's
     * (a placement that is never contoured). Either way base.vertices_* are
     * not freed on their own.
     */
    bool record;
};

struct ToriDraw_ModelHandle
{
    enum ToriDraw_ModelKind kind;
    union
    {
        struct
        {
            struct ToriDraw_Model* model;
            struct ToriDraw_ModelGround* ground;
        } model;
        /** kind == TORIDRAWMK_MODEL_SHARED */
        struct ToriDraw_SharedModel* shared;
        /** kind == TORIDRAWMK_MODEL_LENT_FACES */
        struct ToriDraw_ModelLentFaces* lent;
    } u;
};

static inline int
ToriDraw_ModelKindIsFull(enum ToriDraw_ModelKind kind)
{
    return kind == TORIDRAWMK_MODEL || kind == TORIDRAWMK_MODEL_HD ||
           kind == TORIDRAWMK_MODEL_SHARED || kind == TORIDRAWMK_MODEL_LENT_FACES;
}

/**
 * The geometry, for reading, whoever owns it.
 *
 * All four model types put a ToriDraw_Model at offset zero -- MODEL is one,
 * the other three embed one as their first member -- so this is the uniform
 * view every consumer wants and the only one most of them need. Const because
 * three of the four are not the caller's to write; the two accessors below are
 * how a caller that has earned the right says so.
 */
static inline const struct ToriDraw_Model*
ToriDraw_ModelRead(struct ToriDraw_ModelHandle hnd)
{
    assert(ToriDraw_ModelKindIsFull(hnd.kind));
    switch( hnd.kind )
    {
    case TORIDRAWMK_MODEL_SHARED:
        return &hnd.u.shared->base;
    case TORIDRAWMK_MODEL_LENT_FACES:
        return &hnd.u.lent->base;
    default:
        return hnd.u.model.model;
    }
}

struct ToriDraw_Position
{
    int x;
    int y;
    int z;
    int pitch;
    int yaw;
    int roll;
};

struct ToriDraw_ViewPort
{
    int width;
    int height;
    int stride;

    int x_center;
    int y_center;

    int clip_left;
    int clip_top;
    int clip_right;
    int clip_bottom;
};

struct ToriDraw_Camera
{
    /** Which of the two knobs below drives the projection. Zero-initialising a
     *  camera selects SCALE, so a memset camera projects at the reference's
     *  default 512 rather than at whatever an unset angle would resolve to. */
    enum ToriDraw_ProjectionMode projection_mode;

    /** The reference client's viewport scale (class159.method5357 ->
     *  client.field817): the integer multiplier in screen = coord * scale / z,
     *  recomputed per layout from the world viewport height. Live when
     *  projection_mode == TORIDRAW_PROJECTION_MODE_SCALE. 0 = TORIDRAW_PROJECTION_SCALE_DEFAULT.
     *
     *  The only way to match a reference projection exactly -- most integer
     *  scales are not reachable through fov_rpi2048 at all. */
    int projection_scale;

    /** Field of view, in units of 2*pi/2048. Live when projection_mode ==
     *  TORIDRAW_PROJECTION_MODE_FOV. 0 = TORIDRAW_PROJECTION_FOV_DEFAULT. Natural for a
     *  free camera; lossy as a way to request a specific scale (see the ladder
     *  note in graphics/projection.h). */
    int fov_rpi2048;

    /**
     * Pixels per world unit, 16.16 fixed point. Live when projection_mode ==
     * TORIDRAW_PROJECTION_MODE_PARALLEL; TORIDRAW_ORTHO_ZOOM_UNIT (65536) is 1:1.
     * Deliberately not projection_scale reused: that one is a perspective numerator
     * measured against z, this is a plain screen scale, and collapsing two
     * different quantities into one field is how a camera ends up projecting
     * with a value nobody set.
     */
    int parallel_zoom16;

    /**
     * Depth at which geometry stops being drawn.
     *
     * Under perspective this is a hard requirement -- it is the divide's
     * singularity. Under parallel projection nothing is unsafe, so it becomes a
     * policy knob: geometry nearer than this is hidden, which is what stops a
     * map-editor camera sitting inside a wall from drawing the wall behind it.
     * Set it to a large negative value to disable near clipping entirely and
     * keep every model on the cheaper no-clip kernels.
     */
    int near_plane_z;

    /** Interface-model projections supply their own already-projected screen
     * triangle and need the affine texture kernel rather than the world-camera
     * perspective texture basis. */
    int texture_affine;

    int pitch;
    int yaw;
    int roll;
};

/*
 * Camera-only constants shared by every yaw projection in a command stream.
 * Each value is splatted so the Apple AArch64 projection kernel can load the
 * complete prepared state with two paired vector loads and one vector load.
 * Keep the order and 16-byte alignment in sync with projection16.aarch64.S.
 */
struct ToriDraw_ProjectionPreparedCamera
{
    _Alignas(16) int cos_yaw[4];
    int sin_yaw[4];
    int cos_pitch[4];
    int sin_pitch[4];
    int cot15[4];
};

/**
 * The same prepared camera's pitch and fov, already in the form the SSE2
 * kernel actually multiplies by.
 *
 * toridraw_projection_prepared_core wants these three as floats scaled by 1/65536,
 * 1/65536 and 1/64. They were being derived from the int block above on every
 * call -- a load, a cvtdq2ps and a mulps each -- for values that change once a
 * frame. That is nothing on a 380-vertex model and it is not nothing on a
 * four-vertex terrain tile, where the loop body runs exactly ONCE and the
 * prologue is the call.
 *
 * A SEPARATE BLOCK, not three more members on the struct above, because that
 * struct's size and field offsets are pinned by _Static_asserts in toridraw.c
 * for projection16.aarch64.S, which loads it with ldp pairs. Appending would
 * keep those offsets valid and still trip the size assert, and the Apple lane
 * cannot be built here to check. Nothing on that lane reads this one.
 *
 * The conversion is EXACT, so this is a hoist and not an approximation: both
 * scales are powers of two (2^-16 and 2^-6), so the multiply only adjusts an
 * exponent, and the int-to-float conversion rounds identically whether C or
 * cvtdq2ps does it. The bytes the kernel reads are the bytes it used to
 * compute -- which the pixel comparison then confirms rather than assumes.
 */
struct ToriDraw_ProjectionPreparedCameraFloat
{
    _Alignas(16) float cos_pitch[4];
    float sin_pitch[4];
    float cot15[4];
};

enum ToriDraw_TextureAnimation
{
    TORIDRAW_TEXANIM_DIRECTION_NONE,
    TORIDRAW_TEXANIM_DIRECTION_V_DOWN = 1,
    TORIDRAW_TEXANIM_DIRECTION_U_DOWN = 2,
    TORIDRAW_TEXANIM_DIRECTION_V_UP = 3,
    TORIDRAW_TEXANIM_DIRECTION_U_UP = 4,
};

struct ToriDraw_Texture
{
    int* texels;
    int width;
    int height;
    bool opaque;
    /* Set when `texels` belongs to somebody else and this texture only points
     * at it -- the scene still owns the struct and frees it, but leaves the
     * pixels alone. Zero means owned, so a texture built the ordinary way (all
     * of them are calloc'd or brace-initialised) frees its texels as before. */
    bool borrowed_texels;
    int animation_direction;
    int animation_speed;
};

/*
 * Texture id capacity. 256 held for the sprite-backed eras, but the RS2 procedural
 * materials number to 1163 in cache.643 — and 234 of its SD-drawable materials sit above
 * 255, so a 256-slot map silently never draws them (the raster skips faces whose texture
 * is absent). 2048 covers the era with headroom; the map is pointers, so the cost is 16KB.
 */
/* Overridable, because the map is a flat array and 2048 pointers is 16 KB --
 * affordable in a world client, most of an embedded client's whole budget. A
 * client whose texture ids are all small builds with
 * -DTORIDRAW_TEXTURE_ID_CAPACITY=64. Registering an id past the capacity is
 * dropped by ToriDraw_TextureMapSet; LOOKING one up aborts in
 * ToriDraw_TextureMapGet, which is the right way round -- a model naming a
 * texture this build cannot hold is a configuration error, and the
 * alternative is a face that silently does not draw. */
#ifndef TORIDRAW_TEXTURE_ID_CAPACITY
#define TORIDRAW_TEXTURE_ID_CAPACITY 2048
#endif


struct ToriDraw_TextureMap
{
    struct ToriDraw_Texture* textures[TORIDRAW_TEXTURE_ID_CAPACITY];
    int count;
};

struct ToriDraw_Animation;
struct ToriDraw_Map;
struct ToriDraw_Vec;
struct ToriDraw_Sprite;
struct ToriDraw_Font;
struct ToriDraw_Sound;

/*
 * A decoded sound clip held by the scene.
 *
 * Sound is an *asset*, exactly like a model or a sprite: the game decodes it
 * once, hands it to the scene under an id, and the scene's load/unload events
 * carry it to whichever backend is listening. Keeping it here rather than in a
 * private cache is what lets one rule -- "the scene owns loaded assets, and
 * clearing the scene unloads them" -- cover audio too, so an area sound cannot
 * outlive the map it belongs to.
 *
 * PCM is 16-bit signed mono. `loop_start`/`loop_end` are sample offsets and are
 * the clip's own loop span, not a playback choice; whether a given play loops is
 * decided per voice.
 */
struct ToriDraw_Sound
{
    int16_t* samples; /* owned */
    int sample_count;
    int sample_rate;
    int loop_start;
    int loop_end;
    bool ping_pong;
    /** Ticks of silence trimmed off the front (the reference's Wave.trim), which
     *  the game adds back to the server's play delay. Carried with the clip
     *  because it is a property of the clip, not of a play. */
    int queue_delay;
};

#define TORIDRAW_SCENE_INVALID_ELEMENT_ID (-1)
/* A zone of the static world as a renderer holds it (render/torirs_render.h):
 * its side in tiles and in scene units -- TRSPK_ZONE_TILES / _UNITS. */
#define TORIDRAW_ZONE_TILES 8
#define TORIDRAW_ZONE_UNITS (TORIDRAW_ZONE_TILES * 128)
/* The largest window of zones a scene sends (ToriDraw_SceneSetZoneWindow): 64
 * zones a side, a 512-tile scene -- the largest the painter can address (its
 * terrain pick fields are 9 bits, painters.h). A renderer's zone table holds
 * one such window and the zones of a 104-tile one before it (TRSPK_ZONE_CAP). */
#define TORIDRAW_ZONE_WINDOW_MAX_SIDE 64
/* Twice the element space: a whole-scene replay
 * (ToriDraw_SceneReemitRendererLoads) emits an event or more per element in
 * one frame, and an event past the cap is dropped -- except the static
 * world's (zones, their adds, a WORLD_CLEAR): a renderer that missed one of
 * those would hold a zone the scene never drops, or drop one it never had,
 * so they are queued past the cap (td_scene_emit). The queue grows on
 * demand, so the cap costs nothing until it is used (~84 bytes an event). */
#define TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE 262144
/** Capacity the event queue keeps across frames; above it, ToriDraw_SceneFrameEnd
 *  gives the storage back (a world load's burst is not every frame's need). */
#define TORIDRAW_SCENE_EVENT_QUEUE_KEEP 4096
/*
 * The scene's element slots. Two windows' elements are there while a
 * rebuild's region is read beside the drawn one, and until the old one's have
 * gone (toridraw_scene.h, THE STREAM); a dense region is ~25,500, and at 65,536
 * such a pair and what the game makes did not fit. The id itself has 28 index bits
 * (toridraw_element_id.h); what is sized by this is the painter's command
 * word (20 bits, painters.h) and per-rebuild scratch in world_builder.c.
 * Elements themselves are allocated as used, not by this number.
 */
#define TORIDRAW_SCENE_MAX_ELEMENTS 131072

enum ToriDraw_EventKind
{
    TORIDRAW_EVENT_NONE = 0,
    TORIDRAW_EVENT_MODEL_LOAD,
    TORIDRAW_EVENT_MODEL_UNLOAD,
    TORIDRAW_EVENT_ANIM_LOAD,
    TORIDRAW_EVENT_ANIM_UNLOAD,
    TORIDRAW_EVENT_TEX_LOAD,
    TORIDRAW_EVENT_TEX_UNLOAD,
    TORIDRAW_EVENT_SPRITE_LOAD,
    TORIDRAW_EVENT_SPRITE_UNLOAD,
    TORIDRAW_EVENT_FONT_LOAD,
    TORIDRAW_EVENT_FONT_UNLOAD,
    TORIDRAW_EVENT_SOUND_LOAD,
    TORIDRAW_EVENT_SOUND_UNLOAD,
    /* View 0's static pool was cleared for a rebuild (WORLD_CLEAR), or the
     * whole scene was (SCENE_RESET). */
    TORIDRAW_EVENT_WORLD_CLEAR,
    TORIDRAW_EVENT_SCENE_RESET,
    /* The static world, as zones (render/torirs_render.h has the contract):
     * the zone in the event's `zone`; a ZONE_MODEL_ADD between a ZONE_BEGIN
     * and its ZONE_END is a record of that zone. Emitted only while a
     * retained renderer reads the scene's events
     * (ToriDraw_SceneSetRendererResources). */
    TORIDRAW_EVENT_ZONE_BEGIN,
    TORIDRAW_EVENT_ZONE_MODEL_ADD,
    TORIDRAW_EVENT_ZONE_END,
    TORIDRAW_EVENT_ZONE_DROP,
    /* As ZONE_DROP, and what the renderer holds of it is good still: a
     * ZONE_KEEP of the same tag may bring it back. */
    TORIDRAW_EVENT_ZONE_UNBIND,
    TORIDRAW_EVENT_WORLD_PRESENT,
    /* A zone the renderer holds, kept for the window to come: its records are
     * the elements named by the event's keep entries, in order (zone.x, z,
     * key; keep_first / keep_count into ToriDraw_SceneZoneKeepEntries). */
    TORIDRAW_EVENT_ZONE_KEEP,
};

/* A zone (TRSPK's 8 x 8 tiles, by WORLD zone coordinate) as a scene event
 * names it. ZONE_*: x, z, tag (which of the zones sent at x, z: a serial,
 * never 0, nothing about what it holds); WORLD_PRESENT: x, z the window's south-west
 * zone and size its side; a ZONE_MODEL_ADD: x, z and origin_x/_z, the zone's
 * south-west corner in scene units (the add's world position is the
 * element's less it). */
struct ToriDraw_EventZone
{
    int x;
    int z;
    int size;
    int origin_x;
    int origin_z;
    int keep_first;
    int keep_count;
    uint32_t tag;
};

/* One record of a kept zone (TORIDRAW_EVENT_ZONE_KEEP, render/torirs_render.h
 * ZONE_KEEP), in the order the zone's records were sent: the element that is
 * that record now (-1: none -- removed or changed since its zone was sent;
 * the record is drawn no more), its model then, and the face count it was
 * sent with (what says whether a renderer took it as a record). */
struct ToriDraw_ZoneKeepEntry
{
    int element_id;
    int face_count;
    /* It has a track: its ANIM_LOAD follows the keep, and hides the record. */
    bool animated;
    struct ToriDraw_ModelHandle model;
};

/* A scene's window of zones for one pool: its south-west tile (a multiple
 * of 8) and its side in tiles. */
struct ToriDraw_ZoneWindow
{
    bool set;
    int base_tile_x;
    int base_tile_z;
    int size_tiles;
};

/* A zone the renderer holds, as the scene sent it: presented (the drawn
 * window's), or a build in place's before its END presents it. */
struct ToriDraw_ZoneSent
{
    int x;
    int z;
    /* Its serial tag (ToriDraw_EventZone::tag): two zones of one coordinate
     * are live at once until a present. */
    uint32_t tag;
    bool presented;
    /* The drawn window's, its elements cleared (view 0's static pool's
     * clear): kept by the next window that has it (ZONE_KEEP), or dropped
     * after its present. */
    bool retiring;
    /* An add of it was lost on its way (its element went before the event
     * was read): the renderer's records are not what was sent, and it is
     * never kept. */
    bool lost_add;
    /* What it holds is no longer what a build of its inputs would make, or
     * cannot be said to be (ToriDraw_SceneZoneMarkDirty: a varp re-resolved
     * one of its multilocs; a record left with no element at a keep): never
     * kept. */
    bool dirty;
    /* Of the window before the drawn one: drawn until its successor is up. */
    bool older;
    /* Its adds' face counts, in sending order (`records` of them): what a
     * keep's members must match, one for one (the rules' sanity check). */
    int records;
    int* faces;
    /* TORIRS_ZONE_REUSE_CHECK=1 only: what each add baked from, kept to
     * compare a keep against (toridraw_zone_check.c); NULL otherwise. */
    struct ToriDraw_ZoneCheckRecord* check;
};

/* A window's build facts as its builder published them
 * (ToriDraw_SceneSetZoneFacts): opaque bytes the reuse rule reads, for the
 * window they were built for. */
struct ToriDraw_ZoneFacts
{
    bool set;
    int pool;
    int base_tile_x;
    int base_tile_z;
    int size_tiles;
    void* bytes;
    size_t size;
};

/* The reuse rule (ToriDraw_SceneSetZoneReuseRule): may the zone at world
 * zone (zone_x, zone_z), drawn as built with `drawn` facts, be kept by a
 * window built with `next` facts? Only the inputs' rules: whether the
 * renderer holds it, and what happened to it since, the scene knows. */
typedef bool (*ToriDraw_ZoneReuseRule)(
    const void* drawn,
    const void* next,
    int zone_x,
    int zone_z);

/* Pending facts at most at once: view 0's static pool's (a build in place)
 * and a region's being read, and room for a deck's builds. */
#define TORIDRAW_ZONE_FACTS_PENDING 4

struct ToriDraw_Event
{
    enum ToriDraw_EventKind kind;
    int element_id;
    int pose_id;
    int anim_index;
    int texture_id;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Animation* animation;
    struct ToriDraw_Texture* texture;
    struct ToriDraw_Sprite** sprites;
    int sprite_count;
    struct ToriDraw_Font* font;
    struct ToriDraw_Sound* sound;
    int sound_id;
    struct ToriDraw_Position world_position;
    struct ToriDraw_EventZone zone;
};

struct ToriDraw_EventQueue
{
    /* Grown on demand instead of a flat TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE
     * array. The queue is drained every frame by ToriDraw_SceneFrameEnd, so
     * its real high-water is a small fraction of the cap, while the inline
     * form put 5.5 MB into every struct ToriDraw_Scene -- and the scene is
     * calloc'd, so all of it was resident from construction.
     *
     * The cap itself is unchanged: the emitters still refuse a push at
     * TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE. Only the allocation follows
     * demand, and capacity is never released -- there is nothing to release.
     * The high-water is one event per scene element (19,360 in a loaded
     * region), and it is reached again inside every window a trim could
     * measure, so a shrink policy here only ever gives back what the next
     * frame immediately takes.
     *
     * Element pointers must not outlive a push: `events` moves on grow.
     * Both back-patch sites take theirs from the push that just happened,
     * and both drains (rs_audio.c, torirs_frame.c) index. */
    struct ToriDraw_Event* events;
    int count;
    int cap;
    /* Bumped each time the queue is emptied (ToriDraw_SceneFrameEnd). A
     * second consumer that keeps its own cursor (rs_audio.c's drain) compares
     * it to know its cursor points into a queue that has since been emptied:
     * the count alone cannot say so once the queue has refilled past it. */
    uint32_t spent;
};

struct ToriDraw_TextureState
{
    struct ToriDraw_TextureMap texture_map;
};

struct ToriDraw_SkeletalAnim;

struct ToriDraw_SceneElement
{
    /* Laid out widest first, the flags as bits: one dense record, 136 bytes on
     * a 64-bit build and 100 on a 32-bit one (was 152 / 112). A scene holds
     * two scenes' worth while a rebuild comes in (~58,000 on OSRS 243). */
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Animation* animation;
    struct ToriDraw_Animation* secondary_animation;
    struct ToriDraw_SkeletalAnim* skeletal_animation;
    /* The pose tracks: see the pose note below. */
    const void* posed_track;
    const void* posed_track2;
    /* From the scene's base; of an element in a zone, from the world's corner
     * (ToriDraw_SceneElementPlace gives it from the base). */
    struct ToriDraw_Position world_position;
    int scene_id;
    /** Which allocation of this id the element is: scene_id is recycled,
     *  this never repeats within a scene (ToriDraw_SceneElementSerial). Zero
     *  on a free slot. */
    uint32_t serial;
    int skeletal_play_frames; /* playback length from seq anim_maya_end-start; -1 = palette size */
    int anim_seq_id;
    int anim_frame;
    int anim_cycle;

    /* Secondary (walk) track for the walkmerge blend: when the primary
     * animation carries a walkmerge mask and anim2 is bound, the apply pass
     * blends primary+secondary via ToriDraw_ModelAnimateFrameMasked. */
    int anim2_seq_id; /* -1/0 = no secondary track */
    uint32_t model_revision;
    int16_t anim2_frame;

    /*
     * The pose the model is currently holding, so ToriDraw_SceneElementApplyAnimation
     * can skip a request for the pose it already computed (TORIDRAW_ANIM_SKIP_SAME):
     * a sequence advances its frame every two to four cycles, and the
     * renderer asks for the pose every frame, so most requests are repeats.
     * posed_primary < 0 = the model holds no known pose. Every mutation that
     * can change what a (track, frame) pair produces -- a model mounted or
     * un-shared, a sequence bound or dropped, an in-place edit through
     * ToriDraw_SceneElementModelForWrite -- bumps model_revision and
     * clears posed_primary. The track pointers are in the tuple as well so
     * a direct write of `animation` / `skeletal_animation` is caught by
     * identity even without the bump.
     */
    int16_t posed_frame;
    int16_t posed_frame2;
    int8_t posed_primary;
    /** Clear group (TORIDRAW_SCENE_POOL_*): STATIC elements are freed
     *  wholesale by ToriDraw_SceneClearPool on a map rebuild; DYNAMIC
     *  elements (entities) keep their ids across it. */
    uint8_t pool;
    bool dynamic : 1;
    /** Given a model inside a world build in place (ToriDraw_SceneWorldBegin
     *  .. End): sent with its zone at the End. */
    bool pending_zone_add : 1;
    /** The element's MODEL_LOAD (and any ANIM_LOAD) was withheld because its
     *  pool is the scene's deferred pool (ToriDraw_SceneSetDeferredPool): no
     *  renderer has seen it; it goes with its zone. */
    bool load_deferred : 1;
    bool is_skeletal : 1; /* true: use skeletal_animation; false: use animation */
    /** Entity-owned animation stepping: the app's world sim drives
     * anim_frame/anim2_frame; the generic per-element modulo tick skips
     * elements with this set. */
    bool anim_external : 1;
    /** The sequence loops instead of terminating: at the end of the frame list
     * anim_frame wraps to 0 rather than consulting SeqType.frameStep. Set for
     * projectiles and map spotanims (reference ClientProj.move /
     * MapSpotAnim.update); locs are DynamicObjects and leave it clear so they
     * still drop their sequence and revert to the static model. */
    bool anim_loop : 1;
    /** Reference Model.useAABBMouseCheck: pick against the projected bounding
     *  box instead of per-face. Set for npcs, players and ground objs (see
     *  ObjType.getWorldModel / ClientPlayer / NpcType); locs keep the exact
     *  per-face test. */
    bool pick_aabb : 1;
    /** THE STREAM (toridraw_scene_stream.u.c). `waits`: new, and its zone not
     *  shown yet; `stands`: old, and drawn in the place of a new one; each has
     *  the other in `stand` (-1: none). `has_stand`: `stand` was given before
     *  the stream began. `withdrawn`: removed before its zone arrived. */
    bool waits : 1;
    bool stands : 1;
    bool has_stand : 1;
    bool withdrawn : 1;
    /** Its model was given out to be written (ToriDraw_SceneElementModelForWrite):
     *  it is not what a build makes. */
    bool written : 1;
    /** The sequence its loc plays, or that one's matrices, had not come when it was
     *  to be bound: it stands in its rest pose until it is. */
    bool seq_late : 1;
    /** Its MODEL_LOAD went out by itself: the renderer has its model beside any
     *  zone. */
    bool sent_alone : 1;
    /** The slot of its zone's version, plus one; 0: in none
     *  (toridraw_scene_zones.h). Its place is then from the world's corner. */
    uint16_t zone_plus1;
    int stand;
    /** Where it is in the animated list, plus one; 0: not in it. */
    int anim_at_plus1;
};

#define TORIDRAW_CACHE_FONT_SLOT_COUNT 4

struct ToriDraw_Scene
{
    uint32_t flags;
    int max_vertices;
    int max_faces;
    int depth_levels;
    int depth_stride;
    int priority_stride;
    /** Entries in each flexible-priority (10/11) array. The two are allocated
     *  the same size; the sorter merges 11 into 10, so the merged run must fit
     *  this many entries. Kept so the sort can assert that rather than trust
     *  it: these arrays sit next to the other scratch, and an overrun lands in
     *  a live neighbour instead of anywhere a sanitizer can see. */
    int flex_prio_capacity;

    struct ToriDraw_ModelHandle active_hnd;

    struct ProjectedVertex projected_vertex;
    struct ToriDraw_AABB aabb;

    /*
     * Whether the model ToriDraw_Project last projected could reach behind the
     * near plane, and so whether screen_vertices_x may hold
     * TORIDRAW_SCREEN_X_NEAR_CLIPPED. False for the overwhelming majority of
     * models: the camera has to be inside the model's bounding sphere for a
     * vertex to clip. Consumers that test for the sentinel (the triangle
     * dispatchers, the per-face pick) must check this first, both to skip the
     * test entirely in the common case and because the no-clip kernel does not
     * nudge a genuine -5000 out of the way. Mirrors `clipped` in the reference
     * (Client-TS Model.worldRender:1755, consumed at render2:1876).
     */
    bool near_clipped;
    /*
     * Between ToriDraw_SceneZBufferBeginPass and ...EndPass the z-buffer below
     * belongs to the PASS, not to a model: it was cleared once at the begin,
     * and the depth-tested rasters skip their per-model reset so every model in
     * the pass resolves against every other one. That is a depth-buffered
     * renderer's contract (one buffer for the world), and it is only sound when
     * the caller has dropped the painter's ordering for that pass. Kept here,
     * beside the other flag, because the block after `zbuffer` has its layout
     * pinned (toridraw.c's projection asserts).
     */
    bool zbuffer_pass_open;

    /*
     * Near plane ToriDraw_Project actually used for the model it last
     * projected, which is camera->near_plane_z raised far enough that no
     * projected coordinate can leave the rasterizer's 16.16 domain. See
     * toridraw_safe_near_plane_z. Every consumer of the projection scratch —
     * the near-clip triangle builders above all — must clip against this
     * value, not the camera's, or the two disagree about where the plane is.
     */
    int projection_near_plane_z;

    struct ToriDraw_TextureState* tex_state;

    /*
     * The scene's one z-buffer scratch, screen sized. NULL unless the scene was
     * created with TORIDRAW_SCENE_MODEL_ZBUFFER (allocated lazily, on the first
     * raster of a model that opts in) or a caller sized it up front.
     *
     * Only models carrying TORIDRAW_MODEL_FLAG_ZBUFFER touch it, and each such
     * model resets the region it draws into before drawing — see
     * graphics/zdepth.h for why that reset is what bounds the effect to one
     * model.
     *
     * `zbuffer_stride` is the row stride in ELEMENTS and matches the viewport
     * stride the buffer was sized for, so a pixel at `offset` in the frame
     * buffer is at the same `offset` here. Keeping the two layouts identical is
     * what lets one offset walk both.
     */
    torizdepth_t* zbuffer;
    int zbuffer_stride;
    int zbuffer_rows;

    int* screen_vertices_x;
    int* screen_vertices_y;
    int* screen_vertices_z;
    int* orthographic_vertices_x;
    int* orthographic_vertices_y;
    int* orthographic_vertices_z;

    /*
     * Optional prepared-camera state for the projection hot path. Pointer
     * identity makes the normal render-command stream a single cheap compare;
     * callers using another camera continue through the portable kernels.
     */
    struct ToriDraw_ProjectionPreparedCamera projection_prepared_camera;
    /*
     * The screen box the AArch64 prepared kernel accumulates WHILE it
     * projects: lane-wise min x, max x, min y, max y over every full
     * four-vertex block its vector loop ran, straight from the registers the
     * screen coordinates were converted in. projection16.aarch64.S writes it
     * 128 bytes past screen_vertices_x -- immediately after the prepared
     * camera; the static asserts in toridraw.c pin both -- so the bound of a
     * large model costs four vector ops per block inside the kernel instead
     * of a second pass that reads every coordinate back.
     *
     * projection_bound_vertices is how many leading vertices the block
     * covers (a multiple of four); the caller sets it after the kernel
     * returns and ToriDraw_Project zeroes it before dispatch, so a kernel
     * that does not write the block leaves zero and
     * toridraw_projected_bound sweeps the outputs instead.
     */
    _Alignas(16) int projection_bound[4][4];
    int projection_bound_vertices;
    const struct ToriDraw_Camera* projection_prepared_camera_source;
    /* Published and cleared with the block above, and by the same function --
     * projection_prepared_camera_source guards both. Placed AFTER the source
     * pointer so the offset of projection_prepared_camera, which a static
     * assert pins relative to screen_vertices_x, does not move. */
    struct ToriDraw_ProjectionPreparedCameraFloat projection_prepared_camera_f;
    /*
     * The same camera's full cot16 -- the value the near-clip rule's safe
     * plane scales by -- so the per-model near-clip reads it here instead of
     * re-running the fov table and clamp ladder for every model in the frame
     * (toridraw_projection_near_clip_perspective). Guarded by the same
     * projection_prepared_camera_source, written by the same function. Here
     * and not in the int block above: that block's size is pinned for
     * projection16.aarch64.S. */
    int projection_prepared_cot16;

    /*
     * The placement and camera the last projected model was projected with,
     * kept for the pick: the reference's mouse test is a ray against the
     * model's 3D box (deob Statics.method129 -> method6582), and a ray cannot
     * be rebuilt from screen coordinates alone. Written once per model that
     * survives the fast cull; read only by the hit tests that follow it.
     * Here, past the block whose layout toridraw.c pins.
     */
    struct ToriDraw_Position pick_position;
    struct ToriDraw_Camera pick_camera;

    faceint_t* tmp_depth_face_count;
    faceint_t* tmp_depth_faces;
    faceint_t* tmp_priority_face_count;
    /* Sum of face depths per priority, for the flexible-priority averages in
     * sort_face_draw_order. **int, not faceint_t**: this accumulates, where
     * every other scratch array here holds one face index. A depth is 0..1499
     * and a model can have hundreds of faces at one priority, so an int16 wraps
     * — 451 faces at priority 4 on npc 999 sum past 32767 long before the
     * average is taken. The reference holds these in an int array for the same
     * reason. */
    int* tmp_priority_depth_sum;
    faceint_t* tmp_priority_faces;
    int* tmp_flex_prio11_face_to_depth;
    int* tmp_flex_prio12_face_to_depth;

    faceint_t* sm_face_depth;

    /*
     * The six screen coordinates of each accepted face, stashed by the depth
     * sort so nothing downstream has to gather them again.
     *
     * Eight ints per face: x0,x1,x2, the near-clip flag, y0,y1,y2, spare. The
     * sort already holds all six in registers -- it needs them for the winding
     * cross product -- and used to throw them away, leaving the raster pass to
     * re-read them through face_indices_a/b/c into screen_vertices_x/y, which
     * is nine dependent loads per face to recover what was in hand a moment
     * earlier. Writing them out costs six stores into a region that is a few
     * hundred bytes for a typical model and therefore always hot.
     *
     * The flag in lane 3 is the sort's `clip_candidate`, carried for the same
     * reason: the raster pass re-derived it by reading the same three vertex_x
     * entries the sort had already tested.
     *
     * Only faces the sort ACCEPTED have meaningful entries, and only they can
     * appear in tmp_face_order, so no consumer can read a stale one.
     */
    /* Two planes, four ints per face each, so the NEON sort can write four
     * faces with two interleaving stores: sm_face_x4 = {x0, x1, x2, clip},
     * sm_face_y4 = {y0, y1, y2, perm}. Allocated max_faces + 4 records, since
     * the vector sort writes whole blocks of four. */
    int* sm_face_x4;
    int* sm_face_y4;
    /*
     * The bitonic+radix sort's composite keys, (0xFFFF - depth) << 16 | face,
     * and the radix sort's bounce buffer. Sized to the next power of two above
     * max_faces plus four lanes of slack for the unconditional pack store.
     */
    uint32_t* sm_sort_keys;
    uint32_t* sm_sort_tmp;
    /* The projected vertices of the model being sorted, interleaved as
     * {x, y, z, 0} quads: max_vertices + 4 of them, rebuilt per model by a
     * lane whose gather wants whole-register loads (the A32 NEON lane; see
     * its block4). NULL until the bitonic+radix scratch is allocated. */
    int* sm_vertex_xyz;
    /*
     * The same vertices as {x - box_min_x, y - box_min_y, z, 0} int16 quads,
     * for the A32 lane's eight-face K16 block: a model whose screen box is
     * under 32K wide and tall has every rebased coordinate and every winding
     * delta an exact int16, and the products exact int32 (see the lane).
     * (max_vertices + 8) quads.
     */
    int16_t* sm_vertex_xyz16;
    /*
     * The screen box toridraw_projected_bound swept for the model last
     * projected, RAW: min x, max x, min y, max y in the projection's own
     * space, before the viewport offset and the pick dilation that go into
     * `aabb`. What a sort lane reads to classify a model's extent.
     */
    int projected_box[4];
    /*
     * The depth range a lane could prove for the model it just culled, from
     * the z range of its vertices: every accepted face's depth is in
     * [sm_sort_depth_lo, sm_sort_depth_hi]. The dispatcher resets both to
     * "unknown" (0, INT_MAX) before the lane runs; a lane that sweeps the
     * vertices anyway (the A32 lane's interleave pass) narrows them for
     * free, and a range under 256 levels lets the radix finish in ONE pass.
     */
    int sm_sort_depth_lo;
    int sm_sort_depth_hi;
    /*
     * Whether the LAST sort actually filled sm_face_x4/y4, which is not the same
     * question as whether the build can. Three things have to hold -- the
     * kernel wanted it (its raster has a whole-model door and its sort can
     * stash -- see sd_wants_presort; no caller states this), the batched
     * kernels are armed, and this is a small-mode scene, since sm_face_x4/y4
     * are allocated nowhere else. The batched raster
     * walk requires this rather than re-deriving it, so the side that writes
     * the buffer and the side that reads it cannot disagree.
     */
    int sm_face_xy_valid;
    int* sm_depth_offset;
    int* sm_depth_cursor;
    faceint_t* sm_faces_by_depth;
    int sm_prio_count[13];
    int* sm_prio_offset;
    /* Thirteen slices, one per priority band, laid out by
     * toridraw_prio_slice_base -- never `prio * max_faces`. */
    faceint_t* sm_prio_faces;
    int* sm_flex_prio11_face_to_depth;
    int* sm_flex_prio12_face_to_depth;

    int* tmp_face_order;
    int tmp_face_order_count;

    struct ToriDraw_EventQueue event_queue;
    /* No renderer that reads resource loads is running (Soft3D reads the
     * scene directly): model, animation, texture and zone events are not
     * queued, and no zone is planned. A retained renderer brought up later asks for the scene
     * whole (ToriDraw_SceneReemitRendererLoads), so nothing is lost -- and a
     * world load no longer queues ~42,000 events (3.5 MB at 32-bit) that
     * nothing reads. Zero (calloc) is "on", the old behaviour.
     * @see ToriDraw_SceneSetRendererResources. */
    bool renderer_resources_off;
    struct ToriDraw_Map* models_hmap;
    struct ToriDraw_Map* animation_hmap;
    /* Every id animation_hmap has gained, in the order it gained them
     * (ToriDraw_SceneAnimationLog): how a reader copying the registry
     * elsewhere finds what is new since it last looked. Never shrinks; the
     * registry never removes an entry. */
    int* animation_log;
    int animation_log_count;
    int animation_log_cap;
    /* The registered animations whose matrices are here, what those take, and the
     * clock their showing is kept by (ToriDraw_SceneSkeletalTick), which is also when
     * the next look for some to let go is due. */
    int* skeletal_ids;
    int skeletal_count;
    int skeletal_cap;
    size_t skeletal_bytes;
    uint32_t skeletal_clock;
    uint32_t skeletal_trim_at;
    struct ToriDraw_Map* sprites_hmap;
    struct ToriDraw_Map* fonts_hmap;
    /** Monotonic version of model/sprite/font registry mutations. UITree uses
     *  this instead of map cardinality so same-id replacements are visible. */
    uint64_t ui_asset_revision;
    /** Decoded sound clips by id — see ToriDraw_SceneSoundAdd. */
    struct ToriDraw_Map* sounds_hmap;
    /** Always-resident cache fonts indexed by revconfig cache_font_id 0–3. */
    struct ToriDraw_Font* cache_fonts[TORIDRAW_CACHE_FONT_SLOT_COUNT];
    struct ToriDraw_IntrusiveList elements;
    /* Where the elements live: slabs of TORIDRAW_SCENE_ELEMENT_SLAB, made as
     * the element count grows and freed only with the scene (an element is
     * recycled through the list's free list, never freed alone). One
     * allocation per slab instead of one per element: a LostCity region holds
     * ~22,000, each a block with its own headers. */
    struct ToriDraw_SceneElementSlab* element_slabs;
    int element_slab_used;

    /*
     * Models this scene's elements share between them, NULL until something
     * asks. See toridraw_shared_model.h; reach it through
     * ToriDraw_SceneSharedModels / ToriDraw_SceneSharedFaces, each built on
     * the first ask.
     *
     * It belongs to the scene because its entries are held by the scene's
     * elements and by nothing else: the store retains nothing of its own, so
     * clearing the element pool empties it and freeing the scene -- after the
     * graph shutdown that disposes those elements -- is what frees it.
     */
    struct ToriDraw_SharedModelStore* shared_models;
    struct ToriDraw_SharedFacesStore* shared_faces;
    /* Lent placements' lit colours, shared by content
     * (ToriDraw_SceneLitColours). */
    struct ToriDraw_LitColoursStore* lit_colours;

    /** Between ToriDraw_SceneWorldBegin and _End: a build in place of view
     *  0's static world, sent as its zones at the End. */
    bool world_building;
    /** The pool whose elements' renderer loads are withheld, plus one; 0 =
     *  none (ToriDraw_SceneSetDeferredPool). Plus one so a zeroed scene --
     *  every scene, at creation -- defers nothing. */
    int deferred_pool_plus1;
    /** The renderer keeps what it was sent (ToriDraw_SceneSetRetained). */
    bool retained;
    /** The renderer's world is on the replace path: not whole, not drawn
     *  (ToriDraw_SceneSetWorldPending). */
    bool world_pending;
    /** A build in place the renderer has not taken yet puts it on the replace
     *  path, so the frame built before it takes it is blanked too
     *  (ToriDraw_SceneWorldPending); cleared when it takes it
     *  (ToriDraw_SceneWorldReplaceTaken). Only for a retained renderer. */
    bool world_replace_queued;
    /** Whoever decides what is shown has not enough of it for a picture
     *  (ToriDraw_SceneSetWorldAwaited). */
    bool world_awaited;
    /** The kept zones' records of this frame's ZONE_KEEP events (their
     *  keep_first / keep_count), emptied with the event queue. */
    struct ToriDraw_ZoneKeepEntry* zone_keep_entries;
    int zone_keep_count;
    int zone_keep_cap;
    /** Zones the rules would have kept and were sent after all, since the
     *  last present and at it: their members did not match the drawn one's
     *  records (the count check). */
    int zone_keep_fallbacks;
    int zone_keep_fallbacks_presented;
    /** Zones held at a coordinate of the window to come that were not kept,
     *  since the last present and at it: refused by the reuse rule (or no
     *  facts to judge by), or dirty / an add lost. */
    int zone_rule_refused;
    int zone_rule_refused_presented;
    int zone_dirty_refused;
    int zone_dirty_refused_presented;
    /** No zone is kept: every window is sent whole (ToriDraw_SceneSetZoneReuse;
     *  a comparison against a build that had no reuse). */
    bool zone_reuse_off;
    /** TORIRS_ZONE_REUSE_CHECK=1 (ToriDraw_SceneSetZoneReuseCheck): every
     *  zone sent keeps what its adds baked from, and a keep the rules allow
     *  is compared against what the window to come would send, aborting on
     *  a difference. Off: nothing of it is kept or done. */
    bool zone_reuse_check;
    /** Under the cross-check, the keeps and records compared since the last
     *  present (said at it, on stderr). */
    int zone_checked_keeps;
    int zone_checked_records;
    int zone_checked_animated;
    /** Where the serial tags of the zones sent go next (never 0). */
    uint32_t zone_tag_next;
    /** The reuse rule and the build facts it reads
     *  (ToriDraw_SceneSetZoneReuseRule / _SetZoneFacts): published for a
     *  pool and not yet planned, and the drawn window's. */
    ToriDraw_ZoneReuseRule zone_reuse_rule;
    struct ToriDraw_ZoneFacts zone_facts_pending[TORIDRAW_ZONE_FACTS_PENDING];
    struct ToriDraw_ZoneFacts zone_facts_drawn;
    /** View 0's static pool's window (ToriDraw_SceneSetZoneWindow). */
    struct ToriDraw_ZoneWindow zone_window_live;
    /** The zones the renderer holds, as this scene sent them: presented
     *  (the live window's) or pending (sent for the window to come). */
    /** View 0's static world, by zone and version (toridraw_scene_zones.h); its
     *  base in scene units from the world's corner. */
    struct ToriDraw_SceneZone* zones;
    int zones_count; /* slots ever used */
    int zones_cap;
    int zones_free; /* none below it */
    int zones_live;
    int zones_shown;
    int zone_base_x;
    int zone_base_z;
    struct ToriDraw_ZoneSent* zones_sent;
    int zones_sent_count;
    int zones_sent_cap;
    /** View 0's static world arriving zone by zone (ToriDraw_SceneStreamBegin);
     *  NULL when it is all there. */
    struct ToriDraw_ZoneStream* stream;
    int stream_pool_plus1; /* its elements' pool until they arrive; 0 none */
    /** What the last stream did (ToriDraw_SceneStreamLast). */
    struct ToriDraw_StreamStats
    {
        int zones;
        int older;       /* an older version stood for */
        int edges;       /* of them, from the old window's edge ring */
        int kept;        /* the renderer kept its buffer of */
        int carried;     /* taken over whole from the window before */
        int waiting_max; /* arrived and not shown, at once, seams aside */
        int held_max;    /* and with those held for a seam */
    } stream_last;
    /** Models of cleared elements whose free was deferred
     *  (ToriDraw_SceneClearPoolDeferFree), freed a few at a time by
     *  ToriDraw_SceneGraveyardDrain. */
    struct ToriDraw_ModelHandle* graveyard;
    int graveyard_count;
    int graveyard_cap;

    /*
     * Ids of elements the per-cycle animation tick has to visit — those with a
     * seq bound that is not externally driven. The pool is dominated by static
     * scenery, so scanning every slot each cycle to find the handful of
     * animated ones was pure overhead. Every change of an element's sequence,
     * and of whether it is seen, notes it (td_anim_list_note); it is made anew
     * from all of them only when anim_list_dirty is set
     * (ToriDraw_SceneAnimatedElements).
     *
     * Entries are only a hint: consumers still re-check liveness and
     * anim_seq_id, so a stale id is harmless. One that leaves the list while it
     * is walked leaves the last id where it was too, so none is passed over.
     */
    int* anim_list;
    int anim_list_count;
    int anim_list_cap;
    bool anim_list_dirty;
    /** The last element serial handed out (ToriDraw_SceneElementSerial). */
    uint32_t element_serial;

    /* TORIDRAW_SCENE_SCRATCH_RSZBUF: one allocation, the rev-241 projection's
     * output and the rev-241 face walk's ordering scratch. NULL until an
     * rszbuffered table is taken. Last, clear of the projection block whose
     * layout toridraw.c pins. */
    struct ToriDraw_RsZbufModel* rszbuf;
};

#define TORIDRAW_CULL_VISIBLE 0
#define TORIDRAW_CULL_FAST 1
#define TORIDRAW_CULL_AABB 2
#define TORIDRAW_CULL_ERROR 3

static inline int*
ToriDraw_FaceOrder(struct ToriDraw_Scene* scene)
{
    return scene->tmp_face_order;
}

static inline int
ToriDraw_FaceOrderCount(struct ToriDraw_Scene* scene)
{
    return scene->tmp_face_order_count;
}

#endif
