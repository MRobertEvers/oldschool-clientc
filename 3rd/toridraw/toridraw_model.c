#include "toridraw_model.h"
#include "toridraw_alloc.h"

#include "osrs/palette.h"
#include "toridraw_animation.h"
#include "toridraw_lighting.h"
#include "toridraw_math.h"
#include "toridraw_model_transform.h"
#include "toridraw_shared_model.h"

#include <assert.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ToriDraw_AnimTransform
{
    int origin_x;
    int origin_y;
    int origin_z;
};

/*
 * Clamp, as the name has always claimed -- it used to be a bare truncating cast.
 *
 * `vertexint_t` is int16_t, so a transform that drives a coordinate past 32767
 * WRAPS to the opposite extreme, and every face touching that vertex becomes a
 * screen-crossing shard. Clamping keeps the damage local to the vertex that
 * overflowed instead of teleporting it, which is the difference between a
 * visibly distorted limb and geometry sprayed across the arena.
 *
 * This is containment, not a fix: a model reaching these values is already
 * wrong upstream (the QBD hit radius 32,969 and a depth bias of 38,548 against
 * a 16,384-level table, which is what made her vanish). Clamping stops the
 * wrap; it does not stop the explosion.
 */
static vertexint_t
ToriDraw_AnimVertexintClamp(int v)
{
    if( v > 32767 )
        return (vertexint_t)32767;
    if( v < -32768 )
        return (vertexint_t)(-32768);
    return (vertexint_t)v;
}

static void
ToriDraw_AnimApplyTransform(
    struct ToriDraw_AnimTransform* transform,
    int type,
    const uint8_t* bone_group,
    int bone_group_length,
    int arg_x,
    int arg_y,
    int arg_z,
    struct ToriDraw_Model* model)
{
    struct ToriDraw_Bones* vertex_bones = ToriDraw_ModelColdRead(model)->vertex_bones;
    struct ToriDraw_Bones* face_bones = ToriDraw_ModelColdRead(model)->face_bones;
    vertexint_t* vertices_x = model->vertices_x;
    vertexint_t* vertices_y = model->vertices_y;
    vertexint_t* vertices_z = model->vertices_z;
    alphaint_t* face_alphas = model->face_alphas;

    switch( type )
    {
    case 0:
    {
        if( !vertex_bones || !vertex_bones->bones )
            return;

        int avg_x = 0;
        int avg_y = 0;
        int avg_z = 0;
        int count = 0;

        for( int i = 0; i < bone_group_length; i++ )
        {
            int bone_index = bone_group[i];
            if( bone_index >= vertex_bones->bones_count )
                continue;

            boneint_t* bone = vertex_bones->bones[bone_index];
            int bone_length = vertex_bones->bones_sizes[bone_index];

            for( int j = 0; j < bone_length; j++ )
            {
                boneint_t vertex_index = bone[j];
                avg_x += vertices_x[vertex_index];
                avg_y += vertices_y[vertex_index];
                avg_z += vertices_z[vertex_index];
                count++;
            }
        }

        if( count > 0 )
        {
            transform->origin_x = arg_x + avg_x / count;
            transform->origin_y = arg_y + avg_y / count;
            transform->origin_z = arg_z + avg_z / count;
        }
        else
        {
            transform->origin_x = arg_x;
            transform->origin_y = arg_y;
            transform->origin_z = arg_z;
        }

        /*
         * TORIRS_ORIGIN_PROBE: an ORIGIN (type 0) op that lands far outside the
         * model it pivots.
         *
         * Every later rotate in the frame is relative to this point, so a bad
         * pivot is what turns a plausible keyframe into geometry at the far
         * rail -- and it is the difference between "this animation asks for a
         * big pose" and "this frame decoded wrong". `arg_*` is the frame's own
         * decoded value; the averaged term is the centroid of the bone group it
         * names. Printing both says which half is unreasonable: a wild `arg`
         * means the frame data, a wild centroid means the bone group (a label
         * naming vertices this model does not have).
         */
        /* Probed once: this runs for every ORIGIN op of every posed frame,
         * the same reason TORIRS_ANIM_RECAPTURE is cached below. */
        static int origin_probe = -1;
        if( origin_probe < 0 )
            origin_probe = getenv("TORIRS_ORIGIN_PROBE") != NULL;
        if( origin_probe )
        {
            int const ox = transform->origin_x;
            int const oy = transform->origin_y;
            int const oz = transform->origin_z;
            int const worst = model->has_bounds_cylinder ? model->bounds_cylinder.radius : 0;
            int const limit = worst > 4096 ? worst * 4 : 16384;

            if( ox > limit || ox < -limit || oy > limit || oy < -limit || oz > limit ||
                oz < -limit )
                fprintf(
                    stderr,
                    "origin_probe: model=%p vc=%d ORIGIN=(%d,%d,%d) from arg=(%d,%d,%d) + "
                    "centroid=(%d,%d,%d) over %d verts in %d bone group(s) [model radius %d]\n",
                    (void*)model, model->vertex_count, ox, oy, oz, arg_x, arg_y, arg_z,
                    avg_x / count, avg_y / count, avg_z / count, count, bone_group_length,
                    worst);
        }
        break;
    }
    case 1:
    {
        if( !vertex_bones || !vertex_bones->bones )
            return;

        for( int i = 0; i < bone_group_length; i++ )
        {
            int bone_index = bone_group[i];
            if( bone_index >= vertex_bones->bones_count )
                continue;

            boneint_t* bone = vertex_bones->bones[bone_index];
            int bone_length = vertex_bones->bones_sizes[bone_index];

            for( int j = 0; j < bone_length; j++ )
            {
                int vertex_index = bone[j];
                vertices_x[vertex_index] =
                    ToriDraw_AnimVertexintClamp((int)vertices_x[vertex_index] + arg_x);
                vertices_y[vertex_index] =
                    ToriDraw_AnimVertexintClamp((int)vertices_y[vertex_index] + arg_y);
                vertices_z[vertex_index] =
                    ToriDraw_AnimVertexintClamp((int)vertices_z[vertex_index] + arg_z);
            }
        }
        break;
    }
    case 2:
    {
        if( !vertex_bones || !vertex_bones->bones )
            return;

        /* The rotation is the same for every vertex this transform touches,
         * so resolving it -- three angle reductions and up to six trig table
         * reads -- belongs here and not in the innermost loop. The pivot is
         * hoisted with it: the loop writes through vertices_*, which the
         * compiler cannot always prove does not alias `transform`, so it was
         * re-loading the origin on every vertex as well. */
        int const pitch = (arg_x & 255) * 8;
        int const yaw = (arg_y & 255) * 8;
        int const roll = (arg_z & 255) * 8;
        int const sin_roll = roll != 0 ? ToriDraw_Sin(roll) : 0;
        int const cos_roll = roll != 0 ? ToriDraw_Cos(roll) : 0;
        int const sin_pitch = pitch != 0 ? ToriDraw_Sin(pitch) : 0;
        int const cos_pitch = pitch != 0 ? ToriDraw_Cos(pitch) : 0;
        int const sin_yaw = yaw != 0 ? ToriDraw_Sin(yaw) : 0;
        int const cos_yaw = yaw != 0 ? ToriDraw_Cos(yaw) : 0;
        int const origin_x = transform->origin_x;
        int const origin_y = transform->origin_y;
        int const origin_z = transform->origin_z;

        for( int i = 0; i < bone_group_length; i++ )
        {
            int bone_index = bone_group[i];
            if( bone_index >= vertex_bones->bones_count )
                continue;

            boneint_t* bone = vertex_bones->bones[bone_index];
            int bone_length = vertex_bones->bones_sizes[bone_index];

            for( int j = 0; j < bone_length; j++ )
            {
                int vertex_index = bone[j];
                int x = (int)vertices_x[vertex_index] - origin_x;
                int y = (int)vertices_y[vertex_index] - origin_y;
                int z = (int)vertices_z[vertex_index] - origin_z;
                int var17;

                /* 32-bit hazard: these coordinates are relative to
                 * transform->origin_*, so a distant pivot makes the operand
                 * large even when every stored vertex is in range, and the
                 * 16.16 product overflows past ~+/-32,000. Only reachable with
                 * geometry that is already wrong (see ToriDraw_ModelCopy);
                 * guard by range once per model, not by widening every vertex. */
                if( roll != 0 )
                {
                    var17 = (sin_roll * y + cos_roll * x) >> 16;
                    y = (cos_roll * y - sin_roll * x) >> 16;
                    x = var17;
                }

                if( pitch != 0 )
                {
                    var17 = (cos_pitch * y - sin_pitch * z) >> 16;
                    z = (sin_pitch * y + cos_pitch * z) >> 16;
                    y = var17;
                }

                if( yaw != 0 )
                {
                    var17 = (sin_yaw * z + cos_yaw * x) >> 16;
                    z = (cos_yaw * z - sin_yaw * x) >> 16;
                    x = var17;
                }

                vertices_x[vertex_index] = ToriDraw_AnimVertexintClamp(x + origin_x);
                vertices_y[vertex_index] = ToriDraw_AnimVertexintClamp(y + origin_y);
                vertices_z[vertex_index] = ToriDraw_AnimVertexintClamp(z + origin_z);
            }
        }
        break;
    }
    case 3:
    {
        if( !vertex_bones || !vertex_bones->bones )
            return;

        for( int i = 0; i < bone_group_length; i++ )
        {
            int bone_index = bone_group[i];
            if( bone_index >= vertex_bones->bones_count )
                continue;

            boneint_t* bone = vertex_bones->bones[bone_index];
            int bone_length = vertex_bones->bones_sizes[bone_index];

            for( int j = 0; j < bone_length; j++ )
            {
                int vertex_index = bone[j];
                int x = (int)vertices_x[vertex_index] - transform->origin_x;
                int y = (int)vertices_y[vertex_index] - transform->origin_y;
                int z = (int)vertices_z[vertex_index] - transform->origin_z;
                /* Same 32-bit hazard as the rotate above, same reasoning. */
                x = (arg_x * x) / 128;
                y = (arg_y * y) / 128;
                z = (arg_z * z) / 128;
                vertices_x[vertex_index] = ToriDraw_AnimVertexintClamp(x + transform->origin_x);
                vertices_y[vertex_index] = ToriDraw_AnimVertexintClamp(y + transform->origin_y);
                vertices_z[vertex_index] = ToriDraw_AnimVertexintClamp(z + transform->origin_z);
            }
        }
        break;
    }
    case 5:
    {
        if( !face_alphas || !face_bones || !face_bones->bones )
            return;

        for( int i = 0; i < bone_group_length; i++ )
        {
            int bone_index = bone_group[i];
            if( bone_index >= face_bones->bones_count )
                continue;

            boneint_t* bone = face_bones->bones[bone_index];
            int bone_length = face_bones->bones_sizes[bone_index];

            for( int j = 0; j < bone_length; j++ )
            {
                int face_index = bone[j];
                int alpha = face_alphas[face_index];
                alpha += arg_x * 8;
                if( alpha < 0 )
                    alpha = 0;
                if( alpha > 255 )
                    alpha = 255;
                face_alphas[face_index] = (alphaint_t)alpha;
            }
        }
        break;
    }
    /*
     * 4 is unused; 6 never arrives (the framemap loader folds it into ROTATE --
     * see toridraw_animation_from_rscache.c, which carries the full wire table).
     * 7 (LIGHT, a per-face HSL shift) and 8/9/10 (rev-727 billboard translate /
     * rotate / scale) are unimplemented: 8/9/10 index a model's billboard list
     * rather than its vertex or face bone groups, so there is nothing here to
     * apply them to. Dropping them loses the op, not the pose.
     */
    default:
        break;
    }
}

