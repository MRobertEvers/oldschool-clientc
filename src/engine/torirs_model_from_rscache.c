#include "mem/torirs_mem.h"
#include "mem/torimem_rscache.h"
#include "engine/torirs_model_from_rscache.h"

#include <3rd/toridraw/toridraw.h>

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static inline size_t
torirs_face_priorities_byte_count(int face_count)
{
    return (size_t)((face_count + 1) / 2);
}

static inline void
torirs_set_face_priority(
    uint8_t* packed,
    int index,
    int value)
{
    assert(value >= 0 && value <= 15);
    int byte_idx = index >> 1;
    if( index & 1 )
        packed[byte_idx] = (uint8_t)((packed[byte_idx] & 0x0Fu) | (uint8_t)(value << 4));
    else
        packed[byte_idx] = (uint8_t)((packed[byte_idx] & 0xF0u) | (uint8_t)(value & 0x0F));
}

static void
torirs_calculate_bounds_cylinder(
    struct ToriRS_BoundsCylinder* bounds_cylinder,
    int num_vertices,
    gc_vertexint_t* vertex_x,
    gc_vertexint_t* vertex_y,
    gc_vertexint_t* vertex_z)
{
    memset(bounds_cylinder, 0, sizeof(struct ToriRS_BoundsCylinder));

    int min_y = INT_MAX;
    int max_y = INT_MIN;
    int radius_squared = 0;

    for( int i = 0; i < num_vertices; i++ )
    {
        int x = (int)vertex_x[i];
        int y = (int)vertex_y[i];
        int z = (int)vertex_z[i];
        if( y < min_y )
            min_y = y;
        if( y > max_y )
            max_y = y;
        int radius_squared_vertex = x * x + z * z;
        if( radius_squared_vertex > radius_squared )
            radius_squared = radius_squared_vertex;
    }

    int center_to_bottom_edge = (int)sqrt(radius_squared + min_y * min_y) + 1;
    int center_to_top_edge = (int)sqrt(radius_squared + max_y * max_y) + 1;
    bounds_cylinder->center_to_bottom_edge = center_to_bottom_edge;
    bounds_cylinder->center_to_top_edge = center_to_top_edge;
    bounds_cylinder->min_y = min_y;
    bounds_cylinder->max_y = max_y;
    bounds_cylinder->radius = (int)sqrt(radius_squared);
    bounds_cylinder->min_z_depth_any_rotation =
        center_to_top_edge > center_to_bottom_edge ? center_to_top_edge : center_to_bottom_edge;
}

/* ---- one block ------------------------------------------------------------ */

/* The model's pointers. */
#define MODEL_POINTERS(X)                                                                          \
    X(vertices_x)                                                                                  \
    X(vertices_y)                                                                                  \
    X(vertices_z)                                                                                  \
    X(face_colors_a)                                                                               \
    X(face_colors_b)                                                                               \
    X(face_colors_c)                                                                               \
    X(face_indices_a)                                                                              \
    X(face_indices_b)                                                                              \
    X(face_indices_c)                                                                              \
    X(face_textures)                                                                               \
    X(face_alphas)                                                                                 \
    X(face_z_offsets)                                                                              \
    X(face_infos)                                                                                  \
    X(face_priorities)                                                                             \
    X(face_colors)                                                                                 \
    X(textured_p_coordinate)                                                                       \
    X(textured_m_coordinate)                                                                       \
    X(textured_n_coordinate)                                                                       \
    X(texture_render_types)                                                                        \
    X(face_texture_coords)                                                                         \
    X(vertex_bones)                                                                                \
    X(face_bones)                                                                                  \
    X(bounds_cylinder)                                                                             \
    X(animaya_skin)

/* Memory given out from one end, or, with `base` NULL, how much it would be. */
struct Block
{
    char* base;
    size_t at;
};

static void*
take(
    struct Block* block,
    size_t bytes)
{
    size_t const at = block->at;

    block->at += (bytes + 7u) & ~(size_t)7u;
    if( !block->base )
        return NULL;
    /* The same model is the same bytes, what rounds a piece up included. */
    memset(block->base + at + bytes, 0, block->at - at - bytes);
    return block->base + at;
}

/* The `bytes` at `from`, copied to the next place. */
static void*
take_copy(
    struct Block* block,
    void const* from,
    size_t bytes)
{
    void* const to = take(block, bytes);

    if( to )
        memcpy(to, from, bytes);
    return to;
}

static int16_t*
take_int16(
    struct Block* block,
    int const* from,
    int count,
    int shift)
{
    int16_t* const to = take(block, (size_t)count * sizeof(*to));

    if( to )
        for( int i = 0; i < count; i++ )
            to[i] = (int16_t)((int16_t)from[i] >> shift);
    return to;
}

