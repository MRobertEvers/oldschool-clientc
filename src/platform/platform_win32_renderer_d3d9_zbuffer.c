/**
 * The hardware depth-test world path for the D3D9 renderer.
 *
 * Where the painter path leans on submission order for correctness, this one
 * lets the depth buffer resolve occlusion and only sorts what genuinely needs
 * sorting:
 *
 *   1. Each pose is classified once into a material table -- per face, is it
 *      opaque, a binary cutout, or truly blended?  Opaque and cutout faces are
 *      depth-order independent, so they go out in natural face order with
 *      depth writes on and a front-face test standing in for the ordering that
 *      RenderModel2SortFaces used to fuse in.
 *   2. Only models that actually carry blended faces pay for the legacy
 *      priority sort, and their faces are queued into a separate chain drawn
 *      back-to-front afterwards with depth writes off.
 *
 * That split is why this path keeps state the painter has none of: the material
 * tables, and the deferred blended-submission queue.  Both live in struct
 * D3D9ZBufferWorld, which is private to this file -- the core only ever sees
 * the pointer, and its being non-NULL is what selects this implementation.
 *
 * platform_win32_renderer_d3d9_painter.c is the order-dependent alternative.
 * The two are peers and neither calls the other.
 */

#include "mem/torirs_mem.h"
#include "platform/platform_win32_renderer_d3d9_core.h"
#include "core/trspk_order_sort.h"
#include "toridraw_element_id.h"
#include <assert.h>


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* enum D3D9WorldFacePass is in platform_win32_renderer_d3d9_core.h: the OSRS
 * renderers read the same classification (d3d9_zbuffer_face_passes). */

struct D3D9MaterialPose
{
    uint8_t* face_passes;
    uint32_t face_count;
    uint32_t opaque_count;
    uint32_t cutout_count;
    uint32_t blended_count;
};

struct D3D9MaterialTrack
{
    struct D3D9MaterialPose* poses;
    uint32_t pose_count;
    uint32_t pose_capacity;
};

struct D3D9MaterialElement
{
    struct D3D9MaterialTrack tracks[TRSPK_POSE_TRACK_COUNT];
};

struct D3D9MaterialTable
{
    struct D3D9MaterialElement* elements;
    uint32_t element_count;
    uint32_t element_capacity;
};

struct D3D9AlphaSubmission
{
    uint32_t binding;
    uint32_t page_base;
    uint32_t index_offset;
    uint32_t index_count;
    int depth;
    uint32_t ordinal;
};

/**
 * One model's contribution to an opaque bucket: where its indices sit in the
 * bucket arena and the vertex span they reference.  The span is what software
 * vertex processing pays for -- DrawIndexedPrimitive transforms every vertex
 * in [min, max], referenced or not -- so the flush clusters segments by span
 * locality instead of drawing whole pages.
 */
struct D3D9OpaqueSegment
{
    uint32_t first_index;
    uint32_t index_count;
    uint16_t min_vertex;
    uint16_t max_vertex;
};

/**
 * One frame's opaque/cutout indices for a single (binding, page_base) pair.
 *
 * Models arrive in scene-traversal order, which ping-pongs across the static
 * batch pages -- pushed straight onto the IBO chain that order becomes one
 * chain node (and so one draw call) per model.  Depth testing makes opaque
 * submission order irrelevant, so the faces are gathered per page here and
 * flushed as a handful of vertex-local clusters per page instead.  Slots keep
 * their index and segment storage across frames; only the counts reset.
 */
struct D3D9OpaqueBucket
{
    uint32_t binding;
    uint32_t page_base;
    uint16_t* indices;
    uint32_t index_count;
    uint32_t index_capacity;
    struct D3D9OpaqueSegment* segments;
    uint32_t segment_count;
    uint32_t segment_capacity;
};

/* When two sorted segments sit further apart than this many vertices, the
 * flush starts a new cluster (draw call) rather than widening the span.  The
 * threshold trades one draw call's fixed cost against software-transforming
 * the gap's unreferenced vertices. */
#define D3D9_OPAQUE_CLUSTER_GAP 2048u

/** Everything depth mode owns that painter mode has no use for. */
struct D3D9ZBufferWorld
{
    /* Face classification, mirroring the two retained pose tables the core
     * keeps, plus a scratch entry for geometry that is not retained at all. */
    struct D3D9MaterialTable materials;
    /* The drawn world build's poses, and the stage's: each pose is
     * classified as it is baked into its build, and the two tables change
     * places with the builds at the swap. */
    struct D3D9MaterialTable batch_materials;
    struct D3D9MaterialTable stage_materials;
    struct D3D9MaterialPose dynamic_material;

    /* Blended model submissions are the only world objects that still get
     * sorted.  The flat index arena and its records retain capacity across
     * frames. */
    struct TRSPK_IBOChain* alpha_ibo_chain;
    uint16_t* alpha_indices;
    uint32_t alpha_index_count;
    uint32_t alpha_index_capacity;
    struct D3D9AlphaSubmission* alpha_submissions;
    uint32_t alpha_submission_count;
    uint32_t alpha_submission_capacity;