/**
 * Recycled normals blocks.
 *
 * World lighting allocates normals for every lightable model in a six-column
 * sliding window and frees them one column later, so a region rebuild churns
 * three malloc/free pairs per model -- 7668 models on the measured scene, and
 * `TORIRS_REBUILD_TIMING=1` put that alloc pass at 3.8 ms, the largest of the
 * three column stages. Pooling by capacity removes the churn: a free pushes the
 * block, a new pops the first block already big enough. Capacities are retained
 * rather than trimmed, so the pool converges on the scene's largest models and
 * steady-state allocation drops to zero.
 *
 * Bounded so a scene full of outsized models cannot pin unbounded memory; past
 * the cap a free is a real free. Per thread (ToriDraw_NormalsPoolDrain drains
 * the calling thread's).
 */
#define TORIDRAW_NORMALS_POOL_MAX 256

/* One pool per thread: a world rebuild's worker half lights its models on a
 * worker thread while the game thread lights its own (a loc change). */
static _Thread_local struct ToriDraw_Normals* g_normals_pool[TORIDRAW_NORMALS_POOL_MAX];
static _Thread_local int g_normals_pool_count = 0;

struct ToriDraw_Normals*
ToriDraw_NormalsNew(
    int vertex_count,
    int face_count)
{
    struct ToriDraw_Normals* normals = NULL;

    for( int i = g_normals_pool_count - 1; i >= 0; i-- )
    {
        struct ToriDraw_Normals* cand = g_normals_pool[i];
        /* `face_normals` is NULL exactly when the count is zero, and callers do
         * test the pointer -- `merged_normals` is always built with
         * `face_count == 0`, so handing it a recycled block that still carries
         * another model's face buffer makes that test succeed against a buffer
         * of the wrong length. Match the shape, not just the capacity. */
        if( (face_count > 0) != (cand->face_normals_cap > 0) )
            continue;
        if( cand->vertex_normals_cap < vertex_count )
            continue;
        if( cand->face_normals_cap < face_count )
            continue;
        normals = cand;
        g_normals_pool[i] = g_normals_pool[--g_normals_pool_count];
        break;
    }

    if( !normals )
    {
        normals = TORIDRAW_MALLOC(sizeof(struct ToriDraw_Normals));
        assert(normals);
        memset(normals, 0, sizeof(struct ToriDraw_Normals));
        normals->vertex_normals = TORIDRAW_MALLOC(sizeof(struct ToriDraw_Normal) * (size_t)vertex_count);
        assert(normals->vertex_normals);
        normals->vertex_normals_cap = vertex_count;
        if( face_count > 0 )
        {
            normals->face_normals = TORIDRAW_MALLOC(sizeof(struct ToriDraw_Normal) * (size_t)face_count);
            assert(normals->face_normals);
            normals->face_normals_cap = face_count;
        }
    }

    /* Zero only what this model uses. The tail of an oversized recycled block
     * keeps the previous model's values, which is why every consumer must read
     * `*_count` and not `*_cap`. */
    memset(normals->vertex_normals, 0, sizeof(struct ToriDraw_Normal) * (size_t)vertex_count);
    normals->vertex_normals_count = vertex_count;
    normals->face_normals_count = 0;
    if( face_count > 0 )
    {
        memset(normals->face_normals, 0, sizeof(struct ToriDraw_Normal) * (size_t)face_count);
        normals->face_normals_count = face_count;
    }
    return normals;
}