static struct ToriRS_Bones*
take_bones(
    struct Block* block,
    uint8_t const* bone_of,
    int count)
{
    int counts[256] = { 0 };
    int bone_count = 1;
    struct ToriRS_Bones* const bones = take(block, sizeof(*bones));
    gc_boneint_t** lists;
    gc_boneint_t* sizes;

    for( int i = 0; i < count; i++ )
    {
        counts[bone_of[i]]++;
        if( bone_of[i] >= bone_count )
            bone_count = bone_of[i] + 1;
    }
    lists = take(block, (size_t)bone_count * sizeof(*lists));
    sizes = take(block, (size_t)bone_count * sizeof(*sizes));
    for( int i = 0; i < bone_count; i++ )
    {
        gc_boneint_t* const list = take(block, (size_t)counts[i] * sizeof(*list));

        if( !bones )
            continue;
        lists[i] = list;
        sizes[i] = 0;
    }
    if( !bones )
        return NULL;
    memset(bones, 0, sizeof(*bones));
    for( int i = 0; i < count; i++ )
        lists[bone_of[i]][sizes[bone_of[i]]++] = (gc_boneint_t)i;
    bones->bones_count = bone_count;
    bones->bones = lists;
    bones->bones_sizes = sizes;
    return bones;
}

static struct ToriRS_AnimayaSkin*
take_skin(
    struct Block* block,
    struct RSCache_Model const* src)
{
    size_t const count = (size_t)src->animaya_vertex_count;
    struct ToriRS_AnimayaSkin* const skin = take(block, sizeof(*skin));
    uint8_t* const group_counts = take_copy(block, src->animaya_group_counts, count);
    uint8_t** const groups = take(block, count * sizeof(*groups));
    uint8_t** const scales = take(block, count * sizeof(*scales));

    for( size_t i = 0; i < count; i++ )
    {
        size_t const bones = src->animaya_group_counts[i];
        uint8_t* group = NULL;
        uint8_t* scale = NULL;

        if( bones > 0u )
        {
            group = take(block, bones);
            scale = take(block, bones);
        }
        if( !skin )
            continue;
        groups[i] = group;
        scales[i] = scale;
        if( !group )
            continue;
        /* A decoded model may count bones for a vertex it has none for. */
        memset(group, 0, bones);
        memset(scale, 0, bones);
        if( src->animaya_groups[i] )
            memcpy(group, src->animaya_groups[i], bones);
        if( src->animaya_scales[i] )
            memcpy(scale, src->animaya_scales[i], bones);
    }
    if( !skin )
        return NULL;
    memset(skin, 0, sizeof(*skin));
    skin->vertex_count = (int)count;
    skin->group_counts = group_counts;
    skin->groups = groups;
    skin->scales = scales;
    return skin;
}

static void
torirs_sanitize_pnm_texture_coords(struct ToriRS_Model* model)
{
    assert(model);
    if( !model->face_texture_coords || model->face_count <= 0 )
        return;

    int const vc = model->vertex_count;
    for( int i = 0; i < model->face_count; i++ )
    {
        int texture_face = (int)model->face_texture_coords[i];
        if( texture_face < 0 )
            continue;

        if( texture_face >= model->textured_face_count || !model->textured_p_coordinate ||
            !model->textured_m_coordinate || !model->textured_n_coordinate )
        {
            model->face_texture_coords[i] = -1;
            continue;
        }

        /*
         * Only render type 0 stores VERTEX INDICES in p/m/n. Types 1-3 store a
         * raw axis triple for their projection (m/32767 is the axis's y
         * component, so a clean -Y axis is the value -32767), and reading that
         * as an index is meaningless and reliably out of range.
         *
         * Before the decoder populated those fields they were zero and this
         * range test passed by accident. Now it would strip the texture coord
         * from every cylinder, cube and sphere face — which does not crash, it
         * silently demotes them to untextured and loses the mapping the HD path
         * needs. Skip them: the invariant this enforces is not theirs.
         */
        int const render_type =
            model->texture_render_types ? (model->texture_render_types[texture_face] & 0xFF) : 0;
        if( render_type != 0 )
            continue;

        int const p = (int)model->textured_p_coordinate[texture_face];
        int const m = (int)model->textured_m_coordinate[texture_face];
        int const n = (int)model->textured_n_coordinate[texture_face];
        if( p < 0 || p >= vc || m < 0 || m >= vc || n < 0 || n >= vc )
            model->face_texture_coords[i] = -1;
    }
}

/* Everything `src` has, taken from `block` in one order: into `dst`, or, while
 * measuring, into nothing. */