    /* Per-page opaque gathering; see struct D3D9OpaqueBucket. */
    struct D3D9OpaqueBucket* opaque_buckets;
    uint32_t opaque_bucket_count;
    uint32_t opaque_bucket_capacity;
    /* The bucket the last model went to: the next is usually in the same
     * one (a zone's models arrive together), and the zoned world has a
     * bucket a zone page -- a couple of hundred to search otherwise. */
    uint32_t opaque_bucket_last;
    /* Flush-time staging for one segment's cluster-rebased indices. */
    uint16_t* cluster_scratch;
    uint32_t cluster_scratch_capacity;
    /* One bucket's segments in min_vertex order (core/trspk_order_sort.h),
     * sorted as words rather than by moving the segments. */
    struct TRSPK_OrderBuffer segment_order;
};

static struct D3D9ZBufferWorld*
d3d9_zbuffer_state(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    return renderer->zbuffer;
}

static void
d3d9_set_projection_zbuffer(
    float* projection,
    float near_plane,
    float far_plane)
{
    float range;
    if( near_plane < 1.0f )
        near_plane = D3D9_WIDGET_MODEL_NEAR;
    if( far_plane <= near_plane )
        far_plane = D3D9_WORLD_FAR;
    range = far_plane - near_plane;

    /* Preserve the legacy X/Y projection scale while replacing its
     * painter-only constant clip-Z with the conventional D3D [0,w] mapping.
     * TRSPK stores column-major matrices; the identical bytes are the
     * transposed D3D row-vector matrix consumed by SetTransform. */
    projection[10] = far_plane / range;
    projection[11] = 1.0f;
    projection[14] = -(near_plane * far_plane) / range;
    projection[15] = 0.0f;
}

static enum D3D9WorldFacePass
d3d9_world_face_pass(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_ModelHandle handle,
    uint32_t face)
{
    if( ToriDraw_ModelKindIsFull(handle.kind) )
    {
        struct ToriDraw_Model* model = handle.u.model.model;
        int raw_type;
        int tex_id;
        uint8_t alpha;
        if( !model || face >= (uint32_t)model->face_count )
            return D3D9_WORLD_FACE_SKIP;
        raw_type = ToriDraw_FaceInfosTypeAt(model->face_infos, face);
        if( raw_type == 2 || raw_type < 0 || raw_type > 3 ||
            model->face_colors_c[face] == TORIDRAWHSL16_HIDDEN )
            return D3D9_WORLD_FACE_SKIP;
        /* Animation baking has already written the pose's final face alpha.
         * Apply it before texture classification: textured faces can still be
         * truly translucent, and fully faded faces must not write depth. */
        alpha = model->face_alphas
            ? (uint8_t)(0xffu - model->face_alphas[face])
            : 0xffu;
        if( alpha <= 1u )
            return D3D9_WORLD_FACE_SKIP;
        if( alpha != 0xffu )
            return D3D9_WORLD_FACE_BLENDED;
        tex_id = model->face_textures ? (int)model->face_textures[face] : -1;
        if( tex_id >= 0 )
        {
            struct ToriDraw_Texture* texture = renderer && renderer->scene
                ? ToriDraw_TextureMapGet(
                      &ToriDraw_SceneTexState(renderer->scene)->texture_map,
                      tex_id)
                : NULL;
            return texture && texture->opaque
                ? D3D9_WORLD_FACE_OPAQUE
                : D3D9_WORLD_FACE_CUTOUT;
        }
        return D3D9_WORLD_FACE_OPAQUE;
    }
    if( handle.kind == TORIDRAWMK_GROUND )
    {
        struct ToriDraw_ModelGround* ground = handle.u.model.ground;
        if( !ground || face >= (uint32_t)ground->face_count ||
            ground->face_colors_c[face] == TORIDRAWHSL16_HIDDEN )
            return D3D9_WORLD_FACE_SKIP;
        return D3D9_WORLD_FACE_OPAQUE;
    }
    return D3D9_WORLD_FACE_SKIP;
}

static void
d3d9_material_pose_clear(struct D3D9MaterialPose* pose)
{
    assert(pose);
    ToriMem_Free(ToriMem_Renderer(), pose->face_passes);
    memset(pose, 0, sizeof(*pose));
}

static bool
d3d9_material_pose_set(
    struct D3D9MaterialPose* pose,
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_ModelHandle handle)
{
    int face_count;
    uint8_t* passes;
    assert(pose);
    face_count = trspk_toridraw_face_count(handle);
    if( face_count <= 0 )
        return false;
    passes =
        pose->face_count == (uint32_t)face_count
            ? pose->face_passes
            : (uint8_t*)ToriMem_Realloc(ToriMem_Renderer(), pose->face_passes, (size_t)face_count);
    pose->face_passes = passes;
    pose->face_count = (uint32_t)face_count;
    pose->opaque_count = 0u;
    pose->cutout_count = 0u;
    pose->blended_count = 0u;
    for( uint32_t face = 0u; face < pose->face_count; face++ )
    {
        enum D3D9WorldFacePass pass =
            d3d9_world_face_pass(renderer, handle, face);
        pose->face_passes[face] = (uint8_t)pass;
        if( pass == D3D9_WORLD_FACE_OPAQUE )
            pose->opaque_count++;
        else if( pass == D3D9_WORLD_FACE_CUTOUT )
            pose->cutout_count++;
        else if( pass == D3D9_WORLD_FACE_BLENDED )
            pose->blended_count++;
    }
    return true;
}

