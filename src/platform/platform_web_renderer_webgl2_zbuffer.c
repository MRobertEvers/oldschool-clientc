/**
 * The depth-buffered renderer for WebGL2 -- a WHOLE renderer, not a hook
 * layer.
 *
 * It owns its own frame: the GL context it asks for (16 depth bits), a
 * material pre-pass, array ranges for uniform poses, a sorted blended pass,
 * begin_3d, draw_model, end_3d, the draw sequence's issue loop, the command
 * dispatch and the frame lifecycle. It COMPOSES those out of platform_web_renderer_webgl2_core.c,
 * which is a toolkit -- the scene walk, the bake, the arenas, the streams,
 * the uploads, the shaders and the state cache, with no test anywhere in it
 * for which world path is running. platform_web_renderer_webgl2_painter.c is the painter's-algorithm
 * peer, written the same way; neither calls the other.
 *
 * The material table below is why the retained-store commands are here and
 * not in the toolkit: a pose classified opaque/cutout/blended has to be
 * reclassified whenever the arena's copy of it is baked or dropped, and
 * only this renderer keeps that table. The painter has no equivalent and
 * pays nothing for it -- which is the point of the split, and why every
 * ::zbuffer test that used to gate these calls is gone rather than moved.
 */

#include "es3/es3_core.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_window.h"
#include "toridraw.h"
#include "toridraw_element_id.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/trspk_math.h"
#include "core/trspk_order_sort.h"
#include "engine/boot_bar.h"
#include "painters/painters.h"
#include "platform/platform_web_renderer_webgl2_placement.h"
#include "render/trspk_pose_pool.h"
#include "toridraw_math.h"

/* es3z_draw_model rebakes a missing animation through the load path. */
static void
es3z_animation_load(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command);

/* enum ES3WorldFacePass and struct ES3MaterialPose are in es3_core.h: the
 * OSRS renderer reads the same classification (es3_zbuffer_material). */

struct ES3MaterialTrack
{
    struct ES3MaterialPose* poses;
    uint32_t pose_count;
    uint32_t pose_capacity;
};

struct ES3MaterialElement
{
    struct ES3MaterialTrack tracks[TRSPK_POSE_TRACK_COUNT];
};

struct ES3MaterialTable
{
    struct ES3MaterialElement* elements;
    uint32_t element_count;
    uint32_t element_capacity;
};

struct ES3AlphaSubmission
{
    uint32_t binding;
    /** The vertex range these indices name, for glDrawRangeElements. */
    uint32_t vertex_min;
    uint32_t vertex_max;
    uint32_t index_offset;
    uint32_t index_count;
    int depth;
    uint32_t ordinal;
};

/**
 * One frame's indexed opaque-or-cutout faces for a single (binding, program)
 * pair. Models arrive in scene-traversal order, which ping-pongs across the
 * buffer; pushed straight onto the chain that order becomes one node per
 * model. Depth testing makes opaque submission order irrelevant, so the faces
 * are gathered per binding here and flushed as one node each. Slots keep
 * their storage across frames; only the counts reset.
 *
 * The GLES2 renderer needs one of these per PAGE as well, because a U16
 * index cannot cross one. With 32-bit indices the binding is the whole
 * partition, so a world that scattered across fifteen pages there is one
 * bucket -- one draw -- here.
 */
struct ES3OpaqueBucket
{
    uint32_t binding;
    bool cutout;
    uint32_t* indices;
    uint32_t index_count;
    uint32_t index_capacity;
    uint32_t vertex_min;
    uint32_t vertex_max;
};

/** One uniform pose, or after coalescing a run of them: `first` is the
 *  absolute vertex index in the binding's buffer. */
struct ES3ArrayRange
{
    uint32_t binding;
    uint32_t first;
    uint32_t count;
    bool cutout;
};

/** Everything depth mode owns that painter mode has no use for. */
struct ES3ZBufferWorld
{
    /* Dynamic bakes kept by pose (render/trspk_pose_pool.h). */
    struct TRSPK_PosePool pose_pool;
    struct ES3MaterialTable materials;
    /* The drawn world build's poses, and the stage's: each pose is
     * classified as it is baked into its build, and the two tables change
     * places with the builds at the swap. */
    struct ES3MaterialTable batch_materials;
    struct ES3MaterialTable stage_materials;
    struct ES3MaterialPose dynamic_material;

    uint32_t* alpha_indices;
    uint32_t alpha_index_count;
    uint32_t alpha_index_capacity;
    struct ES3AlphaSubmission* alpha_submissions;
    uint32_t alpha_submission_count;
    uint32_t alpha_submission_capacity;

    struct ES3OpaqueBucket* opaque_buckets;
    uint32_t opaque_bucket_count;
    uint32_t opaque_bucket_capacity;
    /* Scratch for one model's cutout indices while its opaque ones are in
     * the core's model_indices. */
    uint32_t* cutout_scratch;
    uint32_t cutout_scratch_capacity;

    struct ES3ArrayRange* array_ranges;
    uint32_t array_range_count;
    uint32_t array_range_capacity;
    /* After coalescing: the ranges actually drawn this frame. */
    uint32_t array_draw_count;
    /* The ranges' draw order (core/trspk_order_sort.h): one word per range,
     * es3_array_order_key above the range's index. */
    struct TRSPK_OrderBuffer array_order;
    /* A world build was swapped in since the last pass, or
     * ES3_QUEUE_TRIM_RESETS passes went by: the queues above are freed at the
     * next pass's reset (es3_zbuffer_reset_pass), so they regrow to the scene
     * in view's need instead of every scene's high-water mark. */
    bool trim_pending;
    uint32_t passes_since_trim;
};

static struct ES3ZBufferWorld*
es3_zbuffer_state(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    return renderer->zbuffer;
}

/*
 * Which pass a textured face belongs to.
 *
 * OPAQUE only when the texture is in the scene map, decoded as opaque, AND
 * has an atlas slot. Everything else is CUTOUT -- including "not loaded yet",
 * because the plain fragment program never discards, and a face reading a
 * reserved-but-empty tile through it would paint black where the software
 * rasteriser paints nothing. The cutout program alpha-tests those texels away,
 * which is what the D3D9 alpha test did for every face.
 */
static enum ES3WorldFacePass
es3_textured_face_pass(struct TRSPK_Renderer_ES3* renderer, int tex_id)
{
    struct ToriDraw_Texture* texture;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return ES3_WORLD_FACE_CUTOUT;
    texture = renderer->scene
        ? ToriDraw_TextureMapGet(
              &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id)
        : NULL;
    if( !texture || !texture->opaque || renderer->tex_slot_of_id[tex_id] < 0 )
        return ES3_WORLD_FACE_CUTOUT;
    return ES3_WORLD_FACE_OPAQUE;
}

static enum ES3WorldFacePass
es3_world_face_pass(
    struct TRSPK_Renderer_ES3* renderer,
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
            return ES3_WORLD_FACE_SKIP;
        raw_type = ToriDraw_FaceInfosTypeAt(model->face_infos, face);
        if( raw_type == 2 || raw_type < 0 || raw_type > 3 ||
            model->face_colors_c[face] == TORIDRAWHSL16_HIDDEN )
            return ES3_WORLD_FACE_SKIP;
        /* Animation baking has already written the pose's final face alpha.
         * Apply it before texture classification: textured faces can still be
         * truly translucent, and fully faded faces must not write depth. */
        alpha = model->face_alphas ? (uint8_t)(0xffu - model->face_alphas[face]) : 0xffu;
        if( alpha <= 1u )
            return ES3_WORLD_FACE_SKIP;
        if( alpha != 0xffu )
            return ES3_WORLD_FACE_BLENDED;
        tex_id = model->face_textures ? (int)model->face_textures[face] : -1;
        if( tex_id >= 0 )
            return es3_textured_face_pass(renderer, tex_id);
        return ES3_WORLD_FACE_OPAQUE;
    }
    if( handle.kind == TORIDRAWMK_GROUND )
    {
        struct ToriDraw_ModelGround* ground = handle.u.model.ground;
        int tex_id;
        if( !ground || face >= (uint32_t)ground->face_count ||
            ground->face_colors_c[face] == TORIDRAWHSL16_HIDDEN )
            return ES3_WORLD_FACE_SKIP;
        tex_id = ground->face_textures ? (int)ground->face_textures[face] : -1;
        if( tex_id >= 0 )
            return es3_textured_face_pass(renderer, tex_id);
        return ES3_WORLD_FACE_OPAQUE;
    }
    return ES3_WORLD_FACE_SKIP;
}

/* --- the material tables --------------------------------------------------- */

static void
es3_material_pose_clear(struct ES3MaterialPose* pose)
{
    assert(pose);
    ToriMem_Free(ToriMem_Renderer(), pose->face_passes);
    ToriMem_Free(ToriMem_Renderer(), pose->projector_rank);
    memset(pose, 0, sizeof(*pose));
}

static bool
es3_material_pose_set(
    struct ES3MaterialPose* pose,
    struct TRSPK_Renderer_ES3* renderer,
    struct ToriDraw_ModelHandle handle)
{
    int face_count;
    uint8_t* passes;
    uint32_t face;

    assert(pose);
    assert(renderer);
    face_count = trspk_toridraw_face_count(handle);
    if( face_count <= 0 )
        return false;
    if( pose->face_count == (uint32_t)face_count && pose->face_passes )
        passes = pose->face_passes;
    else
    {
        passes = (uint8_t*)ToriMem_Realloc(ToriMem_Renderer(), pose->face_passes, (size_t)face_count);
        assert(passes);
    }
    pose->face_passes = passes;
    pose->face_count = (uint32_t)face_count;
    /* A pose classified again is baked again: its projector faces, if any,
     * are said afresh (es3_zbuffer_batch_pose_projector). A pose with none
     * (every dynamic model, every frame) has nothing to drop. */
    if( pose->projector_rank )
    {
        ToriMem_Free(ToriMem_Renderer(), pose->projector_rank);
        pose->projector_rank = NULL;
        pose->projector_faces = 0u;
        pose->projector_binding = 0u;
        pose->projector_first = 0u;
    }
    pose->opaque_count = 0u;
    pose->cutout_count = 0u;
    pose->blended_count = 0u;
    for( face = 0u; face < pose->face_count; face++ )
    {
        enum ES3WorldFacePass pass = es3_world_face_pass(renderer, handle, face);
        pose->face_passes[face] = (uint8_t)pass;
        if( pass == ES3_WORLD_FACE_OPAQUE )
            pose->opaque_count++;
        else if( pass == ES3_WORLD_FACE_CUTOUT )
            pose->cutout_count++;
        else if( pass == ES3_WORLD_FACE_BLENDED )
            pose->blended_count++;
    }
    pose->uniform = pose->opaque_count + pose->cutout_count == pose->face_count;
    return true;
}

