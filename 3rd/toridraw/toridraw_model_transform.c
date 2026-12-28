#include "toridraw_model_transform.h"
#include "toridraw_alloc.h"

#include "toridraw_model.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static size_t
ToriDraw_FacePrioritiesByteCount(int face_count)
{
    return (size_t)((face_count + 1) / 2);
}

static void
ToriDraw_SetFacePriority(
    uint8_t* packed,
    int index,
    int value)
{
    int byte_idx = index >> 1;
    if( index & 1 )
        packed[byte_idx] = (uint8_t)((packed[byte_idx] & 0x0Fu) | (uint8_t)(value << 4));
    else
        packed[byte_idx] = (uint8_t)((packed[byte_idx] & 0xF0u) | (uint8_t)(value & 0x0F));
}

static int
ToriDraw_GetFacePriority(
    const uint8_t* packed,
    int index)
{
    uint8_t byte = packed[index >> 1];
    return (index & 1) ? (int)(byte >> 4) : (int)(byte & 0x0Fu);
}

static struct ToriDraw_Bones*
ToriDraw_BonesMerge(
    struct ToriDraw_Model** models,
    const int* index_offsets,
    int model_count,
    bool vertex)
{
    int max_bones = 0;
    for( int i = 0; i < model_count; i++ )
    {
        struct ToriDraw_Model* m = models[i];
        assert(m && "ToriDraw_BonesMerge: model is NULL");
        struct ToriDraw_Bones* bones;
        bones = vertex ? ToriDraw_ModelColdRead(m)->vertex_bones : ToriDraw_ModelColdRead(m)->face_bones;
        if( bones && bones->bones_count > max_bones )
            max_bones = bones->bones_count;
    }

    if( max_bones <= 0 )
        return NULL;

    int* group_sizes = TORIDRAW_CALLOC((size_t)max_bones, sizeof(int));
    assert(group_sizes);

    for( int i = 0; i < model_count; i++ )
    {
        struct ToriDraw_Model* m = models[i];
        struct ToriDraw_Bones* bones;
        if( !m )
            continue;
        bones = vertex ? ToriDraw_ModelColdRead(m)->vertex_bones : ToriDraw_ModelColdRead(m)->face_bones;
        if( !bones )
            continue;

        for( int g = 0; g < bones->bones_count; g++ )
            group_sizes[g] += (int)bones->bones_sizes[g];
    }

    struct ToriDraw_Bones* out = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Bones));
    assert(out);

    out->bones_count = max_bones;
    out->bones = TORIDRAW_CALLOC((size_t)max_bones, sizeof(boneint_t*));
    out->bones_sizes = TORIDRAW_MALLOC((size_t)max_bones * sizeof(boneint_t));
    assert(out->bones);
    assert(out->bones_sizes);

    for( int g = 0; g < max_bones; g++ )
    {
        int group_size = group_sizes[g];
        if( group_size > (int)UINT16_MAX )
            group_size = (int)UINT16_MAX;
        out->bones_sizes[g] = group_size <= 0 ? 0 : (boneint_t)group_size;
        if( group_size <= 0 )
            continue;

        out->bones[g] = TORIDRAW_MALLOC((size_t)group_size * sizeof(boneint_t));
        assert(out->bones[g]);

        int write_pos = 0;
        for( int i = 0; i < model_count; i++ )
        {
            struct ToriDraw_Model* m = models[i];
            struct ToriDraw_Bones* bones;
            int index_offset;
            if( !m )
                continue;
            bones = vertex ? ToriDraw_ModelColdRead(m)->vertex_bones : ToriDraw_ModelColdRead(m)->face_bones;
            index_offset = index_offsets[i];
            if( !bones || g >= bones->bones_count || !bones->bones[g] )
                continue;

            int const bone_length = (int)bones->bones_sizes[g];
            for( int j = 0; j < bone_length; j++ )
            {
                if( write_pos >= group_size )
                    break;
                out->bones[g][write_pos++] = (boneint_t)((int)bones->bones[g][j] + index_offset);
            }
        }
    }

    TORIDRAW_FREE(group_sizes);
    return out;
}

static void
ToriDraw_ModelMoveArrays(
    struct ToriDraw_Model* dst,
    struct ToriDraw_Model* src)
{
    dst->flags = src->flags;
    dst->vertex_count = src->vertex_count;
    dst->face_count = src->face_count;
    dst->textured_face_count = src->textured_face_count;
    dst->model_priority = src->model_priority;

#define MODEL_MOVE(field) TORIDRAW_MODEL_MOVE(dst, field, src->field)

    MODEL_MOVE(vertices_x);
    MODEL_MOVE(vertices_y);
    MODEL_MOVE(vertices_z);
    MODEL_MOVE(face_indices_a);
    MODEL_MOVE(face_indices_b);
    MODEL_MOVE(face_indices_c);
    MODEL_MOVE(face_colors_a);
    MODEL_MOVE(face_colors_b);
    MODEL_MOVE(face_colors_c);
    MODEL_MOVE(face_colors);
    MODEL_MOVE(face_textures);
    MODEL_MOVE(face_alphas);
    /* Not an array: the whole view moves, owned or shared. */
    dst->face_infos = src->face_infos;
    src->face_infos = ToriDraw_FaceInfosZero(0);
    MODEL_MOVE(face_priorities);
    MODEL_MOVE(face_z_offsets);
    MODEL_MOVE(face_texture_coords);
    MODEL_MOVE(textured_p_coordinate);
    MODEL_MOVE(textured_m_coordinate);
    MODEL_MOVE(textured_n_coordinate);
    MODEL_MOVE(texture_render_types);
    /* The bind pose, placement record, normals, bones and skin, whole. */
    MODEL_MOVE(cold);
    dst->bounds_cylinder = src->bounds_cylinder;
    dst->has_bounds_cylinder = src->has_bounds_cylinder;
    src->has_bounds_cylinder = false;

#undef MODEL_MOVE
}

struct ToriDraw_Model*
ToriDraw_ModelSteal(struct ToriDraw_Model* src)
{
    assert(src);

    struct ToriDraw_Model* dst = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Model));
    assert(dst);

    ToriDraw_ModelMoveArrays(dst, src);
    return dst;
}