static bool
d3d9_material_table_set(
    struct D3D9MaterialTable* table,
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct D3D9MaterialTrack* track;
    uint32_t needed;
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT || pose_id < 0 )
        return false;
    assert(table);
    needed = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) + 1u;
    if( needed > table->element_capacity )
    {
        uint32_t capacity = table->element_capacity ? table->element_capacity : 64u;
        struct D3D9MaterialElement* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (struct D3D9MaterialElement*)ToriMem_Realloc(
            ToriMem_Renderer(), table->elements, (size_t)capacity * sizeof(*grown));
        memset(
            grown + table->element_capacity,
            0,
            (size_t)(capacity - table->element_capacity) * sizeof(*grown));
        table->elements = grown;
        table->element_capacity = capacity;
    }
    if( table->element_count < needed )
        table->element_count = needed;
    track = &table->elements[ToriDraw_ElementIndexOfRaw(element_id)].tracks[anim_index];
    needed = (uint32_t)pose_id + 1u;
    if( needed > track->pose_capacity )
    {
        uint32_t capacity = track->pose_capacity ? track->pose_capacity : 8u;
        struct D3D9MaterialPose* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (struct D3D9MaterialPose*)ToriMem_Realloc(
            ToriMem_Renderer(), track->poses, (size_t)capacity * sizeof(*grown));
        memset(
            grown + track->pose_capacity,
            0,
            (size_t)(capacity - track->pose_capacity) * sizeof(*grown));
        track->poses = grown;
        track->pose_capacity = capacity;
    }
    if( track->pose_count < needed )
        track->pose_count = needed;
    return d3d9_material_pose_set(
        &track->poses[pose_id], renderer, handle);
}

static const struct D3D9MaterialPose*
d3d9_material_table_get(
    const struct D3D9MaterialTable* table,
    int element_id,
    int anim_index,
    int pose_id)
{
    const struct D3D9MaterialTrack* track;
    assert(table);
    if( !table->elements ||
        element_id < 0 ||
        (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) >= table->element_count ||
        anim_index < 0 ||
        anim_index >= TRSPK_POSE_TRACK_COUNT ||
        pose_id < 0 )
        return NULL;
    track = &table->elements[ToriDraw_ElementIndexOfRaw(element_id)].tracks[anim_index];
    if( !track->poses || (uint32_t)pose_id >= track->pose_count ||
        !track->poses[pose_id].face_passes )
        return NULL;
    return &track->poses[pose_id];
}

static void
d3d9_material_table_remove_track(
    struct D3D9MaterialTable* table,
    int element_id,
    int anim_index)
{
    struct D3D9MaterialTrack* track;
    assert(table);
    if( !table->elements ||
        element_id < 0 ||
        (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) >= table->element_count ||
        anim_index < 0 ||
        anim_index >= TRSPK_POSE_TRACK_COUNT )
        return;
    track = &table->elements[ToriDraw_ElementIndexOfRaw(element_id)].tracks[anim_index];
    for( uint32_t pose = 0u; pose < track->pose_count; pose++ )
        d3d9_material_pose_clear(&track->poses[pose]);
    track->pose_count = 0u;
}