static bool
es3_material_table_set(
    struct ES3MaterialTable* table,
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct ES3MaterialTrack* track;
    uint32_t needed;

    assert(table);
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT ||
        pose_id < 0 )
        return false;
    needed = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) + 1u;
    if( needed > table->element_capacity )
    {
        uint32_t capacity = table->element_capacity ? table->element_capacity : 64u;
        struct ES3MaterialElement* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (struct ES3MaterialElement*)ToriMem_Realloc(ToriMem_Renderer(),
            table->elements, (size_t)capacity * sizeof(*grown));
        assert(grown);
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
        struct ES3MaterialPose* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (struct ES3MaterialPose*)ToriMem_Realloc(ToriMem_Renderer(),
            track->poses, (size_t)capacity * sizeof(*grown));
        assert(grown);
        memset(
            grown + track->pose_capacity,
            0,
            (size_t)(capacity - track->pose_capacity) * sizeof(*grown));
        track->poses = grown;
        track->pose_capacity = capacity;
    }
    if( track->pose_count < needed )
        track->pose_count = needed;
    return es3_material_pose_set(&track->poses[pose_id], renderer, handle);
}

static const struct ES3MaterialPose*
es3_material_table_get(
    const struct ES3MaterialTable* table,
    int element_id,
    int anim_index,
    int pose_id)
{
    const struct ES3MaterialTrack* track;
    assert(table);
    if( !table->elements || element_id < 0 ||
        (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) >= table->element_count ||
        anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT || pose_id < 0 )
        return NULL;
    track = &table->elements[ToriDraw_ElementIndexOfRaw(element_id)].tracks[anim_index];
    if( !track->poses || (uint32_t)pose_id >= track->pose_count ||
        !track->poses[pose_id].face_passes )
        return NULL;
    return &track->poses[pose_id];
}

static void
es3_material_table_remove_track(
    struct ES3MaterialTable* table,
    int element_id,
    int anim_index)
{
    struct ES3MaterialTrack* track;
    uint32_t pose;
    assert(table);
    if( !table->elements || element_id < 0 ||
        (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) >= table->element_count ||
        anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return;
    track = &table->elements[ToriDraw_ElementIndexOfRaw(element_id)].tracks[anim_index];
    for( pose = 0u; pose < track->pose_count; pose++ )
        es3_material_pose_clear(&track->poses[pose]);
    /* The pose array goes too. A table is indexed by scene element id, the
     * drawn and staged builds use different ids, and the two batch tables
     * change places at every swap: kept, an emptied track's array stayed for
     * the renderer's life, one for every id any build ever used -- 6 MB at
     * login to 28 MB after a renderer switch, never given back
     * (logs/taskq/heap512). The next bake of the track grows it again. */
    ToriMem_Free(ToriMem_Renderer(), track->poses);
    track->poses = NULL;
    track->pose_count = 0u;
    track->pose_capacity = 0u;
}

static void
es3_material_table_remove_element(struct ES3MaterialTable* table, int element_id)
{
    int track;
    for( track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
        es3_material_table_remove_track(table, element_id, track);
}

static void
es3_material_table_free(struct ES3MaterialTable* table)
{
    uint32_t element;
    int track;
    if( !table )
        return;
    for( element = 0u; element < table->element_count; element++ )
        es3_material_table_remove_element(table, (int)element);
    for( element = 0u; element < table->element_capacity; element++ )
        for( track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
            ToriMem_Free(ToriMem_Renderer(), table->elements[element].tracks[track].poses);
    ToriMem_Free(ToriMem_Renderer(), table->elements);
    memset(table, 0, sizeof(*table));
}

static uint64_t
es3_material_table_bytes(const struct ES3MaterialTable* table)
{
    uint64_t bytes = (uint64_t)table->element_capacity * sizeof(struct ES3MaterialElement);
    uint32_t element_index;
    uint32_t track;
    uint32_t pose;
    for( element_index = 0u; element_index < table->element_count; element_index++ )
        for( track = 0u; track < TRSPK_POSE_TRACK_COUNT; track++ )
        {
            const struct ES3MaterialTrack* material_track =
                &table->elements[element_index].tracks[track];
            bytes += (uint64_t)material_track->pose_capacity * sizeof(struct ES3MaterialPose);
            for( pose = 0u; pose < material_track->pose_count; pose++ )
                bytes += material_track->poses[pose].face_count;
        }
    return bytes;
}

/* --- per-frame queues ------------------------------------------------------ */

static void
es3_queue_alpha_submission(
    struct ES3ZBufferWorld* world,
    uint32_t binding,
    uint32_t vertex_min,
    uint32_t vertex_max,
    int depth,
    const uint32_t* indices,
    uint32_t index_count)
{
    struct ES3AlphaSubmission* submission;
    uint32_t needed_indices;

    assert(world);
    assert(indices);
    if( index_count == 0u )
        return;
    needed_indices = world->alpha_index_count + index_count;
    if( needed_indices > world->alpha_index_capacity )
    {
        uint32_t capacity = world->alpha_index_capacity ? world->alpha_index_capacity : 1024u;
        uint32_t* grown;
        while( capacity < needed_indices )
            capacity *= 2u;
        grown = (uint32_t*)ToriMem_Realloc(ToriMem_Renderer(), world->alpha_indices, (size_t)capacity * sizeof(*grown));
        assert(grown);
        world->alpha_indices = grown;
        world->alpha_index_capacity = capacity;
    }
    if( world->alpha_submission_count >= world->alpha_submission_capacity )
    {
        uint32_t capacity =
            world->alpha_submission_capacity ? world->alpha_submission_capacity * 2u : 128u;
        struct ES3AlphaSubmission* grown = (struct ES3AlphaSubmission*)ToriMem_Realloc(ToriMem_Renderer(),
            world->alpha_submissions, (size_t)capacity * sizeof(*grown));
        assert(grown);
        world->alpha_submissions = grown;
        world->alpha_submission_capacity = capacity;
    }
    memcpy(
        world->alpha_indices + world->alpha_index_count,
        indices,
        (size_t)index_count * sizeof(*indices));
    submission = &world->alpha_submissions[world->alpha_submission_count];
    submission->binding = binding;
    submission->vertex_min = vertex_min;
    submission->vertex_max = vertex_max;
    submission->index_offset = world->alpha_index_count;
    submission->index_count = index_count;
    submission->depth = depth;
    submission->ordinal = world->alpha_submission_count;
    world->alpha_index_count = needed_indices;
    world->alpha_submission_count++;
}

static void
es3_queue_opaque_indices(
    struct ES3ZBufferWorld* world,
    uint32_t binding,
    uint32_t vertex_min,
    uint32_t vertex_max,
    bool cutout,
    const uint32_t* indices,
    uint32_t index_count)
{
    struct ES3OpaqueBucket* bucket = NULL;
    uint32_t bucket_index;

    assert(world);
    assert(indices);
    if( index_count == 0u )
        return;
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_count; bucket_index++ )
    {
        struct ES3OpaqueBucket* candidate = &world->opaque_buckets[bucket_index];
        if( candidate->binding == binding && candidate->cutout == cutout )
        {
            bucket = candidate;
            break;
        }
    }
    if( !bucket )
    {
        if( world->opaque_bucket_count >= world->opaque_bucket_capacity )
        {
            uint32_t capacity =
                world->opaque_bucket_capacity ? world->opaque_bucket_capacity * 2u : 64u;
            struct ES3OpaqueBucket* grown = (struct ES3OpaqueBucket*)ToriMem_Realloc(ToriMem_Renderer(),
                world->opaque_buckets, (size_t)capacity * sizeof(*grown));
            assert(grown);
            memset(
                grown + world->opaque_bucket_capacity,
                0,
                (size_t)(capacity - world->opaque_bucket_capacity) * sizeof(*grown));
            world->opaque_buckets = grown;
            world->opaque_bucket_capacity = capacity;
        }
        bucket = &world->opaque_buckets[world->opaque_bucket_count++];
        bucket->binding = binding;
        bucket->cutout = cutout;
        bucket->index_count = 0u;
        bucket->vertex_min = vertex_min;
        bucket->vertex_max = vertex_max;
    }
    if( bucket->index_count == 0u )
    {
        bucket->vertex_min = vertex_min;
        bucket->vertex_max = vertex_max;
    }
    else
    {
        if( vertex_min < bucket->vertex_min )
            bucket->vertex_min = vertex_min;
        if( vertex_max > bucket->vertex_max )
            bucket->vertex_max = vertex_max;
    }
    if( bucket->index_count + index_count > bucket->index_capacity )
    {
        uint32_t capacity = bucket->index_capacity ? bucket->index_capacity : 1024u;
        uint32_t* grown;
        while( capacity < bucket->index_count + index_count )
            capacity *= 2u;
        grown = (uint32_t*)ToriMem_Realloc(ToriMem_Renderer(), bucket->indices, (size_t)capacity * sizeof(*grown));
        assert(grown);
        bucket->indices = grown;
        bucket->index_capacity = capacity;
    }
    memcpy(
        bucket->indices + bucket->index_count,
        indices,
        (size_t)index_count * sizeof(*indices));
    bucket->index_count += index_count;
}

static void
es3_queue_array_range(
    struct ES3ZBufferWorld* world,
    uint32_t binding,
    uint32_t first,
    uint32_t count,
    bool cutout)
{
    struct ES3ArrayRange* range;
    assert(world);
    if( count == 0u )
        return;
    if( world->array_range_count >= world->array_range_capacity )
    {
        uint32_t capacity =
            world->array_range_capacity ? world->array_range_capacity * 2u : 1024u;
        struct ES3ArrayRange* grown = (struct ES3ArrayRange*)ToriMem_Realloc(ToriMem_Renderer(),
            world->array_ranges, (size_t)capacity * sizeof(*grown));
        assert(grown);
        world->array_ranges = grown;
        world->array_range_capacity = capacity;
    }
    range = &world->array_ranges[world->array_range_count++];
    range->binding = binding;
    range->first = first;
    range->count = count;
    range->cutout = cutout;
}

static int
es3_compare_opaque_bucket(const void* lhs, const void* rhs)
{
    const struct ES3OpaqueBucket* a = (const struct ES3OpaqueBucket*)lhs;
    const struct ES3OpaqueBucket* b = (const struct ES3OpaqueBucket*)rhs;
    if( a->binding != b->binding )
        return a->binding < b->binding ? -1 : 1;
    if( a->cutout != b->cutout )
        return a->cutout ? 1 : -1;
    return 0;
}

/*
 * The array ranges' draw order: plain program before cutout, then binding,
 * then first vertex, so contiguous poses in one buffer become one draw. Sorted
 * as an order (core/trspk_order_sort.h) and never by moving the ranges: this
 * key in 37 bits above the range's index in 27 -- the program in one, the
 * binding in 11 (the zones' bindings took it past 8: ES3_ZONE_BINDING), the
 * first vertex in 25 (no buffer holds 2^25 vertices: a zone at most a few
 * hundred thousand, an arena 2^18, a page 2^16, a frame's stream far under).
 */
#define ES3_ARRAY_ORDER_INDEX_BITS 27u
#define ES3_ARRAY_ORDER_KEY_BITS 37u
_Static_assert(ES3_BINDING_COUNT <= (1u << 11), "a binding fits the order key's 11 bits");

static uint64_t
es3_array_order_key(const struct ES3ArrayRange* range)
{
    assert(range);
    assert(range->binding < ES3_BINDING_COUNT);
    assert(range->first < (1u << 25));
    return ((uint64_t)(range->cutout ? 1u : 0u) << 36) | ((uint64_t)range->binding << 25) |
        (uint64_t)range->first;
}

static int
es3_compare_alpha_submission(const void* lhs, const void* rhs)
{
    const struct ES3AlphaSubmission* a = (const struct ES3AlphaSubmission*)lhs;
    const struct ES3AlphaSubmission* b = (const struct ES3AlphaSubmission*)rhs;
    /* Back to front: larger depth first; ties keep submission order. */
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
es3_push_alpha_submissions(struct TRSPK_Renderer_ES3* renderer, struct ES3ZBufferWorld* world)
{
    uint32_t submission_index;
    assert(renderer);
    assert(world);
    if( world->alpha_submission_count == 0u )
        return;
    qsort(
        world->alpha_submissions,
        world->alpha_submission_count,
        sizeof(world->alpha_submissions[0]),
        es3_compare_alpha_submission);
    for( submission_index = 0u; submission_index < world->alpha_submission_count;
         submission_index++ )
    {
        const struct ES3AlphaSubmission* submission =
            &world->alpha_submissions[submission_index];
        es3_sequence_push_indexed(
            renderer,
            submission->binding,
            submission->vertex_min,
            submission->vertex_max,
            true,
            true,
            world->alpha_indices + submission->index_offset,
            submission->index_count);
    }
}

/* --- lifetime ----------------------------------------------------------------- */

bool
es3_zbuffer_create(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world;
    assert(renderer);
    world = (struct ES3ZBufferWorld*)ToriMem_Calloc(ToriMem_Renderer(), 1u, sizeof(struct ES3ZBufferWorld));
    assert(world);
    renderer->zbuffer = world;
    return true;
}

void
es3_zbuffer_destroy(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world;
    uint32_t bucket_index;
    if( !renderer || !renderer->zbuffer )
        return;
    world = renderer->zbuffer;
    es3_material_table_free(&world->materials);
    es3_material_table_free(&world->batch_materials);
    es3_material_table_free(&world->stage_materials);
    es3_material_pose_clear(&world->dynamic_material);
    ToriMem_Free(ToriMem_Renderer(), world->alpha_indices);
    ToriMem_Free(ToriMem_Renderer(), world->alpha_submissions);
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_capacity; bucket_index++ )
        ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets[bucket_index].indices);
    ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets);
    ToriMem_Free(ToriMem_Renderer(), world->cutout_scratch);
    ToriMem_Free(ToriMem_Renderer(), world->array_ranges);
    trspk_order_buffer_free(&world->array_order);
    trspk_pose_pool_free(&world->pose_pool);
    ToriMem_Free(ToriMem_Renderer(), world);
    renderer->zbuffer = NULL;
}