static void
fill(
    struct ToriRS_Model* dst,
    struct RSCache_Model const* src,
    struct Block* block)
{
    int const vertices = src->vertex_count;
    int const faces = src->face_count;
    int const textured = src->textured_face_count;
    size_t const face_bytes = faces > 0 ? (size_t)faces : 0u;

    if( vertices > 0 && src->vertices_x && src->vertices_y && src->vertices_z )
    {
        /*
         * Version-13+ ob3 models (the 643 era) store vertices at 4x precision;
         * ModelData.decodeV1 ends with `if (version >= 13) scaleDown(2)`. The rscache
         * decoder keeps the raw values so its byte-exact round-trip holds -- the shift
         * drops two bits -- which makes this adaptor the reference's scaleDown site.
         * Verified vertex-for-vertex against rs-map-viewer on model 1139: without the
         * shift every such model lands 4x too large (single-tile gravel spanning three
         * tiles). >> matches the reference's JS >>, arithmetic on negatives.
         *
         * The reference also shifts the complex-texture scale blocks; nothing downstream
         * of ToriRS reads those, so there is no field to shift here.
         */
        int const shift = src->format_version >= 13 ? 2 : 0;

        dst->vertex_count = vertices;
        dst->vertices_x = take_int16(block, src->vertices_x, vertices, shift);
        dst->vertices_y = take_int16(block, src->vertices_y, vertices, shift);
        dst->vertices_z = take_int16(block, src->vertices_z, vertices, shift);
        dst->bounds_cylinder = take(block, sizeof(*dst->bounds_cylinder));
    }
    if( faces > 0 && src->face_indices_a && src->face_indices_b && src->face_indices_c )
    {
        dst->face_count = faces;
        dst->face_indices_a = take_int16(block, src->face_indices_a, faces, 0);
        dst->face_indices_b = take_int16(block, src->face_indices_b, faces, 0);
        dst->face_indices_c = take_int16(block, src->face_indices_c, faces, 0);
    }
    if( faces > 0 )
    {
        size_t const bytes = face_bytes * sizeof(gc_hsl16_t);

        dst->face_colors_a = take(block, bytes);
        dst->face_colors_b = take(block, bytes);
        dst->face_colors_c = take(block, bytes);
        if( block->base )
        {
            memset(dst->face_colors_a, 0, bytes);
            memset(dst->face_colors_b, 0, bytes);
            memset(dst->face_colors_c, 0, bytes);
        }
        if( src->face_colors )
            dst->face_colors = take_copy(block, src->face_colors, face_bytes * sizeof(*src->face_colors));
        if( src->face_alphas )
            dst->face_alphas = take_copy(block, src->face_alphas, face_bytes * sizeof(*src->face_alphas));
        if( src->face_z_offsets )
            dst->face_z_offsets = take_copy(block, src->face_z_offsets, face_bytes * sizeof(*src->face_z_offsets));
        /* Kept as the cache's byte; packed when a ToriDraw_Model is made. */
        if( src->face_infos )
            dst->face_infos = take_copy(block, src->face_infos, face_bytes * sizeof(*src->face_infos));
        if( src->face_textures )
            dst->face_textures = take_copy(block, src->face_textures, face_bytes * sizeof(*src->face_textures));
        if( src->face_priorities )
        {
            size_t const packed = torirs_face_priorities_byte_count(faces);

            dst->face_priorities = take(block, packed);
            if( block->base )
            {
                memset(dst->face_priorities, 0, packed);
                for( int i = 0; i < faces; i++ )
                    torirs_set_face_priority(dst->face_priorities, i, src->face_priorities[i]);
            }
        }
        if( src->face_texture_coords )
        {
            dst->face_texture_coords = take(block, face_bytes * sizeof(gc_faceint_t));
            for( int i = 0; block->base && i < faces; i++ )
                dst->face_texture_coords[i] =
                    (gc_faceint_t)ToriDraw_NormalizeFaceTextureCoord((int)src->face_texture_coords[i], textured);
        }
    }
    if( textured > 0 && src->textured_p_coordinate && src->textured_m_coordinate && src->textured_n_coordinate )
    {
        size_t const bytes = (size_t)textured * sizeof(gc_faceint_t);

        dst->textured_p_coordinate = take_copy(block, src->textured_p_coordinate, bytes);
        dst->textured_m_coordinate = take_copy(block, src->textured_m_coordinate, bytes);
        dst->textured_n_coordinate = take_copy(block, src->textured_n_coordinate, bytes);
    }
    if( textured > 0 && src->texture_render_types )
        dst->texture_render_types = take_copy(block, src->texture_render_types, (size_t)textured);
    if( src->vertex_bone_map )
        dst->vertex_bones = take_bones(block, src->vertex_bone_map, vertices);
    if( src->face_bone_map )
        dst->face_bones = take_bones(block, src->face_bone_map, faces);
    if( src->animaya_vertex_count > 0 && src->animaya_group_counts && src->animaya_groups && src->animaya_scales )
        dst->animaya_skin = take_skin(block, src);
}