static void
d3d9_material_table_remove_element(
    struct D3D9MaterialTable* table,
    int element_id)
{
    for( int track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
        d3d9_material_table_remove_track(table, element_id, track);
}

static void
d3d9_material_table_clear(struct D3D9MaterialTable* table)
{
    assert(table);
    for( uint32_t element = 0u; element < table->element_count; element++ )
        d3d9_material_table_remove_element(table, (int)element);
    table->element_count = 0u;
}

static void
d3d9_material_table_free(struct D3D9MaterialTable* table)
{
    if( !table )
        return;
    d3d9_material_table_clear(table);
    for( uint32_t element = 0u; element < table->element_capacity; element++ )
        for( int track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
            ToriMem_Free(ToriMem_Renderer(), table->elements[element].tracks[track].poses);
    ToriMem_Free(ToriMem_Renderer(), table->elements);
    memset(table, 0, sizeof(*table));
}

static bool
d3d9_queue_alpha_submission(
    struct D3D9ZBufferWorld* world,
    uint32_t binding,
    uint32_t page_base,
    int depth,
    const uint16_t* indices,
    uint32_t index_count)
{
    struct D3D9AlphaSubmission* submission;
    uint32_t needed_indices;
    assert(world);
    assert(indices);
    if( index_count == 0u || world->alpha_index_count > UINT32_MAX - index_count )
        return false;
    needed_indices = world->alpha_index_count + index_count;
    if( needed_indices > world->alpha_index_capacity )
    {
        uint32_t capacity = world->alpha_index_capacity
            ? world->alpha_index_capacity
            : 1024u;
        uint16_t* grown;
        while( capacity < needed_indices )
        {
            if( capacity > UINT32_MAX / 2u )
            {
                capacity = needed_indices;
                break;
            }
            capacity *= 2u;
        }
        grown = (uint16_t*)ToriMem_Realloc(
            ToriMem_Renderer(), world->alpha_indices, (size_t)capacity * sizeof(*grown));
        world->alpha_indices = grown;
        world->alpha_index_capacity = capacity;
    }
    if( world->alpha_submission_count >= world->alpha_submission_capacity )
    {
        uint32_t capacity = world->alpha_submission_capacity
            ? world->alpha_submission_capacity * 2u
            : 128u;
        struct D3D9AlphaSubmission* grown = (struct D3D9AlphaSubmission*)ToriMem_Realloc(
            ToriMem_Renderer(), world->alpha_submissions, (size_t)capacity * sizeof(*grown));
        world->alpha_submissions = grown;
        world->alpha_submission_capacity = capacity;
    }
    memcpy(
        world->alpha_indices + world->alpha_index_count,
        indices,
        (size_t)index_count * sizeof(*indices));
    submission = &world->alpha_submissions[world->alpha_submission_count];
    submission->binding = binding;
    submission->page_base = page_base;
    submission->index_offset = world->alpha_index_count;
    submission->index_count = index_count;
    submission->depth = depth;
    submission->ordinal = world->alpha_submission_count;
    world->alpha_index_count = needed_indices;
    world->alpha_submission_count++;
    return true;
}

static void
d3d9_queue_opaque_indices(
    struct D3D9ZBufferWorld* world,
    uint32_t binding,
    uint32_t page_base,
    const uint16_t* indices,
    uint32_t index_count)
{
    struct D3D9OpaqueBucket* bucket = NULL;
    uint32_t i;
    assert(world);
    assert(indices);
    if( index_count == 0u )
        return;
    if( world->opaque_bucket_last < world->opaque_bucket_count &&
        world->opaque_buckets[world->opaque_bucket_last].binding == binding &&
        world->opaque_buckets[world->opaque_bucket_last].page_base == page_base )
        bucket = &world->opaque_buckets[world->opaque_bucket_last];
    for( i = 0u; !bucket && i < world->opaque_bucket_count; i++ )
        if( world->opaque_buckets[i].binding == binding &&
            world->opaque_buckets[i].page_base == page_base )
            bucket = &world->opaque_buckets[i];
    if( !bucket )
    {
        if( world->opaque_bucket_count >= world->opaque_bucket_capacity )
        {
            uint32_t capacity = world->opaque_bucket_capacity
                ? world->opaque_bucket_capacity * 2u
                : 64u;
            struct D3D9OpaqueBucket* grown = (struct D3D9OpaqueBucket*)ToriMem_Realloc(
                ToriMem_Renderer(), world->opaque_buckets, (size_t)capacity * sizeof(*grown));
            assert(grown);
            memset(
                grown + world->opaque_bucket_capacity,
                0,
                (size_t)(capacity - world->opaque_bucket_capacity) *
                    sizeof(*grown));
            world->opaque_buckets = grown;
            world->opaque_bucket_capacity = capacity;
        }
        bucket = &world->opaque_buckets[world->opaque_bucket_count++];
        bucket->binding = binding;
        bucket->page_base = page_base;
        bucket->index_count = 0u;
    }
    world->opaque_bucket_last = (uint32_t)(bucket - world->opaque_buckets);
    if( bucket->index_count + index_count > bucket->index_capacity )
    {
        uint32_t capacity = bucket->index_capacity ? bucket->index_capacity
                                                   : 1024u;
        uint16_t* grown;
        while( capacity < bucket->index_count + index_count )
            capacity *= 2u;
        grown = (uint16_t*)ToriMem_Realloc(
            ToriMem_Renderer(), bucket->indices, (size_t)capacity * sizeof(*grown));
        assert(grown);
        bucket->indices = grown;
        bucket->index_capacity = capacity;
    }
    memcpy(
        bucket->indices + bucket->index_count,
        indices,
        (size_t)index_count * sizeof(*indices));
    if( bucket->segment_count >= bucket->segment_capacity )
    {
        uint32_t capacity = bucket->segment_capacity
            ? bucket->segment_capacity * 2u
            : 64u;
        struct D3D9OpaqueSegment* grown = (struct D3D9OpaqueSegment*)ToriMem_Realloc(
            ToriMem_Renderer(), bucket->segments, (size_t)capacity * sizeof(*grown));
        assert(grown);
        bucket->segments = grown;
        bucket->segment_capacity = capacity;
    }
    {
        struct D3D9OpaqueSegment* segment =
            &bucket->segments[bucket->segment_count++];
        uint16_t min_vertex = indices[0];
        uint16_t max_vertex = indices[0];
        for( i = 1u; i < index_count; i++ )
        {
            if( indices[i] < min_vertex )
                min_vertex = indices[i];
            if( indices[i] > max_vertex )
                max_vertex = indices[i];
        }
        segment->first_index = bucket->index_count;
        segment->index_count = index_count;
        segment->min_vertex = min_vertex;
        segment->max_vertex = max_vertex;
    }
    bucket->index_count += index_count;
}

/* A segment's place in its bucket's order: min_vertex above its index. */
#define D3D9_SEGMENT_ORDER_INDEX_BITS 32u
#define D3D9_SEGMENT_ORDER_KEY_BITS 16u

static int
d3d9_compare_opaque_bucket(const void* lhs, const void* rhs)
{
    const struct D3D9OpaqueBucket* a = (const struct D3D9OpaqueBucket*)lhs;
    const struct D3D9OpaqueBucket* b = (const struct D3D9OpaqueBucket*)rhs;
    if( a->binding != b->binding )
        return a->binding < b->binding ? -1 : 1;
    if( a->page_base != b->page_base )
        return a->page_base < b->page_base ? -1 : 1;
    return 0;
}

static int
d3d9_compare_alpha_submission(const void* lhs, const void* rhs)
{
    const struct D3D9AlphaSubmission* a =
        (const struct D3D9AlphaSubmission*)lhs;
    const struct D3D9AlphaSubmission* b =
        (const struct D3D9AlphaSubmission*)rhs;
    if( a->depth > b->depth )
        return -1;
    if( a->depth < b->depth )
        return 1;
    if( a->ordinal < b->ordinal )
        return -1;
    if( a->ordinal > b->ordinal )
        return 1;
    return 0;
}

static void
d3d9_build_alpha_chain(struct D3D9ZBufferWorld* world)
{
    uint32_t i;
    assert(world);
    if( !world->alpha_ibo_chain || world->alpha_submission_count == 0u )
        return;
    qsort(
        world->alpha_submissions,
        world->alpha_submission_count,
        sizeof(world->alpha_submissions[0]),
        d3d9_compare_alpha_submission);
    for( i = 0u; i < world->alpha_submission_count; i++ )
    {
        const struct D3D9AlphaSubmission* submission =
            &world->alpha_submissions[i];
        trspk_ibochain_push16(
            world->alpha_ibo_chain,
            submission->binding,
            submission->page_base,
            world->alpha_indices + submission->index_offset,
            submission->index_count);
    }
}

bool
d3d9_zbuffer_create(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = (struct D3D9ZBufferWorld*)ToriMem_Calloc(
        ToriMem_Renderer(), 1u, sizeof(struct D3D9ZBufferWorld));
    world->alpha_ibo_chain = trspk_ibochain_create(TRSPK_INDEX_FORMAT_U16);
    if( !world->alpha_ibo_chain )
    {
        ToriMem_Free(ToriMem_Renderer(), world);
        return false;
    }
    renderer->zbuffer = world;
    return true;
}

void
d3d9_zbuffer_destroy(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    if( world->alpha_ibo_chain )
        trspk_ibochain_free(world->alpha_ibo_chain);
    d3d9_material_table_free(&world->materials);
    d3d9_material_table_free(&world->batch_materials);
    d3d9_material_table_free(&world->stage_materials);
    d3d9_material_pose_clear(&world->dynamic_material);
    ToriMem_Free(ToriMem_Renderer(), world->alpha_indices);
    ToriMem_Free(ToriMem_Renderer(), world->alpha_submissions);
    for( uint32_t i = 0u; i < world->opaque_bucket_capacity; i++ )
    {
        ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets[i].indices);
        ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets[i].segments);
    }
    ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets);
    ToriMem_Free(ToriMem_Renderer(), world->cluster_scratch);
    trspk_order_buffer_free(&world->segment_order);
    ToriMem_Free(ToriMem_Renderer(), world);
    renderer->zbuffer = NULL;
}