void
es3_zbuffer_report_memory(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    uint64_t bucket_bytes = 0u;
    uint64_t material_bytes;
    uint64_t batch_material_bytes;
    uint32_t bucket_index;
    if( !world )
        return;
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_capacity; bucket_index++ )
        bucket_bytes += sizeof(world->opaque_buckets[bucket_index]) +
            (uint64_t)world->opaque_buckets[bucket_index].index_capacity * sizeof(uint32_t);
    material_bytes = es3_material_table_bytes(&world->materials);
    batch_material_bytes = es3_material_table_bytes(&world->batch_materials) +
                           es3_material_table_bytes(&world->stage_materials);
    /* TORIRS_LOG compiles out of a release build; computed regardless so the
     * function producing the figure is not dead code there. */
    (void)material_bytes;
    (void)batch_material_bytes;
    TORIRS_LOG("es3_mem: zb_materials          %10.2f MB\n"
               "es3_mem: zb_batch_materials    %10.2f MB\n"
               "es3_mem: zb_alpha_arena        %10.2f MB\n"
               "es3_mem: zb_opaque_buckets     %10.2f MB\n"
               "es3_mem: zb_array_ranges       %10.2f MB\n",
        (double)material_bytes / 1048576.0,
        (double)batch_material_bytes / 1048576.0,
        ((double)world->alpha_index_capacity * sizeof(uint32_t) +
            (double)world->alpha_submission_capacity * sizeof(struct ES3AlphaSubmission)) /
            1048576.0,
        (double)bucket_bytes / 1048576.0,
        ((double)world->array_range_capacity * sizeof(struct ES3ArrayRange) +
            (double)world->array_order.capacity * 2.0 * sizeof(uint64_t)) /
            1048576.0);
}

/*
 * Free the per-pass queues, empty: called from the pass reset after a world
 * swap and every ES3_QUEUE_TRIM_RESETS passes (a rebuild that is not staged
 * swaps nothing). They only ever grew -- a bucket slot keeps the largest index
 * array any bucket in its place ever needed, and the slots are reused by
 * position, so the sum crept up with every scene (zbuffer bucket indices 0.8
 * -> 3.0 MB over 40 rebuilds, logs/taskq/heap512) -- and are regrown by this
 * frame's doubling reallocs to what the scene in view asks for.
 */
static void
es3_zbuffer_trim_queues(struct ES3ZBufferWorld* world)
{
    uint32_t bucket_index;
    assert(world);
    assert(world->opaque_bucket_count == 0u);
    assert(world->alpha_index_count == 0u);
    assert(world->array_range_count == 0u);
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_capacity; bucket_index++ )
    {
        ToriMem_Free(ToriMem_Renderer(), world->opaque_buckets[bucket_index].indices);
        world->opaque_buckets[bucket_index].indices = NULL;
        world->opaque_buckets[bucket_index].index_capacity = 0u;
    }
    ToriMem_Free(ToriMem_Renderer(), world->alpha_indices);
    world->alpha_indices = NULL;
    world->alpha_index_capacity = 0u;
    ToriMem_Free(ToriMem_Renderer(), world->alpha_submissions);
    world->alpha_submissions = NULL;
    world->alpha_submission_capacity = 0u;
    ToriMem_Free(ToriMem_Renderer(), world->cutout_scratch);
    world->cutout_scratch = NULL;
    world->cutout_scratch_capacity = 0u;
    ToriMem_Free(ToriMem_Renderer(), world->array_ranges);
    world->array_ranges = NULL;
    world->array_range_capacity = 0u;
    trspk_order_buffer_free(&world->array_order);
}

void
es3_zbuffer_reset_pass(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    uint32_t bucket_index;
    assert(world);
    world->alpha_index_count = 0u;
    world->alpha_submission_count = 0u;
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_count; bucket_index++ )
        world->opaque_buckets[bucket_index].index_count = 0u;
    world->opaque_bucket_count = 0u;
    world->array_range_count = 0u;
    world->array_draw_count = 0u;
    if( world->trim_pending || ++world->passes_since_trim >= ES3_QUEUE_TRIM_RESETS )
    {
        world->trim_pending = false;
        world->passes_since_trim = 0u;
        es3_zbuffer_trim_queues(world);
    }
}

/* --- the pass ------------------------------------------------------------------ */

void
es3_zbuffer_begin_pass(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    es3_zbuffer_reset_pass(renderer);
    trspk_pose_pool_tick(&es3_zbuffer_state(renderer)->pose_pool);
    /*
     * Once per world pass, scissored to the world viewport so the UI drawn
     * around it is untouched. The depth mask is forced on for the clear:
     * glClear obeys it, and a clear issued while the mask happens to be false
     * silently does nothing -- which leaves last frame's depth to reject this
     * frame's geometry, and looks like random missing models.
     */
    es3_set_scissor(renderer, &renderer->world_viewport);
    es3_set_depth(renderer, true, true);
    glClear(GL_DEPTH_BUFFER_BIT);
    es3_set_scissor(renderer, NULL);
}

void
es3_zbuffer_setup_projection(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    float near_z;
    float far_z = ES3_WORLD_FAR;
    float range;

    assert(renderer);
    assert(command);
    /*
     * Give the matrix a real depth row. The painter projection leaves clip.z
     * constant because nothing reads it; under a depth buffer that would put
     * every fragment at the same depth. GL's clip volume is z in [-w, w], so
     * this is the GL mapping rather than a copy of the D3D one.
     */
    near_z = (float)command->camera.near_plane_z;
    if( near_z < 1.0f )
        near_z = ES3_WORLD_NEAR;
    if( far_z <= near_z )
        far_z = near_z + 1.0f;
    range = far_z - near_z;
    renderer->projection[10] = (far_z + near_z) / range;
    renderer->projection[11] = 1.0f;
    renderer->projection[14] = -(2.0f * far_z * near_z) / range;
    renderer->projection[15] = 0.0f;
}

/* Which way round the GPU culls. GL_CCW front + cull GL_BACK is the GL
 * spelling of D3DCULL_CW, the handedness measured on the D3D9 lane.
 * TORIRS_ES3_CULL overrides it -- `ccw`, `cw`, or `none` to draw both
 * sides, which is the useful one when a model looks inside out. */
static int
es3_zbuffer_cull_mode(void)
{
    static int mode = -1;
    if( mode < 0 )
    {
        const char* value = getenv("TORIRS_ES3_CULL");
        if( value && (value[0] == 'n' || value[0] == 'N') )
            mode = 0;
        else if( value && (value[0] == 'c' || value[0] == 'C') && (value[1] == 'w' || value[1] == 'W') )
            mode = 2;
        else
            mode = 1;
    }
    return mode;
}

void
es3_zbuffer_apply_world_states(struct TRSPK_Renderer_ES3* renderer)
{
    int mode = es3_zbuffer_cull_mode();
    assert(renderer);
    /* LEQUAL, not LESS: coplanar geometry submitted twice (a decor plane on
     * its floor tile) must keep the later one, which is what painter order did
     * and what the content is authored against. */
    es3_set_depth(renderer, true, true);
    glDepthFunc(GL_LEQUAL);
    if( mode == 0 )
        es3_set_cull(renderer, false);
    else
    {
        glFrontFace(mode == 1 ? GL_CCW : GL_CW);
        glCullFace(GL_BACK);
        es3_set_cull(renderer, true);
    }
}

void
es3_zbuffer_apply_pass_states(struct TRSPK_Renderer_ES3* renderer, bool blended_pass)
{
    assert(renderer);
    /* The blended chain is already sorted back-to-front, so it blends against
     * the opaque result without contributing depth of its own. */
    es3_set_depth(renderer, true, !blended_pass);
    es3_set_blend(renderer, blended_pass);
}