static size_t
model_bones_bytes(const struct ToriDraw_Bones* bones)
{
    size_t total;
    int i;

    assert(bones);

    total = sizeof(*bones);
    total += (size_t)bones->bones_count * sizeof(boneint_t*);
    total += (size_t)bones->bones_count * sizeof(boneint_t);
    for( i = 0; i < bones->bones_count; i++ )
        total += (size_t)bones->bones_sizes[i] * sizeof(boneint_t);

    return total;
}

static size_t
model_normals_bytes(const struct ToriDraw_Normals* normals)
{
    size_t total;

    assert(normals);

    /* Capacity, not count: a recycled block keeps the larger allocation. */
    total = sizeof(*normals);
    total += (size_t)normals->vertex_normals_cap * sizeof(struct ToriDraw_Normal);
    total += (size_t)normals->face_normals_cap * sizeof(struct ToriDraw_Normal);

    return total;
}

size_t
ToriDraw_ModelHeapBytes(const struct ToriDraw_Model* model)
{
    size_t total;
    int i;

    assert(model);

    total = sizeof(*model);

#define BYTES_IF(FIELD, COUNT, TYPE)                                                               \
    if( (model->FIELD) )                                                                           \
        total += (size_t)(COUNT) * sizeof(TYPE);

    BYTES_IF(vertices_x, model->vertex_count, vertexint_t)
    BYTES_IF(vertices_y, model->vertex_count, vertexint_t)
    BYTES_IF(vertices_z, model->vertex_count, vertexint_t)

    BYTES_IF(face_indices_a, model->face_count, faceint_t)
    BYTES_IF(face_indices_b, model->face_count, faceint_t)
    BYTES_IF(face_indices_c, model->face_count, faceint_t)
    BYTES_IF(face_colors_a, model->face_count, hsl16_t)
    BYTES_IF(face_colors_b, model->face_count, hsl16_t)
    BYTES_IF(face_colors_c, model->face_count, hsl16_t)
    BYTES_IF(face_colors, model->face_count, hsl16_t)
    BYTES_IF(face_textures, model->face_count, faceint_t)
    BYTES_IF(face_alphas, model->face_count, alphaint_t)
    BYTES_IF(face_z_offsets, model->face_count, int8_t)
    total += ToriDraw_FaceInfosOwnedBytes(model->face_infos);
    BYTES_IF(face_texture_coords, model->face_count, faceint_t)

    BYTES_IF(textured_p_coordinate, model->textured_face_count, faceint_t)
    BYTES_IF(textured_m_coordinate, model->textured_face_count, faceint_t)
    BYTES_IF(textured_n_coordinate, model->textured_face_count, faceint_t)
    BYTES_IF(texture_render_types, model->textured_face_count, uint8_t)

#undef BYTES_IF

    if( model->face_priorities )
        total += ToriDraw_FacePrioritiesByteCount(model->face_count);

    if( model->cold )
    {
        const struct ToriDraw_ModelCold* cold = model->cold;

        total += sizeof(*cold);
        if( cold->original_vertices_x )
            total += (size_t)model->vertex_count * sizeof(vertexint_t);
        if( cold->original_vertices_y )
            total += (size_t)model->vertex_count * sizeof(vertexint_t);
        if( cold->original_vertices_z )
            total += (size_t)model->vertex_count * sizeof(vertexint_t);
        if( cold->original_face_alphas )
            total += (size_t)model->face_count * sizeof(alphaint_t);
        if( cold->normals )
            total += model_normals_bytes(cold->normals);
        if( cold->merged_normals )
            total += model_normals_bytes(cold->merged_normals);
        if( cold->vertex_bones )
            total += model_bones_bytes(cold->vertex_bones);
        if( cold->face_bones )
            total += model_bones_bytes(cold->face_bones);

        if( cold->animaya_vertex_count > 0 && cold->animaya_group_counts )
        {
            total += (size_t)cold->animaya_vertex_count;
            total += (size_t)cold->animaya_vertex_count * sizeof(uint8_t*) * 2u;
            for( i = 0; i < cold->animaya_vertex_count; i++ )
                total += (size_t)cold->animaya_group_counts[i] * 2u;
        }
    }

    return total;
}