size_t
ToriRS_ModelBlockBytes(struct RSCache_Model const* src)
{
    struct ToriRS_Model nothing = { 0 };
    struct Block block = { NULL, 0 };

    assert(src);
    (void)take(&block, sizeof(nothing));
    fill(&nothing, src, &block);
    return block.at;
}

struct ToriRS_Model*
ToriRS_ModelInBlock(
    struct RSCache_Model const* src,
    void* memory,
    size_t bytes)
{
    struct Block block = { memory, 0 };
    struct ToriRS_Model* dst;

    assert(src);
    assert(memory);
    dst = take(&block, sizeof(*dst));
    memset(dst, 0, sizeof(*dst));
    dst->one_block = true;
    dst->model_priority = src->model_priority;
    dst->textured_face_count = src->textured_face_count;
    fill(dst, src, &block);
    assert(block.at == bytes);
    (void)bytes;
    if( dst->textured_face_count > 0 || dst->face_texture_coords )
        dst->flags |= TORIRS_MODEL_FLAG_TEXTURED;
    if( dst->bounds_cylinder )
        torirs_calculate_bounds_cylinder(
            dst->bounds_cylinder,
            dst->vertex_count,
            dst->vertices_x,
            dst->vertices_y,
            dst->vertices_z);
    dst->flags |= TORIRS_MODEL_FLAG_DECODED;
    torirs_sanitize_pnm_texture_coords(dst);
    ToriRS_ModelAssertPnmTextureInvariant(dst);
    return dst;
}

struct ToriRS_Model*
ToriRS_ModelFromRSCache(struct RSCache_Model const* src)
{
    size_t const bytes = ToriRS_ModelBlockBytes(src);
    void* const block = ToriMem_Alloc(ToriMem_Assets(), bytes);

    assert(block);
    return ToriRS_ModelInBlock(src, block, bytes);
}

/* ---- a block that moves ---------------------------------------------------- */

static void
shift_pointer(
    void* place,
    intptr_t by)
{
    intptr_t at;

    memcpy(&at, place, sizeof(at));
    if( at == 0 )
        return;
    at += by;
    memcpy(place, &at, sizeof(at));
}

/* `packed`: the lists' own places are offsets still, or again. */
static void
shift_bones(
    struct ToriRS_Bones* bones,
    intptr_t by,
    int packed)
{
    gc_boneint_t** const lists = packed ? (gc_boneint_t**)((intptr_t)bones->bones + by) : bones->bones;

    for( int i = 0; i < bones->bones_count; i++ )
        shift_pointer(&lists[i], by);
    shift_pointer(&bones->bones, by);
    shift_pointer(&bones->bones_sizes, by);
}

static void
shift_skin(
    struct ToriRS_AnimayaSkin* skin,
    intptr_t by,
    int packed)
{
    uint8_t** const groups = packed ? (uint8_t**)((intptr_t)skin->groups + by) : skin->groups;
    uint8_t** const scales = packed ? (uint8_t**)((intptr_t)skin->scales + by) : skin->scales;

    for( int i = 0; i < skin->vertex_count; i++ )
    {
        shift_pointer(&groups[i], by);
        shift_pointer(&scales[i], by);
    }
    shift_pointer(&skin->group_counts, by);
    shift_pointer(&skin->groups, by);
    shift_pointer(&skin->scales, by);
}

/* What hangs on the model's own pointers, which are pointers now. */
static void
shift_parts(
    struct ToriRS_Model* model,
    intptr_t by,
    int packed)
{
    if( model->vertex_bones )
        shift_bones(model->vertex_bones, by, packed);
    if( model->face_bones )
        shift_bones(model->face_bones, by, packed);
    if( model->animaya_skin )
        shift_skin(model->animaya_skin, by, packed);
}

void
ToriRS_ModelPack(struct ToriRS_Model* model)
{
    intptr_t const by = -(intptr_t)model;

    assert(model);
    assert(model->one_block);
    shift_parts(model, by, 0);
#define X(field) shift_pointer(&model->field, by);
    MODEL_POINTERS(X)
#undef X
}

struct ToriRS_Model*
ToriRS_ModelUnpack(void* block)
{
    struct ToriRS_Model* const model = block;
    intptr_t const by = (intptr_t)block;

    assert(model);
#define X(field) shift_pointer(&model->field, by);
    MODEL_POINTERS(X)
#undef X
    shift_parts(model, by, 1);
    return model;
}