void
es3_zbuffer_flush_opaque(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    uint32_t bucket_index;
    uint32_t range_index;
    uint32_t write_index = 0u;
    assert(world);

    /* Array ranges first: sorted so that contiguous poses in one buffer
     * become one draw, and so the plain program runs before the cutout one.
     * They are the bulk of the static world. */
    if( world->array_range_count > 0u )
    {
        const uint64_t* order;
        struct ES3ArrayRange run;
        assert(world->array_range_count <= (1u << ES3_ARRAY_ORDER_INDEX_BITS));
        trspk_order_buffer_reserve(&world->array_order, world->array_range_count);
        for( range_index = 0u; range_index < world->array_range_count; range_index++ )
            world->array_order.words[range_index] = trspk_order_word(
                es3_array_order_key(&world->array_ranges[range_index]),
                range_index,
                ES3_ARRAY_ORDER_INDEX_BITS);
        order = trspk_order_sort(&world->array_order, world->array_range_count,
            ES3_ARRAY_ORDER_INDEX_BITS, ES3_ARRAY_ORDER_KEY_BITS);
        run = world->array_ranges[trspk_order_index(order[0], ES3_ARRAY_ORDER_INDEX_BITS)];
        for( range_index = 1u; range_index <= world->array_range_count; range_index++ )
        {
            const struct ES3ArrayRange* current =
                range_index < world->array_range_count
                    ? &world->array_ranges[trspk_order_index(
                          order[range_index], ES3_ARRAY_ORDER_INDEX_BITS)]
                    : NULL;
            if( current && current->binding == run.binding && current->cutout == run.cutout &&
                run.first + run.count == current->first )
            {
                run.count += current->count;
                continue;
            }
            es3_sequence_push_array(
                renderer, run.binding, run.first, run.count, run.cutout, false);
            write_index++;
            if( current )
                run = *current;
        }
        world->array_draw_count = write_index;
        world->array_range_count = 0u;
    }

    /* Then the index buckets, in binding order so consecutive items stay on
     * one buffer binding. */
    if( world->opaque_bucket_count > 1u )
        qsort(
            world->opaque_buckets,
            world->opaque_bucket_count,
            sizeof(world->opaque_buckets[0]),
            es3_compare_opaque_bucket);
    for( bucket_index = 0u; bucket_index < world->opaque_bucket_count; bucket_index++ )
    {
        struct ES3OpaqueBucket* bucket = &world->opaque_buckets[bucket_index];
        if( bucket->index_count == 0u )
            continue;
        es3_sequence_push_indexed(
            renderer,
            bucket->binding,
            bucket->vertex_min,
            bucket->vertex_max,
            bucket->cutout,
            false,
            bucket->indices,
            bucket->index_count);
        bucket->index_count = 0u;
    }
    world->opaque_bucket_count = 0u;
}

void
es3_zbuffer_end_pass(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    es3_push_alpha_submissions(renderer, world);
}

static void
es3_zbuffer_reserve_cutout_scratch(struct ES3ZBufferWorld* world, uint32_t needed)
{
    uint32_t* grown;
    uint32_t capacity;
    if( needed <= world->cutout_scratch_capacity )
        return;
    capacity = world->cutout_scratch_capacity ? world->cutout_scratch_capacity : 256u;
    while( capacity < needed )
        capacity *= 2u;
    grown = (uint32_t*)ToriMem_Realloc(ToriMem_Renderer(), world->cutout_scratch, (size_t)capacity * sizeof(*grown));
    assert(grown);
    world->cutout_scratch = grown;
    world->cutout_scratch_capacity = capacity;
}

const struct ES3MaterialPose*
es3_zbuffer_material(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct ES3ModelPlacement* placement)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    const struct ES3MaterialPose* material = NULL;

    assert(command);
    assert(placement);
    assert(world);
    if( placement->dynamic )
    {
        if( es3_material_pose_set(&world->dynamic_material, renderer, command->model) )
            material = &world->dynamic_material;
    }
    else
        material = es3_material_table_get(
            placement->binding >= ES3_WORLD_BINDING ? &world->batch_materials
                                                            : &world->materials,
            command->element_id,
            placement->anim_index,
            placement->pose_id);
    if( !material &&
        es3_material_pose_set(&world->dynamic_material, renderer, command->model) )
        material = &world->dynamic_material;
    if( !material || material->face_count != (uint32_t)placement->face_count )
        return NULL;
    return material;
}

/* A Post-TFA record's opaque and cutout projector faces, from the arena's
 * projector stream, in face order. The scratch the common faces used is free
 * again: their indices were copied into their buckets. */
static void
es3_queue_opaque_projector(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ZBufferWorld* world,
    const struct ES3MaterialPose* material)
{
    uint32_t opaque_written = 0u;
    uint32_t cutout_written = 0u;
    uint32_t const last = material->projector_first + material->projector_faces * 3u - 1u;
    for( uint32_t face = 0u; face < material->face_count; face++ )
    {
        uint8_t const pass = material->face_passes[face];
        uint32_t base;
        uint32_t* destination;
        uint32_t* written;
        if( material->projector_rank[face] == ES3_PROJECTOR_RANK_NONE )
            continue;
        if( pass == ES3_WORLD_FACE_OPAQUE )
        {
            destination = renderer->model_indices;
            written = &opaque_written;
        }
        else if( pass == ES3_WORLD_FACE_CUTOUT )
        {
            destination = world->cutout_scratch;
            written = &cutout_written;
        }
        else
            continue;
        base = material->projector_first + 3u * (uint32_t)material->projector_rank[face];
        destination[(*written)++] = base;
        destination[(*written)++] = base + 1u;
        destination[(*written)++] = base + 2u;
    }
    if( opaque_written > 0u )
        es3_queue_opaque_indices(world, material->projector_binding, material->projector_first, last, false,
            renderer->model_indices, opaque_written);
    if( cutout_written > 0u )
        es3_queue_opaque_indices(world, material->projector_binding, material->projector_first, last, true,
            world->cutout_scratch, cutout_written);
}

void
es3_zbuffer_queue_opaque(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3ModelPlacement* placement,
    const struct ES3MaterialPose* material)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    /* Indices are absolute in the binding's buffer: there is no page to be
     * local to, and no 65,535 ceiling to refuse a face over. */
    const uint32_t vertex_base = placement->absolute_base;
    uint32_t opaque_written = 0u;
    uint32_t cutout_written = 0u;
    int face_index;

    assert(placement);
    assert(material);
    assert(world);
    /*
     * The common case, and the whole point of this path: every face is opaque
     * or cutout, the pose's triangles are contiguous in its buffer, and the
     * depth buffer takes care of order. No index is written at all.
     */
    if( material->uniform )
    {
        es3_queue_array_range(
            world,
            placement->binding,
            placement->absolute_base,
            (uint32_t)placement->face_count * 3u,
            material->cutout_count > 0u);
        /* A Post-TFA record's projector faces (their triplets above are
         * degenerate): one more range, in the arena's projector stream. */
        if( material->projector_faces > 0u )
            es3_queue_array_range(
                world,
                material->projector_binding,
                material->projector_first,
                material->projector_faces * 3u,
                material->cutout_count > 0u);
        return;
    }

    /* Opaque and binary-cutout faces are depth-order independent, so they go
     * out in natural face order, split by which program they need. No winding
     * test: this lane has a depth buffer, and a back face loses the depth test
     * to the front face in front of it. */
    es3_zbuffer_reserve_cutout_scratch(world, (uint32_t)placement->face_count * 3u);
    for( face_index = 0; face_index < placement->face_count; face_index++ )
    {
        uint32_t face = (uint32_t)face_index;
        uint8_t pass = material->face_passes[face];
        uint32_t base;
        uint32_t* destination;
        uint32_t* written;
        if( pass == ES3_WORLD_FACE_OPAQUE )
        {
            destination = renderer->model_indices;
            written = &opaque_written;
        }
        else if( pass == ES3_WORLD_FACE_CUTOUT )
        {
            destination = world->cutout_scratch;
            written = &cutout_written;
        }
        else
            continue;
        if( face > (UINT32_MAX - vertex_base - 2u) / 3u )
            continue;
        /* A projector face is drawn from its own stream, below. */
        if( material->projector_rank && material->projector_rank[face] != ES3_PROJECTOR_RANK_NONE )
            continue;
        base = vertex_base + face * 3u;
        destination[(*written)++] = base;
        destination[(*written)++] = base + 1u;
        destination[(*written)++] = base + 2u;
    }
    if( opaque_written > 0u )
        es3_queue_opaque_indices(
            world,
            placement->binding,
            vertex_base,
            vertex_base + (uint32_t)placement->face_count * 3u - 1u,
            false,
            renderer->model_indices,
            opaque_written);
    if( cutout_written > 0u )
        es3_queue_opaque_indices(
            world,
            placement->binding,
            vertex_base,
            vertex_base + (uint32_t)placement->face_count * 3u - 1u,
            true,
            world->cutout_scratch,
            cutout_written);
    if( material->projector_faces > 0u )
        es3_queue_opaque_projector(renderer, world, material);
}

void
es3_zbuffer_emit_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    const struct ES3ModelPlacement* placement)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    const struct ES3MaterialPose* material;
    const uint32_t vertex_base = placement->absolute_base;
    uint32_t opaque_written;
    int sorted_face_count;
    const int* face_order;
    int projected_depth;
    int face_index;

    assert(command);
    assert(placement);
    assert(world);
    material = es3_zbuffer_material(renderer, command, placement);
    if( !material )
        return;
    es3_zbuffer_queue_opaque(renderer, placement, material);

    /* Only models with true blended faces pay the legacy depth/priority sort.
     * Filter the sorted result so opaque faces never enter the blend pass. */
    if( material->blended_count == 0u )
        return;
    if( placement->face_order )
    {
        /* Sorted already, by whoever ran the stage. */
        sorted_face_count = placement->sorted_face_count;
        face_order = placement->face_order;
        projected_depth = placement->projected_depth;
    }
    else
    {
        if( !placement->projected_in_scene )
        {
            /* Not projected yet: es3z_draw_model projects a model only for a
             * pick under the cursor, or a stage source classified it as
             * having no blended face and the material table disagrees. The
             * scene's bench holds some other model's projection either way,
             * so project here before sorting. The stage case is counted: its
             * two tests are meant to agree, and that should stay at zero. */
            struct ToriDraw_Position position = command->position;
            if( placement->staged )
                renderer->stage_reprojected_models++;
            if( ToriDraw_RenderModel1ProjectWithTable(
                    command->model,
                    renderer->scene,
                    &position,
                    &renderer->current_3d.view_port,
                    &renderer->current_3d.camera,
                    renderer->kernel) != TORIDRAW_CULL_VISIBLE )
                return;
        }
        sorted_face_count = ToriDraw_RenderModel2SortFacesWithTable(
            command->model, renderer->scene, renderer->kernel);
        face_order = ToriDraw_FaceOrder(renderer->scene);
        projected_depth = renderer->scene->projected_vertex.z;
    }
    if( sorted_face_count <= 0 )
        return;
    opaque_written = 0u;
    for( face_index = 0; face_index < sorted_face_count; face_index++ )
    {
        uint32_t face;
        uint32_t base;
        if( face_order[face_index] < 0 )
            continue;
        face = (uint32_t)face_order[face_index];
        if( face >= material->face_count ||
            material->face_passes[face] != ES3_WORLD_FACE_BLENDED ||
            face > (UINT32_MAX - vertex_base - 2u) / 3u )
            continue;
        base = vertex_base + face * 3u;
        renderer->model_indices[opaque_written++] = base;
        renderer->model_indices[opaque_written++] = base + 1u;
        renderer->model_indices[opaque_written++] = base + 2u;
    }
    es3_queue_alpha_submission(
        world,
        placement->binding,
        vertex_base,
        vertex_base + (uint32_t)placement->face_count * 3u - 1u,
        projected_depth,
        renderer->model_indices,
        opaque_written);
}

/* --- retained-geometry notifications ------------------------------------------ */

void
es3_zbuffer_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    (void)es3_material_table_set(
        &world->materials, renderer, element_id, anim_index, pose_id, handle);
}

void
es3_zbuffer_element_dropped(struct TRSPK_Renderer_ES3* renderer, int element_id)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    es3_material_table_remove_element(&world->materials, element_id);
}