void
ToriDraw_NormalsPoolDrain(void)
{
    for( int i = 0; i < g_normals_pool_count; i++ )
    {
        TORIDRAW_FREE(g_normals_pool[i]->vertex_normals);
        TORIDRAW_FREE(g_normals_pool[i]->face_normals);
        TORIDRAW_FREE(g_normals_pool[i]);
        g_normals_pool[i] = NULL;
    }
    g_normals_pool_count = 0;
}

void
ToriDraw_NormalsFree(struct ToriDraw_Normals* normals)
{
    if( !normals )
        return;
    if( g_normals_pool_count < TORIDRAW_NORMALS_POOL_MAX )
    {
        g_normals_pool[g_normals_pool_count++] = normals;
        return;
    }
    TORIDRAW_FREE(normals->vertex_normals);
    TORIDRAW_FREE(normals->face_normals);
    TORIDRAW_FREE(normals);
}

void
ToriDraw_BonesFree(struct ToriDraw_Bones* bones)
{
    if( !bones )
        return;
    if( bones->bones )
    {
        for( int i = 0; i < bones->bones_count; i++ )
            TORIDRAW_FREE(bones->bones[i]);
        TORIDRAW_FREE(bones->bones);
    }
    TORIDRAW_FREE(bones->bones_sizes);
    TORIDRAW_FREE(bones);
}

struct ToriDraw_Bones*
ToriDraw_BonesCopy(const struct ToriDraw_Bones* src)
{
    /* Whether a model HAS bones is the caller's question to answer -- an
     * unrigged model simply does not call this. Once called, a bone set that
     * is absent, empty, or half-built is a broken one. */
    assert(src);
    assert(src->bones_count > 0);
    assert(src->bones);
    assert(src->bones_sizes);

    struct ToriDraw_Bones* dst = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Bones));
    assert(dst);

    dst->bones_count = src->bones_count;
    dst->bones = TORIDRAW_CALLOC((size_t)src->bones_count, sizeof(boneint_t*));
    dst->bones_sizes = TORIDRAW_MALLOC((size_t)src->bones_count * sizeof(boneint_t));
    assert(dst->bones);
    assert(dst->bones_sizes);

    memcpy(dst->bones_sizes, src->bones_sizes, (size_t)src->bones_count * sizeof(boneint_t));

    for( int i = 0; i < src->bones_count; i++ )
    {
        int const bone_length = (int)src->bones_sizes[i];
        if( bone_length <= 0 || !src->bones[i] )
        {
            dst->bones[i] = NULL;
            continue;
        }

        dst->bones[i] = TORIDRAW_MALLOC((size_t)bone_length * sizeof(boneint_t));
        assert(dst->bones[i]);
        memcpy(dst->bones[i], src->bones[i], (size_t)bone_length * sizeof(boneint_t));
    }

    return dst;
}

struct ToriDraw_ModelCold*
ToriDraw_ModelColdWrite(struct ToriDraw_Model* model)
{
    assert(model);
    if( !model->cold )
    {
        model->cold = TORIDRAW_CALLOC(1, sizeof(*model->cold));
        assert(model->cold);
    }
    return model->cold;
}

void
ToriDraw_ModelColdTrim(struct ToriDraw_Model* model)
{
    struct ToriDraw_ModelCold const* cold;

    assert(model);
    cold = model->cold;
    if( !cold )
        return;
    /* Member by member, not memcmp: the padding is whatever the block was
     * filled from (a wire part, a struct copy). The placement ints count
     * even when post_resize is clear -- ToriDraw_ModelSetPostResize keeps
     * an identity 128 there once a model has a record. */
    if( cold->original_vertices_x || cold->original_vertices_y || cold->original_vertices_z ||
        cold->original_face_alphas || cold->normals || cold->merged_normals ||
        cold->vertex_bones || cold->face_bones || cold->animaya_group_counts ||
        cold->animaya_groups || cold->animaya_scales || cold->animaya_vertex_count != 0 ||
        cold->post_transform || cold->post_resize || cold->post_resize_x != 0 ||
        cold->post_resize_z != 0 || cold->post_resize_height != 0 || cold->post_orient != 0 ||
        cold->post_offset_x != 0 || cold->post_offset_y != 0 || cold->post_offset_z != 0 )
        return;
    TORIDRAW_FREE(model->cold);
    model->cold = NULL;
}

void
ToriDraw_ModelFree_arrays(struct ToriDraw_Model* m)
{
    /* One block, or thirteen arrays. @see ToriDraw_Model::arrays_block. */
    if( m->arrays_block )
    {
        TORIDRAW_FREE(m->arrays_block);
    }
    else
    {
        TORIDRAW_FREE(m->vertices_x);
        TORIDRAW_FREE(m->vertices_y);
        TORIDRAW_FREE(m->vertices_z);
        TORIDRAW_FREE(m->face_colors_a);
        TORIDRAW_FREE(m->face_colors_b);
        TORIDRAW_FREE(m->face_colors_c);

        /* Every array is this model's -- that is what the type means now. A
         * placement borrowing its faces is a ToriDraw_ModelLentFaces, which
         * NULLs the twelve aliases before calling this and then drops its
         * share of the loan; see ToriDraw_ModelLentFacesFree. */
#define TORIDRAW_FACE_FREE(field) TORIDRAW_FREE(m->field);
        TORIDRAW_MODEL_FACE_FIELDS(TORIDRAW_FACE_FREE)
#undef TORIDRAW_FACE_FREE
    }
    /* Never in the block: owned words are their own allocation, shared ones
     * the template's. */
    ToriDraw_FaceInfosFree(&m->face_infos);

    if( m->cold )
    {
        struct ToriDraw_ModelCold* cold = m->cold;

        TORIDRAW_FREE(cold->original_vertices_x);
        TORIDRAW_FREE(cold->original_vertices_y);
        TORIDRAW_FREE(cold->original_vertices_z);
        TORIDRAW_FREE(cold->original_face_alphas);
        ToriDraw_NormalsFree(cold->normals);
        ToriDraw_NormalsFree(cold->merged_normals);
        ToriDraw_BonesFree(cold->vertex_bones);
        ToriDraw_BonesFree(cold->face_bones);
        ToriDraw_ModelAnimayaFree(m);
        TORIDRAW_FREE(cold);
        m->cold = NULL;
    }
}