struct ToriDraw_Model*
ToriDraw_ModelCopy(const struct ToriDraw_Model* src)
{
    assert(src);

    struct ToriDraw_Model* dst = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Model));
    assert(dst && "ToriDraw_ModelCopy: failed to allocate destination model");

    dst->flags = src->flags;
    dst->vertex_count = src->vertex_count;
    dst->face_count = src->face_count;
    dst->textured_face_count = src->textured_face_count;
    /* Travels with the bind pose below, and for the same reason: a copy whose
     * originals are the authored geometry but whose placement record is empty
     * poses itself back to unplaced on the next frame. A source without a
     * cold block has neither, and neither does the copy; one whose block held
     * only what is not copied (normals) leaves an empty block, trimmed at the
     * end. */
    const struct ToriDraw_ModelCold* src_cold = ToriDraw_ModelColdRead(src);
    struct ToriDraw_ModelCold* dst_cold = NULL;
    if( src->cold )
    {
        dst_cold = ToriDraw_ModelColdWrite(dst);
        dst_cold->post_transform = src_cold->post_transform;
        dst_cold->post_resize = src_cold->post_resize;
        dst_cold->post_resize_x = src_cold->post_resize_x;
        dst_cold->post_resize_z = src_cold->post_resize_z;
        dst_cold->post_resize_height = src_cold->post_resize_height;
        dst_cold->post_orient = src_cold->post_orient;
        dst_cold->post_offset_x = src_cold->post_offset_x;
        dst_cold->post_offset_y = src_cold->post_offset_y;
        dst_cold->post_offset_z = src_cold->post_offset_z;
    }

    if( src->vertex_count > 0 )
    {
        dst->vertices_x = (vertexint_t*)TORIDRAW_MALLOC((size_t)src->vertex_count * sizeof(vertexint_t));
        dst->vertices_y = (vertexint_t*)TORIDRAW_MALLOC((size_t)src->vertex_count * sizeof(vertexint_t));
        dst->vertices_z = (vertexint_t*)TORIDRAW_MALLOC((size_t)src->vertex_count * sizeof(vertexint_t));
        memcpy(dst->vertices_x, src->vertices_x, (size_t)src->vertex_count * sizeof(vertexint_t));
        memcpy(dst->vertices_y, src->vertices_y, (size_t)src->vertex_count * sizeof(vertexint_t));
        memcpy(dst->vertices_z, src->vertices_z, (size_t)src->vertex_count * sizeof(vertexint_t));

        /*
         * The captured bind pose travels with the copy.
         *
         * ToriDraw_ModelAnimateReset is gated on original_vertices_x: with no
         * originals it RETURNS instead of restoring, so every keyframe composes
         * with the previous frame's output and the model inflates without bound
         * -- it does not animate, it accumulates. Leaving these out therefore
         * does not produce a model that animates from its current pose, it
         * produces one that cannot animate at all, and nothing reports it.
         *
         * That is not hypothetical: npc models come from
         * TorirsModelInstCache_CopyGet, so every cache hit was handing the scene
         * a model with no bind pose. It stayed hidden because
         * ToriDraw_SceneElementSetAnimationSeq captures on the way past, which
         * covers the ordinary spawn-then-animate order. The Queen Black Dragon's
         * artefact restore does `npc_changetype` and `npc_anim` on ONE tick
         * (rs2012_qbd_session.rs2) and re-binds the sequence she is already
         * playing, so the model was swapped underneath a live animation with no
         * SetAnimationSeq behind it -- and her pose compounded 3076 -> 11952 ->
         * 32839 -> saturation, every cycle.
         */
        if( src_cold->original_vertices_x && src_cold->original_vertices_y &&
            src_cold->original_vertices_z )
        {
            size_t const nbytes = (size_t)src->vertex_count * sizeof(vertexint_t);
            assert(dst_cold);
            dst_cold->original_vertices_x = (vertexint_t*)TORIDRAW_MALLOC(nbytes);
            dst_cold->original_vertices_y = (vertexint_t*)TORIDRAW_MALLOC(nbytes);
            dst_cold->original_vertices_z = (vertexint_t*)TORIDRAW_MALLOC(nbytes);
            /* All three or none: the reset gates on x alone and would memcpy
             * from a NULL y/z. */
            assert(dst_cold->original_vertices_x);
            assert(dst_cold->original_vertices_y);
            assert(dst_cold->original_vertices_z);
            memcpy(dst_cold->original_vertices_x, src_cold->original_vertices_x, nbytes);
            memcpy(dst_cold->original_vertices_y, src_cold->original_vertices_y, nbytes);
            memcpy(dst_cold->original_vertices_z, src_cold->original_vertices_z, nbytes);
        }
    }

#define COPY_ARRAY(DST, SRC, COUNT, TYPE)                                                          \
    if( (SRC) && (COUNT) > 0 )                                                                     \
    {                                                                                              \
        (DST) = (TYPE*)TORIDRAW_MALLOC((size_t)(COUNT) * sizeof(TYPE));                                     \
        memcpy((DST), (SRC), (size_t)(COUNT) * sizeof(TYPE));                                      \
    }

    COPY_ARRAY(dst->face_indices_a, src->face_indices_a, src->face_count, faceint_t);
    COPY_ARRAY(dst->face_indices_b, src->face_indices_b, src->face_count, faceint_t);
    COPY_ARRAY(dst->face_indices_c, src->face_indices_c, src->face_count, faceint_t);
    COPY_ARRAY(dst->face_colors_a, src->face_colors_a, src->face_count, hsl16_t);
    COPY_ARRAY(dst->face_colors_b, src->face_colors_b, src->face_count, hsl16_t);
    COPY_ARRAY(dst->face_colors_c, src->face_colors_c, src->face_count, hsl16_t);
    COPY_ARRAY(dst->face_colors, src->face_colors, src->face_count, hsl16_t);
    COPY_ARRAY(dst->face_textures, src->face_textures, src->face_count, faceint_t);
    COPY_ARRAY(dst->face_alphas, src->face_alphas, src->face_count, alphaint_t);
    COPY_ARRAY(dst->face_z_offsets, src->face_z_offsets, src->face_count, int8_t);
    /* The alpha half of the bind pose, for the same reason as the vertices:
     * AnimateReset restores it alongside them, and an animation that fades a
     * model would otherwise keep fading from wherever it left off. */
    if( dst_cold )
        COPY_ARRAY(
            dst_cold->original_face_alphas,
            src_cold->original_face_alphas,
            src->face_count,
            alphaint_t);
    COPY_ARRAY(dst->face_texture_coords, src->face_texture_coords, src->face_count, faceint_t);
    COPY_ARRAY(
        dst->textured_p_coordinate,
        src->textured_p_coordinate,
        src->textured_face_count,
        faceint_t);
    COPY_ARRAY(
        dst->textured_m_coordinate,
        src->textured_m_coordinate,
        src->textured_face_count,
        faceint_t);
    COPY_ARRAY(
        dst->textured_n_coordinate,
        src->textured_n_coordinate,
        src->textured_face_count,
        faceint_t);
    COPY_ARRAY(
        dst->texture_render_types,
        src->texture_render_types,
        src->textured_face_count,
        uint8_t);

    dst->face_infos = ToriDraw_FaceInfosCopy(src->face_infos);

    if( src->face_priorities && src->face_count > 0 )
    {
        size_t nbytes = ToriDraw_FacePrioritiesByteCount(src->face_count);
        dst->face_priorities = (uint8_t*)TORIDRAW_MALLOC(nbytes);
        memcpy(dst->face_priorities, src->face_priorities, nbytes);
    }

    dst->model_priority = src->model_priority;

    /* Most models are unrigged; having bones is the condition, and it is
     * decided here rather than inside the copy. */
    if( src_cold->vertex_bones )
        dst_cold->vertex_bones = ToriDraw_BonesCopy(src_cold->vertex_bones);
    if( src_cold->face_bones )
        dst_cold->face_bones = ToriDraw_BonesCopy(src_cold->face_bones);

    if( src_cold->animaya_vertex_count > 0 && src_cold->animaya_group_counts &&
        src_cold->animaya_groups && src_cold->animaya_scales )
    {
        int vc = src_cold->animaya_vertex_count;
        dst_cold->animaya_vertex_count = vc;
        dst_cold->animaya_group_counts = (uint8_t*)TORIDRAW_MALLOC((size_t)vc);
        dst_cold->animaya_groups = (uint8_t**)TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
        dst_cold->animaya_scales = (uint8_t**)TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
        assert(dst_cold->animaya_group_counts);
        assert(dst_cold->animaya_groups);
        assert(dst_cold->animaya_scales);

        memcpy(dst_cold->animaya_group_counts, src_cold->animaya_group_counts, (size_t)vc);
        for( int i = 0; i < vc; i++ )
        {
            int cnt = (int)dst_cold->animaya_group_counts[i];
            if( cnt <= 0 )
                continue;

            dst_cold->animaya_groups[i] = (uint8_t*)TORIDRAW_MALLOC((size_t)cnt);
            dst_cold->animaya_scales[i] = (uint8_t*)TORIDRAW_MALLOC((size_t)cnt);
            assert(dst_cold->animaya_groups[i]);
            assert(dst_cold->animaya_scales[i]);

            if( src_cold->animaya_groups[i] )
                memcpy(dst_cold->animaya_groups[i], src_cold->animaya_groups[i], (size_t)cnt);
            if( src_cold->animaya_scales[i] )
                memcpy(dst_cold->animaya_scales[i], src_cold->animaya_scales[i], (size_t)cnt);
        }
    }

    /* A source whose block held only normals, which a copy does not take. */
    ToriDraw_ModelColdTrim(dst);
    ToriDraw_ModelSetBoundsCylinder(dst);
    ToriDraw_ModelAssertPnmTextureInvariant(dst);
    return dst;
}