void
es3_zbuffer_track_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    es3_material_table_remove_track(&world->materials, element_id, anim_index);
}

/* The material table of `slot`: the drawn build's or the stage's. */
static struct ES3MaterialTable*
es3_zbuffer_slot_materials(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ZBufferWorld* world,
    const struct TRSPK_WorldSlot* slot)
{
    assert(slot == &renderer->build.world || slot == &renderer->build.stage);
    return slot == &renderer->build.stage ? &world->stage_materials : &world->batch_materials;
}

void
es3_zbuffer_batch_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    (void)es3_material_table_set(
        es3_zbuffer_slot_materials(renderer, world, slot), renderer, element_id, anim_index,
        pose_id, handle);
}

void
es3_zbuffer_batch_pose_projector_run(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_slot,
    uint32_t* out_faces)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    const struct ES3MaterialPose* pose;
    assert(world);
    assert(out_slot);
    assert(out_faces);
    *out_slot = UINT32_MAX;
    *out_faces = 0u;
    pose = es3_material_table_get(es3_zbuffer_slot_materials(renderer, world, slot), element_id, anim_index, pose_id);
    if( !pose || pose->projector_faces == 0u )
        return;
    *out_slot = (pose->projector_binding - ES3_WORLD_PROJECTOR_BINDING) * trspk_bake_arena_vertices(&renderer->bake) +
                pose->projector_first * TRSPK_ES3_OS241_PROJECTOR_SLOTS;
    *out_faces = pose->projector_faces;
}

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
    uint16_t* rank)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    struct ES3MaterialPose* pose;
    assert(world);
    pose = (struct ES3MaterialPose*)es3_material_table_get(
        es3_zbuffer_slot_materials(renderer, world, slot), element_id, anim_index, pose_id);
    if( count == 0u )
    {
        assert(!rank);
        return;
    }
    assert(rank);
    assert(es3_binding_is_world_projector(binding));
    /* The record was just classified (es3_zbuffer_batch_pose_baked); a pose the
     * table refused (no faces) has no projector faces either. */
    assert(pose);
    assert(!pose->projector_rank);
    pose->projector_faces = count;
    pose->projector_binding = binding;
    pose->projector_first = first;
    pose->projector_rank = rank;
}

void
es3_zbuffer_batch_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    const struct TRSPK_WorldSlot* slot)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    struct ES3MaterialTable* table;
    uint32_t entry_count;
    uint32_t entry_index;
    assert(world);
    assert(slot);
    assert(slot->batch);
    table = es3_zbuffer_slot_materials(renderer, world, slot);
    entry_count = trspk_batch32_entry_count(slot->batch);
    for( entry_index = 0u; entry_index < entry_count; entry_index++ )
        es3_material_table_remove_element(
            table, trspk_batch32_get_entry(slot->batch, entry_index)->element_id);
}

void
es3_zbuffer_batch_swapped(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    struct ES3MaterialTable table;
    assert(world);
    table = world->batch_materials;
    world->batch_materials = world->stage_materials;
    world->stage_materials = table;
    world->trim_pending = true;
}

/* The depth path's record bake: the pose is classified into its build's
 * material table as it is baked, as BATCH3D_*_ADD classified it on arrival
 * before the bake was deferred. */
void
es3_zbuffer_world_record_bake(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct TRSPK_WorldRecord const* baking = &slot->records[record];
    es3_world_record_bake_os1(renderer, slot, record);
    es3_zbuffer_batch_pose_baked(
        renderer, slot, baking->element_id, baking->anim_index, baking->pose_id, baking->model);
}

/* ---- the zoned world (core/trspk_zone.h) --------------------------------------
 *
 * A zone's records are classified as they are baked, into the build table
 * (batch_materials: a zone's binding is a world binding, es3_zbuffer_material),
 * keyed by element as a build's are: two live elements never share an index,
 * the scene allocating the next scene's elements beside the drawn one's. A
 * zone that goes takes its records' classes with it, but for an index another
 * zone holds too (a removed element's hidden record, its index reused). */

void
es3_zbuffer_zone_pose_baked(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle handle)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    assert(world);
    (void)es3_material_table_set(&world->batch_materials, renderer, element_id, anim_index, pose_id, handle);
}

void
es3_zbuffer_zone_pose_projector(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t count,
    uint32_t binding,
    uint32_t first,
    uint16_t* rank)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    struct ES3MaterialPose* pose;
    assert(world);
    if( count == 0u )
    {
        assert(!rank);
        return;
    }
    assert(rank);
    assert(es3_binding_is_zone_projector(binding));
    pose = (struct ES3MaterialPose*)es3_material_table_get(&world->batch_materials, element_id, anim_index, pose_id);
    /* Just classified (es3_zbuffer_zone_pose_baked). */
    assert(pose);
    assert(!pose->projector_rank);
    pose->projector_faces = count;
    pose->projector_binding = binding;
    pose->projector_first = first;
    pose->projector_rank = rank;
}

void
es3_zbuffer_zone_dropped(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone)
{
    struct ES3ZBufferWorld* world = es3_zbuffer_state(renderer);
    struct TRSPK_Zone const* z = trspk_zone_get(renderer->bake.zones, zone);
    assert(world);
    for( uint32_t i = 0u; i < z->record_count; i++ )
    {
        int const element = trspk_zone_record(renderer->bake.zones, z->records[i])->element_id;
        /* A record left hidden by a removed element: its index may be a
         * later scene's element now, whose class is its own zone's. */
        if( !trspk_zone_element_elsewhere(renderer->bake.zones, element, zone) )
            es3_material_table_remove_element(&world->batch_materials, element);
    }
    world->trim_pending = true;
}

/* The depth path's zone record bake: os1, then classified. */
void
es3_zbuffer_zone_record_bake(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_ZoneRecord const* baking = trspk_zone_record(renderer->bake.zones, record);
    es3_zone_record_bake_os1(renderer, zone, record, vbo, triangles, vertex_base);
    es3_zbuffer_zone_pose_baked(renderer, baking->element_id, baking->anim_index, baking->pose_id, baking->model);
}

void
es3z_sequence_issue(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t index_base_bytes)
{
    uint32_t item_index, draw_calls = 0;
    uint32_t skipped = 0u, skipped_binding = 0u, skipped_count = 0u;
    int program_cutout = -1, pass_blended = -1;
    GLuint element_buffer = renderer->index_stream.buffers[renderer->frame_slot];
    es3_world_block_upload(renderer);
    es3_zbuffer_apply_world_states(renderer);

    for( item_index = 0u; item_index < renderer->draw_item_count; item_index++ )
    {
        const struct ES3DrawItem* item = &renderer->draw_items[item_index];
        if( pass_blended != (int)item->blended )
        {
            es3_zbuffer_apply_pass_states(renderer, item->blended != 0u);
            pass_blended = (int)item->blended;
        }
        if( program_cutout != (int)item->cutout )
        {
            es3_use_world_program(renderer, item->cutout != 0u);
            program_cutout = (int)item->cutout;
        }
        if( !es3_bind_stream_os1(renderer, item->binding) )
        {
            /*
             * The binding has no GPU buffer this frame, so every face in this
             * item is simply NOT DRAWN -- silently, until now. That is a model
             * (or a run of them) missing for one frame, which is what a
             * flicker is. @see draw_audit.
             */
            if( skipped == 0u )
            {
                skipped_binding = item->binding;
                skipped_count = item->count;
            }
            skipped++;
            renderer->census.bind_fail++;
            continue;
        }
        if( item->indexed )
        {
            /*
             * The attachment is this VAO's, so it survives every switch away
             * and back: one glBindBuffer per binding per frame, not one per
             * draw item. es3_bind_vao must NOT clear this -- that is what made
             * it a per-item cost. @see TRSPK_Renderer_ES3::vao_element_buffer.
             */
            if( renderer->vao_element_buffer[item->binding] != element_buffer )
            {
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, element_buffer);
                renderer->vao_element_buffer[item->binding] = element_buffer;
            }
            glDrawRangeElements(
                GL_TRIANGLES,
                item->index_min,
                item->index_max,
                (GLsizei)item->count,
                GL_UNSIGNED_INT,
                (const void*)(uintptr_t)(index_base_bytes +
                                         (size_t)item->first * sizeof(uint32_t)));
        }
        else
            glDrawArrays(GL_TRIANGLES, (GLint)item->first, (GLsizei)item->count);
        draw_calls++;
        es3_census_draw(renderer, item->binding);
    }
    if( renderer->draw_audit )
    {
        GLenum audit_error = glGetError();
        if( skipped != 0u || audit_error != GL_NO_ERROR )
            TORIRS_ERR(
                "%s: draw audit -- items %u, drawn %u, SKIPPED %u (first binding %u, %u "
                "indices), glGetError 0x%x | group0 gpu %u cpu_verts %u dirty %d cap %u | "
                "group1 gpu %u | world_vbo %u\n",
                es3_log_name(),
                (unsigned)renderer->draw_item_count,
                (unsigned)draw_calls,
                (unsigned)skipped,
                (unsigned)skipped_binding,
                (unsigned)skipped_count,
                (unsigned)audit_error,
                (unsigned)trspk_bake_page_buffer(&renderer->bake, 0u),
                (unsigned)(renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu
                               ? renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu->vertex_count
                               : 0u),
                renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu
                    ? (int)trspk_vbo_is_dirty(renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu)
                    : -1,
                (unsigned)(renderer->bake.pool.page_count * TRSPK_PAGE_VERTICES),
                (unsigned)renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu,
                (unsigned)trspk_bake_arena_buffer(&renderer->bake, TRSPK_BAKE_SIDE_WORLD, 0u));
    }
}

void
es3z_sequence_draw(struct TRSPK_Renderer_ES3* renderer)
{
    uint32_t index_base_bytes = 0u;

    assert(renderer);
    if( renderer->draw_item_count == 0u )
        return;
    if( renderer->ibo_staging_count > 0u )
    {
        uint32_t bytes = renderer->ibo_staging_count * (uint32_t)sizeof(uint32_t);
        /* The element binding belongs to whichever VAO is bound, so the
         * upload is made against the default one; es3z_sequence_issue
         * attaches the finished buffer to each VAO it draws from. */
        es3_bind_vao(renderer, 0u);
        index_base_bytes = es3_stream_set_append(
            &renderer->index_stream,
            renderer->frame_slot,
            GL_ELEMENT_ARRAY_BUFFER,
            ES3_INDEX_STREAM_INIT_BYTES,
            renderer->ibo_staging,
            bytes,
            false);
        renderer->ibo = renderer->index_stream.buffers[renderer->frame_slot];
    }

    es3z_sequence_issue(renderer, index_base_bytes);
}