/* Every array ToriDraw_ModelPackArrays moves, with its byte length. */
#define TD_MODEL_PACK_ARRAYS(X, m)                                                                 \
    X(vertices_x, (size_t)(m)->vertex_count * sizeof(vertexint_t))                                 \
    X(vertices_y, (size_t)(m)->vertex_count * sizeof(vertexint_t))                                 \
    X(vertices_z, (size_t)(m)->vertex_count * sizeof(vertexint_t))                                 \
    X(face_colors_a, (size_t)(m)->face_count * sizeof(hsl16_t))                                    \
    X(face_colors_b, (size_t)(m)->face_count * sizeof(hsl16_t))                                    \
    X(face_colors_c, (size_t)(m)->face_count * sizeof(hsl16_t))                                    \
    X(face_indices_a, (size_t)(m)->face_count * sizeof(faceint_t))                                 \
    X(face_indices_b, (size_t)(m)->face_count * sizeof(faceint_t))                                 \
    X(face_indices_c, (size_t)(m)->face_count * sizeof(faceint_t))                                 \
    X(face_colors, (size_t)(m)->face_count * sizeof(hsl16_t))                                      \
    X(face_textures, (size_t)(m)->face_count * sizeof(faceint_t))                                  \
    X(face_alphas, (size_t)(m)->face_count * sizeof(alphaint_t))                                   \
    X(face_priorities, ((size_t)(m)->face_count + 1u) / 2u) /* two 4-bit priorities a byte */     \
    X(face_z_offsets, (size_t)(m)->face_count * sizeof(int8_t))                                    \
    X(textured_p_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t))                 \
    X(textured_m_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t))                 \
    X(textured_n_coordinate, (size_t)(m)->textured_face_count * sizeof(faceint_t))                 \
    X(texture_render_types, (size_t)(m)->textured_face_count * sizeof(uint8_t))                    \
    X(face_texture_coords, (size_t)(m)->face_count * sizeof(faceint_t))

/* A slice's bytes rounded up to the vertex alignment, so every slice after it
 * starts on that boundary too. */
static size_t
td_model_pack_slice(size_t bytes)
{
    return (bytes + (TORIDRAW_VERTEX_ARRAY_ALIGN - 1u)) & ~(size_t)(TORIDRAW_VERTEX_ARRAY_ALIGN - 1u);
}

void
ToriDraw_ModelPackArrays(struct ToriDraw_Model* m)
{
    size_t total = 0;
    unsigned char* block;
    unsigned char* at;

    assert(m);
    if( m->arrays_block )
        return;
#define TD_PACK_SIZE(field, bytes)                                                                 \
    if( m->field && (bytes) > 0 )                                                                  \
        total += td_model_pack_slice(bytes);
    TD_MODEL_PACK_ARRAYS(TD_PACK_SIZE, m)
#undef TD_PACK_SIZE
    if( total == 0 )
        return;

    block = TORIDRAW_MALLOC(total);
    assert(block);
    assert(TORIDRAW_VERTEX_ARRAY_ALIGNED(block));
    at = block;
#define TD_PACK_MOVE(field, bytes)                                                                 \
    if( m->field && (bytes) > 0 )                                                                  \
    {                                                                                              \
        memcpy(at, m->field, (bytes));                                                             \
        TORIDRAW_FREE(m->field);                                                                   \
        m->field = (void*)at;                                                                      \
        at += td_model_pack_slice(bytes);                                                          \
    }                                                                                              \
    else if( m->field )                                                                            \
    {                                                                                              \
        /* A zero-length array: nothing to keep, and nothing the block covers. */                 \
        TORIDRAW_FREE(m->field);                                                                   \
        m->field = NULL;                                                                           \
    }
    TD_MODEL_PACK_ARRAYS(TD_PACK_MOVE, m)
#undef TD_PACK_MOVE
    assert(at == block + total);
    m->arrays_block = block;
}

void
ToriDraw_ModelAnimayaFree(struct ToriDraw_Model* model)
{
    struct ToriDraw_ModelCold* cold;

    if( !model )
        return;
    cold = model->cold;
    if( !cold )
        return;
    if( cold->animaya_groups )
    {
        for( int i = 0; i < cold->animaya_vertex_count; i++ )
            TORIDRAW_FREE(cold->animaya_groups[i]);
        TORIDRAW_FREE(cold->animaya_groups);
    }
    if( cold->animaya_scales )
    {
        for( int i = 0; i < cold->animaya_vertex_count; i++ )
            TORIDRAW_FREE(cold->animaya_scales[i]);
        TORIDRAW_FREE(cold->animaya_scales);
    }
    TORIDRAW_FREE(cold->animaya_group_counts);
    cold->animaya_groups = NULL;
    cold->animaya_scales = NULL;
    cold->animaya_group_counts = NULL;
    cold->animaya_vertex_count = 0;
}

struct ToriDraw_ModelHD*
ToriDraw_ModelHDFromModel(struct ToriDraw_Model* model)
{
    struct ToriDraw_ModelHD* hd;

    assert(model);

    hd = (struct ToriDraw_ModelHD*)TORIDRAW_CALLOC(1, sizeof(*hd));
    assert(hd);
    /* The shell is copied by value below and the original is freed without
     * going through ToriDraw_ModelFree, so a borrowed-topology holder would be
     * duplicated into the HD model and never dropped. No HD model is built from
     * a scene placement today; this is what says so. */


    /* By value: the arrays are pointers and move with the struct, so freeing
     * the shell afterwards must not go through ToriDraw_ModelFree — that would
     * release the arrays the HD model now owns. */
    hd->base = *model;
    TORIDRAW_FREE(model);
    return hd;
}

void
ToriDraw_ModelHDFree(struct ToriDraw_ModelHD* hd)
{
    if( !hd )
        return;
    TORIDRAW_FREE(hd->texture_mappings);
    hd->texture_mappings = NULL;
    /* The base is embedded by value, so its arrays are released here and the
     * single allocation covering both is freed once. */
    ToriDraw_ModelFree_arrays(&hd->base);
    TORIDRAW_FREE(hd);
}

void
ToriDraw_ModelFree(struct ToriDraw_Model* model)
{
    /* A ToriDraw_Model owns everything, so this frees everything. The shared
     * regimes are other types and have their own release paths, reached through
     * ToriDraw_ModelHandleFree -- which is why nothing here has to ask what
     * kind of model this is. */
    if( !model )
        return;
    ToriDraw_ModelFree_arrays(model);
    TORIDRAW_FREE(model);
}