struct ToriDraw_Model*
ToriDraw_ModelMerge(
    struct ToriDraw_Model** models,
    int model_count)
{
    struct ToriDraw_Model* out = ToriDraw_ModelNewMerge(models, model_count);
    if( out )
        ToriDraw_ModelSetBoundsCylinder(out);
    return out;
}

/*
 * Where each source vertex lands in a merged model. Source vertices are numbered
 * part after part: vertex v of models[i] is source_first[i] + v.
 */
struct ModelMergePlan
{
    int* source_first; /* [model_count] */
    int* merged_of;    /* [source count] merged index, -1: no face uses it */
    uint8_t* is_owner; /* [source count] this vertex supplies the merged one's position, bone and skin */
    int source_count;
    int merged_count;
};

static void
model_merge_plan_init(
    struct ModelMergePlan* plan,
    struct ToriDraw_Model** models,
    int model_count)
{
    size_t cells;

    assert(plan);
    assert(models);
    plan->source_count = 0;
    plan->merged_count = 0;
    plan->source_first = TORIDRAW_MALLOC((size_t)model_count * sizeof(int));
    assert(plan->source_first);
    for( int i = 0; i < model_count; i++ )
    {
        assert(models[i]);
        plan->source_first[i] = plan->source_count;
        plan->source_count += models[i]->vertex_count;
    }

    cells = plan->source_count > 0 ? (size_t)plan->source_count : 1u;
    plan->merged_of = TORIDRAW_MALLOC(cells * sizeof(int));
    plan->is_owner = TORIDRAW_CALLOC(cells, sizeof(uint8_t));
    assert(plan->merged_of);
    assert(plan->is_owner);
    for( int v = 0; v < plan->source_count; v++ )
        plan->merged_of[v] = -1;
}

static void
model_merge_plan_cleanup(struct ModelMergePlan* plan)
{
    if( !plan )
        return;
    TORIDRAW_FREE(plan->source_first);
    TORIDRAW_FREE(plan->merged_of);
    TORIDRAW_FREE(plan->is_owner);
}

/** Every source vertex kept, in part order. */
static void
model_merge_plan_concatenate(struct ModelMergePlan* plan)
{
    assert(plan);
    for( int v = 0; v < plan->source_count; v++ )
    {
        plan->merged_of[v] = v;
        plan->is_owner[v] = 1;
    }
    plan->merged_count = plan->source_count;
}

struct ModelWeldCell
{
    vertexint_t x;
    vertexint_t y;
    vertexint_t z;
    int merged; /* -1: free */
};

struct ModelWeldTable
{
    struct ModelWeldCell* cells;
    uint32_t mask;
};

static void
model_merge_plan_weld_vertex(
    struct ModelMergePlan* plan,
    struct ModelWeldTable* table,
    const struct ToriDraw_Model* model,
    int source_first,
    int vertex)
{
    int const source = source_first + vertex;
    vertexint_t x;
    vertexint_t y;
    vertexint_t z;
    uint32_t at;

    assert(vertex >= 0);
    assert(vertex < model->vertex_count);
    if( plan->merged_of[source] >= 0 )
        return;

    x = model->vertices_x[vertex];
    y = model->vertices_y[vertex];
    z = model->vertices_z[vertex];
    at = (uint32_t)(uint16_t)x * 73856093u ^ (uint32_t)(uint16_t)y * 19349663u ^
         (uint32_t)(uint16_t)z * 83492791u;
    at ^= at >> 15;
    for( at &= table->mask; table->cells[at].merged >= 0; at = (at + 1u) & table->mask )
    {
        const struct ModelWeldCell* cell = &table->cells[at];
        if( cell->x == x && cell->y == y && cell->z == z )
        {
            plan->merged_of[source] = cell->merged;
            return;
        }
    }

    table->cells[at].x = x;
    table->cells[at].y = y;
    table->cells[at].z = z;
    table->cells[at].merged = plan->merged_count;
    plan->merged_of[source] = plan->merged_count++;
    plan->is_owner[source] = 1;
}

/** Whether p/m/n of this mapping are vertex indices. Render types 1-3 store a
 *  projection axis there. @see ToriDraw_ModelAssertPnmTextureInvariant */
static bool
model_texture_pmn_are_vertices(
    const struct ToriDraw_Model* model,
    int texture_face)
{
    return !model->texture_render_types || model->texture_render_types[texture_face] == 0;
}

/** One p/m/n value of a type-0 mapping. A mapping no face uses may name a vertex
 *  that is not there; it is left alone. */
static bool
model_texture_vertex_exists(
    const struct ToriDraw_Model* model,
    int vertex)
{
    return vertex >= 0 && vertex < model->vertex_count;
}