static uint64_t
d3d9_material_table_bytes(const struct D3D9MaterialTable* table)
{
    uint64_t bytes =
        (uint64_t)table->element_capacity * sizeof(struct D3D9MaterialElement);
    uint32_t element_index;
    uint32_t track;
    uint32_t pose;
    for( element_index = 0u; element_index < table->element_count;
         element_index++ )
    {
        for( track = 0u; track < TRSPK_POSE_TRACK_COUNT; track++ )
        {
            const struct D3D9MaterialTrack* t =
                &table->elements[element_index].tracks[track];
            bytes += (uint64_t)t->pose_capacity * sizeof(struct D3D9MaterialPose);
            for( pose = 0u; pose < t->pose_count; pose++ )
                bytes += t->poses[pose].face_count;
        }
    }
    return bytes;
}

static uint64_t
d3d9_ibochain_bytes(const struct TRSPK_IBOChain* chain, uint32_t* out_nodes)
{
    uint64_t bytes = 0u;
    uint32_t nodes = 0u;
    const struct TRSPK_IBOChainNode* node;
    assert(chain);
    for( node = chain->head; node; node = node->next )
    {
        bytes += sizeof(*node) + (uint64_t)node->capacity * sizeof(uint16_t);
        nodes++;
    }
    for( node = chain->free_head; node; node = node->next )
    {
        bytes += sizeof(*node) + (uint64_t)node->capacity * sizeof(uint16_t);
        nodes++;
    }
    if( out_nodes )
        *out_nodes = nodes;
    return bytes;
}

void
d3d9_zbuffer_report_memory(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    uint64_t bucket_bytes = 0u;
    uint64_t alpha_chain_bytes = 0u;
    uint32_t alpha_chain_nodes = 0u;
    uint32_t i;
    if( !world )
        return;
    for( i = 0u; i < world->opaque_bucket_capacity; i++ )
    {
        bucket_bytes += sizeof(world->opaque_buckets[i]);
        bucket_bytes +=
            (uint64_t)world->opaque_buckets[i].index_capacity * sizeof(uint16_t);
        bucket_bytes += (uint64_t)world->opaque_buckets[i].segment_capacity *
            sizeof(struct D3D9OpaqueSegment);
    }
    if( world->alpha_ibo_chain )
        alpha_chain_bytes =
            d3d9_ibochain_bytes(world->alpha_ibo_chain, &alpha_chain_nodes);
    TORIRS_LOG("d3d9_mem: zb_materials          %10.2f MB\n"
        "d3d9_mem: zb_batch_materials    %10.2f MB\n"
        "d3d9_mem: zb_alpha_arena        %10.2f MB\n"
        "d3d9_mem: zb_alpha_chain        %10.2f MB (%u nodes)\n"
        "d3d9_mem: zb_opaque_buckets     %10.2f MB\n",
        (double)d3d9_material_table_bytes(&world->materials) / 1048576.0,
        ((double)d3d9_material_table_bytes(&world->batch_materials) +
            (double)d3d9_material_table_bytes(&world->stage_materials)) / 1048576.0,
        ((double)world->alpha_index_capacity * sizeof(uint16_t) +
            (double)world->alpha_submission_capacity *
                sizeof(struct D3D9AlphaSubmission)) /
            1048576.0,
        (double)alpha_chain_bytes / 1048576.0,
        alpha_chain_nodes,
        (double)bucket_bytes / 1048576.0);
}