void
ToriDraw_ModelAssertPnmTextureInvariant(struct ToriDraw_Model const* model)
{
    assert(model);

    if( !model->face_texture_coords || model->face_count <= 0 )
        return;

    for( int i = 0; i < model->face_count; i++ )
    {
        const int texture_face = model->face_texture_coords[i];
        if( texture_face == -1 )
            continue;

        assert(model->textured_face_count > 0);
        assert(model->textured_p_coordinate != NULL);
        assert(model->textured_m_coordinate != NULL);
        assert(model->textured_n_coordinate != NULL);
        assert(texture_face >= 0);
        assert(texture_face < model->textured_face_count);

        /* Only render type 0 stores vertex indices here; types 1-3 store a raw
         * projection axis, which is not an index and is normally out of range.
         * See the field comment in the cache decoder. */
        const int render_type =
            model->texture_render_types ? (model->texture_render_types[texture_face] & 0xFF) : 0;
        if( render_type != 0 )
            continue;

        const int p = model->textured_p_coordinate[texture_face];
        const int m = model->textured_m_coordinate[texture_face];
        const int n = model->textured_n_coordinate[texture_face];
        assert(p >= 0 && p < model->vertex_count);
        assert(m >= 0 && m < model->vertex_count);
        assert(n >= 0 && n < model->vertex_count);
    }
}

static int
ToriDraw_ModelNeedsFaceNormals(struct ToriDraw_Model* model)
{
    struct ToriDraw_FaceInfos const fi = model->face_infos;
    if( !fi.words || !(fi.flags & TORIDRAW_FACEINFOS_ANY_FLAT) )
        return 0;
    int fc = model->face_count;
    for( int i = 0; i < fc; i++ )
    {
        if( ToriDraw_FaceInfosType(fi, i) == 1 )
            return 1;
    }
    return 0;
}

void
ToriDraw_ModelAllocNormals(struct ToriDraw_Model* model)
{
    assert(model);
    if( ToriDraw_ModelColdRead(model)->normals )
        return;
    int face_n = ToriDraw_ModelNeedsFaceNormals(model) ? model->face_count : 0;
    ToriDraw_ModelColdWrite(model)->normals = ToriDraw_NormalsNew(model->vertex_count, face_n);
}

void
ToriDraw_ModelAllocMergedNormals(struct ToriDraw_Model* model)
{
    assert(model);
    if( ToriDraw_ModelColdRead(model)->merged_normals )
        return;
    ToriDraw_ModelColdWrite(model)->merged_normals = ToriDraw_NormalsNew(model->vertex_count, 0);
}

void
ToriDraw_ModelCalculateVertexNormals(struct ToriDraw_Model* model)
{
    assert(model);
    ToriDraw_ModelAllocNormals(model);
    struct ToriDraw_Normals* nm = model->cold->normals;
    assert(nm);

    int vc = model->vertex_count;
    int fc = model->face_count;
    ToriDraw_CalculateVertexNormals(
        nm->vertex_normals,
        nm->face_normals,
        vc,
        model->face_indices_a,
        model->face_indices_b,
        model->face_indices_c,
        model->vertices_x,
        model->vertices_y,
        model->vertices_z,
        fc);

    struct ToriDraw_Normals* mm = model->cold->merged_normals;
    if( mm && mm->vertex_normals )
        memcpy(mm->vertex_normals, nm->vertex_normals, sizeof(struct ToriDraw_Normal) * (size_t)vc);
}

void
ToriDraw_ModelFreeNormals(struct ToriDraw_Model* model)
{
    assert(model);
    /* Each on its own: merged normals are allocated apart from the normals
     * (ToriDraw_ModelAllocMergedNormals), and returning early on a NULL
     * `normals` left a model's merged set behind for good. */
    if( !model->cold )
        return;
    ToriDraw_NormalsFree(model->cold->normals);
    ToriDraw_NormalsFree(model->cold->merged_normals);
    model->cold->normals = NULL;
    model->cold->merged_normals = NULL;
    /* Lighting is the usual reason a model had a cold block at all: a loc
     * gets normals for its lighting pass and drops them after, and keeping
     * the emptied block would cost every lit placement the bytes the block
     * exists to save. */
    ToriDraw_ModelColdTrim(model);
}

/* TORIRS_ANIM_RECAPTURE, read once: on the game thread before a worker thread
 * builds (ToriDraw_PrepareStatics), so no thread reads the environment
 * while another may write it. */
static int g_td_recapture_env = -1;

static int
td_model_recapture_env(void)
{
    if( g_td_recapture_env < 0 )
        g_td_recapture_env = getenv("TORIRS_ANIM_RECAPTURE") != NULL;
    return g_td_recapture_env;
}

void
ToriDraw_PrepareStatics(void)
{
    (void)td_model_recapture_env();
}

void
ToriDraw_ModelCaptureOriginalVertices(struct ToriDraw_Model* model)
{
    size_t const vc = (size_t)model->vertex_count;
    const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(model);
    struct ToriDraw_ModelCold* cold;

    /*
     * TORIRS_ANIM_RECAPTURE: catch a capture that overwrites a live bind pose.
     *
     * The originals ARE the bind pose -- the renderer restores them and applies
     * the keyframe to them, every frame. Capturing while the model is posed
     * makes the posed geometry the new bind, so the next keyframe stacks on top
     * of the last one and the model inflates without bound. Nothing errors; the
     * only visible sign is the geometry growing, which is why this reports the
     * overwrite itself rather than waiting for the size to become absurd.
     *
     * Comparing against the EXISTING originals is what makes it specific: a
     * re-capture of an unposed model is a harmless no-op and stays silent.
     *
     * The env is probed once per process: this runs for every scene element a
     * map rebuild creates, and per-call getenv was hot in a rebuild profile.
     */
    if( td_model_recapture_env() && bind->original_vertices_x &&
        bind->original_vertices_y && bind->original_vertices_z && vc > 0 )
    {
        size_t differ = 0;
        int worst = 0;
        for( size_t i = 0; i < vc; i++ )
        {
            int dx = (int)model->vertices_x[i] - (int)bind->original_vertices_x[i];
            int dy = (int)model->vertices_y[i] - (int)bind->original_vertices_y[i];
            int dz = (int)model->vertices_z[i] - (int)bind->original_vertices_z[i];
            int d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) + (dz < 0 ? -dz : dz);
            if( d )
            {
                differ++;
                if( d > worst )
                    worst = d;
            }
        }
        if( differ )
            fprintf(
                stderr,
                "anim_recapture: model=%p verts=%d POSED vertices captured as bind "
                "(%zu/%zu moved, worst delta %d) -- the next keyframe will stack "
                "on this pose\n",
                (void*)model, model->vertex_count, differ, vc, worst);
    }

    /* Re-capture, not first capture: this runs again on every SetModel /
     * SetAnimation / SetAnimationSeq, and a bind takes two of those in a row
     * (app_world_try_bind_seq). Dropping the previous buffers on the floor leaks
     * 6 bytes per vertex per call, which on a 7,837-vertex import like the QBD is
     * ~46 KB every time its sequence changes -- once per attack, per phase, per
     * retype -- plus the face-alpha copy. Free before reallocating. */
    if( model->cold )
    {
        cold = model->cold;
        TORIDRAW_FREE(cold->original_vertices_x);
        TORIDRAW_FREE(cold->original_vertices_y);
        TORIDRAW_FREE(cold->original_vertices_z);
        TORIDRAW_FREE(cold->original_face_alphas);
        cold->original_vertices_x = NULL;
        cold->original_vertices_y = NULL;
        cold->original_vertices_z = NULL;
        cold->original_face_alphas = NULL;
    }

    if( vc == 0 )
    {
        ToriDraw_ModelColdTrim(model);
        return;
    }

    cold = ToriDraw_ModelColdWrite(model);

    cold->original_vertices_x = TORIDRAW_MALLOC(vc * sizeof(vertexint_t));
    cold->original_vertices_y = TORIDRAW_MALLOC(vc * sizeof(vertexint_t));
    cold->original_vertices_z = TORIDRAW_MALLOC(vc * sizeof(vertexint_t));
    /* ToriDraw_ModelAnimateReset gates on original_vertices_x alone, so a
     * partial capture would let it memcpy from a NULL y/z. All three or none. */
    assert(cold->original_vertices_x);
    assert(cold->original_vertices_y);
    assert(cold->original_vertices_z);

    memcpy(cold->original_vertices_x, model->vertices_x, vc * sizeof(vertexint_t));
    memcpy(cold->original_vertices_y, model->vertices_y, vc * sizeof(vertexint_t));
    memcpy(cold->original_vertices_z, model->vertices_z, vc * sizeof(vertexint_t));

    if( model->face_alphas && model->face_count > 0 )
    {
        size_t const fc = (size_t)model->face_count;
        cold->original_face_alphas = TORIDRAW_MALLOC(fc * sizeof(alphaint_t));
        assert(cold->original_face_alphas);
        memcpy(cold->original_face_alphas, model->face_alphas, fc * sizeof(alphaint_t));
    }
}