void
es3z_begin_3d(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    const struct ToriDraw_ViewPort* viewport;
    int pass_w;
    int pass_h;
    int logical_x;
    int logical_y;
    int left;
    int top;
    int right;
    int bottom;
    uint32_t group;

    assert(renderer);
    assert(command);
    if( !renderer->gl_context )
        return;
    es3_sequence_reset(renderer);
    renderer->current_3d = *command;
#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
    g_chain_pass++;
#endif
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    ToriDraw_AnimCaptureBeginPass();
#endif
    renderer->has_3d = true;
    renderer->in3d = true;
    renderer->census.passes_3d++;
    /* Publish the prepared camera block: the prepared projection kernels are
     * gated on this pointer being the one the projection is called with. */
    if( renderer->scene )
        ToriDraw_ScenePrepareProjectionCamera(renderer->scene, &renderer->current_3d.camera);
    /* Every scene event of the frame has been dispatched by now (the frame
     * drains them before its first non-event command): a stage source may
     * start reading and posing models. */
    if( renderer->model_stage_source && renderer->model_stage_source->begin_3d )
        renderer->model_stage_source->begin_3d(renderer->model_stage_source->user, command);

    viewport = &renderer->current_3d.view_port;
    pass_w = viewport->width > 0 ? viewport->width : renderer->width;
    pass_h = viewport->height > 0 ? viewport->height : renderer->height;
    logical_x = viewport->x_center - pass_w / 2;
    logical_y = viewport->y_center - pass_h / 2;
    left = renderer->letterbox_x +
           (int)((int64_t)logical_x * renderer->letterbox_width / renderer->width);
    top = renderer->letterbox_top +
          (int)((int64_t)logical_y * renderer->letterbox_height / renderer->height);
    right = renderer->letterbox_x +
            (int)((int64_t)(logical_x + pass_w) * renderer->letterbox_width / renderer->width);
    bottom = renderer->letterbox_top +
             (int)((int64_t)(logical_y + pass_h) * renderer->letterbox_height / renderer->height);
    if( right <= left )
        right = left + 1;
    if( bottom <= top )
        bottom = top + 1;
    renderer->world_viewport.x = left;
    renderer->world_viewport.y = renderer->target_height - bottom;
    renderer->world_viewport.width = right - left;
    renderer->world_viewport.height = bottom - top;
    glViewport(
        renderer->world_viewport.x,
        renderer->world_viewport.y,
        renderer->world_viewport.width,
        renderer->world_viewport.height);
    es3_zbuffer_begin_pass(renderer);

    trspk_compute_pass_matrices(
        renderer->view,
        renderer->projection,
        (float)command->camera_position.x,
        (float)command->camera_position.y,
        (float)command->camera_position.z,
        ToriDraw_AngleToRadians(command->camera.pitch),
        ToriDraw_AngleToRadians(command->camera.yaw),
        pass_w,
        pass_h,
        (int)command->camera.projection_mode,
        command->camera.projection_scale,
        command->camera.fov_rpi2048,
        command->camera.parallel_zoom16);
    es3_zbuffer_setup_projection(renderer, command);
    es3_mat4_multiply(renderer->projection, renderer->view, renderer->model_view_projection);

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( renderer->groups[group].reset_each_frame )
            es3_reset_group(&renderer->groups[group]);
}

/*
 * A dynamic model into this frame's arena: from the pose pool when the same
 * model in the same pose at the same place was baked recently
 * (render/trspk_pose_pool.h), baked otherwise. A stage source poses on its own
 * view of the scene, so the element's recorded pose need not be the one the
 * bake reads: no pool there.
 */
uint32_t
es3_zbuffer_dynamic_reuse(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    struct TRSPK_PoseKey* key,
    bool* keyed)
{
    struct TRSPK_PosePool* pool = &es3_zbuffer_state(renderer)->pose_pool;
    assert(key);
    assert(keyed);
    *keyed = !renderer->model_stage_source && trspk_pose_key_for_command(renderer->scene, command, key);
    if( !*keyed || pose_id > (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return UINT32_MAX;
    return trspk_pose_pool_place(pool, key, group->arena, group->vbo_cpu, &group->triangles,
        command->element_id, pose_id * TRSPK_POSE_TRACK_COUNT + anim_index);
}

void
es3_zbuffer_dynamic_keep(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    const struct TRSPK_PoseKey* key,
    bool keyed,
    uint32_t vertex_base)
{
    if( !keyed || vertex_base == UINT32_MAX )
        return;
    trspk_pose_pool_store(&es3_zbuffer_state(renderer)->pose_pool, key, group->vbo_cpu,
        &group->triangles, vertex_base, (uint32_t)trspk_toridraw_face_count(command->model) * 3u);
}

static uint32_t
es3z_bake_dynamic(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id)
{
    struct TRSPK_PoseKey key;
    bool keyed;
    uint32_t vertex_base =
        es3_zbuffer_dynamic_reuse(renderer, group, command, anim_index, pose_id, &key, &keyed);
    if( vertex_base != UINT32_MAX )
        return vertex_base;
    vertex_base = es3_bake_into_arena_os1(renderer, group, command->element_id, anim_index, pose_id,
        command->model, &command->world_position, false);
    es3_zbuffer_dynamic_keep(renderer, group, command, &key, keyed, vertex_base);
    return vertex_base;
}

bool
es3_zbuffer_place_begin(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    struct ES3ModelPlacement* out)
{
    struct ToriDraw_Position projected_position;
    struct ES3ModelPlacement placement;
    struct ES3ModelStage stage;
    bool staged = false;
    const int* face_order;
    bool projected_in_scene;
    int projected_depth;
    int face_count;
    int sorted_face_count = 0;
    bool dynamic;
    int anim_index;
    int pose_id;

    assert(renderer);
    assert(command);
    assert(out);
    /* The stage source, when one is installed, is asked about EVERY model
     * command before any early return: it hands results out in dispatch
     * order and pairs them with the asks by count. */
    if( renderer->model_stage_source )
        staged =
            renderer->model_stage_source->take(renderer->model_stage_source->user, command, &stage);
    if( !renderer->has_3d || !renderer->scene || command->model.kind == TORIDRAWMK_NONE )
        return false;
#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
    es3_chain_capture(renderer, command);
#endif
    placement.entry_index = UINT32_MAX;
    placement.entry_vertex_count = 0u;
    if( staged )
    {
        /* Pose, cull, projection, pick test and sort were done by the source
         * (the dual-core lane's worker, on its own scratch view of the
         * scene); this thread consumes. The pose the source applied is the
         * one the bakes below read -- its results were published after it. */
        if( stage.cull != TORIDRAW_CULL_VISIBLE )
            return false;
        if( renderer->pick_enabled && command->pickable && command->element_id >= 0 &&
            stage.pick_hit )
            ToriRS_PickHitsAdd(
                &renderer->pick_hits,
                command->element_id,
                command->pick_terrain,
                command->pick_tile_x,
                command->pick_tile_z,
                command->pick_tile_level,
                command->pick_view);
        if( command->pick_only )
            return false;
        face_count = trspk_toridraw_face_count(command->model);
        sorted_face_count = stage.sorted ? stage.sorted_face_count : 0;
        face_order = stage.sorted ? stage.face_order : NULL;
        projected_depth = stage.projected_depth;
        projected_in_scene = false;
    }
    else
    {
        if( !renderer->poses_prepared && command->animation && command->element_id >= 0 )
        {
            es3_apply_animation(renderer, command);
        }
        /*
         * The GPU draws from the baked vertices and tests depth itself, so
         * the software projection is wanted here for two things only: the
         * pick, and a blended model's face sort (which the emit projects for
         * on its own). The cylinder cull decides visibility without
         * projecting a vertex, and says whether the cursor could be on the
         * model at all; only then is it projected, to answer exactly. A box
         * pick's box can be larger than a small model, so it is always
         * projected. Projecting every drawn model was 15% of a WebGL2
         * replay's main thread.
         */
        bool const pick_wanted =
            renderer->pick_enabled && command->pickable && command->element_id >= 0;
        bool cursor_inside = false;
        projected_position = command->position;
        if( ToriDraw_RenderModel1CullPoint(
                command->model,
                renderer->scene,
                &projected_position,
                &renderer->current_3d.view_port,
                &renderer->current_3d.camera,
                renderer->pick_mouse_x,
                renderer->pick_mouse_y,
                pick_wanted && !command->pick_aabb ? &cursor_inside : NULL) !=
            TORIDRAW_CULL_VISIBLE )
            return false;
        face_order = NULL;
        projected_depth = 0;
        projected_in_scene = false;
        if( pick_wanted && (command->pick_aabb || cursor_inside) )
        {
            if( ToriDraw_RenderModel1ProjectWithTable(
                    command->model,
                    renderer->scene,
                    &projected_position,
                    &renderer->current_3d.view_port,
                    &renderer->current_3d.camera,
                    renderer->kernel) != TORIDRAW_CULL_VISIBLE )
                return false;
            projected_depth = renderer->scene->projected_vertex.z;
            projected_in_scene = true;
            if( command->pick_aabb
                    ? ToriDraw_ProjectedModelBoxHitTest(renderer->scene, command->model, &renderer->current_3d.view_port, renderer->pick_mouse_x, renderer->pick_mouse_y)
                : command->pick_terrain ? ToriDraw_ProjectedTileMouseHitTest(
                                              renderer->scene,
                                              command->model,
                                              &renderer->current_3d.view_port,
                                              renderer->pick_mouse_x,
                                              renderer->pick_mouse_y)
                                        : ToriDraw_ProjectedModelMouseHitTest(
                                              renderer->scene,
                                              command->model,
                                              &renderer->current_3d.view_port,
                                              renderer->pick_mouse_x,
                                              renderer->pick_mouse_y) )
                ToriRS_PickHitsAdd(
                    &renderer->pick_hits,
                    command->element_id,
                    command->pick_terrain,
                    command->pick_tile_x,
                    command->pick_tile_z,
                    command->pick_tile_level,
                    command->pick_view);
        }
        if( command->pick_only )
            return false;

        /* The depth path classifies per face during emission and needs no
         * order up front. NULL says so: the emit reads a non-NULL order as
         * already sorted (sorted_face_count of it, zero here), which dropped
         * every blended face -- spotanims on actors, translucent projectiles. */
        face_count = trspk_toridraw_face_count(command->model);
    }
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return false;
    dynamic = command->dynamic || command->element_id < 0;
    anim_index = es3_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    pose_id = command->animation && command->anim_frame >= 0 ? command->anim_frame : 0;
    if( command->animation && command->animation->frame_count > 0 &&
        pose_id >= command->animation->frame_count )
        pose_id = 0;
    placement.binding = TRSPK_VBO_GROUP_STATIC;
    placement.chunk_base = 0u;
    placement.absolute_base = 0u;
    placement.face_count = face_count;
    placement.sorted_face_count = sorted_face_count;
    placement.anim_index = anim_index;
    placement.pose_id = pose_id;
    placement.dynamic = dynamic;
    placement.face_order = face_order;
    placement.projected_in_scene = projected_in_scene;
    placement.staged = staged;
    placement.projected_depth = projected_depth;
    *out = placement;
    return true;
}

int
es3_zbuffer_place_static_world(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    struct ES3ModelPlacement* placement,
    uint32_t* out_vertex_base)
{
    struct ES3StaticPrimary static_placement;
    int static_state;

    assert(placement);
    assert(out_vertex_base);
    /* A zone's record (core/trspk_zone.h): its zone's binding, indices from
     * the zone's buffer, the zone's origin added as it is bound. */
    {
        uint32_t binding;
        uint32_t vertex_base;
        uint32_t vertex_count;
        if( es3_zone_place(renderer, command->element_id, placement->anim_index, placement->pose_id, &binding,
                &vertex_base, &vertex_count) )
        {
            renderer->stat_static_page += 1.0;
            placement->binding = binding;
            placement->entry_index = 0u;
            placement->entry_vertex_count = vertex_count;
            placement->chunk_base = vertex_base;
            placement->absolute_base = vertex_base;
            *out_vertex_base = vertex_base;
            return 1;
        }
    }
    static_state = es3_static_resolve_recorded(
        renderer, command->element_id, placement->anim_index, placement->pose_id, &static_placement);
    if( static_state <= 0 )
        return static_state;
    renderer->stat_static_page += 1.0;
    /* The record's arena is its binding; its indices are arena-relative
     * (core/trspk_bake.h: a record never crosses an arena). The CPU source
     * stays the whole build's. */
    placement->binding = ES3_WORLD_BINDING + trspk_bake_arena_of(&renderer->bake, static_placement.vertex_base);
    placement->entry_index = static_placement.entry_index;
    placement->entry_vertex_count = static_placement.vertex_count;
    placement->chunk_base = static_placement.vertex_base;
    placement->absolute_base = trspk_bake_arena_offset(&renderer->bake, static_placement.vertex_base);
    *out_vertex_base = static_placement.vertex_base;
    return 1;
}

bool
es3_zbuffer_place_end(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelPlacement* placement,
    uint32_t binding,
    uint32_t vertex_base)
{
    assert(placement);
    if( vertex_base == UINT32_MAX )
        return false;
    if( !placement->dynamic && binding < ES3_WORLD_BINDING )
        renderer->stat_static_pose_table += 1.0;
    /*
     * An arena's CPU copy IS its GPU buffer's contents, and so is the world
     * build's, so the two bases are the same number -- the static world
     * placement has already set them.
     *
     * Neither is split against a 64K page. The GLES2 renderer splits both,
     * because that is the only way a U16 index can name a vertex; here an
     * index reaches the whole buffer.
     */
    if( binding == TRSPK_VBO_GROUP_STATIC )
    {
        /* A static-group pose: drawn from its page's buffer, the page marked
         * drawn by this frame (core/trspk_bake.h, POSE PAGES). */
        uint32_t const page = vertex_base >> TRSPK_PAGE_SHIFT;
        trspk_bake_page_drawn(&renderer->bake, page);
        binding = ES3_STATIC_PAGE_BINDING + page;
        placement->absolute_base = vertex_base & (TRSPK_PAGE_VERTICES - 1u);
        placement->chunk_base = vertex_base;
    }
    else if( binding < ES3_WORLD_BINDING )
    {
        placement->chunk_base = vertex_base;
        placement->absolute_base = vertex_base;
    }
    placement->binding = binding;
    /* model_indices is this path's per-model index scratch. */
    return es3_reserve_model_indices(renderer, (uint32_t)placement->face_count * 3u);
}

void
es3_zbuffer_announce_from_draw(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index)
{
    struct ToriRS_RenderCommand_AnimLoad load;
    memset(&load, 0, sizeof(load));
    load.element_id = command->element_id;
    load.anim_index = anim_index;
    load.animation = command->animation;
    load.model = command->model;
    load.world_position = command->world_position;
    es3z_animation_load(renderer, &load);
}

void
es3_zbuffer_model_drop(struct TRSPK_Renderer_ES3* renderer, int element_id)
{
    /* A model replacement invalidates every pose from the old geometry. */
    if( es3_model_unload(renderer, element_id) )
        es3_zbuffer_element_dropped(renderer, element_id);
}

/*
 * The depth renderer's draw: es3_zbuffer_place_begin, the os1 bakes, then
 * es3_zbuffer_place_end. The OSRS renderers do the same with their own bakes.
 */
static bool
es3z_place_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    struct ES3ModelPlacement* placement)
{
    uint32_t const group = placement->dynamic ? TRSPK_VBO_GROUP_DYNAMIC : TRSPK_VBO_GROUP_STATIC;
    int const anim_index = placement->anim_index;
    int const pose_id = placement->pose_id;
    uint32_t binding = group;
    uint32_t vertex_base = UINT32_MAX;
    int world;

    /* A pose the drawn build holds but has not baked yet is asked of the
     * after-frame bake and not drawn this frame. */
    if( !placement->dynamic && trspk_bake_hold(&renderer->bake, command->element_id, anim_index, pose_id) )
        return false;
    if( placement->dynamic )
        vertex_base = es3z_bake_dynamic(renderer, &renderer->groups[group], command, anim_index, pose_id);
    else if( (world = es3_zbuffer_place_static_world(renderer, command, placement, &vertex_base)) != 0 )
    {
        if( world < 0 )
            return false;
        binding = placement->binding;
    }
    else if( !trspk_pose_table_get(
                 &renderer->poses, command->element_id, anim_index, pose_id, &vertex_base) )
    {
        struct ToriDraw_Model* posed = NULL;
        renderer->stat_static_rebake += 1.0;
        /* A pose of an announced track is baked now, on the first draw that
         * asks for it. A live static element without its load event
         * (renderer creation, an event-queue overflow) has its track
         * announced here first, as its ANIM_LOAD would have. */
        if( command->animation &&
            !es3_bake_track_pose_os1(renderer, command, anim_index, pose_id, &vertex_base, &posed) )
        {
            es3_zbuffer_announce_from_draw(renderer, command, anim_index);
            (void)es3_bake_track_pose_os1(renderer, command, anim_index, pose_id, &vertex_base, &posed);
        }
        if( posed )
        {
            struct ToriDraw_ModelHandle handle;
            memset(&handle, 0, sizeof(handle));
            handle.kind = TORIDRAWMK_MODEL;
            handle.u.model.model = posed;
            es3_zbuffer_pose_baked(renderer, command->element_id, anim_index, pose_id, handle);
            ToriDraw_ModelFree(posed);
        }
        else if( !trspk_pose_table_get(
                     &renderer->poses, command->element_id, anim_index, pose_id, &vertex_base) )
        {
            vertex_base = es3_bake_into_arena_os1(renderer, &renderer->groups[group],
                command->element_id, anim_index, pose_id, command->model, &command->world_position,
                true);
            if( vertex_base != UINT32_MAX )
                es3_zbuffer_pose_baked(
                    renderer, command->element_id, anim_index, pose_id, command->model);
        }
    }
    return es3_zbuffer_place_end(renderer, placement, binding, vertex_base);
}

void
es3z_draw_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command)
{
    struct ES3ModelPlacement placement;

    if( es3_zbuffer_place_begin(renderer, command, &placement) &&
        es3z_place_model(renderer, command, &placement) )
        es3_zbuffer_emit_model(renderer, command, &placement);
}