/**
 * The reference's ModelData merge (rev-239 class136(class136[], int), vertices
 * through method4661): each part's face corners in order, then its type-0
 * texture vertices. The first vertex to reach a position owns it, and every
 * later one there becomes that vertex, taking its bone with it. A vertex nothing
 * reaches is not in the merged model.
 *
 * Two parts that meet are authored with a vertex each at the same point, often
 * on different bones. Left apart, an animation opens the seam between them, each
 * side is lit by its own normal, and a bone's pivot counts the point twice.
 */
static void
model_merge_plan_weld(
    struct ModelMergePlan* plan,
    struct ToriDraw_Model** models,
    int model_count)
{
    struct ModelWeldTable table;
    uint32_t capacity = 16u;

    assert(plan);
    assert(models);
    while( capacity < (uint32_t)plan->source_count * 2u )
        capacity <<= 1;
    table.mask = capacity - 1u;
    table.cells = TORIDRAW_MALLOC((size_t)capacity * sizeof(*table.cells));
    assert(table.cells);
    for( uint32_t c = 0; c < capacity; c++ )
        table.cells[c].merged = -1;

    for( int i = 0; i < model_count; i++ )
    {
        const struct ToriDraw_Model* m = models[i];
        int const first = plan->source_first[i];

        for( int f = 0; f < m->face_count; f++ )
        {
            model_merge_plan_weld_vertex(plan, &table, m, first, m->face_indices_a[f]);
            model_merge_plan_weld_vertex(plan, &table, m, first, m->face_indices_b[f]);
            model_merge_plan_weld_vertex(plan, &table, m, first, m->face_indices_c[f]);
        }
        if( !m->textured_p_coordinate )
            continue;
        for( int t = 0; t < m->textured_face_count; t++ )
        {
            int const pmn[3] = { m->textured_p_coordinate[t],
                                 m->textured_m_coordinate[t],
                                 m->textured_n_coordinate[t] };
            if( !model_texture_pmn_are_vertices(m, t) )
                continue;
            for( int k = 0; k < 3; k++ )
                if( model_texture_vertex_exists(m, pmn[k]) )
                    model_merge_plan_weld_vertex(plan, &table, m, first, pmn[k]);
        }
    }
    TORIDRAW_FREE(table.cells);
}

/** Bone groups merged over source vertices, renumbered to the merged ones. A
 *  vertex that joined another leaves its group: the owner's bone stands. */
static void
model_merge_plan_apply_to_bones(
    const struct ModelMergePlan* plan,
    struct ToriDraw_Bones* bones)
{
    assert(plan);
    assert(bones);
    for( int g = 0; g < bones->bones_count; g++ )
    {
        int kept = 0;
        for( int j = 0; j < (int)bones->bones_sizes[g]; j++ )
        {
            int const source = bones->bones[g][j];
            if( plan->is_owner[source] )
                bones->bones[g][kept++] = (boneint_t)plan->merged_of[source];
        }
        bones->bones_sizes[g] = (boneint_t)kept;
    }
}

static faceint_t
model_merge_plan_texture_vertex(
    const struct ModelMergePlan* plan,
    const struct ToriDraw_Model* model,
    int source_first,
    int texture_face,
    faceint_t value)
{
    if( !model_texture_pmn_are_vertices(model, texture_face) ||
        !model_texture_vertex_exists(model, value) )
        return value;
    return (faceint_t)plan->merged_of[source_first + value];
}

static struct ToriDraw_Model*
model_merge_by_plan(
    struct ToriDraw_Model** models,
    int model_count,
    const struct ModelMergePlan* plan);

struct ToriDraw_Model*
ToriDraw_ModelNewMerge(
    struct ToriDraw_Model** models,
    int model_count)
{
    struct ModelMergePlan plan;
    struct ToriDraw_Model* out;

    if( model_count <= 0 )
        return NULL;
    assert(models);
    if( model_count == 1 )
        return ToriDraw_ModelCopy(models[0]);

    model_merge_plan_init(&plan, models, model_count);
    model_merge_plan_weld(&plan, models, model_count);
    out = model_merge_by_plan(models, model_count, &plan);
    model_merge_plan_cleanup(&plan);
    return out;
}

struct ToriDraw_Model*
ToriDraw_ModelMergeLit(
    struct ToriDraw_Model** models,
    int model_count)
{
    struct ModelMergePlan plan;
    struct ToriDraw_Model* out;

    assert(models);
    assert(model_count > 0);
    model_merge_plan_init(&plan, models, model_count);
    model_merge_plan_concatenate(&plan);
    out = model_merge_by_plan(models, model_count, &plan);
    model_merge_plan_cleanup(&plan);
    ToriDraw_ModelSetBoundsCylinder(out);
    return out;
}