void
ToriDraw_ModelAnimateReset(struct ToriDraw_Model* model)
{
    const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(model);

    if( !bind->original_vertices_x )
        return;

    size_t const vc = (size_t)model->vertex_count;
    memcpy(model->vertices_x, bind->original_vertices_x, vc * sizeof(vertexint_t));
    memcpy(model->vertices_y, bind->original_vertices_y, vc * sizeof(vertexint_t));
    memcpy(model->vertices_z, bind->original_vertices_z, vc * sizeof(vertexint_t));

    if( model->face_alphas && bind->original_face_alphas )
    {
        size_t const fc = (size_t)model->face_count;
        memcpy(model->face_alphas, bind->original_face_alphas, fc * sizeof(alphaint_t));
    }
}

void
ToriDraw_ModelAnimateFrame(
    struct ToriDraw_Model* model,
    const struct ToriDraw_AnimBase* base,
    const struct ToriDraw_AnimFrame* frame)
{
    assert(model && base && frame && frame->length > 0);
    assert(frame->groups && frame->x && frame->y && frame->z);

    struct ToriDraw_AnimTransform transform = { 0 };
    for( int i = 0; i < frame->length; i++ )
    {
        int group_index = frame->groups[i];
        if( group_index < 0 || group_index >= base->length )
            continue;
        if( !base->bone_groups || !base->types )
            continue;

        uint8_t* bone_group = base->bone_groups[group_index];
        int bone_group_length =
            base->bone_group_lengths ? (int)base->bone_group_lengths[group_index] : 0;
        int type = base->types[group_index];

        ToriDraw_AnimApplyTransform(
            &transform,
            type,
            bone_group,
            bone_group_length,
            frame->x[i],
            frame->y[i],
            frame->z[i],
            model);
    }

    /* Animate, THEN resize -- the reference's order (NpcType.getModel,
     * MapSpotAnim.getModel). The bind pose the ops above were applied to is the
     * model at its authored size; this is what puts the finished pose into
     * render scale. */
    ToriDraw_ModelApplyPostTransforms(model);

    /* Projection culling and the face-sort depth bias both consume this
     * cylinder.  Keeping the bind-pose cylinder on a large deformation can
     * make valid depths negative even when the scene's depth table is large
     * enough (animated QBD reaches radius 4,791 from a bind radius of 1,899). */
    ToriDraw_ModelSetBoundsCylinder(model);
}

/* One masked pass of Model.ts maskAnimate: apply `frame`'s ops to groups
 * whose membership in the ascending `mask` matches `apply_in_mask`. ORIGIN
 * ops (type 0) always apply — they set the pivot the following rotate/scale
 * ops need. Both frame->groups and mask are ascending; the 9999999 sentinel
 * terminates the mask. */
static void
model_animate_frame_mask_pass(
    struct ToriDraw_Model* model,
    const struct ToriDraw_AnimBase* base,
    const struct ToriDraw_AnimFrame* frame,
    const int* mask,
    int apply_in_mask)
{
    struct ToriDraw_AnimTransform transform = { 0 };
    int cursor = 0;
    int mask_group = mask[0];

    for( int i = 0; i < frame->length; i++ )
    {
        int group_index = frame->groups[i];
        int type;
        int in_mask;
        if( group_index < 0 || group_index >= base->length )
            continue;
        if( !base->bone_groups || !base->types )
            continue;

        while( group_index > mask_group )
            mask_group = mask[++cursor];
        in_mask = (group_index == mask_group);
        type = base->types[group_index];

        if( type != 0 && in_mask != apply_in_mask )
            continue;

        ToriDraw_AnimApplyTransform(
            &transform,
            type,
            base->bone_groups[group_index],
            base->bone_group_lengths ? (int)base->bone_group_lengths[group_index] : 0,
            frame->x[i],
            frame->y[i],
            frame->z[i],
            model);
    }
}

void
ToriDraw_ModelAnimateFrameMasked(
    struct ToriDraw_Model* model,
    const struct ToriDraw_AnimBase* base,
    const struct ToriDraw_AnimFrame* primary,
    const struct ToriDraw_AnimFrame* secondary,
    const int* walkmerge)
{
    /* Reference Model.maskAnimate: walkmerge lists the transform groups the
     * SECONDARY (walk) seq keeps driving while the primary (action) seq plays
     * — pass 1 applies the primary to every group NOT in the mask, pass 2
     * applies the secondary to exactly the masked groups. */
    assert(model && base && primary && primary->length > 0);
    /* null-sentinel: no secondary: the primary frame alone */
    if( !walkmerge || !secondary || secondary->length <= 0 )
    {
        ToriDraw_ModelAnimateFrame(model, base, primary);
        return;
    }
    model_animate_frame_mask_pass(model, base, primary, walkmerge, 0);
    model_animate_frame_mask_pass(model, base, secondary, walkmerge, 1);
    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
}

int
ToriDraw_TextureAverageHsl16(const struct ToriDraw_Texture* texture)
{
    assert(texture);
    if( !texture->texels || texture->width <= 0 || texture->height <= 0 )
        return 0;

    int red = 0;
    int green = 0;
    int blue = 0;
    int colour_count = texture->width * texture->height;
    for( int i = 0; i < colour_count; i++ )
    {
        int pixel = texture->texels[i];
        red += (pixel >> 16) & 0xff;
        green += (pixel >> 8) & 0xff;
        blue += pixel & 0xff;
    }

    int average_rgb =
        ((red / colour_count) << 16) + ((green / colour_count) << 8) + (blue / colour_count);
    return palette_rgb_to_hsl16(average_rgb);
}