void
es3z_end_3d(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    /* The prepared block describes a camera about to go out of scope;
     * unpublishing it is what stops a later pass reading a stale one. */
    if( renderer->scene )
        ToriDraw_SceneClearProjectionCamera(renderer->scene);
    if( !renderer->has_3d )
        goto done;
    if( !es3_upload_atlas(renderer) )
    {
        renderer->census.atlas_fail++;
        goto done;
    }
    /* The retained world is drawn from the GPU: push what changed, then
     * the opaque and the blended halves of the sequence. */
    es3_zbuffer_flush_opaque(renderer);
    if( !es3_upload_geometry(renderer) )
    {
        renderer->census.upload_fail++;
        goto done;
    }
    es3_zbuffer_end_pass(renderer);
    TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_DRAW, 1u, 0u, es3z_sequence_draw(renderer));

done:
    renderer->has_3d = false;
    renderer->in3d = false;
    es3_sequence_reset(renderer);
    es3_zbuffer_reset_pass(renderer);
    /* The world pass leaves a world-sized viewport and depth state; restore
     * so 2D that follows is neither clipped nor occluded. */
    es3_set_letterbox_viewport(renderer);
    es3_set_depth(renderer, false, false);
    es3_set_cull(renderer, false);
    es3_set_scissor(renderer, NULL);
}

/* ---- the retained model store ------------------------------------------------------- */

static void
es3z_model_load(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_ModelLoad* command)
{
    assert(renderer);
    assert(command);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    es3_zbuffer_model_drop(renderer, command->element_id);
    if( es3_bake_into_arena_os1(
            renderer,
            &renderer->groups[TRSPK_VBO_GROUP_STATIC],
            command->element_id,
            0,
            0,
            command->model,
            &command->world_position,
            true) != UINT32_MAX )
        es3_zbuffer_pose_baked(renderer, command->element_id, 0, 0, command->model);
}

static void
es3z_animation_load(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command)
{
    int anim_index = 0;

    assert(renderer);
    assert(command);
    if( !es3_animation_load_check(command, &anim_index) )
        return;
    /* Pose keys do not carry a sequence id. Clear the old track so frame zero
     * cannot keep resolving to MODEL_LOAD's rest pose and a shorter
     * replacement cannot serve stale tail frames. */
    if( es3_animation_track_unload(renderer, command->element_id, anim_index) )
        es3_zbuffer_track_dropped(renderer, command->element_id, anim_index);
    /* Announced, not baked: each pose is baked and classified the first
     * time a draw asks for it (es3z_draw_model -> es3_bake_track_pose). */
    es3_animation_announce(renderer, command, anim_index);
}

/* ---- batch commands ----------------------------------------------------------------- */

static void
es3z_batch_begin(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(command);
    if( command->batch_id < 0 )
        return;
    /* Before the build is rewritten: the materials are keyed by its poses. */
    es3_zbuffer_batch_dropped(renderer, &renderer->build.world);
    es3_world_begin(renderer, command->batch_id);
}


static void
es3z_batch_add(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    /* Classified when it is baked (es3_zbuffer_world_record_bake, or a
     * zone's: es3_zbuffer_zone_record_bake). Zoned, every add is a zone's. */
    if( renderer->bake.zones )
        es3_zone_add(renderer, command, animated);
    else
        es3_world_add(renderer, command, animated);
}


static void
es3z_batch_clear(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    if( trspk_world_build_clear_hits_stage(&renderer->build, command->batch_id, command->scene_reset) )
        es3_zbuffer_batch_dropped(renderer, &renderer->build.stage);
    if( trspk_world_build_clear_hits_world(&renderer->build, command->batch_id, command->clear_all) )
        es3_zbuffer_batch_dropped(renderer, &renderer->build.world);
    es3_world_clear(renderer, command->batch_id, command->clear_all, command->scene_reset);
}

static void
es3z_batch_stage_begin(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    /* A stage reused after a swap holds the retired build until dropped. */
    if( renderer->build.stage.batch )
        es3_zbuffer_batch_dropped(renderer, &renderer->build.stage);
    es3_world_stage_begin(renderer, command->batch_id);
}

static void
es3z_batch_swap(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    es3_zbuffer_batch_dropped(renderer, &renderer->build.world);
    es3_world_swap(renderer, command->batch_id);
    es3_zbuffer_batch_swapped(renderer);
}


/* ---- dispatch ------------------------------------------------------------------------ */