void
d3d9_zbuffer_reset_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    uint32_t i;
    if( !world )
        return;
    if( world->alpha_ibo_chain )
        trspk_ibochain_reset(world->alpha_ibo_chain);
    world->alpha_index_count = 0u;
    world->alpha_submission_count = 0u;
    for( i = 0u; i < world->opaque_bucket_count; i++ )
    {
        world->opaque_buckets[i].index_count = 0u;
        world->opaque_buckets[i].segment_count = 0u;
    }
    world->opaque_bucket_count = 0u;
}

/**
 * Push one segment's indices rebased against its cluster's minimum vertex.
 *
 * The chain merges consecutive pushes with an identical (binding, offset)
 * pair, so segments of one cluster (same page_base + cluster_min) coalesce
 * into a single node/draw while the next cluster's differing offset starts a
 * fresh node.  Rebasing also means the draw range's vertex span covers only
 * the cluster, which is what keeps software vertex processing from
 * transforming an entire 64k page per draw.
 */
static void
d3d9_push_opaque_segment(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9ZBufferWorld* world,
    const struct D3D9OpaqueBucket* bucket,
    const struct D3D9OpaqueSegment* segment,
    uint16_t cluster_min)
{
    const uint16_t* src = bucket->indices + segment->first_index;
    uint32_t i;
    assert(segment->index_count > 0u);
    if( segment->index_count > world->cluster_scratch_capacity )
    {
        uint32_t capacity = world->cluster_scratch_capacity
            ? world->cluster_scratch_capacity
            : 1024u;
        uint16_t* grown;
        while( capacity < segment->index_count )
            capacity *= 2u;
        grown = (uint16_t*)ToriMem_Realloc(
            ToriMem_Renderer(), world->cluster_scratch, (size_t)capacity * sizeof(*grown));
        assert(grown);
        world->cluster_scratch = grown;
        world->cluster_scratch_capacity = capacity;
    }
    for( i = 0u; i < segment->index_count; i++ )
        world->cluster_scratch[i] = (uint16_t)(src[i] - cluster_min);
    trspk_ibochain_push16(
        renderer->ibo_chain,
        bucket->binding,
        bucket->page_base + cluster_min,
        world->cluster_scratch,
        segment->index_count);
}

void
d3d9_zbuffer_flush_opaque(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    uint32_t i;
    if( !world || world->opaque_bucket_count == 0u )
        return;
    /* Page order keeps consecutive chain nodes on the same VBO binding, so
     * the draw loop's stream/page switches stay at their minimum. */
    qsort(
        world->opaque_buckets,
        world->opaque_bucket_count,
        sizeof(world->opaque_buckets[0]),
        d3d9_compare_opaque_bucket);
    for( i = 0u; i < world->opaque_bucket_count; i++ )
    {
        struct D3D9OpaqueBucket* bucket = &world->opaque_buckets[i];
        uint16_t cluster_min = 0u;
        uint16_t cluster_max = 0u;
        uint32_t s;
        const uint64_t* order;
        if( bucket->segment_count == 0u )
            continue;
        /* One segment per model, every frame: sorted as an order, not by
         * moving the segments (qsort's element moves were the cost on the
         * GL lanes, where this same gathering is an array-range sort). */
        trspk_order_buffer_reserve(&world->segment_order, bucket->segment_count);
        for( s = 0u; s < bucket->segment_count; s++ )
            world->segment_order.words[s] = trspk_order_word(
                bucket->segments[s].min_vertex, s, D3D9_SEGMENT_ORDER_INDEX_BITS);
        order = trspk_order_sort(&world->segment_order, bucket->segment_count,
            D3D9_SEGMENT_ORDER_INDEX_BITS, D3D9_SEGMENT_ORDER_KEY_BITS);
        for( s = 0u; s < bucket->segment_count; s++ )
        {
            const struct D3D9OpaqueSegment* segment =
                &bucket->segments[trspk_order_index(order[s], D3D9_SEGMENT_ORDER_INDEX_BITS)];
            if( s == 0u ||
                (segment->min_vertex > cluster_max &&
                    (uint32_t)(segment->min_vertex - cluster_max) >
                        D3D9_OPAQUE_CLUSTER_GAP) )
            {
                cluster_min = segment->min_vertex;
                cluster_max = segment->max_vertex;
            }
            else if( segment->max_vertex > cluster_max )
            {
                cluster_max = segment->max_vertex;
            }
            d3d9_push_opaque_segment(
                renderer, world, bucket, segment, cluster_min);
        }
        bucket->index_count = 0u;
        bucket->segment_count = 0u;
    }
    world->opaque_bucket_count = 0u;
}

void
d3d9_zbuffer_begin_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    d3d9_zbuffer_reset_pass(renderer);
    IDirect3DDevice9_Clear(
        renderer->device,
        0u,
        NULL,
        D3DCLEAR_ZBUFFER,
        0u,
        1.0f,
        0u);
}

void
d3d9_zbuffer_setup_projection(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    d3d9_set_projection_zbuffer(
        renderer->proj,
        (float)command->camera.near_plane_z,
        D3D9_WORLD_FAR);
}

void
d3d9_zbuffer_end_pass(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    d3d9_build_alpha_chain(world);
    if( world->alpha_ibo_chain && world->alpha_ibo_chain->head )
        d3d9_draw_retained(renderer, world->alpha_ibo_chain, true);
}