static int
tori_skeletal_matrix_is_finite(const float* M)
{
    for( int k = 0; k < 16; k++ )
    {
        if( !isfinite(M[k]) )
            return 0;
    }
    return 1;
}

/*
 * The transparency half of a skeletal pose (class144.method4872 ->
 * method4834). Every pose starts from the model's own alphas -- the client
 * poses a fresh copy each time -- so a fade never accumulates and a later
 * sequence without one draws the model as authored. An animation that fades a
 * model with no alphas at all gives it a zeroed (opaque) set first, as the
 * client's copy does (class144.method4810 with shared = false).
 */
static void
tori_skeletal_apply_alpha(
    struct ToriDraw_Model* model,
    const struct ToriDraw_SkeletalAnim* skeletal,
    int frame_index)
{
    size_t const fc = (size_t)model->face_count;
    alphaint_t const* const bind_alphas = ToriDraw_ModelColdRead(model)->original_face_alphas;

    if( model->face_alphas )
    {
        if( bind_alphas )
            memcpy(model->face_alphas, bind_alphas, fc * sizeof(alphaint_t));
        else
            memset(model->face_alphas, 0, fc * sizeof(alphaint_t));
    }
    if( skeletal->alpha_group_count <= 0 )
        return;
    /* Faces are found by their alpha labels; a model without them has nothing
     * this can fade (the client's field2175 == null). */
    struct ToriDraw_Bones const* labels = ToriDraw_ModelColdRead(model)->face_bones;
    if( !labels || !labels->bones || fc == 0 )
        return;
    if( !model->face_alphas )
    {
        model->face_alphas = TORIDRAW_CALLOC(fc, sizeof(alphaint_t));
        assert(model->face_alphas);
    }

    float const* values =
        &skeletal->alpha_values[(size_t)frame_index * (size_t)skeletal->alpha_group_count];
    for( int g = 0; g < skeletal->alpha_group_count; g++ )
    {
        float const v = values[g];
        for( int k = 0; k < skeletal->alpha_label_counts[g]; k++ )
        {
            int const label = skeletal->alpha_labels[g][k];
            if( label < 0 || label >= labels->bones_count )
                continue;
            boneint_t const* faces = labels->bones[label];
            int const n = labels->bones_sizes[label];
            for( int j = 0; j < n; j++ )
            {
                int const f = faces[j];
                int a = (int)((float)model->face_alphas[f] + v * 255.0f);
                if( a < 0 )
                    a = 0;
                else if( a > 255 )
                    a = 255;
                model->face_alphas[f] = (alphaint_t)a;
            }
        }
    }
}

/* Skin every animaya vertex by the weighted sum of its bones' matrices.
 * bone_matrices[bone] is the column-major mat4 for that bone. */
static void
tori_skeletal_skin(
    struct ToriDraw_Model* model,
    const float* const* bone_matrices,
    int bone_count)
{
    const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(model);
    int vc = bind->animaya_vertex_count;
    if( vc <= 0 )
        vc = model->vertex_count;

    for( int vi = 0; vi < vc && vi < model->vertex_count; vi++ )
    {
        int cnt = bind->animaya_group_counts[vi];
        if( cnt <= 0 )
        {
            model->vertices_x[vi] = bind->original_vertices_x[vi];
            model->vertices_y[vi] = bind->original_vertices_y[vi];
            model->vertices_z[vi] = bind->original_vertices_z[vi];
            continue;
        }

        /* RS model space is Y-down; skeletal matrices are Y-up (rs-map-viewer transformVertex). */
        float ox = (float)bind->original_vertices_x[vi];
        float oy = -(float)bind->original_vertices_y[vi];
        float oz = -(float)bind->original_vertices_z[vi];

        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        int contributed = 0;

        for( int j = 0; j < cnt; j++ )
        {
            int bone = bind->animaya_groups[vi] ? (int)bind->animaya_groups[vi][j] : 0;
            int scale = bind->animaya_scales[vi] ? (int)bind->animaya_scales[vi][j] : 0;
            if( bone < 0 || bone >= bone_count || scale == 0 )
                continue;

            /* Column-major mat4 multiply: out = (scale/255) * M * [ox, oy, oz, 1] */
            const float* M = bone_matrices[bone];
            if( !tori_skeletal_matrix_is_finite(M) )
                continue;

            float w = (float)scale / 255.0f;
            bx += w * (M[0] * ox + M[4] * oy + M[8] * oz + M[12]);
            by += w * (M[1] * ox + M[5] * oy + M[9] * oz + M[13]);
            bz += w * (M[2] * ox + M[6] * oy + M[10] * oz + M[14]);
            contributed = 1;
        }

        if( contributed )
        {
            model->vertices_x[vi] = (vertexint_t)lroundf(bx);
            model->vertices_y[vi] = (vertexint_t)-lroundf(by);
            model->vertices_z[vi] = (vertexint_t)-lroundf(bz);
        }
        else
        {
            model->vertices_x[vi] = bind->original_vertices_x[vi];
            model->vertices_y[vi] = bind->original_vertices_y[vi];
            model->vertices_z[vi] = bind->original_vertices_z[vi];
        }
    }
}

void
ToriDraw_ModelAnimateSkeletal(
    struct ToriDraw_Model* model,
    const struct ToriDraw_SkeletalAnim* skeletal,
    int frame_index)
{
    assert(model);
    assert(skeletal);
    assert(frame_index >= 0);
    assert(frame_index < skeletal->frame_count);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_x);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_y);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_z);
    assert(ToriDraw_ModelColdRead(model)->animaya_group_counts);
    assert(ToriDraw_ModelColdRead(model)->animaya_groups);
    assert(ToriDraw_ModelColdRead(model)->animaya_scales);
    assert(ToriDraw_SkeletalTrackBaked(&skeletal->palette));

    /* The frame's row of the dense palette, resolved once per pose rather
     * than per vertex influence. Rigs run to ~250 bones; a wider one takes
     * the heap. */
    int const bones = skeletal->bone_count;
    const float* bone_matrices_stack[256] = { NULL };
    const float** bone_matrices = bone_matrices_stack;
    if( bones > 256 )
    {
        bone_matrices = TORIDRAW_MALLOC((size_t)bones * sizeof(*bone_matrices));
        assert(bone_matrices);
    }
    for( int b = 0; b < bones; b++ )
        bone_matrices[b] = ToriDraw_SkeletalTrackMatrix(&skeletal->palette, frame_index, b);
    tori_skeletal_skin(model, bone_matrices, bones);
    if( bone_matrices != bone_matrices_stack )
        TORIDRAW_FREE(bone_matrices);

    /* After the bones, as the client's method4872. */
    tori_skeletal_apply_alpha(model, skeletal, frame_index);

    /* Same order as the classic path above: the palette poses the authored
     * bind, the resize follows it. */
    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
}

/* out = a * b, column-major. */
static void
tori_mat4_mul(
    float* out,
    const float* a,
    const float* b)
{
    for( int c = 0; c < 4; c++ )
        for( int r = 0; r < 4; r++ )
            out[c * 4 + r] = a[0 * 4 + r] * b[c * 4 + 0] + a[1 * 4 + r] * b[c * 4 + 1] +
                             a[2 * 4 + r] * b[c * 4 + 2] + a[3 * 4 + r] * b[c * 4 + 3];
}