void
es3_zbuffer_dispatch_retained(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand* command)
{
    assert(renderer);
    assert(command);
    switch( command->kind )
    {
    case TORIRSRC_BEGIN_3D:
    case TORIRSRC_END_3D:
    case TORIRSRC_DRAW_MODEL:
    case TORIRSRC_MODEL_LOAD:
        /* The world pass, and the bake of a loaded model into the renderer's
         * own vertex, are the composing renderer's own. */
        assert(0 && "es3_zbuffer_dispatch_retained: a command the renderer handles");
        break;
    case TORIRSRC_WORLD_HOLD:
        es3_world_hold(renderer, command->u.world_hold.op);
        break;
    case TORIRSRC_BEGIN_2D:
        es3_begin_2d(renderer);
        break;
    case TORIRSRC_END_2D:
        es3_end_2d(renderer);
        break;
    case TORIRSRC_TEX_LOAD:
        if( command->u.tex_load.texture )
            (void)es3_load_texture_object(
                renderer, command->u.tex_load.texture_id, command->u.tex_load.texture);
        break;
    case TORIRSRC_TEX_UNLOAD:
        es3_unload_texture(renderer, command->u.tex_load.texture_id);
        break;
    case TORIRSRC_MODEL_UNLOAD:
        /* The material table is keyed by the same pose keys the arena is,
         * so a drop has to reach it or a rebake reads a stale class. */
        if( es3_model_unload(renderer, command->u.model_load.element_id) )
            es3_zbuffer_element_dropped(renderer, command->u.model_load.element_id);
        break;
    case TORIRSRC_ANIM_LOAD:
        es3z_animation_load(renderer, &command->u.anim_load);
        break;
    case TORIRSRC_ANIM_UNLOAD:
        if( es3_animation_track_unload(
                renderer, command->u.anim_load.element_id, command->u.anim_load.anim_index) )
            es3_zbuffer_track_dropped(
                renderer, command->u.anim_load.element_id, command->u.anim_load.anim_index);
        break;
    case TORIRSRC_BATCH3D_BEGIN:
        es3z_batch_begin(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_MODEL_ADD:
        es3z_batch_add(renderer, &command->u.batch, false);
        break;
    case TORIRSRC_BATCH3D_ANIM_ADD:
        es3z_batch_add(renderer, &command->u.batch, true);
        break;
    case TORIRSRC_BATCH3D_END:
        es3_batch_end(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_STAGE_BEGIN:
        es3z_batch_stage_begin(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_SWAP:
        es3z_batch_swap(renderer, &command->u.batch);
        break;
    case TORIRSRC_ZONE_BEGIN:
    case TORIRSRC_ZONE_END:
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_WORLD_PRESENT:
        es3_zone_command(renderer, command);
        break;
    case TORIRSRC_BATCH3D_CLEAR:
        es3z_batch_clear(renderer, &command->u.batch);
        if( command->u.batch.clear_all )
        {
            /* A scene reset: the retained models went with it. */
            trspk_pose_table_clear(&renderer->poses);
            trspk_anim_track_forget_all(&renderer->anim_tracks);
            es3_release_group(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC]);
        }
        break;
    case TORIRSRC_CLEAR_RECT:
        es3_ui_draw_clear_rect(renderer, &command->u.clear_rect);
        break;
    case TORIRSRC_FILL_RECT:
        es3_ui_draw_fill_rect(renderer, &command->u.fill_rect);
        break;
    case TORIRSRC_DRAW_MODEL_WIDGET:
        es3_ui_draw_model_widget(renderer, &command->u.model_widget);
        break;
    case TORIRSRC_SPRITE:
        es3_ui_draw_sprite(renderer, &command->u.sprite);
        break;
    case TORIRSRC_FONT:
        es3_ui_draw_font(renderer, &command->u.font);
        break;
    case TORIRSRC_LINE:
        es3_ui_draw_line(renderer, &command->u.line);
        break;
    case TORIRSRC_POLYGON_BEGIN:
        es3_ui_polygon_begin(renderer, &command->u.polygon_begin);
        break;
    case TORIRSRC_POLYGON_POINT:
        es3_ui_polygon_point(renderer, &command->u.polygon_point);
        break;
    case TORIRSRC_POLYGON_END:
        es3_ui_polygon_end(renderer);
        break;
    case TORIRSRC_TEX_BEGIN:
    case TORIRSRC_TEX_END:
    case TORIRSRC_SPRITE_BEGIN:
    case TORIRSRC_SPRITE_END:
    case TORIRSRC_FONT_BEGIN:
    case TORIRSRC_FONT_END:
        break;
    case TORIRSRC_SPRITE_LOAD:
        /* The scene owns pixels. Upload stays lazy so assets never drawn by
         * this backend consume atlas space or transfer bandwidth. */
        break;
    case TORIRSRC_SPRITE_UNLOAD:
        es3_ui_sprite_invalidate(renderer, command->u.sprite_load.element_id);
        break;
    case TORIRSRC_FONT_LOAD:
        es3_ui_font_load(renderer, command->u.font_load.font_id, command->u.font_load.font);
        break;
    case TORIRSRC_FONT_UNLOAD:
        es3_ui_font_unload(renderer, command->u.font_load.font_id);
        break;
    case TORIRSRC_NONE:
        break;
    }
}

static void
es3z_dispatch(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand* command)
{
    assert(renderer);
    assert(command);
    if( command->kind == TORIRSRC_BEGIN_3D )
        es3z_begin_3d(renderer, &command->u.begin_3d);
    else if( command->kind == TORIRSRC_END_3D )
        es3z_end_3d(renderer);
    else if( command->kind == TORIRSRC_DRAW_MODEL )
        es3z_draw_model(renderer, &command->u.model);
    else if( command->kind == TORIRSRC_MODEL_LOAD )
        es3z_model_load(renderer, &command->u.model_load);
    else
        es3_zbuffer_dispatch_retained(renderer, command);
}


/* ---- the frame ---------------------------------------------------------------------- */

/*
 * The surface, then the framebuffer this renderer draws into, then the
 * clear. Two toolkit calls with this renderer's own two lines between them.
 */
static bool
es3z_begin_frame(
    struct TRSPK_Renderer_ES3* renderer,
    bool clear_to_black_only,
    bool allow_offscreen)
{
    if( !es3_frame_surface_begin(renderer, allow_offscreen) )
        return false;
    if( renderer->target_offscreen )
    {
        es3_scale_target_ensure(renderer);
        es3_scale_target_ensure_depth(renderer);
        glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    }
    else
    {
        /* The limit is off or no longer binds: give the memory back now. */
        es3_scale_target_destroy_buffers(renderer);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    es3_frame_surface_clear(renderer, clear_to_black_only);
    return true;
}

void
TRSPK_Renderer_ES3_ZBufferDrawBootBar(
    struct TRSPK_Renderer_ES3* renderer,
    int progress,
    int caption_font_id,
    char const* caption)
{
    assert(renderer);
    /* progress < 0: clear only, no bar -- the post-login loading screen,
     * which is a black screen and the sentence alone on every lane. */
    if( !es3z_begin_frame(renderer, progress < 0, false) )
        return;
    if( progress >= 0 )
    {
        int bar_x;
        int bar_y;
        int fill_w;
        progress = es3_clampi(progress, 0, 100);
        /* The references' bar, not one of ours (engine/boot_bar.h): a filled
         * red track, a black inset one pixel in, then the fill two pixels in. */
        bar_x = renderer->width / 2 - BOOT_BAR_W / 2;
        bar_y = renderer->height / 2 - BOOT_BAR_ABOVE_CENTRE;
        fill_w = progress * BOOT_BAR_PX_PER_PERCENT;
        es3_draw_solid_rect(
            renderer, bar_x, bar_y, BOOT_BAR_W, BOOT_BAR_H, 0xff000000u | BOOT_BAR_COLOR);
        es3_draw_solid_rect(
            renderer, bar_x + 1, bar_y + 1, BOOT_BAR_W - 2, BOOT_BAR_H - 2, 0xff000000u);
        if( fill_w > 0 )
            es3_draw_solid_rect(
                renderer,
                bar_x + BOOT_BAR_INSET,
                bar_y + BOOT_BAR_INSET,
                fill_w,
                BOOT_BAR_FILL_H,
                0xff000000u | BOOT_BAR_COLOR);
    }
    if( caption && caption[0] && caption_font_id >= 0 )
        es3_draw_boot_caption(renderer, caption_font_id, caption);
}

bool
es3z_render_frame_begin(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    if( !es3z_begin_frame(renderer, false, true) )
        return false;
    renderer->has_3d = false;
    renderer->in3d = false;
    renderer->in2d = false;
    renderer->frame_clock += 1.0;
    return true;
}

void
es3z_render_frame_commands(
    struct TRSPK_Renderer_ES3* renderer,
    struct ToriRS_Frame* frame)
{
    struct ToriRS_RenderCommand command;
    assert(renderer);
    assert(frame);
    while( ToriRS_FrameNextCommand(frame, &command) )
    {
        es3_prefetch_ahead(renderer, frame);
        es3z_dispatch(renderer, &command);
    }
}

void
es3z_render_frame_end(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    ToriDraw_AnimCaptureEndPass();
#endif
#if defined(TORIRS_PLACEMENT_CAPTURE)
    es3_placement_capture_end();
#endif
    if( renderer->in3d )
        es3z_end_3d(renderer);
    if( renderer->in2d )
        es3_end_2d(renderer);
    if( renderer->target_offscreen )
        es3_scale_target_present(renderer);

    es3_frame_census_end(renderer);
    es3_frame_readback(renderer);
}

void
TRSPK_Renderer_ES3_ZBufferExecute(
    struct TRSPK_Renderer_ES3* renderer,
    struct ToriRS_RenderCommand const* command)
{
    es3z_dispatch(renderer, command);
}

void
TRSPK_Renderer_ES3_ZBufferRenderFrame(
    struct TRSPK_Renderer_ES3* renderer,
    struct ToriRS_Frame* frame)
{
    uint64_t render_start_us;
    assert(renderer);
    assert(frame);
    render_start_us = PlatformWindow_TicksUs();
    if( !es3z_render_frame_begin(renderer) )
        return;
    ToriRS_FrameBegin(frame);
    es3z_render_frame_commands(renderer, frame);
    ToriRS_FrameEnd(frame);
    es3z_render_frame_end(renderer);
    /* The frame is drawn: what is left of the world builds' bake takes its
     * slice now, and goes to the GPU with the next frame's upload. */
    es3_world_prefill(renderer, render_start_us, es3_zbuffer_world_record_bake);
}

/* ---- lifetime ------------------------------------------------------------------------ */

/*
 * 16 depth bits: the format every WebGL2 device offers, and a CREATION
 * attribute of the context, which is why this renderer and not the toolkit
 * asks for it. The depth state is made first so a context failure leaves
 * nothing behind.
 */
bool
TRSPK_Renderer_ES3_ZBufferInit(
    struct TRSPK_Renderer_ES3* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene)
{
    assert(renderer);
    assert(window);
    assert(scene);
    if( renderer->gl_context )
        return false;
    es3_zbuffer_destroy(renderer);
    if( !es3_zbuffer_create(renderer) )
        return false;
    es3_set_world_shaders(renderer, &es3_world_shaders_os1);
    es3_zone_set_bake(renderer, es3_zbuffer_zone_record_bake, es3_zbuffer_zone_dropped);
    if( !es3_init_gl(renderer, window, scene, 16, "depth-buffered", ES3_WORLD_COPY_RELEASED) )
    {
        es3_zbuffer_destroy(renderer);
        return false;
    }
    return true;
}