static struct ToriDraw_Model*
model_merge_by_plan(
    struct ToriDraw_Model** models,
    int model_count,
    const struct ModelMergePlan* plan)
{
    assert(models);
    assert(plan);

    int const total_vertices = plan->merged_count;
    int total_faces = 0;
    int total_textured_faces = 0;
    bool has_face_colors = false;
    bool has_face_textures = false;
    bool has_face_alphas = false;
    bool has_face_z_offsets = false;
    bool has_face_priorities = false;
    bool has_tex_coords = false;
    bool has_textured_coords = false;
    bool has_texture_render_types = false;
    bool has_animaya = false;

    for( int i = 0; i < model_count; i++ )
    {
        struct ToriDraw_Model* m = models[i];
        total_faces += m->face_count;
        total_textured_faces += m->textured_face_count;
        if( m->face_colors || m->face_colors_a )
            has_face_colors = true;
        if( m->face_textures )
            has_face_textures = true;
        if( m->face_alphas )
            has_face_alphas = true;
        if( m->face_z_offsets )
            has_face_z_offsets = true;
        /* A source with a uniform model_priority needs the merged array too: without it its faces
         * fall to priority 0 and the depth sort interleaves parts that must stay layered (the
         * classic case is a loc whose base and body are separate models). */
        if( m->face_priorities || m->model_priority )
            has_face_priorities = true;
        if( m->face_texture_coords )
            has_tex_coords = true;
        if( m->textured_p_coordinate )
            has_textured_coords = true;
        if( m->texture_render_types )
            has_texture_render_types = true;
        if( ToriDraw_ModelColdRead(m)->animaya_group_counts &&
            ToriDraw_ModelColdRead(m)->animaya_groups && ToriDraw_ModelColdRead(m)->animaya_scales )
            has_animaya = true;
    }

    struct ToriDraw_Model* out = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Model));
    assert(out);

    out->vertex_count = total_vertices;
    out->face_count = total_faces;
    out->textured_face_count = total_textured_faces;
    /* Render flags are per model, and the merged model IS the parts. A part that
     * asked for the depth test (TORIDRAW_MODEL_FLAG_ZBUFFER) still needs it once
     * merged — more so, since merging is what puts it in the same face order as
     * whatever it interpenetrates. */
    for( int i = 0; i < model_count; i++ )
        out->flags |= models[i]->flags;

    if( total_vertices > 0 )
    {
        out->vertices_x = (vertexint_t*)TORIDRAW_MALLOC((size_t)total_vertices * sizeof(vertexint_t));
        out->vertices_y = (vertexint_t*)TORIDRAW_MALLOC((size_t)total_vertices * sizeof(vertexint_t));
        out->vertices_z = (vertexint_t*)TORIDRAW_MALLOC((size_t)total_vertices * sizeof(vertexint_t));
    }

    if( total_vertices > 0 && has_animaya )
    {
        struct ToriDraw_ModelCold* out_cold = ToriDraw_ModelColdWrite(out);

        out_cold->animaya_vertex_count = total_vertices;
        out_cold->animaya_group_counts = (uint8_t*)TORIDRAW_CALLOC((size_t)total_vertices, sizeof(uint8_t));
        out_cold->animaya_groups = (uint8_t**)TORIDRAW_CALLOC((size_t)total_vertices, sizeof(uint8_t*));
        out_cold->animaya_scales = (uint8_t**)TORIDRAW_CALLOC((size_t)total_vertices, sizeof(uint8_t*));
        assert(out_cold->animaya_group_counts);
        assert(out_cold->animaya_groups);
        assert(out_cold->animaya_scales);
    }

    if( total_faces > 0 )
    {
        out->face_indices_a = (faceint_t*)TORIDRAW_MALLOC((size_t)total_faces * sizeof(faceint_t));
        out->face_indices_b = (faceint_t*)TORIDRAW_MALLOC((size_t)total_faces * sizeof(faceint_t));
        out->face_indices_c = (faceint_t*)TORIDRAW_MALLOC((size_t)total_faces * sizeof(faceint_t));
        if( has_face_colors )
        {
            out->face_colors_a = (hsl16_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(hsl16_t));
            out->face_colors_b = (hsl16_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(hsl16_t));
            out->face_colors_c = (hsl16_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(hsl16_t));
            out->face_colors = (hsl16_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(hsl16_t));
        }
        if( has_face_textures )
        {
            out->face_textures = (faceint_t*)TORIDRAW_MALLOC((size_t)total_faces * sizeof(faceint_t));
            assert(out->face_textures);
            for( int fi = 0; fi < total_faces; fi++ )
                out->face_textures[fi] = (faceint_t)-1;
        }
        if( has_face_alphas )
            /* Zeroed: faces from alpha-less inputs must stay opaque (raster
             * inverts stored alpha, 0 -> 0xFF). */
            out->face_alphas = (alphaint_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(alphaint_t));
        if( has_face_z_offsets )
        {
            /* Zeroed: faces from unbiased inputs keep their depth. */
            out->face_z_offsets = (int8_t*)TORIDRAW_CALLOC((size_t)total_faces, sizeof(int8_t));
            assert(out->face_z_offsets);
        }
        /* Zero faces until a source with types copies its own in
         * (ToriDraw_FaceInfosCopyInto below); a merge of type-0-only sources
         * keeps no words at all. */
        out->face_infos = ToriDraw_FaceInfosZero(total_faces);
        if( has_face_priorities )
            out->face_priorities =
                (uint8_t*)TORIDRAW_CALLOC(ToriDraw_FacePrioritiesByteCount(total_faces), 1);
        if( has_tex_coords )
        {
            out->face_texture_coords = (faceint_t*)TORIDRAW_MALLOC((size_t)total_faces * sizeof(faceint_t));
            assert(out->face_texture_coords);
            /* Faces from coord-less inputs must read untextured. */
            for( int fi = 0; fi < total_faces; fi++ )
                out->face_texture_coords[fi] = (faceint_t)-1;
        }
    }

    if( total_textured_faces > 0 && has_textured_coords )
    {
        out->textured_p_coordinate =
            (faceint_t*)TORIDRAW_MALLOC((size_t)total_textured_faces * sizeof(faceint_t));
        out->textured_m_coordinate =
            (faceint_t*)TORIDRAW_MALLOC((size_t)total_textured_faces * sizeof(faceint_t));
        out->textured_n_coordinate =
            (faceint_t*)TORIDRAW_MALLOC((size_t)total_textured_faces * sizeof(faceint_t));
    }
    if( total_textured_faces > 0 && has_texture_render_types )
        out->texture_render_types =
            (uint8_t*)TORIDRAW_CALLOC((size_t)total_textured_faces, sizeof(uint8_t));

    int face_off = 0;
    int tex_face_off = 0;

    int* face_offsets = TORIDRAW_CALLOC((size_t)model_count, sizeof(int));
    assert(face_offsets);

    for( int i = 0; i < model_count; i++ )
    {
        struct ToriDraw_Model* m = models[i];
        int const source_first = plan->source_first[i];
        const int* merged_of = plan->merged_of + source_first;

        face_offsets[i] = face_off;

        const struct ToriDraw_ModelCold* m_skin = ToriDraw_ModelColdRead(m);
        /* The merged model's skin, made above when any part has one. */
        const struct ToriDraw_ModelCold* out_skin = ToriDraw_ModelColdRead(out);
        for( int v = 0; v < m->vertex_count; v++ )
        {
            int dst_v = merged_of[v];
            if( !plan->is_owner[source_first + v] )
                continue;
            out->vertices_x[dst_v] = m->vertices_x[v];
            out->vertices_y[dst_v] = m->vertices_y[v];
            out->vertices_z[dst_v] = m->vertices_z[v];

            if( out_skin->animaya_group_counts && m_skin->animaya_group_counts )
            {
                int cnt = (int)m_skin->animaya_group_counts[v];
                out_skin->animaya_group_counts[dst_v] = (uint8_t)cnt;
                if( cnt > 0 && m_skin->animaya_groups && m_skin->animaya_scales )
                {
                    out_skin->animaya_groups[dst_v] = (uint8_t*)TORIDRAW_MALLOC((size_t)cnt);
                    out_skin->animaya_scales[dst_v] = (uint8_t*)TORIDRAW_MALLOC((size_t)cnt);
                    assert(out_skin->animaya_groups[dst_v]);
                    assert(out_skin->animaya_scales[dst_v]);
                    if( m_skin->animaya_groups[v] )
                        memcpy(
                            out_skin->animaya_groups[dst_v],
                            m_skin->animaya_groups[v],
                            (size_t)cnt);
                    if( m_skin->animaya_scales[v] )
                        memcpy(
                            out_skin->animaya_scales[dst_v],
                            m_skin->animaya_scales[v],
                            (size_t)cnt);
                }
            }
        }

        ToriDraw_FaceInfosCopyInto(&out->face_infos, face_off, m->face_infos);
        for( int f = 0; f < m->face_count; f++ )
        {
            int dst = face_off + f;
            out->face_indices_a[dst] = (faceint_t)merged_of[m->face_indices_a[f]];
            out->face_indices_b[dst] = (faceint_t)merged_of[m->face_indices_b[f]];
            out->face_indices_c[dst] = (faceint_t)merged_of[m->face_indices_c[f]];

            if( out->face_colors && m->face_colors )
                out->face_colors[dst] = m->face_colors[f];
            if( out->face_colors_a && m->face_colors_a )
                out->face_colors_a[dst] = m->face_colors_a[f];
            if( out->face_colors_b && m->face_colors_b )
                out->face_colors_b[dst] = m->face_colors_b[f];
            if( out->face_colors_c && m->face_colors_c )
                out->face_colors_c[dst] = m->face_colors_c[f];
            if( out->face_textures && m->face_textures )
                out->face_textures[dst] = m->face_textures[f];
            if( out->face_alphas && m->face_alphas )
                out->face_alphas[dst] = m->face_alphas[f];
            if( out->face_z_offsets && m->face_z_offsets )
                out->face_z_offsets[dst] = m->face_z_offsets[f];
            if( out->face_priorities )
                ToriDraw_SetFacePriority(
                    out->face_priorities,
                    dst,
                    m->face_priorities ? ToriDraw_GetFacePriority(m->face_priorities, f)
                                       : m->model_priority);
            if( out->face_texture_coords && m->face_texture_coords )
            {
                /* Coord indices point into the source model's textured p/m/n
                 * tables; those concatenate at tex_face_off in the merge. */
                faceint_t coord = m->face_texture_coords[f];
                out->face_texture_coords[dst] =
                    coord >= 0 ? (faceint_t)(coord + tex_face_off) : (faceint_t)-1;
            }
        }

        for( int t = 0; t < m->textured_face_count; t++ )
        {
            int dst = tex_face_off + t;
            if( out->textured_p_coordinate )
                out->textured_p_coordinate[dst] = model_merge_plan_texture_vertex(
                    plan, m, source_first, t, m->textured_p_coordinate[t]);
            if( out->textured_m_coordinate )
                out->textured_m_coordinate[dst] = model_merge_plan_texture_vertex(
                    plan, m, source_first, t, m->textured_m_coordinate[t]);
            if( out->textured_n_coordinate )
                out->textured_n_coordinate[dst] = model_merge_plan_texture_vertex(
                    plan, m, source_first, t, m->textured_n_coordinate[t]);
            if( out->texture_render_types && m->texture_render_types )
                out->texture_render_types[dst] = m->texture_render_types[t];
        }

        face_off += m->face_count;
        tex_face_off += m->textured_face_count;
    }

    {
        struct ToriDraw_Bones* vertex_bones =
            ToriDraw_BonesMerge(models, plan->source_first, model_count, true);
        struct ToriDraw_Bones* face_bones =
            ToriDraw_BonesMerge(models, face_offsets, model_count, false);

        /* Merged parts with no bones between them make a model with none. */
        if( vertex_bones )
        {
            model_merge_plan_apply_to_bones(plan, vertex_bones);
            ToriDraw_ModelColdWrite(out)->vertex_bones = vertex_bones;
        }
        if( face_bones )
            ToriDraw_ModelColdWrite(out)->face_bones = face_bones;
    }

    TORIDRAW_FREE(face_offsets);

    ToriDraw_ModelAssertPnmTextureInvariant(out);
    return out;
}