/* Which way round the GPU culls.
 *
 * CW, established by looking at the frame rather than by deriving it: with
 * CW the scene is pixel-for-pixel what no culling at all produces, and it
 * costs ~7% less cpu over the same window (6.25 vs 6.70 cpu-seconds), which
 * is only possible if it is discarding real back faces. Deriving the sign
 * from the projection's handedness would have been an argument; this is a
 * measurement.
 *
 * TORIRS_D3D9_CULL overrides it -- `ccw`, `cw`, or `none` to draw both
 * sides, which is the useful one when a model looks inside out and the
 * question is whether culling is why. */
static DWORD
d3d9_zbuffer_cull_mode(void)
{
    static int mode = -1;

    if( mode < 0 )
    {
        const char* v = getenv("TORIRS_D3D9_CULL");
        if( v && (v[0] == 'n' || v[0] == 'N') )
            mode = (int)D3DCULL_NONE;
        else if( v && (v[0] == 'c' || v[0] == 'C') && (v[1] == 'c' || v[1] == 'C') )
            mode = (int)D3DCULL_CCW;
        else
            mode = (int)D3DCULL_CW;
    }
    return (DWORD)mode;
}

void
d3d9_zbuffer_apply_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZENABLE, D3DZB_TRUE);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZWRITEENABLE, TRUE);
    /* The GPU does the front-facing test. It is a fixed-function feature we
     * were paying for on the CPU, once per face of every model, out of the
     * software projection's scattered vertex arrays.
     *
     * TORIRS_D3D9_CULL overrides the handedness for a bisect: `cw`, `ccw`,
     * or `none` to draw both sides. */
    IDirect3DDevice9_SetRenderState(
        renderer->device, D3DRS_CULLMODE, (DWORD)d3d9_zbuffer_cull_mode());
}

void
d3d9_zbuffer_apply_pass_states(struct ToriPlatformWin32_Renderer_D3D9* renderer, bool blended_pass)
{
    /* The blended chain is already sorted back-to-front, so it blends against
     * the opaque result without contributing depth of its own. */
    IDirect3DDevice9_SetRenderState(
        renderer->device,
        D3DRS_ZWRITEENABLE,
        blended_pass ? FALSE : TRUE);
    IDirect3DDevice9_SetRenderState(
        renderer->device,
        D3DRS_ALPHABLENDENABLE,
        blended_pass ? TRUE : FALSE);
}

/* A placed model's face classification, or NULL when it has none to give:
 * classified once per baked pose, except a dynamic model (or one baked
 * before the table knew it), whose faces' alphas can change under one key. */
static const struct D3D9MaterialPose*
d3d9_zbuffer_model_material(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9ZBufferWorld* world,
    const struct ToriRS_RenderCommand_Model* command,
    const struct D3D9ModelPlacement* placement)
{
    const struct D3D9MaterialPose* material = NULL;
    if( placement->dynamic )
    {
        if( d3d9_material_pose_set(
                &world->dynamic_material, renderer, command->model) )
            material = &world->dynamic_material;
    }
    else
        material = d3d9_material_table_get(
            placement->binding >= D3D9_STATIC_PAGE_BINDING_BASE
                ? &world->batch_materials
                : &world->materials,
            command->element_id,
            placement->anim_index,
            placement->pose_id);
    if( !material && d3d9_material_pose_set(
            &world->dynamic_material, renderer, command->model) )
        material = &world->dynamic_material;
    if( !material || material->face_count != (uint32_t)placement->face_count )
        return NULL;
    return material;
}

const uint8_t*
d3d9_zbuffer_face_passes(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct D3D9ModelPlacement* placement,
    uint32_t* out_blended_count)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    const struct D3D9MaterialPose* material;
    assert(world);
    material = d3d9_zbuffer_model_material(renderer, world, command, placement);
    if( !material )
        return NULL;
    *out_blended_count = material->blended_count;
    return material->face_passes;
}

void
d3d9_zbuffer_queue_opaque(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct D3D9ModelPlacement* placement,
    const uint16_t* indices,
    uint32_t index_count)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    assert(world);
    d3d9_queue_opaque_indices(world, placement->binding, placement->page_base, indices, index_count);
}