/* Bone `b`'s animModelMatrix from the merged locals: parent's, then its own
 * (class509.method11464). state 0 = not yet, 1 = on the stack, 2 = done; a
 * parent still on the stack is a cycle in a corrupt rig and is treated as a
 * root, as the palette bake's mark-before-recurse does. */
static void
tori_skeletal_compose(
    float* model_matrices,
    uint8_t* state,
    const int* parents,
    const float* const* bone_locals,
    int b)
{
    if( state[b] )
        return;
    state[b] = 1;
    int const p = parents[b];
    if( p >= 0 && state[p] != 1 )
    {
        tori_skeletal_compose(model_matrices, state, parents, bone_locals, p);
        tori_mat4_mul(&model_matrices[b * 16], &model_matrices[p * 16], bone_locals[b]);
    }
    else
        memcpy(&model_matrices[b * 16], bone_locals[b], 16 * sizeof(float));
    state[b] = 2;
}

void
ToriDraw_ModelAnimateSkeletalMasked(
    struct ToriDraw_Model* model,
    const struct ToriDraw_SkeletalAnim* action,
    int action_frame,
    const struct ToriDraw_SkeletalAnim* walk,
    int walk_frame,
    const bool* masks)
{
    assert(model);
    assert(action);
    assert(walk);
    assert(masks);
    assert(action_frame >= 0 && action_frame < action->frame_count);
    assert(walk_frame >= 0 && walk_frame < walk->frame_count);
    assert(ToriDraw_SkeletalAnimSharesRig(action, walk));
    assert(ToriDraw_SkeletalTrackBaked(&action->locals));
    assert(action->parents);
    assert(ToriDraw_SkeletalTrackBaked(&walk->locals));
    assert(walk->inverse_binds);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_x);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_y);
    assert(ToriDraw_ModelColdRead(model)->original_vertices_z);
    assert(ToriDraw_ModelColdRead(model)->animaya_group_counts);
    assert(ToriDraw_ModelColdRead(model)->animaya_groups);
    assert(ToriDraw_ModelColdRead(model)->animaya_scales);

    int const bones = action->bone_count;
    const float** bone_locals = TORIDRAW_MALLOC((size_t)bones * sizeof(*bone_locals));
    float* model_matrices = TORIDRAW_MALLOC((size_t)bones * 16 * sizeof(float));
    float* palette = TORIDRAW_MALLOC((size_t)bones * 16 * sizeof(float));
    uint8_t* state = TORIDRAW_CALLOC((size_t)bones, 1);
    assert(bone_locals);
    assert(model_matrices);
    assert(palette);
    assert(state);

    /* class128.method4376: the action pass poses every bone whose mask is
     * false, the walk pass every bone whose mask is true. The mask is 256
     * wide; a bone past it the client would never reach. */
    for( int b = 0; b < bones; b++ )
        bone_locals[b] = (b < 256 && masks[b])
                             ? ToriDraw_SkeletalTrackMatrix(&walk->locals, walk_frame, b)
                             : ToriDraw_SkeletalTrackMatrix(&action->locals, action_frame, b);
    for( int b = 0; b < bones; b++ )
        tori_skeletal_compose(model_matrices, state, action->parents, bone_locals, b);
    /* Skinned once, after the walk pass, with the walk anim's pose
     * (class174.method5754 with var6 only on the second pass). */
    for( int b = 0; b < bones; b++ )
        tori_mat4_mul(&palette[b * 16], &model_matrices[b * 16], &walk->inverse_binds[b * 16]);
    /* The composed palette's rows, for the skin (bone_locals is spent). */
    for( int b = 0; b < bones; b++ )
        bone_locals[b] = &palette[b * 16];

    tori_skeletal_skin(model, bone_locals, bones);

    TORIDRAW_FREE(state);
    TORIDRAW_FREE(palette);
    TORIDRAW_FREE(model_matrices);
    TORIDRAW_FREE(bone_locals);

    /* Transparency is the action's alone (method5754's `!var5`). */
    tori_skeletal_apply_alpha(model, action, action_frame);

    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
}

/* `texels`, which are as large as `tex` says, moved on by so many cycles. */
static void
toridraw_scroll_texels(
    int* texels,
    struct ToriDraw_Texture const* tex,
    int cycles,
    int* scratch)
{
    int const pixel_count = tex->width * tex->height;
    if( pixel_count <= 0 )
        return;

    int const dim = (pixel_count == 4096) ? 64 : 128;
    int const mask = pixel_count - 1;

    if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_V_DOWN ||
        tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_V_UP )
    {
        int shift = cycles * dim * tex->animation_speed;
        if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_V_DOWN )
            shift = -shift;

        for( int i = 0; i < pixel_count; i++ )
            scratch[i] = texels[(shift + i) & mask];

        memcpy(texels, scratch, (size_t)pixel_count * sizeof(int));
        return;
    }

    if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_U_DOWN ||
        tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_U_UP )
    {
        int const row_mask = dim - 1;
        int shift = tex->animation_speed * cycles;
        if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_U_DOWN )
            shift = -shift;

        for( int row = 0; row < pixel_count; row += dim )
        {
            for( int col = 0; col < dim; col++ )
            {
                int const dst = row + col;
                int const src = ((shift + col) & row_mask) + row;
                scratch[dst] = texels[src];
            }
        }

        memcpy(texels, scratch, (size_t)pixel_count * sizeof(int));
    }
}

void
ToriDraw_TextureAnimate(
    struct ToriDraw_Texture* tex,
    int cycles,
    int* scratch)
{
    assert(tex);
    assert(scratch);
    if( !tex->texels || cycles <= 0 )
        return;
    if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_NONE || tex->animation_speed == 0 )
        return;
    toridraw_scroll_texels(tex->texels, tex, cycles, scratch);
    /* At another brightness than the default one: the two stay in step, and
     * water does not jump when the brightness is changed. */
    if( tex->default_texels )
        toridraw_scroll_texels(tex->default_texels, tex, cycles, scratch);
}

void
ToriDraw_TextureMapAnimate(
    struct ToriDraw_TextureMap* map,
    int cycles,
    int* scratch,
    int scratch_ints)
{
    assert(map);
    assert(scratch);
    assert(scratch_ints >= 0);
    /* Zero cycles is what an idle frame passes; it is a real state, not a
     * caller error. */
    if( cycles <= 0 )
        return;

    for( int i = 0; i < map->count; i++ )
    {
        struct ToriDraw_Texture* tex = map->textures[i];
        if( !tex || !tex->texels )
            continue;
        if( tex->animation_direction == TORIDRAW_TEXANIM_DIRECTION_NONE ||
            tex->animation_speed == 0 )
            continue;

        int const pixel_count = tex->width * tex->height;
        if( pixel_count <= 0 || pixel_count > scratch_ints )
            continue;

        ToriDraw_TextureAnimate(tex, cycles, scratch);
    }
}