static void
ToriDraw_ModelRecolorHslArray(
    hsl16_t* colors,
    int count,
    int color_src,
    int color_dst)
{
    assert(colors);
    for( int i = 0; i < count; i++ )
    {
        if( colors[i] == (hsl16_t)color_src )
            colors[i] = (hsl16_t)color_dst;
    }
}

void
ToriDraw_ModelSetAllFaceColors(
    struct ToriDraw_Model* model,
    hsl16_t color)
{
    hsl16_t* arrays[4];

    assert(model);
    arrays[0] = model->face_colors;
    arrays[1] = model->face_colors_a;
    arrays[2] = model->face_colors_b;
    arrays[3] = model->face_colors_c;
    for( int a = 0; a < 4; a++ )
        if( arrays[a] )
            for( int i = 0; i < model->face_count; i++ )
                arrays[a][i] = color;
}

void
ToriDraw_ModelRecolor(
    struct ToriDraw_Model* model,
    int color_src,
    int color_dst)
{
    ToriDraw_ModelRecolorHslArray(model->face_colors, model->face_count, color_src, color_dst);
    ToriDraw_ModelRecolorHslArray(model->face_colors_a, model->face_count, color_src, color_dst);
    ToriDraw_ModelRecolorHslArray(model->face_colors_b, model->face_count, color_src, color_dst);
    ToriDraw_ModelRecolorHslArray(model->face_colors_c, model->face_count, color_src, color_dst);
}

void
ToriDraw_ModelRetexture(
    struct ToriDraw_Model* model,
    int texture_src,
    int texture_dst)
{
    if( !model->face_textures )
        return;
    for( int i = 0; i < model->face_count; i++ )
    {
        if( model->face_textures[i] == texture_src )
            model->face_textures[i] = (faceint_t)texture_dst;
    }
}