void
d3d9_zbuffer_emit_model(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct D3D9ModelPlacement* placement)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    const struct D3D9MaterialPose* material;
    const uint32_t local_base = placement->local_base;
    uint32_t written = 0u;
    int sorted_face_count;
    int* face_order;
    int i;

    if( !world )
        return;
    material = d3d9_zbuffer_model_material(renderer, world, command, placement);
    if( !material )
        return;

    /* Opaque and binary-cutout faces are depth-order independent, so they go
     * out in natural face order.
     *
     * No winding test. This lane has a DEPTH BUFFER -- that is the whole
     * point of it -- and a back face loses the depth test to the front face
     * in front of it without anyone having to decide which is which. The
     * test that used to be here re-derived screen-space winding from the
     * software projection for every face of every model, three scattered
     * vertex reads apiece, to discard triangles the z-buffer was going to
     * discard anyway. It is culling, and culling is the painter lane's
     * problem, not this one's. */
    for( i = 0; i < placement->face_count; i++ )
    {
        uint32_t face = (uint32_t)i;
        uint32_t base;
        if( (material->face_passes[face] != D3D9_WORLD_FACE_OPAQUE &&
             material->face_passes[face] != D3D9_WORLD_FACE_CUTOUT) ||
            face > (UINT32_MAX - local_base - 2u) / 3u )
            continue;
        base = local_base + face * 3u;
        if( base + 2u > UINT16_MAX )
            continue;
        renderer->model_indices[written++] = (uint16_t)base;
        renderer->model_indices[written++] = (uint16_t)(base + 1u);
        renderer->model_indices[written++] = (uint16_t)(base + 2u);
    }
    if( written > 0u )
        d3d9_queue_opaque_indices(
            world,
            placement->binding,
            placement->page_base,
            renderer->model_indices,
            written);

    /* Only models with true blended faces pay the legacy depth/priority sort.
     * Filter the sorted result so opaque faces never enter the blend pass. */
    written = 0u;
    if( material->blended_count == 0u )
        return;
    if( !placement->projected_in_scene )
    {
        /* d3d9_draw_model projects only for a pick under the cursor; the
         * scene's bench holds some other model's projection. */
        struct ToriDraw_Position position = command->position;
        if( ToriDraw_RenderModel1ProjectWithTable(
                command->model,
                renderer->scene,
                &position,
                &renderer->cur_3d.view_port,
                &renderer->cur_3d.camera,
                renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return;
    }
    sorted_face_count = ToriDraw_RenderModel2SortFacesWithTable(
        command->model, renderer->scene, renderer->kernel);
    if( sorted_face_count <= 0 )
        return;
    face_order = ToriDraw_FaceOrder(renderer->scene);
    for( i = 0; i < sorted_face_count; i++ )
    {
        uint32_t face;
        uint32_t base;
        if( face_order[i] < 0 )
            continue;
        face = (uint32_t)face_order[i];
        if( material->face_passes[face] != D3D9_WORLD_FACE_BLENDED ||
            face > (UINT32_MAX - local_base - 2u) / 3u )
            continue;
        base = local_base + face * 3u;
        if( base + 2u > UINT16_MAX )
            continue;
        renderer->model_indices[written++] = (uint16_t)base;
        renderer->model_indices[written++] = (uint16_t)(base + 1u);
        renderer->model_indices[written++] = (uint16_t)(base + 2u);
    }
    (void)d3d9_queue_alpha_submission(
        world,
        placement->binding,
        placement->page_base,
        renderer->scene->projected_vertex.z,
        renderer->model_indices,
        written);
}

void
d3d9_zbuffer_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    (void)d3d9_material_table_set(
        &world->materials, renderer, element_id, anim_index, pose_id, handle);
}

void
d3d9_zbuffer_element_dropped(struct ToriPlatformWin32_Renderer_D3D9* renderer, int element_id)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    d3d9_material_table_remove_element(&world->materials, element_id);
}

void
d3d9_zbuffer_track_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    d3d9_material_table_remove_track(&world->materials, element_id, anim_index);
}

/* The material table of `slot`: the drawn build's or the stage's. */
static struct D3D9MaterialTable*
d3d9_zbuffer_slot_materials(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9ZBufferWorld* world,
    const struct TRSPK_WorldSlot* slot)
{
    assert(slot == &renderer->build.world || slot == &renderer->build.stage);
    return slot == &renderer->build.stage ? &world->stage_materials : &world->batch_materials;
}

void
d3d9_zbuffer_batch_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    (void)d3d9_material_table_set(
        d3d9_zbuffer_slot_materials(renderer, world, slot),
        renderer,
        element_id,
        anim_index,
        pose_id,
        handle);
}

void
d3d9_zbuffer_batch_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    struct D3D9MaterialTable* table;
    uint32_t entry_count;
    uint32_t entry_index;
    assert(slot);
    if( !world )
        return;
    assert(slot->pages);
    table = d3d9_zbuffer_slot_materials(renderer, world, slot);
    entry_count = trspk_batch16_entry_count(slot->pages);
    for( entry_index = 0u; entry_index < entry_count; entry_index++ )
        d3d9_material_table_remove_element(
            table, trspk_batch16_get_entry(slot->pages, entry_index)->element_id);
}

/* ---- the zoned world (core/trspk_zone.h) --------------------------------------
 *
 * A zone's records are classified as they are baked, into the drawn build's
 * table (a zoned lane's build is empty, and a zone binding is past
 * D3D9_STATIC_PAGE_BINDING_BASE: d3d9_zbuffer_model_material reads this
 * table), keyed by element as a build's are: two live zones never hold one
 * element, the scene allocating the next scene's elements beside the drawn
 * one's. A zone that goes takes its records' classes with it. */

void
d3d9_zbuffer_zone_pose_baked(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    if( !world )
        return;
    (void)d3d9_material_table_set(&world->batch_materials, renderer, element_id, anim_index, pose_id, handle);
}

void
d3d9_zbuffer_zone_dropped(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t zone)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    struct TRSPK_Zone const* z;
    if( !world )
        return;
    z = trspk_zone_get(renderer->bake.zones, zone);
    for( uint32_t i = 0u; i < z->record_count; i++ )
    {
        int const element = trspk_zone_record(renderer->bake.zones, z->records[i])->element_id;
        /* A record left hidden by a removed element: its index may be a
         * later scene's element now, whose class is its own zone's. */
        if( !trspk_zone_element_elsewhere(renderer->bake.zones, element, zone) )
            d3d9_material_table_remove_element(&world->batch_materials, element);
    }
}

void
d3d9_zbuffer_batch_swapped(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9ZBufferWorld* world = d3d9_zbuffer_state(renderer);
    struct D3D9MaterialTable table;
    if( !world )
        return;
    table = world->batch_materials;
    world->batch_materials = world->stage_materials;
    world->stage_materials = table;
}