void
ToriDraw_ModelMirror(struct ToriDraw_Model* model)
{
    /* Swaps two of the three face indices, so it writes the borrowed half. */
    for( int v = 0; v < model->vertex_count; v++ )
        model->vertices_z[v] = (vertexint_t)(-model->vertices_z[v]);
    for( int f = 0; f < model->face_count; f++ )
    {
        faceint_t tmp = model->face_indices_a[f];
        model->face_indices_a[f] = model->face_indices_c[f];
        model->face_indices_c[f] = tmp;
    }
}

void
ToriDraw_ModelOrient(
    struct ToriDraw_Model* model,
    int orientation)
{
    orientation &= 3;
    while( orientation-- > 0 )
    {
        for( int v = 0; v < model->vertex_count; v++ )
        {
            vertexint_t tmp = model->vertices_x[v];
            model->vertices_x[v] = model->vertices_z[v];
            model->vertices_z[v] = (vertexint_t)(-tmp);
        }
    }
}

void
ToriDraw_ModelScale(
    struct ToriDraw_Model* model,
    int x,
    int z,
    int height)
{
    for( int i = 0; i < model->vertex_count; i++ )
    {
        model->vertices_x[i] = (vertexint_t)((int)model->vertices_x[i] * x / 128);
        model->vertices_y[i] = (vertexint_t)((int)model->vertices_y[i] * height / 128);
        model->vertices_z[i] = (vertexint_t)((int)model->vertices_z[i] * z / 128);
    }
}

/* One flag for the whole record, so a posed model pays a single branch. */
static void
ToriDraw_ModelPostTransformRefresh(struct ToriDraw_ModelCold* cold)
{
    cold->post_transform = cold->post_resize || cold->post_orient != 0 ||
                           cold->post_offset_x != 0 || cold->post_offset_y != 0 ||
                           cold->post_offset_z != 0;
}

void
ToriDraw_ModelSetPostResize(
    struct ToriDraw_Model* model,
    int x,
    int z,
    int height)
{
    struct ToriDraw_ModelCold* cold;
    bool const resize = (x != 128 || z != 128 || height != 128);

    assert(model);
    /* Identity on a model with no record is no record: no cold block. */
    if( !resize && !model->cold )
        return;
    cold = ToriDraw_ModelColdWrite(model);
    cold->post_resize = resize;
    cold->post_resize_x = x;
    cold->post_resize_z = z;
    cold->post_resize_height = height;
    ToriDraw_ModelPostTransformRefresh(cold);
}

void
ToriDraw_ModelSetPostOrient(
    struct ToriDraw_Model* model,
    int quarter_turns)
{
    struct ToriDraw_ModelCold* cold;

    assert(model);
    if( (quarter_turns & 3) == 0 && !model->cold )
        return;
    cold = ToriDraw_ModelColdWrite(model);
    cold->post_orient = quarter_turns & 3;
    ToriDraw_ModelPostTransformRefresh(cold);
}

void
ToriDraw_ModelSetPostOffset(
    struct ToriDraw_Model* model,
    int x,
    int y,
    int z)
{
    struct ToriDraw_ModelCold* cold;

    assert(model);
    if( x == 0 && y == 0 && z == 0 && !model->cold )
        return;
    cold = ToriDraw_ModelColdWrite(model);
    cold->post_offset_x = x;
    cold->post_offset_y = y;
    cold->post_offset_z = z;
    ToriDraw_ModelPostTransformRefresh(cold);
}

void
ToriDraw_ModelApplyPostTransforms(struct ToriDraw_Model* model)
{
    assert(model);
    const struct ToriDraw_ModelCold* post = ToriDraw_ModelColdRead(model);
    if( !post->post_transform )
        return;
    /* Orient, resize, translate -- see post_transform in ToriDraw_ModelCold. */
    if( post->post_orient != 0 )
        ToriDraw_ModelOrient(model, post->post_orient);
    if( post->post_resize )
        ToriDraw_ModelScale(
            model, post->post_resize_x, post->post_resize_z, post->post_resize_height);
    if( post->post_offset_x != 0 || post->post_offset_y != 0 || post->post_offset_z != 0 )
        ToriDraw_ModelTranslate(
            model, post->post_offset_x, post->post_offset_y, post->post_offset_z);
}

void
ToriDraw_ModelTranslate(
    struct ToriDraw_Model* model,
    int x,
    int y,
    int z)
{
    for( int i = 0; i < model->vertex_count; i++ )
    {
        model->vertices_x[i] = (vertexint_t)((int)model->vertices_x[i] + x);
        model->vertices_y[i] = (vertexint_t)((int)model->vertices_y[i] + y);
        model->vertices_z[i] = (vertexint_t)((int)model->vertices_z[i] + z);
    }
}

void
ToriDraw_ModelSetBoundsCylinder(struct ToriDraw_Model* model)
{
    assert(model && "ToriDraw_ModelSetBoundsCylinder: model is NULL");
    model->has_bounds_cylinder = true;

    if( model->vertex_count <= 0 )
    {
        memset(&model->bounds_cylinder, 0, sizeof(struct ToriDraw_BoundsCylinder));
        return;
    }

    int min_y = INT_MAX;
    int max_y = INT_MIN;
    int radius_squared = 0;

    for( int i = 0; i < model->vertex_count; i++ )
    {
        int x = (int)model->vertices_x[i];
        int y = (int)model->vertices_y[i];
        int z = (int)model->vertices_z[i];
        if( y < min_y )
            min_y = y;
        if( y > max_y )
            max_y = y;
        int rs = x * x + z * z;
        if( rs > radius_squared )
            radius_squared = rs;
    }

    int center_to_bottom_edge = (int)sqrt((double)radius_squared + (double)min_y * min_y) + 1;
    int center_to_top_edge = (int)sqrt((double)radius_squared + (double)max_y * max_y) + 1;
    model->bounds_cylinder.center_to_bottom_edge = center_to_bottom_edge;
    model->bounds_cylinder.center_to_top_edge = center_to_top_edge;
    model->bounds_cylinder.min_y = min_y;
    model->bounds_cylinder.max_y = max_y;
    model->bounds_cylinder.radius = (int)sqrt((double)radius_squared);
    model->bounds_cylinder.min_z_depth_any_rotation =
        center_to_top_edge > center_to_bottom_edge ? center_to_top_edge : center_to_bottom_edge;
}
